// The Last Story - experimental Vulkan in-process offscreen GX raster, Stage 7.
// The live, XF-projected GX vertex buffer is the input. Rasterization is Vulkan;
// the game is STILL presented by OpenGL. Placeholder texture, not Wii TEV.
// Uses only Vulkan 1.0 dispatch; no Vulkan headers, SDK or runtime downloads.
#include "tls_vk_live_raster.hpp"
#include "tls_vk_spirv.hpp"
#include "tls_vk_alpha_spirv.hpp"
#include "tls_vk_depth_spirv.hpp"
#include "tls_vk_tev_spirv.hpp"

#include "tls_vk_efb_revision_cache.hpp"
#include "tls_vk_xfb_crop.hpp"
#include "tls_vk_pipeline_disk_cache.hpp"
#include "tls_vk_pe_state.hpp"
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
constexpr U WIDTH=640,HEIGHT=528;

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
        if(blackView)dv(vk.dev,blackView,nullptr);
        if(vertex)db(vk.dev,vertex,nullptr);if(texStage)db(vk.dev,texStage,nullptr);
        if(readback)db(vk.dev,readback,nullptr);
        if(blackStage)db(vk.dev,blackStage,nullptr);
        if(texture)di(vk.dev,texture,nullptr);if(output)di(vk.dev,output,nullptr);
        if(depth)di(vk.dev,depth,nullptr);
        if(blackTexture)di(vk.dev,blackTexture,nullptr);
        if(vertexMem)dm(vk.dev,vertexMem,nullptr);if(texStageMem)dm(vk.dev,texStageMem,nullptr);
        if(readbackMem)dm(vk.dev,readbackMem,nullptr);
        if(textureMem)dm(vk.dev,textureMem,nullptr);if(outputMem)dm(vk.dev,outputMem,nullptr);
        if(depthMem)dm(vk.dev,depthMem,nullptr);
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
void make_image(Api& vk,U w,U h,U usage,H& img,H& mem,U levels=1){
    ImageInfo ci{14,nullptr,0,1,FMT_RGBA8,{w,h,1},levels,1,1,0,usage,0,0,nullptr,LAYOUT_UNDEF};
    vk.ok<R(*)(H,const ImageInfo*,const void*,H*)>("vkCreateImage",vk.dev,&ci,nullptr,&img);
    MemReq mr{};vk.devaddr<void(*)(H,H,MemReq*)>("vkGetImageMemoryRequirements")(vk.dev,img,&mr);
    alloc_mem(vk,mr,1,mem); // VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT
    vk.ok<R(*)(H,H,H,Sz)>("vkBindImageMemory",vk.dev,img,mem,0);
}
void make_depth_image(Api& vk,H& img,H& mem){
    ImageInfo ci{14,nullptr,0,1,FMT_D32_SFLOAT,{WIDTH,HEIGHT,1},1,1,1,0,
                 IMG_DEPTH|IMG_TX_DST|IMG_TX_SRC|4u,0,0,nullptr,LAYOUT_UNDEF};
    vk.ok<R(*)(H,const ImageInfo*,const void*,H*)>("vkCreateImage",vk.dev,&ci,nullptr,&img);
    MemReq mr{};vk.devaddr<void(*)(H,H,MemReq*)>("vkGetImageMemoryRequirements")(vk.dev,img,&mr);
    alloc_mem(vk,mr,1,mem);
    vk.ok<R(*)(H,H,H,Sz)>("vkBindImageMemory",vk.dev,img,mem,0);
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

void run_test(Api& vk,U family){
    Res res(vk);
    // Four independent alpha levels in the actual program 008 font/UI texture path.
    const uint8_t tex[]={200,120,40,0, 200,120,40,64, 200,120,40,128, 200,120,40,255};
    const float corners[6][2]={{-1,-1},{1,-1},{1,1},{-1,-1},{1,1},{-1,1}};
    GVtx verts[6]{};
    for(int i=0;i<6;i++){
      auto& v=verts[i];v.pos[0]=corners[i][0];v.pos[1]=corners[i][1];v.pos[2]=0;
      v.tc[0][0]=(v.pos[0]+1)/2;v.tc[0][1]=(v.pos[1]+1)/2;
      std::memset(v.col,255,sizeof v.col);v.mtx[1]=3;
    }
    tls_vk_tev::XFState xf{}; auto f=[&](U n,float x){std::memcpy(&xf[n],&x,4);};
    f(0,1);f(5,1);f(10,1);f(12,1);f(17,1);f(22,1);
    xf[0x100c]=0xffffffff;xf[0x100a]=0xffffffff;
    f(0x1020,1);f(0x1022,1);f(0x101a,320);f(0x101b,224);f(0x101f,8388608);xf[0x1026]=1;
    // Dual texgen post matrix identity.
    f(0x500,1);f(0x505,1);f(0x50a,1);
    tls_vk_tev::PSUniforms psu{};psu.texdim[0][0]=psu.texdim[0][1]=1.f/256;psu.texdim[0][2]=psu.texdim[0][3]=256;
    make_buffer(vk,sizeof verts,0x80,VK_HOST_VISIBLE|VK_HOST_COHERENT,res.vertex,res.vertexMem,verts);
    make_buffer(vk,sizeof tex,1,VK_HOST_VISIBLE|VK_HOST_COHERENT,res.texStage,res.texStageMem,tex);
    H psbuf{},psmem{},xbuf{},xmem{};
    make_buffer(vk,sizeof psu,0x10,VK_HOST_VISIBLE|VK_HOST_COHERENT,psbuf,psmem,&psu);
    make_buffer(vk,sizeof xf,0x10,VK_HOST_VISIBLE|VK_HOST_COHERENT,xbuf,xmem,xf.data());
    make_image(vk,2,2,IMG_TX_DST|4,res.texture,res.textureMem);
    make_image(vk,WIDTH,HEIGHT,IMG_COLOR|IMG_TX_SRC|IMG_TX_DST|4u,res.output,res.outputMem);
    make_buffer(vk,WIDTH*HEIGHT*4,2,VK_HOST_VISIBLE|VK_HOST_COHERENT,res.readback,res.readbackMem);
    res.view=image_view(vk,res.texture);res.outputView=image_view(vk,res.output);
    SamplerInfo si{31,nullptr,0,0,0,0,0,0,0,0.0f,0,1.0f,0,0,0.0f,0.0f,0,0};
    vk.ok<R(*)(H,const SamplerInfo*,const void*,H*)>("vkCreateSampler",vk.dev,&si,nullptr,&res.sampler);
    DescBinding bindings[11]{};for(U i=0;i<8;i++)bindings[i]={i,1,1,16,nullptr};
    bindings[8]={8,6,1,16,nullptr};bindings[9]={9,6,1,1,nullptr};bindings[10]={10,6,1,1,nullptr};
    DescLayoutInfo dli{32,nullptr,0,11,bindings};
    vk.ok<R(*)(H,const DescLayoutInfo*,const void*,H*)>("vkCreateDescriptorSetLayout",vk.dev,&dli,nullptr,&res.setLayout);
    DescPoolSize pool_sizes[2]={{1,8},{6,3}};DescPoolInfo dpi{33,nullptr,0,1,2,pool_sizes};
    vk.ok<R(*)(H,const DescPoolInfo*,const void*,H*)>("vkCreateDescriptorPool",vk.dev,&dpi,nullptr,&res.poolDesc);
    DescAlloc da{34,nullptr,res.poolDesc,1,&res.setLayout};
    vk.ok<R(*)(H,const DescAlloc*,H*)>("vkAllocateDescriptorSets",vk.dev,&da,&res.descSet);
    DescImage di{res.sampler,res.view,LAYOUT_SHADER};
    struct DB{H buffer;Sz offset,range;};DB db[3]={{psbuf,0,512},{xbuf,0,16384},{xbuf,16384,352}};
    DescWrite dw[11]{};for(U i=0;i<8;i++)dw[i]={35,nullptr,res.descSet,i,0,1,1,&di,nullptr,nullptr};
    for(U i=0;i<3;i++)dw[8+i]={35,nullptr,res.descSet,8+i,0,1,6,nullptr,&db[i],nullptr};
    vk.devaddr<void(*)(H,U,const DescWrite*,U,const void*)>("vkUpdateDescriptorSets")(vk.dev,11,dw,0,nullptr);
    PipelineLayoutInfo pli{30,nullptr,0,1,&res.setLayout,0,nullptr};
    vk.ok<R(*)(H,const PipelineLayoutInfo*,const void*,H*)>("vkCreatePipelineLayout",vk.dev,&pli,nullptr,&res.pipelineLayout);
    Attachment attachment{0,FMT_RGBA8,1,1,0,2,0,LAYOUT_COLOR,LAYOUT_COLOR};
    AttachmentRef color{0,LAYOUT_COLOR};
    Subpass sub{0,0,0,nullptr,1,&color,nullptr,nullptr,0,nullptr};
    RenderPassInfo rpi{38,nullptr,0,1,&attachment,1,&sub,0,nullptr};
    vk.ok<R(*)(H,const RenderPassInfo*,const void*,H*)>("vkCreateRenderPass",vk.dev,&rpi,nullptr,&res.pass);
    FrameInfo fi{37,nullptr,0,res.pass,1,&res.outputView,WIDTH,HEIGHT,1};
    vk.ok<R(*)(H,const FrameInfo*,const void*,H*)>("vkCreateFramebuffer",vk.dev,&fi,nullptr,&res.frame);
    const auto p=tls_vk_tev_spirv::programs[8];const auto& words=tls_vk_tev_spirv::words;
    shader(vk,words.data()+p.vo,p.vc*4,res.vs);shader(vk,words.data()+p.fo,p.fc*4,res.fs);
    StageInfo stages[2]={{18,nullptr,0,1,res.vs,"main",nullptr},{18,nullptr,0,16,res.fs,"main",nullptr}};
    VertexBinding vb{0,132,0};VertexAttrib va[13]{};
    for(U i=0;i<13;i++){auto a=tls_vk_tev::GX_VERTEX_ATTRIBUTES[i];va[i]={a.location,0,a.format,a.offset};}
    VertexInput vi{19,nullptr,0,1,&vb,13,va};InputAssembly ia{20,nullptr,0,3,0};
    Viewport vp{0,0,(F)WIDTH,(F)HEIGHT,0,1};Rect2 sc{{0,0},{WIDTH,HEIGHT}};
    ViewportState vps{22,nullptr,0,1,&vp,1,&sc};
    Raster ra{23,nullptr,0,0,0,0,0,0,0,0,0,0,1};
    Multisample ms{24,nullptr,0,1,0,0,nullptr,0,0};
    const auto pe=tls_vk_pe::decode_single_source(0x439,false);
    ColorAttachment ca{pe.blend,pe.src,pe.dst,pe.op,pe.src,pe.dst,pe.op,pe.mask};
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
    BufferImageCopy texReg{0,0,0,{1,0,0,1},{0,0,0},{2,2,1}};
    vk.devaddr<void(*)(H,H,H,U,U,const BufferImageCopy*)>("vkCmdCopyBufferToImage")(
        res.command,res.texStage,res.texture,LAYOUT_TRANSFER_DST,1,&texReg);
    barrier(vk,res.command,res.texture,LAYOUT_TRANSFER_DST,LAYOUT_SHADER,ACCESS_TRANSFER_WRITE,ACCESS_SHADER_READ,TRANSFER_STAGE,FRAGMENT_STAGE);
    barrier(vk,res.command,res.output,LAYOUT_UNDEF,LAYOUT_COLOR,0,ACCESS_COLOR,TOP,COLOR_STAGE);
    ClearColor clear{{10.f/255,20.f/255,30.f/255,1.f}};
    RenderPassBegin rpb{43,nullptr,res.pass,res.frame,{{0,0},{WIDTH,HEIGHT}},1,&clear};
    vk.devaddr<void(*)(H,const RenderPassBegin*,U)>("vkCmdBeginRenderPass")(res.command,&rpb,0);
    vk.devaddr<void(*)(H,U,H)>("vkCmdBindPipeline")(res.command,0,res.pipe);
    const H vbufs[1]={res.vertex};const Sz offs[1]={0};
    vk.devaddr<void(*)(H,U,U,const H*,const Sz*)>("vkCmdBindVertexBuffers")(res.command,0,1,vbufs,offs);
    vk.devaddr<void(*)(H,U,H,U,U,const H*,U,const U*)>("vkCmdBindDescriptorSets")(
        res.command,0,res.pipelineLayout,0,1,&res.descSet,0,nullptr);
    vk.devaddr<void(*)(H,U,U,U,U)>("vkCmdDraw")(res.command,6,1,0,0);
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
    std::vector<int> observed;for(U y:{132u,396u})for(U x:{160u,480u}){
      auto px=b+(y*WIDTH+x)*4;printf("(%u,%u): %u %u %u %u\n",x,y,px[0],px[1],px[2],px[3]);observed.push_back(px[0]);
      const int i=(y==396u?2:0)+(x==480u?1:0);const int expected_rgb[4][3]={{10,20,30},{60,50,40},{110,80,50},{210,140,70}};
      for(int c=0;c<3;c++)if(std::abs(int(px[c])-expected_rgb[i][c])>1)throw std::runtime_error("RGB pixel mismatch");
      if(px[3]!=255)throw std::runtime_error("alpha preservation failed");
    }
    std::sort(observed.begin(),observed.end());const int expected[4]={10,60,110,210};for(int i=0;i<4;i++)if(std::abs(observed[i]-expected[i])>1)throw std::runtime_error("program 008 blend pixel mismatch");
    vk.devaddr<void(*)(H,H)>("vkUnmapMemory")(vk.dev,res.readbackMem);
    vk.devaddr<void(*)(H,H,const void*)>("vkDestroyBuffer")(vk.dev,psbuf,nullptr);vk.devaddr<void(*)(H,H,const void*)>("vkDestroyBuffer")(vk.dev,xbuf,nullptr);
    vk.devaddr<void(*)(H,H,const void*)>("vkFreeMemory")(vk.dev,psmem,nullptr);vk.devaddr<void(*)(H,H,const void*)>("vkFreeMemory")(vk.dev,xmem,nullptr);
    puts("PASS: real Vulkan program 008, recorded BP 0x439, transparent through opaque pixels match expected additive blend and preserve alpha");
}
}}
#include <dlfcn.h>
int main(){using namespace tls_vk_live_raster;
 auto lib=dlopen("libvulkan.so.1",RTLD_NOW);if(!lib)return 2;
 auto get=(void*(*)(H,const char*))dlsym(lib,"vkGetInstanceProcAddr");
 struct IC{U s;const void* next;U flags;const void* app;U layerCount;const char** layers;U extCount;const char** exts;};IC ic{1,nullptr,0,nullptr,0,nullptr,0,nullptr};
 H inst{};if(((R(*)(const IC*,const void*,H*))get(nullptr,"vkCreateInstance"))(&ic,nullptr,&inst))return 3;
 Api vk{inst,nullptr,nullptr,nullptr,get};U n=1; if(vk.addr<R(*)(H,U*,H*)>("vkEnumeratePhysicalDevices")(inst,&n,&vk.physical)!=0||n!=1)return 4;
 struct Q{U s;const void* next;U flags,family,count;const float* priorities;};float priority=1;Q q{2,nullptr,0,0,1,&priority};
 struct D{U s;const void* next;U flags,count;const Q* queues;U layerCount;const char** layers;U extCount;const char** exts;const void* features;};D d{3,nullptr,0,1,&q,0,nullptr,0,nullptr,nullptr};
 if(vk.addr<R(*)(H,const D*,const void*,H*)>("vkCreateDevice")(vk.physical,&d,nullptr,&vk.dev))return 5;
 vk.devaddr<void(*)(H,U,U,H*)>("vkGetDeviceQueue")(vk.dev,0,0,&vk.queue);
 try{
    run_test(vk,0);
    namespace cache=tls_vk_pipeline_cache;
    // Vulkan physical device properties fixed prefix, oversized aligned buffer for the full ABI.
    alignas(16) std::array<uint8_t,4096> properties{};
    vk.addr<void(*)(H,void*)>("vkGetPhysicalDeviceProperties")(vk.physical,properties.data());
    cache::Identity identity{cache::le(properties.data()+8),cache::le(properties.data()+12),cache::le(properties.data()+4),{}};
    std::memcpy(identity.uuid.data(),properties.data()+276,16);
    struct CacheInfo{U s;const void* next;U flags;size_t bytes;const void* data;};
    auto create=[&](size_t size,const void* data,H* out){CacheInfo info{17,nullptr,0,size,data};return vk.devaddr<R(*)(H,const CacheInfo*,const void*,H*)>("vkCreatePipelineCache")(vk.dev,&info,nullptr,out)==0;};
    auto destroy=[&]{vk.devaddr<void(*)(H,H,const void*)>("vkDestroyPipelineCache")(vk.dev,vk.pipeline_cache,nullptr);vk.pipeline_cache=nullptr;};
    vk.pipeline_cache=cache::create<H>({},create);if(!vk.pipeline_cache)throw std::runtime_error("empty cache creation failed");
    run_test(vk,0);
    auto bytes=cache::retrieve(identity,[&](size_t* n,void* p){return vk.devaddr<R(*)(H,H,size_t*,void*)>("vkGetPipelineCacheData")(vk.dev,vk.pipeline_cache,n,p)==0;});
    if(bytes.empty())throw std::runtime_error("driver cache retrieval failed");
    destroy();
    auto dir=cache::fs::temp_directory_path()/("tls-pipeline-pixels-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    auto path=cache::path(dir,identity);if(!cache::save(path,identity,bytes))throw std::runtime_error("driver cache save failed");
    auto restored=cache::load(path,identity);if(restored!=bytes)throw std::runtime_error("cache disk reload failed");
    bool driver_accepted=false;
    vk.pipeline_cache=cache::create<H>(restored,[&](size_t n,const void* data,H* out){auto ok=create(n,data,out);if(n&&ok)driver_accepted=true;return ok;});
    if(!vk.pipeline_cache||!driver_accepted)throw std::runtime_error("driver did not accept reloaded cache");
    run_test(vk,0);destroy();cache::fs::remove_all(dir);
    printf("PASS: real Vulkan pipeline cache round trip (%zu bytes); uncached, cold-cache and restored-cache pixels match\n",bytes.size());
 }catch(const std::exception& e){fprintf(stderr,"FAIL: %s\n",e.what());return 1;}
 vk.devaddr<void(*)(H,const void*)>("vkDestroyDevice")(vk.dev,nullptr);vk.addr<void(*)(H,const void*)>("vkDestroyInstance")(inst,nullptr);return 0;}
