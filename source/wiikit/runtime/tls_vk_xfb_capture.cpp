#include "tls_vk_xfb_capture.hpp"
#include <stdexcept>
namespace tls_vk_native {
namespace {
template<class T>T proc(const Device& d,const char* name){
  return reinterpret_cast<T>(d.device_proc()(d.handle(),name));
}
VkImageMemoryBarrier transition(VkImage image,VkImageLayout old,VkImageLayout now,
                                VkAccessFlags read,VkAccessFlags write){
  VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  b.oldLayout=old;b.newLayout=now;b.srcAccessMask=read;b.dstAccessMask=write;
  b.srcQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
  b.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
  b.image=image;
  b.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
  return b;
}
}
void XfbCapture::reset() noexcept {
  image_=VK_NULL_HANDLE;extent_={};layout_=VK_IMAGE_LAYOUT_UNDEFINED;
  crop_={};has_copy_=false;
}
void XfbCapture::begin_frame(VkImage image,VkExtent2D extent,VkImageLayout previous_layout){
  if(!image||!extent.width||!extent.height||
     (previous_layout!=VK_IMAGE_LAYOUT_UNDEFINED &&
      previous_layout!=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL))
    throw std::invalid_argument("XFB snapshot must be a valid transfer-capable image");
  image_=image;extent_=extent;layout_=previous_layout;has_copy_=false;crop_={};
}
bool XfbCapture::capture(const Device& device,VkCommandBuffer command,VkImage efb_source,
                         uint32_t x,uint32_t y,uint32_t width,uint32_t height){
  if(!image_||!device.handle()||!command||!efb_source||efb_source==image_)
    throw std::invalid_argument("invalid XFB copy source or destination");
  if(!width||!height||x>=extent_.width||y>=extent_.height||
     width>extent_.width-x||height>extent_.height-y)
    return false; // log invalid Wii copy without corrupting previous snapshot
  const auto barrier=proc<PFN_vkCmdPipelineBarrier>(device,"vkCmdPipelineBarrier");
  const auto copy=proc<PFN_vkCmdCopyImage>(device,"vkCmdCopyImage");
  if(!barrier||!copy)throw std::runtime_error("Vulkan XFB snapshot commands unavailable");
  // Native WiiKit EFB and Vulkan image row numbering are both top-first.
  // Match video.cpp::efb_copy and preserve the actual GX source rectangle.
  const uint32_t top=y;
  VkImageMemoryBarrier to_write=transition(image_,layout_,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                            layout_==VK_IMAGE_LAYOUT_UNDEFINED?0:VK_ACCESS_TRANSFER_READ_BIT,
                                            VK_ACCESS_TRANSFER_WRITE_BIT);
  barrier(command,layout_==VK_IMAGE_LAYOUT_UNDEFINED?VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT:
          VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,
          0,0,nullptr,0,nullptr,1,&to_write);
  VkImageCopy region{};
  region.srcSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
  region.dstSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
  region.srcOffset={int32_t(x),int32_t(top),0};
  region.dstOffset={int32_t(x),int32_t(top),0};
  region.extent={width,height,1};
  copy(command,efb_source,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,image_,
       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&region);
  auto to_read=transition(image_,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                           VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           VK_ACCESS_TRANSFER_WRITE_BIT,VK_ACCESS_TRANSFER_READ_BIT);
  barrier(command,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,
          0,0,nullptr,0,nullptr,1,&to_read);
  layout_=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
  crop_={x,top,width,height};
  has_copy_=true;
  return true;
}
}
