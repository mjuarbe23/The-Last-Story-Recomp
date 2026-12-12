#pragma once
#include "tls_vk_device.hpp"
#include <vector>
namespace tls_vk_native {
// Surface and swapchain images are distinct from the Wii EFB. Future present
// path renders/copies the selected XFB to the acquired swapchain backbuffer.
// Uses Dolphin's surface-format, present-mode, image-count and resize rules.
class Swapchain final {
 public:
  Swapchain()=default;
  Swapchain(const Swapchain&)=delete;
  Swapchain& operator=(const Swapchain&)=delete;
  ~Swapchain() noexcept;
  void create(const WindowSurface& wsi,const Device& device,bool vsync);
  void recreate(const WindowSurface& wsi,const Device& device,bool vsync);
  void destroy() noexcept;
  VkSwapchainKHR handle() const noexcept {return handle_;}
  VkExtent2D extent() const noexcept {return extent_;}
  VkFormat format() const noexcept {return format_;}
  VkPresentModeKHR mode() const noexcept {return mode_;}
  const std::vector<VkImage>& images() const noexcept {return images_;}
 private:
  void build(const WindowSurface& wsi,const Device& device,bool vsync,VkSwapchainKHR old);
  VkDevice device_=VK_NULL_HANDLE;
  VkSwapchainKHR handle_=VK_NULL_HANDLE;
  VkExtent2D extent_{};
  VkFormat format_=VK_FORMAT_UNDEFINED;
  VkPresentModeKHR mode_=VK_PRESENT_MODE_FIFO_KHR;
  std::vector<VkImage> images_;
  PFN_vkDestroySwapchainKHR destroy_swapchain_=nullptr;
};
}
