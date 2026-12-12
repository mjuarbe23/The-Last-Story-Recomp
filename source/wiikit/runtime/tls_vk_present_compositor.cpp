#include "tls_vk_present_compositor.hpp"
#include <algorithm>
#include <cstdint>
#include <limits>
#include <stdexcept>

namespace tls_vk_native {
namespace {
template<class T>T proc(PFN_vkGetDeviceProcAddr get,VkDevice device,const char* name){
  return reinterpret_cast<T>(get(device,name));
}
VkImageSubresourceRange color_range(){
  VkImageSubresourceRange range{};
  range.aspectMask=VK_IMAGE_ASPECT_COLOR_BIT;
  range.baseMipLevel=0;range.levelCount=1;
  range.baseArrayLayer=0;range.layerCount=1;
  return range;
}
VkImageMemoryBarrier image_barrier(VkImage image,VkImageLayout before,VkImageLayout after,
                                  VkAccessFlags previous,VkAccessFlags next){
  VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  b.srcAccessMask=previous;b.dstAccessMask=next;b.oldLayout=before;b.newLayout=after;
  b.srcQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
  b.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
  b.image=image;b.subresourceRange=color_range();
  return b;
}
PresentationRect preserve_aspect(VkExtent2D dst,DisplayAspect aspect){
  // Integer arithmetic avoids floating-rounding glitches and overflow on
  // large windows. Letterboxing respects the Wii output aspect (4:3 or 16:9),
  // not the physical XFB texture dimensions (often 640x480 in either mode).
  if(!dst.width||!dst.height||!aspect.width||!aspect.height)
    throw std::invalid_argument("cannot present zero-sized EFB or drawable");
  uint64_t w=dst.width,h=dst.height;
  if(w*aspect.height > h*aspect.width)
    w=h*aspect.width/aspect.height;
  else
    h=w*aspect.height/aspect.width;
  if(!w||!h)throw std::invalid_argument("drawable is too small for GX image");
  return {uint32_t((dst.width-w)/2),uint32_t((dst.height-h)/2),uint32_t(w),uint32_t(h)};
}
}
void PresentCompositor::reset() noexcept {
  utility_.reset();
  device_=VK_NULL_HANDLE;swapchain_=VK_NULL_HANDLE;layouts_.clear();
  filter_=VK_FILTER_NEAREST;
}
void PresentCompositor::bind(const WindowSurface& wsi,const Device& device,const Swapchain& swapchain){
  if(!wsi.instance()||!device.handle()||!device.device_proc()||!swapchain.handle()||
     !swapchain.extent().width||!swapchain.extent().height||swapchain.images().empty())
    throw std::invalid_argument("Vulkan compositor requires initialized WSI and swapchain");
  if(swapchain.format()!=VK_FORMAT_B8G8R8A8_UNORM &&
     swapchain.format()!=VK_FORMAT_R8G8B8A8_UNORM)
    throw std::runtime_error("Vulkan compositor unsupported swapchain format");
  auto get_format=reinterpret_cast<PFN_vkGetPhysicalDeviceFormatProperties>(
      wsi.instance_proc()(wsi.instance(),"vkGetPhysicalDeviceFormatProperties"));
  if(!get_format)throw std::runtime_error("Vulkan format capability query unavailable");
  VkFormatProperties source{},target{};
  get_format(device.physical(),VK_FORMAT_R8G8B8A8_UNORM,&source);
  get_format(device.physical(),swapchain.format(),&target);
  if(!(source.optimalTilingFeatures&VK_FORMAT_FEATURE_BLIT_SRC_BIT) ||
     !(target.optimalTilingFeatures&VK_FORMAT_FEATURE_BLIT_DST_BIT))
    throw std::runtime_error("Vulkan GPU lacks required optimal image blit support");
  // Only commit after all capabilities are verified. Bind after each resize.
  layouts_.assign(swapchain.images().size(),VK_IMAGE_LAYOUT_UNDEFINED);
  device_=device.handle();swapchain_=swapchain.handle();
  // Match the working GL linear presentation when the GPU supports it.
  // Vulkan requires this format feature for linear image blitting.
  filter_=(source.optimalTilingFeatures&VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT)?
          VK_FILTER_LINEAR:VK_FILTER_NEAREST;
  utility_.create(wsi,device,{swapchain.extent().width,swapchain.extent().height});
}
void PresentCompositor::record_clear_only(const Device& device,const Swapchain& swapchain,
    VkCommandBuffer command,uint32_t image_index){
  if(device.handle()!=device_||swapchain.handle()!=swapchain_||
     layouts_.size()!=swapchain.images().size()||!command||image_index>=layouts_.size())
    throw std::invalid_argument("Vulkan compositor clear-only frame invalid");
  auto get=device.device_proc();const auto handle=device.handle();
  const auto barrier=proc<PFN_vkCmdPipelineBarrier>(get,handle,"vkCmdPipelineBarrier");
  const auto clear=proc<PFN_vkCmdClearColorImage>(get,handle,"vkCmdClearColorImage");
  if(!barrier||!clear)throw std::runtime_error("Vulkan clear-only commands unavailable");
  const VkImage target=swapchain.images().at(image_index);
  auto to_write=image_barrier(target,layouts_[image_index],VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                               0,VK_ACCESS_TRANSFER_WRITE_BIT);
  barrier(command,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,
          0,0,nullptr,0,nullptr,1,&to_write);
  const auto range=color_range();VkClearColorValue black{};black.float32[3]=1.f;
  clear(command,target,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,&black,1,&range);
  auto to_present=image_barrier(target,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,VK_ACCESS_TRANSFER_WRITE_BIT,0);
  barrier(command,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
          0,0,nullptr,0,nullptr,1,&to_present);
  layouts_[image_index]=VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
}
PresentationRect PresentCompositor::record(
    const Device& device,const Swapchain& swapchain,VkCommandBuffer command,
    uint32_t image_index,VkImage efb_image,VkExtent2D efb_extent,EfbCrop crop,
    VkImageLayout efb_layout,DisplayAspect aspect,uint32_t vi_lines,uint32_t frame_slot){
  if(device.handle()!=device_||swapchain.handle()!=swapchain_||
     layouts_.size()!=swapchain.images().size())
    throw std::invalid_argument("Vulkan compositor not bound to this swapchain generation");
  if(!command||!efb_image||image_index>=layouts_.size())
    throw std::invalid_argument("Vulkan compositor command/source/image invalid");
  if(efb_layout!=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL &&
     efb_layout!=VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL)
    throw std::invalid_argument("EFB color source must be in transfer-src or color-attachment layout");
  if(crop.width==0||crop.height==0||crop.x>=efb_extent.width||crop.y>=efb_extent.height||
     crop.width>efb_extent.width-crop.x||crop.height>efb_extent.height-crop.y)
    throw std::invalid_argument("Vulkan XFB crop exceeds EFB source image");
  auto fit=preserve_aspect(swapchain.extent(),aspect);
  const auto active_height=static_cast<uint32_t>(uint64_t(fit.height)*std::min(vi_lines,480u)/480u);
  if(!active_height){record_clear_only(device,swapchain,command,image_index);return {}; }
  fit.y+=(fit.height-active_height)/2;fit.height=active_height;
  auto get=device.device_proc();auto vk_device=device.handle();
  const auto barrier=proc<PFN_vkCmdPipelineBarrier>(get,vk_device,"vkCmdPipelineBarrier");
  const auto clear=proc<PFN_vkCmdClearColorImage>(get,vk_device,"vkCmdClearColorImage");
  const auto blit=proc<PFN_vkCmdBlitImage>(get,vk_device,"vkCmdBlitImage");
  if(!barrier||!clear||!blit)
    throw std::runtime_error("Vulkan image transfer commands unavailable");
  const VkImage target=swapchain.images().at(image_index);
  if(!target||target==efb_image)
    throw std::invalid_argument("swapchain destination must be a different valid image");
  if(efb_layout==VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL){
    auto b=image_barrier(efb_image,efb_layout,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                         VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,VK_ACCESS_TRANSFER_READ_BIT);
    barrier(command,VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,
            0,0,nullptr,0,nullptr,1,&b);
  }
  // The prior PRESENT_SRC layout is externally synchronized via
  // FrameScheduler's acquire semaphore, waited at TRANSFER stage.
  auto to_transfer=image_barrier(target,layouts_[image_index],VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                  0,VK_ACCESS_TRANSFER_WRITE_BIT);
  barrier(command,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,
          0,0,nullptr,0,nullptr,1,&to_transfer);
  // Clear the entire acquired swapchain image so letterbox bars don't retain
  // stale pixels from an earlier frame. All of this is GPU-side.
  VkClearColorValue black{};black.float32[3]=1.f;
  const auto range=color_range();
  clear(command,target,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,&black,1,&range);
  // Clear and blit are both transfer writes to the same image. Enforce WAW.
  auto waw=image_barrier(target,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                         VK_ACCESS_TRANSFER_WRITE_BIT,VK_ACCESS_TRANSFER_WRITE_BIT);
  barrier(command,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,
          0,0,nullptr,0,nullptr,1,&waw);
  VkImageBlit region{};
  region.srcSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
  region.dstSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
  region.srcOffsets[0]={int32_t(crop.x),int32_t(crop.y),0};
  region.srcOffsets[1]={int32_t(crop.x+crop.width),int32_t(crop.y+crop.height),1};
  region.dstOffsets[0]={int32_t(fit.x),int32_t(fit.y),0};
  region.dstOffsets[1]={int32_t(fit.x+fit.width),int32_t(fit.y+fit.height),1};
  if(utility_.active()){
    // Match the GL staging path: letterbox before processing, FSR operates on
    // a smaller presentation image, never on the game's EFB or cached XFB.
    const auto size=utility_.input_size();const auto out=swapchain.extent();
    auto scaled=[](int32_t v,uint32_t src,uint32_t dst){return int32_t((uint64_t(v)*dst+src/2)/src);};
    VkImageBlit input=region;
    input.dstOffsets[0]={scaled(region.dstOffsets[0].x,out.width,size.w),scaled(region.dstOffsets[0].y,out.height,size.h),0};
    input.dstOffsets[1]={scaled(region.dstOffsets[1].x,out.width,size.w),scaled(region.dstOffsets[1].y,out.height,size.h),1};
    // Tiny drawable/VI combinations may round to an empty rectangle. Retain
    // the original direct path in that case, rather than recording an invalid blit.
    if(input.dstOffsets[1].x>input.dstOffsets[0].x&&input.dstOffsets[1].y>input.dstOffsets[0].y){
      const auto result=utility_.record(command,frame_slot,efb_image,input,filter_);
      VkImageBlit full{};full.srcSubresource=full.dstSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
      full.srcOffsets[1]=full.dstOffsets[1]={int32_t(out.width),int32_t(out.height),1};
      if(utility_.smaa()){full.srcOffsets[0].y=int32_t(out.height);full.srcOffsets[1].y=0;}
      blit(command,result,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,target,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&full,VK_FILTER_NEAREST);
    }else blit(command,efb_image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,target,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&region,filter_);
  }else blit(command,efb_image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
       target,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&region,filter_);
  auto present=image_barrier(target,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                             VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,VK_ACCESS_TRANSFER_WRITE_BIT,0);
  barrier(command,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
          0,0,nullptr,0,nullptr,1,&present);
  if(efb_layout==VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL){
    auto restore=image_barrier(efb_image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,efb_layout,
                               VK_ACCESS_TRANSFER_READ_BIT,VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
    barrier(command,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            0,0,nullptr,0,nullptr,1,&restore);
  }
  layouts_[image_index]=VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
  return fit;
}
}
