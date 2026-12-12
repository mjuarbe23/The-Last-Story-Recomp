#include "tls_vk_frame_scheduler.hpp"
#include <stdexcept>
namespace tls_vk_native {
namespace {
template<class T> T proc(PFN_vkGetDeviceProcAddr get,VkDevice dev,const char* name){
  return reinterpret_cast<T>(get(dev,name));
}
void require(VkResult r,const char* action){
  if(r!=VK_SUCCESS)throw std::runtime_error(action);
}
}
FrameScheduler::~FrameScheduler() noexcept {destroy();}
void FrameScheduler::destroy() noexcept {
  if(device_!=VK_NULL_HANDLE&&proc_){
    const auto idle=proc<PFN_vkDeviceWaitIdle>(proc_,device_,"vkDeviceWaitIdle");
    if(idle)idle(device_); // only shutdown; not per-frame
    const auto destroy_fence=proc<PFN_vkDestroyFence>(proc_,device_,"vkDestroyFence");
    const auto destroy_sem=proc<PFN_vkDestroySemaphore>(proc_,device_,"vkDestroySemaphore");
    const auto destroy_pool=proc<PFN_vkDestroyCommandPool>(proc_,device_,"vkDestroyCommandPool");
    for(auto& s:slots_){
      if(destroy_fence&&s.fence)destroy_fence(device_,s.fence,nullptr);
      if(destroy_sem&&s.acquired)destroy_sem(device_,s.acquired,nullptr);
    }
    if(destroy_sem)for(auto s:image_rendered_)if(s)destroy_sem(device_,s,nullptr);
    if(destroy_pool&&pool_)destroy_pool(device_,pool_,nullptr);
  }
  slots_={};image_fences_.clear();image_rendered_.clear();pool_=VK_NULL_HANDLE;device_=VK_NULL_HANDLE;
  proc_=nullptr;frame_=0;image_=UINT32_MAX;active_=suboptimal_=false;
}
void FrameScheduler::create(const Device& d,const Swapchain& swapchain){
  if(device_!=VK_NULL_HANDLE)throw std::logic_error("frame scheduler already initialized");
  if(!d.handle()||!d.device_proc()||!swapchain.handle())throw std::invalid_argument("Vulkan frame scheduler requires device and swapchain");
  const auto get=d.device_proc();const auto device=d.handle();
  const auto make_pool=proc<PFN_vkCreateCommandPool>(get,device,"vkCreateCommandPool");
  const auto make_commands=proc<PFN_vkAllocateCommandBuffers>(get,device,"vkAllocateCommandBuffers");
  const auto make_sem=proc<PFN_vkCreateSemaphore>(get,device,"vkCreateSemaphore");
  const auto make_fence=proc<PFN_vkCreateFence>(get,device,"vkCreateFence");
  if(!make_pool||!make_commands||!make_sem||!make_fence)
    throw std::runtime_error("Vulkan frame allocation functions unavailable");
  device_=device;proc_=get;
  try {
    VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pool.flags=VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pool.queueFamilyIndex=d.graphics_family();
    require(make_pool(device,&pool,nullptr,&pool_),"create Vulkan command pool");
    VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ai.commandPool=pool_;ai.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    ai.commandBufferCount=NUM_IN_FLIGHT;
    std::array<VkCommandBuffer,NUM_IN_FLIGHT> cmd{};
    require(make_commands(device,&ai,cmd.data()),"allocate Vulkan frame commands");
    const VkSemaphoreCreateInfo sem{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    fence.flags=VK_FENCE_CREATE_SIGNALED_BIT; // slot initially reusable
    for(uint32_t i=0;i<NUM_IN_FLIGHT;++i){
      slots_[i].command=cmd[i];
      require(make_sem(device,&sem,nullptr,&slots_[i].acquired),"create acquire semaphore");
      require(make_fence(device,&fence,nullptr,&slots_[i].fence),"create frame fence");
    }
    const size_t count=swapchain.images().size();
    image_fences_.assign(count,VK_NULL_HANDLE);
    image_rendered_.assign(count,VK_NULL_HANDLE);
    for(auto& semaphore:image_rendered_)
      require(make_sem(device,&sem,nullptr,&semaphore),"create per-image present semaphore");
  } catch(...){destroy();throw;}
}
// The recovered GX encoder uses one mutable descriptor pool and one set of
// upload buffers. Until those are suballocated by fence counter, retire all
// earlier draws before changing them. No per-frame queue/device idle.
void FrameScheduler::wait_for_shared_resources(){
  if(active_||!device_||!proc_)throw std::logic_error("cannot retire shared GX resources now");
  auto wait=proc<PFN_vkWaitForFences>(proc_,device_,"vkWaitForFences");
  if(!wait)throw std::runtime_error("Vulkan fence wait unavailable");
  for(const auto& slot:slots_)
    require(wait(device_,1,&slot.fence,VK_TRUE,UINT64_MAX),"wait for shared GX buffers");
}
void FrameScheduler::refresh_images(const Device& d,const Swapchain& swapchain){
  if(active_)throw std::logic_error("cannot resize Vulkan swapchain mid-command");
  if(device_!=d.handle()||!swapchain.handle())throw std::invalid_argument("Vulkan swapchain mismatch");
  // Caller first recreates swapchain, which waits for all old submissions.
  // Create replacement per-image present semaphores transactionally.
  const auto make_sem=proc<PFN_vkCreateSemaphore>(proc_,device_,"vkCreateSemaphore");
  const auto destroy_sem=proc<PFN_vkDestroySemaphore>(proc_,device_,"vkDestroySemaphore");
  if(!make_sem||!destroy_sem)throw std::runtime_error("Vulkan semaphores unavailable on resize");
  std::vector<VkSemaphore> next(swapchain.images().size(),VK_NULL_HANDLE);
  const VkSemaphoreCreateInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
  try {
    for(auto& sem:next)require(make_sem(device_,&info,nullptr,&sem),
                                "create resized swapchain present semaphore");
  } catch(...) {
    for(auto sem:next)if(sem)destroy_sem(device_,sem,nullptr);
    throw;
  }
  for(auto sem:image_rendered_)if(sem)destroy_sem(device_,sem,nullptr);
  image_rendered_=std::move(next);
  image_fences_.assign(swapchain.images().size(),VK_NULL_HANDLE);
}
FrameScheduler::BeginResult FrameScheduler::begin(const Device& d,const Swapchain& swapchain){
  if(active_)throw std::logic_error("Vulkan frame already recording");
  if(device_!=d.handle()||!swapchain.handle()||image_fences_.size()!=swapchain.images().size())
    throw std::invalid_argument("Vulkan swapchain must be refreshed before frame");
  auto get=d.device_proc();const auto device=d.handle();
  const auto wait=proc<PFN_vkWaitForFences>(get,device,"vkWaitForFences");
  const auto acquire=proc<PFN_vkAcquireNextImageKHR>(get,device,"vkAcquireNextImageKHR");
  const auto reset=proc<PFN_vkResetCommandBuffer>(get,device,"vkResetCommandBuffer");
  const auto begin_fn=proc<PFN_vkBeginCommandBuffer>(get,device,"vkBeginCommandBuffer");
  if(!wait||!acquire||!reset||!begin_fn)throw std::runtime_error("Vulkan frame begin functions unavailable");
  auto& slot=slots_[frame_];
  require(wait(device,1,&slot.fence,VK_TRUE,UINT64_MAX),"wait for Vulkan frame fence");
  uint32_t image=UINT32_MAX;
  const VkResult result=acquire(device,swapchain.handle(),UINT64_MAX,slot.acquired,VK_NULL_HANDLE,&image);
  if(result==VK_ERROR_OUT_OF_DATE_KHR)return {Status::RecreateSwapchain};
  if(result!=VK_SUCCESS&&result!=VK_SUBOPTIMAL_KHR)throw std::runtime_error("acquire Vulkan swapchain image");
  if(image>=image_fences_.size())throw std::runtime_error("invalid Vulkan acquired image");
  if(image_fences_[image]&&image_fences_[image]!=slot.fence)
    require(wait(device,1,&image_fences_[image],VK_TRUE,UINT64_MAX),"wait for reused swapchain image");
  // Don't reset the fence here: reset only immediately before a successful
  // vkQueueSubmit. Otherwise a failed recording could strand an unsignaled slot.
  require(reset(slot.command,0),"reset Vulkan frame command buffer");
  VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
  bi.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  require(begin_fn(slot.command,&bi),"begin Vulkan frame command buffer");
  active_=true;image_=image;suboptimal_=(result==VK_SUBOPTIMAL_KHR);
  return {Status::Ready,slot.command,image,frame_};
}
// GX-only command submission: no WSI image, acquire semaphore or present.
VkCommandBuffer FrameScheduler::begin_work(const Device& d){
  if(active_||device_!=d.handle())throw std::logic_error("invalid GX work begin");
  wait_for_shared_resources(); // current encoder has shared mutable resources
  auto& slot=slots_[frame_];
  auto reset=proc<PFN_vkResetCommandBuffer>(proc_,device_,"vkResetCommandBuffer");
  auto begin_fn=proc<PFN_vkBeginCommandBuffer>(proc_,device_,"vkBeginCommandBuffer");
  if(!reset||!begin_fn)throw std::runtime_error("GX command functions unavailable");
  require(reset(slot.command,0),"reset GX command buffer");
  VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
  bi.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  require(begin_fn(slot.command,&bi),"begin GX commands");
  active_=true;image_=UINT32_MAX;suboptimal_=false;
  return slot.command;
}
void FrameScheduler::submit_work(const Device& d,bool wait_for_completion){
  if(!active_||image_!=UINT32_MAX||d.handle()!=device_)throw std::logic_error("invalid GX work submission");
  auto& slot=slots_[frame_];
  auto end=proc<PFN_vkEndCommandBuffer>(proc_,device_,"vkEndCommandBuffer");
  auto reset=proc<PFN_vkResetFences>(proc_,device_,"vkResetFences");
  auto submit=proc<PFN_vkQueueSubmit>(proc_,device_,"vkQueueSubmit");
  auto wait=proc<PFN_vkWaitForFences>(proc_,device_,"vkWaitForFences");
  if(!end||!reset||!submit||!wait)throw std::runtime_error("GX submission functions unavailable");
  require(end(slot.command),"end GX commands");
  VkSubmitInfo info{VK_STRUCTURE_TYPE_SUBMIT_INFO};
  info.commandBufferCount=1;info.pCommandBuffers=&slot.command;
  require(reset(device_,1,&slot.fence),"reset GX fence");
  require(submit(d.graphics_queue(),1,&info,slot.fence),"submit GX commands");
  if(wait_for_completion)require(wait(device_,1,&slot.fence,VK_TRUE,UINT64_MAX),"wait for GX completion");
  active_=false;frame_=(frame_+1u)%NUM_IN_FLIGHT;
}
FrameScheduler::Status FrameScheduler::submit_present(const Device& d,const Swapchain& swapchain){
  if(!active_||image_==UINT32_MAX)throw std::logic_error("no active Vulkan frame");
  if(d.handle()!=device_)throw std::invalid_argument("Vulkan device changed mid-frame");
  const auto get=d.device_proc();const auto device=d.handle();
  auto end=proc<PFN_vkEndCommandBuffer>(get,device,"vkEndCommandBuffer");
  auto reset=proc<PFN_vkResetFences>(get,device,"vkResetFences");
  auto submit=proc<PFN_vkQueueSubmit>(get,device,"vkQueueSubmit");
  auto present=proc<PFN_vkQueuePresentKHR>(get,device,"vkQueuePresentKHR");
  if(!end||!reset||!submit||!present)throw std::runtime_error("Vulkan submit/present functions unavailable");
  auto& slot=slots_[frame_];
  require(end(slot.command),"end Vulkan frame commands");
  // The acquired backbuffer is first accessed by vkCmdClearColorImage /
  // vkCmdBlitImage. Waiting only at COLOR_ATTACHMENT_OUTPUT is too late.
  const VkPipelineStageFlags wait_stage=VK_PIPELINE_STAGE_TRANSFER_BIT;
  VkSubmitInfo submission{VK_STRUCTURE_TYPE_SUBMIT_INFO};
  submission.waitSemaphoreCount=1;submission.pWaitSemaphores=&slot.acquired;
  submission.pWaitDstStageMask=&wait_stage;
  submission.commandBufferCount=1;submission.pCommandBuffers=&slot.command;
  const VkSemaphore rendered=image_rendered_[image_];
  submission.signalSemaphoreCount=1;submission.pSignalSemaphores=&image_rendered_[image_];
  require(reset(device,1,&slot.fence),"reset Vulkan frame fence");
  // If vkQueueSubmit itself fails, this slot's fence is unsignaled.
  // Treat as fatal and require device recovery, rather than reusing memory.
  if(submit(d.graphics_queue(),1,&submission,slot.fence)!=VK_SUCCESS)
    throw std::runtime_error("Vulkan queue submission failed; device recovery required");
  image_fences_[image_]=slot.fence;
  VkPresentInfoKHR info{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
  info.waitSemaphoreCount=1;info.pWaitSemaphores=&rendered;
  info.swapchainCount=1;
  VkSwapchainKHR handle=swapchain.handle();info.pSwapchains=&handle;info.pImageIndices=&image_;
  const VkResult result=present(d.present_queue(),&info);
  const bool recreate=suboptimal_||result==VK_SUBOPTIMAL_KHR||result==VK_ERROR_OUT_OF_DATE_KHR;
  active_=suboptimal_=false;image_=UINT32_MAX;frame_=(frame_+1u)%NUM_IN_FLIGHT;
  if(result!=VK_SUCCESS&&result!=VK_SUBOPTIMAL_KHR&&result!=VK_ERROR_OUT_OF_DATE_KHR)
    throw std::runtime_error("Vulkan presentation failure");
  return recreate?Status::RecreateSwapchain:Status::Ready;
}
}
