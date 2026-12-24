#include "tls_vk_native_presenter.hpp"
#include "tls_6e_trace.hpp"
#include "tls_vk_cache_io.hpp"
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <stdexcept>
#include <cstdio>
#include "tls_graphics_efb_geometry.hpp"
namespace tls_vk_native {
void NativePresenter::close() noexcept {
  if(unique_present_intervals_.seen){
    auto report=[](const char* label,const tls_vk_frame_intervals::Stats& s){
      std::fprintf(stderr,"[TLS Vulkan 6D] %s: samples=%llu total_us=%llu max_us=%llu bins_le_16667_25000_33334_40000_50000_66667_100000_250000_us=",label,(unsigned long long)s.samples,(unsigned long long)s.total,(unsigned long long)s.max);
      for(auto n:s.bins)std::fprintf(stderr,"%llu,",(unsigned long long)n);std::fprintf(stderr,"\n");};
    report("unique XFB queue-present interval",unique_present_intervals_);
    report("XFB record-to-queue-present latency",capture_to_present_);
    std::fprintf(stderr,"[TLS Vulkan 6D] XFB present counts: unique=%llu repeats=%llu superseded_unpresented=%llu\n",(unsigned long long)capture_to_present_.samples,(unsigned long long)repeated_present_,(unsigned long long)superseded_capture_);
  }
  unique_present_intervals_={};capture_to_present_={};repeated_present_=superseded_capture_=0;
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
  const char* legacy=std::getenv("TLS_VK_6N_LEGACY_DRAWDONE");
  ordered_drawdone_=!(legacy&&!std::strcmp(legacy,"1"));
  try{ordered_drawdone_=ordered_drawdone_&&!std::filesystem::is_regular_file(tls_vk_cache_io::root()/"TLS_6N_DRAWDONE_DISABLED");}catch(...){}
  std::fprintf(stderr,"[TLS Vulkan 6N] DrawDone ordering: enabled=%u\n",unsigned(ordered_drawdone_));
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
void NativePresenter::work(const std::function<void(const FrameScheduler::WorkBegin&)>& record,bool wait,bool drain_first,bool ordered_completion){
  if(!ready_||!record)throw std::logic_error("native GX work not ready");
  if(ordered_completion&&!wait)throw std::logic_error("ordered completion requires completion fence");
  // Same graphics queue, explicit all-commands dependency in begin_work,
  // submit worker joined before submit, own fence waited before guest completion or host mapping.
  // No need to synchronously drain both slots BEFORE recording the readback.
  try{auto work=frames_.begin_work(device_,drain_first||(wait&&!ordered_completion));record(work);frames_.submit_work(device_,wait);}
  catch(...){retire();throw;}
}
void NativePresenter::wait_for_work(){
  if(ordered_drawdone_)frames_.wait_for_gx_completion();
  else frames_.wait_for_shared_resources();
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
  if(addresses_[index].valid&&!addresses_[index].presented)++superseded_capture_;
  addresses_[index]={true,address,capture.crop(),tls_vk_frame_intervals::Stats::Clock::now(),false,++trace_revision_};latest_=index;
  tls_6e_trace::mark("xfb_capture",trace_revision_,address);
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
      tls_6e_trace::mark("vi_selected_address",address,addresses_[selected].address);
      if(latest_!=UINT32_MAX&&selected!=latest_)
        tls_6e_trace::mark("vi_selected_older_revision",addresses_[selected].revision,addresses_[latest_].revision);
      const auto& image=snapshots_.slot(selected);
      tls_6e_trace::Scope trace("wsi_compositor",addresses_[selected].revision,address);
      compositor_.record(device_,swapchain_,begin.command,begin.image,image.image,snapshots_.extent(),
        addresses_[selected].crop,image.layout,widescreen_?DisplayAspect{16,9}:DisplayAspect{4,3},lines,begin.slot);
    }else compositor_.record_clear_only(device_,swapchain_,begin.command,begin.image);
    if(frames_.submit_present(device_,swapchain_)==FrameScheduler::Status::RecreateSwapchain){recreate();return FrameResult::RecreateSwapchain;}
    // First queue-present of a captured revision only, not repeated VI
    // retraces. CPU wall time, not scanout or GPU completion latency.
    if(selected!=UINT32_MAX&&lines){auto& entry=addresses_[selected];
      tls_6e_trace::mark(entry.presented?"xfb_repeat_present":"xfb_unique_present",entry.revision,entry.address);
      if(entry.presented)++repeated_present_;
      else {const auto now=tls_vk_frame_intervals::Stats::Clock::now();
        unique_present_intervals_.tick(now);capture_to_present_.add(uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(now-entry.captured).count()));entry.presented=true;}
    }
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
