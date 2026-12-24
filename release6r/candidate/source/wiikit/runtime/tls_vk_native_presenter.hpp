#pragma once
#include "tls_vk_xfb_images.hpp"
#include "tls_vk_frame_scheduler.hpp"
#include "tls_vk_frame_intervals.hpp"
#include <functional>
#include <array>

namespace tls_vk_native {
// Native swapchain presentation controller. A game GX renderer must record
// into the supplied Vulkan command buffer on this exact VkDevice and call
// XfbCapture::capture() for each actual Wii XFB-copy event, in order and
// BEFORE any post-copy clear. This never initializes an OpenGL context.
class NativePresenter final {
public:
  enum class FrameResult { Presented, RecreateSwapchain };
  NativePresenter()=default;
  NativePresenter(const NativePresenter&)=delete;
  NativePresenter& operator=(const NativePresenter&)=delete;
  ~NativePresenter() noexcept {close();}
  void open(const char* title,int width,int height,bool fullscreen,bool vsync,
            bool widescreen,int scale=1);
  void close() noexcept;
  // GX execution does not acquire a WSI image. All work and presents share
  // one ordered graphics queue. GX resource slots are retired by their own fences.
  bool ordered_drawdone() const noexcept{return ordered_drawdone_;}
  void work(const std::function<void(const FrameScheduler::WorkBegin&)>& record,bool wait=false,bool drain_first=false,bool ordered_completion=false);
  void capture_address(VkCommandBuffer cmd,VkImage source,uint32_t address,
                       uint32_t x,uint32_t y,uint32_t w,uint32_t h);
  FrameResult present_address(uint32_t address,uint32_t lines);
  uint32_t reserve_upload_slot(){return frames_.reserve_upload_slot();}
  void wait_for_work();
  const Device& device() const noexcept {return device_;}
  const WindowSurface& surface() const noexcept {return wsi_;}
  // Retire command buffers before a separately owned encoder is destroyed.
  void retire() noexcept {ready_=false;frames_.destroy();}
  // The renderer callback may submit GX draw/copy commands to 'command'. It
  // must NOT submit/finish the command buffer itself. The frame controller
  // preserves the last XFB snapshot when no new XFB-copy event occurs.
  FrameResult frame(const std::function<void(VkCommandBuffer,XfbCapture&)>& record_gx,
                    bool shared_gx_resources=false);
private:
  bool ordered_drawdone_=true;
  WindowSurface wsi_;
  Device device_;
  Swapchain swapchain_;
  FrameScheduler frames_;
  XfbImages snapshots_;
  PresentCompositor compositor_;
  bool ready_=false,vsync_=true,widescreen_=false;
  VkImage last_xfb_=VK_NULL_HANDLE;
  EfbCrop last_crop_{};
  struct XfbAddress {bool valid=false;uint32_t address=0;EfbCrop crop{};
    tls_vk_frame_intervals::Stats::Clock::time_point captured{};bool presented=false;uint64_t revision=0;};
  tls_vk_frame_intervals::Stats unique_present_intervals_,capture_to_present_;
  uint64_t repeated_present_=0,superseded_capture_=0,trace_revision_=0;
  std::array<XfbAddress,XfbImages::NUM_IMAGES> addresses_{};
  uint32_t latest_=UINT32_MAX;
};
}
