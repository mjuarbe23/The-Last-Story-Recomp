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
'''+method('    static constexpr Sz NATIVE_EFB_BUDGET=', '    uint32_t live_texture_uploads=')+methods+r'''
~Persistent(){release_completed_efb_versions();for(auto& p:efb_images)destroy_efb_resources(p.second);assert(efb_allocated_bytes==0);}
};
int main(){
 {Persistent p;Result r;tls_gx_shared::EfbEvent e;
 // 160 distinct addresses: previously exhausted the 128 EFB descriptor slots.
 for(U i=1;i<=160;++i){e.destination=i*32;e.serial=i;auto* t=p.efb_target(e,r);assert(t && !t->set);t->has_pixels=true;}
 assert(p.efb_images.size()==160 && r.efb_unsupported_copies==0);
 // Preserve earlier producer across same-address copy until fence retirement.
 e.destination=32;e.serial=161;auto* t=p.efb_target(e,r);t->has_pixels=true;
 assert(p.exact_efb(32,1) && p.exact_efb(32,161));assert(p.efb_allocated_bytes==161*4096);
 p.release_completed_efb_versions();assert(!p.exact_efb(32,1) && p.exact_efb(32,161));assert(p.efb_allocated_bytes==160*4096);
 // Allocation failure leaves previous copy alive and frees partial resources.
 fail_frame=true;e.serial=162;auto handles=live_handles;try{p.efb_target(e,r);assert(false);}catch(const std::runtime_error& err){assert(std::string(err.what()).find("serial=162")!=std::string::npos);}
 fail_frame=false;assert(live_handles==handles && p.exact_efb(32,161));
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
 puts("PASS: native >128 addresses, exact revision, retirement, failure cleanup, bounds, memory budget, legacy descriptor cap");
}
'''
# 400 full-size images total 540672000 bytes > budget; use exact floor.
fixture=fixture.replace('i<=400','i<=Persistent::NATIVE_EFB_BUDGET/(640ull*528*4)')
with tempfile.TemporaryDirectory() as tmp:
 p=Path(tmp)/'test.cpp';p.write_text(fixture);exe=Path(tmp)/'test'
 subprocess.run(['g++','-std=c++17','-g','-O1','-fsanitize=address,undefined','-fno-omit-frame-pointer','-no-pie','-I',str(rt),str(p),'-o',str(exe)],check=True)
 subprocess.run([str(exe)],check=True)
