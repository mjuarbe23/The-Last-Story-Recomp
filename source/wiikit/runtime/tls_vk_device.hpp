#pragma once
#include "tls_vk_wsi.hpp"
#include "tls_vk_pipeline_disk_cache.hpp"
namespace tls_vk_native {
// Logical device for native SDL Vulkan presentation. Selects a graphics queue
// and a surface-compatible presentation queue (which may be a separate family).
// This intentionally does not alter the legacy offscreen Vulkan/GL bridge.
class Device final {
 public:
  Device()=default;
  Device(const Device&)=delete;
  Device& operator=(const Device&)=delete;
  ~Device() noexcept;
  void create(const WindowSurface& wsi);
  void destroy() noexcept;
  VkDevice handle() const noexcept {return device_;}
  VkPhysicalDevice physical() const noexcept {return physical_;}
  VkQueue graphics_queue() const noexcept {return graphics_queue_;}
  VkQueue present_queue() const noexcept {return present_queue_;}
  VkPipelineCache pipeline_cache() const noexcept {return pipeline_cache_;}
  float max_anisotropy() const noexcept {return max_anisotropy_;}
  uint32_t graphics_family() const noexcept {return graphics_family_;}
  uint32_t present_family() const noexcept {return present_family_;}
  PFN_vkGetDeviceProcAddr device_proc() const noexcept {return get_device_proc_;}
 private:
  VkPipelineCache pipeline_cache_=VK_NULL_HANDLE;
  tls_vk_pipeline_cache::Identity pipeline_identity_{};
  std::filesystem::path pipeline_path_;
  float max_anisotropy_=1.f;
  VkPhysicalDevice physical_=VK_NULL_HANDLE;
  VkDevice device_=VK_NULL_HANDLE;
  VkQueue graphics_queue_=VK_NULL_HANDLE;
  VkQueue present_queue_=VK_NULL_HANDLE;
  uint32_t graphics_family_=UINT32_MAX,present_family_=UINT32_MAX;
  PFN_vkGetDeviceProcAddr get_device_proc_=nullptr;
  PFN_vkDestroyDevice destroy_device_=nullptr;
  PFN_vkDeviceWaitIdle wait_idle_=nullptr;
};
}
