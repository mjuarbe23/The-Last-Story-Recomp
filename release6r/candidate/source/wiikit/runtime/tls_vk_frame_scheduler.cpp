#include "tls_vk_frame_scheduler.hpp"
#include "tls_6e_trace.hpp"
#include "tls_vk_wsi_retirement_6m.hpp"
#include <stdexcept>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cmath>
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
    try{finish_submit();}catch(const std::exception& e){std::fprintf(stderr,"[TLS Vulkan 6B] submission failed during retirement: %s\n",e.what());}
    if(next_serial_>1)std::fprintf(stderr,"[TLS Vulkan 6B] async submissions=%llu submit_worker_us=%llu join_us=%llu\n",(unsigned long long)async_submits_,(unsigned long long)async_submit_us_,(unsigned long long)submit_join_us_);
    const auto idle=proc<PFN_vkDeviceWaitIdle>(proc_,device_,"vkDeviceWaitIdle");
    const bool retired=idle&&idle(device_)==VK_SUCCESS; // only shutdown
    if(retired)for(auto& slot:work_)try{collect(slot);}catch(...){}
    if(next_serial_>1)std::fprintf(stderr,"[TLS Vulkan 6D] independent fence polling: polls=%llu completed=%llu enabled=%u\n",(unsigned long long)independent_polls_,(unsigned long long)early_completed_,unsigned(independent_fence_poll_));
    if(next_serial_>1)std::fprintf(stderr,"[TLS Vulkan perf] GX stream summary: submitted=%llu overlapped=%llu drains=%llu fence_waits=%llu fence_wait_us=%llu completed=%llu\n",
      (unsigned long long)(next_serial_-1),(unsigned long long)overlapped_,(unsigned long long)drains_,(unsigned long long)waits_,(unsigned long long)wait_us_,(unsigned long long)completed_serial_);
    if(next_serial_>1)std::fprintf(stderr,"[TLS Vulkan perf] GPU timestamp summary: samples=%llu total_us=%llu max_us=%llu slow33ms=%llu unavailable=%llu\n",
      (unsigned long long)gpu_samples_,(unsigned long long)gpu_us_,(unsigned long long)gpu_max_us_,(unsigned long long)gpu_slow_,(unsigned long long)gpu_unavailable_);
    const auto destroy_fence=proc<PFN_vkDestroyFence>(proc_,device_,"vkDestroyFence");
    const auto destroy_sem=proc<PFN_vkDestroySemaphore>(proc_,device_,"vkDestroySemaphore");
    const auto destroy_pool=proc<PFN_vkDestroyCommandPool>(proc_,device_,"vkDestroyCommandPool");
    for(auto& s:slots_){
      if(destroy_fence&&s.fence)destroy_fence(device_,s.fence,nullptr);
      if(destroy_sem&&s.acquired)destroy_sem(device_,s.acquired,nullptr);
    }
    const auto destroy_query=proc<PFN_vkDestroyQueryPool>(proc_,device_,"vkDestroyQueryPool");
    for(auto& s:work_){if(destroy_query&&s.timestamps)destroy_query(device_,s.timestamps,nullptr);if(destroy_fence&&s.fence)destroy_fence(device_,s.fence,nullptr);}
    if(destroy_sem)for(auto s:image_rendered_)if(s)destroy_sem(device_,s,nullptr);
    if(destroy_pool&&pool_)destroy_pool(device_,pool_,nullptr);
  }
  work_={};work_index_=0;next_serial_=1;completed_serial_=0;overlapped_=drains_=waits_=wait_us_=0;
  timestamp_bits_=0;timestamp_period_=0;gpu_samples_=gpu_us_=gpu_max_us_=gpu_slow_=gpu_unavailable_=0;
  active_work_=serial_mode_=async_submit_=pending_submit_=false;
  async_submits_=async_submit_us_=submit_join_us_=0;pending_slot_=UINT32_MAX;independent_polls_=early_completed_=0;
  if(wsi_retired_associations_||wsi_image_waits_)std::fprintf(stderr,"[TLS Vulkan 6M] WSI retirement: cleared=%llu image_waits=%llu max_us=%llu\n",(unsigned long long)wsi_retired_associations_,(unsigned long long)wsi_image_waits_,(unsigned long long)wsi_image_wait_max_us_);
  wsi_retired_associations_=wsi_image_waits_=wsi_image_wait_max_us_=0;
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
    // GX upload slots never share a WSI command/fence or compositor slot.
    ai.commandBufferCount=GX_SLOTS;
    std::array<VkCommandBuffer,GX_SLOTS> work_cmd{};
    require(make_commands(device,&ai,work_cmd.data()),"allocate independent GX commands");
    timestamp_bits_=d.timestamp_bits();timestamp_period_=d.timestamp_period();
    const auto make_query=proc<PFN_vkCreateQueryPool>(get,device,"vkCreateQueryPool");
    const bool profile=timestamp_bits_>0&&timestamp_bits_<=64&&std::isfinite(timestamp_period_)&&timestamp_period_>0&&
      make_query&&proc<PFN_vkDestroyQueryPool>(get,device,"vkDestroyQueryPool")&&
      proc<PFN_vkGetQueryPoolResults>(get,device,"vkGetQueryPoolResults")&&
      proc<PFN_vkCmdResetQueryPool>(get,device,"vkCmdResetQueryPool")&&proc<PFN_vkCmdWriteTimestamp>(get,device,"vkCmdWriteTimestamp");
    for(uint32_t i=0;i<GX_SLOTS;++i){
      work_[i].command=work_cmd[i];require(make_fence(device,&fence,nullptr,&work_[i].fence),"create GX stream fence");
      if(profile){VkQueryPoolCreateInfo qi{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};qi.queryType=VK_QUERY_TYPE_TIMESTAMP;qi.queryCount=2;
        VkQueryPool qp=VK_NULL_HANDLE;if(make_query(device,&qi,nullptr,&qp)==VK_SUCCESS)work_[i].timestamps=qp;}
    }
    const char* serial=std::getenv("TLS_VK_SERIAL_GX");serial_mode_=serial&&std::strcmp(serial,"1")==0;
    const char* sync=std::getenv("TLS_VK_6B_SYNC_SUBMIT");
    const char* old_poll=std::getenv("TLS_VK_6D_LEGACY_POLL");independent_fence_poll_=!old_poll||std::strcmp(old_poll,"1");
    async_submit_=!serial_mode_&&std::thread::hardware_concurrency()>=8&&(!sync||std::strcmp(sync,"1"));
    std::fprintf(stderr,"[TLS Vulkan 6B] ordered submission worker=%s\n",async_submit_?"ON":"OFF");
    std::fprintf(stderr,"[TLS Vulkan perf] GX stream: slots=%u mode=%s timestamp_bits=%u timestamp_period_ns=%.3f\n",GX_SLOTS,serial_mode_?"serial-control":"overlap",timestamp_bits_,double(timestamp_period_));
    const size_t count=swapchain.images().size();
    image_fences_.assign(count,VK_NULL_HANDLE);
    image_rendered_.assign(count,VK_NULL_HANDLE);
    for(auto& semaphore:image_rendered_)
      require(make_sem(device,&sem,nullptr,&semaphore),"create per-image present semaphore");
  } catch(...){destroy();throw;}
}
// Queue-ordered serials advance only when a submitted fence is known complete.
// The host never overwrites a slot's buffers, descriptor pools or retired objects
// until that slot's own fence signals. GPU timestamps are read without WAIT only
// after fence completion; query failures do not alter rendering.
void FrameScheduler::collect(WorkSlot& slot){
  if(!slot.serial)return;
  completed_serial_=std::max(completed_serial_,slot.serial);
  if(slot.timestamps){
    uint64_t ticks[2]{};
    auto read=proc<PFN_vkGetQueryPoolResults>(proc_,device_,"vkGetQueryPoolResults");
    if(read&&read(device_,slot.timestamps,0,2,sizeof ticks,ticks,sizeof(uint64_t),VK_QUERY_RESULT_64_BIT)==VK_SUCCESS){
      const uint64_t mask=timestamp_bits_==64?UINT64_MAX:((uint64_t(1)<<timestamp_bits_)-1);
      const double us=double((ticks[1]-ticks[0])&mask)*timestamp_period_/1000.;
      if(std::isfinite(us)&&us>=0&&us<1e12){
        const uint64_t n=uint64_t(us+0.5);tls_6e_trace::mark("gpu_batch_duration",slot.serial,n);++gpu_samples_;gpu_us_+=n;gpu_max_us_=std::max(gpu_max_us_,n);
        if(n>=33333){++gpu_slow_;if(gpu_slow_<=20||gpu_slow_%60==0)std::fprintf(stderr,"[TLS Vulkan perf] GPU slow batch: serial=%llu gpu_span_us=%llu\n",(unsigned long long)slot.serial,(unsigned long long)n);}
        if(gpu_samples_%300==0)std::fprintf(stderr,"[TLS Vulkan perf] GPU progress: serial=%llu samples=%llu mean_us=%llu max_us=%llu slow33ms=%llu\n",(unsigned long long)slot.serial,(unsigned long long)gpu_samples_,(unsigned long long)(gpu_us_/gpu_samples_),(unsigned long long)gpu_max_us_,(unsigned long long)gpu_slow_);
      }else ++gpu_unavailable_;
    }else ++gpu_unavailable_;
  }else ++gpu_unavailable_;
  slot.serial=0;
}
void FrameScheduler::finish_submit(){
  if(!pending_submit_)return;
  tls_6e_trace::Scope trace("gx_submit_join",pending_slot_);
  const auto start=tls_vk_prepare::Clock::now();pending_submit_=false;
  const auto slot=pending_slot_;pending_slot_=UINT32_MAX;
  try{async_submit_us_+=submit_worker_.finish();}catch(...){if(slot<GX_SLOTS)work_[slot].serial=0;throw;}
  submit_join_us_+=tls_vk_prepare::micros(start);
}
void FrameScheduler::wait_work(WorkSlot& slot){
  if(!slot.serial)return;
  // A queued job may not yet have reached vkQueueSubmit. Join first, so a
  // failed submission can never strand a fence wait or permit slot reuse.
  if(!independent_fence_poll_||!pending_submit_||&slot==&work_[pending_slot_])finish_submit();
  const auto wait=proc<PFN_vkWaitForFences>(proc_,device_,"vkWaitForFences");
  if(!wait)throw std::runtime_error("GX fence wait unavailable");
  const auto start=std::chrono::steady_clock::now();
  {tls_6e_trace::Scope trace("gx_fence_wait",slot.serial);require(wait(device_,1,&slot.fence,VK_TRUE,UINT64_MAX),"wait for GX stream slot");}
  ++waits_;wait_us_+=uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-start).count());collect(slot);
}
void FrameScheduler::poll_work(){
  // Do not inspect a fence before the host submission job has completed.
  if(pending_submit_&&!independent_fence_poll_)return;
  auto status=proc<PFN_vkGetFenceStatus>(proc_,device_,"vkGetFenceStatus");
  if(!status)return;
  for(auto& slot:work_)if(slot.serial){
    // Only the fence belonging to the host submit job is off limits.
    // Older submitted fences are independent, and already queue ordered.
    if(pending_submit_&& &slot==&work_[pending_slot_])continue;
    if(pending_submit_)++independent_polls_;
    auto r=status(device_,slot.fence);if(r==VK_SUCCESS){if(pending_submit_)++early_completed_;collect(slot);}else if(r!=VK_NOT_READY)throw std::runtime_error("GX fence status failure");}
}
void FrameScheduler::drain_work(){tls_6e_trace::Scope trace("gx_drain");finish_submit();++drains_;for(auto& slot:work_)wait_work(slot);}
void FrameScheduler::wait_for_gx_completion(){
  tls_6e_trace::Scope trace("6n_drawdone_empty");
  if(active_||!device_||!proc_)throw std::logic_error("cannot wait for GX completion now");
  // Guest DrawDone has no dependency on a later VI-only presentation.
  // Join any outstanding queue submission and wait the newest GX fence.
  finish_submit();
  WorkSlot* newest=nullptr;
  for(auto& slot:work_)if(slot.serial&&(!newest||slot.serial>newest->serial))newest=&slot;
  if(newest)wait_work(*newest);
  poll_work();
}
void FrameScheduler::wait_for_shared_resources(){
  tls_6e_trace::Scope trace("shared_resource_wait");
  if(active_||!device_||!proc_)throw std::logic_error("cannot retire shared GX resources now");
  auto wait=proc<PFN_vkWaitForFences>(proc_,device_,"vkWaitForFences");
  if(!wait)throw std::runtime_error("Vulkan fence wait unavailable");
  drain_work();
  for(const auto& slot:slots_){tls_6e_trace::Scope trace("shared_wsi_fence");
    require(wait(device_,1,&slot.fence,VK_TRUE,UINT64_MAX),"wait for explicit presentation synchronization");}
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
  finish_submit(); // WSI and GX share the same externally synchronized queue.
  if(device_!=d.handle()||!swapchain.handle()||image_fences_.size()!=swapchain.images().size())
    throw std::invalid_argument("Vulkan swapchain must be refreshed before frame");
  auto get=d.device_proc();const auto device=d.handle();
  const auto wait=proc<PFN_vkWaitForFences>(get,device,"vkWaitForFences");
  const auto acquire=proc<PFN_vkAcquireNextImageKHR>(get,device,"vkAcquireNextImageKHR");
  const auto reset=proc<PFN_vkResetCommandBuffer>(get,device,"vkResetCommandBuffer");
  const auto begin_fn=proc<PFN_vkBeginCommandBuffer>(get,device,"vkBeginCommandBuffer");
  if(!wait||!acquire||!reset||!begin_fn)throw std::runtime_error("Vulkan frame begin functions unavailable");
  auto& slot=slots_[frame_];
  {tls_6e_trace::Scope trace("wsi_frame_fence",frame_);require(wait(device,1,&slot.fence,VK_TRUE,UINT64_MAX),"wait for Vulkan frame fence");}
  wsi_retired_associations_+=tls_vk_wsi_retirement::forget_completed(image_fences_,slot.fence);
  uint32_t image=UINT32_MAX;
  const VkResult result=[&]{tls_6e_trace::Scope trace("wsi_acquire",frame_);return acquire(device,swapchain.handle(),UINT64_MAX,slot.acquired,VK_NULL_HANDLE,&image);}();
  if(result==VK_ERROR_OUT_OF_DATE_KHR)return {Status::RecreateSwapchain};
  if(result!=VK_SUCCESS&&result!=VK_SUBOPTIMAL_KHR)throw std::runtime_error("acquire Vulkan swapchain image");
  if(image>=image_fences_.size())throw std::runtime_error("invalid Vulkan acquired image");
  if(const auto owner=image_fences_[image];owner){
    const auto start=tls_6e_trace::now();
    {tls_6e_trace::Scope trace("wsi_image_fence",image);
      require(wait(device,1,&owner,VK_TRUE,UINT64_MAX),"wait for reused swapchain image");}
    ++wsi_image_waits_;wsi_image_wait_max_us_=std::max(wsi_image_wait_max_us_,tls_6e_trace::now()-start);
    wsi_retired_associations_+=tls_vk_wsi_retirement::forget_completed(image_fences_,owner);
  }
  // Don't reset the fence here: reset only immediately before a successful
  // vkQueueSubmit. Otherwise a failed recording could strand an unsignaled slot.
  require(reset(slot.command,0),"reset Vulkan frame command buffer");
  VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
  bi.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  require(begin_fn(slot.command,&bi),"begin Vulkan frame command buffer");
  active_=true;image_=image;suboptimal_=(result==VK_SUBOPTIMAL_KHR);
  return {Status::Ready,slot.command,image,frame_};
}
uint32_t FrameScheduler::reserve_upload_slot(){
  if(active_||!device_)throw std::logic_error("cannot reserve active GX upload slot");
  if(independent_fence_poll_)poll_work();
  wait_work(work_[work_index_]);return work_index_;
}
// GX-only command submission: no WSI image, acquire semaphore or present.
FrameScheduler::WorkBegin FrameScheduler::begin_work(const Device& d,bool drain_first){
  if(active_||device_!=d.handle())throw std::logic_error("invalid GX work begin");
  if(drain_first||serial_mode_)drain_work();
  auto& slot=work_[work_index_];
  wait_work(slot);poll_work();
  if(std::any_of(work_.begin(),work_.end(),[](const auto& s){return s.serial!=0;}))++overlapped_;
  auto reset=proc<PFN_vkResetCommandBuffer>(proc_,device_,"vkResetCommandBuffer");
  auto begin_fn=proc<PFN_vkBeginCommandBuffer>(proc_,device_,"vkBeginCommandBuffer");
  if(!reset||!begin_fn)throw std::runtime_error("GX command functions unavailable");
  require(reset(slot.command,0),"reset GX command buffer");
  VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
  bi.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  require(begin_fn(slot.command,&bi),"begin GX commands");
  // Shared EFB and utility images remain queue ordered. This deliberately
  // conservative GPU dependency is NOT a host fence wait; recording and
  // uploading to the other slot can overlap execution of the earlier batch.
  if(slot.timestamps){auto reset_query=proc<PFN_vkCmdResetQueryPool>(proc_,device_,"vkCmdResetQueryPool");auto stamp=proc<PFN_vkCmdWriteTimestamp>(proc_,device_,"vkCmdWriteTimestamp");
    reset_query(slot.command,slot.timestamps,0,2);stamp(slot.command,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,slot.timestamps,0);}
  const auto barrier=proc<PFN_vkCmdPipelineBarrier>(proc_,device_,"vkCmdPipelineBarrier");
  if(!barrier)throw std::runtime_error("GX queue dependency unavailable");
  VkMemoryBarrier memory{VK_STRUCTURE_TYPE_MEMORY_BARRIER};memory.srcAccessMask=VK_ACCESS_MEMORY_WRITE_BIT|VK_ACCESS_MEMORY_READ_BIT;memory.dstAccessMask=VK_ACCESS_MEMORY_WRITE_BIT|VK_ACCESS_MEMORY_READ_BIT;
  barrier(slot.command,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,0,1,&memory,0,nullptr,0,nullptr);
  active_=active_work_=true;image_=UINT32_MAX;suboptimal_=false;
  return {slot.command,work_index_,next_serial_,completed_serial_};
}
void FrameScheduler::submit_work(const Device& d,bool wait_for_completion){
  if(!active_||!active_work_||image_!=UINT32_MAX||d.handle()!=device_)throw std::logic_error("invalid GX work submission");
  auto& slot=work_[work_index_];
  auto end=proc<PFN_vkEndCommandBuffer>(proc_,device_,"vkEndCommandBuffer");
  auto reset=proc<PFN_vkResetFences>(proc_,device_,"vkResetFences");
  auto submit=proc<PFN_vkQueueSubmit>(proc_,device_,"vkQueueSubmit");
  auto wait=proc<PFN_vkWaitForFences>(proc_,device_,"vkWaitForFences");
  if(!end||!reset||!submit||!wait)throw std::runtime_error("GX submission functions unavailable");
  if(slot.timestamps)proc<PFN_vkCmdWriteTimestamp>(proc_,device_,"vkCmdWriteTimestamp")(slot.command,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,slot.timestamps,1);
  require(end(slot.command),"end GX commands");
  VkSubmitInfo info{VK_STRUCTURE_TYPE_SUBMIT_INFO};
  info.commandBufferCount=1;info.pCommandBuffers=&slot.command;
  // Vulkan queues are externally synchronized. Only the previous submit
  // worker can call the queue here; finish it before enqueuing the next job.
  finish_submit();
  require(reset(device_,1,&slot.fence),"reset GX fence");
  const auto queue=d.graphics_queue();const auto command=slot.command;const auto fence=slot.fence;
  auto job=[submit,queue,command,fence,serial=next_serial_]{tls_6e_trace::Scope trace("gx_vkQueueSubmit",serial);VkSubmitInfo local{VK_STRUCTURE_TYPE_SUBMIT_INFO};local.commandBufferCount=1;local.pCommandBuffers=&command;require(submit(queue,1,&local,fence),"submit GX commands");};
  if(async_submit_&&!serial_mode_&&!wait_for_completion&&submit_worker_.start(job)){pending_submit_=true;pending_slot_=work_index_;++async_submits_;}
  else job();
  slot.serial=next_serial_++;
  if(wait_for_completion)wait_work(slot);
  active_=active_work_=false;work_index_=(work_index_+1u)%GX_SLOTS;
}
FrameScheduler::Status FrameScheduler::submit_present(const Device& d,const Swapchain& swapchain){
  if(!active_||active_work_||image_==UINT32_MAX)throw std::logic_error("no active Vulkan frame");
  if(d.handle()!=device_)throw std::invalid_argument("Vulkan device changed mid-frame");
  finish_submit();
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
  const auto submitted=[&]{tls_6e_trace::Scope trace("wsi_vkQueueSubmit",frame_,image_);return submit(d.graphics_queue(),1,&submission,slot.fence);}();
  if(submitted!=VK_SUCCESS)
    throw std::runtime_error("Vulkan queue submission failed; device recovery required");
  image_fences_[image_]=slot.fence;
  VkPresentInfoKHR info{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
  info.waitSemaphoreCount=1;info.pWaitSemaphores=&rendered;
  info.swapchainCount=1;
  VkSwapchainKHR handle=swapchain.handle();info.pSwapchains=&handle;info.pImageIndices=&image_;
  const VkResult result=[&]{tls_6e_trace::Scope trace("wsi_vkQueuePresent",frame_,image_);return present(d.present_queue(),&info);}();
  const bool recreate=suboptimal_||result==VK_SUBOPTIMAL_KHR||result==VK_ERROR_OUT_OF_DATE_KHR;
  active_=suboptimal_=false;image_=UINT32_MAX;frame_=(frame_+1u)%NUM_IN_FLIGHT;
  if(result!=VK_SUCCESS&&result!=VK_SUBOPTIMAL_KHR&&result!=VK_ERROR_OUT_OF_DATE_KHR)
    throw std::runtime_error("Vulkan presentation failure");
  return recreate?Status::RecreateSwapchain:Status::Ready;
}
}
