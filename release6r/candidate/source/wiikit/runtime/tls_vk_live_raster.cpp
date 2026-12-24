// The Last Story - experimental Vulkan in-process offscreen GX raster, Stage 7.
// The live, XF-projected GX vertex buffer is the input. Rasterization is Vulkan;
// the game is STILL presented by OpenGL. Placeholder texture, not Wii TEV.
// Uses only Vulkan 1.0 dispatch; no Vulkan headers, SDK or runtime downloads.
#include "tls_vk_live_raster.hpp"
#include "tls_6e_trace.hpp"
#include "tls_vk_readback_6h.hpp"
#include "tls_vk_upload_arena_6i.hpp"
#include "tls_vk_texture_pool_6l.hpp"
#include "tls_vk_spirv.hpp"
#include "tls_vk_alpha_spirv.hpp"
#include "tls_vk_depth_spirv.hpp"
#include "tls_vk_tev_spirv.hpp"
#include "tls_vk_efb_copy_spirv.hpp"
#include "tls_vk_efb_revision_cache.hpp"
#include "tls_vk_efb_prewarm_6m.hpp"
#include "tls_vk_efb_memory_6n.hpp"
#include "tls_vk_xfb_crop.hpp"
#include "tls_vk_pe_state.hpp"
#include "tls_vk_descriptor_reuse.hpp"
#include "tls_vk_batch_limits.hpp"
#include "tls_vk_depth_coverage.hpp"
#include "tls_vk_frame_intervals.hpp"
#include "tls_vk_upload_worker.hpp"
#include "tls_vk_prepare_worker.hpp"
#include "tls_vk_draw_run.hpp"
#include "tls_graphics_texture.hpp"
#include "tls_graphics_msaa.hpp"
#include "tls_graphics_bloom.hpp"
#include "tls_graphics_dof.hpp"
#include "tls_graphics_scene_guard.hpp"
#include "tls_ssao_runtime_mode.hpp"
#include "tls_graphics_selfshadow_shaders.hpp"
#include "tls_graphics_efb_geometry.hpp"
#include "tls_graphics_render_state.hpp"
#include "tls_vk_gx_projection.hpp"
#include "tls_vk_draw_prepare.hpp"
#include <functional>
#include <chrono>
#include <fstream>
#include <iomanip>
#ifdef TLS_NATIVE_VULKAN
#include "tls_vk_native_gx_renderer.hpp"
#include "tls_vk_pipeline_recipes.hpp"
#include "tls_vk_startup_workers.hpp"
#include "tls_vk_pipeline_lookahead.hpp"
#include <set>
#include <map>
#endif
#include <algorithm>
#include <cstdlib>
#include <cmath>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include "tls_vk_mip_chain.hpp"
#include <memory>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>
#include <unordered_map>
#include <unordered_set>

namespace tls_vk_live_raster { namespace {
using H=void*; using U=uint32_t; using Sz=uint64_t; using R=int32_t; using F=float;
#define ST(x) struct x
ST(Extent3) {U w,h,d;}; ST(Extent2) {U w,h;};
ST(Offset2) {int32_t x,y;}; ST(Offset3) {int32_t x,y,z;};
ST(Rect2) {Offset2 o;Extent2 e;};
ST(SubRange) {U aspect,baseMip,levelCount,baseLayer,layerCount;};
ST(SubLayers) {U aspect,mip,baseLayer,layerCount;};
ST(MemType) {U flags,heapIndex;}; ST(MemHeap) {Sz size;U flags,pad;};
ST(MemProps) {U typeCount; MemType types[32]; U heapCount; MemHeap heaps[16];};
ST(MemReq) {Sz size,align;U bits,pad;};
// Vulkan 1.0 + optional KHR requirements2/dedicated allocation pair.
// Explicit x64 ABI, verified against the pinned SDK in the native build.
ST(ImageReq2Info) {U s;const void* next;H image;};
ST(DedicatedReq) {U s;void* next;U prefers,requires_dedicated;};
ST(MemReq2) {U s;void* next;MemReq requirements;};
ST(DedicatedAlloc) {U s;const void* next;H image,buffer;};
ST(MemAlloc) {U s;const void* next;Sz size;U type;};
ST(BufferInfo) {U s;const void* next;U flags;Sz size;U usage,sharing,queueCount;const U* queues;};
ST(ImageInfo) {U s;const void* next;U flags,imageType,format;Extent3 extent;U mips,layers,samples,tiling,usage,sharing,queueCount;const U* queues;U initial;};
ST(Components) {U r,g,b,a;};
ST(ImageViewInfo) {U s;const void* next;U flags;H image;U type,format;Components comp;SubRange range;};
ST(SamplerInfo) {U s;const void* next;U flags,mag,min,mipmap,addressU,addressV,addressW;F mipBias;U anisotropy;F maxAnisotropy;U compareEnable,compareOp;F minLod,maxLod;U border,unnormalized;};
ST(ShaderInfo) {U s;const void* next;U flags;size_t bytes;const U* words;};
ST(DescBinding) {U binding,type,count,stages;const H* immutable;};
ST(DescLayoutInfo) {U s;const void* next;U flags,count;const DescBinding* bindings;};
ST(DescPoolSize) {U type,count;};
ST(DescPoolInfo) {U s;const void* next;U flags,maxSets,count;const DescPoolSize* sizes;};
ST(DescAlloc) {U s;const void* next;H pool;U count;const H* layouts;};
ST(DescImage) {H sampler,view;U layout;};
ST(DescWrite) {U s;const void* next;H set;U binding,arrayElement,count,type;const DescImage* images;const void* buffers;const void* texelViews;};
ST(PipelineLayoutInfo) {U s;const void* next;U flags,count;const H* layouts;U pushCount;const void* pushRanges;};
ST(PushRange) {U stage,offset,size;};
ST(AlphaPush) {F reference0,reference1;int32_t comp0,comp1,logic;};
// Vulkan 1.0 depth/stencil and clear structures.
ST(StencilOp) {U fail,pass,depthFail,compare,compareMask,writeMask,reference;};
ST(DepthStencilInfo) {U s;const void* next;U flags,test,write,compare,bounds,stencil;StencilOp front,back;F minDepth,maxDepth;};
ST(ClearDepthStencil) {F depth;U stencil;};
static_assert(sizeof(PushRange)==12 && sizeof(AlphaPush)==20,"Vulkan GX alpha ABI");
static_assert(sizeof(DepthStencilInfo)==104 && sizeof(ClearDepthStencil)==8,"Vulkan depth ABI");
ST(Attachment) {U flags,format,samples,load,store,stencilLoad,stencilStore,initial,final;};
ST(AttachmentRef) {U attachment,layout;};
ST(Subpass) {U flags,bindPoint,inputCount;const AttachmentRef* inputs;U colorCount;const AttachmentRef* colors;const AttachmentRef* resolves;const AttachmentRef* depth;U preserveCount;const U* preserves;};
ST(RenderPassInfo) {U s;const void* next;U flags,count;const Attachment* attachments;U subpasses;const Subpass* subpass;U depCount;const void* deps;};
ST(FrameInfo) {U s;const void* next;U flags;H pass;U count;const H* views;U width,height,layers;};
ST(StageInfo) {U s;const void* next;U flags,stage;H module;const char* name;const void* specialization;};
ST(VertexBinding) {U binding,stride,inputRate;};
ST(VertexAttrib) {U loc,binding,format,offset;};
ST(VertexInput) {U s;const void* next;U flags,bindingCount;const VertexBinding* bindings;U attribCount;const VertexAttrib* attribs;};
ST(InputAssembly) {U s;const void* next;U flags,topology,restart;};
ST(Viewport) {F x,y,width,height,minDepth,maxDepth;};
ST(ViewportState) {U s;const void* next;U flags,count;const Viewport* viewports;U scissorCount;const Rect2* scissors;};
ST(Raster) {U s;const void* next;U flags,depthClamp,discard,polygon,cull,frontFace,depthBias;F constant,clamp,slope,lineWidth;};
ST(Multisample) {U s;const void* next;U flags,samples,sampleShading;F minSample;const U* mask;U alphaToCoverage,alphaToOne;};
ST(ColorAttachment) {U blend,srcColor,dstColor,colorOp,srcAlpha,dstAlpha,alphaOp,mask;};
ST(ColorBlend) {U s;const void* next;U flags,logicEnable,logicOp,attachmentCount;const ColorAttachment* attachments;F constants[4];};
ST(DynamicStateInfo) {U s;const void* next;U flags,count;const U* states;};
ST(GraphicsPipeline) {U s;const void* next;U flags,stages;const StageInfo* stageInfo;const VertexInput* vertex;const InputAssembly* assembly;const void* tess;const ViewportState* viewports;const Raster* raster;const Multisample* multisample;const void* depth;const ColorBlend* blend;const void* dynamic;H layout,pass;U subpass;H base;int32_t baseIndex;};
ST(CommandPoolInfo) {U s;const void* next;U flags,family;};
ST(CmdAllocInfo) {U s;const void* next;H pool;U level,count;};
ST(CmdBeginInfo) {U s;const void* next;U flags;const void* inherit;};
ST(ClearColor) {F rgba[4];};
ST(RenderPassBegin) {U s;const void* next;H pass,frame;Rect2 area;U clearCount;const ClearColor* clears;};
ST(MemoryBarrier) {U s;const void* next;U srcAccess,dstAccess;};
ST(ImageBarrier) {U s;const void* next;U srcAccess,dstAccess,oldLayout,newLayout,srcQueue,dstQueue;H image;SubRange range;};
ST(BufferImageCopy) {Sz offset;U rowLength,imageHeight;SubLayers sub;Offset3 offsetImage;Extent3 extent;};
ST(ImageBlit) {SubLayers src;Offset3 srcOffsets[2];SubLayers dst;Offset3 dstOffsets[2];};
ST(ClearAttachment) {U aspect;U attachment;ClearColor value;};
ST(ClearRect) {Rect2 rect;U baseLayer;U layerCount;};
ST(Submit) {U s;const void* next;U waits;const H* waitSems;const U* waitStages;U count;const H* commands;U signalCount;const H* signals;};
#undef ST
static_assert(sizeof(H)==8,"Stage 7 is for x64 dev only");
static_assert(sizeof(MemProps)==520,"Vulkan memory properties ABI");
static_assert(sizeof(ImageReq2Info)==24&&sizeof(DedicatedReq)==24&&sizeof(MemReq2)==40&&sizeof(DedicatedAlloc)==32);
#ifdef TLS_NATIVE_VULKAN
static_assert(sizeof(ImageReq2Info)==sizeof(VkImageMemoryRequirementsInfo2)&&
              sizeof(DedicatedReq)==sizeof(VkMemoryDedicatedRequirements)&&
              sizeof(MemReq2)==sizeof(VkMemoryRequirements2)&&
              sizeof(DedicatedAlloc)==sizeof(VkMemoryDedicatedAllocateInfo));
static_assert(offsetof(MemReq2,requirements)==offsetof(VkMemoryRequirements2,memoryRequirements)&&
              offsetof(DedicatedReq,requires_dedicated)==offsetof(VkMemoryDedicatedRequirements,requiresDedicatedAllocation));
#endif
static_assert(sizeof(ImageInfo)==88 && sizeof(BufferInfo)==56 && sizeof(MemAlloc)==32,"Vulkan resource ABI");
static_assert(sizeof(GraphicsPipeline)==144 && sizeof(DescWrite)==64,"Vulkan pipeline/descriptor ABI");
// All sizes below were compared against the ctypes Vulkan layout of the
// working Stage 5B pipeline on the same 64-bit ABI.
static_assert(sizeof(ImageViewInfo)==80 && sizeof(SamplerInfo)==80 && sizeof(ShaderInfo)==40);
static_assert(sizeof(Subpass)==72 && sizeof(RenderPassInfo)==64 && sizeof(FrameInfo)==64);
static_assert(sizeof(Raster)==64 && sizeof(VertexInput)==48 && sizeof(ColorBlend)==56);
static_assert(sizeof(DynamicStateInfo)==32);
static_assert(sizeof(ImageBarrier)==72 && sizeof(Submit)==72 && sizeof(BufferImageCopy)==56);
static_assert(sizeof(ImageBlit)==80 && sizeof(ClearAttachment)==24 && sizeof(ClearRect)==24);
constexpr U FMT_RGBA8=37, FMT_D32_SFLOAT=126, IMG_COLOR=16, IMG_DEPTH=32, IMG_TX_DST=2, IMG_TX_SRC=1;
constexpr U LAYOUT_UNDEF=0,LAYOUT_COLOR=2,LAYOUT_DEPTH=3,LAYOUT_DEPTH_READ_ONLY=4,LAYOUT_TRANSFER_SRC=6,LAYOUT_TRANSFER_DST=7,LAYOUT_SHADER=5;
constexpr U ACCESS_COLOR=0x100,ACCESS_DEPTH_WRITE=0x400,ACCESS_TRANSFER_READ=0x800,ACCESS_TRANSFER_WRITE=0x1000,ACCESS_SHADER_READ=0x20;
constexpr U TOP=1,DEPTH_STAGE=0x300,COLOR_STAGE=0x400,TRANSFER_STAGE=0x1000,FRAGMENT_STAGE=0x80;
constexpr U VK_HOST_VISIBLE=2,VK_HOST_COHERENT=4;
constexpr U Q_IGNORED=0xFFFFFFFFu;
constexpr U WIDTH=tls_graphics::EFB_W,HEIGHT=tls_graphics::EFB_H;

struct Api {
    H inst{},physical{},dev{},queue{};
    void*(*get)(H,const char*){};
    H pipeline_cache{};
    template<typename T> T addr(const char* name) const {
        void* fn=get ? get(inst,name):nullptr;
        if(!fn) throw std::runtime_error(std::string("Missing Vulkan command: ")+name);
        return reinterpret_cast<T>(fn);
    }
    template<typename T> T devaddr(const char* name) const {
        auto gd=addr<void*(*)(H,const char*)>("vkGetDeviceProcAddr");
        void* fn=gd(dev,name);
        if(!fn) throw std::runtime_error(std::string("Missing device Vulkan command: ")+name);
        return reinterpret_cast<T>(fn);
    }
    template<typename Fn,typename... Args> void ok(const char* name,Args... args) const {
        auto fn=devaddr<Fn>(name);
        tls_6e_trace::Scope driver_trace(name,0,0,500);
        R result=fn(args...);
        if(result!=0) throw std::runtime_error(std::string(name)+" returned "+std::to_string(result));
    }
};

struct Res {
    Api& vk;
    H vertex{},vertexMem{},texture{},textureMem{},view{},sampler{},texStage{},texStageMem{},output{},outputMem{},outputView{},readback{},readbackMem{};
    H depth{},depthMem{},depthView{};
    H msColor{},msColorMem{},msColorView{},msDepth{},msDepthMem{},msDepthView{};
    // Defined sampling result for a genuinely unbound GX texture unit.
    H blackTexture{},blackMemory{},blackView{},blackStage{},blackStageMem{};
    H setLayout{},poolDesc{},descSet{},pipelineLayout{},pass{},frame{},vs{},fs{},pipe{},pipeBlend{},commandPool{},command{};
    explicit Res(Api& a):vk(a){}
    ~Res() noexcept { try {
        if(!vk.dev)return;
        // A single synchronous draw. On failures, wait before reclaiming resources.
        if (auto wait=vk.devaddr<R(*)(H)>("vkDeviceWaitIdle")) wait(vk.dev);
        auto db=vk.devaddr<void(*)(H,H,const void*)>("vkDestroyBuffer");
        auto di=vk.devaddr<void(*)(H,H,const void*)>("vkDestroyImage");
        auto dm=vk.devaddr<void(*)(H,H,const void*)>("vkFreeMemory");
        auto dv=vk.devaddr<void(*)(H,H,const void*)>("vkDestroyImageView");
        auto ds=vk.devaddr<void(*)(H,H,const void*)>("vkDestroySampler");
        auto dsl=vk.devaddr<void(*)(H,H,const void*)>("vkDestroyDescriptorSetLayout");
        auto dp=vk.devaddr<void(*)(H,H,const void*)>("vkDestroyDescriptorPool");
        auto dpl=vk.devaddr<void(*)(H,H,const void*)>("vkDestroyPipelineLayout");
        auto drp=vk.devaddr<void(*)(H,H,const void*)>("vkDestroyRenderPass");
        auto df=vk.devaddr<void(*)(H,H,const void*)>("vkDestroyFramebuffer");
        auto dsm=vk.devaddr<void(*)(H,H,const void*)>("vkDestroyShaderModule");
        auto dgp=vk.devaddr<void(*)(H,H,const void*)>("vkDestroyPipeline");
        auto dcp=vk.devaddr<void(*)(H,H,const void*)>("vkDestroyCommandPool");
        if(commandPool)dcp(vk.dev,commandPool,nullptr);
        if(pipe)dgp(vk.dev,pipe,nullptr);if(pipeBlend)dgp(vk.dev,pipeBlend,nullptr);
        if(vs)dsm(vk.dev,vs,nullptr);if(fs)dsm(vk.dev,fs,nullptr);
        if(frame)df(vk.dev,frame,nullptr);if(pass)drp(vk.dev,pass,nullptr);
        if(pipelineLayout)dpl(vk.dev,pipelineLayout,nullptr);
        if(poolDesc)dp(vk.dev,poolDesc,nullptr);
        if(setLayout)dsl(vk.dev,setLayout,nullptr);
        if(sampler)ds(vk.dev,sampler,nullptr);
        if(view)dv(vk.dev,view,nullptr);if(outputView)dv(vk.dev,outputView,nullptr);
        if(depthView)dv(vk.dev,depthView,nullptr);
        if(msColorView)dv(vk.dev,msColorView,nullptr);if(msDepthView)dv(vk.dev,msDepthView,nullptr);
        if(blackView)dv(vk.dev,blackView,nullptr);
        if(vertex)db(vk.dev,vertex,nullptr);if(texStage)db(vk.dev,texStage,nullptr);
        if(readback)db(vk.dev,readback,nullptr);
        if(blackStage)db(vk.dev,blackStage,nullptr);
        if(texture)di(vk.dev,texture,nullptr);if(output)di(vk.dev,output,nullptr);
        if(depth)di(vk.dev,depth,nullptr);
        if(msColor)di(vk.dev,msColor,nullptr);if(msDepth)di(vk.dev,msDepth,nullptr);
        if(blackTexture)di(vk.dev,blackTexture,nullptr);
        if(vertexMem)dm(vk.dev,vertexMem,nullptr);if(texStageMem)dm(vk.dev,texStageMem,nullptr);
        if(readbackMem)dm(vk.dev,readbackMem,nullptr);
        if(textureMem)dm(vk.dev,textureMem,nullptr);if(outputMem)dm(vk.dev,outputMem,nullptr);
        if(depthMem)dm(vk.dev,depthMem,nullptr);
        if(msColorMem)dm(vk.dev,msColorMem,nullptr);if(msDepthMem)dm(vk.dev,msDepthMem,nullptr);
        if(blackStageMem)dm(vk.dev,blackStageMem,nullptr);
        if(blackMemory)dm(vk.dev,blackMemory,nullptr);
    } catch (...) { /* device destruction releases remaining handles; GL is unaffected */ }
    }
};

U alloc_mem(Api& vk, const MemReq& req, U flags,H& mem,U preferred=0){
    tls_6e_trace::Scope allocation_trace("6h_memory_allocate",req.size,flags,100);
    MemProps props{};
    auto fp=vk.addr<void(*)(H,MemProps*)>("vkGetPhysicalDeviceMemoryProperties");
    fp(vk.physical,&props);
    for(unsigned pass=0;pass<(preferred?2u:1u);++pass){
        const U required=flags|(pass?0u:preferred);
        for(U i=0;i<props.typeCount && i<32;i++) if((req.bits&(1u<<i))&&(props.types[i].flags&required)==required){
            MemAlloc ai{5,nullptr,req.size,i};
            // A preferred heap may be unavailable despite advertised support.
            // Do not change required coherence; fall back to original selection.
            if(preferred&&!pass){
                const R rc=vk.devaddr<R(*)(H,const MemAlloc*,const void*,H*)>("vkAllocateMemory")(vk.dev,&ai,nullptr,&mem);
                if(rc!=0){mem=nullptr;continue;}
                tls_6e_trace::mark("6i_readback_memory_type",i,props.types[i].flags);return i;
            }
            vk.ok<R(*)(H,const MemAlloc*,const void*,H*)>("vkAllocateMemory",vk.dev,&ai,nullptr,&mem);
            if(preferred)tls_6e_trace::mark("6i_readback_memory_type",i,props.types[i].flags);
            return i;
        }
    }
    throw std::runtime_error("No suitable Vulkan memory type");
}
void make_buffer(Api& vk,Sz size,U usage,U memoryFlags,H& buffer,H& memory,const void* contents=nullptr,U preferred=0){
    tls_6e_trace::Scope buffer_trace("6h_buffer_create",size,usage,100);
    BufferInfo bi{12,nullptr,0,size,usage,0,0,nullptr};
    vk.ok<R(*)(H,const BufferInfo*,const void*,H*)>("vkCreateBuffer",vk.dev,&bi,nullptr,&buffer);
    MemReq mr{};vk.devaddr<void(*)(H,H,MemReq*)>("vkGetBufferMemoryRequirements")(vk.dev,buffer,&mr);
    alloc_mem(vk,mr,memoryFlags,memory,preferred);
    vk.ok<R(*)(H,H,H,Sz)>("vkBindBufferMemory",vk.dev,buffer,memory,0);
    if(contents){
        void* dst=nullptr;
        vk.ok<R(*)(H,H,Sz,Sz,U,void**)>("vkMapMemory",vk.dev,memory,0,size,0,&dst);
        std::memcpy(dst,contents,size);
        vk.devaddr<void(*)(H,H)>("vkUnmapMemory")(vk.dev,memory);
    }
}
void make_image(Api& vk,U w,U h,U usage,H& img,H& mem,U levels=1, Sz* allocated=nullptr, Sz budget=UINT64_MAX){
    tls_6e_trace::Scope image_trace("6h_image_create",w,h,100);
    const tls_graphics::TextureConfig c{static_cast<int>(w),static_cast<int>(h),static_cast<int>(levels)};
    ImageInfo ci{14,nullptr,0,1,FMT_RGBA8,{U(c.width),U(c.height),1},U(c.levels),1,U(c.samples),0,usage,0,0,nullptr,LAYOUT_UNDEF};
    vk.ok<R(*)(H,const ImageInfo*,const void*,H*)>("vkCreateImage",vk.dev,&ci,nullptr,&img);
    MemReq mr{};vk.devaddr<void(*)(H,H,MemReq*)>("vkGetImageMemoryRequirements")(vk.dev,img,&mr);
    if(mr.size>budget)throw std::runtime_error("image allocation exceeds remaining native memory budget");
    alloc_mem(vk,mr,1,mem); // VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT
    vk.ok<R(*)(H,H,H,Sz)>("vkBindImageMemory",vk.dev,img,mem,0);
    if(allocated)*allocated=mr.size;
}
void make_depth_image(Api& vk,H& img,H& mem,int scale=1){
    const auto c=tls_graphics::efb_depth(scale);
    ImageInfo ci{14,nullptr,0,1,FMT_D32_SFLOAT,{U(c.width),U(c.height),1},U(c.levels),1,U(c.samples),0,
                 IMG_DEPTH|IMG_TX_DST|IMG_TX_SRC|4u,0,0,nullptr,LAYOUT_UNDEF};
    vk.ok<R(*)(H,const ImageInfo*,const void*,H*)>("vkCreateImage",vk.dev,&ci,nullptr,&img);
    MemReq mr{};vk.devaddr<void(*)(H,H,MemReq*)>("vkGetImageMemoryRequirements")(vk.dev,img,&mr);
    alloc_mem(vk,mr,1,mem);
    vk.ok<R(*)(H,H,H,Sz)>("vkBindImageMemory",vk.dev,img,mem,0);
}
// Vulkan 1.0 exact-format/sample support, including sampled multisample depth.
struct MsImageProperties {Extent3 maxExtent;U maxMipLevels,maxArrayLayers,sampleCounts;Sz maxResourceSize;};
static_assert(sizeof(MsImageProperties)==32);
constexpr U MS_COLOR_USAGE=IMG_COLOR|IMG_TX_DST;
constexpr U MS_DEPTH_USAGE=IMG_DEPTH|IMG_TX_DST|4u;
U msaa_format_mask(Api& vk,U format,U usage,U width,U height){
    MsImageProperties p{};
    const auto query=vk.addr<R(*)(H,U,U,U,U,U,MsImageProperties*)>("vkGetPhysicalDeviceImageFormatProperties");
    if(query(vk.physical,format,1,0,usage,0,&p)!=0 || width>p.maxExtent.w || height>p.maxExtent.h || p.maxExtent.d<1)return 0;
    return p.sampleCounts;
}
void make_ms_image(Api& vk,const tls_graphics::TextureConfig& c,U usage,H& img,H& mem,Sz& budget){
    ImageInfo ci{14,nullptr,0,1,c.format==tls_graphics::TextureFormat::RGBA8?FMT_RGBA8:FMT_D32_SFLOAT,
                 {U(c.width),U(c.height),1},1,1,U(c.samples),0,usage,0,0,nullptr,LAYOUT_UNDEF};
    vk.ok<R(*)(H,const ImageInfo*,const void*,H*)>("vkCreateImage",vk.dev,&ci,nullptr,&img);
    MemReq mr{};vk.devaddr<void(*)(H,H,MemReq*)>("vkGetImageMemoryRequirements")(vk.dev,img,&mr);
    if(mr.size>budget)throw std::runtime_error("MSAA attachment allocation exceeds development budget");
    alloc_mem(vk,mr,1,mem);vk.ok<R(*)(H,H,H,Sz)>("vkBindImageMemory",vk.dev,img,mem,0);budget-=mr.size;
}
H depth_view(Api& vk,H img){
    ImageViewInfo ci{15,nullptr,0,img,1,FMT_D32_SFLOAT,{0,0,0,0},{2,0,1,0,1}};
    H view=nullptr;
    vk.ok<R(*)(H,const ImageViewInfo*,const void*,H*)>("vkCreateImageView",vk.dev,&ci,nullptr,&view);
    return view;
}
H image_view(Api& vk,H image,U levels=1){
    ImageViewInfo ci{15,nullptr,0,image,1,FMT_RGBA8,{0,0,0,0},{1,0,levels,0,1}};
    H view=nullptr;vk.ok<R(*)(H,const ImageViewInfo*,const void*,H*)>("vkCreateImageView",vk.dev,&ci,nullptr,&view);return view;
}
void barrier(Api& vk,H cmd,H img,U oldLayout,U newLayout,U srcAccess,U dstAccess,U srcStage,U dstStage,U aspect=1,U levels=1){
    ImageBarrier b{45,nullptr,srcAccess,dstAccess,oldLayout,newLayout,Q_IGNORED,Q_IGNORED,img,{aspect,0,levels,0,1}};
    vk.devaddr<void(*)(H,U,U,U,U,const void*,U,const void*,U,const ImageBarrier*)>("vkCmdPipelineBarrier")(
        cmd,srcStage,dstStage,0,0,nullptr,0,nullptr,1,&b);
}
// Upload exact decoded mip bytes and transition the entire image range.
// This is called outside a render pass, while its staging allocation is alive.
void record_texture_mips(Api& vk,H command,H image,H staging,const tls_vk_mip::Chain& chain,Sz offset=0,bool recycled=false){
    if(!chain.count||chain.count>chain.levels.size())throw std::invalid_argument("invalid mip chain");
    barrier(vk,command,image,recycled?LAYOUT_SHADER:LAYOUT_UNDEF,LAYOUT_TRANSFER_DST,
            recycled?ACCESS_SHADER_READ:0,ACCESS_TRANSFER_WRITE,recycled?FRAGMENT_STAGE:TOP,TRANSFER_STAGE,1,chain.count);
    std::array<BufferImageCopy,11> regions{};
    for(U i=0;i<chain.count;++i){const auto& l=chain.levels[i];
        regions[i]={offset+l.offset,0,0,{1,i,0,1},{0,0,0},{l.width,l.height,1}};
    }
    vk.devaddr<void(*)(H,H,H,U,U,const BufferImageCopy*)>("vkCmdCopyBufferToImage")(
        command,staging,image,LAYOUT_TRANSFER_DST,chain.count,regions.data());
    barrier(vk,command,image,LAYOUT_TRANSFER_DST,LAYOUT_SHADER,
            ACCESS_TRANSFER_WRITE,ACCESS_SHADER_READ,TRANSFER_STAGE,FRAGMENT_STAGE,1,chain.count);
}
// Debug-only instrumentation: one bounded frame, no shader/blend/depth overrides.
// Queries report zero/nonzero passing samples (non-precise on all devices).
// Pre-copy EFB images are captured without breaking the existing render-pass order.
struct MenuTrace {
    static constexpr U MAX_DRAWS=512,MAX_COPIES=24;
    static constexpr Sz IMAGE_BYTES=Sz(WIDTH)*HEIGHT*4;
    struct QueryCreate {U s;const void* next;U flags,type,count,statistics;};
    struct Draw {size_t index;U query;};
    Api& vk;H pool{},buffer{},memory{};std::string prefix;
    std::vector<Draw> issued;std::vector<tls_gx_shared::EfbEvent> copies;
    MenuTrace(Api& a,uint64_t frame):vk(a),prefix("UI_trace_"+std::to_string(frame)){
        try {
            QueryCreate ci{11,nullptr,0,0,MAX_DRAWS,0};
            vk.ok<R(*)(H,const QueryCreate*,const void*,H*)>("vkCreateQueryPool",vk.dev,&ci,nullptr,&pool);
            make_buffer(vk,IMAGE_BYTES*MAX_COPIES,2,VK_HOST_VISIBLE|VK_HOST_COHERENT,buffer,memory);
        }catch(...){release();throw;}
    }
    void release() noexcept {try{
        if(pool)vk.devaddr<void(*)(H,H,const void*)>("vkDestroyQueryPool")(vk.dev,pool,nullptr);
        if(buffer)vk.devaddr<void(*)(H,H,const void*)>("vkDestroyBuffer")(vk.dev,buffer,nullptr);
        if(memory)vk.devaddr<void(*)(H,H,const void*)>("vkFreeMemory")(vk.dev,memory,nullptr);
    }catch(...){}pool=buffer=memory=nullptr;}
    ~MenuTrace(){release();}
    void reset(H cmd){vk.devaddr<void(*)(H,H,U,U)>("vkCmdResetQueryPool")(cmd,pool,0,MAX_DRAWS);}
    bool begin(H cmd,size_t index){
        if(issued.size()>=MAX_DRAWS)return false;
        const U q=U(issued.size());issued.push_back({index,q});
        vk.devaddr<void(*)(H,H,U,U)>("vkCmdBeginQuery")(cmd,pool,q,0);return true;
    }
    void end(H cmd){vk.devaddr<void(*)(H,H,U)>("vkCmdEndQuery")(cmd,pool,issued.back().query);}
    void snapshot(H cmd,H image,const tls_gx_shared::EfbEvent& e){
        if(copies.size()>=MAX_COPIES)return;
        const BufferImageCopy region{IMAGE_BYTES*copies.size(),0,0,{1,0,0,1},{0,0,0},{WIDTH,HEIGHT,1}};
        vk.devaddr<void(*)(H,H,U,H,U,const BufferImageCopy*)>("vkCmdCopyImageToBuffer")(
            cmd,image,LAYOUT_TRANSFER_SRC,buffer,1,&region);
        copies.push_back(e);
    }
    void finish_commands(H cmd){
        if(copies.empty())return;
        MemoryBarrier host{46,nullptr,ACCESS_TRANSFER_WRITE,0x2000u};
        vk.devaddr<void(*)(H,U,U,U,U,const MemoryBarrier*,U,const void*,U,const void*)>("vkCmdPipelineBarrier")(
            cmd,TRANSFER_STAGE,0x4000u,0,1,&host,0,nullptr,0,nullptr);
    }
    // Called only AFTER fence completion. No waiting inside the render pass.
    void save(const std::vector<tls_gx_shared::DrawRange>& ranges,
              const std::vector<tls_vk_tev::DrawState>& states){
        std::vector<uint64_t> values(issued.size());
        if(!values.empty())vk.ok<R(*)(H,H,U,U,size_t,void*,Sz,U)>("vkGetQueryPoolResults",
            vk.dev,pool,0,U(values.size()),values.size()*sizeof(uint64_t),values.data(),sizeof(uint64_t),1u);
        std::ofstream f(prefix+"_draws.tsv");
        if(!f)throw std::runtime_error("cannot write bounded UI trace");
        f<<"draw\tfirst_vertex\tvertices\tpassing_samples_nonprecise\tprogram\tkey\tBP_depth\tBP_blend\tBP_format\tBP_alpha\tBP_gen\tmap_mask\ttexture_refs\ttexture_generations\talpha_refs\n";
        for(size_t i=0;i<issued.size();++i){
            const auto j=issued[i].index;const auto& d=ranges.at(j);const auto& st=states.at(j);
            f<<std::dec<<j<<'\t'<<d.first_vertex<<'\t'<<d.vertex_count<<'\t'<<values[i]<<'\t'<<st.shader_id<<'\t'<<std::hex<<st.key_hash<<'\t'<<d.bp_depth<<'\t'<<d.bp_blend<<'\t'<<d.bp_format<<'\t'<<d.bp_alpha<<'\t'<<d.bp_gen<<'\t'<<U(d.tev_required_maps)<<'\t';
            for(auto t:d.textures)f<<t<<',';f<<'\t';
            for(auto t:d.efb_binding_generation)f<<t<<',';f<<'\t'<<std::dec<<st.ps.alpha[0]<<','<<st.ps.alpha[1]<<','<<st.ps.alpha[2]<<'\n';
        }
        std::ofstream c(prefix+"_copies.tsv");
        c<<"image\tfirst_vertex\tserial\tdestination\txfb\tx\ty\tw\th\tcopy_word\tclear_rgba\tclear_rgb\tclear_alpha\tclear_depth\tformat\n";
        if(copies.empty())return;
        void* ptr=nullptr;vk.ok<R(*)(H,H,Sz,Sz,U,void**)>("vkMapMemory",vk.dev,memory,0,IMAGE_BYTES*copies.size(),0,&ptr);
        try{
            for(size_t i=0;i<copies.size();++i){
                const auto& e=copies[i];const auto path=prefix+"_copy_"+std::to_string(i)+".ppm";
                c<<path<<'\t'<<std::dec<<e.first_vertex<<'\t'<<e.serial<<'\t'<<std::hex<<e.destination<<'\t'<<std::dec<<U(e.to_xfb)<<'\t'<<e.x<<'\t'<<e.y<<'\t'<<e.w<<'\t'<<e.h<<'\t'<<std::hex<<e.copy_word<<'\t'<<e.color_rgba<<'\t'<<std::dec<<U(e.color_write)<<'\t'<<U(e.alpha_write)<<'\t'<<U(e.depth_write)<<'\t'<<U(e.source_pixel_format)<<'\n';
                std::ofstream im(path,std::ios::binary);if(!im)throw std::runtime_error("cannot write UI trace image");
                im<<"P6\n"<<WIDTH<<' '<<HEIGHT<<"\n255\n";
                const auto* src=static_cast<const uint8_t*>(ptr)+IMAGE_BYTES*i;
                std::vector<uint8_t> rgb(size_t(WIDTH)*HEIGHT*3);
                for(size_t p=0;p<size_t(WIDTH)*HEIGHT;++p)std::memcpy(rgb.data()+3*p,src+4*p,3);
                im.write(reinterpret_cast<const char*>(rgb.data()),rgb.size());
                if(!im)throw std::runtime_error("incomplete UI trace image");
                std::ofstream alpha(prefix+"_alpha_"+std::to_string(i)+".pgm",std::ios::binary);
                alpha<<"P5\n"<<WIDTH<<' '<<HEIGHT<<"\n255\n";
                std::vector<uint8_t> a(size_t(WIDTH)*HEIGHT);
                for(size_t p=0;p<a.size();++p)a[p]=src[4*p+3];
                alpha.write(reinterpret_cast<const char*>(a.data()),a.size());
                if(!alpha)throw std::runtime_error("incomplete UI trace alpha image");
            }
        }catch(...){vk.devaddr<void(*)(H,H)>("vkUnmapMemory")(vk.dev,memory);throw;}
        vk.devaddr<void(*)(H,H)>("vkUnmapMemory")(vk.dev,memory);
    }
};
void shader(Api& vk,const U* words,size_t size,H& module){
    ShaderInfo sm{16,nullptr,0,size,words};
    vk.ok<R(*)(H,const ShaderInfo*,const void*,H*)>("vkCreateShaderModule",vk.dev,&sm,nullptr,&module);
}

Result run(Api& vk,U family,const std::vector<float>& xyuv,const std::string& output_bmp){
    if(xyuv.size()<12 || xyuv.size()>4*8192 || xyuv.size()%12) throw std::runtime_error("Out-of-range triangle vertex data");
    Result result; result.vertices=static_cast<U>(xyuv.size()/4);
    Res res(vk);
    std::vector<uint8_t> tex(64*64*4);
    for(U y=0;y<64;y++)for(U x=0;x<64;x++){
        const bool alt=(((x/8)^(y/8))&1)!=0;
        const size_t a=(y*64+x)*4; tex[a+0]=alt?235:33;tex[a+1]=alt?188:112;tex[a+2]=alt?82:145;tex[a+3]=255;
    }
    make_buffer(vk,xyuv.size()*sizeof(float),0x80,VK_HOST_VISIBLE|VK_HOST_COHERENT,res.vertex,res.vertexMem,xyuv.data());
    make_buffer(vk,tex.size(),1,VK_HOST_VISIBLE|VK_HOST_COHERENT,res.texStage,res.texStageMem,tex.data());
    make_image(vk,64,64,IMG_TX_DST|4,res.texture,res.textureMem);
    make_image(vk,WIDTH,HEIGHT,IMG_COLOR|IMG_TX_SRC|IMG_TX_DST|4u,res.output,res.outputMem);
    make_buffer(vk,WIDTH*HEIGHT*4,2,VK_HOST_VISIBLE|VK_HOST_COHERENT,res.readback,res.readbackMem);
    res.view=image_view(vk,res.texture);res.outputView=image_view(vk,res.output);
    SamplerInfo si{31,nullptr,0,0,0,0,0,0,0,0.0f,0,1.0f,0,0,0.0f,0.0f,0,0};
    vk.ok<R(*)(H,const SamplerInfo*,const void*,H*)>("vkCreateSampler",vk.dev,&si,nullptr,&res.sampler);
    DescBinding binding{0,1,1,16,nullptr};
    DescLayoutInfo dli{32,nullptr,0,1,&binding};
    vk.ok<R(*)(H,const DescLayoutInfo*,const void*,H*)>("vkCreateDescriptorSetLayout",vk.dev,&dli,nullptr,&res.setLayout);
    DescPoolSize ps{1,1};DescPoolInfo dpi{33,nullptr,0,1,1,&ps};
    vk.ok<R(*)(H,const DescPoolInfo*,const void*,H*)>("vkCreateDescriptorPool",vk.dev,&dpi,nullptr,&res.poolDesc);
    DescAlloc da{34,nullptr,res.poolDesc,1,&res.setLayout};
    vk.ok<R(*)(H,const DescAlloc*,H*)>("vkAllocateDescriptorSets",vk.dev,&da,&res.descSet);
    DescImage di{res.sampler,res.view,LAYOUT_SHADER};
    DescWrite dw{35,nullptr,res.descSet,0,0,1,1,&di,nullptr,nullptr};
    vk.devaddr<void(*)(H,U,const DescWrite*,U,const void*)>("vkUpdateDescriptorSets")(vk.dev,1,&dw,0,nullptr);
    PipelineLayoutInfo pli{30,nullptr,0,1,&res.setLayout,0,nullptr};
    vk.ok<R(*)(H,const PipelineLayoutInfo*,const void*,H*)>("vkCreatePipelineLayout",vk.dev,&pli,nullptr,&res.pipelineLayout);
    Attachment attachment{0,FMT_RGBA8,1,1,0,2,0,LAYOUT_COLOR,LAYOUT_COLOR};
    AttachmentRef color{0,LAYOUT_COLOR};
    Subpass sub{0,0,0,nullptr,1,&color,nullptr,nullptr,0,nullptr};
    RenderPassInfo rpi{38,nullptr,0,1,&attachment,1,&sub,0,nullptr};
    vk.ok<R(*)(H,const RenderPassInfo*,const void*,H*)>("vkCreateRenderPass",vk.dev,&rpi,nullptr,&res.pass);
    FrameInfo fi{37,nullptr,0,res.pass,1,&res.outputView,WIDTH,HEIGHT,1};
    vk.ok<R(*)(H,const FrameInfo*,const void*,H*)>("vkCreateFramebuffer",vk.dev,&fi,nullptr,&res.frame);
    shader(vk,k_vertex_spirv,sizeof(k_vertex_spirv),res.vs);
    shader(vk,k_fragment_spirv,sizeof(k_fragment_spirv),res.fs);
    StageInfo stages[2]={{18,nullptr,0,1,res.vs,"main",nullptr},{18,nullptr,0,16,res.fs,"main",nullptr}};
    VertexBinding vb{0,16,0};
    VertexAttrib va[2]={{0,0,103,0},{1,0,103,8}};
    VertexInput vi{19,nullptr,0,1,&vb,2,va};InputAssembly ia{20,nullptr,0,3,0};
    Viewport vp{0,0,(F)WIDTH,(F)HEIGHT,0,1};Rect2 sc{{0,0},{WIDTH,HEIGHT}};
    ViewportState vps{22,nullptr,0,1,&vp,1,&sc};
    Raster ra{23,nullptr,0,0,0,0,0,0,0,0,0,0,1};
    Multisample ms{24,nullptr,0,1,0,0,nullptr,0,0};
    ColorAttachment ca{0,1,0,0,1,0,0,0xF};
    ColorBlend cb{26,nullptr,0,0,0,1,&ca,{0,0,0,0}};
    GraphicsPipeline gp{28,nullptr,0,2,stages,&vi,&ia,nullptr,&vps,&ra,&ms,nullptr,&cb,nullptr,res.pipelineLayout,res.pass,0,nullptr,-1};
    vk.ok<R(*)(H,H,U,const GraphicsPipeline*,const void*,H*)>("vkCreateGraphicsPipelines",vk.dev,vk.pipeline_cache,1,&gp,nullptr,&res.pipe);
    CommandPoolInfo cpi{39,nullptr,2,family}; // TRANSIENT not required; RESET_COMMAND_BUFFER=2
    vk.ok<R(*)(H,const CommandPoolInfo*,const void*,H*)>("vkCreateCommandPool",vk.dev,&cpi,nullptr,&res.commandPool);
    CmdAllocInfo cai{40,nullptr,res.commandPool,0,1};
    vk.ok<R(*)(H,const CmdAllocInfo*,H*)>("vkAllocateCommandBuffers",vk.dev,&cai,&res.command);

    CmdBeginInfo cbi{42,nullptr,1,nullptr};
    vk.ok<R(*)(H,const CmdBeginInfo*)>("vkBeginCommandBuffer",res.command,&cbi);
    barrier(vk,res.command,res.texture,LAYOUT_UNDEF,LAYOUT_TRANSFER_DST,0,ACCESS_TRANSFER_WRITE,TOP,TRANSFER_STAGE);
    BufferImageCopy texReg{0,0,0,{1,0,0,1},{0,0,0},{64,64,1}};
    vk.devaddr<void(*)(H,H,H,U,U,const BufferImageCopy*)>("vkCmdCopyBufferToImage")(
        res.command,res.texStage,res.texture,LAYOUT_TRANSFER_DST,1,&texReg);
    barrier(vk,res.command,res.texture,LAYOUT_TRANSFER_DST,LAYOUT_SHADER,ACCESS_TRANSFER_WRITE,ACCESS_SHADER_READ,TRANSFER_STAGE,FRAGMENT_STAGE);
    barrier(vk,res.command,res.output,LAYOUT_UNDEF,LAYOUT_COLOR,0,ACCESS_COLOR,TOP,COLOR_STAGE);
    ClearColor clear{{0.05f,0.08f,0.12f,1.0f}};
    RenderPassBegin rpb{43,nullptr,res.pass,res.frame,{{0,0},{WIDTH,HEIGHT}},1,&clear};
    vk.devaddr<void(*)(H,const RenderPassBegin*,U)>("vkCmdBeginRenderPass")(res.command,&rpb,0);
    vk.devaddr<void(*)(H,U,H)>("vkCmdBindPipeline")(res.command,0,res.pipe);
    const H vbufs[1]={res.vertex};const Sz offs[1]={0};
    vk.devaddr<void(*)(H,U,U,const H*,const Sz*)>("vkCmdBindVertexBuffers")(res.command,0,1,vbufs,offs);
    vk.devaddr<void(*)(H,U,H,U,U,const H*,U,const U*)>("vkCmdBindDescriptorSets")(
        res.command,0,res.pipelineLayout,0,1,&res.descSet,0,nullptr);
    vk.devaddr<void(*)(H,U,U,U,U)>("vkCmdDraw")(res.command,result.vertices,1,0,0);
    vk.devaddr<void(*)(H)>("vkCmdEndRenderPass")(res.command);
    barrier(vk,res.command,res.output,LAYOUT_COLOR,LAYOUT_TRANSFER_SRC,ACCESS_COLOR,ACCESS_TRANSFER_READ,COLOR_STAGE,TRANSFER_STAGE);
    BufferImageCopy srcRegion{0,0,0,{1,0,0,1},{0,0,0},{WIDTH,HEIGHT,1}};
    vk.devaddr<void(*)(H,H,U,H,U,const BufferImageCopy*)>("vkCmdCopyImageToBuffer")(
        res.command,res.output,LAYOUT_TRANSFER_SRC,res.readback,1,&srcRegion);
    // Transfer -> host visibility before a coherent CPU readback.
    MemoryBarrier host{46,nullptr,ACCESS_TRANSFER_WRITE,0x2000};
    vk.devaddr<void(*)(H,U,U,U,U,const MemoryBarrier*,U,const void*,U,const void*)>("vkCmdPipelineBarrier")(
        res.command,TRANSFER_STAGE,0x4000,0,1,&host,0,nullptr,0,nullptr);
    vk.ok<R(*)(H)>("vkEndCommandBuffer",res.command);
    Submit submit{4,nullptr,0,nullptr,nullptr,1,&res.command,0,nullptr};
    vk.ok<R(*)(H,U,const Submit*,H)>("vkQueueSubmit",vk.queue,1,&submit,nullptr);
    vk.ok<R(*)(H)>("vkQueueWaitIdle",vk.queue);
    void* pixels=nullptr;
    vk.ok<R(*)(H,H,Sz,Sz,U,void**)>("vkMapMemory",vk.dev,res.readbackMem,0,WIDTH*HEIGHT*4,0,&pixels);
    const auto* b=static_cast<const uint8_t*>(pixels);
    uint64_t checksum=14695981039346656037ull;
    U touched=0;
    for(U i=0;i<WIDTH*HEIGHT;i++){
        const uint8_t* px=b+4*i;
        // Anything outside the expected clear color qualifies as rasterized output.
        if(px[0]!=b[0] || px[1]!=b[1] || px[2]!=b[2]) ++touched;
        for(U j=0;j<4;j++){checksum^=px[j];checksum*=1099511628211ull;}
    }
    if(!output_bmp.empty()){
        FILE* f=std::fopen(output_bmp.c_str(),"wb");
        if(!f)throw std::runtime_error("Could not create Vulkan diagnostic image");
        // Uncompressed Windows BMP, 24-bit BGR, rows bottom-up. Windows Paint
        // and Explorer can open this directly; no third-party image software.
        uint8_t header[54]={};
        auto put16=[&](int at,uint16_t v){header[at]=(uint8_t)v;header[at+1]=(uint8_t)(v>>8);};
        auto put32=[&](int at,U v){for(int k=0;k<4;k++)header[at+k]=(uint8_t)(v>>(8*k));};
        header[0]='B';header[1]='M';put32(2,54+WIDTH*HEIGHT*3);
        put32(10,54);put32(14,40);put32(18,WIDTH);put32(22,HEIGHT);
        put16(26,1);put16(28,24);put32(34,WIDTH*HEIGHT*3);
        bool written=std::fwrite(header,1,sizeof header,f)==sizeof header;
        std::vector<uint8_t> scanline(WIDTH*3);
        for(int y=(int)HEIGHT-1;y>=0 && written;--y){
            for(U x=0;x<WIDTH;x++){
                const uint8_t* px=b+((size_t)y*WIDTH+x)*4;
                scanline[3*x+0]=px[2];scanline[3*x+1]=px[1];scanline[3*x+2]=px[0];
            }
            written=std::fwrite(scanline.data(),1,scanline.size(),f)==scanline.size();
        }
        if(std::fclose(f)!=0 || !written)throw std::runtime_error("Writing Vulkan diagnostic BMP failed");
    }
    vk.devaddr<void(*)(H,H)>("vkUnmapMemory")(vk.dev,res.readbackMem);
    result.ok=touched>0;
    result.nonzero_pixels=touched;result.checksum=checksum;
    result.message=(result.ok?"Vulkan vkCmdDraw + EFB readback complete":"GPU draw returned only clear pixels") ;
    return result;
}
}
}

