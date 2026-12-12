// The Last Story - experimental Vulkan in-process offscreen GX raster, Stage 7.
// The live, XF-projected GX vertex buffer is the input. Rasterization is Vulkan;
// the game is STILL presented by OpenGL. Placeholder texture, not Wii TEV.
// Uses only Vulkan 1.0 dispatch; no Vulkan headers, SDK or runtime downloads.
#include "tls_vk_live_raster.hpp"
#include "tls_vk_spirv.hpp"
#include "tls_vk_alpha_spirv.hpp"
#include "tls_vk_depth_spirv.hpp"
#include "tls_vk_tev_spirv.hpp"
#include "tls_vk_efb_copy_spirv.hpp"
#include "tls_vk_efb_revision_cache.hpp"
#include "tls_vk_xfb_crop.hpp"
#include "tls_vk_pe_state.hpp"
#include "tls_graphics_texture.hpp"
#include "tls_graphics_msaa.hpp"
#include "tls_graphics_bloom.hpp"
#include "tls_graphics_dof.hpp"
#include "tls_graphics_scene_guard.hpp"
#include "tls_graphics_selfshadow_shaders.hpp"
#include "tls_graphics_efb_geometry.hpp"
#include "tls_graphics_render_state.hpp"
#include "tls_vk_gx_projection.hpp"
#include <functional>
#include <fstream>
#include <iomanip>
#ifdef TLS_NATIVE_VULKAN
#include "tls_vk_native_gx_renderer.hpp"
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

