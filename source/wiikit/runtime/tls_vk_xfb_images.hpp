#pragma once
#include "tls_vk_xfb_capture.hpp"
#include <array>

namespace tls_vk_native {
// Per-in-flight-slot device-local images for pre-clear Wii XFB snapshots.
// The frame scheduler must finish waiting on the corresponding slot fence
// BEFORE an image from that slot can be written again. This object never
// changes the original OpenGL backend or the EFB renderer's GPU resources.
class XfbImages final {
public:
  static constexpr uint32_t NUM_IMAGES=8;
  struct Entry {
    VkImage image=VK_NULL_HANDLE;
    VkDeviceMemory memory=VK_NULL_HANDLE;
    VkImageLayout layout=VK_IMAGE_LAYOUT_UNDEFINED;
  };
  XfbImages()=default;
  XfbImages(const XfbImages&)=delete;
  XfbImages& operator=(const XfbImages&)=delete;
  ~XfbImages() noexcept;
  void create(const WindowSurface& wsi,const Device& device,VkExtent2D size);
  void destroy() noexcept;
  // The caller must own the frame slot after FrameScheduler::begin's fence.
  Entry& slot(uint32_t index);
  const Entry& slot(uint32_t index) const;
  VkExtent2D extent() const noexcept {return size_;}
private:
  VkDevice device_=VK_NULL_HANDLE;
  PFN_vkGetDeviceProcAddr get_=nullptr;
  std::array<Entry,NUM_IMAGES> entries_{};
  VkExtent2D size_{};
};
}
