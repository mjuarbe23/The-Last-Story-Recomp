#include "tls_vk_xfb_images.hpp"
#include <stdexcept>
namespace tls_vk_native {
namespace {
template<class T>T dev(PFN_vkGetDeviceProcAddr get,VkDevice handle,const char* name){
  return reinterpret_cast<T>(get(handle,name));
}
}
XfbImages::~XfbImages() noexcept {destroy();}
void XfbImages::destroy() noexcept {
  if(device_&&get_){
    auto idle=dev<PFN_vkDeviceWaitIdle>(get_,device_,"vkDeviceWaitIdle");
    if(idle)idle(device_); // shutdown/recreate only; never on each frame
    auto destroy_image=dev<PFN_vkDestroyImage>(get_,device_,"vkDestroyImage");
    auto free_memory=dev<PFN_vkFreeMemory>(get_,device_,"vkFreeMemory");
    for(auto& entry:entries_){
      if(entry.image&&destroy_image)destroy_image(device_,entry.image,nullptr);
      if(entry.memory&&free_memory)free_memory(device_,entry.memory,nullptr);
    }
  }
  entries_={};size_={};device_=VK_NULL_HANDLE;get_=nullptr;
}
void XfbImages::create(const WindowSurface& wsi,const Device& device,VkExtent2D size){
  if(device_||!size.width||!size.height||size.width>4096||size.height>4096||
     !wsi.instance_proc()||!device.device_proc()||!device.handle())
    throw std::invalid_argument("invalid XFB snapshot pool creation");
  const auto get=device.device_proc();const auto handle=device.handle();
  auto memprops=reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(
      wsi.instance_proc()(wsi.instance(),"vkGetPhysicalDeviceMemoryProperties"));
  const auto create_image=dev<PFN_vkCreateImage>(get,handle,"vkCreateImage");
  const auto requirements=dev<PFN_vkGetImageMemoryRequirements>(get,handle,"vkGetImageMemoryRequirements");
  const auto allocate=dev<PFN_vkAllocateMemory>(get,handle,"vkAllocateMemory");
  const auto bind=dev<PFN_vkBindImageMemory>(get,handle,"vkBindImageMemory");
  if(!memprops||!create_image||!requirements||!allocate||!bind)
    throw std::runtime_error("Vulkan EFB/XFB image allocation functions unavailable");
  VkPhysicalDeviceMemoryProperties memory{};
  memprops(device.physical(),&memory);
  device_=handle;get_=get;size_=size;
  try{
    VkImageCreateInfo image{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    image.imageType=VK_IMAGE_TYPE_2D;image.format=VK_FORMAT_R8G8B8A8_UNORM;
    image.extent={size.width,size.height,1};image.mipLevels=1;image.arrayLayers=1;
    image.samples=VK_SAMPLE_COUNT_1_BIT;image.tiling=VK_IMAGE_TILING_OPTIMAL;
    image.usage=VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    image.sharingMode=VK_SHARING_MODE_EXCLUSIVE;image.initialLayout=VK_IMAGE_LAYOUT_UNDEFINED;
    for(auto& entry:entries_){
      if(create_image(handle,&image,nullptr,&entry.image)!=VK_SUCCESS||!entry.image)
        throw std::runtime_error("create Vulkan XFB snapshot image");
      VkMemoryRequirements req{};
      requirements(handle,entry.image,&req);
      uint32_t index=UINT32_MAX;
      for(uint32_t i=0;i<memory.memoryTypeCount && i<32;++i){
        if((req.memoryTypeBits&(1u<<i)) &&
           (memory.memoryTypes[i].propertyFlags&VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)){
          index=i;break;
        }
      }
      if(index==UINT32_MAX)throw std::runtime_error("no device-local memory for Vulkan XFB");
      VkMemoryAllocateInfo info{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
      info.allocationSize=req.size;info.memoryTypeIndex=index;
      if(allocate(handle,&info,nullptr,&entry.memory)!=VK_SUCCESS||!entry.memory)
        throw std::runtime_error("allocate Vulkan XFB image memory");
      if(bind(handle,entry.image,entry.memory,0)!=VK_SUCCESS)
        throw std::runtime_error("bind Vulkan XFB image memory");
    }
  }catch(...){destroy();throw;}
}
XfbImages::Entry& XfbImages::slot(uint32_t index){
  if(!device_||index>=NUM_IMAGES)throw std::out_of_range("invalid XFB frame slot");
  return entries_[index];
}
const XfbImages::Entry& XfbImages::slot(uint32_t index) const{
  if(!device_||index>=NUM_IMAGES)throw std::out_of_range("invalid XFB frame slot");
  return entries_[index];
}
}
