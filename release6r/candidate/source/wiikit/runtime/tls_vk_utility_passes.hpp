#pragma once
// Development-only GPU utility executor. Shared plan/kernel ownership is API neutral;
// Vulkan allocates per-fence-slot targets and executes the plan. Never samples GX EFB.
#include "tls_vk_device.hpp"
#include "tls_graphics_utility_plan.hpp"
#include "tls_vk_efb_copy_spirv.hpp"
#include <array>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
namespace tls_vk_native {
class UtilityPasses final {
    using Size=tls_graphics::utility::Size;
    using Plan=tls_graphics::utility::Plan;
    using Pass=tls_graphics::utility::Pass;
    struct Target {VkImage image{};VkDeviceMemory memory{};VkImageView view{};VkFramebuffer fb{};Size size{};};
    struct Slot {std::array<Target,6> targets{};std::array<VkDescriptorSet,3> sets{};};
    VkDevice device_{}; PFN_vkGetDeviceProcAddr get_{}; VkPipelineCache pipeline_cache_{};
    VkRenderPass renderpass_{}; VkDescriptorSetLayout set_layout_{};VkPipelineLayout pipeline_layout_{};
    VkDescriptorPool pool_{};VkSampler sampler_{};std::array<VkPipeline,7> pipelines_{};
    VkBuffer lut_staging_{};VkDeviceMemory lut_memory_{};
    std::array<Slot,2> slots_{};Plan plan_{};
    template<class T> T fn(const char* name)const {auto p=reinterpret_cast<T>(get_(device_,name));if(!p)throw std::runtime_error(name);return p;}
    static void check(VkResult r,const char* what){if(r!=VK_SUCCESS)throw std::runtime_error(what);}
    static VkImageSubresourceRange range(){return {VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};}
    void transition(VkCommandBuffer c,VkImage im,VkImageLayout before,VkImageLayout after,VkPipelineStageFlags src,VkPipelineStageFlags dst,VkAccessFlags a,VkAccessFlags b){
        VkImageMemoryBarrier x{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};x.srcAccessMask=a;x.dstAccessMask=b;x.oldLayout=before;x.newLayout=after;x.srcQueueFamilyIndex=x.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;x.image=im;x.subresourceRange=range();fn<PFN_vkCmdPipelineBarrier>("vkCmdPipelineBarrier")(c,src,dst,0,0,nullptr,0,nullptr,1,&x);
    }
    void target(Target& t,Size size,const VkPhysicalDeviceMemoryProperties& mem,VkFormat format=VK_FORMAT_R8G8B8A8_UNORM,bool attachment=true){
        t.size=size;VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};ci.imageType=VK_IMAGE_TYPE_2D;ci.format=format;ci.extent={size.w,size.h,1};ci.mipLevels=ci.arrayLayers=1;ci.samples=VK_SAMPLE_COUNT_1_BIT;ci.tiling=VK_IMAGE_TILING_OPTIMAL;ci.usage=VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_SAMPLED_BIT;if(attachment)ci.usage|=VK_IMAGE_USAGE_TRANSFER_SRC_BIT|VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;ci.sharingMode=VK_SHARING_MODE_EXCLUSIVE;
        check(fn<PFN_vkCreateImage>("vkCreateImage")(device_,&ci,nullptr,&t.image),"utility image");VkMemoryRequirements req{};fn<PFN_vkGetImageMemoryRequirements>("vkGetImageMemoryRequirements")(device_,t.image,&req);uint32_t index=UINT32_MAX;for(uint32_t i=0;i<mem.memoryTypeCount;++i)if((req.memoryTypeBits&(1u<<i))&&(mem.memoryTypes[i].propertyFlags&VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)){index=i;break;}if(index==UINT32_MAX)throw std::runtime_error("utility memory type");VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};ai.allocationSize=req.size;ai.memoryTypeIndex=index;check(fn<PFN_vkAllocateMemory>("vkAllocateMemory")(device_,&ai,nullptr,&t.memory),"utility memory");check(fn<PFN_vkBindImageMemory>("vkBindImageMemory")(device_,t.image,t.memory,0),"utility bind");
        VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};vi.image=t.image;vi.viewType=VK_IMAGE_VIEW_TYPE_2D;vi.format=ci.format;vi.subresourceRange=range();check(fn<PFN_vkCreateImageView>("vkCreateImageView")(device_,&vi,nullptr,&t.view),"utility view");if(!attachment)return;VkFramebufferCreateInfo fi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};fi.renderPass=renderpass_;fi.attachmentCount=1;fi.pAttachments=&t.view;fi.width=size.w;fi.height=size.h;fi.layers=1;check(fn<PFN_vkCreateFramebuffer>("vkCreateFramebuffer")(device_,&fi,nullptr,&t.fb),"utility framebuffer");
    }
    static constexpr VkDeviceSize area_bytes=sizeof(tls_smaa_vendor::areaTexBytes);
    static constexpr VkDeviceSize search_bytes=sizeof(tls_smaa_vendor::searchTexBytes);
    static_assert(area_bytes==AREATEX_WIDTH*AREATEX_HEIGHT*2 && search_bytes==SEARCHTEX_WIDTH*SEARCHTEX_HEIGHT && area_bytes%4==0);
    void make_lut_staging(const VkPhysicalDeviceMemoryProperties& mem){
        VkBufferCreateInfo ci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};ci.size=area_bytes+search_bytes;ci.usage=VK_BUFFER_USAGE_TRANSFER_SRC_BIT;ci.sharingMode=VK_SHARING_MODE_EXCLUSIVE;
        check(fn<PFN_vkCreateBuffer>("vkCreateBuffer")(device_,&ci,nullptr,&lut_staging_),"SMAA LUT staging buffer");
        VkMemoryRequirements req{};fn<PFN_vkGetBufferMemoryRequirements>("vkGetBufferMemoryRequirements")(device_,lut_staging_,&req);
        uint32_t index=UINT32_MAX;const VkMemoryPropertyFlags flags=VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        for(uint32_t i=0;i<mem.memoryTypeCount;++i)if((req.memoryTypeBits&(1u<<i))&&(mem.memoryTypes[i].propertyFlags&flags)==flags){index=i;break;}
        if(index==UINT32_MAX)throw std::runtime_error("SMAA coherent LUT staging unavailable");
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};ai.allocationSize=req.size;ai.memoryTypeIndex=index;
        check(fn<PFN_vkAllocateMemory>("vkAllocateMemory")(device_,&ai,nullptr,&lut_memory_),"SMAA LUT staging memory");
        check(fn<PFN_vkBindBufferMemory>("vkBindBufferMemory")(device_,lut_staging_,lut_memory_,0),"SMAA LUT staging bind");
        void* ptr{};check(fn<PFN_vkMapMemory>("vkMapMemory")(device_,lut_memory_,0,ci.size,0,&ptr),"SMAA LUT map");
        std::memcpy(ptr,tls_smaa_vendor::areaTexBytes,area_bytes);std::memcpy(static_cast<unsigned char*>(ptr)+area_bytes,tls_smaa_vendor::searchTexBytes,search_bytes);fn<PFN_vkUnmapMemory>("vkUnmapMemory")(device_,lut_memory_);
    }
    void upload_lut(VkCommandBuffer cmd,const Target& t,VkDeviceSize offset){
        // Slot fence already retired. Discard old contents and upload from immutable
        // staging. Repeat per frame so aborted command recordings cannot leave a
        // false initialized flag. Optimize to one-time upload after GPU validation.
        transition(cmd,t.image,VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,VK_ACCESS_TRANSFER_WRITE_BIT);
        VkBufferImageCopy c{};c.bufferOffset=offset;c.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};c.imageExtent={t.size.w,t.size.h,1};
        fn<PFN_vkCmdCopyBufferToImage>("vkCmdCopyBufferToImage")(cmd,lut_staging_,t.image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&c);
        transition(cmd,t.image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT);
    }
    template<class A> VkShaderModule module(const A& words){VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};ci.codeSize=words.size()*sizeof(uint32_t);ci.pCode=words.data();VkShaderModule m{};check(fn<PFN_vkCreateShaderModule>("vkCreateShaderModule")(device_,&ci,nullptr,&m),"utility shader module");return m;}
    template<class A> void pipeline(Pass pass,const A& frag){
        VkShaderModule v{},f{};auto destroy=fn<PFN_vkDestroyShaderModule>("vkDestroyShaderModule");try{v=module(tls_vk_efb_copy_spirv::utility_vert);f=module(frag);VkPipelineShaderStageCreateInfo stages[2]{};for(auto& s:stages){s.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;s.pName="main";}stages[0].stage=VK_SHADER_STAGE_VERTEX_BIT;stages[0].module=v;stages[1].stage=VK_SHADER_STAGE_FRAGMENT_BIT;stages[1].module=f;
        VkPipelineVertexInputStateCreateInfo vertex{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};ia.topology=VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};vp.viewportCount=vp.scissorCount=1;VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};rs.polygonMode=VK_POLYGON_MODE_FILL;rs.cullMode=VK_CULL_MODE_NONE;rs.frontFace=VK_FRONT_FACE_CLOCKWISE;rs.lineWidth=1.f;VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};ms.rasterizationSamples=VK_SAMPLE_COUNT_1_BIT;VkPipelineColorBlendAttachmentState ba{};ba.colorWriteMask=VK_COLOR_COMPONENT_R_BIT|VK_COLOR_COMPONENT_G_BIT|VK_COLOR_COMPONENT_B_BIT|VK_COLOR_COMPONENT_A_BIT;VkPipelineColorBlendStateCreateInfo bs{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};bs.attachmentCount=1;bs.pAttachments=&ba;VkDynamicState ds[]={VK_DYNAMIC_STATE_VIEWPORT,VK_DYNAMIC_STATE_SCISSOR};VkPipelineDynamicStateCreateInfo dyn{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};dyn.dynamicStateCount=2;dyn.pDynamicStates=ds;VkGraphicsPipelineCreateInfo pi{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};pi.stageCount=2;pi.pStages=stages;pi.pVertexInputState=&vertex;pi.pInputAssemblyState=&ia;pi.pViewportState=&vp;pi.pRasterizationState=&rs;pi.pMultisampleState=&ms;pi.pColorBlendState=&bs;pi.pDynamicState=&dyn;pi.layout=pipeline_layout_;pi.renderPass=renderpass_;pi.basePipelineIndex=-1;check(fn<PFN_vkCreateGraphicsPipelines>("vkCreateGraphicsPipelines")(device_,pipeline_cache_,1,&pi,nullptr,&pipelines_.at(unsigned(pass))),"utility pipeline");
        }catch(...){if(v)destroy(device_,v,nullptr);if(f)destroy(device_,f,nullptr);throw;}destroy(device_,v,nullptr);destroy(device_,f,nullptr);
    }
