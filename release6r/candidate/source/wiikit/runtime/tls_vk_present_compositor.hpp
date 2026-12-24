#pragma once
#include "tls_vk_swapchain.hpp"
#include "tls_vk_utility_passes.hpp"
#include <cstdint>
#include <vector>

namespace tls_vk_native {
// Native EFB->WSI transfer stage, inspired by Dolphin's EFB-to-backbuffer
// separation. No CPU readback or OpenGL calls. Must use the SAME VkDevice and
// graphics command stream that generated the persistent EFB source image.
// This alone does not bridge the old offscreen GX renderer to the new device.
struct EfbCrop {
  uint32_t x=0,y=0,width=0,height=0;
};
struct PresentationRect {uint32_t x=0,y=0,width=0,height=0;};
struct DisplayAspect {uint32_t width=4,height=3;};

class PresentCompositor final {
public:
  PresentCompositor()=default;
  PresentCompositor(const PresentCompositor&)=delete;
  PresentCompositor& operator=(const PresentCompositor&)=delete;
  // Query format blit capabilities and reset swapchain image layouts.
  // The swapchain MUST have VK_IMAGE_USAGE_TRANSFER_DST_BIT.
  void bind(const WindowSurface& wsi,const Device& device,const Swapchain& swapchain);
  void reset() noexcept;
  // Must be recorded AFTER the EFB draw/copy passes and BEFORE submit_present.
  // The caller guarantees the EFB source is on the same VkDevice and has
  // completed its last write in the current command stream or via a proper
  // inter-queue synchronization dependency.
  void record_clear_only(const Device& device,const Swapchain& swapchain,
      VkCommandBuffer command,uint32_t image_index);
  PresentationRect record(const Device& device,const Swapchain& swapchain,
      VkCommandBuffer command,uint32_t image_index,VkImage efb_image,
      VkExtent2D efb_extent,EfbCrop crop,
      VkImageLayout efb_layout=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
      DisplayAspect aspect={4,3},uint32_t vi_lines=480,uint32_t frame_slot=UINT32_MAX);
private:
  VkDevice device_=VK_NULL_HANDLE;
  VkSwapchainKHR swapchain_=VK_NULL_HANDLE;
  std::vector<VkImageLayout> layouts_;
  VkFilter filter_=VK_FILTER_NEAREST;
  UtilityPasses utility_;
};
}
