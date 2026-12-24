"""Compile the actual EFB target/release methods with a simulated Vulkan allocator.
No GPU, no shader code, no Windows build. Tests cache policy and failure cleanup only.
Run from package root: python offline-tests/efb_cache_regression.py
"""
from pathlib import Path
import subprocess,tempfile
root=Path(__file__).resolve().parents[1]; rt=root/'source/wiikit/runtime'
src=(rt/'tls_vk_live_raster.cpp').read_text()
def method(start,end): return src[src.index(start):src.index(end,src.index(start))]
methods=method('    void destroy_efb_resources(', '    // The source decoded RGBA8')
fixture=r'''
#include <cassert>
#include <cstdio>
#include <cstdint>
#include <array>
#include <unordered_map>
#include <vector>
#include <string>
#include <stdexcept>
#include <type_traits>
#include "tls_vk_efb_revision_cache.hpp"
#include "tls_vk_efb_prewarm_6m.hpp"
#include <chrono>
#include <cstdlib>
#include <cstring>
#include "tls_vk_readback_6h.hpp"
#include "tls_vk_upload_arena_6i.hpp"
#include "tls_6e_trace.hpp"
#include "tls_graphics_efb_geometry.hpp"
using U=uint32_t;using Sz=uint64_t;using H=void*;
constexpr U WIDTH=640,HEIGHT=528,IMG_COLOR=16,IMG_TX_DST=2,IMG_TX_SRC=1,LAYOUT_SHADER=5;
constexpr U MAX_TEX_SLOTS=128,MAX_EFB_TEX_SLOTS=128;
namespace tls_gx_shared { struct EfbEvent { U destination=0,serial=0,x=0,y=0,w=32,h=32,out_w=32,out_h=32,copy_word=0; }; }
struct Result{U efb_unsupported_copies=0,efb_reallocated_targets=0;};
struct DescImage{H sampler,view;U layout;};
struct DescWrite{U a;H b,c;U d,e,f,g;const DescImage* h;H i,j;};
static size_t live_handles=0;static bool fail_frame=false;
H handle(){++live_handles;return new int(1);}
void destroy(H,H h,const void*){delete static_cast<int*>(h);--live_handles;}
void update(H,U,const DescWrite*,U,const void*){}
struct Api{H dev=nullptr;template<class T>T devaddr(const char*){if constexpr(std::is_same_v<T,decltype(&destroy)>)return &destroy;else return &update;}};
void make_image(Api&,U w,U h,U,H& img,H& mem,U,Sz* bytes,Sz budget){img=handle();auto size=Sz(w)*h*4;if(size>budget)throw std::runtime_error("budget");mem=handle();if(bytes)*bytes=size;}
H image_view(Api&,H){return handle();}
struct EfbConverter{H create_frame(H,U,U){if(fail_frame)throw std::runtime_error("frame failed");return handle();}};
'''
structs=method('struct EfbTexture {','#include "tls_vk_tev_gpu.inc"')
fixture+=structs+r'''
struct Persistent{Api vk; struct {H sampler=nullptr;} res;bool native_recording=true;tls_graphics::EfbGeometry geometry{1};EfbConverter conv;EfbConverter* efb_converter=&conv;
std::array<H,MAX_TEX_SLOTS+1+MAX_EFB_TEX_SLOTS> descriptor_sets{};
std::unordered_map<U,EfbTexture> efb_images;std::vector<EfbTexture> retired_efb_images;
U gx_slot=0;uint64_t gx_serial=0,gx_completed=0;
tls_vk_upload_arena_6i::Slots upload_slots;struct Block{uint64_t cursor=0;};std::array<std::array<Block,4>,2> upload_blocks;
std::vector<int> retired_dof;struct RetiredBatch{uint64_t serial=0;std::vector<EfbTexture> efb;std::vector<int> dof;};std::array<RetiredBatch,2> pending_retire;
struct MockTev{void select_slot(U){}} mocktev;MockTev* tev=&mocktev;
static constexpr Sz NATIVE_TEXTURE_BUDGET=768ull*1024*1024;Sz texture_allocated_bytes=0,texture_page_slack=0;
Sz texture_physical_bytes()const{return texture_allocated_bytes+texture_page_slack;}
'''+method('    static constexpr Sz NATIVE_EFB_BUDGET=', '    uint32_t live_texture_uploads=').replace('#include "tls_vk_efb_memory_6n.inc"',r"""
// This fixture exercises exact cache and retirement policy via legacy allocation.
// Actual 6N memory and binding bodies are independently exercised in upload_arena_6i_regression.
uint64_t efb_page_allocs=0,efb_dedicated=0,efb_startup_pages=0,efb_startup_dedicated=0;
Sz efb_physical_bytes()const{return efb_allocated_bytes;}
Sz efb_budget_left()const{return native_efb_budget>efb_allocated_bytes?native_efb_budget-efb_allocated_bytes:0;}
void create_efb_image(EfbTexture& t,Sz limit){Sz bytes=0;make_image(vk,t.w,t.h,IMG_COLOR|IMG_TX_DST|IMG_TX_SRC|4,t.image,t.memory,1,native_recording?&bytes:nullptr,native_recording?std::min(limit,efb_budget_left()):UINT64_MAX);t.allocation_bytes=bytes;efb_allocated_bytes+=bytes;}
void reserve_efb_headroom(){}
void return_efb_range(EfbTexture&){assert(false);}
""")+methods+r'''
~Persistent(){for(auto& b:pending_retire)recycle_efb_versions(b.efb);release_completed_efb_versions();clear_efb_pool();for(auto& p:efb_images)destroy_efb_resources(p.second);assert(efb_allocated_bytes==0);}
};
int main(){
 // Exact measured shape reserve: all objects uninitialized and invisible
 // to guest revision lookup until their first actual copy.
 {Persistent p;p.geometry=tls_graphics::EfbGeometry{4};p.native_efb_budget=6ull*1024*1024*1024;p.efb_pool_limit=512ull*1024*1024;
  p.prewarm_efb_targets();assert(p.efb_prewarmed==27&&p.efb_images.empty()&&p.retired_efb_images.empty());
  assert(p.efb_pool_bytes==p.efb_prewarm_bytes&&p.efb_allocated_bytes==p.efb_pool_bytes);
  for(auto& t:p.free_efb_images)assert(t.startup_spare&&!t.recycled_layout&&!t.has_pixels&&!t.serial&&!t.addr);
  Result r;tls_gx_shared::EfbEvent e;U serial=0;
  for(const auto& sh:tls_vk_efb_prewarm::observed)for(U i=0;i<sh.count;++i){
   e.destination=(++serial)*32;e.serial=serial;e.out_w=sh.w;e.out_h=sh.h;auto* t=p.efb_target(e,r);
   assert(t&&!t->startup_spare&&!t->recycled_layout&&!t->has_pixels&&t->serial==serial&&!p.exact_efb(e.destination,serial));t->has_pixels=true;
  }
  assert(p.efb_prewarm_hits==27&&p.efb_fresh==0&&p.efb_pool_bytes==0);
  puts("PASS: 27 observed EFB reserve shapes, no runtime allocations, fresh layouts and exact revision isolation");
 }
 {Persistent p;p.geometry=tls_graphics::EfbGeometry{4};p.efb_pool_limit=8ull*1024*1024;p.native_efb_budget=128ull*1024*1024;
  p.prewarm_efb_targets();assert(p.efb_pool_bytes<=4ull*1024*1024&&p.efb_prewarmed<27);
 }
 {Persistent p;fail_frame=true;p.prewarm_efb_targets();assert(!p.efb_allocated_bytes&&p.free_efb_images.empty());fail_frame=false;}
 {Persistent p;p.texture_allocated_bytes=p.NATIVE_TEXTURE_BUDGET/2-1;assert(!p.stream_memory_pressure());
 p.texture_page_slack=2;assert(p.stream_memory_pressure());}

 {Persistent p;Result r;tls_gx_shared::EfbEvent e;
 // 160 distinct addresses: previously exhausted the 128 EFB descriptor slots.
 for(U i=1;i<=160;++i){e.destination=i*32;e.serial=i;auto* t=p.efb_target(e,r);assert(t && !t->set);t->has_pixels=true;}
 assert(p.efb_images.size()==160 && r.efb_unsupported_copies==0);
 // Preserve earlier producer across same-address copy until fence retirement.
 e.destination=32;e.serial=161;
 std::vector<uint8_t> cached(32*32*4,17),out;
 p.copy_read_cache.put({32,1,32,32},cached);assert(p.copy_read_cache.get({32,1,32,32},out)&&out==cached);
 auto* t=p.efb_target(e,r);t->has_pixels=true;assert(!p.copy_read_cache.get({32,1,32,32},out));
 assert(p.exact_efb(32,1) && p.exact_efb(32,161));assert(p.efb_allocated_bytes==161*4096);
 p.release_completed_efb_versions();assert(!p.exact_efb(32,1) && p.exact_efb(32,161));assert(p.efb_allocated_bytes==161*4096 && p.efb_pool_bytes==4096);
 // Reuse only after retirement, and do not expose stale pixels or old serial.
 e.serial=162;auto* recycled=p.efb_target(e,r);assert(recycled->recycled_layout&&!recycled->has_pixels&&!p.exact_efb(32,162));
 assert(p.efb_reused==1 && p.efb_pool_bytes==0 && p.exact_efb(32,161));recycled->has_pixels=true;recycled->recycled_layout=false;
 // Allocation failure leaves previous copy alive and frees partial resources.
 fail_frame=true;e.serial=163;auto handles=live_handles;try{p.efb_target(e,r);assert(false);}catch(const std::runtime_error& err){assert(std::string(err.what()).find("serial=163")!=std::string::npos);}
 fail_frame=false;assert(live_handles==handles && p.exact_efb(32,162));
 e.out_w=641;try{p.efb_target(e,r);assert(false);}catch(const std::runtime_error& err){assert(std::string(err.what()).find("invalid EFB destination extent")!=std::string::npos);}
 }
 assert(!live_handles);
 {Persistent p;Result r;tls_gx_shared::EfbEvent e;e.out_w=640;e.out_h=528;
 U i=1;for(;i<=400;++i){e.destination=i*32;e.serial=i;auto* t=p.efb_target(e,r);t->has_pixels=true;}
 e.destination=i*32;e.serial=i;try{p.efb_target(e,r);assert(false);}catch(const std::runtime_error& err){assert(std::string(err.what()).find("budget")!=std::string::npos);}
 assert(p.efb_allocated_bytes<=p.NATIVE_EFB_BUDGET);}
 assert(!live_handles);
 {Persistent p;p.native_recording=false;Result r;tls_gx_shared::EfbEvent e;for(U i=0;i<MAX_EFB_TEX_SLOTS;++i)p.descriptor_sets[MAX_TEX_SLOTS+1+i]=reinterpret_cast<H>(uintptr_t(i+1));
 for(U i=1;i<=128;++i){e.destination=i*32;e.serial=i;auto* t=p.efb_target(e,r);assert(t && t->set);t->has_pixels=true;}
 e.destination=129*32;e.serial=129;assert(!p.efb_target(e,r) && r.efb_unsupported_copies==1);}
 assert(!live_handles);
 // Exercise the actual failing 4x allocation size and a subsequent workload.
 {Persistent p;p.geometry=tls_graphics::EfbGeometry(4);Result r;tls_gx_shared::EfbEvent e;
 using namespace tls_vk_efb_revision_cache;
 const Sz GiB=1024ull*1024*1024;
 assert(scaled_budget(1,24*GiB)==BASE_BUDGET);
 assert(scaled_budget(4,24*GiB)==6*GiB);
 assert(scaled_budget(6,8*GiB)==2*GiB);
 assert(scaled_budget(4,0)==BASE_BUDGET);
 assert(remaining_budget(10,11)==0);
 const Sz logged_bytes=519159808ull, next_copy=640ull*448*16*4;
 assert(remaining_budget(BASE_BUDGET,logged_bytes)<next_copy);
 assert(remaining_budget(scaled_budget(4,24*GiB),logged_bytes)>=next_copy);
 p.native_efb_budget=scaled_budget(4,24*GiB);
 e.out_w=640;e.out_h=448;
 for(U i=1;i<=100;++i){e.destination=i*32;e.serial=i;auto* t=p.efb_target(e,r);t->has_pixels=true;}
 assert(p.efb_allocated_bytes==100ull*640*448*16*4 && p.efb_allocated_bytes>BASE_BUDGET);
 assert(p.exact_efb(32,1));
 e.destination=32;e.serial=101;auto* t=p.efb_target(e,r);t->has_pixels=true;
 assert(p.exact_efb(32,1) && p.exact_efb(32,101));p.release_completed_efb_versions();assert(!p.exact_efb(32,1) && p.exact_efb(32,101));
 }
 assert(!live_handles);
 // Scaled copies retain physical extents without changing the native GX key.
 for(int scale=2;scale<=6;++scale){Persistent p;p.geometry=tls_graphics::EfbGeometry(scale);Result r;tls_gx_shared::EfbEvent e;
 e.destination=32;e.serial=1;e.out_w=17;e.out_h=13;auto* old=p.efb_target(e,r);assert(old->w==17u*scale&&old->h==13u*scale);old->has_pixels=true;
 e.serial=2;auto* cur=p.efb_target(e,r);assert(cur->w==17u*scale&&cur->h==13u*scale&&p.exact_efb(32,1));
 assert(p.efb_allocated_bytes==2ull*17*13*scale*scale*4);p.release_completed_efb_versions();assert(!p.exact_efb(32,1));}
 assert(!live_handles);
 // Steady same-size EFB copies should stop allocating after two versions.
 {Persistent p;Result r;tls_gx_shared::EfbEvent e;e.destination=32;
 for(U i=1;i<=10000;++i){e.serial=i;auto* t=p.efb_target(e,r);assert(t&&!t->has_pixels);t->has_pixels=true;t->recycled_layout=false;
 if(i>1)assert(p.exact_efb(32,i-1));p.release_completed_efb_versions();if(i>1)assert(!p.exact_efb(32,i-1));}
 assert(p.efb_fresh==2&&p.efb_reused==9998&&p.efb_allocated_bytes==8192);}
 assert(!live_handles);
 {Persistent p;Result r;tls_gx_shared::EfbEvent e;e.destination=32;H pending=nullptr,prior=nullptr;
 for(U i=1;i<=10000;++i){U slot=(i-1)%2;p.begin_stream_slot(slot,i,i>2?i-2:0);e.serial=i;
  auto* t=p.efb_target(e,r);assert(t&&!t->has_pixels&&t->image!=pending&&t->image!=prior);t->has_pixels=true;t->recycled_layout=false;
  if(i>1)assert(p.exact_efb(32,i-1));p.end_stream_slot();if(i>1)assert(!p.exact_efb(32,i-1));
  prior=pending;pending=t->image;assert(p.efb_allocated_bytes<=3*4096);}
 assert(p.efb_fresh==3&&p.efb_reused==9997);
 try{p.begin_stream_slot(0,10001,9998);assert(false);}catch(const std::logic_error&){}
 }
 assert(!live_handles);
 puts("PASS: 10,000 overlapping same-address copies (3 allocations, 9,997 safe reuses), rejected premature slot reuse");
 puts("PASS: 10,000 same-address copies (2 allocations, 9,998 reuses), native >128 addresses, exact revision, retirement, failure cleanup, bounds, memory budget, legacy descriptor cap");
}
'''
# 400 full-size images total 540672000 bytes > budget; use exact floor.
fixture=fixture.replace('i<=400','i<=Persistent::NATIVE_EFB_BUDGET/(640ull*528*4)')
with tempfile.TemporaryDirectory() as tmp:
 p=Path(tmp)/'test.cpp';p.write_text(fixture);exe=Path(tmp)/'test'
 subprocess.run(['g++','-std=c++17','-g','-O1','-fsanitize=address,undefined','-fno-omit-frame-pointer','-no-pie','-I',str(rt),str(p),'-o',str(exe)],check=True)
 subprocess.run([str(exe)],check=True)
