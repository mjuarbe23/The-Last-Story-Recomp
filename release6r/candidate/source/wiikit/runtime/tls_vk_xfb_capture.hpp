#pragma once
#include "tls_vk_present_compositor.hpp"
#include <cstdint>

namespace tls_vk_native {
// Record the Wii EFB->XFB snapshot at the exact GX copy event, BEFORE any
// post-copy EFB clear or later draw. This is an on-GPU RGBA8 snapshot of the
// EFB and keeps the latest valid XFB rectangle for presentation.
// The caller provides a distinct, device-local RGBA8 snapshot image with
// VK_IMAGE_USAGE_TRANSFER_SRC_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT and the
// same extent as the EFB source. Its resource lifetime must cover submission.
// A separate snapshot per in-flight command-buffer slot is required.
class XfbCapture final {
public:
  void begin_frame(VkImage snapshot,VkExtent2D extent,
                   VkImageLayout previous_layout=VK_IMAGE_LAYOUT_UNDEFINED);
  // x,y,w,h are Wii GX bottom-origin EFB coordinates (same as EfbEvent).
  // source is in TRANSFER_SRC_OPTIMAL at this point of the GX event stream.
  bool capture(const Device& device,VkCommandBuffer command,VkImage efb_source,
               uint32_t x,uint32_t y,uint32_t width,uint32_t height);
  bool has_image() const noexcept {return has_copy_;}
  VkImage image() const noexcept {return image_;}
  EfbCrop crop() const noexcept {return crop_;}
  void reset() noexcept;
private:
  VkImage image_=VK_NULL_HANDLE;
  VkExtent2D extent_{};
  VkImageLayout layout_=VK_IMAGE_LAYOUT_UNDEFINED;
  EfbCrop crop_{};
  bool has_copy_=false;
};
}