namespace tls_vk_live_raster {
Result execute(void* instance, void* physical, void* device, void* queue,
               void*(*get_instance_proc)(void*,const char*),
               const std::vector<float>& xyuv,
               const std::string& output_bmp){
    try {
        Api api{instance,physical,device,queue,get_instance_proc};
        // Queue-family discovery uses the exact family supplied by the live Vulkan bridge
        // via a thread-local setter below.
        extern uint32_t g_queue_family;
        return run(api,g_queue_family,xyuv,output_bmp);
    } catch(const std::exception& e){Result r; r.message=e.what(); return r;}
}
uint32_t g_queue_family=0;
void set_queue_family(uint32_t family){g_queue_family=family;}
}


// Stage 8: a persistent Vulkan draw pipeline, host-visible vertex upload,
// and framebuffer readback for whole-game-frame experimentation. Shader and
// framebuffer paths are identical to the Stage 7 AMD-validated GPU draw.
namespace tls_vk_live_raster { namespace {
constexpr size_t GX_VERTEX_FLOATS = 5u; // x,y,depth,u,v (diagnostic vertex path remains 4)
constexpr size_t MAX_LIVE_FLOATS = 262144u * GX_VERTEX_FLOATS; // 262k triangle vertices
constexpr U MAX_TEX_SLOTS = 128u; // preserve multiple same-address GX revisions in one frame
constexpr U MAX_EFB_TEX_SLOTS = 128u; // bounded immutable EFB copy versions per frame
struct GpuTexture {
    U id=0,w=0,h=0;
    uint64_t revision=0,last_frame=0;
    H image=nullptr,memory=nullptr,view=nullptr,staging=nullptr,staging_memory=nullptr;
    Sz allocation_bytes=0;
    U mip_levels=1;
    U memory_page=UINT32_MAX;Sz memory_offset=0;
    bool shader_layout=false; // set only when upload is recorded; reuse waits for its fence
};
struct EfbTexture {
    U addr=0,w=0,h=0;
    H frame=nullptr;
    uint32_t serial=0;
    H image=nullptr,memory=nullptr,view=nullptr,set=nullptr;
    bool has_pixels=false;
    bool recycled_layout=false; // fence-retired pooled image remains in shader-read layout
    bool startup_spare=false; // never-recorded image; initial layout UNDEFINED
    Sz allocation_bytes=0;
    U memory_page=UINT32_MAX;Sz memory_offset=0;
};
#include "tls_vk_tev_gpu.inc"
#include "tls_vk_efb_converter.inc"
#include "tls_vk_efb_mask_clear.inc"
#include "tls_vk_msaa_depth_resolve.inc"
#include "tls_vk_scene_blur.inc"
#include "tls_vk_ssao.inc"
#include "tls_vk_selfshadow.inc"
struct Persistent {
    Api vk;
    Res res;
    const bool native_recording;
    const tls_graphics::EfbGeometry geometry;
    const U WIDTH,HEIGHT;
    U samples=1;
    std::unique_ptr<MsaaDepthResolve> msaa_depth;
    std::unique_ptr<BloomGpu> bloom;
    // The two modes have distinct immutable descriptor sets and blend pipelines.
    // Retain both until device-idle teardown; never destroy in-flight resources.
    std::array<std::unique_ptr<SsaoGpu>,3> ssao_resources;
    SsaoGpu* ssao=nullptr;
    tls_graphics::SsaoRuntimeMode ssao_mode;
    uint64_t ssao_mode_frames=0,ssao_snapshots=0,ssao_composites=0;
    static tls_graphics::SsaoRuntimeMode::Mode ssao_resource_mode(tls_graphics::SsaoRuntimeMode::Mode mode){
        return tls_graphics::SsaoRuntimeMode::debug(mode)?tls_graphics::SsaoRuntimeMode::On:mode;
    }
    bool ensure_ssao(tls_graphics::SsaoRuntimeMode::Mode mode){
        mode=ssao_resource_mode(mode);
        if(mode==tls_graphics::SsaoRuntimeMode::Off||ssao_resources[mode])return true;
        try{
            auto resource=std::make_unique<SsaoGpu>(vk,WIDTH,HEIGHT,samples,int(mode));
            resource->initialize(res,geometry.scale);
            ssao_resources[mode]=std::move(resource);
            return true;
        }catch(const std::exception& ex){
            std::fprintf(stderr,"[TLS Vulkan SSAO] initialization failed mode=%s: %s\n",tls_graphics::SsaoRuntimeMode::name(mode),ex.what());
            return false;
        }
    }
    void request_ssao(bool shift,bool diagnostic){
        auto proposed=ssao_mode;
        proposed.request(shift,diagnostic);
        if(!ensure_ssao(proposed.requested))return;
        ssao_mode=proposed;
        std::fprintf(stderr,"[TLS Vulkan SSAO] requested=%s active=%s (next XFB boundary)\n",
            tls_graphics::SsaoRuntimeMode::name(ssao_mode.requested),tls_graphics::SsaoRuntimeMode::name(ssao_mode.active));
    }
    void ssao_xfb_boundary(){
        if(ssao){
            ++ssao_mode_frames;
            if(ssao_guard.snapshot_ready)++ssao_snapshots;
            if(ssao_guard.applied)++ssao_composites;
            if(ssao_mode_frames<=6||ssao_mode_frames%300==0||ssao_mode.active!=ssao_mode.requested||(!ssao_guard.suspicious&&ssao_guard.redraws))
                std::fprintf(stderr,"[TLS Vulkan SSAO] frame=%llu mode=%s snapshot=%u composite=%u eligible=%u clears=%u redraws=%u suspicious=%u totals=%llu/%llu\n",
                    (unsigned long long)ssao_mode_frames,tls_graphics::SsaoRuntimeMode::name(ssao_mode.active),unsigned(ssao_guard.snapshot_ready),unsigned(ssao_guard.applied),ssao_guard.eligible,ssao_guard.clears,ssao_guard.redraws,unsigned(ssao_guard.suspicious),
                    (unsigned long long)ssao_snapshots,(unsigned long long)ssao_composites);
            const bool before=ssao_guard.suspicious;
            ssao_guard.next_xfb();
            if(before&&!ssao_guard.suspicious){
                std::fprintf(stderr,"[TLS Vulkan 6J] SSAO recovered: frame=%llu clean_frames=%u recoveries=%llu\n",(unsigned long long)ssao_mode_frames,tls_graphics::SsaoSceneGuard::recovery_frames,(unsigned long long)ssao_guard.recoveries);
                tls_6e_trace::mark("6j_ssao_recovered",ssao_mode_frames,ssao_guard.recoveries);
            }
        }
        if(ssao_mode.commit()){
            ssao=ssao_resources[ssao_resource_mode(ssao_mode.active)].get();
            if(ssao)ssao->mode=int(ssao_mode.active);
            // Clear per-frame observations, but never bypass the existing sticky late-redraw protection.
            const bool suspicious=ssao_guard.suspicious;
            const auto recoveries=ssao_guard.recoveries;const bool recover_native=ssao_guard.recover_native;
            ssao_guard={};ssao_guard.suspicious=suspicious;ssao_guard.recover_native=recover_native;ssao_guard.recoveries=recoveries;
            ssao_last_draw=UINT64_MAX;ssao_mode_frames=ssao_snapshots=ssao_composites=0;
            std::fprintf(stderr,"[TLS Vulkan SSAO] applied mode=%s suspicious=%u\n",tls_graphics::SsaoRuntimeMode::name(ssao_mode.active),unsigned(suspicious));
        }
    }
    std::unique_ptr<SelfShadowGpu> selfshadow;
    tls_graphics::SsaoSceneGuard ssao_guard;
    uint64_t ssao_last_draw=UINT64_MAX;
    tls_graphics::bloom::Lineage bloom_lineage;
    float bloom_gain=1.f;
    bool dof_enabled=false,dof_ready=false;
    tls_graphics::dof::Chain dof_chain;
    uint64_t dof_last_draw=UINT64_MAX,dof_override_draw=UINT64_MAX;
    std::unique_ptr<SceneBlurGpu> dof;
    std::vector<std::unique_ptr<SceneBlurGpu>> retired_dof;
    U gx_slot=0;
    uint64_t gx_serial=0,gx_completed=0;
    // RGBA8 upload regions are suballocated from coherent, persistently mapped
    // transfer buffers. A whole arena belongs to one fence-protected GX slot.
    struct UploadBlock {H buffer=nullptr,memory=nullptr;void* mapped=nullptr;Sz capacity=0,cursor=0;bool disabled=false;};
    std::array<std::array<UploadBlock,4>,2> upload_blocks{};
    tls_vk_upload_arena_6i::Slots upload_slots;
    Sz upload_block_bytes=16ull*1024*1024;
    bool pooled_uploads=[] {const char* v=std::getenv("TLS_VK_6I_LEGACY_UPLOAD");return !v||std::strcmp(v,"1");}();
    uint64_t arena_uploads=0,arena_bytes=0,arena_fallbacks=0,arena_blocks=0,recycled_texture_images=0;
    void destroy_upload_block(UploadBlock& b) noexcept {
        try{
            if(b.mapped)vk.devaddr<void(*)(H,H)>("vkUnmapMemory")(vk.dev,b.memory);
            if(b.buffer)vk.devaddr<void(*)(H,H,const void*)>("vkDestroyBuffer")(vk.dev,b.buffer,nullptr);
            if(b.memory)vk.devaddr<void(*)(H,H,const void*)>("vkFreeMemory")(vk.dev,b.memory,nullptr);
        }catch(...){}
        b={};
    }
    bool init_upload_block(UploadBlock& b) noexcept {
        if(b.buffer)return true;if(b.disabled)return false;
        try{
            tls_6e_trace::Scope trace("6i_upload_block_create",upload_block_bytes);
            make_buffer(vk,upload_block_bytes,1,VK_HOST_VISIBLE|VK_HOST_COHERENT,b.buffer,b.memory);
            vk.ok<R(*)(H,H,Sz,Sz,U,void**)>("vkMapMemory",vk.dev,b.memory,0,upload_block_bytes,0,&b.mapped);
            b.capacity=upload_block_bytes;++arena_blocks;return true;
        }catch(...){destroy_upload_block(b);b.disabled=true;return false;}
    }
    bool copy_upload(const std::vector<uint8_t>& bytes,H& buffer,Sz& offset){
        if(!pooled_uploads||!native_recording||bytes.empty()||bytes.size()>upload_block_bytes)return false;
        auto& blocks=upload_blocks[gx_slot];
        for(auto& b:blocks){
            if(!b.buffer&&!init_upload_block(b))continue;
            auto start=tls_vk_upload_arena_6i::reserve(b.cursor,b.capacity,bytes.size());
            if(start==UINT64_MAX)continue;
            std::memcpy(static_cast<uint8_t*>(b.mapped)+start,bytes.data(),bytes.size());
            buffer=b.buffer;offset=start;++arena_uploads;arena_bytes+=bytes.size();return true;
        }
        return false;
    }
    struct RetiredBatch {uint64_t serial=0;std::vector<EfbTexture> efb;std::vector<std::unique_ptr<SceneBlurGpu>> dof;};
    std::array<RetiredBatch,2> pending_retire;
    // New extents may be allocated while recording; previous images stay
    // alive until the next fence-protected batch. Explicit development bound.
    static constexpr size_t MAX_DOF_EXTENTS_PER_BATCH=8;
    void prepare_dof(H command,const EfbTexture& source){
        dof_ready=false;
        const int w=int(source.w),h=int(source.h);
        if(!tls_graphics::dof::supported_extent(w,h))return;
        if(!dof || dof->config.width!=w || dof->config.height!=h){
            if(retired_dof.size()>=MAX_DOF_EXTENTS_PER_BATCH)return;
            auto next=std::make_unique<SceneBlurGpu>(vk,w,h,geometry.scale);
            try{next->initialize();}catch(const std::exception& e){
                std::fprintf(stderr,"native DoF private resource unavailable: %s; original Wii blur retained\n",e.what());return;
            }
            if(dof)retired_dof.push_back(std::move(dof));
            dof=std::move(next);
            dof->begin_batch(gx_slot);
        }
        // The source EFB image is immutable. Evaluate the separable kernel
        // now, before any reuse of its guest address, and retain its result.
        // This is equivalent to the GL snapshot followed by its two passes.
        dof->record(command,source.view,1.f);dof_ready=true;
    }
    std::unique_ptr<TEVGpu> tev; // optional full-TEV GPU path; legacy preview otherwise
    std::unique_ptr<EfbConverter> efb_converter; // GX EFB copy-format conversion
    std::unique_ptr<EfbMaskedClear> masked_clears; // GX PE color/alpha write masks
    bool uploaded=false, image_used=false;
    uint64_t submitted=0;
    tls_vk_frame_intervals::Stats xfb_intervals;
    std::vector<GpuTexture> gpu_textures=std::vector<GpuTexture>(MAX_TEX_SLOTS);
    static constexpr Sz NATIVE_TEXTURE_BUDGET=768ull*1024*1024;
    Sz texture_allocated_bytes=0;
    // Dedicated page allocator for optimal RGBA8 decoded sampled images only.
    // EFB, staging, readback, depth and GL never share these pages.
    struct TexturePage {H mem=nullptr;U type=UINT32_MAX;tls_vk_texture_pool_6l::Ranges ranges;};
    std::array<TexturePage,32> texture_pages{};
    MemProps texture_mem_props{};
    bool texture_requirements2=false,texture_pages_enabled=false;
    Sz texture_page_size=8ull*1024*1024,texture_page_cap=64ull*1024*1024;
    Sz texture_page_committed=0,texture_page_live=0,texture_page_peak=0;
    uint64_t texture_page_allocs=0,texture_suballocs=0,texture_dedicated=0,texture_pool_fallbacks=0;
    // Spare images have no guest identity; never appear in bound_versions.
    std::vector<GpuTexture> spare_textures;
    Sz spare_bytes=0,spare_limit=16ull*1024*1024,prewarm_limit=12ull*1024*1024;
    static constexpr size_t MAX_SPARE_TEXTURES=128;
    uint64_t spare_hits=0,spare_parked=0,spare_evicted=0,prewarmed_textures=0,texture_created_live=0;
    uint64_t startup_page_allocs=0,startup_dedicated=0;
    bool texture_spares_enabled=true;
    Sz texture_physical_bytes() const noexcept {
        return texture_allocated_bytes+(texture_page_committed-texture_page_live);
    }
    Sz texture_budget_left() const noexcept {
        const Sz used=texture_physical_bytes();return used<NATIVE_TEXTURE_BUDGET?NATIVE_TEXTURE_BUDGET-used:0;
    }
    void trim_texture_pages(bool all=false){
        for(auto& p:texture_pages)if(p.mem&&p.ranges.empty()){
            if(!all&&texture_page_committed<=texture_page_size)break;
            vk.devaddr<void(*)(H,H,const void*)>("vkFreeMemory")(vk.dev,p.mem,nullptr);
            texture_page_committed-=p.ranges.capacity();p={};
        }
    }
    bool take_texture_range(const MemReq& req,H& mem,U& page,Sz& offset){
        if(!texture_pages_enabled||!req.size||req.size>texture_page_size/2||!req.align||(req.align&(req.align-1)))return false;
        for(U i=0;i<texture_pages.size();++i){
            auto& p=texture_pages[i];if(!p.mem||!(req.bits&(1u<<p.type)))continue;
            const auto where=p.ranges.allocate(req.size,req.align);
            if(where!=tls_vk_texture_pool_6l::none){
                mem=p.mem;page=i;offset=where;texture_page_live+=req.size;++texture_suballocs;return true;
            }
        }
        // Charge committed bytes, not just logical bytes, against the original
        // 768 MiB limit. Fall back to dedicated if a whole block won't fit.
        if(texture_page_size>texture_page_cap-texture_page_committed||texture_page_size>texture_budget_left()){
            trim_texture_pages(true);
            if(texture_page_size>texture_page_cap-texture_page_committed||texture_page_size>texture_budget_left())return false;
        }
        for(U i=0;i<texture_pages.size();++i)if(!texture_pages[i].mem){
            for(U type=0;type<texture_mem_props.typeCount&&type<32;++type){
                if(!(req.bits&(1u<<type))||!(texture_mem_props.types[type].flags&1u))continue;
                tls_vk_texture_pool_6l::Ranges ranges(texture_page_size);
                const auto where=ranges.allocate(req.size,req.align);
                if(where==tls_vk_texture_pool_6l::none)return false;
                H block=nullptr;MemAlloc ai{5,nullptr,texture_page_size,type};
                R rc;
                {tls_6e_trace::Scope trace("6l_texture_page_allocate",texture_page_size,type);
                    rc=vk.devaddr<R(*)(H,const MemAlloc*,const void*,H*)>("vkAllocateMemory")(vk.dev,&ai,nullptr,&block);}
                if(rc!=0||!block)continue;
                auto& p=texture_pages[i];p.mem=block;p.type=type;p.ranges=std::move(ranges);
                texture_page_committed+=texture_page_size;texture_page_peak=std::max(texture_page_peak,texture_page_committed);
                texture_page_live+=req.size;++texture_page_allocs;++texture_suballocs;
                mem=block;page=i;offset=where;return true;
            }
            return false;
        }
        return false;
    }
    void return_texture_range(U page,H mem,Sz offset,Sz size){
        if(page>=texture_pages.size()||texture_pages[page].mem!=mem||!texture_pages[page].ranges.release(offset,size))
            throw std::logic_error("invalid decoded texture page lease");
        texture_page_live-=size;
    }
    std::array<H,MAX_TEX_SLOTS+1+MAX_EFB_TEX_SLOTS> descriptor_sets{};
    std::unordered_map<U,EfbTexture> efb_images; // latest copy per Wii address
    std::vector<EfbTexture> retired_efb_images; // earlier copies retained until GPU idle
    // Explicit development safety bounds, not hardware or Wii limitations.
    static constexpr Sz NATIVE_EFB_BUDGET=tls_vk_efb_revision_cache::BASE_BUDGET;
    Sz native_efb_budget=NATIVE_EFB_BUDGET;
    static constexpr size_t NATIVE_EFB_IMAGE_LIMIT=1024;
    Sz efb_allocated_bytes=0;
    // All entries are retired only AFTER the existing shared-resource fences.
    // They are not visible to the exact-serial lookup and may not be reused
    // within the batch that last referenced them.
    std::vector<EfbTexture> free_efb_images;
    Sz efb_pool_limit=128ull*1024*1024;
    size_t efb_pool_count=256;
    Sz efb_pool_bytes=0;
    uint64_t efb_fresh=0,efb_reused=0,efb_pool_discarded=0,efb_pool_peak=0,efb_pool_rejected=0;
    uint64_t efb_prewarmed=0,efb_prewarm_hits=0,efb_prewarm_bytes=0;
#include "tls_vk_efb_memory_6n.inc"
    tls_vk_readback_6h::Cache copy_read_cache;
    uint64_t read_cache_hits=0,read_cache_misses=0,read_direct_bytes=0;
    bool readback_optimized=[] {const char* v=std::getenv("TLS_VK_6H_LEGACY_READBACK");return !v||std::strcmp(v,"1")!=0;}();