U alloc_mem(Api& vk, const MemReq& req, U flags,H& mem){
    MemProps props{};
    auto fp=vk.addr<void(*)(H,MemProps*)>("vkGetPhysicalDeviceMemoryProperties");
    fp(vk.physical,&props);
    for(U i=0;i<props.typeCount && i<32;i++) if((req.bits&(1u<<i))&&(props.types[i].flags&flags)==flags){
        MemAlloc ai{5,nullptr,req.size,i};
        vk.ok<R(*)(H,const MemAlloc*,const void*,H*)>("vkAllocateMemory",vk.dev,&ai,nullptr,&mem);
        return i;
    }
    throw std::runtime_error("No suitable Vulkan memory type");
}
void make_buffer(Api& vk,Sz size,U usage,U memoryFlags,H& buffer,H& memory,const void* contents=nullptr){
    BufferInfo bi{12,nullptr,0,size,usage,0,0,nullptr};
    vk.ok<R(*)(H,const BufferInfo*,const void*,H*)>("vkCreateBuffer",vk.dev,&bi,nullptr,&buffer);
    MemReq mr{};vk.devaddr<void(*)(H,H,MemReq*)>("vkGetBufferMemoryRequirements")(vk.dev,buffer,&mr);
    alloc_mem(vk,mr,memoryFlags,memory);
    vk.ok<R(*)(H,H,H,Sz)>("vkBindBufferMemory",vk.dev,buffer,memory,0);
    if(contents){
        void* dst=nullptr;
        vk.ok<R(*)(H,H,Sz,Sz,U,void**)>("vkMapMemory",vk.dev,memory,0,size,0,&dst);
        std::memcpy(dst,contents,size);
        vk.devaddr<void(*)(H,H)>("vkUnmapMemory")(vk.dev,memory);
    }
}
void make_image(Api& vk,U w,U h,U usage,H& img,H& mem,U levels=1, Sz* allocated=nullptr, Sz budget=UINT64_MAX){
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
void record_texture_mips(Api& vk,H command,H image,H staging,const tls_vk_mip::Chain& chain){
    if(!chain.count||chain.count>chain.levels.size())throw std::invalid_argument("invalid mip chain");
    barrier(vk,command,image,LAYOUT_UNDEF,LAYOUT_TRANSFER_DST,
            0,ACCESS_TRANSFER_WRITE,TOP,TRANSFER_STAGE,1,chain.count);
    std::array<BufferImageCopy,11> regions{};
    for(U i=0;i<chain.count;++i){const auto& l=chain.levels[i];
        regions[i]={l.offset,0,0,{1,i,0,1},{0,0,0},{l.width,l.height,1}};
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
};
struct EfbTexture {
    U addr=0,w=0,h=0;
    H frame=nullptr;
    uint32_t serial=0;
    H image=nullptr,memory=nullptr,view=nullptr,set=nullptr;
    bool has_pixels=false;
    Sz allocation_bytes=0;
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
    std::unique_ptr<SsaoGpu> ssao;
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
    std::vector<GpuTexture> gpu_textures=std::vector<GpuTexture>(MAX_TEX_SLOTS);
    static constexpr Sz NATIVE_TEXTURE_BUDGET=768ull*1024*1024;
    Sz texture_allocated_bytes=0;
    std::array<H,MAX_TEX_SLOTS+1+MAX_EFB_TEX_SLOTS> descriptor_sets{};
    std::unordered_map<U,EfbTexture> efb_images; // latest copy per Wii address
    std::vector<EfbTexture> retired_efb_images; // earlier copies retained until GPU idle
    // Explicit development safety bounds, not hardware or Wii limitations.
    static constexpr Sz NATIVE_EFB_BUDGET=tls_vk_efb_revision_cache::BASE_BUDGET;
    Sz native_efb_budget=NATIVE_EFB_BUDGET;
    static constexpr size_t NATIVE_EFB_IMAGE_LIMIT=1024;
    Sz efb_allocated_bytes=0;
    uint32_t live_texture_uploads=0;
    uint32_t skipped_textures=0;
    std::unordered_map<uint64_t,H> blend_pipelines;
    uint32_t skipped_pipeline_overflow=0;
    static constexpr size_t MAX_BLEND_PIPELINES=4096; // native gameplay encounters many more GX states than menus
    Persistent(H instance,H physical,H device,H queue,void*(*get)(H,const char*), U family, bool external=false,int scale=1,float anisotropy_limit=1.f,H pipeline_cache=nullptr)
       :vk{instance,physical,device,queue,get,pipeline_cache}, res(vk),native_recording(external),geometry(external?scale:1),
        WIDTH(U(geometry.width())),HEIGHT(U(geometry.height())) {
        if (external) {
            MemProps props{};
            vk.addr<void(*)(H,MemProps*)>("vkGetPhysicalDeviceMemoryProperties")(vk.physical,&props);
            Sz local_heap=0;
            for (U i=0;i<props.heapCount && i<16;++i)
                if (props.heaps[i].flags & 1u) local_heap=std::max(local_heap,props.heaps[i].size);
            native_efb_budget=tls_vk_efb_revision_cache::scaled_budget(geometry.scale,local_heap);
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
        make_buffer(vk,WIDTH*HEIGHT*(external?8u:4u),2,VK_HOST_VISIBLE|VK_HOST_COHERENT,
                    res.readback,res.readbackMem);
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
            msaa_depth->initialize(res);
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
                ssao=std::make_unique<SsaoGpu>(vk,WIDTH,HEIGHT,samples,std::strcmp(ao_mode,"mask")==0?1:2);
                ssao->initialize(res,geometry.scale);
            }
            const char* dof_gate=std::getenv("TLS_VK_DEV_DOF");
            const char* dof_mode=std::getenv("TLS_DOF_QUALITY");
            dof_enabled=dof_gate && std::strcmp(dof_gate,"1")==0 && dof_mode && (std::strcmp(dof_mode,"High")==0 || std::strcmp(dof_mode,"high")==0);
        }
    }

    H create_pipeline(const ColorAttachment& attachment,U bpDepth,U cullMode,
                      uint16_t tev_shader=UINT16_MAX,U logic_enable=0,U logic_op=0,U topology=3) {
        const bool full_tev=(tev_shader!=UINT16_MAX);
        if(full_tev){
            if(!tev)throw std::runtime_error("TEV pipeline requested without GPU resources");
            tev->ensure_shader(tev_shader);
        }
        StageInfo stages[3]={{18,nullptr,0,1,full_tev?tev->vert_modules[tev_shader]:res.vs,"main",nullptr},
                             {18,nullptr,0,16,full_tev?tev->frag_modules[tev_shader]:res.fs,"main",nullptr},{}};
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
                            full_tev?tev->pipeline_layout:res.pipelineLayout,res.pass,0,nullptr,-1};
        H pipeline=nullptr;
        vk.ok<R(*)(H,H,U,const GraphicsPipeline*,const void*,H*)>(
            "vkCreateGraphicsPipelines",vk.dev,vk.pipeline_cache,1,&gp,nullptr,&pipeline);
        return pipeline;
    }
    // Direct translation of the GX PE blend and color-update state already
    // implemented by the working GL renderer. The old Stage 9 pipeline used
    // SRC_ALPHA/ONE_MINUS_SRC_ALPHA regardless of the BP factor settings.
    // The audited native TEV pack has identical primary and secondary colors.
    // Use ordinary source factors; only the old diagnostic path
    // retains its previous approximation; it is not the native backend.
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
    ~Persistent() {
        // Previous render waits for graphics queue idle; destructor waits again
        // before destroying any resources potentially referenced by commands.
        auto wait=vk.devaddr<R(*)(H)>("vkDeviceWaitIdle");wait(vk.dev);
        auto destroy_pipe=vk.devaddr<void(*)(H,H,const void*)>("vkDestroyPipeline");
        for(auto& entry:blend_pipelines)if(entry.second)destroy_pipe(vk.dev,entry.second,nullptr);
        blend_pipelines.clear();
        tev.reset(); // release TEV descriptors/samplers BEFORE their image views
        bloom.reset();dof.reset();retired_dof.clear();selfshadow.reset();ssao.reset();
        for(auto& t:gpu_textures)release(t);
        for(auto& pair:efb_images)destroy_efb_resources(pair.second);
        efb_images.clear();
        for(auto& t:retired_efb_images)destroy_efb_resources(t);
        retired_efb_images.clear();
    }
    void release_texture_staging(GpuTexture& t){
        if(t.staging)vk.devaddr<void(*)(H,H,const void*)>("vkDestroyBuffer")(vk.dev,t.staging,nullptr);
        if(t.staging_memory)vk.devaddr<void(*)(H,H,const void*)>("vkFreeMemory")(vk.dev,t.staging_memory,nullptr);
        t.staging=t.staging_memory=nullptr;
    }
    void release(GpuTexture& t){
        auto dv=vk.devaddr<void(*)(H,H,const void*)>("vkDestroyImageView");
        auto di=vk.devaddr<void(*)(H,H,const void*)>("vkDestroyImage");
        auto db=vk.devaddr<void(*)(H,H,const void*)>("vkDestroyBuffer");
        auto dm=vk.devaddr<void(*)(H,H,const void*)>("vkFreeMemory");
        if(t.view)dv(vk.dev,t.view,nullptr);
        if(t.image)di(vk.dev,t.image,nullptr);
        if(t.staging)db(vk.dev,t.staging,nullptr);
        if(t.memory)dm(vk.dev,t.memory,nullptr);
        if(t.staging_memory)dm(vk.dev,t.staging_memory,nullptr);
        texture_allocated_bytes-=t.allocation_bytes;
        t={};
    }
    void destroy_efb_resources(EfbTexture& e) {
        if(e.frame)vk.devaddr<void(*)(H,H,const void*)>("vkDestroyFramebuffer")(vk.dev,e.frame,nullptr);
        if(e.view)vk.devaddr<void(*)(H,H,const void*)>("vkDestroyImageView")(vk.dev,e.view,nullptr);
        if(e.image)vk.devaddr<void(*)(H,H,const void*)>("vkDestroyImage")(vk.dev,e.image,nullptr);
        if(e.memory)vk.devaddr<void(*)(H,H,const void*)>("vkFreeMemory")(vk.dev,e.memory,nullptr);
        efb_allocated_bytes-=e.allocation_bytes;
        e={};
    }
    // This is called AFTER the previous frame's vkQueueWaitIdle. Earlier
    // frame versions are now unreachable from any pending GPU commands.
    void release_completed_efb_versions() {
        for(auto& t:retired_efb_images)destroy_efb_resources(t);
        retired_efb_images.clear();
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
            Sz bytes=0;
            make_image(vk,t.w,t.h,IMG_COLOR|IMG_TX_DST|IMG_TX_SRC|4,t.image,t.memory,1,
                       native_recording?&bytes:nullptr,native_recording?tls_vk_efb_revision_cache::remaining_budget(native_efb_budget,efb_allocated_bytes):UINT64_MAX);
            t.allocation_bytes=bytes;efb_allocated_bytes+=bytes;
            t.view=image_view(vk,t.image);
            t.frame=efb_converter->create_frame(t.view,t.w,t.h);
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
        const auto chain=tls_vk_mip::layout(src.width,src.height,src.levels);
        if(!chain.count || chain.bytes!=src.rgba.size())
            throw std::runtime_error("incomplete GPU texture mip payload");
        release(slot);
        slot.id=src.id;slot.revision=src.revision;slot.w=src.width;slot.h=src.height;slot.mip_levels=chain.count;
        make_buffer(vk,src.rgba.size(),1,VK_HOST_VISIBLE|VK_HOST_COHERENT,
                    slot.staging,slot.staging_memory,src.rgba.data());
        make_image(vk,src.width,src.height,IMG_TX_DST|4,slot.image,slot.memory,chain.count,
                   &slot.allocation_bytes,native_recording?NATIVE_TEXTURE_BUDGET-texture_allocated_bytes:UINT64_MAX);
        texture_allocated_bytes+=slot.allocation_bytes;
        slot.view=image_view(vk,slot.image,chain.count);
        // Full native TEV has per-draw descriptors. Only the old diagnostic
        // renderer needs a fixed per-texture set.
        if(descSet){
            DescImage di{res.sampler,slot.view,LAYOUT_SHADER};
            DescWrite dw{35,nullptr,descSet,0,0,1,1,&di,nullptr,nullptr};
            vk.devaddr<void(*)(H,U,const DescWrite*,U,const void*)>("vkUpdateDescriptorSets")(
                vk.dev,1,&dw,0,nullptr);
        }
        record_texture_mips(vk,res.command,slot.image,slot.staging,chain);
        ++live_texture_uploads;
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
                  MenuTrace* trace=nullptr) {
        const bool native=external_command!=nullptr;
        if(native != native_recording || (native && (!capture_xfb || !tev || res.commandPool)))
            throw std::logic_error("native recording requires external command, capture callback and full TEV");
        // res.command is a non-owning handle in native mode. Never reset or
        // submit the presenter's command buffer from the GX encoder.
        if(native)res.command=external_command;
        if((!native && xyuv.empty() && efb_events.empty()) || xyuv.size()>MAX_LIVE_FLOATS || xyuv.size()%(native?GX_VERTEX_FLOATS:3u*GX_VERTEX_FLOATS) || ranges.size()>16384 || efb_events.size()>8192)
            throw std::runtime_error("Invalid whole-frame triangle payload");
        for(const auto& range:ranges){
            const U prim=range.primitive&0xf8u;
            const U divisor=native?(prim==0xb8?1u:prim>=0xa8?2u:3u):3u;
            if(range.vertex_count==0 || range.vertex_count%divisor ||
               uint64_t(range.first_vertex)+range.vertex_count>xyuv.size()/GX_VERTEX_FLOATS)
                throw std::runtime_error("Invalid GX draw range");
        }
        // The TEV path binds the original 132-byte GX vertex stream, while
        // draws and frozen PS/XF descriptors are indexed by the projected
        // diagnostic stream. A desynchronized capture must fail BEFORE any
        // GPU buffer upload or vkCmdDraw: otherwise a valid draw range could
        // read beyond the raw vertex buffer or access a missing state entry.
        if(tev){
            const size_t vertex_count=xyuv.size()/GX_VERTEX_FLOATS;
            if(raw_gx_vertices.size()!=vertex_count || tev_states.size()!=ranges.size())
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
        if(bloom)bloom->begin_batch();
        retired_dof.clear();if(dof)dof->begin_batch();
        release_completed_efb_versions();
        Result result;result.vertices=(U)(xyuv.size()/GX_VERTEX_FLOATS);
        result.gx_draw_ranges=(U)ranges.size();
        const U uploads_before=live_texture_uploads;
        if(tev)tev->prepare(raw_gx_vertices,tev_states);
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
        // Native submission waits all shared-resource fences before entering
        // render(). Free staging from completed transfers; pin ALL requested
        // revisions before choosing any eviction victim, independent of hash order.
        if(native){
            for(U i=0;i<gpu_textures.size();++i){
                auto& t=gpu_textures[i];release_texture_staging(t);
                const auto it=needed.find(t.revision);
                in_frame[i]=t.id && it!=needed.end() && it->second==t.id;
            }
        }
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
                for(U i=0;i<gpu_textures.size();++i)
                    if(!in_frame[i] && !gpu_textures[i].id){use=(int)i;break;}
                if(use<0){
                    uint64_t oldest=UINT64_MAX;
                    for(U i=0;i<gpu_textures.size();++i)
                        if(!in_frame[i] && gpu_textures[i].last_frame<oldest){
                            oldest=gpu_textures[i].last_frame;use=(int)i;
                        }
                }
                if(use<0 && native){
                    // No fixed descriptor-slot ceiling for the native path.
                    use=(int)gpu_textures.size();gpu_textures.emplace_back();in_frame.push_back(false);
                }
                if(use>=0){
                    if(native){
                        // Reclaim unpinned images before allocating when close to budget.
                        release(gpu_textures[(U)use]);
                        const Sz estimate=Sz(src->rgba.size());
                        if(estimate>NATIVE_TEXTURE_BUDGET-texture_allocated_bytes){
                            for(U i=0;i<gpu_textures.size();++i)if(!in_frame[i] && i!=(U)use)release(gpu_textures[i]);
                        }
                    }
                    upload_texture(gpu_textures[(U)use],*src,native?nullptr:descriptor_sets[(U)use+1]);
                }
            }
            if(use>=0){
                in_frame[(U)use]=true;
                gpu_textures[(U)use].last_frame=submitted+1;
                bound_versions.emplace(revision,(U)use+1);
            } else ++skipped_textures;
        }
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
        auto end_pass=vk.devaddr<void(*)(H)>("vkCmdEndRenderPass");
        const H vbufs[1]={tev?tev->raw_vertex:res.vertex};const Sz offs[1]={0};
        auto bind_vertex=vk.devaddr<void(*)(H,U,U,const H*,const Sz*)>("vkCmdBindVertexBuffers");
        auto bind_set=vk.devaddr<void(*)(H,U,H,U,U,const H*,U,const U*)>("vkCmdBindDescriptorSets");
        auto draw=vk.devaddr<void(*)(H,U,U,U,U)>("vkCmdDraw");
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
        bool pass_active=false;
        H last_pipeline=nullptr,last_descriptor=nullptr;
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
            last_pipeline=nullptr;last_descriptor=nullptr;
        };
        restart_pass();
        const auto sign10=[](U a)->int {int v=(int)(a&1023u);return (v&512)?v-1024:v;};
        // An EFB copy must occur BETWEEN the draws that produced it and the
        // draws that sample it. Vulkan copy/blit commands are outside passes.
        auto process_copy=[&](const tls_gx_shared::EfbEvent& e){
            if(pass_active){end_pass(res.command);pass_active=false;if(msaa_depth)msaa_depth->resolve(res.command,res);}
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
                        if(selfshadow && e.shadow_plan && !e.thp_protected)
                            xfb_source=selfshadow->record(res.command,res,*e.shadow_plan);
                        capture_xfb(xfb_source,e); // BEFORE GX clear; private overlay never alters EFB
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
                barrier(vk,res.command,res.depth,LAYOUT_DEPTH,LAYOUT_DEPTH_READ_ONLY,
                        ACCESS_DEPTH_WRITE,ACCESS_SHADER_READ,DEPTH_STAGE,FRAGMENT_STAGE,2);
                barrier(vk,res.command,dest->image,dest->has_pixels?LAYOUT_SHADER:LAYOUT_UNDEF,
                        LAYOUT_COLOR,dest->has_pixels?ACCESS_SHADER_READ:0,
                        ACCESS_COLOR,dest->has_pixels?FRAGMENT_STAGE:TOP,COLOR_STAGE);
                efb_converter->copy(res.command,*dest,e,native);
                barrier(vk,res.command,dest->image,LAYOUT_COLOR,LAYOUT_SHADER,
                        ACCESS_COLOR,ACCESS_SHADER_READ,COLOR_STAGE,FRAGMENT_STAGE);
                barrier(vk,res.command,res.depth,LAYOUT_DEPTH_READ_ONLY,LAYOUT_DEPTH,
                        ACCESS_SHADER_READ,ACCESS_DEPTH_WRITE|(native?0x200u:0u),FRAGMENT_STAGE,DEPTH_STAGE,2);
                barrier(vk,res.command,res.output,LAYOUT_SHADER,LAYOUT_TRANSFER_SRC,
                        ACCESS_SHADER_READ,ACCESS_TRANSFER_READ,FRAGMENT_STAGE,TRANSFER_STAGE);
                dest->serial=e.serial;dest->has_pixels=true;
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
            if(ssao){
                if(e.to_xfb)ssao_guard.next_xfb();
                if(e.clear_after && in_bounds)ssao_guard.clear();
            }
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
                    last_pipeline=nullptr;
                    last_descriptor=nullptr;
                }
                ++result.efb_clear_events;
            }
        };
        size_t next_event=0;
        auto run_prior_events=[&](uint32_t vertex_index){
            while(next_event<efb_events.size() && efb_events[next_event].first_vertex<=vertex_index)
                process_copy(efb_events[next_event++]);
        };
        for(size_t range_index=0;range_index<ranges.size();++range_index){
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
            const int offx=sign10(r.bp_scissor_offset)*2;
            const int offy=sign10(r.bp_scissor_offset>>10)*2;
            int x0=int((r.bp_scissor_tl>>12)&2047u)-offx;
            int y0=int(r.bp_scissor_tl&2047u)-offy;
            int x1=int((r.bp_scissor_br>>12)&2047u)-offx+1;
            int y1=int(r.bp_scissor_br&2047u)-offy+1;
            x0=std::clamp(x0,0,tls_graphics::EFB_W)*geometry.scale;y0=std::clamp(y0,0,tls_graphics::EFB_H)*geometry.scale;
            x1=std::clamp(x1,0,tls_graphics::EFB_W)*geometry.scale;y1=std::clamp(y1,0,tls_graphics::EFB_H)*geometry.scale;
            if(x1<=x0 || y1<=y0){++result.empty_scissor_draws;continue;}
            const Rect2 scissor{{x0,tls_vk_gx_projection::efb_rect_y(y0,y1-y0,HEIGHT,native)},
                                {U(x1-x0),U(y1-y0)}};
            set_scissor(res.command,0,1,&scissor);
            if(tev){
                const auto& state=tev_states[range_index];
                tls_vk_gx_projection::NativeViewport v{};
                if(native){
                    if(!state.xf || !tls_vk_gx_projection::native_viewport(state.xf->data(),r.bp_scissor_offset,v)){
                        ++result.invalid_viewport_draws;continue;
                    }
                    const Viewport viewport{v.x*geometry.scale,v.y*geometry.scale,v.width*geometry.scale,v.height*geometry.scale,0.f,1.f};
                    set_viewport(res.command,0,1,&viewport);
                    ++result.native_viewport_draws;
                    if(v.x!=0.f||v.y!=0.f||v.width!=F(tls_graphics::EFB_W)||v.height!=F(tls_graphics::EFB_H))
                        ++result.nonfull_viewport_draws;
                }
                // Count original GX commands, not expanded/split ranges. Keep
                // boundary state across command-buffer capacity submissions.
                if(ssao && r.logical_draw && r.logical_draw!=ssao_last_draw){
                    ssao_last_draw=r.logical_draw;
                    const auto action=ssao_guard.before_draw(r.bp_depth,r.bp_blend,state.xf?state.xf->data():nullptr,r.thp_protected);
                    if(action!=tls_graphics::SsaoSceneGuard::Action::None){
                        end_pass(res.command);pass_active=false;
                        if(action==tls_graphics::SsaoSceneGuard::Action::Snapshot){
                            if(msaa_depth)msaa_depth->resolve(res.command,res);
                            ssao->snapshot(res.command,res);ssao_guard.snapshot_succeeded();restart_pass();
                        }else{
                            ssao->prepare(res.command,ssao_guard.camera);restart_pass();
                            ssao->composite(res.command,ssao_guard.camera);ssao_guard.composite_succeeded();
                            last_pipeline=nullptr;last_descriptor=nullptr;
                        }
                        const Viewport viewport{v.x*geometry.scale,v.y*geometry.scale,v.width*geometry.scale,v.height*geometry.scale,0.f,1.f};
                        set_viewport(res.command,0,1,&viewport);set_scissor(res.command,0,1,&scissor);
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
                        set_viewport(res.command,0,1,&viewport);
                        set_scissor(res.command,0,1,&scissor);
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
                uint32_t dynamic_offsets[3]{};
                DescFailure rejection=DescFailure::None;
                if(!tev->descriptor(state,range_index,bound_versions,gpu_textures,efb_images,
                                    retired_efb_images,set,dynamic_offsets,rejection,bloom_view,bloom_sampler,dof_view,dof_sampler)){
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
                H pipeline=pipeline_for(r,result,state.shader_id);
                if(!pipeline){
                    ++result.tev_gpu_skipped_draws;
                    ++result.tev_pipeline_rejections;
                    continue;
                }
                if(pipeline!=last_pipeline){bind_pipeline(res.command,0,pipeline);last_pipeline=pipeline;}
                bind_set(res.command,0,tev->pipeline_layout,0,1,&set,3,dynamic_offsets);
                if(native && (r.primitive&0xf8u)>=0xa8){
                    struct PrimitivePush { F dimensions[4]; U tex[4]; };
                    static_assert(sizeof(PrimitivePush)==32);
                    constexpr U divisors[8]={0,16,8,4,2,1,1,1};
                    const PrimitivePush params{{v.width,v.height,F(r.bp_linepoint&255u)/6.f,F((r.bp_linepoint>>8)&255u)/6.f},
                        {r.line_tex_mask,r.point_tex_mask,divisors[(r.bp_linepoint>>16)&7u],divisors[(r.bp_linepoint>>19)&7u]}};
                    push_alpha(res.command,tev->pipeline_layout,8u,0u,sizeof(params),&params);
                }
                ++result.tev_gpu_draws;
                if(bloom)bloom_lineage.pending=bloom_producer;
            }else{
                H pipeline=pipeline_for(r,result);
                if(!pipeline)continue;
                if(pipeline!=last_pipeline){bind_pipeline(res.command,0,pipeline);last_pipeline=pipeline;}
                if(set!=last_descriptor){bind_set(res.command,0,res.pipelineLayout,0,1,&set,0,nullptr);last_descriptor=set;}
                AlphaPush alpha{F(r.bp_alpha&255u)/255.f,F((r.bp_alpha>>8)&255u)/255.f,
                                int32_t((r.bp_alpha>>16)&7u),int32_t((r.bp_alpha>>19)&7u),
                                int32_t((r.bp_alpha>>22)&3u)};
                push_alpha(res.command,res.pipelineLayout,16u,0u,(U)sizeof(alpha),&alpha);
                if(alpha.comp0!=7 || alpha.comp1!=7)++result.alpha_tested_draws;
            }
            if(r.bp_depth&1u)++result.depth_tested_draws;
            const bool queried=trace&&trace->begin(res.command,range_index);
            draw(res.command,r.vertex_count,1,r.first_vertex,0);
            if(queried)trace->end(res.command);
        }
        run_prior_events(std::numeric_limits<U>::max());
        if(pass_active){end_pass(res.command);pass_active=false;if(msaa_depth)msaa_depth->resolve(res.command,res);}
        barrier(vk,res.command,res.output,LAYOUT_COLOR,LAYOUT_TRANSFER_SRC,
                ACCESS_COLOR,ACCESS_TRANSFER_READ,COLOR_STAGE,TRANSFER_STAGE);
        if(trace)trace->finish_commands(res.command);
        if(native){
            // Presenter will append its GPU compositor and submit the command
            // buffer with a fence. No map/readback, GL blit or queue idle.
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
        const tls_vk_tev::XFState* previous_xf=nullptr;
        for(const auto& state:tev_states){
            if(state.shader_id==UINT16_MAX)++result.tev_profiles_unknown;
            else ++result.tev_profiles_captured;
            if(!state.bindings.complete())++result.tev_missing_texture_draws;
            if(state.xf.get()!=previous_xf){
                if(state.xf)++result.tev_xf_snapshots;
                previous_xf=state.xf.get();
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
            reinterpret_cast<void*(*)(void*,const char*)>(w.instance_proc()),d.graphics_family(),true,scale,d.max_anisotropy(),reinterpret_cast<void*>(d.pipeline_cache()));
    }catch(...){close();throw;}
}
void NativeGxRenderer::close() noexcept {
    presenter_.retire(); // GPU completion and scheduler resources first
    impl_->raster.reset(); // free all EFB/TEV allocations before destroying device
    presenter_.close();
}
tls_vk_live_raster::Result NativeGxRenderer::frame(
    const std::vector<float>& projected,const std::vector<tls_gx_shared::DrawRange>& ranges,
    const tls_gx_shared::Stream& gx,const std::vector<tls_gx_shared::EfbEvent>& events,
    const std::vector<GVtx>& vertices,const std::vector<tls_vk_tev::DrawState>& states,bool wait){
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
        presenter_.work([&](VkCommandBuffer cmd){
            std::vector<uint8_t> no_readback;
            result=impl_->raster->render(projected,ranges,gx,events,vertices,states,no_readback,
              reinterpret_cast<void*>(cmd),[&](void* image,const tls_gx_shared::EfbEvent& e){
                const auto rect=impl_->raster->geometry.scaled({e.x,e.y,e.w,e.h});
                presenter_.capture_address(cmd,reinterpret_cast<VkImage>(image),e.destination,rect.x,rect.y,rect.w,rect.h);
              },trace.get());
            if(!result.ok || result.tev_gpu_skipped_draws || result.efb_unsupported_copies ||
               result.xfb_invalid_copies || result.unavailable_cpu_texture_versions)
                throw std::runtime_error("native GX unresolved: draws="+std::to_string(result.tev_gpu_skipped_draws)+
                  " unknown="+std::to_string(result.tev_profiles_unknown)+" EFB="+std::to_string(result.efb_unsupported_copies)+
                  " XFB="+std::to_string(result.xfb_invalid_copies)+" texture="+std::to_string(result.unavailable_cpu_texture_versions)+
                  " descriptor_incomplete="+std::to_string(result.tev_descriptor_rejections[2])+
                  " descriptor_absent="+std::to_string(result.tev_descriptor_rejections[4]));
        },wait||bool(trace));
        if(trace)trace->save(ranges,states);
        return result;
    }catch(...){close();throw;}
}
void NativeGxRenderer::present(uint32_t address,uint32_t lines){
    presenter_.present_address(address,lines);
}
void NativeGxRenderer::read_efb(std::vector<uint32_t>& argb,std::vector<uint32_t>& z){
    uint32_t w=0,h=0;
    presenter_.work([&](VkCommandBuffer cmd){impl_->raster->record_read(reinterpret_cast<void*>(cmd),0,false,w,h);},true);
    size_t count=size_t(w)*h;auto raw=impl_->raster->mapped_read(count*8);
    const auto& g=impl_->raster->geometry;
    argb.resize(size_t(tls_graphics::EFB_W)*tls_graphics::EFB_H);z.resize(argb.size());
    for(int y=0;y<tls_graphics::EFB_H;++y)for(int x=0;x<tls_graphics::EFB_W;++x){
      const size_t i=g.guest_sample(x,y,w),d=size_t(y)*tls_graphics::EFB_W+x;
      const auto* c=raw.data()+i*4;
      argb[d]=(uint32_t(c[3])<<24)|(uint32_t(c[0])<<16)|(uint32_t(c[1])<<8)|c[2];
      float depth;std::memcpy(&depth,raw.data()+count*4+i*4,4);
      z[d]=std::isfinite(depth)?uint32_t(std::clamp(depth,0.f,1.f)*16777215.f):0u;
    }
}
void NativeGxRenderer::read_copy(uint32_t addr,int width,int height,std::vector<uint8_t>& rgba){
    if(width<=0||height<=0||width>640||height>528)throw std::runtime_error("invalid CPU EFB copy read size");
    uint32_t w=0,h=0;
    presenter_.work([&](VkCommandBuffer cmd){impl_->raster->record_read(reinterpret_cast<void*>(cmd),addr,true,w,h);},true);
    auto raw=impl_->raster->mapped_read(size_t(w)*h*4);rgba.assign(size_t(width)*height*4,0);
    const auto& g=impl_->raster->geometry;
    for(int y=0;y<height&&uint32_t(y*g.scale)<h;++y)
      for(int x=0;x<width&&uint32_t(x*g.scale)<w;++x)
        std::memcpy(rgba.data()+(size_t(y)*width+x)*4,raw.data()+g.guest_sample(x,y,w)*4,4);
}
} // namespace tls_vk_native

#endif // TLS_NATIVE_VULKAN
