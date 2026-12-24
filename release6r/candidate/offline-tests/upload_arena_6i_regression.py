"""Actual upload arena, texture creation/recycling and mip transfer bodies.
Mock driver validates data, offsets, handles and old/new layouts. No GPU."""
from pathlib import Path
import re,subprocess,tempfile
rt=Path(__file__).resolve().parents[1]/'source/wiikit/runtime'
s=(rt/'tls_vk_live_raster.cpp').read_text()
def part(a,b):
 return s[s.index(a):s.index(b,s.index(a))]
raster=s.replace('#include "tls_vk_native_gx_renderer.hpp"','')
raster=raster[:raster.index('#ifdef TLS_NATIVE_VULKAN\nnamespace tls_vk_native {\nstruct NativeGxRenderer::Impl')]
names=set()
for f in rt.iterdir():
 if f.suffix in ['.cpp','.inc','.hpp'] and f.stat().st_size<1000000:
  names.update(re.findall(r'tls_vk_efb_copy_spirv::(\w+)',f.read_text(errors='ignore')))
fixture=r'''
#include "raster.cpp"
#include <cassert>
#include <map>
using namespace tls_vk_live_raster;
struct Buffer{Sz size;H mem=nullptr;};
struct Image{U w,h,levels;H mem=nullptr;U layout=0;Sz offset=0,req_size=0,req_align=4;};
static uintptr_t next=16;
static std::map<H,Buffer> buffers;
static std::map<H,Image> images;
static std::map<H,std::vector<uint8_t>> memories;
static std::map<H,H> views;
static std::unordered_set<H> mapped;
static unsigned buffer_creates=0,image_creates=0,copies=0;
static const std::vector<uint8_t>* expected=nullptr;
static bool fail_map=false,fail_cached=false,fail_page=false,fail_bind=false,fail_view=false,require_dedicated=false,prefer_dedicated=false;
static unsigned page_calls=0,dedicated_calls=0;
static U req_type_bits=1;
static std::map<H,U> memory_types;
static std::map<H,H> dedicated_images;
static H handle(){return reinterpret_cast<H>(next++);}
static R create_buffer(H,const BufferInfo* i,const void*,H* b){*b=handle();buffers.emplace(*b,Buffer{i->size});++buffer_creates;return 0;}
static R create_image(H,const ImageInfo* i,const void*,H* h){*h=handle();images.emplace(*h,Image{i->extent.w,i->extent.h,i->mips});++image_creates;return 0;}
static void buffer_req(H,H b,MemReq* req){*req={buffers.at(b).size,4,3,0};}
static void image_req(H,H h,MemReq* req){auto i=images.at(h);*req={tls_vk_mip::layout(i.w,i.h,i.levels).bytes,4,3,0};}
static void image_req2(H,const ImageReq2Info* i,MemReq2* out){
 assert(i->s==1000146001&&out->s==1000146003);
 auto& x=images.at(i->image);x.req_size=(tls_vk_mip::layout(x.w,x.h,x.levels).bytes+255)&~255ull;x.req_align=256;
 auto* d=static_cast<DedicatedReq*>(out->next);assert(d&&d->s==1000127000);
 d->requires_dedicated=require_dedicated;d->prefers=prefer_dedicated;
 out->requirements={x.req_size,256,req_type_bits,0};
}
static void memory_props(H,MemProps* p){*p={};p->typeCount=2;p->types[0].flags=7;p->types[1].flags=15;}
static R alloc(H,const MemAlloc* a,const void*,H* m){
 if(fail_cached&&a->type==1)return -2;
 if(!a->next&&a->size==4ull*1024*1024){++page_calls;if(fail_page)return -2;}
 *m=handle();memories.emplace(*m,std::vector<uint8_t>(a->size,0xff));memory_types[*m]=a->type;
 if(a->next){const auto* d=static_cast<const DedicatedAlloc*>(a->next);assert(d->s==1000127001&&d->image&&!d->buffer);
 dedicated_images[*m]=d->image;++dedicated_calls;}
 return 0;
}
static R bind_buffer(H,H b,H m,Sz o){assert(!o);buffers.at(b).mem=m;return 0;}
static R bind_image(H,H i,H m,Sz o){
 if(fail_bind)return -2;
 auto& x=images.at(i);const Sz bytes=x.req_size?x.req_size:tls_vk_mip::layout(x.w,x.h,x.levels).bytes;
 assert(o%x.req_align==0&&o+bytes<=memories.at(m).size());
 if(x.req_size)assert(req_type_bits&(1u<<memory_types.at(m)));
 if(dedicated_images.count(m))assert(dedicated_images.at(m)==i&&!o);
 if(require_dedicated||prefer_dedicated)assert(dedicated_images.count(m));
 for(const auto& [h,v]:images)if(h!=i&&v.mem==m){
  const Sz vb=v.req_size?v.req_size:tls_vk_mip::layout(v.w,v.h,v.levels).bytes;
  assert(o+bytes<=v.offset||v.offset+vb<=o);
 }
 x.mem=m;x.offset=o;return 0;
}
static R map_mem(H,H m,Sz off,Sz len,U,void** p){if(fail_map)return -3;assert(!mapped.count(m)&&off+len<=memories.at(m).size());mapped.insert(m);*p=memories.at(m).data()+off;return 0;}
static void unmap(H,H m){assert(mapped.erase(m)==1);}
static R create_view(H,const ImageViewInfo* i,const void*,H* p){if(fail_view)return -2;*p=handle();views.emplace(*p,i->image);return 0;}
static void db(H,H b,const void*){assert(buffers.erase(b)==1);}
static void di(H,H i,const void*){assert(images.erase(i)==1);}
static void dv(H,H v,const void*){assert(views.erase(v)==1);}
static void dm(H,H m,const void*){
 for(const auto& [h,i]:images)assert(i.mem!=m);for(const auto& [h,b]:buffers)assert(b.mem!=m);
 assert(!mapped.count(m)&&memories.erase(m)==1);memory_types.erase(m);dedicated_images.erase(m);
}
static void cmd_barrier(H,U,U,U,U,const void*,U,const void*,U n,const ImageBarrier* b){
 assert(n==1);auto& i=images.at(b->image);assert(i.layout==b->oldLayout);i.layout=b->newLayout;
}
static void cmd_copy(H,H buffer,H image,U layout,U count,const BufferImageCopy* r){
 ++copies;auto& i=images.at(image);assert(layout==LAYOUT_TRANSFER_DST&&i.layout==layout&&count==i.levels);
 auto chain=tls_vk_mip::layout(i.w,i.h,i.levels);auto& bytes=memories.at(buffers.at(buffer).mem);
 assert(expected&&expected->size()==chain.bytes);const auto base=r[0].offset;
 assert(base%4==0);
 for(U j=0;j<count;++j){auto& l=chain.levels[j];assert(r[j].offset==base+l.offset&&r[j].sub.mip==j&&r[j].extent.w==l.width&&r[j].extent.h==l.height);
  size_t size=size_t(l.width)*l.height*4;assert(r[j].offset+size<=bytes.size());assert(!std::memcmp(bytes.data()+r[j].offset,expected->data()+l.offset,size));}
}
static R idle(H){return 0;}
static void dummy(H,H,const void*){}
static void update(H,U,const DescWrite*,U,const void*){assert(false);}
static void* device(H,const char* n){
#define M(s,f) if(!std::strcmp(n,s))return reinterpret_cast<void*>(f)
 M("vkCreateBuffer",create_buffer);M("vkCreateImage",create_image);M("vkGetBufferMemoryRequirements",buffer_req);M("vkGetImageMemoryRequirements",image_req);M("vkGetImageMemoryRequirements2KHR",image_req2);
 M("vkAllocateMemory",alloc);M("vkBindBufferMemory",bind_buffer);M("vkBindImageMemory",bind_image);M("vkMapMemory",map_mem);M("vkUnmapMemory",unmap);
 M("vkCreateImageView",create_view);M("vkDestroyBuffer",db);M("vkDestroyImage",di);M("vkDestroyImageView",dv);M("vkFreeMemory",dm);
 M("vkCmdPipelineBarrier",cmd_barrier);M("vkCmdCopyBufferToImage",cmd_copy);M("vkUpdateDescriptorSets",update);M("vkDeviceWaitIdle",idle);
 if(!std::strncmp(n,"vkDestroy",9))return reinterpret_cast<void*>(dummy);
 return nullptr;
#undef M
}
static void* instance(H,const char* n){if(!std::strcmp(n,"vkGetDeviceProcAddr"))return reinterpret_cast<void*>(device);if(!std::strcmp(n,"vkGetPhysicalDeviceMemoryProperties"))return reinterpret_cast<void*>(memory_props);return nullptr;}
struct Test {
 Api vk{handle(),handle(),handle(),handle(),instance};
 struct {H command=handle(),sampler=nullptr;} res;
 bool native_recording=true;
 U gx_slot=0;uint64_t gx_completed=0;
 static constexpr Sz NATIVE_TEXTURE_BUDGET=768ull<<20;
 Sz texture_allocated_bytes=0;unsigned live_texture_uploads=0;
 Sz native_efb_budget=32ull*1024*1024,efb_allocated_bytes=0;
''' + part('    struct UploadBlock {','    struct RetiredBatch {') + part('    // Dedicated page allocator','    std::array<H,MAX_TEX_SLOTS') + part('    void release_texture_staging(', '    void destroy_efb_resources(') + part('    void upload_texture(', '    void record_read(') + (rt/'tls_vk_efb_memory_6n.inc').read_text() + part('    void destroy_efb_resources(', '    void prewarm_efb_targets(') + r'''
void enter(U slot,uint64_t serial,uint64_t completed){
 upload_slots.begin(slot,serial,completed);gx_slot=slot;gx_completed=completed;
 for(auto& b:upload_blocks[slot])b.cursor=0;
}
Test(){spare_textures.reserve(MAX_SPARE_TEXTURES);}
 void enable_pages(){
  texture_requirements2=texture_pages_enabled=true;memory_props(vk.physical,&texture_mem_props);
  texture_page_size=4ull*1024*1024;texture_page_cap=8ull*1024*1024;
 }
 ~Test(){assert(!efb_allocated_bytes&&!efb_page_live);trim_efb_pages(true);clear_texture_spares();trim_texture_pages(true);for(auto& slot:upload_blocks)for(auto& block:slot)destroy_upload_block(block);}
};
static tls_gx_shared::Texture tex(U id,U w,U h,U levels=1){
 tls_gx_shared::Texture t;t.id=id;t.revision=id;t.width=w;t.height=h;t.levels=levels;
 auto size=tls_vk_mip::layout(w,h,levels).bytes;t.rgba.resize(size);for(size_t j=0;j<size;++j)t.rgba[j]=uint8_t(j+id);return t;
}
int main(){
 {Test t;H mem=nullptr;MemReq req{4096,4,3,0};
 assert(alloc_mem(t.vk,req,VK_HOST_VISIBLE|VK_HOST_COHERENT,mem,8)==1);dm(t.vk.dev,mem,nullptr);
 fail_cached=true;mem=nullptr;assert(alloc_mem(t.vk,req,VK_HOST_VISIBLE|VK_HOST_COHERENT,mem,8)==0);dm(t.vk.dev,mem,nullptr);fail_cached=false;
 req.bits=1;mem=nullptr;assert(alloc_mem(t.vk,req,VK_HOST_VISIBLE|VK_HOST_COHERENT,mem,8)==0);dm(t.vk.dev,mem,nullptr);}
 {Test t;t.upload_block_bytes=768*1024;t.enter(0,1,0);
 std::vector<GpuTexture> slots(101);
 for(unsigned j=0;j<100;++j){auto src=tex(j+1,64,64,3);expected=&src.rgba;t.upload_texture(slots[j],src,nullptr);slots[j].last_frame=1;}
 // 100 transfers can occupy more than one chunk but never create 100 staging buffers.
 assert(t.arena_uploads==100&&t.arena_fallbacks==0&&t.arena_blocks<=5&&buffer_creates==t.arena_blocks&&image_creates==100);
 auto old=slots[0].image;auto old_view=slots[0].view;auto oldmem=slots[0].memory;auto old_bytes=t.texture_allocated_bytes;
 t.enter(1,2,0);auto src=tex(200,64,64,3);expected=&src.rgba;t.upload_texture(slots[100],src,nullptr);slots[100].last_frame=2;
 assert(slots[100].image!=old);assert(t.upload_blocks[1][0].buffer!=t.upload_blocks[0][0].buffer);
 try{t.enter(0,3,0);assert(false);}catch(const std::logic_error&){}
 t.enter(0,3,1);auto before=image_creates;src=tex(300,64,64,3);expected=&src.rgba;t.upload_texture(slots[0],src,nullptr);slots[0].last_frame=3;
 assert(slots[0].image==old&&slots[0].view==old_view&&slots[0].memory==oldmem&&image_creates==before&&t.recycled_texture_images==1);
 assert(t.texture_allocated_bytes==old_bytes+src.rgba.size());
 // Oversized upload retains exact legacy fallback; its staging is owned,
 // not accidentally freed when resetting a shared arena.
 auto big=tex(400,512,512,1);GpuTexture oversized;expected=&big.rgba;t.upload_texture(oversized,big,nullptr);
 assert(t.arena_fallbacks==1&&oversized.staging&&oversized.staging_memory);
 t.release(oversized);
 for(auto& x:slots)t.release(x);
 assert(t.texture_allocated_bytes==0);
 }
 assert(images.empty()&&views.empty()&&buffers.empty()&&memories.empty()&&mapped.empty()&&copies==103);
 {Test t;fail_map=true;t.upload_block_bytes=4096;assert(!t.init_upload_block(t.upload_blocks[0][0]));fail_map=false;
 assert(buffers.empty()&&memories.empty()&&mapped.empty());}
 {
 Test t;t.enable_pages();t.upload_block_bytes=768*1024;t.enter(0,1,0);
 std::vector<GpuTexture> a(48);const unsigned start=page_calls;
 auto s=tex(1000,64,64,3);
 for(size_t i=0;i<a.size();++i){s.id=s.revision=1000+i;expected=&s.rgba;t.upload_texture(a[i],s,nullptr);a[i].last_frame=1;}
 assert(t.texture_page_allocs==1&&page_calls==start+1&&t.texture_suballocs==48);
 assert(t.texture_physical_bytes()==t.texture_page_committed);
 assert(!t.park_texture(a[0])); // still referenced by unretired GX work
 try{t.upload_texture(a[0],s,nullptr);assert(false);}catch(const std::logic_error&){}
 t.enter(1,2,1);
 auto saved_image=a[0].image;auto saved_view=a[0].view;auto saved_mem=a[0].memory;auto offset=a[0].memory_offset;
 assert(t.park_texture(a[0])&&!a[0].id&&t.spare_textures.size()==1);
 GpuTexture next;auto new_src=tex(2000,64,64,3);expected=&new_src.rgba;
 t.upload_texture(next,new_src,nullptr);
 assert(next.image==saved_image&&next.view==saved_view&&next.memory==saved_mem&&next.memory_offset==offset&&t.spare_hits==1);
 next.last_frame=2;assert(!t.park_texture(next));
 // A required or preferred dedicated image never aliases a page and gets the dedicated pNext.
 require_dedicated=true;GpuTexture dedicated;t.create_decoded_image(dedicated,128,128,1);
 assert(dedicated.memory_page==UINT32_MAX&&dedicated_images.at(dedicated.memory)==dedicated.image);require_dedicated=false;t.release(dedicated);
 prefer_dedicated=true;t.create_decoded_image(dedicated,128,128,1);
 assert(dedicated.memory_page==UINT32_MAX&&dedicated_images.count(dedicated.memory));prefer_dedicated=false;t.release(dedicated);
 auto logical=t.texture_allocated_bytes,live=t.texture_page_live;
 fail_bind=true;try{t.create_decoded_image(dedicated,64,64,1);assert(false);}catch(const std::runtime_error&){}fail_bind=false;
 assert(!dedicated.image&&t.texture_allocated_bytes==logical&&t.texture_page_live==live);
 fail_view=true;try{t.create_decoded_image(dedicated,64,64,1);assert(false);}catch(const std::runtime_error&){}fail_view=false;
 assert(!dedicated.image&&t.texture_allocated_bytes==logical&&t.texture_page_live==live);
 for(auto& x:a)t.release(x);t.release(next);assert(!t.texture_allocated_bytes&&!t.texture_page_live);
 t.trim_texture_pages(true);assert(!t.texture_page_committed);
 // Driver page failure falls back to a dedicated image, never an unbound image.
 fail_page=true;t.create_decoded_image(dedicated,64,64,1);fail_page=false;
 assert(dedicated.memory_page==UINT32_MAX&&t.texture_pool_fallbacks>=1);t.release(dedicated);
 // All 64 recorded shapes are prepared before drawing, subject to actual byte budget.
 t.texture_page_cap=64ull*1024*1024;t.prewarm_limit=32ull*1024*1024;t.spare_limit=48ull*1024*1024;
 t.prewarm_decoded_textures();assert(t.prewarmed_textures==64&&t.spare_bytes<=t.prewarm_limit);
 auto n=image_creates;GpuTexture pre;auto sample=tex(3000,256,256,3);expected=&sample.rgba;
 t.upload_texture(pre,sample,nullptr);assert(image_creates==n&&pre.shader_layout&&t.spare_hits==2);
 t.release(pre);t.clear_texture_spares();t.trim_texture_pages(true);
 assert(!t.texture_allocated_bytes&&!t.texture_page_live&&!t.texture_page_committed);
 }
 {
 Test t;t.enable_pages();t.upload_block_bytes=768*1024;t.enter(0,1,0);
 auto s=tex(4000,64,64,1);expected=&s.rgba;std::array<GpuTexture,3> a;
 for(size_t i=0;i<a.size();++i){s.id=s.revision=4000+i;t.upload_texture(a[i],s,nullptr);a[i].last_frame=1;}
 t.spare_limit=2*a[0].allocation_bytes;t.enter(1,2,1);
 assert(t.park_texture(a[0])&&t.park_texture(a[1])&&t.park_texture(a[2]));
 assert(t.spare_textures.size()==2&&t.spare_evicted==1&&t.spare_bytes<=t.spare_limit);
 t.clear_texture_spares();t.trim_texture_pages(true);assert(!t.texture_physical_bytes());
 // Capped page cache can still allocate a standalone image without expanding
 // the block commitment, and can trim fully empty pages.
 t.texture_page_cap=0;GpuTexture q;t.create_decoded_image(q,64,64,1);
 assert(q.memory_page==UINT32_MAX&&t.texture_page_committed==0);t.release(q);
 }
 assert(images.empty()&&views.empty()&&buffers.empty()&&memories.empty()&&mapped.empty());
 // Actual EFB 6N allocation and destruction bodies, independent of decoded pages.
 {Test t;t.enable_pages();t.efb_pages_enabled=true;t.efb_page_size=4ull*1024*1024;t.efb_page_cap=12ull*1024*1024;
  assert(t.efb_physical_bytes()==0);
  std::array<EfbTexture,4> a{};
  for(auto& x:a){x.w=512;x.h=256;t.create_efb_image(x,UINT64_MAX);}
  assert(t.efb_page_allocs==1&&t.efb_page_suballocs==4&&t.efb_physical_bytes()==4ull*1024*1024);
  assert(a[0].memory==a[3].memory&&a[0].memory_offset!=a[3].memory_offset);
  const auto old=a[1].memory_offset;
  t.destroy_efb_resources(a[1]);a[1].w=512;a[1].h=256;t.create_efb_image(a[1],UINT64_MAX);
  assert(a[1].memory_offset==old);
  t.reserve_efb_headroom();assert(t.efb_page_allocs==2&&t.efb_page_committed==8ull*1024*1024);
  EfbTexture big{};big.w=1024;big.h=1024;t.create_efb_image(big,UINT64_MAX);
  assert(t.efb_page_allocs==2&&big.memory!=a[0].memory&&big.memory_page!=UINT32_MAX);
  EfbTexture other{};other.w=256;other.h=256;req_type_bits=2;t.create_efb_image(other,UINT64_MAX);
  assert(t.efb_page_allocs==3&&memory_types.at(other.memory)==1&&other.memory!=a[0].memory);
  req_type_bits=1;
  EfbTexture dedicated{};dedicated.w=64;dedicated.h=64;require_dedicated=true;t.create_efb_image(dedicated,UINT64_MAX);
  assert(dedicated.memory_page==UINT32_MAX&&dedicated_images.at(dedicated.memory)==dedicated.image);
  require_dedicated=false;t.destroy_efb_resources(dedicated);
  dedicated.w=64;dedicated.h=64;prefer_dedicated=true;t.create_efb_image(dedicated,UINT64_MAX);
  assert(dedicated.memory_page==UINT32_MAX);prefer_dedicated=false;t.destroy_efb_resources(dedicated);
  const auto live=t.efb_page_live,allocated=t.efb_allocated_bytes;
  EfbTexture failed{};failed.w=64;failed.h=64;fail_bind=true;
  try{t.create_efb_image(failed,UINT64_MAX);assert(false);}catch(const std::runtime_error&){}
  fail_bind=false;t.destroy_efb_resources(failed);assert(t.efb_page_live==live&&t.efb_allocated_bytes==allocated);
  failed.w=64;failed.h=64;try{t.create_efb_image(failed,1);assert(false);}catch(const std::runtime_error&){}
  t.destroy_efb_resources(failed);assert(t.efb_page_live==live);
  t.destroy_efb_resources(big);t.destroy_efb_resources(other);
  for(auto& x:a)t.destroy_efb_resources(x);
  assert(!t.efb_allocated_bytes&&!t.efb_page_live);
  t.trim_efb_pages(true);assert(!t.efb_physical_bytes());
  // Capped / failed page allocation falls back to dedicated memory. A hard
  // logical/physical cap or allocation failure must not leak a live image.
  t.efb_page_cap=0;EfbTexture fallback{};fallback.w=64;fallback.h=64;
  t.create_efb_image(fallback,UINT64_MAX);assert(fallback.memory_page==UINT32_MAX&&t.efb_page_fallbacks==1);
  t.destroy_efb_resources(fallback);
  t.efb_page_cap=4ull*1024*1024;fail_page=true;fallback.w=64;fallback.h=64;
  t.create_efb_image(fallback,UINT64_MAX);assert(fallback.memory_page==UINT32_MAX&&t.efb_page_fallbacks==2);fail_page=false;
  t.destroy_efb_resources(fallback);
  t.native_efb_budget=1;fallback.w=64;fallback.h=64;
  try{t.create_efb_image(fallback,UINT64_MAX);assert(false);}catch(const std::runtime_error&){}
  t.destroy_efb_resources(fallback);assert(!t.efb_physical_bytes());
 }
 assert(images.empty()&&views.empty()&&buffers.empty()&&memories.empty()&&mapped.empty());
 puts("PASS 6N actual EFB requirements, distinct aligned non-overlapping pages, extra reserve, memory-type isolation, dedicated flags, page cap/failure fallback, budget and bind failure cleanup");
 puts("PASS 6L actual decoded image creation/binding: shared aligned non-overlapping page leases, dedicated flags, exact spare shape/fence/layout, 64 startup images, page/bind/view failure cleanup");
 puts("PASS actual upload bodies: exact mip data, aligned offsets, persistent mapped blocks, fence-protected slot separation, matching image/view/alloc reuse, oversize fallback, map-failure cleanup, coherent cached heap preference/fallback");
}
'''
with tempfile.TemporaryDirectory() as tmp:
 p=Path(tmp);(p/'raster.cpp').write_text(raster)
 (p/'tls_vk_efb_copy_spirv.hpp').write_text('#pragma once\n#include <array>\n#include <cstdint>\nnamespace tls_vk_efb_copy_spirv{\n'+''.join(f'inline constexpr std::array<uint32_t,1> {n}={{0}};\n' for n in sorted(names))+'}\n')
 (p/'test.cpp').write_text(fixture)
 subprocess.run(['g++','-std=c++17','-pthread','-O0','-g','-fsanitize=address,undefined','-fno-omit-frame-pointer','-ffunction-sections','-fdata-sections','-Wl,--gc-sections','-no-pie','-I',str(p),'-I',str(rt),str(p/'test.cpp'),'-o',str(p/'test')],check=True)
 subprocess.run([str(p/'test')],check=True)