    uint32_t live_texture_uploads=0;
    uint32_t skipped_textures=0;
    std::unordered_map<uint64_t,H> blend_pipelines;
    uint32_t skipped_pipeline_overflow=0;
    uint64_t state_scissor_skipped=0,state_viewport_skipped=0,state_descriptor_skipped=0;
    uint64_t indexed_draw_calls=0,coalesced_ranges=0;
#ifdef TLS_NATIVE_VULKAN
    tls_vk_recipes::Book recipes;
    std::filesystem::path recipe_path,recipe_journal;
    std::vector<std::filesystem::path> prior_journals;
    uint64_t journal_writes=0,journal_failures=0,recipe_rejections=0,recipe_known_live=0,recipe_new_live=0;
    bool journal_enabled=true,journal_recovery_complete=true,startup_recovered_recipes=false;
    size_t startup_recovered_count=0;
    // Pack identity is based on the actual SPIR-V bytes and pack slot, not a
    // process-local runtime ID. Never treat a marker as GLSL source.
    static const std::array<std::string,88>& prebuilt_keys(){
        static const auto keys=[] {std::array<std::string,88> a{};
            const auto& w=tls_vk_tev_spirv::words;
            for(size_t i=0;i<a.size();++i){const auto& p=tls_vk_tev_spirv::programs[i];
                if(!p.vc||!p.fc||uint64_t(p.vo)+p.vc>w.size()||uint64_t(p.fo)+p.fc>w.size())continue;
                a[i]=std::string("TLS-PREBUILT-v1")+'\0'+std::to_string(i)+":"+
                    tls_vk_shader_disk_cache::hex(tls_vk_shader_disk_cache::hash(w.data()+p.vo,size_t(p.vc)*4))+":"+
                    tls_vk_shader_disk_cache::hex(tls_vk_shader_disk_cache::hash(w.data()+p.fo,size_t(p.fc)*4));
            }return a;
        }();return keys;
    }
    static int prebuilt_id(const std::string& identity){
        if(identity.rfind("TLS-PREBUILT-v1",0)!=0)return -1;
        const auto& keys=prebuilt_keys();auto it=std::find(keys.begin(),keys.end(),identity);
        return it==keys.end()?-2:int(it-keys.begin());
    }
    std::unordered_map<std::string,std::unordered_map<uint32_t,H>> warmed;
    uint64_t warm_created=0,warm_used=0,warm_evicted=0,live_created=0,live_slow=0,live_max_us=0,live_total_us=0;
    uint64_t batch_count=0,batch_slow=0,batch_wait_max_us=0,batch_record_max_us=0,batch_submit_max_us=0;
    using PipelineClock=std::chrono::steady_clock;
    tls_vk_lookahead::Batch<H,2> lookahead;
    std::unordered_map<uint64_t,H> hybrid_pipelines;
    std::unordered_set<uint64_t> hybrid_learned,hybrid_failed;
    uint64_t hybrid_requests=0,hybrid_promotions=0,hybrid_missing=0,hybrid_compile_errors=0;
    uint64_t early_texture_reuses=0;
    bool hybrid_active=false;
    bool exact_startup_diagnostics=false;
    static uint64_t hybrid_key(uint32_t state,bool dual){return uint64_t(state)|(uint64_t(dual)<<32);}
    const std::string* pipeline_identity(uint16_t id)const {
        const auto* b=tls_vk_runtime_shaders::cache().find(id);
        return b?&b->identity:(id<88?&prebuilt_keys()[id]:nullptr);
    }
    bool dual_output(uint16_t id)const {
        const auto* b=tls_vk_runtime_shaders::cache().find(id);return b&&b->dual;
    }
    void remember_exact(uint16_t id,uint32_t canonical){
        const auto* identity=pipeline_identity(id);
        if(!identity||identity->empty())return;
        try{const auto before=recipes.size();
            if(!recipes.remember(*identity,canonical)){++recipe_rejections;
                std::fprintf(stderr,"[TLS Vulkan 6J] recipe rejected: reason=%s states=%zu groups=%zu bytes=%zu\n",recipes.rejection(*identity,canonical)?recipes.rejection(*identity,canonical):"unknown",recipes.size(),recipes.groups().size(),recipes.byte_count());}
            else if(recipes.size()!=before&&journal_enabled){
                if(tls_vk_recipes::append_journal(recipe_journal,*identity,canonical))++journal_writes;
                else{++journal_failures;journal_enabled=false;std::fprintf(stderr,"[TLS Vulkan cache] recipe journal write failed; retaining in memory until shutdown\n");}
            }
        }catch(...){++recipe_rejections;}
    }
    uint64_t exact_ready_promotions=0,exact_ready_failures=0;
    const bool retain_exact_lookahead=[] {const char* off=std::getenv("TLS_VK_6O_LEGACY_LOOKAHEAD");return tls_vk_runtime_shaders::shader_optimizations_6o()&&(!off||std::strcmp(off,"1"));}();
    void harvest_exact(){
        if((!hybrid_active&&!retain_exact_lookahead)||!lookahead.active())return;
        lookahead.collect_ready([this](uint64_t key,H h){
            if(!h){hybrid_failed.insert(key);if(hybrid_active)++hybrid_compile_errors;else ++exact_ready_failures;return;}
            // A speculative exact pipeline may complete between XFB batches.
            // Map ownership is exclusively on the recording thread.
            if(blend_pipelines.count(key)||blend_pipelines.size()+warm_created-warm_used-warm_evicted>=MAX_BLEND_PIPELINES){
                vk.devaddr<void(*)(H,H,const void*)>("vkDestroyPipeline")(vk.dev,h,nullptr);return;
            }
            try{blend_pipelines.emplace(key,h);}catch(...){
                vk.devaddr<void(*)(H,H,const void*)>("vkDestroyPipeline")(vk.dev,h,nullptr);return;
            }
            if(hybrid_active){++hybrid_promotions;tls_6e_trace::mark("6k_hybrid_promote",key>>32,uint32_t(key));}
            else {++exact_ready_promotions;tls_6e_trace::mark("6o_pipeline_ready",key>>32,uint32_t(key));}
            remember_exact(uint16_t(key>>32),uint32_t(key));
        });
    }
    const bool lookahead_enabled=[] {const char* off=std::getenv("TLS_VK_6D_SYNC_PIPELINES");return std::thread::hardware_concurrency()>=12&&(!off||std::strcmp(off,"1"));}();
    void clear_lookahead() noexcept {lookahead.clear([this](H h){try{vk.devaddr<void(*)(H,H,const void*)>("vkDestroyPipeline")(vk.dev,h,nullptr);}catch(...) {}});}
    bool start_lookahead(const tls_vk_recipes::State& state,uint16_t id){
        // Only exact captured states; maximum two jobs on 16+ logical CPUs,
        // one on 12+, none on the 4c/8t baseline.
        if(!lookahead_enabled||id==UINT16_MAX)return false;
        harvest_exact();
        if(lookahead.active()>=(std::thread::hardware_concurrency()>=16?2u:1u))return false;
        const uint64_t key=uint64_t(state.key())|(uint64_t(id)<<32);
        if(lookahead.matches(key)||blend_pipelines.count(key)||hybrid_failed.count(key)||blend_pipelines.size()+warm_created-warm_used-warm_evicted+lookahead.active()>=MAX_BLEND_PIPELINES)return false;
        const auto* b=tls_vk_runtime_shaders::cache().find(id);
        const std::string* identity=b?&b->identity:(id<88?&prebuilt_keys()[id]:nullptr);
        if(!identity||identity->empty())return false;
        if(auto g=warmed.find(*identity);g!=warmed.end()&&g->second.count(state.key()))return false;
        try{
            auto& cache=tls_vk_runtime_shaders::cache();
            if(!cache.poll_ready(id)){cache.request_background(id);if(!cache.poll_ready(id))return false;}
            // Lazy shader/geometry module creation is owner-only. Existing
            // Vulkan pipeline cache is internally synchronized (flags=0).
            tev->ensure_shader(id);if(state.topology!=3)tev->geometry_module(state.topology);
            H vs=tev->vert_modules[id],fs=tev->frag_modules[id];
            return lookahead.start(key,[this,state,id,vs,fs]{return make_native_pipeline(state,id,vs,fs);});
        }catch(...){return false;} // exact synchronous path remains authoritative
    }
    void cache_footprint() const noexcept {
        tls_vk_runtime_shaders::cache().report();
        std::fprintf(stderr,"[TLS Vulkan 6J] cache footprint: batches=%llu recipes=%zu groups=%zu recipe_bytes=%zu live_pipelines=%zu unused_warm=%llu texture_allocated_bytes=%llu efb_allocated_bytes=%llu efb_pool_bytes=%llu upload_arena_bytes=%llu\n",
            (unsigned long long)batch_count,recipes.size(),recipes.groups().size(),recipes.byte_count(),blend_pipelines.size(),
            (unsigned long long)(warm_created-warm_used-warm_evicted),(unsigned long long)texture_allocated_bytes,(unsigned long long)efb_physical_bytes(),
            (unsigned long long)efb_pool_bytes,(unsigned long long)(arena_blocks*upload_block_bytes));
    }
    bool prewarm_pipelines(bool conservative,const std::function<void(size_t,size_t)>& progress,
                           const std::function<void(size_t)>& checkpoint){
        tls_vk_runtime_shaders::cache().clear_warm_hints();
        std::fprintf(stderr,"[TLS Vulkan 6O] shader optimization startup: enabled=%u logical=%u capture_prefetch_gate=%u retained_lookahead=%u\n",
            unsigned(tls_vk_runtime_shaders::shader_optimizations_6o()),std::thread::hardware_concurrency(),
            unsigned(tls_vk_runtime_shaders::shader_optimizations_6o()&&std::thread::hardware_concurrency()>=16),unsigned(retain_exact_lookahead));
        exact_startup_diagnostics=conservative||tls_vk_hybrid::requested();
        struct DiagnosticGuard{bool& enabled;~DiagnosticGuard(){enabled=false;}} diagnostic{exact_startup_diagnostics};
        try{
            const auto name="msaa-"+std::to_string(samples)+"-fog-"+std::to_string(unsigned(tls_vk_tev::host_shader_config().fog))+".bin";
            // V3 retains V1/V2 snapshots and crash journals for rollback.
            recipe_path=tls_vk_cache_io::root()/"vulkan-pipeline-recipes-v3"/name;
            recipes=tls_vk_recipes::load(recipe_path);
            const auto snapshot=recipes.size();
            if(!snapshot&&std::filesystem::exists(recipe_path))std::fprintf(stderr,"[TLS Vulkan cache] v3 recipe snapshot invalid or unreadable\n");
            size_t migration_rejected=0,legacy_states=0,legacy_recovered=0;
            for(const char* version:{"vulkan-pipeline-recipes-v2","vulkan-pipeline-recipes-v1"}){
                const auto path=tls_vk_cache_io::root()/version/name;
                const auto legacy=tls_vk_recipes::load(path);legacy_states+=legacy.size();
                for(const auto& group:legacy.groups())for(auto key:group.states)if(!recipes.remember(group.source,key))++migration_rejected;
                // Import validated prefixes without deleting old-version journals.
                for(const auto& j:tls_vk_recipes::journals(path)){auto res=tls_vk_recipes::recover_journal(j,recipes);legacy_recovered+=res.recovered;
                    std::fprintf(stderr,"[TLS Vulkan cache] legacy journal recovered=%zu incomplete=%u\n",res.recovered,unsigned(res.incomplete));}
            }
            const auto loaded=recipes.size();
            std::fprintf(stderr,"[TLS Vulkan cache] recipe migration: v3=%zu legacy=%zu imported=%zu rejected=%zu legacy_journal=%zu bytes=%zu\n",snapshot,legacy_states,loaded-snapshot,migration_rejected,legacy_recovered,recipes.byte_count());
            prior_journals=tls_vk_recipes::journals(recipe_path);
            for(const auto& j:prior_journals){auto res=tls_vk_recipes::recover_journal(j,recipes);if(res.incomplete)journal_recovery_complete=false;
                std::fprintf(stderr,"[TLS Vulkan cache] journal recovered=%zu incomplete=%u\n",res.recovered,unsigned(res.incomplete));}
            recipe_journal=tls_vk_recipes::journal_path(recipe_path);
            startup_recovered_recipes=recipes.size()>snapshot;
            startup_recovered_count=recipes.size()-snapshot;
            const auto path=recipe_path.u8string();
            std::fprintf(stderr,"[TLS Vulkan cache] recipe path=%s snapshot=%zu recovered=%zu\n",reinterpret_cast<const char*>(path.c_str()),loaded,recipes.size()-loaded);
            const auto start=PipelineClock::now();
            const auto& groups=recipes.groups();
            const auto workers=tls_vk_startup::budget(std::thread::hardware_concurrency(),conservative);
            std::fprintf(stderr,"[TLS Vulkan perf] pipeline prewarm: known=%zu limit=%zu workers=%u\n",recipes.size(),tls_vk_recipes::Book::max_states,workers);
            // Geometry modules are lazy; prepare them on the owning thread
            // before concurrent pipeline creation. Other inputs are immutable.
            for(const auto& g:groups){const int id=prebuilt_id(g.source);if(id>=0)tev->ensure_shader(unsigned(id));
                for(auto key:g.states){auto state=tls_vk_recipes::State::unpack(key);if(state.topology!=3)tev->geometry_module(state.topology);}}
            auto destroy=vk.devaddr<void(*)(H,H,const void*)>("vkDestroyShaderModule");
            auto destroy_pipe=vk.devaddr<void(*)(H,H,const void*)>("vkDestroyPipeline");
            struct Ready{std::vector<std::pair<uint32_t,H>> pipes;size_t missing=0,failed=0;};
            std::vector<Ready> results(groups.size());
            struct Cleanup{std::vector<Ready>& results;decltype(destroy_pipe) destroy;H device;~Cleanup(){for(auto& r:results)for(auto& p:r.pipes)if(p.second)destroy(device,p.second,nullptr);}} cleanup{results,destroy_pipe,vk.dev};
            for(size_t i=0;i<groups.size();++i)results[i].pipes.reserve(groups[i].states.size());
            std::atomic<size_t> done{0};size_t last_report=0,last_title=SIZE_MAX;
            std::mutex repair_mutex;bool repair_disabled=false;size_t repaired_groups=0;
            auto job=[&](size_t i) noexcept {
                const auto& group=groups[i];auto& result=results[i];H vs=nullptr,fs=nullptr;
                if(conservative){std::fprintf(stderr,"[TLS Vulkan 6R] startup group: index=%zu states=%zu\n",i,group.states.size());std::fflush(stderr);}
                try{
                    const int packed=prebuilt_id(group.source);
                    if(packed>=0){
                        for(auto key:group.states){const auto state=tls_vk_recipes::State::unpack(key);
                            if(state.src>=15||state.dst>=15){++result.failed;continue;}
                            try{H pipe=make_native_pipeline(state,UINT16_MAX,tev->vert_modules[packed],tev->frag_modules[packed]);result.pipes.emplace_back(key,pipe);}catch(...){++result.failed;}}
                    }else if(packed==-2)result.missing=group.states.size();
                    else{
                    auto pair=tls_vk_runtime_shaders::load_cached_pair(group.source);
                    if(pair.vs.empty()||pair.fs.empty()){
                        // Missing learned SPIR-V can be regenerated before gameplay.
                        // Serialize disk writes and stop repeated compiler failures.
                        std::lock_guard<std::mutex> guard(repair_mutex);
                        pair=tls_vk_runtime_shaders::load_cached_pair(group.source);
                        if((pair.vs.empty()||pair.fs.empty())&&!repair_disabled){
                            try{pair=tls_vk_runtime_shaders::repair_recipe_pair(group.source,uint16_t(4096+i),tls_vk_runtime_shaders::compile_sdk);++repaired_groups;}
                            catch(const std::exception& e){repair_disabled=true;std::fprintf(stderr,"[TLS Vulkan perf] startup shader repair stopped: %s\n",e.what());}
                        }
                    }
                    if(pair.vs.empty()||pair.fs.empty())result.missing=group.states.size();
                    else{
                        shader(vk,pair.vs.data(),pair.vs.size()*4,vs);
                        shader(vk,pair.fs.data(),pair.fs.size()*4,fs);
                        for(auto key:group.states){
                            const auto state=tls_vk_recipes::State::unpack(key);
                            if(!pair.dual&&(state.src>=15||state.dst>=15)){++result.failed;continue;}
                            try{H pipe=make_native_pipeline(state,UINT16_MAX,vs,fs);result.pipes.emplace_back(key,pipe);}catch(...){++result.failed;}
                        }
                    }
                }
                }catch(...){result.failed=group.states.size()-result.pipes.size()-result.missing;}
                if(vs)destroy(vk.dev,vs,nullptr);if(fs)destroy(vk.dev,fs,nullptr);
                done.fetch_add(group.states.size());
            };
            tls_vk_startup::run_waves(groups.size(),workers,conservative,
                [&](size_t i){return groups[i].states.size();},job,[&](size_t){
                const size_t n=done.load();if(progress&&n!=last_title){last_title=n;progress(n,recipes.size());}
                if(n==recipes.size()||n>=last_report+64){last_report=n;std::fprintf(stderr,"[TLS Vulkan perf] pipeline prewarm progress: %zu/%zu\n",n,recipes.size());}
            },[&](size_t){if(checkpoint)checkpoint(done.load());});
            size_t missing=0,failed=0;
            for(size_t i=0;i<groups.size();++i){auto& result=results[i];missing+=result.missing;failed+=result.failed;
                auto& ready=warmed[groups[i].source];for(auto& p:result.pipes){ready.emplace(p.first,p.second);p.second=nullptr;++warm_created;}
                if(!ready.empty())tls_vk_runtime_shaders::cache().note_warm_source(groups[i].source);
            }
            const auto ms=std::chrono::duration_cast<std::chrono::milliseconds>(PipelineClock::now()-start).count();
            std::fprintf(stderr,"[TLS Vulkan perf] pipeline prewarm complete: ready=%llu missing_states=%zu failed_states=%zu repaired_groups=%zu elapsed_ms=%lld\n",(unsigned long long)warm_created,missing,failed,repaired_groups,(long long)ms);
            return missing==0&&failed==0;
        }catch(const std::exception& e){std::fprintf(stderr,"[TLS Vulkan perf] pipeline prewarm unavailable: %s\n",e.what());return false;}
    }
    void checkpoint_recovered_recipes(bool driver_saved) noexcept {
        if(!startup_recovered_recipes)return;
        bool saved=false;
        // Keep journal evidence if the updated driver cache could not be
        // persisted. Startup can retry on the next launch. Always retain
        // incomplete old journals for further inspection.
        if(driver_saved){
            try{saved=tls_vk_recipes::save(recipe_path,recipes)&&
                tls_vk_recipes::encode(tls_vk_recipes::load(recipe_path))==tls_vk_recipes::encode(recipes);
                if(saved&&journal_recovery_complete){
                    for(const auto& j:prior_journals)tls_vk_cache_io::cleanup(j);
                    prior_journals.clear();
                }
            }catch(...){saved=false;}
        }
        std::fprintf(stderr,"[TLS Vulkan 6O] recovered recipe checkpoint: added=%zu driver_saved=%u saved=%u complete=%u\n",startup_recovered_count,unsigned(driver_saved),unsigned(saved),unsigned(journal_recovery_complete));
    }
    void prewarm_hybrid(const std::function<void(size_t,size_t)>& progress){
        if(!native_recording)return;
        const auto marker=(tls_vk_cache_io::root()/"TLS_6O_HYBRID_ONCE").u8string();
        std::fprintf(stderr,"[TLS Vulkan 6M] hybrid startup: requested=%u reason=%s marker=%s\n",
            unsigned(tls_vk_hybrid::requested()),tls_vk_hybrid::reason(),reinterpret_cast<const char*>(marker.c_str()));
        if(!tls_vk_hybrid::requested())return;
        // The known canonical PE/depth/cull/topology combinations are finite.
        // Generic shaders are built only for these exact state keys ahead of
        // gameplay. An unlearned fixed-function state uses the exact old path.
        const auto start=PipelineClock::now();
        std::map<uint64_t,size_t> wanted;
        for(const auto& g:recipes.groups())for(auto k:g.states){
            const auto p=tls_vk_recipes::State::unpack(k);
            if(p.src<15&&p.dst<15)++wanted[hybrid_key(k,false)];
            ++wanted[hybrid_key(k,true)];
        }
        constexpr size_t max_generic=24;
        std::vector<uint64_t> keys;keys.reserve(wanted.size());
        for(const auto& kv:wanted)keys.push_back(kv.first);
        std::sort(keys.begin(),keys.end(),[&](auto a,auto b){return wanted.at(a)>wanted.at(b)||(wanted.at(a)==wanted.at(b)&&a<b);});
        if(keys.size()>max_generic)keys.resize(max_generic);
        H vs=nullptr,fs=nullptr,dual=nullptr;
        auto destroy=vk.devaddr<void(*)(H,H,const void*)>("vkDestroyShaderModule");
        try{
            if(keys.empty())return;
            std::fprintf(stderr,"[TLS Vulkan 6M] hybrid isolated layout initialization\n");std::fflush(stderr);
            tev->initialize_hybrid_layout();
            const auto& v=tls_vk_efb_copy_spirv::uber_vert;shader(vk,v.data(),v.size()*4,vs);
            const auto& f=tls_vk_efb_copy_spirv::uber_frag;shader(vk,f.data(),f.size()*4,fs);
            const auto& d=tls_vk_efb_copy_spirv::uber_dual_frag;shader(vk,d.data(),d.size()*4,dual);
            for(auto key:keys){const auto p=tls_vk_recipes::State::unpack(uint32_t(key));if(p.topology!=3)tev->geometry_module(p.topology);}
            std::vector<H> handles(keys.size(),nullptr);
            struct Cleanup {Api& vk;std::vector<H>& handles;~Cleanup(){auto destroy=vk.devaddr<void(*)(H,H,const void*)>("vkDestroyPipeline");for(auto h:handles)if(h)destroy(vk.dev,h,nullptr);}} cleanup{vk,handles};
            size_t failures=0,attempted=0;
            // Never run a cold uber pipeline batch concurrently with exact
            // startup. This soft deadline stops BETWEEN driver calls; it
            // cannot interrupt a driver that hangs inside a single call.
            for(size_t i=0;i<keys.size();++i){
                if(i&&PipelineClock::now()-start>std::chrono::seconds(3))break;
                if(progress)progress(i,keys.size());
                ++attempted;
                std::fprintf(stderr,"[TLS Vulkan 6M] hybrid build begin: %zu/%zu state=%08x dual=%u\n",attempted,keys.size(),uint32_t(keys[i]),unsigned(keys[i]>>32));std::fflush(stderr);
                try{handles[i]=make_native_pipeline(tls_vk_recipes::State::unpack(uint32_t(keys[i])),UINT16_MAX,vs,(keys[i]>>32)?dual:fs,true);}
                catch(const std::exception& err){++failures;std::fprintf(stderr,"[TLS Vulkan 6M] hybrid build failed: %s\n",err.what());break;}
            }
            for(size_t i=0;i<keys.size();++i)if(handles[i]){hybrid_pipelines.emplace(keys[i],handles[i]);handles[i]=nullptr;}
            hybrid_active=!hybrid_pipelines.empty();
            std::fprintf(stderr,"[TLS Vulkan 6K] hybrid prewarm: requested=%zu ready=%zu failed=%zu omitted=%zu elapsed_ms=%lld\n",attempted,hybrid_pipelines.size(),failures,wanted.size()-attempted,(long long)std::chrono::duration_cast<std::chrono::milliseconds>(PipelineClock::now()-start).count());
        }catch(const std::exception& e){std::fprintf(stderr,"[TLS Vulkan 6K] hybrid unavailable: %s\n",e.what());hybrid_active=false;}
        for(auto h:{vs,fs,dual})if(h)destroy(vk.dev,h,nullptr);
        if(!hybrid_active){
            auto destroy_pipeline=vk.devaddr<void(*)(H,H,const void*)>("vkDestroyPipeline");
            for(auto& kv:hybrid_pipelines)if(kv.second)destroy_pipeline(vk.dev,kv.second,nullptr);
            hybrid_pipelines.clear();tev->discard_hybrid_layout();
            std::fprintf(stderr,"[TLS Vulkan 6M] hybrid fallback: exact only\n");
        }
    }
    H make_native_pipeline(const tls_vk_recipes::State& p,uint16_t shader_id,H vs=nullptr,H fs=nullptr,bool generic=false){
        tls_6e_trace::Scope exact("6k_pipeline_build",shader_id,p.key());
        ColorAttachment ca{p.blend,p.src,p.dst,p.op,p.src,p.dst,p.op,p.mask};
        return create_pipeline(ca,p.z,p.cull,shader_id,p.logic,p.logic_op,p.topology,vs,fs,p.key(),generic);
    }
    H native_pipeline_for(const tls_vk_recipes::State& state,uint16_t shader_id,Result& report,bool eligible=false,bool* generic_selected=nullptr){
        if(generic_selected)*generic_selected=false;
        const uint32_t canonical=state.key();
        const uint64_t key=uint64_t(canonical)|(uint64_t(shader_id)<<32);
        harvest_exact();
        if(auto it=blend_pipelines.find(key);it!=blend_pipelines.end())return it->second;
        const auto* binary=tls_vk_runtime_shaders::cache().find(shader_id);
        const std::string* identity=binary?&binary->identity:(shader_id<88?&prebuilt_keys()[shader_id]:nullptr);
        if(blend_pipelines.size()<MAX_BLEND_PIPELINES&&identity&&!identity->empty()){
            // Match the entire translated source pair, not a runtime shader ID or a hash alone.
            if(auto g=warmed.find(*identity);g!=warmed.end()){
                if(auto p=g->second.find(canonical);p!=g->second.end()){
                    H pipe=p->second;blend_pipelines.emplace(key,pipe);g->second.erase(p);++warm_used;return pipe;
                }
            }
        }
        if(hybrid_active&&eligible&&binary){
            auto generic=hybrid_pipelines.find(hybrid_key(canonical,dual_output(shader_id)));
            if(generic!=hybrid_pipelines.end()){
                // A true register-driven shader with the same fixed pipeline
                // state, not an approximation or substituted older shader.
                // Do not wait for pending specialized shader or pipeline.
                if(hybrid_learned.insert(key).second){remember_exact(shader_id,canonical);tls_6e_trace::mark("6k_hybrid_fallback",shader_id,canonical);}
                start_lookahead(state,shader_id);
                ++hybrid_requests;
                if(generic_selected)*generic_selected=true;
                return generic->second;
            }
            ++hybrid_missing;
        }
        if(blend_pipelines.size()>=MAX_BLEND_PIPELINES){++report.skipped_blend_pipeline_draws;return nullptr;}
        if(blend_pipelines.size()+warm_created-warm_used-warm_evicted>=MAX_BLEND_PIPELINES){
            for(auto& g:warmed)if(!g.second.empty()){
                auto p=g.second.begin();vk.devaddr<void(*)(H,H,const void*)>("vkDestroyPipeline")(vk.dev,p->second,nullptr);g.second.erase(p);++warm_evicted;break;
            }
        }
        tls_6e_trace::Scope trace("6f_pipeline_foreground",shader_id,canonical);
        const auto start=PipelineClock::now();
        H pipe=nullptr;
        if(lookahead.matches(key)){tls_6e_trace::Scope join("6i_pipeline_join",shader_id,canonical);pipe=lookahead.take(key);}
        if(!pipe){tls_6e_trace::Scope compile("6i_pipeline_sync",shader_id,canonical);pipe=make_native_pipeline(state,shader_id);}
        const auto us=uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(PipelineClock::now()-start).count());
        ++live_created;live_total_us+=us;live_max_us=std::max(live_max_us,us);
        if(us>=10000){++live_slow;std::fprintf(stderr,"[TLS Vulkan perf] live pipeline slow: shader=%u state=%08x elapsed_us=%llu\n",unsigned(shader_id),canonical,(unsigned long long)us);}
        if(identity&&!identity->empty()){
            const bool known=recipes.contains(*identity,canonical);if(known)++recipe_known_live;else ++recipe_new_live;
            const auto hash=tls_vk_shader_disk_cache::hex(tls_vk_shader_disk_cache::hash(identity->data(),identity->size()));
            std::fprintf(stderr,"[TLS Vulkan cache] live pipeline key=%s state=%08x previously_known=%u elapsed_us=%llu\n",hash.c_str(),canonical,unsigned(known),(unsigned long long)us);
        }
        blend_pipelines.emplace(key,pipe);++report.blend_variants_created;
        remember_exact(shader_id,canonical);
        return pipe;
    }
#endif
    static constexpr size_t MAX_BLEND_PIPELINES=4096; // native gameplay encounters many more GX states than menus
    Persistent(H instance,H physical,H device,H queue,void*(*get)(H,const char*), U family, bool external=false,int scale=1,float anisotropy_limit=1.f,H pipeline_cache=nullptr,bool requirements2=false)
       :vk{instance,physical,device,queue,get,pipeline_cache}, res(vk),native_recording(external),geometry(external?scale:1),
        WIDTH(U(geometry.width())),HEIGHT(U(geometry.height())) {
        const char* sticky_ssao=std::getenv("TLS_VK_6J_STICKY_SSAO");
        ssao_guard.recover_native=external&&(!sticky_ssao||std::strcmp(sticky_ssao,"1"));
        if (external) {
            MemProps props{};
            vk.addr<void(*)(H,MemProps*)>("vkGetPhysicalDeviceMemoryProperties")(vk.physical,&props);
            Sz local_heap=0;
            for (U i=0;i<props.heapCount && i<16;++i)
                if (props.heaps[i].flags & 1u) local_heap=std::max(local_heap,props.heaps[i].size);
            native_efb_budget=tls_vk_efb_revision_cache::scaled_budget(geometry.scale,local_heap);
            efb_pool_limit=tls_vk_upload_arena_6i::efb_pool_budget(native_efb_budget);
            const char* old_pool=std::getenv("TLS_VK_6I_LEGACY_EFB_POOL");
            if(old_pool&&!std::strcmp(old_pool,"1")){efb_pool_limit=128ull*1024*1024;efb_pool_count=128;}
            upload_block_bytes=local_heap>=8ull*1024*1024*1024?16ull*1024*1024:4ull*1024*1024;
            texture_mem_props=props;texture_requirements2=requirements2;
            const auto efb_limits=tls_vk_efb_memory::limits(local_heap,native_efb_budget);
            efb_page_size=efb_limits.page;efb_page_cap=efb_limits.cap;
            const char* efb_old=std::getenv("TLS_VK_6N_LEGACY_EFB_ALLOC");
            bool separate_efb=!(efb_old&&!std::strcmp(efb_old,"1"));
#ifdef TLS_NATIVE_VULKAN
            try{separate_efb=separate_efb&&!std::filesystem::is_regular_file(tls_vk_cache_io::root()/"TLS_6N_EFB_PAGES_DISABLED");}catch(...){}
#endif
            efb_pages_enabled=requirements2&&separate_efb&&efb_page_cap>=efb_page_size;
            std::fprintf(stderr,"[TLS Vulkan 6N] EFB allocator: pages=%u page_MiB=%llu cap_MiB=%llu\n",unsigned(efb_pages_enabled),(unsigned long long)(efb_page_size/(1024*1024)),(unsigned long long)(efb_page_cap/(1024*1024)));
            const char* old=std::getenv("TLS_VK_6L_LEGACY_TEXTURE_ALLOC");
            bool disable=old&&!std::strcmp(old,"1");
#ifdef TLS_NATIVE_VULKAN
            try{disable=disable||std::filesystem::is_regular_file(tls_vk_cache_io::root()/"TLS_6L_TEXTURE_POOL_DISABLED");}catch(...){}
#endif
            texture_pages_enabled=requirements2&&!disable;
            texture_spares_enabled=pooled_uploads&&!disable;
            constexpr Sz MiB=tls_vk_texture_pool_6l::MiB;
            if(local_heap>=8ull*1024*MiB){
                texture_page_size=16*MiB;texture_page_cap=256*MiB;spare_limit=48*MiB;prewarm_limit=32*MiB;
            }else if(local_heap<2ull*1024*MiB){
                texture_page_size=4*MiB;texture_page_cap=32*MiB;spare_limit=8*MiB;prewarm_limit=4*MiB;
            }
            if(texture_spares_enabled)spare_textures.reserve(MAX_SPARE_TEXTURES);
            std::fprintf(stderr,"[TLS Vulkan 6L] decoded texture allocator: pages=%u page_MiB=%llu cap_MiB=%llu spares=%u spare_MiB=%llu prewarm_MiB=%llu\n",
                unsigned(texture_pages_enabled),(unsigned long long)(texture_page_size/MiB),(unsigned long long)(texture_page_cap/MiB),
                unsigned(texture_spares_enabled),(unsigned long long)(spare_limit/MiB),(unsigned long long)(prewarm_limit/MiB));
            std::fprintf(stderr,"native Vulkan EFB cache budget: %llu MiB at %dx (largest device-local heap %llu MiB; capacity, not free VRAM)\n",
                static_cast<unsigned long long>(native_efb_budget/(1024*1024)),geometry.scale,
                static_cast<unsigned long long>(local_heap/(1024*1024)));
        }
        // The checkerboard was NOT game content. Replace it with a neutral
        // white texel for genuinely untextured draws. Unresolved textured
        // draws are skipped, rather than painting misleading checker quads.
        const std::vector<uint8_t> tex={255,255,255,255};
        make_buffer(vk,MAX_LIVE_FLOATS*sizeof(float),0x80,
                    VK_HOST_VISIBLE|VK_HOST_COHERENT,res.vertex,res.vertexMem);
        make_buffer(vk,tex.size(),1,VK_HOST_VISIBLE|VK_HOST_COHERENT,
                    res.texStage,res.texStageMem,tex.data());
        make_image(vk,1,1,IMG_TX_DST|4,res.texture,res.textureMem);
        // OpenGL bind_textures() explicitly binds texture 0 for a map whose
        // GX reference is zero. Sampling that incomplete unit returns black
        // RGB and alpha 1, unlike the white texel for an unused shader slot.
        const uint8_t opaque_black[4]={0,0,0,255};
        make_buffer(vk,sizeof(opaque_black),1,VK_HOST_VISIBLE|VK_HOST_COHERENT,
                    res.blackStage,res.blackStageMem,opaque_black);
        make_image(vk,1,1,IMG_TX_DST|4,res.blackTexture,res.blackMemory);
        make_image(vk,WIDTH,HEIGHT,IMG_COLOR|IMG_TX_SRC|IMG_TX_DST|4u,res.output,res.outputMem);
        make_depth_image(vk,res.depth,res.depthMem,geometry.scale);
        // CPU sampling is read-intensive. Prefer HOST_CACHED in addition to
        // required HOST_VISIBLE|HOST_COHERENT, if a compatible type exists.
        // Keep the legacy path and coherence/fence contract unchanged.
        const char* old_readback=std::getenv("TLS_VK_6I_LEGACY_READ_HEAP");
        make_buffer(vk,WIDTH*HEIGHT*(external?8u:4u),2,VK_HOST_VISIBLE|VK_HOST_COHERENT,
                    res.readback,res.readbackMem,nullptr,external&&(!old_readback||std::strcmp(old_readback,"1"))?8u:0u);
        res.view=image_view(vk,res.texture);res.outputView=image_view(vk,res.output);
        res.blackView=image_view(vk,res.blackTexture);
        res.depthView=depth_view(vk,res.depth);
        // Opt-in only; the 1x tested native path and legacy bridge stay unchanged.
        const char* msaa_gate=std::getenv("TLS_VK_DEV_MSAA");
        const char* msaa_setting=std::getenv("TLS_MSAA_SAMPLES");
        if(external && msaa_gate && std::strcmp(msaa_gate,"1")==0)
            samples=tls_graphics::parse_msaa(msaa_setting?msaa_setting:"");
        if(samples>1){
            const auto cfg=tls_graphics::multisampled_efb(geometry.scale,samples);
            const U col=msaa_format_mask(vk,FMT_RGBA8,MS_COLOR_USAGE,WIDTH,HEIGHT);
            const U dep=msaa_format_mask(vk,FMT_D32_SFLOAT,MS_DEPTH_USAGE,WIDTH,HEIGHT);
            if(!tls_graphics::supports_msaa(samples,col,dep))throw std::runtime_error("requested MSAA unsupported for both EFB image formats/usages");
            Sz budget=1024ull*1024*1024;
            if(cfg.extra_bytes()>budget)throw std::runtime_error("MSAA attachment estimate exceeds development budget");
            make_ms_image(vk,cfg.draw.color,MS_COLOR_USAGE,res.msColor,res.msColorMem,budget);
            make_ms_image(vk,cfg.draw.depth,MS_DEPTH_USAGE,res.msDepth,res.msDepthMem,budget);
            res.msColorView=image_view(vk,res.msColor);res.msDepthView=depth_view(vk,res.msDepth);
            msaa_depth=std::make_unique<MsaaDepthResolve>(vk,WIDTH,HEIGHT);
            msaa_depth->initialize(res);msaa_depth->cache_enabled=external;
        }
        // Linear filtering improves game art compared with the diagnostic's
        // forced nearest neighbor. GX per-map sampler state still awaits TEV.
        SamplerInfo si{31,nullptr,0,1,1,0,0,0,0,0.0f,0,1.0f,0,0,0.0f,0.0f,0,0};
        vk.ok<R(*)(H,const SamplerInfo*,const void*,H*)>("vkCreateSampler",vk.dev,&si,nullptr,&res.sampler);
        DescBinding binding{0,1,1,16,nullptr};
        DescLayoutInfo dli{32,nullptr,0,1,&binding};
        vk.ok<R(*)(H,const DescLayoutInfo*,const void*,H*)>("vkCreateDescriptorSetLayout",vk.dev,&dli,nullptr,&res.setLayout);
        DescPoolSize ps{1,MAX_TEX_SLOTS+1+MAX_EFB_TEX_SLOTS};
        DescPoolInfo dpi{33,nullptr,0,MAX_TEX_SLOTS+1+MAX_EFB_TEX_SLOTS,1,&ps};
        vk.ok<R(*)(H,const DescPoolInfo*,const void*,H*)>("vkCreateDescriptorPool",vk.dev,&dpi,nullptr,&res.poolDesc);
        std::array<H,MAX_TEX_SLOTS+1+MAX_EFB_TEX_SLOTS> layouts{};
        layouts.fill(res.setLayout);
        DescAlloc da{34,nullptr,res.poolDesc,MAX_TEX_SLOTS+1+MAX_EFB_TEX_SLOTS,layouts.data()};
        vk.ok<R(*)(H,const DescAlloc*,H*)>("vkAllocateDescriptorSets",vk.dev,&da,descriptor_sets.data());
        res.descSet=descriptor_sets[0];
        DescImage di{res.sampler,res.view,LAYOUT_SHADER};
        DescWrite dw{35,nullptr,res.descSet,0,0,1,1,&di,nullptr,nullptr};
        vk.devaddr<void(*)(H,U,const DescWrite*,U,const void*)>("vkUpdateDescriptorSets")(
            vk.dev,1,&dw,0,nullptr);
        PushRange alpha_push_range{16u,0u,(U)sizeof(AlphaPush)};
        PipelineLayoutInfo pli{30,nullptr,0,1,&res.setLayout,1,&alpha_push_range};
        vk.ok<R(*)(H,const PipelineLayoutInfo*,const void*,H*)>("vkCreatePipelineLayout",vk.dev,&pli,nullptr,&res.pipelineLayout);
        // A Wii EFB survives across render passes and some frame boundaries.
        // CLEAR-on-every-begin erased the source of multi-pass EFB copies.
        // Both EFB attachments persist across passes and frame boundaries.
        // Explicit transfer clears initialize them once before the first pass.
        Attachment attachments[3]={{0,FMT_RGBA8,samples,0,0,2,0,LAYOUT_COLOR,LAYOUT_COLOR},
                                   {0,FMT_D32_SFLOAT,samples,0,0,2,0,LAYOUT_DEPTH,LAYOUT_DEPTH},
                                   {0,FMT_RGBA8,1,2,0,2,0,LAYOUT_COLOR,LAYOUT_COLOR}};
        AttachmentRef color{0,LAYOUT_COLOR},depthRef{1,LAYOUT_DEPTH},resolve{2,LAYOUT_COLOR};
        Subpass sub{0,0,0,nullptr,1,&color,samples>1?&resolve:nullptr,&depthRef,0,nullptr};
        RenderPassInfo rpi{38,nullptr,0,samples>1?3u:2u,attachments,1,&sub,0,nullptr};
        vk.ok<R(*)(H,const RenderPassInfo*,const void*,H*)>("vkCreateRenderPass",vk.dev,&rpi,nullptr,&res.pass);
        H framebuffer_views[3]={samples>1?res.msColorView:res.outputView,
                                 samples>1?res.msDepthView:res.depthView,res.outputView};
        FrameInfo fi{37,nullptr,0,res.pass,samples>1?3u:2u,framebuffer_views,WIDTH,HEIGHT,1};
        vk.ok<R(*)(H,const FrameInfo*,const void*,H*)>("vkCreateFramebuffer",vk.dev,&fi,nullptr,&res.frame);
        shader(vk,k_vertex_gx_depth_spirv,sizeof(k_vertex_gx_depth_spirv),res.vs);
        shader(vk,k_fragment_gx_alpha_spirv,sizeof(k_fragment_gx_alpha_spirv),res.fs);
        // Stage 10: GX state-specific pipelines are created on first use,
        // not replaced by one incorrectly blended pipeline for every draw.
        // res.pipe remains a safe stage9 fallback for the rare unsupported state.
        ColorAttachment opaque{0,1,0,0,1,0,0,0xFu};
        res.pipe=create_pipeline(opaque,0u,0u);
        ColorAttachment translucent{1,6,7,0,1,7,0,0xFu};
        res.pipeBlend=create_pipeline(translucent,0u,0u);
        if(!external){
            CommandPoolInfo cpi{39,nullptr,2,family};
            vk.ok<R(*)(H,const CommandPoolInfo*,const void*,H*)>("vkCreateCommandPool",vk.dev,&cpi,nullptr,&res.commandPool);
            CmdAllocInfo cai{40,nullptr,res.commandPool,0,1};
            vk.ok<R(*)(H,const CmdAllocInfo*,H*)>("vkAllocateCommandBuffers",vk.dev,&cai,&res.command);
        }
        efb_converter=std::make_unique<EfbConverter>(vk,res,geometry.scale);
        masked_clears=std::make_unique<EfbMaskedClear>(vk,res,geometry.scale,samples);
        const char* optin=std::getenv("TLS_VK_TEV_GPU");
        if(external || (optin && std::strcmp(optin,"1")==0)){
            tev=std::make_unique<TEVGpu>(vk,res,native_recording,anisotropy_limit);
            tev->initialize(); // fail closed on missing shader pack
        }
        // Deliberately opt-in until full cumulative GPU validation. Original
        // and legacy paths never allocate effect resources.
        if(external){
            const char* gate=std::getenv("TLS_VK_DEV_BLOOM");
            const char* mode=std::getenv("TLS_BLOOM_MODE");
            if(gate && std::strcmp(gate,"1")==0 && mode && (std::strcmp(mode,"High")==0 || std::strcmp(mode,"Ultra")==0)){
                bloom=std::make_unique<BloomGpu>(vk,std::strcmp(mode,"Ultra")==0?2:1);
                bloom->initialize();
                if(const char* value=std::getenv("TLS_BLOOM_INTENSITY"))bloom_gain=tls_graphics::bloom::gain(F(std::atof(value))/100.f);
            }
            const char* shadow_gate=std::getenv("TLS_VK_DEV_SHADOW_GPU");
            const char* shadow_mode=std::getenv("TLS_SELF_SHADOW_V1");
            if(shadow_gate && !std::strcmp(shadow_gate,"1") && shadow_mode && !std::strcmp(shadow_mode,"1")){
                selfshadow=std::make_unique<SelfShadowGpu>(vk,WIDTH,HEIGHT,geometry.scale);
                selfshadow->initialize(res);
            }
            const char* ao_gate=std::getenv("TLS_VK_DEV_SSAO");
            const char* ao_mode=std::getenv("TLS_SSAO_MODE");
            if(ao_gate && std::strcmp(ao_gate,"1")==0 && ao_mode && (std::strcmp(ao_mode,"preview")==0||std::strcmp(ao_mode,"mask")==0)){
                const auto initial=std::strcmp(ao_mode,"mask")==0?tls_graphics::SsaoRuntimeMode::Mask:tls_graphics::SsaoRuntimeMode::On;
                if(ensure_ssao(initial)){
                    ssao_mode.active=ssao_mode.requested=initial;
                    ssao=ssao_resources[initial].get();
                }
            }
            std::fprintf(stderr,"[TLS Vulkan SSAO] viewport-v2 strength=2.5 cap=0.30 radius1080=32 taps=32 adaptive_distance=0.9..6\n[TLS Vulkan SSAO] startup mode=%s gate=%s configured=%s; F4 toggle, Shift+F4 mask, Ctrl+F4 AO debug\n",
                tls_graphics::SsaoRuntimeMode::name(ssao_mode.active),ao_gate?ao_gate:"(unset)",ao_mode?ao_mode:"(unset)");
            const char* dof_gate=std::getenv("TLS_VK_DEV_DOF");
            const char* dof_mode=std::getenv("TLS_DOF_QUALITY");
            dof_enabled=dof_gate && std::strcmp(dof_gate,"1")==0 && dof_mode && (std::strcmp(dof_mode,"High")==0 || std::strcmp(dof_mode,"high")==0);
        }

    }

