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
  bool begin_startup_prewarm() const noexcept;
  void checkpoint_startup_wave(size_t completed) const noexcept;
  bool checkpoint_cold_cache(bool recovered_recipes=false,bool conservative=false) const noexcept;
  void finish_startup_prewarm(bool complete,bool conservative,bool saved) const noexcept;
  VkDevice handle() const noexcept {return device_;}
  VkPhysicalDevice physical() const noexcept {return physical_;}
  VkQueue graphics_queue() const noexcept {return graphics_queue_;}
  VkQueue present_queue() const noexcept {return present_queue_;}
  VkPipelineCache pipeline_cache() const noexcept {return pipeline_cache_;}
  bool texture_requirements2() const noexcept {return texture_requirements2_;}
  float max_anisotropy() const noexcept {return max_anisotropy_;}
  uint32_t timestamp_bits() const noexcept {return timestamp_bits_;}
  float timestamp_period() const noexcept {return timestamp_period_;}
  uint32_t graphics_family() const noexcept {return graphics_family_;}
  uint32_t present_family() const noexcept {return present_family_;}
  PFN_vkGetDeviceProcAddr device_proc() const noexcept {return get_device_proc_;}
 private:
  VkPipelineCache pipeline_cache_=VK_NULL_HANDLE;
  tls_vk_pipeline_cache::Identity pipeline_identity_{};
  std::filesystem::path pipeline_path_;
  bool persist_pipeline_cache(size_t& bytes) const noexcept;
  bool pipeline_cold_=false,pipeline_recovered_=false,texture_requirements2_=false;
  float max_anisotropy_=1.f, timestamp_period_=0.f;
  uint32_t timestamp_bits_=0;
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