public:
    UtilityPasses()=default;UtilityPasses(const UtilityPasses&)=delete;UtilityPasses& operator=(const UtilityPasses&)=delete;
    bool active()const{return plan_.count!=0;}
    bool smaa()const{return tls_graphics::utility::uses_smaa(plan_);}
    Size input_size()const{return plan_.input;}
    // Only called after device/queue retirement (resize or shutdown).
    void reset()noexcept{
        if(device_&&get_){
#define TLS_FREE(type,name,value) if(value){auto f=reinterpret_cast<type>(get_(device_,name));if(f)f(device_,value,nullptr);}
            TLS_FREE(PFN_vkDestroyDescriptorPool,"vkDestroyDescriptorPool",pool_);
            for(auto p:pipelines_){TLS_FREE(PFN_vkDestroyPipeline,"vkDestroyPipeline",p);}
            for(auto& s:slots_)for(auto& t:s.targets){TLS_FREE(PFN_vkDestroyFramebuffer,"vkDestroyFramebuffer",t.fb);TLS_FREE(PFN_vkDestroyImageView,"vkDestroyImageView",t.view);TLS_FREE(PFN_vkDestroyImage,"vkDestroyImage",t.image);TLS_FREE(PFN_vkFreeMemory,"vkFreeMemory",t.memory);}
            TLS_FREE(PFN_vkDestroyBuffer,"vkDestroyBuffer",lut_staging_);TLS_FREE(PFN_vkFreeMemory,"vkFreeMemory",lut_memory_);
            TLS_FREE(PFN_vkDestroySampler,"vkDestroySampler",sampler_);TLS_FREE(PFN_vkDestroyPipelineLayout,"vkDestroyPipelineLayout",pipeline_layout_);TLS_FREE(PFN_vkDestroyDescriptorSetLayout,"vkDestroyDescriptorSetLayout",set_layout_);TLS_FREE(PFN_vkDestroyRenderPass,"vkDestroyRenderPass",renderpass_);
#undef TLS_FREE
        }device_={};get_={};pipeline_cache_={};renderpass_={};set_layout_={};pipeline_layout_={};pool_={};sampler_={};pipelines_={};slots_={};plan_={};lut_staging_={};lut_memory_={};
    }
    void create(const WindowSurface& wsi,const Device& dev,Size out){
        reset();auto eq=[](const char* key,const char* value){auto p=std::getenv(key);return p&&std::strcmp(p,value)==0;};
        if(!eq("TLS_VK_DEV_UTILITY","1"))return; // no default/launcher change
        tls_graphics::utility::Settings settings{};settings.fxaa=eq("TLS_FXAA","1");settings.smaa=eq("TLS_SMAA","1");settings.cas=eq("TLS_CAS","1");settings.staging=eq("TLS_POSTPROCESS_TEST","1");const char* modes[]={"Off","Ultra Quality","Quality","Balanced","Performance"};for(int i=1;i<5;++i)if(eq("TLS_FSR1_MODE",modes[i]))settings.fsr=i;
        if(auto s=std::getenv("TLS_CAS_STRENGTH")){char* end=nullptr;long n=std::strtol(s,&end,10);if(*s&&end&&!*end)settings.cas_strength=int(std::clamp(n,0L,100L));}if(auto s=std::getenv("TLS_FSR1_SHARPNESS"))settings.rcas_strength=std::clamp(std::atoi(s),0,100);
        auto p=tls_graphics::utility::make_plan(out,settings);if(!p.count)return;
        auto props=reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(wsi.instance_proc()(wsi.instance(),"vkGetPhysicalDeviceProperties"));auto memory=reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(wsi.instance_proc()(wsi.instance(),"vkGetPhysicalDeviceMemoryProperties"));auto formats=reinterpret_cast<PFN_vkGetPhysicalDeviceFormatProperties>(wsi.instance_proc()(wsi.instance(),"vkGetPhysicalDeviceFormatProperties"));if(!props||!memory||!formats)throw std::runtime_error("utility device queries unavailable");VkPhysicalDeviceProperties limits{};props(dev.physical(),&limits);VkFormatProperties format{};formats(dev.physical(),VK_FORMAT_R8G8B8A8_UNORM,&format);const VkFormatFeatureFlags required=VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT|VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT|VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT|VK_FORMAT_FEATURE_BLIT_SRC_BIT|VK_FORMAT_FEATURE_BLIT_DST_BIT;if((format.optimalTilingFeatures&required)!=required||out.w>limits.limits.maxImageDimension2D||out.h>limits.limits.maxImageDimension2D||out.w>limits.limits.maxFramebufferWidth||out.h>limits.limits.maxFramebufferHeight||out.w>limits.limits.maxViewportDimensions[0]||out.h>limits.limits.maxViewportDimensions[1]||uint64_t(out.w)*out.h*4*2*(p.count+1)>512ull*1024*1024)throw std::runtime_error("utility image capabilities/budget exceeded");
        VkPhysicalDeviceMemoryProperties mem{};memory(dev.physical(),&mem);device_=dev.handle();pipeline_cache_=dev.pipeline_cache();get_=dev.device_proc();plan_=p;
        try{
        if(smaa()){
            for(auto f:{VK_FORMAT_R8G8_UNORM,VK_FORMAT_R8_UNORM}){VkFormatProperties lut{};formats(dev.physical(),f,&lut);constexpr auto req=VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT|VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;if((lut.optimalTilingFeatures&req)!=req)throw std::runtime_error("SMAA LUT format unavailable");}
            make_lut_staging(mem);
        }
        VkAttachmentDescription ad{};ad.format=VK_FORMAT_R8G8B8A8_UNORM;ad.samples=VK_SAMPLE_COUNT_1_BIT;ad.loadOp=smaa()?VK_ATTACHMENT_LOAD_OP_CLEAR:VK_ATTACHMENT_LOAD_OP_DONT_CARE;ad.storeOp=VK_ATTACHMENT_STORE_OP_STORE;ad.stencilLoadOp=VK_ATTACHMENT_LOAD_OP_DONT_CARE;ad.stencilStoreOp=VK_ATTACHMENT_STORE_OP_DONT_CARE;ad.initialLayout=VK_IMAGE_LAYOUT_UNDEFINED;ad.finalLayout=VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;VkAttachmentReference ar{0,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};VkSubpassDescription sub{};sub.pipelineBindPoint=VK_PIPELINE_BIND_POINT_GRAPHICS;sub.colorAttachmentCount=1;sub.pColorAttachments=&ar;VkRenderPassCreateInfo rp{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};rp.attachmentCount=1;rp.pAttachments=&ad;rp.subpassCount=1;rp.pSubpasses=&sub;check(fn<PFN_vkCreateRenderPass>("vkCreateRenderPass")(device_,&rp,nullptr,&renderpass_),"utility renderpass");
        std::array<VkDescriptorSetLayoutBinding,3> b{};for(uint32_t j=0;j<3;++j)b[j]={j,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr};VkDescriptorSetLayoutCreateInfo sl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};sl.bindingCount=3;sl.pBindings=b.data();check(fn<PFN_vkCreateDescriptorSetLayout>("vkCreateDescriptorSetLayout")(device_,&sl,nullptr,&set_layout_),"utility descriptor layout");VkPushConstantRange push{VK_SHADER_STAGE_FRAGMENT_BIT,0,16};VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};pl.setLayoutCount=1;pl.pSetLayouts=&set_layout_;pl.pushConstantRangeCount=1;pl.pPushConstantRanges=&push;check(fn<PFN_vkCreatePipelineLayout>("vkCreatePipelineLayout")(device_,&pl,nullptr,&pipeline_layout_),"utility pipeline layout");VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};si.magFilter=si.minFilter=VK_FILTER_LINEAR;si.mipmapMode=VK_SAMPLER_MIPMAP_MODE_NEAREST;si.addressModeU=si.addressModeV=si.addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;check(fn<PFN_vkCreateSampler>("vkCreateSampler")(device_,&si,nullptr,&sampler_),"utility sampler");VkDescriptorPoolSize ps{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,p.count*2*3};VkDescriptorPoolCreateInfo dp{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};dp.maxSets=p.count*2;dp.poolSizeCount=1;dp.pPoolSizes=&ps;check(fn<PFN_vkCreateDescriptorPool>("vkCreateDescriptorPool")(device_,&dp,nullptr,&pool_),"utility descriptor pool");
        for(auto& s:slots_){
            target(s.targets[0],p.input,mem);
            for(unsigned i=0;i<p.count;++i)target(s.targets[i+1],p.steps[i].output,mem);
            if(smaa()){target(s.targets[4],{AREATEX_WIDTH,AREATEX_HEIGHT},mem,VK_FORMAT_R8G8_UNORM,false);target(s.targets[5],{SEARCHTEX_WIDTH,SEARCHTEX_HEIGHT},mem,VK_FORMAT_R8_UNORM,false);}
            for(unsigned i=0;i<p.count;++i){
                VkDescriptorSetAllocateInfo a{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};a.descriptorPool=pool_;a.descriptorSetCount=1;a.pSetLayouts=&set_layout_;check(fn<PFN_vkAllocateDescriptorSets>("vkAllocateDescriptorSets")(device_,&a,&s.sets[i]),"utility descriptor");
                auto inputs=tls_graphics::utility::sampled_targets(p.steps[i].pass,i);
                std::array<VkDescriptorImageInfo,3> images{};std::array<VkWriteDescriptorSet,3> writes{};
                for(uint32_t j=0;j<3;++j){images[j]={sampler_,s.targets.at(inputs[j]).view,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};writes[j]={VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};writes[j].dstSet=s.sets[i];writes[j].dstBinding=j;writes[j].descriptorCount=1;writes[j].descriptorType=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;writes[j].pImageInfo=&images[j];}
                fn<PFN_vkUpdateDescriptorSets>("vkUpdateDescriptorSets")(device_,uint32_t(writes.size()),writes.data(),0,nullptr);
            }
        }
        for(unsigned i=0;i<p.count;++i)switch(p.steps[i].pass){case Pass::FXAA:pipeline(Pass::FXAA,tls_vk_efb_copy_spirv::utility_fxaa);break;case Pass::CAS:pipeline(Pass::CAS,tls_vk_efb_copy_spirv::utility_cas);break;case Pass::EASU:pipeline(Pass::EASU,tls_vk_efb_copy_spirv::utility_easu);break;case Pass::RCAS:pipeline(Pass::RCAS,tls_vk_efb_copy_spirv::utility_rcas);break;case Pass::SMAA_EDGE:pipeline(Pass::SMAA_EDGE,tls_vk_efb_copy_spirv::utility_smaa_edge);break;case Pass::SMAA_WEIGHT:pipeline(Pass::SMAA_WEIGHT,tls_vk_efb_copy_spirv::utility_smaa_weight);break;case Pass::SMAA_BLEND:pipeline(Pass::SMAA_BLEND,tls_vk_efb_copy_spirv::utility_smaa_blend);break;}
        }catch(...){reset();throw;}
    }
    // Called after the scheduler has waited on this exact slot's fence.
    VkImage record(VkCommandBuffer cmd,uint32_t slot,VkImage source,VkImageBlit region,VkFilter filter){
        if(!active()||slot>=slots_.size()||!source)throw std::invalid_argument("utility frame slot");auto& s=slots_[slot];auto& input=s.targets[0];auto r=range();
        if(smaa()){upload_lut(cmd,s.targets[4],0);upload_lut(cmd,s.targets[5],area_bytes);region.dstOffsets[0].y=tls_graphics::utility::smaa_y(region.dstOffsets[0].y,input.size.h);region.dstOffsets[1].y=tls_graphics::utility::smaa_y(region.dstOffsets[1].y,input.size.h);}
        transition(cmd,input.image,VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,VK_ACCESS_TRANSFER_WRITE_BIT);VkClearColorValue black{};black.float32[3]=1;fn<PFN_vkCmdClearColorImage>("vkCmdClearColorImage")(cmd,input.image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,&black,1,&r);transition(cmd,input.image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT,VK_ACCESS_TRANSFER_WRITE_BIT);fn<PFN_vkCmdBlitImage>("vkCmdBlitImage")(cmd,source,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,input.image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&region,filter);transition(cmd,input.image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT);
        for(unsigned i=0;i<plan_.count;++i){auto& dst=s.targets[i+1];auto pass=plan_.steps[i].pass;VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};begin.renderPass=renderpass_;begin.framebuffer=dst.fb;begin.renderArea.extent={dst.size.w,dst.size.h};VkClearValue zero{};if(smaa()){begin.clearValueCount=1;begin.pClearValues=&zero;}fn<PFN_vkCmdBeginRenderPass>("vkCmdBeginRenderPass")(cmd,&begin,VK_SUBPASS_CONTENTS_INLINE);VkViewport vp{0,0,float(dst.size.w),float(dst.size.h),0,1};VkRect2D rect{{0,0},{dst.size.w,dst.size.h}};fn<PFN_vkCmdSetViewport>("vkCmdSetViewport")(cmd,0,1,&vp);fn<PFN_vkCmdSetScissor>("vkCmdSetScissor")(cmd,0,1,&rect);fn<PFN_vkCmdBindPipeline>("vkCmdBindPipeline")(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,pipelines_.at(unsigned(pass)));fn<PFN_vkCmdBindDescriptorSets>("vkCmdBindDescriptorSets")(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,pipeline_layout_,0,1,&s.sets[i],0,nullptr);auto params=tls_graphics::utility::parameters(pass,s.targets[i].size,dst.size,plan_);if(params.bytes)fn<PFN_vkCmdPushConstants>("vkCmdPushConstants")(cmd,pipeline_layout_,VK_SHADER_STAGE_FRAGMENT_BIT,0,params.bytes,params.words.data());fn<PFN_vkCmdDraw>("vkCmdDraw")(cmd,3,1,0,0);fn<PFN_vkCmdEndRenderPass>("vkCmdEndRenderPass")(cmd);bool last=i+1==plan_.count;transition(cmd,dst.image,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,last?VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL:VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,last?VK_PIPELINE_STAGE_TRANSFER_BIT:VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,last?VK_ACCESS_TRANSFER_READ_BIT:VK_ACCESS_SHADER_READ_BIT);}
        return s.targets[plan_.count].image;
    }
};
}
