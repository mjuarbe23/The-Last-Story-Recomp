#include "tls_vk_swapchain.hpp"
#include <algorithm>
#include <limits>
#include <stdexcept>
#include <vector>
namespace tls_vk_native {
namespace {
template<class F>F inst(const WindowSurface& w,const char* name){
  return reinterpret_cast<F>(w.instance_proc()(w.instance(),name));
}
template<class F>F dev(const Device& d,const char* name){
  return reinterpret_cast<F>(d.device_proc()(d.handle(),name));
}
}
Swapchain::~Swapchain() noexcept {destroy();}
void Swapchain::destroy() noexcept {
  if(handle_!=VK_NULL_HANDLE && destroy_swapchain_)
    destroy_swapchain_(device_,handle_,nullptr);
  handle_=VK_NULL_HANDLE;device_=VK_NULL_HANDLE;destroy_swapchain_=nullptr;
  images_.clear();extent_={};format_=VK_FORMAT_UNDEFINED;
}
void Swapchain::create(const WindowSurface& wsi,const Device& device,bool vsync) {
  if(handle_!=VK_NULL_HANDLE)throw std::logic_error("swapchain already exists");
  build(wsi,device,vsync,VK_NULL_HANDLE);
}
void Swapchain::recreate(const WindowSurface& wsi,const Device& device,bool vsync) {
  if(handle_==VK_NULL_HANDLE){create(wsi,device,vsync);return;}
  if(device.handle()!=device_)throw std::invalid_argument("swapchain cannot change Vulkan devices");
  // The caller must retire outstanding frame submissions first. Only a resize
  // or surface recreation path may wait device-wide, never ordinary frames.
  const auto wait=dev<PFN_vkDeviceWaitIdle>(device,"vkDeviceWaitIdle");
  if(!wait||wait(device.handle())!=VK_SUCCESS)throw std::runtime_error("swapchain resize wait failed");
  build(wsi,device,vsync,handle_);
}
void Swapchain::build(const WindowSurface& wsi,const Device& device,bool vsync,VkSwapchainKHR old) {
  if(!wsi.window()||!wsi.surface()||!device.handle()||!device.device_proc())
    throw std::invalid_argument("swapchain requires native Vulkan SDL surface and GPU");
  auto get_caps=inst<PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR>(wsi,"vkGetPhysicalDeviceSurfaceCapabilitiesKHR");
  auto get_formats=inst<PFN_vkGetPhysicalDeviceSurfaceFormatsKHR>(wsi,"vkGetPhysicalDeviceSurfaceFormatsKHR");
  auto get_modes=inst<PFN_vkGetPhysicalDeviceSurfacePresentModesKHR>(wsi,"vkGetPhysicalDeviceSurfacePresentModesKHR");
  auto create_fn=dev<PFN_vkCreateSwapchainKHR>(device,"vkCreateSwapchainKHR");
  auto destroy_fn=dev<PFN_vkDestroySwapchainKHR>(device,"vkDestroySwapchainKHR");
  auto get_images=dev<PFN_vkGetSwapchainImagesKHR>(device,"vkGetSwapchainImagesKHR");
  if(!get_caps||!get_formats||!get_modes||!create_fn||!destroy_fn||!get_images)
    throw std::runtime_error("Vulkan WSI swapchain functions unavailable");
  VkSurfaceCapabilitiesKHR caps{};
  if(get_caps(device.physical(),wsi.surface(),&caps)!=VK_SUCCESS)
    throw std::runtime_error("surface capabilities unavailable");
  if(!(caps.supportedUsageFlags&VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT))
    throw std::runtime_error("surface images cannot be used as color attachments");
  // Native EFB compositing uses vkCmdBlitImage into the acquired backbuffer.
  // An SDL surface not supporting TRANSFER_DST cannot use that path safely.
  if(!(caps.supportedUsageFlags&VK_IMAGE_USAGE_TRANSFER_DST_BIT))
    throw std::runtime_error("surface images do not support Vulkan transfer destinations");
  uint32_t count=0;
  if(get_formats(device.physical(),wsi.surface(),&count,nullptr)!=VK_SUCCESS||!count||count>256)
    throw std::runtime_error("no swapchain formats");
  std::vector<VkSurfaceFormatKHR> formats(count);
  if(get_formats(device.physical(),wsi.surface(),&count,formats.data())!=VK_SUCCESS)
    throw std::runtime_error("swapchain format query failed");
  // Vulkan's single VK_FORMAT_UNDEFINED entry lets the application choose.
  VkSurfaceFormatKHR selected=formats[0];
  if(formats.size()==1 && selected.format==VK_FORMAT_UNDEFINED) {
    selected.format=VK_FORMAT_B8G8R8A8_UNORM;
    selected.colorSpace=VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
  }
  for(const auto& fmt:formats){
    if(fmt.colorSpace==VK_COLOR_SPACE_SRGB_NONLINEAR_KHR &&
       (fmt.format==VK_FORMAT_B8G8R8A8_UNORM || fmt.format==VK_FORMAT_R8G8B8A8_UNORM)) {
      selected=fmt;break;
    }
  }
  if(get_modes(device.physical(),wsi.surface(),&count,nullptr)!=VK_SUCCESS||!count||count>256)
    throw std::runtime_error("no swapchain present modes");
  std::vector<VkPresentModeKHR> modes(count);
  if(get_modes(device.physical(),wsi.surface(),&count,modes.data())!=VK_SUCCESS)
    throw std::runtime_error("swapchain present mode query failed");
  VkPresentModeKHR mode=VK_PRESENT_MODE_FIFO_KHR; // guaranteed by Vulkan WSI
  if(!vsync){
    if(std::find(modes.begin(),modes.end(),VK_PRESENT_MODE_IMMEDIATE_KHR)!=modes.end())
      mode=VK_PRESENT_MODE_IMMEDIATE_KHR;
    else if(std::find(modes.begin(),modes.end(),VK_PRESENT_MODE_MAILBOX_KHR)!=modes.end())
      mode=VK_PRESENT_MODE_MAILBOX_KHR;
  }
  uint32_t num_images=caps.minImageCount+1;
  if(caps.maxImageCount)num_images=std::min(num_images,caps.maxImageCount);
  VkExtent2D size=caps.currentExtent;
  if(size.width==UINT32_MAX){
    int w=0,h=0;SDL_GetWindowSizeInPixels(wsi.window(),&w,&h);
    if(w<=0||h<=0)throw std::runtime_error("Vulkan window is minimized");
    size.width=std::clamp<uint32_t>(uint32_t(w),caps.minImageExtent.width,caps.maxImageExtent.width);
    size.height=std::clamp<uint32_t>(uint32_t(h),caps.minImageExtent.height,caps.maxImageExtent.height);
  }
  if(size.width==0 || size.height==0)
    throw std::runtime_error("Vulkan window has zero-sized drawable");
  VkSurfaceTransformFlagBitsKHR transform=caps.currentTransform;
  if(caps.supportedTransforms&VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR)
    transform=VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
  VkCompositeAlphaFlagBitsKHR alpha=VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
  if(!(caps.supportedCompositeAlpha&alpha)){
    if(caps.supportedCompositeAlpha&VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR)
      alpha=VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR;
    else if(caps.supportedCompositeAlpha&VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR)
      alpha=VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR;
    else if(caps.supportedCompositeAlpha&VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR)
      alpha=VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
    else throw std::runtime_error("no supported surface alpha compositing mode");
  }
  const uint32_t indices[]={device.graphics_family(),device.present_family()};
  const bool split=indices[0]!=indices[1];
  VkSwapchainCreateInfoKHR info{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
  info.surface=wsi.surface();info.minImageCount=num_images;
  info.imageFormat=selected.format;info.imageColorSpace=selected.colorSpace;
  info.imageExtent=size;info.imageArrayLayers=1;
  info.imageUsage=VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
  info.imageSharingMode=split?VK_SHARING_MODE_CONCURRENT:VK_SHARING_MODE_EXCLUSIVE;
  info.queueFamilyIndexCount=split?2:0;info.pQueueFamilyIndices=split?indices:nullptr;
  info.preTransform=transform;info.compositeAlpha=alpha;info.presentMode=mode;
  info.clipped=VK_TRUE;info.oldSwapchain=old;
  VkSwapchainKHR next=VK_NULL_HANDLE;
  if(create_fn(device.handle(),&info,nullptr,&next)!=VK_SUCCESS||!next)
    throw std::runtime_error("vkCreateSwapchainKHR failed");
  uint32_t image_count=0;
  if(get_images(device.handle(),next,&image_count,nullptr)!=VK_SUCCESS||!image_count||image_count>16){
    destroy_fn(device.handle(),next,nullptr);throw std::runtime_error("swapchain image enumeration failed");
  }
  std::vector<VkImage> images(image_count);
  if(get_images(device.handle(),next,&image_count,images.data())!=VK_SUCCESS){
    destroy_fn(device.handle(),next,nullptr);throw std::runtime_error("swapchain image query failed");
  }
  // Commit only after complete replacement; failed resize keeps old intact.
  if(old!=VK_NULL_HANDLE&&destroy_swapchain_)destroy_swapchain_(device_,old,nullptr);
  handle_=next;images_=std::move(images);extent_=size;format_=selected.format;mode_=mode;
  device_=device.handle();destroy_swapchain_=destroy_fn;
}
}
