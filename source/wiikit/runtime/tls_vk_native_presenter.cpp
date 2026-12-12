#include "tls_vk_native_presenter.hpp"
#include <stdexcept>
#include "tls_graphics_efb_geometry.hpp"
namespace tls_vk_native {
void NativePresenter::close() noexcept {
  ready_=false;last_xfb_=VK_NULL_HANDLE;last_crop_={};addresses_={};latest_=UINT32_MAX;
  // Required order: retire all in-flight command buffers BEFORE destroying
  // their XFB images, then the swapchain, logical device, and SDL surface.
  frames_.destroy();compositor_.reset();snapshots_.destroy();swapchain_.destroy();
  device_.destroy();wsi_.destroy();
}
void NativePresenter::open(const char* title,int width,int height,bool fullscreen,
                           bool vsync,bool widescreen,int scale){
  const tls_graphics::EfbGeometry geometry(scale);
  if(ready_||device_.handle())throw std::logic_error("native Vulkan presenter already opened");
  vsync_=vsync;widescreen_=widescreen;
  try{
    wsi_.create(title,width,height,fullscreen);
    device_.create(wsi_);
    if(scale>1){
      const auto props=reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(wsi_.instance_proc()(wsi_.instance(),"vkGetPhysicalDeviceProperties"));
      if(!props)throw std::runtime_error("Vulkan image limit query unavailable");
      VkPhysicalDeviceProperties gpu{};props(device_.physical(),&gpu);
      if(uint32_t(geometry.width())>gpu.limits.maxImageDimension2D || uint32_t(geometry.height())>gpu.limits.maxImageDimension2D ||
         uint32_t(geometry.width())>gpu.limits.maxFramebufferWidth || uint32_t(geometry.height())>gpu.limits.maxFramebufferHeight ||
         uint32_t(geometry.width())>gpu.limits.maxViewportDimensions[0] || uint32_t(geometry.height())>gpu.limits.maxViewportDimensions[1])
          throw std::runtime_error("requested EFB scale exceeds Vulkan device limits");
    }
    swapchain_.create(wsi_,device_,vsync_);
    frames_.create(device_,swapchain_);
    snapshots_.create(wsi_,device_,{uint32_t(geometry.width()),uint32_t(geometry.height())});
    compositor_.bind(wsi_,device_,swapchain_);
    ready_=true;
  }catch(...){close();throw;}
}
void NativePresenter::work(const std::function<void(VkCommandBuffer)>& record,bool wait){
  if(!ready_||!record)throw std::logic_error("native GX work not ready");
  try{auto command=frames_.begin_work(device_);record(command);frames_.submit_work(device_,wait);}
  catch(...){retire();throw;}
}
void NativePresenter::capture_address(VkCommandBuffer cmd,VkImage source,uint32_t address,
                                      uint32_t x,uint32_t y,uint32_t w,uint32_t h){
  uint32_t index=UINT32_MAX;
  for(uint32_t i=0;i<addresses_.size();++i)
    if(addresses_[i].valid&&addresses_[i].address==address){index=i;break;}
  if(index==UINT32_MAX)for(uint32_t i=0;i<addresses_.size();++i)
    if(!addresses_[i].valid){index=i;break;}
  if(index==UINT32_MAX)throw std::runtime_error("native XFB address cache exhausted");
  auto& entry=snapshots_.slot(index);
  XfbCapture capture;capture.begin_frame(entry.image,snapshots_.extent(),entry.layout);
  if(!capture.capture(device_,cmd,source,x,y,w,h))throw std::runtime_error("invalid native XFB rectangle");
  entry.layout=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
  addresses_[index]={true,address,capture.crop()};latest_=index;
}
NativePresenter::FrameResult NativePresenter::present_address(uint32_t address,uint32_t lines){
  if(!ready_)throw std::logic_error("native VI presentation not ready");
  try{
    auto begin=frames_.begin(device_,swapchain_);
    auto recreate=[&]{swapchain_.recreate(wsi_,device_,vsync_);frames_.refresh_images(device_,swapchain_);
                      compositor_.bind(wsi_,device_,swapchain_);};
    if(begin.status==FrameScheduler::Status::RecreateSwapchain){recreate();return FrameResult::RecreateSwapchain;}
    if(begin.status!=FrameScheduler::Status::Ready)throw std::runtime_error("invalid VI swapchain frame");
    uint32_t selected=latest_;
    for(uint32_t i=0;i<addresses_.size();++i)if(addresses_[i].valid&&addresses_[i].address==address){selected=i;break;}
    if(selected!=UINT32_MAX&&lines){
      const auto& image=snapshots_.slot(selected);
      compositor_.record(device_,swapchain_,begin.command,begin.image,image.image,snapshots_.extent(),
        addresses_[selected].crop,image.layout,widescreen_?DisplayAspect{16,9}:DisplayAspect{4,3},lines,begin.slot);
    }else compositor_.record_clear_only(device_,swapchain_,begin.command,begin.image);
    if(frames_.submit_present(device_,swapchain_)==FrameScheduler::Status::RecreateSwapchain){recreate();return FrameResult::RecreateSwapchain;}
    return FrameResult::Presented;
  }catch(...){retire();throw;}
}
NativePresenter::FrameResult NativePresenter::frame(
    const std::function<void(VkCommandBuffer,XfbCapture&)>& record_gx, bool shared_gx_resources){
  if(!ready_||!record_gx)throw std::logic_error("native Vulkan presenter not ready");
  try{
    if(shared_gx_resources)frames_.wait_for_shared_resources();
    const auto begin=frames_.begin(device_,swapchain_);
    if(begin.status==FrameScheduler::Status::RecreateSwapchain){
      swapchain_.recreate(wsi_,device_,vsync_);
      frames_.refresh_images(device_,swapchain_);
      compositor_.bind(wsi_,device_,swapchain_);
      return FrameResult::RecreateSwapchain;
    }
    if(begin.status!=FrameScheduler::Status::Ready || begin.slot>=XfbImages::NUM_IMAGES)
      throw std::runtime_error("invalid native Vulkan frame state");
    auto& snapshot=snapshots_.slot(begin.slot);
    XfbCapture capture;
    capture.begin_frame(snapshot.image,snapshots_.extent(),snapshot.layout);
    record_gx(begin.command,capture);
    if(capture.has_image()){
      snapshot.layout=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
      last_xfb_=capture.image();last_crop_=capture.crop();
    }
    if(last_xfb_){
      compositor_.record(device_,swapchain_,begin.command,begin.image,
                         last_xfb_,snapshots_.extent(),last_crop_,
                         VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                         widescreen_?DisplayAspect{16,9}:DisplayAspect{4,3},480,begin.slot);
    }else{
      // No XFB yet (e.g. pre-title screen): present defined black, not stale
      // swapchain memory. GX work still records in its proper command order.
      compositor_.record_clear_only(device_,swapchain_,begin.command,begin.image);
    }
    const auto status=frames_.submit_present(device_,swapchain_);
    if(status==FrameScheduler::Status::RecreateSwapchain){
      swapchain_.recreate(wsi_,device_,vsync_);
      frames_.refresh_images(device_,swapchain_);
      compositor_.bind(wsi_,device_,swapchain_);
      return FrameResult::RecreateSwapchain;
    }
    return FrameResult::Presented;
  }catch(...){
    // Any submission or render exception invalidates the active frame's
    // command-buffer/fence state. Fail closed; never reuse unsignaled slots.
    // External encoder may still own resources on device_. Retire pending
    // work, but keep the device alive until its owner releases those resources.
    retire();throw;
  }
}
}
