// Exercise actual TEVGpu layout and descriptor construction against a
// checking mock dispatch. No SPIR-V execution or graphics hardware.
#include "tls_vk_live_raster.cpp"
#include <cassert>
using namespace tls_vk_live_raster;
static uintptr_t next_handle=100;
static H make_handle(){return reinterpret_cast<H>(++next_handle);}
static std::unordered_map<H,U> stage_flags,descriptor_mode;
static std::unordered_map<H,H> pipeline_sets;
static bool fail_pipeline=false;
static R create_buffer(H,const BufferInfo*,const void*,H* h){*h=make_handle();return 0;}
static void mem_req(H,H,MemReq* r){*r={4096,256,1,0};}
static void mem_props(H,MemProps* p){p->typeCount=1;p->types[0]={7,0};}
static R allocate_mem(H,const MemAlloc*,const void*,H* h){*h=make_handle();return 0;}
static R bind_mem(H,H,H,Sz){return 0;}
static R layout(H,const DescLayoutInfo* info,const void*,H* h){
 assert(info->count==11);
 for(U i=0;i<11;++i){auto b=info->bindings[i];assert(b.binding==i&&b.count==1);assert(b.type==(i<8?1u:8u));if(i!=8)assert(b.stages==(i<8?16u:1u));}
 *h=make_handle();stage_flags[*h]=info->bindings[8].stages;return 0;
}
static R pipe_layout(H,const PipelineLayoutInfo* info,const void*,H* h){
 assert(info->count==1&&info->pushCount==1);auto p=static_cast<const PushRange*>(info->pushRanges);assert(p->stage==8&&p->size==32&&p->offset==0);
 if(fail_pipeline)return -1;
 *h=make_handle();pipeline_sets[*h]=*info->layouts;return 0;
}
static R create_pool(H,const DescPoolInfo*,const void*,H* h){*h=make_handle();return 0;}
static R alloc_sets(H,const DescAlloc* info,H* h){for(U i=0;i<info->count;++i){h[i]=make_handle();descriptor_mode[h[i]]=stage_flags.at(info->layouts[i]);}return 0;}
static void update(H,U n,const DescWrite* w,U,const void*){
 assert(n==11);assert(w[8].binding==8&&w[8].type==8);
 auto range=static_cast<const DescBufferInfo*>(w[8].buffers)->range;
 assert(range==(descriptor_mode.at(w[8].set)==17?800u:512u));
}
static void destroy(H,H,const void*){}
static R idle(H){return 0;}
static void* dev(H,const char* n){
#define M(name,f) if(!std::strcmp(n,name))return reinterpret_cast<void*>(f)
 M("vkCreateBuffer",create_buffer);M("vkGetBufferMemoryRequirements",mem_req);M("vkAllocateMemory",allocate_mem);M("vkBindBufferMemory",bind_mem);M("vkCreateDescriptorSetLayout",layout);M("vkCreatePipelineLayout",pipe_layout);M("vkCreateDescriptorPool",create_pool);M("vkAllocateDescriptorSets",alloc_sets);M("vkUpdateDescriptorSets",update);M("vkDeviceWaitIdle",idle);
 if(!std::strncmp(n,"vkDestroy",9)||!std::strcmp(n,"vkFreeMemory"))return reinterpret_cast<void*>(destroy);
 return nullptr;
#undef M
}
static void* inst(H,const char* n){if(!std::strcmp(n,"vkGetDeviceProcAddr"))return reinterpret_cast<void*>(dev);if(!std::strcmp(n,"vkGetPhysicalDeviceMemoryProperties"))return reinterpret_cast<void*>(mem_props);return nullptr;}
int main(){
 Api a{make_handle(),make_handle(),make_handle(),{},inst};
 Res res(a);res.view=make_handle();res.sampler=make_handle();
 TEVGpu gpu(a,res,true);gpu.initialize();
 assert(stage_flags.at(gpu.layout)==16&&pipeline_sets.at(gpu.pipeline_layout)==gpu.layout);
 assert(!gpu.hybrid_layout&&!gpu.hybrid_pipeline_layout);
 if(tls_vk_hybrid::requested()){
  if(std::getenv("FAIL_GENERIC_LAYOUT")){fail_pipeline=true;try{gpu.initialize_hybrid_layout();assert(false);}catch(const std::runtime_error&){}assert(!gpu.hybrid_pipeline_layout&&stage_flags.at(gpu.layout)==16);gpu.discard_hybrid_layout();assert(!gpu.hybrid_layout);}
  else{gpu.initialize_hybrid_layout();assert(stage_flags.at(gpu.hybrid_layout)==17&&pipeline_sets.at(gpu.hybrid_pipeline_layout)==gpu.hybrid_layout&&gpu.hybrid_pipeline_layout!=gpu.pipeline_layout);}
 }
 gpu.draw_xf_offsets={0,16896,33792};gpu.draw_ps_offsets={0,gpu.ps_stride(),2*gpu.ps_stride()};
 tls_vk_tev::DrawState draw{};draw.shader_id=0;
 const std::unordered_map<uint64_t,U> versions;const std::vector<GpuTexture> textures;
 const std::unordered_map<U,EfbTexture> efb;const std::vector<EfbTexture> retired;
 auto desc=[&](unsigned i,bool generic){H h{};U offsets[3]{};DescFailure reason{};bool ok=gpu.descriptor(draw,i,versions,textures,efb,retired,h,offsets,reason,nullptr,nullptr,nullptr,nullptr,generic);
  if(generic&&!gpu.hybrid_pipeline_layout){assert(!ok&&reason==DescFailure::InvalidState);return H{};}assert(ok&&offsets[0]==i*gpu.ps_stride());return h;};
 H exact=desc(0,false),gen=desc(1,true);assert(exact&&descriptor_mode.at(exact)==16);
 if(gpu.hybrid_pipeline_layout){assert(gen&&gen!=exact&&descriptor_mode.at(gen)==17&&desc(2,true)==gen);}
 else assert(!gen);
 assert(desc(2,false)==exact);
 puts("PASS: unchanged exact stage flags and 512-byte descriptor range; generic distinct layout/key, 800-byte range and exact fallback on failed layout");
}
