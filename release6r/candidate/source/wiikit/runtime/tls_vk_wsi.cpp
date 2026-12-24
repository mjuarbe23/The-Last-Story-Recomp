#include "tls_vk_wsi.hpp"
#include <string>
namespace tls_vk_native {
WindowSurface::~WindowSurface() noexcept {destroy();}
void WindowSurface::destroy() noexcept {
  // SDL requires its surface destroyed BEFORE the owning SDL window.
  if(surface_!=VK_NULL_HANDLE) {
    SDL_Vulkan_DestroySurface(instance_,surface_,nullptr);surface_=VK_NULL_HANDLE;
  }
  if(instance_!=VK_NULL_HANDLE) {
    if(destroy_instance_)destroy_instance_(instance_,nullptr);
    instance_=VK_NULL_HANDLE;
  }
  if(window_){SDL_DestroyWindow(window_);window_=nullptr;}
  get_proc_=nullptr;destroy_instance_=nullptr;
}
void WindowSurface::create(const char* title,int width,int height,bool fullscreen) {
  if(window_||instance_!=VK_NULL_HANDLE||surface_!=VK_NULL_HANDLE)
    throw std::logic_error("Vulkan window already created");
  if(!title||width<=0||height<=0)throw std::invalid_argument("invalid Vulkan window options");
  try {
    // SDL3 owns Vulkan loader refcount when SDL_WINDOW_VULKAN is created.
    SDL_WindowFlags flags=SDL_WINDOW_VULKAN|SDL_WINDOW_RESIZABLE;
    if(fullscreen)flags|=SDL_WINDOW_FULLSCREEN;
    window_=SDL_CreateWindow(title,width,height,flags);
    if(!window_)throw std::runtime_error(std::string("SDL Vulkan window: ")+SDL_GetError());
    Uint32 extension_count=0;
    const char* const* extensions=SDL_Vulkan_GetInstanceExtensions(&extension_count);
    if(!extensions||!extension_count)
      throw std::runtime_error(std::string("SDL Vulkan instance extensions: ")+SDL_GetError());
    get_proc_=reinterpret_cast<PFN_vkGetInstanceProcAddr>(SDL_Vulkan_GetVkGetInstanceProcAddr());
    if(!get_proc_)throw std::runtime_error("SDL Vulkan instance proc address missing");
    const auto make_instance=reinterpret_cast<PFN_vkCreateInstance>(
        get_proc_(VK_NULL_HANDLE,"vkCreateInstance"));
    if(!make_instance)throw std::runtime_error("vkCreateInstance unavailable");
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName="The Last Story";app.apiVersion=VK_API_VERSION_1_0;
    VkInstanceCreateInfo create_info{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    create_info.pApplicationInfo=&app;
    create_info.enabledExtensionCount=extension_count;
    create_info.ppEnabledExtensionNames=extensions;
    const VkResult result=make_instance(&create_info,nullptr,&instance_);
    if(result!=VK_SUCCESS||instance_==VK_NULL_HANDLE)
      throw std::runtime_error("vkCreateInstance failed for SDL window");
    destroy_instance_=reinterpret_cast<PFN_vkDestroyInstance>(
        get_proc_(instance_,"vkDestroyInstance"));
    if(!destroy_instance_)throw std::runtime_error("vkDestroyInstance unavailable");
    if(!SDL_Vulkan_CreateSurface(window_,instance_,nullptr,&surface_))
      throw std::runtime_error(std::string("SDL Vulkan surface: ")+SDL_GetError());
  } catch(...) {destroy();throw;}
}
}
