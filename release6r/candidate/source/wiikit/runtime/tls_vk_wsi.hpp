#pragma once
// Native Vulkan window/surface ownership for the independent video backend.
// Does not load OpenGL or modify video.cpp's proven OpenGL startup path.
// Requires SDL 3.2+ and the existing Vulkan SDK headers; no Vulkan import lib.
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>
#include <stdexcept>
namespace tls_vk_native {
class WindowSurface final {
public:
  WindowSurface()=default;
  WindowSurface(const WindowSurface&)=delete;
  WindowSurface& operator=(const WindowSurface&)=delete;
  WindowSurface(WindowSurface&&)=delete;
  WindowSurface& operator=(WindowSurface&&)=delete;
  ~WindowSurface() noexcept;
  void create(const char* title,int width,int height,bool fullscreen);
  void destroy() noexcept;
  SDL_Window* window() const noexcept {return window_;}
  VkInstance instance() const noexcept {return instance_;}
  VkSurfaceKHR surface() const noexcept {return surface_;}
  PFN_vkGetInstanceProcAddr instance_proc() const noexcept {return get_proc_;}
private:
  SDL_Window* window_=nullptr;
  VkInstance instance_=VK_NULL_HANDLE;
  VkSurfaceKHR surface_=VK_NULL_HANDLE;
  PFN_vkGetInstanceProcAddr get_proc_=nullptr;
  PFN_vkDestroyInstance destroy_instance_=nullptr;
};
}