    H create_pipeline(const ColorAttachment& attachment,U bpDepth,U cullMode,
                      uint16_t tev_shader=UINT16_MAX,U logic_enable=0,U logic_op=0,U topology=3,H warm_vs=nullptr,H warm_fs=nullptr,uint32_t diagnostic_key=UINT32_MAX,bool generic=false) {
        const bool full_tev=(tev_shader!=UINT16_MAX)||bool(warm_vs&&warm_fs);
        if(full_tev){
            if(!tev)throw std::runtime_error("TEV pipeline requested without GPU resources");
            if(!warm_vs||!warm_fs)tev->ensure_shader(tev_shader);
        }
        StageInfo stages[3]={{18,nullptr,0,1,full_tev?(warm_vs?warm_vs:tev->vert_modules[tev_shader]):res.vs,"main",nullptr},
                             {18,nullptr,0,16,full_tev?(warm_fs?warm_fs:tev->frag_modules[tev_shader]):res.fs,"main",nullptr},{}};
        const bool expand=native_recording && full_tev && topology!=3;
        if(expand)stages[2]={18,nullptr,0,8,tev->geometry_module(topology),"main",nullptr};
        VertexBinding vb{0,full_tev?tls_vk_tev::GX_VERTEX_STRIDE:20u,0};
        VertexAttrib va[13]{};
        U count=2;
        if(full_tev){
            count=(U)tls_vk_tev::GX_VERTEX_ATTRIBUTES.size();
            for(U i=0;i<count;++i){const auto& a=tls_vk_tev::GX_VERTEX_ATTRIBUTES[i];
                va[i]={a.location,0,a.format,a.offset};}
        }else{
            va[0]={0,0,106,0};va[1]={1,0,103,12};
        }
        VertexInput vi{19,nullptr,0,1,&vb,count,va};
        InputAssembly ia{20,nullptr,0,topology,0};
        Viewport vp{0,0,(F)WIDTH,(F)HEIGHT,0,1};Rect2 sc{{0,0},{WIDTH,HEIGHT}};
        ViewportState vps{22,nullptr,0,1,&vp,1,&sc};
        // GX cull back/front maps to Vulkan winding after top-first Y conversion.
        Raster ra{23,nullptr,0,0,0,0,cullMode,1,0,0,0,0,1};
        Multisample ms{24,nullptr,0,samples,0,0,nullptr,0,0};
        ColorBlend cb{26,nullptr,0,logic_enable,logic_op,1,&attachment,{0,0,0,0}};
        const auto depth=tls_graphics::depth_state(bpDepth);
        DepthStencilInfo ds{25,nullptr,0,depth.test?1u:0u,depth.write?1u:0u,
                             depth.compare,0u,0u,{},{},0.f,1.f};
        const U dynamic_states[]={1,0}; // scissor and viewport for native GX TEV
        DynamicStateInfo dyn{27,nullptr,0,(native_recording && full_tev)?2u:1u,dynamic_states};
        GraphicsPipeline gp{28,nullptr,0,expand?3u:2u,stages,&vi,&ia,nullptr,&vps,&ra,&ms,&ds,&cb,&dyn,
                            full_tev?(generic?tev->hybrid_pipeline_layout:tev->pipeline_layout):res.pipelineLayout,res.pass,0,nullptr,-1};
        H pipeline=nullptr;
        const R rc=[&]{
            tls_6e_trace::Scope call("6k_vkCreateGraphicsPipelines",tev_shader,diagnostic_key==UINT32_MAX?topology:diagnostic_key);
#ifdef TLS_NATIVE_VULKAN
            if(exact_startup_diagnostics){std::fprintf(stderr,"[TLS Vulkan 6M] exact pipeline begin: state=%08x vs=%p fs=%p\n",diagnostic_key,warm_vs,warm_fs);std::fflush(stderr);}
#endif
            const auto result=vk.devaddr<R(*)(H,H,U,const GraphicsPipeline*,const void*,H*)>("vkCreateGraphicsPipelines")(
                vk.dev,vk.pipeline_cache,1,&gp,nullptr,&pipeline);
#ifdef TLS_NATIVE_VULKAN
            if(exact_startup_diagnostics){std::fprintf(stderr,"[TLS Vulkan 6M] exact pipeline end: state=%08x vs=%p fs=%p result=%d\n",diagnostic_key,warm_vs,warm_fs,result);std::fflush(stderr);}
#endif
            return result;
        }();
        if(rc!=0||!pipeline){if(pipeline)vk.devaddr<void(*)(H,H,const void*)>("vkDestroyPipeline")(vk.dev,pipeline,nullptr);
            throw std::runtime_error("vkCreateGraphicsPipelines returned "+std::to_string(rc));}
        return pipeline;
    }
    // Direct translation of the GX PE blend and color-update state already
    // implemented by the working GL renderer. The old Stage 9 pipeline used
    // SRC_ALPHA/ONE_MINUS_SRC_ALPHA regardless of the BP factor settings.
    // The audited native TEV pack has identical primary and secondary colors.
    // Use ordinary source factors; only the old diagnostic path
    // retains its previous approximation; it is not the native backend.
#ifdef TLS_NATIVE_VULKAN
    static bool native_pipeline_state(const tls_gx_shared::DrawRange& d,uint16_t shader_id,tls_vk_recipes::State& out){
        if(shader_id==UINT16_MAX)return false;
        const U primitive=d.primitive&0xf8u;
        const U topology=primitive==0xb8?0u:primitive>=0xa8?1u:3u;
        const U gx_cull=topology==3?((d.bp_gen>>14)&3u):0u;
        if(gx_cull==3u)return false;
        const U cull=(gx_cull==1u)?2u:(gx_cull==2u)?1u:0u;
        const auto* binary=tls_vk_runtime_shaders::cache().find(shader_id);
        out=tls_vk_recipes::State::make(d.bp_blend,(d.bp_format&7u)==1u,binary&&binary->dual,d.bp_depth&31u,cull,topology);
        return true;
    }
#endif
    H pipeline_for(const tls_gx_shared::DrawRange& d,Result& report,
                   uint16_t tev_shader=UINT16_MAX) {
        const U cm=d.bp_blend;
        const bool has_alpha=(d.bp_format&7u)==1u;
        const U color_mask=(cm&8u)?7u:0u;
        const U alpha_mask=((cm&16u)&&has_alpha)?8u:0u;
        // A disabled color write mask is not a disabled draw: GX can still
        // test/write EFB depth. Native mode preserves those draws, matching GL.
        if(!native_recording && !(color_mask|alpha_mask)) {++report.skipped_color_mask_draws;return nullptr;}
        if(!native_recording && (cm&2u) && !(cm&1u) && ((cm>>12)&15u)!=3u){
            // Device was created without logicOp feature enabled; never
            // sneak a VkPipelineColorBlendStateCreateInfo with logicOpEnable=1.
            ++report.skipped_unsupported_logic_draws;return nullptr;
        }
        const U z=d.bp_depth&31u;
        const U primitive=d.primitive&0xf8u;
        const U topology=native_recording?(primitive==0xb8?0u:primitive>=0xa8?1u:3u):3u;
        // GX face culling applies to polygons, never lines or points.
        const U gx_cull=topology==3?((d.bp_gen>>14)&3u):0u;
        if(gx_cull==3u)return nullptr; // GX explicitly culls all faces
        const U cull=(gx_cull==1u)?2u:(gx_cull==2u)?1u:0u;
#ifdef TLS_NATIVE_VULKAN
        if(native_recording && tev_shader!=UINT16_MAX){
            tls_vk_recipes::State state{};
            return native_pipeline_state(d,tev_shader,state)?native_pipeline_for(state,tev_shader,report):nullptr;
        }
#endif
        // Combine fixed blend, depth-test/write, and GX face-cull state.
        const uint64_t key=uint64_t(cm&0xffffffu)|(uint64_t(has_alpha)<<24)|
                           (uint64_t(z)<<25)|(uint64_t(gx_cull)<<30)|
                           (uint64_t(uint32_t(tev_shader)+1u)<<32)|(uint64_t(topology)<<49);
        if(auto it=blend_pipelines.find(key);it!=blend_pipelines.end()) return it->second;
        if(blend_pipelines.size()>=(native_recording?MAX_BLEND_PIPELINES:512u)){
            ++report.skipped_blend_pipeline_draws;return nullptr;
        }
        ColorAttachment ca{0,1,0,0,1,0,0,color_mask|alpha_mask};
        if(cm&1u){
            ca.blend=1;
            if((cm>>11)&1u){
                ca.srcColor=1;ca.dstColor=1;ca.colorOp=2;
                ca.srcAlpha=1;ca.dstAlpha=1;ca.alphaOp=2;
            }else{
                const U da=has_alpha?8u:1u, ida=has_alpha?9u:0u;
                const U src[8]={0,1,4,5,6,7,da,ida};
                const U dst[8]={0,1,2,3,6,7,da,ida};
                ca.srcColor=src[(cm>>8)&7u];ca.dstColor=dst[(cm>>5)&7u];
                ca.srcAlpha=ca.srcColor;ca.dstAlpha=ca.dstColor;
            }
        }
        U logic_enable=0,logic_op=0;
        if(native_recording && tev_shader!=UINT16_MAX){
            bool dual=false;
#ifdef TLS_NATIVE_VULKAN
            if(const auto* binary=tls_vk_runtime_shaders::cache().find(tev_shader))dual=binary->dual;
#endif
            const auto pe=dual?tls_vk_pe::decode(cm,has_alpha):tls_vk_pe::decode_single_source(cm,has_alpha);
            ca={pe.blend,pe.src,pe.dst,pe.op,pe.src,pe.dst,pe.op,pe.mask};
            logic_enable=pe.logic;logic_op=pe.logic_op;
        }
        H pipe=create_pipeline(ca,z,cull,tev_shader,logic_enable,logic_op,topology);
        blend_pipelines.emplace(key,pipe);
        ++report.blend_variants_created;
        return pipe;
    }
    void preallocate_uploads(){
        // Existing second bank is required on the next GX batch anyway.
        // Move that allocation before first presentation, with no in-flight work.
        if(native_recording){tev->select_slot(1);tev->select_slot(0);std::fprintf(stderr,"[TLS Vulkan 6M] GX stream banks prepared: 2\n");}
        if(native_recording&&pooled_uploads){
            const unsigned count=upload_block_bytes>=16ull*1024*1024?4u:1u;
            for(auto& slot:upload_blocks)for(unsigned i=0;i<count;++i)init_upload_block(slot[i]);
            std::fprintf(stderr,"[TLS Vulkan 6K] upload arena startup: blocks=%llu bytes=%llu\n",(unsigned long long)arena_blocks,(unsigned long long)(arena_blocks*upload_block_bytes));
        }
    }
    ~Persistent() {
#ifdef TLS_NATIVE_VULKAN
        clear_lookahead();
#endif
        // Previous render waits for graphics queue idle; destructor waits again
        // before destroying any resources potentially referenced by commands.
        auto wait=vk.devaddr<R(*)(H)>("vkDeviceWaitIdle");wait(vk.dev);
        auto destroy_pipe=vk.devaddr<void(*)(H,H,const void*)>("vkDestroyPipeline");
#ifdef TLS_NATIVE_VULKAN
        if(native_recording){
            cache_footprint();
            std::fprintf(stderr,"[TLS Vulkan 6K] hybrid summary: active=%u generic_ready=%zu fallback_requests=%llu promotions=%llu missing_state=%llu compile_errors=%llu early_texture_reuses=%llu\n",unsigned(hybrid_active),hybrid_pipelines.size(),(unsigned long long)hybrid_requests,(unsigned long long)hybrid_promotions,(unsigned long long)hybrid_missing,(unsigned long long)hybrid_compile_errors,(unsigned long long)early_texture_reuses);
            for(auto& h:hybrid_pipelines)if(h.second)destroy_pipe(vk.dev,h.second,nullptr);
            hybrid_pipelines.clear();
            std::fprintf(stderr,"[TLS Vulkan 6H] readback summary: optimized=%u hits=%llu misses=%llu direct_bytes=%llu\n",unsigned(readback_optimized),(unsigned long long)read_cache_hits,(unsigned long long)read_cache_misses,(unsigned long long)read_direct_bytes);
            std::fprintf(stderr,"[TLS Vulkan 6O] exact lookahead: retained=%u ready_promotions=%llu speculative_failures=%llu\n",unsigned(retain_exact_lookahead),(unsigned long long)exact_ready_promotions,(unsigned long long)exact_ready_failures);
            std::fprintf(stderr,"[TLS Vulkan 6D] pipeline lookahead: started=%llu used=%llu failures=%llu discarded=%llu compile_us=%llu join_us=%llu enabled=%u\n",(unsigned long long)lookahead.started,(unsigned long long)lookahead.used,(unsigned long long)lookahead.failed,(unsigned long long)lookahead.discarded,(unsigned long long)lookahead.compile_us,(unsigned long long)lookahead.join_us,unsigned(lookahead_enabled));
            std::fprintf(stderr,"[TLS Vulkan 6D] XFB capture interval: samples=%llu total_us=%llu max_us=%llu bins_le_16667_25000_33334_40000_50000_66667_100000_250000_us=",(unsigned long long)xfb_intervals.samples,(unsigned long long)xfb_intervals.total,(unsigned long long)xfb_intervals.max);
            for(auto n:xfb_intervals.bins)std::fprintf(stderr,"%llu,",(unsigned long long)n);std::fprintf(stderr,"\n");
            bool saved=!recipe_path.empty()&&tls_vk_recipes::save(recipe_path,recipes);
            if(saved){
                // Verify the full snapshot before discarding a journal. Preserve
                // incomplete old journals for inspection and recovery.
                try{if(tls_vk_recipes::encode(tls_vk_recipes::load(recipe_path))==tls_vk_recipes::encode(recipes)){
                    if(journal_recovery_complete)for(const auto& j:prior_journals)tls_vk_cache_io::cleanup(j);
                    tls_vk_cache_io::cleanup(recipe_journal);
                }else saved=false;}catch(...){saved=false;}
            }
            std::fprintf(stderr,"[TLS Vulkan cache] recipe persistence: journal_writes=%llu journal_failures=%llu rejected=%llu previously_known_live=%llu new_live=%llu evicted_warm=%llu snapshot_saved=%u\n",(unsigned long long)journal_writes,(unsigned long long)journal_failures,(unsigned long long)recipe_rejections,(unsigned long long)recipe_known_live,(unsigned long long)recipe_new_live,(unsigned long long)warm_evicted,unsigned(saved));
            std::fprintf(stderr,"[TLS Vulkan perf] pipeline summary: warmed=%llu used=%llu live=%llu slow10ms=%llu live_max_us=%llu live_total_us=%llu known=%zu saved=%u\n",
                (unsigned long long)warm_created,(unsigned long long)warm_used,(unsigned long long)live_created,(unsigned long long)live_slow,(unsigned long long)live_max_us,(unsigned long long)live_total_us,recipes.size(),unsigned(saved));
            std::fprintf(stderr,"[TLS Vulkan perf] draw batching summary: indexed_calls=%llu merged_ranges=%llu\n",(unsigned long long)indexed_draw_calls,(unsigned long long)coalesced_ranges);
            std::fprintf(stderr,"[TLS Vulkan perf] dirty state summary: scissor_skipped=%llu viewport_skipped=%llu descriptor_skipped=%llu\n",(unsigned long long)state_scissor_skipped,(unsigned long long)state_viewport_skipped,(unsigned long long)state_descriptor_skipped);
            std::fprintf(stderr,"[TLS Vulkan perf] batch summary: count=%llu slow40ms=%llu wait_max_us=%llu record_max_us=%llu submit_max_us=%llu\n",(unsigned long long)batch_count,(unsigned long long)batch_slow,(unsigned long long)batch_wait_max_us,(unsigned long long)batch_record_max_us,(unsigned long long)batch_submit_max_us);
            for(auto& group:warmed)for(auto& p:group.second)if(p.second)destroy_pipe(vk.dev,p.second,nullptr);
            warmed.clear();
        }
#endif
        for(auto& entry:blend_pipelines)if(entry.second)destroy_pipe(vk.dev,entry.second,nullptr);
        blend_pipelines.clear();
        tev.reset(); // release TEV descriptors/samplers BEFORE their image views
        bloom.reset();dof.reset();retired_dof.clear();selfshadow.reset();ssao=nullptr;for(auto& resource:ssao_resources)resource.reset();
        if(native_recording)std::fprintf(stderr,"[TLS Vulkan 6L] texture pool summary: prewarmed=%llu spare_hits=%llu parked=%llu evicted=%llu spare_bytes=%llu live_created=%llu page_allocs=%llu live_page_allocs=%llu suballocs=%llu dedicated=%llu live_dedicated=%llu pool_fallbacks=%llu committed=%llu page_live=%llu page_peak=%llu physical_bytes=%llu\n",
            (unsigned long long)prewarmed_textures,(unsigned long long)spare_hits,(unsigned long long)spare_parked,(unsigned long long)spare_evicted,
            (unsigned long long)spare_bytes,(unsigned long long)texture_created_live,(unsigned long long)texture_page_allocs,(unsigned long long)(texture_page_allocs-startup_page_allocs),(unsigned long long)texture_suballocs,
            (unsigned long long)texture_dedicated,(unsigned long long)(texture_dedicated-startup_dedicated),(unsigned long long)texture_pool_fallbacks,(unsigned long long)texture_page_committed,(unsigned long long)texture_page_live,
            (unsigned long long)texture_page_peak,(unsigned long long)texture_physical_bytes());
        for(auto& t:gpu_textures)release(t);
        clear_texture_spares();
        trim_texture_pages(true);
        for(auto& slot:upload_blocks)for(auto& block:slot)destroy_upload_block(block);
        if(native_recording)std::fprintf(stderr,"[TLS Vulkan 6I] allocation summary: arena_uploads=%llu arena_bytes=%llu fallback=%llu blocks=%llu recycled_images=%llu efb_pool_limit=%llu efb_pool_rejected=%llu\n",
            (unsigned long long)arena_uploads,(unsigned long long)arena_bytes,(unsigned long long)arena_fallbacks,(unsigned long long)arena_blocks,
            (unsigned long long)recycled_texture_images,(unsigned long long)efb_pool_limit,(unsigned long long)efb_pool_rejected);
        if(native_recording)std::fprintf(stderr,"[TLS Vulkan 6N] EFB memory summary: page_allocs=%llu live_page_allocs=%llu suballocs=%llu dedicated=%llu live_dedicated=%llu fallbacks=%llu page_committed=%llu page_live=%llu page_peak=%llu physical_bytes=%llu\n",
            (unsigned long long)efb_page_allocs,(unsigned long long)(efb_page_allocs-efb_startup_pages),(unsigned long long)efb_page_suballocs,(unsigned long long)efb_dedicated,(unsigned long long)(efb_dedicated-efb_startup_dedicated),(unsigned long long)efb_page_fallbacks,(unsigned long long)efb_page_committed,(unsigned long long)efb_page_live,(unsigned long long)efb_page_peak,(unsigned long long)efb_physical_bytes());
        for(auto& pair:efb_images)destroy_efb_resources(pair.second);
        efb_images.clear();
        for(auto& t:retired_efb_images)destroy_efb_resources(t);
        retired_efb_images.clear();
        for(auto& b:pending_retire){for(auto& t:b.efb)destroy_efb_resources(t);b.efb.clear();b.dof.clear();}
        if(native_recording){
            std::fprintf(stderr,"[TLS Vulkan 6M] EFB reserve summary: prewarmed=%llu bytes=%llu hits=%llu runtime_fresh=%llu\n",(unsigned long long)efb_prewarmed,(unsigned long long)efb_prewarm_bytes,(unsigned long long)efb_prewarm_hits,(unsigned long long)efb_fresh);
            std::fprintf(stderr,"[TLS Vulkan perf] EFB pool summary: fresh=%llu reused=%llu discarded=%llu peak_bytes=%llu\n",
                (unsigned long long)efb_fresh,(unsigned long long)efb_reused,(unsigned long long)efb_pool_discarded,(unsigned long long)efb_pool_peak);
            if(msaa_depth)std::fprintf(stderr,"[TLS Vulkan perf] MSAA depth summary: resolves=%llu full=%llu pixels=%llu cache_hits=%llu\n",
                (unsigned long long)msaa_depth->calls,(unsigned long long)msaa_depth->full_calls,(unsigned long long)msaa_depth->pixels,(unsigned long long)msaa_depth->cache_hits);
            if(msaa_depth){
                std::fprintf(stderr,"[TLS Vulkan 6D] depth coverage: partial=%llu avoided_pixels=%llu enabled=%u\n",(unsigned long long)msaa_depth->partial_calls,(unsigned long long)msaa_depth->avoided_pixels,unsigned(msaa_depth->exact_coverage));
                constexpr const char* names[]={"legacy","readback","selfshadow","ssao","depth_copy"};
                for(unsigned i=0;i<MsaaDepthResolve::ConsumerCount;++i)
                    std::fprintf(stderr,"[TLS Vulkan 6C] depth consumer=%s requests=%llu resolves=%llu pixels=%llu\n",names[i],(unsigned long long)msaa_depth->requested[i],(unsigned long long)msaa_depth->executed[i],(unsigned long long)msaa_depth->resolved_pixels[i]);
            }
        }
        clear_efb_pool();trim_efb_pages(true);
    }
    void release_texture_staging(GpuTexture& t){
        if(!t.staging&&!t.staging_memory)return;
        tls_6e_trace::Scope staging_trace("6h_texture_staging_release",t.id,t.revision,100);
        if(t.staging)vk.devaddr<void(*)(H,H,const void*)>("vkDestroyBuffer")(vk.dev,t.staging,nullptr);
        if(t.staging_memory)vk.devaddr<void(*)(H,H,const void*)>("vkFreeMemory")(vk.dev,t.staging_memory,nullptr);
        t.staging=t.staging_memory=nullptr;
    }
    void release(GpuTexture& t){
        if(!t.view&&!t.image&&!t.staging&&!t.memory&&!t.staging_memory&&!t.allocation_bytes){t={};return;}
        tls_6e_trace::Scope release_trace("6h_texture_release",t.id,t.revision,100);
        auto dv=vk.devaddr<void(*)(H,H,const void*)>("vkDestroyImageView");
        auto di=vk.devaddr<void(*)(H,H,const void*)>("vkDestroyImage");
        auto db=vk.devaddr<void(*)(H,H,const void*)>("vkDestroyBuffer");
        auto dm=vk.devaddr<void(*)(H,H,const void*)>("vkFreeMemory");
        if(t.view)dv(vk.dev,t.view,nullptr);
        if(t.image)di(vk.dev,t.image,nullptr);
        if(t.staging)db(vk.dev,t.staging,nullptr);
        if(t.memory){
            if(t.memory_page!=UINT32_MAX)return_texture_range(t.memory_page,t.memory,t.memory_offset,t.allocation_bytes);
            else dm(vk.dev,t.memory,nullptr);
        }
        if(t.staging_memory)dm(vk.dev,t.staging_memory,nullptr);
        texture_allocated_bytes-=t.allocation_bytes;
        t={};
    }
    void clear_texture_spares(){
        for(auto& t:spare_textures){release(t);++spare_evicted;}
        spare_textures.clear();spare_bytes=0;
    }
    bool park_texture(GpuTexture& t){
        // Caller already excludes every exact requested or in-flight revision.
        // Verify retirement independently before removing the guest identity.
        if(!native_recording||!texture_spares_enabled||!t.id||!t.image||!t.view||!t.shader_layout||
           t.last_frame>gx_completed||t.allocation_bytes>spare_limit)return false;
        // Do not fill the pool permanently with obsolete shapes. For the
        // first ~100 seconds preserve as-yet-unused startup seed shapes.
        while(spare_textures.size()>=MAX_SPARE_TEXTURES||t.allocation_bytes>spare_limit-spare_bytes){
            size_t oldest=SIZE_MAX;
            for(size_t i=0;i<spare_textures.size();++i){
                const auto& spare=spare_textures[i];
                if(!spare.shader_layout&&gx_completed<3000)continue;
                if(oldest==SIZE_MAX||spare.last_frame<spare_textures[oldest].last_frame)oldest=i;
            }
            if(oldest==SIZE_MAX)return false;
            spare_bytes-=spare_textures[oldest].allocation_bytes;
            release(spare_textures[oldest]);++spare_evicted;
            spare_textures[oldest]=spare_textures.back();spare_textures.pop_back();
        }
        release_texture_staging(t);
        t.id=0;t.revision=0;t.last_frame=gx_completed;
        spare_bytes+=t.allocation_bytes;spare_textures.push_back(t);t={};++spare_parked;return true;
    }
    bool take_spare(GpuTexture& slot,U w,U h,U m){
        if(!texture_spares_enabled||!native_recording)return false;
        for(size_t i=0;i<spare_textures.size();++i){
            const auto& t=spare_textures[i];
            if(t.w!=w||t.h!=h||t.mip_levels!=m)continue;
            if(slot.image||slot.view||slot.memory)throw std::logic_error("spare texture destination occupied");
            slot=t;spare_bytes-=t.allocation_bytes;
            spare_textures[i]=spare_textures.back();spare_textures.pop_back();++spare_hits;
            tls_6e_trace::mark("6l_texture_spare_hit",w,h);return true;
        }
        return false;
    }
    void create_decoded_image(GpuTexture& slot,U w,U h,U levels,Sz limit=UINT64_MAX){
        // Create into an isolated temporary; any failure destroys the image
        // BEFORE returning its suballocated region. Existing slot untouched.
        GpuTexture t;t.w=w;t.h=h;t.mip_levels=levels;
        try{
            const Sz logical=native_recording?NATIVE_TEXTURE_BUDGET-texture_allocated_bytes:UINT64_MAX;
            if(!native_recording||!texture_requirements2){
                make_image(vk,w,h,IMG_TX_DST|4,t.image,t.memory,levels,&t.allocation_bytes,std::min(logical,limit));
                texture_allocated_bytes+=t.allocation_bytes;
            }else{
                tls_6e_trace::Scope create("6h_image_create",w,h,100);
                const ImageInfo ci{14,nullptr,0,1,FMT_RGBA8,{w,h,1},levels,1,1,0,IMG_TX_DST|4,0,0,nullptr,LAYOUT_UNDEF};
                vk.ok<R(*)(H,const ImageInfo*,const void*,H*)>("vkCreateImage",vk.dev,&ci,nullptr,&t.image);
                DedicatedReq dedicated{1000127000,nullptr,0,0};MemReq2 req2{1000146003,&dedicated,{}};
                ImageReq2Info ii{1000146001,nullptr,t.image};
                vk.devaddr<void(*)(H,const ImageReq2Info*,MemReq2*)>("vkGetImageMemoryRequirements2KHR")(vk.dev,&ii,&req2);
                const auto& req=req2.requirements;
                if(!req.size||req.size>logical||req.size>limit)throw std::runtime_error("decoded texture allocation exceeds budget");
                if(!dedicated.requires_dedicated&&!dedicated.prefers&&take_texture_range(req,t.memory,t.memory_page,t.memory_offset)){
                    t.allocation_bytes=req.size;texture_allocated_bytes+=req.size;
                }else{
                    if(texture_pages_enabled&&!dedicated.requires_dedicated&&!dedicated.prefers)++texture_pool_fallbacks;
                    if(req.size>texture_budget_left())trim_texture_pages(true);
                    if(req.size>texture_budget_left())throw std::runtime_error("decoded texture committed-memory budget exhausted");
                    DedicatedAlloc da{1000127001,nullptr,t.image,nullptr};
                    for(U type=0;type<texture_mem_props.typeCount&&type<32;++type)if((req.bits&(1u<<type))&&(texture_mem_props.types[type].flags&1u)){
                        const MemAlloc ai{5,&da,req.size,type};
                        R rc;
                        {tls_6e_trace::Scope trace("6h_memory_allocate",req.size,1,100);
                        rc=vk.devaddr<R(*)(H,const MemAlloc*,const void*,H*)>("vkAllocateMemory")(vk.dev,&ai,nullptr,&t.memory);}
                        if(rc==0&&t.memory)break;
                        t.memory=nullptr;
                    }
                    if(!t.memory)throw std::runtime_error("dedicated decoded texture allocation failed");
                    t.allocation_bytes=req.size;texture_allocated_bytes+=req.size;++texture_dedicated;
                }
                vk.ok<R(*)(H,H,H,Sz)>("vkBindImageMemory",vk.dev,t.image,t.memory,t.memory_offset);
            }
            t.view=image_view(vk,t.image,levels);
            slot.image=t.image;slot.view=t.view;slot.memory=t.memory;slot.allocation_bytes=t.allocation_bytes;
            slot.memory_page=t.memory_page;slot.memory_offset=t.memory_offset;slot.w=w;slot.h=h;slot.mip_levels=levels;
            t={};
        }catch(...){release(t);throw;}
    }
    void prewarm_decoded_textures(){
        if(!native_recording||!texture_spares_enabled)return;
        const auto begin=std::chrono::steady_clock::now();
        for(const auto& shape:tls_vk_texture_pool_6l::observed_burst){
            for(U n=0;n<shape.count&&spare_textures.size()<MAX_SPARE_TEXTURES;++n){
                if(spare_bytes>=prewarm_limit)break;
                GpuTexture t;
                try{
                    create_decoded_image(t,shape.w,shape.h,shape.levels,prewarm_limit-spare_bytes);
                    spare_bytes+=t.allocation_bytes;spare_textures.push_back(t);++prewarmed_textures;
                }catch(const std::exception&){release(t);break;} // optional startup reserve only
            }
        }
        startup_page_allocs=texture_page_allocs;startup_dedicated=texture_dedicated;
        std::fprintf(stderr,"[TLS Vulkan 6L] decoded texture prewarm: ready=%llu bytes=%llu pages=%llu elapsed_ms=%lld\n",
            (unsigned long long)prewarmed_textures,(unsigned long long)spare_bytes,(unsigned long long)texture_page_allocs,
            (long long)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-begin).count());
    }
    void destroy_efb_resources(EfbTexture& e) {
        if(e.frame)vk.devaddr<void(*)(H,H,const void*)>("vkDestroyFramebuffer")(vk.dev,e.frame,nullptr);
        if(e.view)vk.devaddr<void(*)(H,H,const void*)>("vkDestroyImageView")(vk.dev,e.view,nullptr);
        if(e.image)vk.devaddr<void(*)(H,H,const void*)>("vkDestroyImage")(vk.dev,e.image,nullptr);
        if(e.memory){
            if(e.memory_page!=UINT32_MAX)return_efb_range(e);
            else vk.devaddr<void(*)(H,H,const void*)>("vkFreeMemory")(vk.dev,e.memory,nullptr);
        }
        efb_allocated_bytes-=e.allocation_bytes;
        e={};
    }
    void prewarm_efb_targets(){
        if(!native_recording||!efb_converter)return;
        const char* off=std::getenv("TLS_VK_6M_EFB_PREWARM_OFF");if(off&&!std::strcmp(off,"1"))return;
        const auto start=std::chrono::steady_clock::now();
        const Sz cap=tls_vk_efb_prewarm::budget(efb_pool_limit,native_efb_budget);
        // New never-used images enter only the free pool, not the address /
        // revision cache. No commands, image transitions or guest data.
        try{free_efb_images.reserve(efb_pool_count);}catch(...){return;}
        for(const auto& shape:tls_vk_efb_prewarm::observed)for(U n=0;n<shape.count;++n){
            if(free_efb_images.size()>=efb_pool_count||efb_pool_bytes>=cap)break;
            EfbTexture t{};t.w=shape.w*geometry.scale;t.h=shape.h*geometry.scale;
            const auto bytes_left=cap-efb_pool_bytes;
            if(Sz(t.w)*t.h*4>bytes_left)break;
            try{
                create_efb_image(t,bytes_left);
                const Sz bytes=t.allocation_bytes;
                t.view=image_view(vk,t.image);t.frame=efb_converter->create_frame(t.view,t.w,t.h);
                t.startup_spare=true;
                free_efb_images.push_back(t);efb_pool_bytes+=bytes;efb_prewarm_bytes+=bytes;++efb_prewarmed;
                efb_pool_peak=std::max<uint64_t>(efb_pool_peak,efb_pool_bytes);
                tls_6e_trace::mark("6m_efb_prewarm_shape",t.w,t.h);
            }catch(const std::exception& err){destroy_efb_resources(t);std::fprintf(stderr,"[TLS Vulkan 6M] EFB prewarm optional allocation stopped: %s\n",err.what());break;}
        }
        reserve_efb_headroom();efb_startup_pages=efb_page_allocs;efb_startup_dedicated=efb_dedicated;
        std::fprintf(stderr,"[TLS Vulkan 6N] EFB startup memory: pages=%llu dedicated=%llu physical_bytes=%llu\n",(unsigned long long)efb_startup_pages,(unsigned long long)efb_startup_dedicated,(unsigned long long)efb_physical_bytes());
        std::fprintf(stderr,"[TLS Vulkan 6M] EFB prewarm: ready=%llu bytes=%llu cap=%llu elapsed_ms=%lld\n",(unsigned long long)efb_prewarmed,(unsigned long long)efb_prewarm_bytes,(unsigned long long)cap,(long long)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-start).count());
    }
    void clear_efb_pool(){
        for(auto& t:free_efb_images){destroy_efb_resources(t);++efb_pool_discarded;}
        free_efb_images.clear();efb_pool_bytes=0;
    }
    // A retired image can enter the free pool only after the fence for the
    // batch which last had access to that exact revision completes.
    void recycle_efb_versions(std::vector<EfbTexture>& versions) {
        for(auto& t:versions){
            if(native_recording&&t.has_pixels&&!t.set&&free_efb_images.size()<efb_pool_count&&
               t.allocation_bytes<=efb_pool_limit-efb_pool_bytes){
                efb_pool_bytes+=t.allocation_bytes;
                t.addr=0;t.serial=0;t.has_pixels=false;t.recycled_layout=true;t.startup_spare=false;
                free_efb_images.push_back(t);t={};
                if(efb_pool_bytes>efb_pool_peak)efb_pool_peak=efb_pool_bytes;
            }else {if(native_recording&&t.has_pixels&&!t.set)++efb_pool_rejected;destroy_efb_resources(t);}
        }
        versions.clear();
    }
    void release_completed_efb_versions(){recycle_efb_versions(retired_efb_images);}
    void begin_stream_slot(U slot,uint64_t serial,uint64_t completed){
        if(slot>1||!serial||completed>=serial||serial<=gx_serial||completed<gx_completed)
            throw std::logic_error("invalid GX stream retirement counter");
        // Slot reuse was completed by FrameScheduler; independently check
        // the prior upload serial before resetting offsets. No in-flight data
        // may be overwritten, including when readback submissions intervene.
        upload_slots.begin(slot,serial,completed);
        for(auto& b:upload_blocks[slot])b.cursor=0;
        gx_slot=slot;gx_serial=serial;gx_completed=completed;
        for(auto& b:pending_retire)if(b.serial&&b.serial<=completed){
            recycle_efb_versions(b.efb);b.dof.clear();b.serial=0;
        }
        if(pending_retire[slot].serial||!retired_efb_images.empty()||!retired_dof.empty())
            throw std::logic_error("GX slot reused before retirement");
        tev->select_slot(slot);
    }
    void end_stream_slot(){
        auto& b=pending_retire[gx_slot];
        if(b.serial)throw std::logic_error("unretired GX slot");
        b.serial=gx_serial;b.efb.swap(retired_efb_images);b.dof.swap(retired_dof);
    }
    bool stream_memory_pressure()const noexcept {
        // Allow the older batch to retire under pressure before pinning a
        // second batch's resources. Keep original GPU memory safety budgets.
        return texture_physical_bytes()>NATIVE_TEXTURE_BUDGET/2 || efb_physical_bytes()>native_efb_budget/2;
    }
    const EfbTexture* exact_efb(U address,uint32_t serial) const {
        return tls_vk_efb_revision_cache::find(
            efb_images,retired_efb_images,address,serial);
    }
    // An EFB copy is an immutable GPU image VERSION, not an address slot.
    // Repeated writes, even at the same dimensions, must leave previously
    // captured copies intact for draws that reference their older serials.
    std::string efb_failure(const char* reason,const tls_gx_shared::EfbEvent& e) const {
        char detail[384];
        std::snprintf(detail,sizeof(detail),"%s serial=%u addr=%08x rect=%u,%u %ux%u out=%ux%u word=%06x active=%zu retired=%zu bytes=%llu budget=%llu",reason,
            unsigned(e.serial),unsigned(e.destination),unsigned(e.x),unsigned(e.y),unsigned(e.w),unsigned(e.h),unsigned(e.out_w),unsigned(e.out_h),unsigned(e.copy_word),
            efb_images.size(),retired_efb_images.size(),static_cast<unsigned long long>(efb_allocated_bytes),static_cast<unsigned long long>(native_efb_budget));
        return detail;
    }
    EfbTexture* efb_target(const tls_gx_shared::EfbEvent& e,Result& stats){
        tls_6e_trace::Scope target_trace("6h_efb_target",e.destination,e.serial,100);
        if(native_recording)copy_read_cache.invalidate(e.destination);
        if(!e.out_w || !e.out_h || e.out_w>tls_graphics::EFB_W || e.out_h>tls_graphics::EFB_H){
            if(native_recording)throw std::runtime_error(efb_failure("invalid EFB destination extent",e));
            ++stats.efb_unsupported_copies;return nullptr;
        }
        // Full TEV uses immutable per-draw descriptors populated with the image
        // view. Only the old single-texture diagnostic path needs a persistent
        // single-sampler descriptor per EFB image. The old shared 128-slot cap
        // was therefore an artificial limit on native EFB cache entries.
        H descriptor=nullptr;
        if(!native_recording){
            descriptor=tls_vk_efb_revision_cache::unused_descriptor_set(
                descriptor_sets,MAX_TEX_SLOTS+1,MAX_EFB_TEX_SLOTS,
                efb_images,retired_efb_images);
            if(!descriptor){++stats.efb_unsupported_copies;return nullptr;}
        } else if(efb_images.size()+retired_efb_images.size()>=NATIVE_EFB_IMAGE_LIMIT){
            throw std::runtime_error(efb_failure("native EFB safety image limit",e));
        }
        EfbTexture t{};
        t.addr=e.destination;t.w=e.out_w*geometry.scale;t.h=e.out_h*geometry.scale;
        t.set=descriptor;t.serial=e.serial;
        // Allocate before replacing the prior version. On allocation failure,
        // destroy only the newly created, not-yet-recorded objects.
        try{
            bool reused=false;
            if(native_recording){
                for(size_t i=0;i<free_efb_images.size();++i){
                    if(free_efb_images[i].w!=t.w||free_efb_images[i].h!=t.h)continue;
                    t=free_efb_images[i];efb_pool_bytes-=t.allocation_bytes;
                    free_efb_images[i]=free_efb_images.back();free_efb_images.pop_back();
                    t.addr=e.destination;t.serial=e.serial;
                    if(t.startup_spare){++efb_prewarm_hits;tls_6e_trace::mark("6m_efb_prewarm_hit",t.w,t.h);t.startup_spare=false;}
                    reused=true;++efb_reused;break;
                }
            }
            if(!reused){
                auto allocate=[&](){
                    create_efb_image(t,UINT64_MAX);
                    t.view=image_view(vk,t.image);t.frame=efb_converter->create_frame(t.view,t.w,t.h);
                };
                try{allocate();}catch(...){
                    // Free only already-retired pool resources, then retry once.
                    // Do not sacrifice the active or pending exact revisions.
                    if(!native_recording||free_efb_images.empty())throw;
                    const U w=t.w,h=t.h;destroy_efb_resources(t);clear_efb_pool();
                    t.addr=e.destination;t.serial=e.serial;t.w=w;t.h=h;t.set=descriptor;
                    allocate();
                }
                ++efb_fresh;
            }
            if(descriptor){
                DescImage di{res.sampler,t.view,LAYOUT_SHADER};
                DescWrite dw{35,nullptr,t.set,0,0,1,1,&di,nullptr,nullptr};
                vk.devaddr<void(*)(H,U,const DescWrite*,U,const void*)>("vkUpdateDescriptorSets")(
                    vk.dev,1,&dw,0,nullptr);
            }
            auto previous=efb_images.find(t.addr);
            if(previous!=efb_images.end()){
                retired_efb_images.emplace_back(std::move(previous->second));
                previous->second=t;
                ++stats.efb_reallocated_targets;
                return &previous->second;
            }
            return &efb_images.emplace(t.addr,t).first->second;
        }catch(const std::exception& err){
            destroy_efb_resources(t);
            throw std::runtime_error(efb_failure(err.what(),e));
        }
    }
    // The source decoded RGBA8 image is the SAME byte stream OpenGL uploads.
    // Command-buffer transfer and shader-read barriers are explicit Vulkan operations.
    void upload_texture(GpuTexture& slot,const tls_gx_shared::Texture& src,H descSet){
        tls_6e_trace::Scope upload_trace("6h_texture_upload",src.id,src.rgba.size(),100);
        const auto chain=tls_vk_mip::layout(src.width,src.height,src.levels);
        if(!chain.count || chain.bytes!=src.rgba.size())
            throw std::runtime_error("incomplete GPU texture mip payload");
        if(native_recording&&slot.id&&slot.last_frame>gx_completed)
            throw std::logic_error("decoded texture overwrite before GX fence retirement");
        bool recycled=native_recording&&pooled_uploads&&slot.id&&slot.image&&slot.view&&slot.last_frame<=gx_completed
            &&slot.w==src.width&&slot.h==src.height&&slot.mip_levels==chain.count;
        if(recycled){release_texture_staging(slot);++recycled_texture_images;}else{
            // Mismatched victims may be parked only by the pinned-range owner;
            // the general helper keeps its previous dedicated release behavior.
            release(slot);
            if(take_spare(slot,src.width,src.height,chain.count))recycled=slot.shader_layout;
        }
        slot.id=src.id;slot.revision=src.revision;slot.w=src.width;slot.h=src.height;slot.mip_levels=chain.count;
        H upload_buffer=nullptr;Sz upload_offset=0;
        if(!copy_upload(src.rgba,upload_buffer,upload_offset)){
            if(native_recording)++arena_fallbacks;
            make_buffer(vk,src.rgba.size(),1,VK_HOST_VISIBLE|VK_HOST_COHERENT,
                        slot.staging,slot.staging_memory,src.rgba.data());
            upload_buffer=slot.staging;
        }
        if(!slot.image){
            create_decoded_image(slot,src.width,src.height,chain.count);++texture_created_live;
            tls_6e_trace::mark("6l_texture_new_image",uint64_t(src.width)|(uint64_t(src.height)<<16),chain.count);
        }
        // Full native TEV has per-draw descriptors. Only the old diagnostic
        // renderer needs a fixed per-texture set.
        if(descSet){
            DescImage di{res.sampler,slot.view,LAYOUT_SHADER};
            DescWrite dw{35,nullptr,descSet,0,0,1,1,&di,nullptr,nullptr};
            vk.devaddr<void(*)(H,U,const DescWrite*,U,const void*)>("vkUpdateDescriptorSets")(
                vk.dev,1,&dw,0,nullptr);
        }
        record_texture_mips(vk,res.command,slot.image,upload_buffer,chain,upload_offset,recycled);
        slot.shader_layout=true;++live_texture_uploads;
    }
    void record_read(H command,U address,bool copy,U& w,U& h){
        if(!native_recording||!image_used)throw std::logic_error("EFB read before initialization");
        auto transfer=vk.devaddr<void(*)(H,H,U,H,U,const BufferImageCopy*)>("vkCmdCopyImageToBuffer");
        w=WIDTH;h=HEIGHT;
        if(copy){
            auto it=efb_images.find(address);
            if(it==efb_images.end()||!it->second.has_pixels){w=h=0;return;}
            auto& t=it->second;w=t.w;h=t.h;
            barrier(vk,command,t.image,LAYOUT_SHADER,LAYOUT_TRANSFER_SRC,ACCESS_SHADER_READ,ACCESS_TRANSFER_READ,FRAGMENT_STAGE,TRANSFER_STAGE);
            BufferImageCopy region{0,0,0,{1,0,0,1},{0,0,0},{w,h,1}};
            transfer(command,t.image,LAYOUT_TRANSFER_SRC,res.readback,1,&region);
            barrier(vk,command,t.image,LAYOUT_TRANSFER_SRC,LAYOUT_SHADER,ACCESS_TRANSFER_READ,ACCESS_SHADER_READ,TRANSFER_STAGE,FRAGMENT_STAGE);
        }else{
            // The resolved depth image is no longer updated at batch end.
            // Readback is a true depth consumer and requires the full surface.
            if(msaa_depth)msaa_depth->resolve(command,res,MsaaDepthResolve::Readback);
            BufferImageCopy color{0,0,0,{1,0,0,1},{0,0,0},{WIDTH,HEIGHT,1}};
            transfer(command,res.output,LAYOUT_TRANSFER_SRC,res.readback,1,&color);
            barrier(vk,command,res.depth,LAYOUT_DEPTH,LAYOUT_TRANSFER_SRC,ACCESS_DEPTH_WRITE|0x200u,ACCESS_TRANSFER_READ,DEPTH_STAGE,TRANSFER_STAGE,2);
            BufferImageCopy depth{Sz(WIDTH)*HEIGHT*4,0,0,{2,0,0,1},{0,0,0},{WIDTH,HEIGHT,1}};
            transfer(command,res.depth,LAYOUT_TRANSFER_SRC,res.readback,1,&depth);
            barrier(vk,command,res.depth,LAYOUT_TRANSFER_SRC,LAYOUT_DEPTH,ACCESS_TRANSFER_READ,ACCESS_DEPTH_WRITE|0x200u,TRANSFER_STAGE,DEPTH_STAGE,2);
        }
        MemoryBarrier host{46,nullptr,ACCESS_TRANSFER_WRITE,0x2000u};
        vk.devaddr<void(*)(H,U,U,U,U,const MemoryBarrier*,U,const void*,U,const void*)>("vkCmdPipelineBarrier")(
            command,TRANSFER_STAGE,0x4000u,0,1,&host,0,nullptr,0,nullptr);
    }
    template<class Consumer> void consume_read(size_t bytes,Consumer&& consumer){
        if(!bytes){consumer(nullptr);return;}
        void* src=nullptr;
        const auto unmap=vk.devaddr<void(*)(H,H)>("vkUnmapMemory");
        {tls_6e_trace::Scope phase("6h_read_map",bytes);vk.ok<R(*)(H,H,Sz,Sz,U,void**)>("vkMapMemory",vk.dev,res.readbackMem,0,bytes,0,&src);}
        try{tls_6e_trace::Scope phase("6h_read_sample",bytes);consumer(static_cast<const uint8_t*>(src));}
        catch(...){unmap(vk.dev,res.readbackMem);throw;}
        unmap(vk.dev,res.readbackMem);read_direct_bytes+=bytes;
    }
    std::vector<uint8_t> mapped_read(size_t bytes){
        std::vector<uint8_t> out(bytes);if(!bytes)return out;
        void* src=nullptr;vk.ok<R(*)(H,H,Sz,Sz,U,void**)>("vkMapMemory",vk.dev,res.readbackMem,0,bytes,0,&src);
        std::memcpy(out.data(),src,bytes);
        vk.devaddr<void(*)(H,H)>("vkUnmapMemory")(vk.dev,res.readbackMem);
        return out;
    }
    Result render(const std::vector<float>& xyuv,
                  const std::vector<tls_gx_shared::DrawRange>& ranges,
                  const tls_gx_shared::Stream& gx_state,
                  const std::vector<tls_gx_shared::EfbEvent>& efb_events,
                  const std::vector<GVtx>& raw_gx_vertices,
                  const std::vector<tls_vk_tev::DrawState>& tev_states,
                  std::vector<uint8_t>& pixels,
                  H external_command=nullptr,
                  const std::function<void(H,const tls_gx_shared::EfbEvent&)>& capture_xfb={},
                  MenuTrace* trace=nullptr,const std::vector<uint32_t>* indices=nullptr,size_t direct_vertices=0) {
        const bool native=external_command!=nullptr;
        if(native != native_recording || (native && (!capture_xfb || !tev || res.commandPool)))
            throw std::logic_error("native recording requires external command, capture callback and full TEV");
        // res.command is a non-owning handle in native mode. Never reset or
        // submit the presenter's command buffer from the GX encoder.
        if(native)res.command=external_command;
        const bool timing=native&&tls_6e_trace::active();
        uint64_t phase_start=timing?tls_6e_trace::now():0;
        auto phase_end=[&](const char* name,uint64_t detail=0){if(timing){const auto t=tls_6e_trace::now();tls_6e_trace::span(name,phase_start,t-phase_start,gx_serial,detail);phase_start=t;}};
        const size_t logical_vertices=native?(indices?indices->size():0):xyuv.size()/GX_VERTEX_FLOATS;
        if((native&&(!indices||!xyuv.empty()||logical_vertices>tls_vk_batch::native().vertices))||(!native && xyuv.empty() && efb_events.empty()) || xyuv.size()>MAX_LIVE_FLOATS || xyuv.size()%(native?GX_VERTEX_FLOATS:3u*GX_VERTEX_FLOATS) || ranges.size()>16384 || efb_events.size()>8192)
            throw std::runtime_error("Invalid whole-frame triangle payload");
        for(const auto& range:ranges){
            const U prim=range.primitive&0xf8u;
            const U divisor=native?(prim==0xb8?1u:prim>=0xa8?2u:3u):3u;
            if(range.vertex_count==0 || range.vertex_count%divisor ||
               uint64_t(range.first_vertex)+range.vertex_count>logical_vertices)
                throw std::runtime_error("Invalid GX draw range");
        }
        // Native ranges and EFB events use expanded logical index offsets,
        // while the vertex buffer holds one record per original GX vertex.
        // The diagnostic path retains its projected vertex stream. A desynchronized capture must fail BEFORE any
        // GPU buffer upload or vkCmdDraw: otherwise a valid draw range could
        // read beyond the raw vertex buffer or access a missing state entry.
        if(tev){
            const size_t vertex_count=logical_vertices;
            const size_t raw_count=direct_vertices?direct_vertices:raw_gx_vertices.size();
            if((native&&(!indices||indices->size()!=vertex_count||raw_count>vertex_count||
                  std::any_of(indices->begin(),indices->end(),[&](U i){return i>=raw_count;})))||
               (!native&&raw_gx_vertices.size()!=vertex_count)||tev_states.size()!=ranges.size())
                throw std::runtime_error("TEV raw GX vertices / draw snapshots are out of sync with draw ranges");
            for(size_t i=0;i<ranges.size();++i){
                if(tev_states[i].first_vertex!=ranges[i].first_vertex ||
                   tev_states[i].vertex_count!=ranges[i].vertex_count)
                    throw std::runtime_error("TEV GX draw snapshot does not match the captured triangle range");
            }
        }
        // The original capture bounds each plan and submits immediately after
        // its XFB. Reject any accidental multi-plan batch before mapping the
        // shared shadow vertex buffer; a later upload must not replace data
        // referenced by an earlier draw in this command buffer.
        if(selfshadow && std::count_if(efb_events.begin(),efb_events.end(),[](const auto& e){return bool(e.shadow_plan);})>1)
            throw std::runtime_error("multiple self-shadow plans in shared-resource batch");
        if(bloom)bloom->begin_batch(native?gx_slot:0);
        if(!native){retired_dof.clear();release_completed_efb_versions();}
        if(dof)dof->begin_batch(native?gx_slot:0);
        Result result;result.vertices=(U)logical_vertices;
        result.gx_draw_ranges=(U)ranges.size();
        const U uploads_before=live_texture_uploads;
        struct PreparedDraw {tls_vk_draw_prepare::State geometry{};
#ifdef TLS_NATIVE_VULKAN
            tls_vk_recipes::State pipeline{};bool pipeline_valid=false;
#endif
        };
        std::vector<PreparedDraw> prepared;
        auto prepare_one=[&](size_t i){
            const auto& r=ranges[i];PreparedDraw out{};
            out.geometry=tls_vk_draw_prepare::prepare(r,native&&tev?tev_states[i].camera_regs():nullptr,geometry.scale,HEIGHT,native);
#ifdef TLS_NATIVE_VULKAN
            if(native&&tev&&out.geometry.nonempty&&out.geometry.viewport_valid)out.pipeline_valid=native_pipeline_state(r,tev_states[i].shader_id,out.pipeline);
#endif
            return out;
        };
        const char* serial_prep=std::getenv("TLS_VK_6B_SERIAL_PREP");
        const bool precompute=native&&tev&&(!serial_prep||std::strcmp(serial_prep,"1"));
        std::function<void()> draw_prep;
        if(precompute){prepared.resize(ranges.size());draw_prep=[&]{for(size_t i=0;i<ranges.size();++i)prepared[i]=prepare_one(i);};}
        phase_end("6h_validate_prepare_setup",ranges.size());
        if(tev){tls_6e_trace::Scope trace("tev_prepare",ranges.size(),logical_vertices);tev->prepare(raw_gx_vertices,tev_states,native?indices:nullptr,direct_vertices,draw_prep);}
#ifdef TLS_NATIVE_VULKAN
        // Exact speculative jobs can outlive ONE recording batch; modules,
        // render pass and device live until Persistent teardown. Existing
        // lifetime guard joins on exceptions, destructor joins before destroy.
        // Never synchronously join an unused job just to discard its result.
        struct JoinLookahead {Persistent* p;int depth=std::uncaught_exceptions();
            ~JoinLookahead(){if(std::uncaught_exceptions()>depth||(!p->hybrid_active&&!p->retain_exact_lookahead))p->clear_lookahead();}
        } join_lookahead{this};
        const unsigned limit=std::thread::hardware_concurrency()>=16?2u:1u;
        size_t scan_cursor=0;
        std::vector<size_t> deferred_ranges;
        auto scan_lookahead=[&](size_t first){
            harvest_exact();
            if(!precompute||!lookahead_enabled||lookahead.active()>=limit)return;
            // Retry only earlier pending exact shaders; never wait for them here.
            for(auto it=deferred_ranges.begin();it!=deferred_ranges.end()&&lookahead.active()<limit;){
                const size_t i=*it;const auto id=tev_states[i].shader_id;
                if(i<first){it=deferred_ranges.erase(it);continue;}
                if(start_lookahead(prepared[i].pipeline,id)||!tls_vk_runtime_shaders::cache().requested_pending(id))it=deferred_ranges.erase(it);
                else ++it;
            }
            scan_cursor=std::max(scan_cursor,first);
            uint64_t last_key=UINT64_MAX;
            while(scan_cursor<prepared.size()&&lookahead.active()<limit){
                const size_t i=scan_cursor++;
                if(!prepared[i].pipeline_valid)continue;
                const auto id=tev_states[i].shader_id;
                const auto key=uint64_t(prepared[i].pipeline.key())|(uint64_t(id)<<32);
                if(key==last_key)continue;last_key=key;
                if(!start_lookahead(prepared[i].pipeline,id)&&tls_vk_runtime_shaders::cache().requested_pending(id)&&deferred_ranges.size()<32)
                    deferred_ranges.push_back(i);
            }
        };
        scan_lookahead(0);
#endif
        phase_end("6h_tev_and_lookahead",ranges.size());
        if (!xyuv.empty() && !tev) {
            void* vertex=nullptr;
            vk.ok<R(*)(H,H,Sz,Sz,U,void**)>("vkMapMemory",vk.dev,res.vertexMem,0,
                                            xyuv.size()*sizeof(float),0,&vertex);
            std::memcpy(vertex,xyuv.data(),xyuv.size()*sizeof(float));
            vk.devaddr<void(*)(H,H)>("vkUnmapMemory")(vk.dev,res.vertexMem);
        }
        if(!native){
            vk.ok<R(*)(H,U)>("vkResetCommandBuffer",res.command,0);
            CmdBeginInfo cbi{42,nullptr,1,nullptr};
            vk.ok<R(*)(H,const CmdBeginInfo*)>("vkBeginCommandBuffer",res.command,&cbi);
        }
        if(!uploaded){
            barrier(vk,res.command,res.texture,LAYOUT_UNDEF,LAYOUT_TRANSFER_DST,0,ACCESS_TRANSFER_WRITE,TOP,TRANSFER_STAGE);
            BufferImageCopy texReg{0,0,0,{1,0,0,1},{0,0,0},{1,1,1}};
            vk.devaddr<void(*)(H,H,H,U,U,const BufferImageCopy*)>("vkCmdCopyBufferToImage")(
                res.command,res.texStage,res.texture,LAYOUT_TRANSFER_DST,1,&texReg);
            barrier(vk,res.command,res.texture,LAYOUT_TRANSFER_DST,LAYOUT_SHADER,
                    ACCESS_TRANSFER_WRITE,ACCESS_SHADER_READ,TRANSFER_STAGE,FRAGMENT_STAGE);
            barrier(vk,res.command,res.blackTexture,LAYOUT_UNDEF,LAYOUT_TRANSFER_DST,
                    0,ACCESS_TRANSFER_WRITE,TOP,TRANSFER_STAGE);
            const BufferImageCopy black_region{0,0,0,{1,0,0,1},{0,0,0},{1,1,1}};
            vk.devaddr<void(*)(H,H,H,U,U,const BufferImageCopy*)>("vkCmdCopyBufferToImage")(
                res.command,res.blackStage,res.blackTexture,LAYOUT_TRANSFER_DST,1,&black_region);
            barrier(vk,res.command,res.blackTexture,LAYOUT_TRANSFER_DST,LAYOUT_SHADER,
                    ACCESS_TRANSFER_WRITE,ACCESS_SHADER_READ,TRANSFER_STAGE,FRAGMENT_STAGE);
        }
        phase_end("6h_initial_commands");
        // Lock every required texture for the WHOLE frame before recording
        // draws. The previous path uploaded only a stage-0 texture and could
        // recycle a texture still referenced by another TEV stage.
        std::vector<bool> in_frame(gpu_textures.size(),false);
        // Dolphin-style resource identity: the guest address alone is not
        // a stable texture identity. Keep the upload revision with each
        // requested image for the entire Vulkan command buffer.
        std::unordered_map<uint64_t,U> bound_versions;
        skipped_textures=0;
        std::unordered_map<uint64_t,U> needed;
        for(size_t ri=0;ri<ranges.size();++ri){
            auto request=[&](U id,uint64_t revision){
                if(!id || !revision)return;
                needed.emplace(revision,id);
            };
            if(!tev)request(ranges[ri].texture_id,ranges[ri].texture_revision);
            else for(U map=0;map<8;++map){
                const auto& binds=tev_states[ri].bindings;
                if((binds.needed&(1u<<map)) && binds.slots[map].source==1)
                    request((U)binds.slots[map].source_ref,binds.slots[map].upload_revision);
            }
        }
        phase_end("6h_texture_requests",needed.size());
        // Free only completed staging and pin both current and still-in-flight
        // exact revisions before choosing any eviction victim.
        if(native){
            for(U i=0;i<gpu_textures.size();++i){
                auto& t=gpu_textures[i];
                const bool pending=t.id&&t.last_frame>gx_completed;
                if(!pending)release_texture_staging(t);
                const auto it=needed.find(t.revision);
                in_frame[i]=pending||(t.id && it!=needed.end() && it->second==t.id);
            }
        }
        phase_end("6h_texture_retirement",gpu_textures.size());
        for(const auto& pair:needed){
            const uint64_t revision=pair.first;
            const U id=pair.second;
            const auto* src=gx_state.find_version(id,revision);
            if(!src || src->rgba.empty() || src->width>1024 || src->height>1024){
                if(native)throw std::runtime_error("native decoded texture missing or invalid: id="+std::to_string(id)+
                    " revision="+std::to_string(revision)+" requested="+std::to_string(needed.size())+
                    " CPU bytes="+std::to_string(gx_state.cache_bytes())+" retained="+std::to_string(gx_state.retained_frame_bytes()));
                ++skipped_textures;continue;
            }
            int use=-1;
            for(U i=0;i<gpu_textures.size();++i)
                if(gpu_textures[i].id==id && gpu_textures[i].revision==src->revision){use=(int)i;break;}
            if(use<0){
#ifdef TLS_NATIVE_VULKAN
                // Prefer a shape-compatible image older than sixty completed
                // batches, but never evict a requested or in-flight version.
                if(native&&pooled_uploads){
                    uint64_t oldest=UINT64_MAX;
                    for(U i=0;i<gpu_textures.size();++i)if(!in_frame[i]){
                        const auto& t=gpu_textures[i];
                        if(t.id&&t.image&&t.view&&t.last_frame<=gx_completed&&gx_completed-t.last_frame>=60&&
                           t.w==src->width&&t.h==src->height&&t.mip_levels==src->levels&&t.last_frame<oldest){
                            oldest=t.last_frame;use=(int)i;
                        }
                    }
                    if(use>=0)++early_texture_reuses;
                }
#endif
                if(use<0)for(U i=0;i<gpu_textures.size();++i)
                    if(!in_frame[i] && !gpu_textures[i].id){use=(int)i;break;}
                if(use<0){
                    uint64_t oldest=UINT64_MAX;bool matching=false;
                    for(U i=0;i<gpu_textures.size();++i)if(!in_frame[i]){
                        const auto& candidate=gpu_textures[i];
                        const bool shape=native&&pooled_uploads&&candidate.image&&candidate.view&&
                            candidate.w==src->width&&candidate.h==src->height&&candidate.mip_levels==src->levels;
                        if((shape&&!matching)||(shape==matching&&candidate.last_frame<oldest)){
                            matching=shape;oldest=candidate.last_frame;use=(int)i;
                        }
                    }
                }
                if(use<0 && native){
                    // No fixed descriptor-slot ceiling for the native path.
                    use=(int)gpu_textures.size();gpu_textures.emplace_back();in_frame.push_back(false);
                }
                if(use>=0){
                    if(native){
                        // Reclaim unpinned images before allocating when close to budget.
                        auto& victim=gpu_textures[(U)use];
                        const bool compatible=pooled_uploads&&victim.id&&victim.image&&victim.view&&
                            victim.last_frame<=gx_completed&&victim.w==src->width&&victim.h==src->height&&
                            victim.mip_levels==src->levels;
                        if(!compatible&&!park_texture(victim))release(victim);
                        const Sz estimate=compatible?0:Sz(src->rgba.size());
                        if(estimate>texture_budget_left()){
                            // A matching spare already holds its allocation, but
                            // under actual pressure clear unused capacity first.
                            clear_texture_spares();
                            for(U i=0;i<gpu_textures.size();++i)if(!in_frame[i] && i!=(U)use)release(gpu_textures[i]);
                            trim_texture_pages(true);
                        }
                    }
                    upload_texture(gpu_textures[(U)use],*src,native?nullptr:descriptor_sets[(U)use+1]);
                }
            }
            if(use>=0){
                in_frame[(U)use]=true;
                gpu_textures[(U)use].last_frame=native?gx_serial:submitted+1;
                bound_versions.emplace(revision,(U)use+1);
            } else ++skipped_textures;
        }
        phase_end("6h_texture_resolve_upload",needed.size());
#ifdef TLS_NATIVE_VULKAN
        scan_lookahead(0);
#endif
        if(trace)trace->reset(res.command);
        // Vulkan EFB is persistent across passes, like the Wii EFB.
        // Initialize it once, not from a fabricated background every frame.
        if(!image_used) {
            barrier(vk,res.command,res.output,LAYOUT_UNDEF,LAYOUT_TRANSFER_DST,
                    0,ACCESS_TRANSFER_WRITE,TOP,TRANSFER_STAGE);
            ClearColor initial{{0.f,0.f,0.f,1.f}};
            SubRange all{1,0,1,0,1};
            vk.devaddr<void(*)(H,H,U,const ClearColor*,U,const SubRange*)>("vkCmdClearColorImage")(
                res.command,res.output,LAYOUT_TRANSFER_DST,&initial,1,&all);
            barrier(vk,res.command,res.output,LAYOUT_TRANSFER_DST,LAYOUT_COLOR,
                    ACCESS_TRANSFER_WRITE,ACCESS_COLOR|(native?0x80u:0u),TRANSFER_STAGE,COLOR_STAGE);
            // Match GL's initially cleared EFB depth; never clear it at
            // every Vulkan frame or EFB-copy render-pass restart.
            barrier(vk,res.command,res.depth,LAYOUT_UNDEF,LAYOUT_TRANSFER_DST,
                    0,ACCESS_TRANSFER_WRITE,TOP,TRANSFER_STAGE,2);
            ClearDepthStencil clear_depth{1.f,0};
            SubRange depth_region{2,0,1,0,1};
            vk.devaddr<void(*)(H,H,U,const ClearDepthStencil*,U,const SubRange*)>(
                "vkCmdClearDepthStencilImage")(res.command,res.depth,LAYOUT_TRANSFER_DST,
                                                &clear_depth,1,&depth_region);
            barrier(vk,res.command,res.depth,LAYOUT_TRANSFER_DST,LAYOUT_DEPTH,
                    ACCESS_TRANSFER_WRITE,ACCESS_DEPTH_WRITE|(native?0x200u:0u),TRANSFER_STAGE,DEPTH_STAGE,2);
            if(samples>1){
                barrier(vk,res.command,res.msColor,LAYOUT_UNDEF,LAYOUT_TRANSFER_DST,0,ACCESS_TRANSFER_WRITE,TOP,TRANSFER_STAGE);
                vk.devaddr<void(*)(H,H,U,const ClearColor*,U,const SubRange*)>("vkCmdClearColorImage")(res.command,res.msColor,LAYOUT_TRANSFER_DST,&initial,1,&all);
                barrier(vk,res.command,res.msColor,LAYOUT_TRANSFER_DST,LAYOUT_COLOR,ACCESS_TRANSFER_WRITE,ACCESS_COLOR|0x80u,TRANSFER_STAGE,COLOR_STAGE);
                barrier(vk,res.command,res.msDepth,LAYOUT_UNDEF,LAYOUT_TRANSFER_DST,0,ACCESS_TRANSFER_WRITE,TOP,TRANSFER_STAGE,2);
                vk.devaddr<void(*)(H,H,U,const ClearDepthStencil*,U,const SubRange*)>("vkCmdClearDepthStencilImage")(res.command,res.msDepth,LAYOUT_TRANSFER_DST,&clear_depth,1,&depth_region);
                barrier(vk,res.command,res.msDepth,LAYOUT_TRANSFER_DST,LAYOUT_DEPTH,ACCESS_TRANSFER_WRITE,ACCESS_DEPTH_WRITE|0x200u,TRANSFER_STAGE,DEPTH_STAGE,2);
            }
        } else {
            barrier(vk,res.command,res.output,LAYOUT_TRANSFER_SRC,LAYOUT_COLOR,
                    ACCESS_TRANSFER_READ,ACCESS_COLOR|(native?0x80u:0u),TRANSFER_STAGE,COLOR_STAGE);
        }
        RenderPassBegin rpb{43,nullptr,res.pass,res.frame,{{0,0},{WIDTH,HEIGHT}},0,nullptr};
        auto begin_pass=vk.devaddr<void(*)(H,const RenderPassBegin*,U)>("vkCmdBeginRenderPass");
        auto end_pass_raw=vk.devaddr<void(*)(H)>("vkCmdEndRenderPass");
        const H vbufs[1]={tev?tev->raw_vertex:res.vertex};const Sz offs[1]={0};
        auto bind_vertex=vk.devaddr<void(*)(H,U,U,const H*,const Sz*)>("vkCmdBindVertexBuffers");
        auto bind_set=vk.devaddr<void(*)(H,U,H,U,U,const H*,U,const U*)>("vkCmdBindDescriptorSets");
        auto draw=vk.devaddr<void(*)(H,U,U,U,U)>("vkCmdDraw");
        auto draw_indexed=native?vk.devaddr<void(*)(H,U,U,U,int32_t,U)>("vkCmdDrawIndexed"):nullptr;
        auto bind_index=native?vk.devaddr<void(*)(H,H,Sz,U)>("vkCmdBindIndexBuffer"):nullptr;
        auto bind_pipeline=vk.devaddr<void(*)(H,U,H)>("vkCmdBindPipeline");
        auto push_alpha=vk.devaddr<void(*)(H,H,U,U,U,const void*)>("vkCmdPushConstants");
        auto set_scissor=vk.devaddr<void(*)(H,U,U,const Rect2*)>("vkCmdSetScissor");
        auto set_viewport=native?vk.devaddr<void(*)(H,U,U,const Viewport*)>("vkCmdSetViewport"):nullptr;
        auto copy_to_buffer=vk.devaddr<void(*)(H,H,U,H,U,const BufferImageCopy*)>("vkCmdCopyImageToBuffer");
        const BufferImageCopy srcRegion{0,0,0,{1,0,0,1},{0,0,0},{WIDTH,HEIGHT,1}};
        bool readback_at_xfb=false;
        // XFB presentation is a rectangle copied FROM the EFB, not the full
        // 640x528 EFB.  The Wii safety screen uses a shorter VI source.
        // Native WiiKit coordinates and Vulkan EFB rows are both top-first.
        // Only the legacy diagnostic path retains its inverted coordinates.
        int xfb_x=0, xfb_y=0, xfb_w=int(WIDTH), xfb_h=int(HEIGHT);
        tls_vk_draw_run::Run pending;
        auto emit_indexed=[&](U first,U count){draw_indexed(res.command,count,1,first,0,0);++indexed_draw_calls;};
        auto flush_draws=[&](){if(native)pending.flush(emit_indexed);};
        auto end_pass=[&](H command){flush_draws();end_pass_raw(command);};
        bool pass_active=false;
        H last_pipeline=nullptr,last_descriptor=nullptr;
        bool scissor_valid=false,viewport_valid=false,offsets_valid=false;
        Rect2 last_scissor{};Viewport last_viewport{};uint32_t last_offsets[3]{};
        auto invalidate_gx_state=[&](){last_pipeline=nullptr;last_descriptor=nullptr;scissor_valid=viewport_valid=offsets_valid=false;};
        auto gx_scissor=[&](const Rect2& value){
            if(!native||!scissor_valid||std::memcmp(&last_scissor,&value,sizeof(value))){
                flush_draws();set_scissor(res.command,0,1,&value);last_scissor=value;scissor_valid=true;
            }else ++state_scissor_skipped;
        };
        auto gx_viewport=[&](const Viewport& value){
            if(!viewport_valid||std::memcmp(&last_viewport,&value,sizeof(value))){
                flush_draws();set_viewport(res.command,0,1,&value);last_viewport=value;viewport_valid=true;
            }else ++state_viewport_skipped;
        };
        auto restart_pass=[&](){
            // Attachment LOAD/blend/depth tests consume prior attachment writes.
            // Preserve EFB contents across both GX copy restarts and frames.
            if(native){
                MemoryBarrier prior{46,nullptr,ACCESS_COLOR|ACCESS_DEPTH_WRITE,
                                    ACCESS_COLOR|ACCESS_DEPTH_WRITE|0x80u|0x200u};
                vk.devaddr<void(*)(H,U,U,U,U,const MemoryBarrier*,U,const void*,U,const void*)>("vkCmdPipelineBarrier")(
                    res.command,COLOR_STAGE|DEPTH_STAGE,COLOR_STAGE|DEPTH_STAGE,0,1,&prior,0,nullptr,0,nullptr);
            }
            begin_pass(res.command,&rpb,0);
            pass_active=true;
            bind_vertex(res.command,0,1,vbufs,offs);
            if(native&&tev->index_buffer)bind_index(res.command,tev->index_buffer,0,1u); // VK_INDEX_TYPE_UINT32
            invalidate_gx_state();
        };
        restart_pass();
        // An EFB copy must occur BETWEEN the draws that produced it and the
        // draws that sample it. Vulkan copy/blit commands are outside passes.
        auto process_copy=[&](const tls_gx_shared::EfbEvent& e){
            tls_6e_trace::Scope trace_copy("6f_efb_event",e.destination,e.to_xfb,500);
            if(pass_active){end_pass(res.command);pass_active=false;if(msaa_depth&&!native)msaa_depth->resolve(res.command,res);}
            barrier(vk,res.command,res.output,LAYOUT_COLOR,LAYOUT_TRANSFER_SRC,
                    ACCESS_COLOR,ACCESS_TRANSFER_READ,COLOR_STAGE,TRANSFER_STAGE);
            if(trace)trace->snapshot(res.command,res.output,e);
            const bool in_bounds = geometry.contains({e.x,e.y,e.w,e.h});
            const auto rect_scaled=geometry.scaled({e.x,e.y,e.w,e.h});
            if(e.to_xfb){
                // Presentable image is the EFB *before* the Wii's post-copy
                // clear; copying after clear erased the menu image.
                if(in_bounds){
                    // Copy each XFB in-order: the LAST one is presented by
                    // the working OpenGL renderer (last_xfb). The previous
                    // implementation always selected the first copy.
                    // Repeated copies target the same readback buffer, so
                    // order their transfer writes explicitly (WAW hazard).
                    if(native){
                        H xfb_source=res.output;
                        if(selfshadow && e.shadow_plan && !e.thp_protected){
                            // Preserve the full depth surface for the private shadow pass.
                            if(msaa_depth)msaa_depth->resolve(res.command,res,MsaaDepthResolve::Shadow);
                            xfb_source=selfshadow->record(res.command,res,*e.shadow_plan,gx_slot);
                        }
                        capture_xfb(xfb_source,e); // BEFORE GX clear; private overlay never alters EFB
                        xfb_intervals.tick();
                    }else{
                    if(readback_at_xfb){
                        MemoryBarrier waw{46,nullptr,ACCESS_TRANSFER_WRITE,ACCESS_TRANSFER_WRITE};
                        vk.devaddr<void(*)(H,U,U,U,U,const MemoryBarrier*,U,const void*,U,const void*)>(
                            "vkCmdPipelineBarrier")(
                                res.command,TRANSFER_STAGE,TRANSFER_STAGE,0,1,&waw,0,nullptr,0,nullptr);
                    }
                    copy_to_buffer(res.command,res.output,LAYOUT_TRANSFER_SRC,
                                   res.readback,1,&srcRegion);
                    readback_at_xfb=true;
                    tls_vk_xfb::Rect converted{};
                    if(!tls_vk_xfb::from_gx(int(e.x),int(e.y),int(e.w),int(e.h),
                                             int(WIDTH),int(HEIGHT),converted))
                        throw std::runtime_error("Invalid Wii XFB source rectangle");
                    xfb_x=converted.x;
                    xfb_y=converted.y;
                    xfb_w=converted.width;
                    xfb_h=converted.height;
                    }
                    ++result.xfb_copies;
                }else{
                    ++result.xfb_invalid_copies;
                }
            } else if(!in_bounds){
                if(native)throw std::runtime_error(efb_failure("EFB source rectangle outside native framebuffer",e));
                ++result.efb_unsupported_copies;
            } else if(auto* dest=efb_target(e,result)){
                // Dolphin's method: shader-converted EFB copy, not a raw
                // RGBA blit. The shader follows this recomp's OpenGL COPY_FS
                // modes for depth, intensity, half-scale, and quantization.
                barrier(vk,res.command,res.output,LAYOUT_TRANSFER_SRC,LAYOUT_SHADER,
                        ACCESS_TRANSFER_READ,ACCESS_SHADER_READ,TRANSFER_STAGE,FRAGMENT_STAGE);
                // Only Z copies sample the depth descriptor. Keep both descriptor
                // image layouts valid, even for the uniform color-only branch.
                if(native&&msaa_depth&&e.source_pixel_format==3){
                    const int top=tls_vk_gx_projection::efb_rect_y(rect_scaled.y,rect_scaled.h,HEIGHT,native);
                    // Match the converter's actual texelFetch footprint, including
                    // ceil-rounded half-scale copies. Clamp at the EFB edge.
                    const U factor=e.half_scale?2u:1u;
                    const Rect2 region{{rect_scaled.x,top},
                        {std::min(WIDTH-U(rect_scaled.x),dest->w*factor),std::min(HEIGHT-U(top),dest->h*factor)}};
                    msaa_depth->resolve(res.command,res,region,MsaaDepthResolve::DepthCopy);
                }
                barrier(vk,res.command,res.depth,LAYOUT_DEPTH,LAYOUT_DEPTH_READ_ONLY,
                        ACCESS_DEPTH_WRITE,ACCESS_SHADER_READ,DEPTH_STAGE,FRAGMENT_STAGE,2);
                const bool initialized=dest->has_pixels||dest->recycled_layout;
                barrier(vk,res.command,dest->image,initialized?LAYOUT_SHADER:LAYOUT_UNDEF,
                        LAYOUT_COLOR,initialized?ACCESS_SHADER_READ:0,
                        ACCESS_COLOR,initialized?FRAGMENT_STAGE:TOP,COLOR_STAGE);
                efb_converter->copy(res.command,*dest,e,native);
                barrier(vk,res.command,dest->image,LAYOUT_COLOR,LAYOUT_SHADER,
                        ACCESS_COLOR,ACCESS_SHADER_READ,COLOR_STAGE,FRAGMENT_STAGE);
                barrier(vk,res.command,res.depth,LAYOUT_DEPTH_READ_ONLY,LAYOUT_DEPTH,
                        ACCESS_SHADER_READ,ACCESS_DEPTH_WRITE|(native?0x200u:0u),FRAGMENT_STAGE,DEPTH_STAGE,2);
                barrier(vk,res.command,res.output,LAYOUT_SHADER,LAYOUT_TRANSFER_SRC,
                        ACCESS_SHADER_READ,ACCESS_TRANSFER_READ,FRAGMENT_STAGE,TRANSFER_STAGE);
                dest->serial=e.serial;dest->has_pixels=true;dest->recycled_layout=false;
                if(dof_enabled){
                    const bool snapshot=dof_chain.copy({e.destination,e.serial,e.out_w,e.out_h},e.logical_draw,e.source_pixel_format==3,false);
                    if(snapshot){prepare_dof(res.command,*dest);if(dof_ready)++result.dof_snapshots;}
                    else if(dof_chain.stage<=2)dof_ready=false;
                }
                ++result.efb_color_copies;
            }
            barrier(vk,res.command,res.output,LAYOUT_TRANSFER_SRC,LAYOUT_COLOR,
                    ACCESS_TRANSFER_READ,ACCESS_COLOR|(native?0x80u:0u),TRANSFER_STAGE,COLOR_STAGE);
            if(dof_enabled && (e.to_xfb||!in_bounds)){
                dof_chain.reset();dof_ready=false;dof_override_draw=UINT64_MAX;
            }
            if(bloom){
                if(in_bounds)bloom_lineage.copy(e.destination,e.serial,e.out_w,e.out_h,e.to_xfb!=0);
                else bloom_lineage.pending=0;
            }
            if(native&&e.to_xfb&&(ssao||ssao_mode.active!=ssao_mode.requested))ssao_xfb_boundary();
            if(ssao&&e.clear_after&&in_bounds)ssao_guard.clear();
            restart_pass();
            // Wii PE clears obey independent RGB and alpha write enables.
            // vkCmdClearAttachments writes all channels and can erase the menu
            // when the game requests alpha-only or RGB-only clears. Render a
            // full-screen triangle with Vulkan attachment colorWriteMask instead.
            if(e.clear_after && in_bounds && e.depth_write){
                const float z=F(e.clear_depth24)/16777215.f;
                ClearAttachment clear{2,0,{{z,0.f,0.f,0.f}}};
                ClearRect rect{{{rect_scaled.x,int32_t(tls_vk_gx_projection::efb_rect_y(rect_scaled.y,rect_scaled.h,HEIGHT,native))},
                                {U(rect_scaled.w),U(rect_scaled.h)}},0,1};
                vk.devaddr<void(*)(H,U,const ClearAttachment*,U,const ClearRect*)>(
                    "vkCmdClearAttachments")(res.command,1,&clear,1,&rect);
                if(native&&msaa_depth)msaa_depth->mark_write(rect.rect);
                ++result.depth_clear_events;
            }
            auto clear_event=e;
            if(native){
                const auto pe=tls_vk_pe::clear_state(e.color_rgba,e.color_write,e.alpha_write,e.depth_write,e.source_pixel_format);
                clear_event.color_write=pe.rgb;clear_event.alpha_write=pe.alpha;clear_event.color_rgba=pe.rgba;
            }
            if(e.clear_after && in_bounds && (clear_event.color_write || clear_event.alpha_write)){
                if(clear_event.color_write && clear_event.alpha_write){
                    const uint8_t r=(uint8_t)(clear_event.color_rgba>>24);
                    const uint8_t g=(uint8_t)(clear_event.color_rgba>>16);
                    const uint8_t b=(uint8_t)(clear_event.color_rgba>>8);
                    const uint8_t a=(uint8_t)clear_event.color_rgba;
                    ClearAttachment clear{1,0,{{r/255.f,g/255.f,b/255.f,a/255.f}}};
                    ClearRect rect{{{rect_scaled.x,int32_t(tls_vk_gx_projection::efb_rect_y(rect_scaled.y,rect_scaled.h,HEIGHT,native))},
                                    {U(rect_scaled.w),U(rect_scaled.h)}},0,1};
                    vk.devaddr<void(*)(H,U,const ClearAttachment*,U,const ClearRect*)>(
                        "vkCmdClearAttachments")(res.command,1,&clear,1,&rect);
                } else {
                    masked_clears->clear(res.command,clear_event,native);
                    // The clear pipeline replaces the currently bound draw
                    // pipeline. The next GX draw must rebind its own pipeline.
                    invalidate_gx_state();
                }
                ++result.efb_clear_events;
            }
        };
        size_t next_event=0;
        auto run_prior_events=[&](uint32_t vertex_index){
            while(next_event<efb_events.size() && efb_events[next_event].first_vertex<=vertex_index)
                process_copy(efb_events[next_event++]);
        };
        phase_end("6h_pass_setup",efb_events.size());
        // One timestamp per 64 ranges, emit only blocks >=500 us. Also
        // report tail; nested copy/allocation spans are separately identified.
        size_t block_start=0;
        auto finish_draw_block=[&](size_t end){if(timing&&end>block_start){const auto t=tls_6e_trace::now();if(t-phase_start>=500)tls_6e_trace::span("6h_draw_block",phase_start,t-phase_start,gx_serial,block_start);phase_start=t;block_start=end;}};
        const bool detailed=timing&&ranges.size()==1258;
        uint64_t lookup_key=UINT64_MAX;H lookup_pipeline=nullptr;
        for(size_t range_index=0;range_index<ranges.size();++range_index){
            if(range_index&&range_index%64==0)finish_draw_block(range_index);
            tls_6e_trace::Scope range_trace("6h_draw_range",gx_serial,range_index,100,detailed);
            const auto& r=ranges[range_index];
            run_prior_events(r.first_vertex);
            if(bloom)bloom_lineage.pending=0;
            H set=res.descSet;
            if(!tev){
                if(r.sample_source==3){++result.skipped_missing_draws;continue;}
                if(r.sample_source==2){
                    const U address=(U)r.textures[r.selected_slot];
                    const auto* copy=exact_efb(address,r.efb_binding_generation[r.selected_slot]);
                    if(!copy){++result.skipped_efb_draws;continue;}
                    if(copy!=&efb_images.at(address))++result.efb_historic_samples;
                    set=copy->set;
                    ++result.efb_sample_draws;
                } else if(r.sample_source==1){
                    auto it=bound_versions.find(r.texture_revision);
                    if(it==bound_versions.end() || !r.texture_id){
                        ++result.skipped_missing_draws;continue;
                    }
                    set=descriptor_sets[it->second];
                    ++result.real_texture_draws;
                } else ++result.untextured_draws;
            }
            const auto info=precompute?prepared[range_index]:prepare_one(range_index);
            if(!info.geometry.nonempty){++result.empty_scissor_draws;continue;}
            const Rect2 scissor{{info.geometry.x,info.geometry.y},{U(info.geometry.w),U(info.geometry.h)}};
            gx_scissor(scissor);
            if(tev){
                const auto& state=tev_states[range_index];
                auto v=info.geometry.viewport;
                if(native){
                    if(!info.geometry.viewport_valid){
                        ++result.invalid_viewport_draws;continue;
                    }
                    const Viewport viewport{v.x*geometry.scale,v.y*geometry.scale,v.width*geometry.scale,v.height*geometry.scale,0.f,1.f};
                    gx_viewport(viewport);
                    ++result.native_viewport_draws;
                    if(v.x!=0.f||v.y!=0.f||v.width!=F(tls_graphics::EFB_W)||v.height!=F(tls_graphics::EFB_H))
                        ++result.nonfull_viewport_draws;
                }
                // Count original GX commands, not expanded/split ranges. Keep
                // boundary state across command-buffer capacity submissions.
                if(ssao && r.logical_draw && r.logical_draw!=ssao_last_draw){
                    ssao_last_draw=r.logical_draw;
                    const unsigned eligible_before=ssao_guard.eligible;
                    const auto action=ssao_guard.before_draw_regs(r.bp_depth,r.bp_blend,state.camera_regs(),r.thp_protected);
                    if(ssao_guard.eligible!=eligible_before){
                        // Use the same resolved GX viewport as the geometry draw,
                        // including BP scissor origin. Store BEFORE the ortho HUD boundary.
                        const std::array<float,4> rect={v.x/F(tls_graphics::EFB_W),v.y/F(tls_graphics::EFB_H),v.width/F(tls_graphics::EFB_W),v.height/F(tls_graphics::EFB_H)};
                        if(eligible_before&&rect!=ssao_guard.camera_rect)++ssao_guard.camera_changes;
                        ssao_guard.camera_rect=rect;
                    }
                    if(action!=tls_graphics::SsaoSceneGuard::Action::None){
                        end_pass(res.command);pass_active=false;
                        if(action==tls_graphics::SsaoSceneGuard::Action::Snapshot){
                            if(msaa_depth)msaa_depth->resolve(res.command,res,MsaaDepthResolve::Ssao);
                            ssao->snapshot(res.command,res);ssao_guard.snapshot_succeeded();restart_pass();
                        }else{
                            if(ssao_mode_frames<2 || ssao_mode_frames%300==0){
                                const auto& c=ssao_guard.camera;
                                std::fprintf(stderr,"[TLS Vulkan SSAO] camera mode=%s projection=(%.9g,%.9g,%.9g,%.9g,%.9g,%.9g) depth_range=%.9g far_depth=%.9g signs=(%.0f,%.0f) viewport_scale=(%.9g,%.9g) viewport_origin=(%.9g,%.9g) camera_changes=%u EFB=%ux%u\n",tls_graphics::SsaoRuntimeMode::name(ssao_mode.active),c[0],c[1],c[2],c[3],c[4],c[5],c[6],c[7],c[8],c[9],ssao_guard.camera_viewport[0],ssao_guard.camera_viewport[1],ssao_guard.camera_viewport[2],ssao_guard.camera_viewport[3],ssao_guard.camera_changes,WIDTH,HEIGHT);
                                const auto& rect=ssao_guard.camera_rect;
                                std::fprintf(stderr,"[TLS Vulkan SSAO] resolved viewport UV=(%.9g,%.9g,%.9g,%.9g)\n",rect[0],rect[1],rect[2],rect[3]);
                            }
                            ssao->prepare(res.command,ssao_guard.camera,ssao_guard.camera_rect);restart_pass();
                            ssao->composite(res.command,ssao_guard.camera,ssao_guard.camera_rect);ssao_guard.composite_succeeded();
                            invalidate_gx_state();
                        }
                        const Viewport viewport{v.x*geometry.scale,v.y*geometry.scale,v.width*geometry.scale,v.height*geometry.scale,0.f,1.f};
                        gx_viewport(viewport);gx_scissor(scissor);
                    }
                }
                // Restrict replacement to the exact stage-four producer and
                // original additive GX composite; never alter the source EFB.
                H bloom_view=nullptr,bloom_sampler=nullptr;
                unsigned bloom_producer=0;
                if(bloom){
                    const auto& b=state.bindings.slots[0];
                    const auto* copy=((state.bindings.needed&1u) && (r.used_maps&1u) && b.source==2)?exact_efb(U(b.source_ref),b.required_serial):nullptr;
                    const bool valid=copy && copy->has_pixels && copy->view;
                    const bool size320=valid && copy->w==320u*geometry.scale && copy->h==224u*geometry.scale;
                    const bool size80=valid && copy->w==80u*geometry.scale && copy->h==56u*geometry.scale;
                    const unsigned stage=valid?bloom_lineage.stage(U(b.source_ref),b.required_serial):0;
                    const tls_graphics::bloom::Registers regs{r.bp_depth,r.bp_format,r.bp_blend,r.bp_gen};
                    bloom_producer=tls_graphics::bloom::producer(regs,size320,size80,stage);
                    if(tls_graphics::bloom::composite(regs,0,size80,stage)){
                        end_pass(res.command);pass_active=false;
                        bloom_view=bloom->record(res.command,copy->view,bloom_gain);
                        bloom_sampler=bloom->sampler;
                        restart_pass();
                        // Utility drawing clobbers dynamic viewport/scissor;
                        // restore both plus the GX vertex binding on restart.
                        const Viewport viewport{v.x*geometry.scale,v.y*geometry.scale,v.width*geometry.scale,v.height*geometry.scale,0.f,1.f};
                        gx_viewport(viewport);
                        gx_scissor(scissor);
                        ++result.bloom_overrides;
                    }
                }
                H dof_view=nullptr,dof_sampler=nullptr;
                if(dof_enabled && r.logical_draw){
                    if(r.logical_draw!=dof_last_draw){
                        dof_last_draw=r.logical_draw;dof_override_draw=UINT64_MAX;
                        std::array<tls_graphics::dof::Ref,3> refs{};
                        for(U slot=0;slot<refs.size();++slot){
                            const auto& b=state.bindings.slots[slot];
                            const auto* copy=((state.bindings.needed&(1u<<slot)) && (r.used_maps&(1u<<slot)) && b.source==2)?exact_efb(U(b.source_ref),b.required_serial):nullptr;
                            if(copy&&copy->has_pixels)refs[slot]={U(b.source_ref),b.required_serial,int(copy->w/geometry.scale),int(copy->h/geometry.scale)};
                        }
                        if(dof_chain.before_draw(r.logical_draw,refs)&&dof_ready&&dof){
                            dof_override_draw=r.logical_draw;
                        }
                    }
                    // All split ranges of the same VC_DRAW receive the same
                    // replacement, including splits across submission batches.
                    if(dof_override_draw==r.logical_draw && dof){
                        dof_view=dof->target[1].view;dof_sampler=dof->sampler;++result.dof_overrides;
                    }
                }
                H pipeline=nullptr;bool generic_selected=false;
                auto select_pipeline=[&]{
#ifdef TLS_NATIVE_VULKAN
                if(native) {tls_6e_trace::Scope phase("6h_draw_pipeline",gx_serial,range_index,100,detailed);if(info.pipeline_valid){
                    const auto key=uint64_t(info.pipeline.key())|(uint64_t(state.shader_id)<<32);
                    // Successful pipelines remain live for the renderer lifetime.
                    // Cache only lookup, not binding state or failure.
                    if(lookup_pipeline&&lookup_key==key)pipeline=lookup_pipeline;
                    else {pipeline=native_pipeline_for(info.pipeline,state.shader_id,result,state.hybrid_eligible,&generic_selected);
                        if(pipeline&&!generic_selected){lookup_key=key;lookup_pipeline=pipeline;}
                        // Refill a consumed worker slot while earlier draw commands
                        // are recorded. Unlike 6I, not limited to two starts per batch.
                        scan_lookahead(range_index+1);
                    }
                }}
                else
#endif
                pipeline=pipeline_for(r,result,state.shader_id);
                };
#ifdef TLS_NATIVE_VULKAN
                const bool select_early=native&&hybrid_active;
#else
                const bool select_early=false;
#endif
                if(select_early)select_pipeline();
                uint32_t dynamic_offsets[3]{};
                DescFailure rejection=DescFailure::None;
                const bool descriptor_ok=[&]{tls_6e_trace::Scope phase("6h_draw_descriptor",gx_serial,range_index,100,detailed);
                    return tev->descriptor(state,range_index,bound_versions,gpu_textures,efb_images,
                                    retired_efb_images,set,dynamic_offsets,rejection,bloom_view,bloom_sampler,dof_view,dof_sampler,generic_selected);}();
                if(!descriptor_ok){
                    ++result.tev_gpu_skipped_draws;
                    const auto reason=static_cast<size_t>(rejection);
                    if(reason<result.tev_descriptor_rejections.size())
                        ++result.tev_descriptor_rejections[reason];
                    if(native && rejection==DescFailure::EfbCopyNotReady){
                        for(U slot=0;slot<8;++slot){
                            const auto& bind=state.bindings.slots[slot];
                            if((state.bindings.needed&(1u<<slot)) && bind.source==2 &&
                                !exact_efb(U(bind.source_ref),bind.required_serial)){
                                std::fprintf(stderr,"native EFB binding missing: draw=%zu slot=%u addr=%08x serial=%u active=%zu retired=%zu\n",range_index,slot,U(bind.source_ref),bind.required_serial,efb_images.size(),retired_efb_images.size());
                            }
                        }
                    }
                    continue;
                }
                if(!select_early)select_pipeline();
                if(!pipeline){
                    ++result.tev_gpu_skipped_draws;
                    ++result.tev_pipeline_rejections;
                    continue;
                }
                const H chosen_layout=generic_selected?tev->hybrid_pipeline_layout:tev->pipeline_layout;
                if(pipeline!=last_pipeline){flush_draws();bind_pipeline(res.command,0,pipeline);last_pipeline=pipeline;}
                if(!native||!offsets_valid||set!=last_descriptor||std::memcmp(last_offsets,dynamic_offsets,sizeof(last_offsets))){
                    flush_draws();bind_set(res.command,0,chosen_layout,0,1,&set,3,dynamic_offsets);
                    last_descriptor=set;std::memcpy(last_offsets,dynamic_offsets,sizeof(last_offsets));offsets_valid=true;
                }else ++state_descriptor_skipped;
                if(native && (r.primitive&0xf8u)>=0xa8){
                    flush_draws();
                    struct PrimitivePush { F dimensions[4]; U tex[4]; };
                    static_assert(sizeof(PrimitivePush)==32);
                    constexpr U divisors[8]={0,16,8,4,2,1,1,1};
                    const PrimitivePush params{{v.width,v.height,F(r.bp_linepoint&255u)/6.f,F((r.bp_linepoint>>8)&255u)/6.f},
                        {r.line_tex_mask,r.point_tex_mask,divisors[(r.bp_linepoint>>16)&7u],divisors[(r.bp_linepoint>>19)&7u]}};
                    push_alpha(res.command,chosen_layout,8u,0u,sizeof(params),&params);
                }
                ++result.tev_gpu_draws;
                if(bloom)bloom_lineage.pending=bloom_producer;
            }else{
                H pipeline=pipeline_for(r,result);
                if(!pipeline)continue;
                if(pipeline!=last_pipeline){flush_draws();bind_pipeline(res.command,0,pipeline);last_pipeline=pipeline;}
                if(set!=last_descriptor){bind_set(res.command,0,res.pipelineLayout,0,1,&set,0,nullptr);last_descriptor=set;}
                AlphaPush alpha{F(r.bp_alpha&255u)/255.f,F((r.bp_alpha>>8)&255u)/255.f,
                                int32_t((r.bp_alpha>>16)&7u),int32_t((r.bp_alpha>>19)&7u),
                                int32_t((r.bp_alpha>>22)&3u)};
                push_alpha(res.command,res.pipelineLayout,16u,0u,(U)sizeof(alpha),&alpha);
                if(alpha.comp0!=7 || alpha.comp1!=7)++result.alpha_tested_draws;
            }
            if(r.bp_depth&1u)++result.depth_tested_draws;
            const bool queried=trace&&trace->begin(res.command,range_index);
            if(native){
                if(!trace&&(r.primitive&0xf8u)<0xa8u){
                    if(pending.append(r.first_vertex,r.vertex_count,emit_indexed))++coalesced_ranges;
                }else{flush_draws();emit_indexed(r.first_vertex,r.vertex_count);}
            }else draw(res.command,r.vertex_count,1,r.first_vertex,0);
            if(native&&msaa_depth&&tls_graphics::depth_state(r.bp_depth).write)msaa_depth->mark_write(scissor);
            if(queried)trace->end(res.command);
        }
        finish_draw_block(ranges.size());
        run_prior_events(std::numeric_limits<U>::max());
        if(pass_active){end_pass(res.command);pass_active=false;if(msaa_depth&&!native)msaa_depth->resolve(res.command,res);}
        barrier(vk,res.command,res.output,LAYOUT_COLOR,LAYOUT_TRANSFER_SRC,
                ACCESS_COLOR,ACCESS_TRANSFER_READ,COLOR_STAGE,TRANSFER_STAGE);
        phase_end("6h_tail_events",efb_events.size());
        if(trace)trace->finish_commands(res.command);
        if(native){
            // Presenter will append its GPU compositor and submit the command
            // buffer with a fence. No map/readback, GL blit or queue idle.
            end_stream_slot();
            uploaded=true;image_used=true;++submitted;
            result.ok=(result.tev_gpu_skipped_draws==0);
            for(const auto& state:tev_states)if(state.shader_id==UINT16_MAX)++result.tev_profiles_unknown;else ++result.tev_profiles_captured;
            result.gpu_texture_uploads=live_texture_uploads-uploads_before;
            result.unavailable_cpu_texture_versions=skipped_textures;
            result.message="Native GX/TEV commands recorded; submission and visual parity unverified";
            return result;
        }
        if(!readback_at_xfb)
            copy_to_buffer(res.command,res.output,LAYOUT_TRANSFER_SRC,
                           res.readback,1,&srcRegion);
        MemoryBarrier host{46,nullptr,ACCESS_TRANSFER_WRITE,0x2000};
        vk.devaddr<void(*)(H,U,U,U,U,const MemoryBarrier*,U,const void*,U,const void*)>("vkCmdPipelineBarrier")(
            res.command,TRANSFER_STAGE,0x4000,0,1,&host,0,nullptr,0,nullptr);
        vk.ok<R(*)(H)>("vkEndCommandBuffer",res.command);
        Submit submit{4,nullptr,0,nullptr,nullptr,1,&res.command,0,nullptr};
        vk.ok<R(*)(H,U,const Submit*,H)>("vkQueueSubmit",vk.queue,1,&submit,nullptr);
        vk.ok<R(*)(H)>("vkQueueWaitIdle",vk.queue);
        uploaded=true;image_used=true;
        void* mapped=nullptr;
        vk.ok<R(*)(H,H,Sz,Sz,U,void**)>("vkMapMemory",vk.dev,res.readbackMem,0,WIDTH*HEIGHT*4,0,&mapped);
        const uint8_t* b=static_cast<const uint8_t*>(mapped);
        // The temporary OpenGL presenter expects a 640x528 RGBA image. Its
        // input must be the XFB rectangle, not the entire embedded framebuffer.
        // The source is top-row-first (as read from this Vulkan image).
        // Rasterization is still native Vulkan; this resampling affects only
        // the diagnostic readback / OpenGL preview, not GX GPU operations.
        if(readback_at_xfb &&
           tls_vk_xfb::to_preview(b,(size_t)WIDTH*HEIGHT*4,
                                  int(WIDTH),int(HEIGHT),
                                  {xfb_x,xfb_y,xfb_w,xfb_h},
                                  int(WIDTH),int(HEIGHT),pixels)){
            ++result.xfb_cropped_previews;
        }else pixels.assign(b,b+WIDTH*HEIGHT*4);
        vk.devaddr<void(*)(H,H)>("vkUnmapMemory")(vk.dev,res.readbackMem);
        U touched=0;
        for(U i=0;i<WIDTH*HEIGHT;i++) {
            const uint8_t* px=pixels.data()+4*i;
            if(px[0]!=13 || px[1]!=20 || px[2]!=31) ++touched;
        }
        result.ok=(!tev || ranges.empty() || result.tev_gpu_draws!=0u);
        result.nonzero_pixels=touched;
        result.gpu_texture_uploads=live_texture_uploads-uploads_before;
        result.unavailable_cpu_texture_versions=skipped_textures;
        result.message=tev ? (result.ok ?
                             "Full TEV SPIR-V graphics draws submitted (visual correctness unverified)" :
                             "All full-TEV draws skipped; not presenting an unchanged EFB as a success") :
                             "Diagnostic single-texture GPU path (full TEV disabled)";
        ++submitted;
        return result;
    }
};
std::unique_ptr<Persistent> live_context;
} // namespace anonymous

