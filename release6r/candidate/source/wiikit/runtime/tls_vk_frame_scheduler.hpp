#pragma once
#include "tls_vk_swapchain.hpp"
#include "tls_vk_prepare_worker.hpp"
#include <array>
#include <vector>
namespace tls_vk_native {
// Independent two-slot GX stream and two-slot WSI ring.
// Follows Dolphin's command-buffer submission model and the Vulkan WSI acquire
// / submit / present contract. Draw recording remains the caller's job.
class FrameScheduler final {
public:
  enum class Status { Ready, RecreateSwapchain, Fatal };
  struct BeginResult {Status status;VkCommandBuffer command=VK_NULL_HANDLE;uint32_t image=UINT32_MAX;uint32_t slot=UINT32_MAX;};
  FrameScheduler()=default;
  FrameScheduler(const FrameScheduler&)=delete;
  FrameScheduler& operator=(const FrameScheduler&)=delete;
  ~FrameScheduler() noexcept;
  void create(const Device& device,const Swapchain& swapchain);
  void refresh_images(const Device& device,const Swapchain& swapchain);
  BeginResult begin(const Device& device,const Swapchain& swapchain);
  Status submit_present(const Device& device,const Swapchain& swapchain);
  static constexpr uint32_t GX_SLOTS=2;
  struct WorkBegin {VkCommandBuffer command;uint32_t slot;uint64_t serial,completed;};
  uint32_t reserve_upload_slot();
  WorkBegin begin_work(const Device& device,bool drain_first=false);
  void submit_work(const Device& device, bool wait);
  void wait_for_gx_completion();
  void wait_for_shared_resources();
  void destroy() noexcept;
private:
  static constexpr uint32_t NUM_IN_FLIGHT=2;
  struct Slot {
    VkCommandBuffer command=VK_NULL_HANDLE;
    VkSemaphore acquired=VK_NULL_HANDLE;
    VkFence fence=VK_NULL_HANDLE;
  };
  std::array<Slot,NUM_IN_FLIGHT> slots_{};
  struct WorkSlot {VkCommandBuffer command=VK_NULL_HANDLE;VkFence fence=VK_NULL_HANDLE;
    VkQueryPool timestamps=VK_NULL_HANDLE;uint64_t serial=0;};
  std::array<WorkSlot,GX_SLOTS> work_{};
  uint32_t work_index_=0,timestamp_bits_=0;
  float timestamp_period_=0.f;
  uint64_t next_serial_=1,completed_serial_=0,overlapped_=0,drains_=0,waits_=0,wait_us_=0;
  uint64_t gpu_samples_=0,gpu_us_=0,gpu_max_us_=0,gpu_slow_=0,gpu_unavailable_=0;
  bool active_work_=false,serial_mode_=false;
  tls_vk_prepare::Worker submit_worker_;
  bool async_submit_=false,pending_submit_=false;
  bool independent_fence_poll_=true;uint64_t independent_polls_=0,early_completed_=0;
  uint32_t pending_slot_=UINT32_MAX;
  uint64_t async_submits_=0,async_submit_us_=0,submit_join_us_=0;
  void finish_submit();
  void collect(WorkSlot& slot);
  void wait_work(WorkSlot& slot);
  void poll_work();
  void drain_work();
  std::vector<VkFence> image_fences_;
  uint64_t wsi_retired_associations_=0,wsi_image_waits_=0,wsi_image_wait_max_us_=0;
  // Dolphin associates present semaphores with swapchain images, not frame slots.
  // Otherwise a frame slot may recycle its semaphore while an older present waits.
  std::vector<VkSemaphore> image_rendered_;
  VkDevice device_=VK_NULL_HANDLE;
  VkCommandPool pool_=VK_NULL_HANDLE;
  uint32_t frame_=0,image_=UINT32_MAX;
  bool active_=false,suboptimal_=false;
  PFN_vkGetDeviceProcAddr proc_=nullptr;
};
}
