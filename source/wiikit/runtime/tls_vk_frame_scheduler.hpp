#pragma once
#include "tls_vk_swapchain.hpp"
#include <array>
#include <vector>
namespace tls_vk_native {
// Two per-frame Vulkan command buffers, fences and WSI semaphores.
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
  VkCommandBuffer begin_work(const Device& device);
  void submit_work(const Device& device, bool wait);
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
  std::vector<VkFence> image_fences_;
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