Result render_live_frame(void* instance,void* physical,void* device,void* queue,
        void*(*get_instance_proc)(void*,const char*),
        const std::vector<float>& xyuv,
        const std::vector<tls_gx_shared::DrawRange>& ranges,
        const tls_gx_shared::Stream& gx_state,
        const std::vector<tls_gx_shared::EfbEvent>& efb_events,
        const std::vector<GVtx>& raw_gx_vertices,
        const std::vector<tls_vk_tev::DrawState>& tev_states,
        std::vector<uint8_t>& rgba) {
    try {
        if(raw_gx_vertices.size()!=xyuv.size()/GX_VERTEX_FLOATS ||
           tev_states.size()!=ranges.size())
            throw std::runtime_error("GX/TEV frame capture lost vertex or draw alignment");
        for(size_t i=0;i<ranges.size();++i){
            if(tev_states[i].first_vertex!=ranges[i].first_vertex ||
               tev_states[i].vertex_count!=ranges[i].vertex_count)
                throw std::runtime_error("GX/TEV draw-state order mismatch");
        }
        if(!live_context)live_context=std::make_unique<Persistent>(instance,physical,device,queue,
                                                get_instance_proc,g_queue_family);
        auto result=live_context->render(xyuv,ranges,gx_state,efb_events,
                                         raw_gx_vertices,tev_states,rgba);
        // Metadata coverage is measured AFTER the real Stage13 draw to make
        // it obvious these counts do not claim TEV shader execution.
        const void* previous_xf=nullptr;
        for(const auto& state:tev_states){
            if(state.shader_id==UINT16_MAX)++result.tev_profiles_unknown;
            else ++result.tev_profiles_captured;
            if(!state.bindings.complete())++result.tev_missing_texture_draws;
            if(state.xf_identity()!=previous_xf){
                if(state.has_xf())++result.tev_xf_snapshots;
                previous_xf=state.xf_identity();
            }
        }
        return result;
    }catch(const std::exception& e){
        live_context.reset();
        Result r;r.message=e.what();return r;
    }
}
void shutdown_live_frame() { live_context.reset(); }
} // namespace tls_vk_live_raster

#ifdef TLS_NATIVE_VULKAN
namespace tls_vk_native {
struct NativeGxRenderer::Impl {
    std::unique_ptr<tls_vk_live_raster::Persistent> raster;
    unsigned ui_traces=0;
};
NativeGxRenderer::NativeGxRenderer():impl_(std::make_unique<Impl>()){}
NativeGxRenderer::~NativeGxRenderer() noexcept {close();}
void NativeGxRenderer::open(const char* title,int width,int height,bool fullscreen,bool vsync,bool widescreen,int scale){
    if(impl_->raster)throw std::logic_error("native GX renderer already open");
    presenter_.open(title,width,height,fullscreen,vsync,widescreen,scale);
    try{
        const auto& d=presenter_.device();const auto& w=presenter_.surface();
        // Reuse the recovered x64 Vulkan dispatch ABI, with the SAME device
        // and graphics queue as the native presenter. No offscreen device.
        impl_->raster=std::make_unique<tls_vk_live_raster::Persistent>(
            reinterpret_cast<void*>(w.instance()),reinterpret_cast<void*>(d.physical()),
            reinterpret_cast<void*>(d.handle()),reinterpret_cast<void*>(d.graphics_queue()),
            reinterpret_cast<void*(*)(void*,const char*)>(w.instance_proc()),d.graphics_family(),true,scale,d.max_anisotropy(),reinterpret_cast<void*>(d.pipeline_cache()),d.texture_requirements2());
        // The window already exists, but no GX work is in flight. SDL calls
        // are made by the owning thread, never by compile workers.
        auto* window=presenter_.surface().window();
        const std::string base=title?title:"The Last Story";
        std::fprintf(stderr,"[TLS Vulkan 6M] startup modes: hybrid_requested=%u reason=%s (exact layout unchanged)\n",unsigned(tls_vk_hybrid::requested()),tls_vk_hybrid::reason());std::fflush(stderr);
        impl_->raster->preallocate_uploads();
        impl_->raster->prewarm_decoded_textures();
        impl_->raster->prewarm_efb_targets();
        const bool conservative=d.begin_startup_prewarm();
        const bool prewarm_complete=impl_->raster->prewarm_pipelines(conservative,[&](size_t completed,size_t total){
            if(total&&window){const auto text=base+" | Preparing shaders "+std::to_string(completed)+"/"+std::to_string(total);
                SDL_SetWindowTitle(window,text.c_str());}
        },[&](size_t completed){d.checkpoint_startup_wave(completed);});
        impl_->raster->prewarm_hybrid([&](size_t completed,size_t total){
            if(total)std::fprintf(stderr,"[TLS Vulkan 6K] hybrid preparation: %zu/%zu\n",completed,total);
        });
        const bool cache_saved=d.checkpoint_cold_cache(impl_->raster->startup_recovered_recipes,conservative);
        impl_->raster->checkpoint_recovered_recipes(cache_saved);
        d.finish_startup_prewarm(prewarm_complete,conservative,cache_saved);
        if(window)SDL_SetWindowTitle(window,base.c_str());
    }catch(...){close();throw;}
}
void NativeGxRenderer::close() noexcept {
    presenter_.retire(); // GPU completion and scheduler resources first
    impl_->raster.reset(); // free all EFB/TEV allocations before destroying device
    presenter_.close();
}
GVtx* NativeGxRenderer::begin_vertex_stream(){
    if(!impl_->raster)throw std::logic_error("native GX renderer not open");
    return impl_->raster->tev->begin_direct(presenter_.reserve_upload_slot());
}
tls_vk_live_raster::Result NativeGxRenderer::frame(
    const std::vector<float>& projected,const std::vector<tls_gx_shared::DrawRange>& ranges,
    const tls_gx_shared::Stream& gx,const std::vector<tls_gx_shared::EfbEvent>& events,
    const std::vector<GVtx>& vertices,const std::vector<tls_vk_tev::DrawState>& states,bool wait,const std::vector<uint32_t>& indices,size_t direct_vertices){
    if(!impl_->raster)throw std::logic_error("native GX renderer is not open");
    try{
        tls_vk_live_raster::Result result;
        std::unique_ptr<tls_vk_live_raster::MenuTrace> trace;
        const char* debug=std::getenv("TLS_VK_UI_TRACE");
        const uint64_t next=impl_->raster->submitted+1;
        // Two representative menu-sized submissions, no repeat captures.
        const uint64_t target=impl_->ui_traces==0?900:1500;
        if(impl_->raster->geometry.scale==1 && debug && std::strcmp(debug,"1")==0 && impl_->ui_traces<2 && next>=target && ranges.size()>=100 && ranges.size()<=512 && !events.empty()){
            trace=std::make_unique<tls_vk_live_raster::MenuTrace>(impl_->raster->vk,next);
            ++impl_->ui_traces;
        }
        using Clock=std::chrono::steady_clock;
        tls_6e_trace::Scope trace_batch("gx_batch",next,ranges.size());
        const auto batch_start=Clock::now();auto record_start=batch_start,record_end=batch_start;
        tls_6e_trace::mark("gx_batch_flags",wait,impl_->raster->stream_memory_pressure());
        const bool ordered=wait&&!trace&&presenter_.ordered_drawdone();
        if(wait)tls_6e_trace::mark("6n_drawdone_batch",next,ordered);
        presenter_.work([&](const FrameScheduler::WorkBegin& work){
            tls_6e_trace::Scope trace_record("gx_vk_record",work.serial,ranges.size());
            tls_6e_trace::mark("gx_work_begin",work.serial,wait);
            record_start=Clock::now();
            const auto cmd=work.command;
            impl_->raster->begin_stream_slot(work.slot,work.serial,work.completed);
            auto* tev_trace=impl_->raster->tev.get();auto* depth_trace=impl_->raster->msaa_depth.get();
            const auto xf_before=tev_trace?tev_trace->xf_written:0;
            const auto direct_before=tev_trace?tev_trace->direct_bytes:0;
            const auto desc_before=tev_trace?tev_trace->descriptor_allocated:0;
            const auto join_before=tev_trace?tev_trace->prep_join_us:0;
            const auto depth_before=depth_trace?depth_trace->pixels:0;
            const auto depth_calls_before=depth_trace?depth_trace->calls:0;
            std::vector<uint8_t> no_readback;
            result=impl_->raster->render(projected,ranges,gx,events,vertices,states,no_readback,
              reinterpret_cast<void*>(cmd),[&](void* image,const tls_gx_shared::EfbEvent& e){
                const auto rect=impl_->raster->geometry.scaled({e.x,e.y,e.w,e.h});
                presenter_.capture_address(cmd,reinterpret_cast<VkImage>(image),e.destination,rect.x,rect.y,rect.w,rect.h);
              },trace.get(),&indices,direct_vertices);
            if(!result.ok || result.tev_gpu_skipped_draws || result.efb_unsupported_copies ||
               result.xfb_invalid_copies || result.unavailable_cpu_texture_versions)
                throw std::runtime_error("native GX unresolved: draws="+std::to_string(result.tev_gpu_skipped_draws)+
                  " unknown="+std::to_string(result.tev_profiles_unknown)+" EFB="+std::to_string(result.efb_unsupported_copies)+
                  " XFB="+std::to_string(result.xfb_invalid_copies)+" texture="+std::to_string(result.unavailable_cpu_texture_versions)+
                  " descriptor_incomplete="+std::to_string(result.tev_descriptor_rejections[2])+
                  " descriptor_absent="+std::to_string(result.tev_descriptor_rejections[4]));
            if(tls_6e_trace::active()){
                if(tev_trace){tls_6e_trace::mark("batch_xf_bytes",work.serial,tev_trace->xf_written-xf_before);
                    tls_6e_trace::mark("batch_vertex_bytes",work.serial,tev_trace->direct_bytes-direct_before);
                    tls_6e_trace::mark("batch_descriptor_allocations",work.serial,tev_trace->descriptor_allocated-desc_before);
                    tls_6e_trace::mark("batch_prep_join_us",work.serial,tev_trace->prep_join_us-join_before);}
                if(depth_trace){tls_6e_trace::mark("batch_depth_pixels",work.serial,depth_trace->pixels-depth_before);
                    tls_6e_trace::mark("batch_depth_resolves",work.serial,depth_trace->calls-depth_calls_before);}
            }
            record_end=Clock::now();
        },wait||bool(trace),impl_->raster->stream_memory_pressure(),ordered);
        const auto batch_end=Clock::now();
        auto us=[](auto a,auto b){return uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(b-a).count());};
        const auto wait_us=us(batch_start,record_start),record_us=us(record_start,record_end),submit_us=us(record_end,batch_end);
        auto& perf=*impl_->raster;++perf.batch_count;
        if(perf.batch_count%3000==0)perf.cache_footprint();
        perf.batch_wait_max_us=std::max(perf.batch_wait_max_us,wait_us);
        perf.batch_record_max_us=std::max(perf.batch_record_max_us,record_us);
        perf.batch_submit_max_us=std::max(perf.batch_submit_max_us,submit_us);
        if(wait_us+record_us+submit_us>=40000){++perf.batch_slow;
            if(perf.batch_slow<=20||perf.batch_slow%30==0||wait_us+record_us+submit_us>=200000)
                std::fprintf(stderr,"[TLS Vulkan perf] slow batch: serial=%llu ranges=%zu wait_us=%llu record_us=%llu submit_us=%llu\n",(unsigned long long)next,ranges.size(),(unsigned long long)wait_us,(unsigned long long)record_us,(unsigned long long)submit_us);
        }
        if(trace)trace->save(ranges,states);
        return result;
    }catch(...){close();throw;}
}
void NativeGxRenderer::ssao_key(bool shift,bool diagnostic){if(impl_->raster)impl_->raster->request_ssao(shift,diagnostic);}
const char* NativeGxRenderer::ssao_status() const noexcept {return impl_->raster?impl_->raster->ssao_mode.status():"OFF";}
void NativeGxRenderer::present(uint32_t address,uint32_t lines){
    presenter_.present_address(address,lines);
}
void NativeGxRenderer::read_efb(std::vector<uint32_t>& argb,std::vector<uint32_t>& z){
    auto& r=*impl_->raster;uint32_t w=0,h=0;
    {tls_6e_trace::Scope wait("6h_read_gpu_wait",0,0);
    presenter_.work([&](const FrameScheduler::WorkBegin& work){tls_6e_trace::Scope rec("6h_read_record",work.serial,0);r.record_read(reinterpret_cast<void*>(work.command),0,false,w,h);},true,false,r.readback_optimized);}
    const size_t count=size_t(w)*h;const auto& g=r.geometry;
    argb.resize(size_t(tls_graphics::EFB_W)*tls_graphics::EFB_H);z.resize(argb.size());
    auto sample=[&](const uint8_t* raw){
        for(int y=0;y<tls_graphics::EFB_H;++y)for(int x=0;x<tls_graphics::EFB_W;++x){
            const size_t i=g.guest_sample(x,y,w),d=size_t(y)*tls_graphics::EFB_W+x;
            const auto* c=raw+i*4;argb[d]=(uint32_t(c[3])<<24)|(uint32_t(c[0])<<16)|(uint32_t(c[1])<<8)|c[2];
            float depth;std::memcpy(&depth,raw+count*4+i*4,4);
            z[d]=std::isfinite(depth)?uint32_t(std::clamp(depth,0.f,1.f)*16777215.f):0u;
        }
    };
    if(r.readback_optimized)r.consume_read(count*8,sample);else{const auto raw=r.mapped_read(count*8);sample(raw.data());}
}
void NativeGxRenderer::read_copy(uint32_t addr,int width,int height,std::vector<uint8_t>& rgba){
    if(width<=0||height<=0||width>640||height>528)throw std::runtime_error("invalid CPU EFB copy read size");
    auto& r=*impl_->raster;
    tls_6e_trace::Scope total("6h_copy_read",addr,(uint64_t(width)<<32)|uint32_t(height));
    const auto it=r.efb_images.find(addr);
    const bool valid=it!=r.efb_images.end()&&it->second.has_pixels;
    const tls_vk_readback_6h::Key key{addr,valid?it->second.serial:0,uint32_t(width),uint32_t(height)};
    if(r.readback_optimized&&valid&&r.copy_read_cache.get(key,rgba)){++r.read_cache_hits;tls_6e_trace::mark("6h_read_cache_hit",addr,key.serial);return;}
    ++r.read_cache_misses;tls_6e_trace::mark("6h_read_cache_miss",addr,key.serial);
    uint32_t w=0,h=0;
    {tls_6e_trace::Scope wait("6h_read_gpu_wait",addr,key.serial);
    presenter_.work([&](const FrameScheduler::WorkBegin& work){tls_6e_trace::Scope rec("6h_read_record",work.serial,addr);r.record_read(reinterpret_cast<void*>(work.command),addr,true,w,h);},true,false,r.readback_optimized);}
    auto sample=[&](const uint8_t* raw){tls_vk_readback_6h::sample_rgba(raw,w,h,r.geometry.scale,width,height,rgba);};
    if(r.readback_optimized)r.consume_read(size_t(w)*h*4,sample);else{const auto raw=r.mapped_read(size_t(w)*h*4);sample(raw.data());}
    if(r.readback_optimized&&valid&&w&&h)r.copy_read_cache.put(key,rgba);
}
} // namespace tls_vk_native

#endif // TLS_NATIVE_VULKAN
