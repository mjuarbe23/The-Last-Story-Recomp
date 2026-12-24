"""Actual GX capture and batch flush; mocked presenter, not GPU verification."""
from pathlib import Path
import os
import tempfile,subprocess
rt=Path(__file__).resolve().parents[1]/'source/wiikit/runtime'
s=(rt/'tls_vk_live_bridge.cpp').read_text()
stub=r'''
#include "tls_vk_live_raster.hpp"
#include "tls_graphics_selfshadow_plan.hpp"
#include <cassert>
#include <unordered_set>
struct SDL_Window;
namespace tls_vk_native {struct NativeGxRenderer {
 static inline std::vector<GVtx> mapped; GVtx* begin_vertex_stream(){mapped.resize(262144);return mapped.data();}
 void ssao_key(bool,bool){} const char* ssao_status()const{return "OFF";}
 static inline size_t total=0,batches=0,copies=0,plans=0;
 static inline uint64_t last_draw=0,split_ranges=0;
 static inline unsigned last_strength=1;
 static inline std::vector<bool> thp_xfb,thp_draw;
 void open(const char*,int,int,bool,bool,bool,int=1){} void close(){} SDL_Window* window()const{return nullptr;}
 void wait(){} void present(uint32_t,uint32_t){} void read_efb(std::vector<uint32_t>&,std::vector<uint32_t>&){}
 void read_copy(uint32_t,int,int,std::vector<uint8_t>&){}
 tls_vk_live_raster::Result frame(const std::vector<float>& p,const std::vector<tls_gx_shared::DrawRange>& ranges,const tls_gx_shared::Stream&,const std::vector<tls_gx_shared::EfbEvent>& events,const std::vector<GVtx>& staged,const std::vector<tls_vk_tev::DrawState>& states,bool,const std::vector<uint32_t>& indices,size_t direct=0){
 if(direct)assert(staged.empty()&&direct<=mapped.size());const auto compact=direct?std::vector<GVtx>(mapped.begin(),mapped.begin()+direct):staged;
 std::vector<GVtx> v; for(auto idx:indices){assert(idx<compact.size());v.push_back(compact[idx]);} assert(compact.size()<=indices.size());
 assert(p.empty() && v.size()<=262144 && ranges.size()<=4096 && events.size()<=8192 && ranges.size()==states.size());
 size_t at=0;std::unordered_set<const void*> xf;for(size_t i=0;i<ranges.size();++i){auto& r=ranges[i];auto& s=states[i];assert(r.first_vertex==at && s.first_vertex==at && r.vertex_count==s.vertex_count && s.has_xf());assert(r.logical_draw && r.logical_draw>=last_draw);if(r.logical_draw==last_draw)++split_ranges;last_draw=r.logical_draw;thp_draw.push_back(r.thp_protected);at+=r.vertex_count;xf.insert(s.xf_identity());}
 assert(at==v.size() && xf.size()*sizeof(tls_vk_tev::XFState)<=tls_vk_tev::DrawCapture::MAX_XF_BYTES);
 for(auto& e:events){assert(e.first_vertex<=v.size() && e.serial==copies+1 && e.logical_draw>0);if(e.to_xfb)thp_xfb.push_back(e.thp_protected);if(e.shadow_plan){assert(e.to_xfb&&!e.thp_protected&&e.shadow_plan->groups.size()==1);last_strength=e.shadow_plan->strength_index;++plans;}++copies;}
 total+=v.size();++batches;tls_vk_live_raster::Result r;r.ok=true;r.vertices=uint32_t(v.size());return r;}
};}
'''
fixture=r'''
using namespace tls_vk_live;using R=tls_vk_native::NativeGxRenderer;
void append(std::vector<uint8_t>& rec,uint32_t n){size_t at=rec.size();rec.resize(at+4+size_t(n)*sizeof(GVtx));std::memcpy(rec.data()+at,&n,4);}
void submit(uint8_t prim,uint32_t n){std::vector<uint8_t> rec;append(rec,n);draw(prim,0,rec.data(),1,0);}
int main(){setenv("TLS_VK_DEV_SHADOW_PLAN","1",1);start_native("stub",640,528,false,false,true);
 std::vector<uint8_t> group;for(uint32_t n:{65535u,0u,2u,40000u,15000u,65535u})append(group,n);
 draw(0x98,0,group.data(),6,0);bp(0x52000000);submit(0xa0,65535);submit(0x80,65535);submit(0x90,65535);native_flush();
 size_t expected=3ull*(65533+39998+14998+65533+65533)+6ull*(65535/4)+3+65535;
 assert(R::total==expected && R::batches>1 && R::copies==1 && R::split_ranges>0 && R::last_draw==4);
 size_t old=R::batches;for(uint32_t i=0;i<1250;++i){xf(0,1,reinterpret_cast<const uint8_t*>(&i));submit(0x90,3);}native_flush();assert(R::batches>=old+2);
 old=R::batches;for(uint32_t i=0;i<4200;++i)submit(0x90,3);native_flush();assert(R::batches>=old+2);
 old=R::batches;for(uint32_t i=0;i<8200;++i)bp(0x52000000);native_flush();assert(R::batches>=old+2 && R::copies==8201);
 assert(R::total==expected+3ull*(1250+4200) && whole_frame_skipped==0 && tev_capture.dropped()==0);
 printf("PASS: %zu vertices, %zu ordered copies, %zu batches, zero drops; %llu repeated logical draw ranges preserved\n",R::total,R::copies,R::batches,(unsigned long long)R::split_ranges);
 R::thp_draw.clear();native_mark_thp_frame();submit(0x90,3);bp(0x52000000);native_flush(true);
 submit(0x90,3);bp(0x52004000);native_flush();
 submit(0x90,3);bp(0x52004000);native_flush();
 submit(0x90,3);bp(0x52004000);submit(0x90,3);bp(0x52004000);native_flush();
 assert((R::thp_xfb==std::vector<bool>{true,true,true,false}));
 assert((R::thp_draw==std::vector<bool>{true,true,true,true,false}));
 puts("PASS: actual GX capture preserves ordered three-XFB THP protection across flushes and ordinary EFB copies");
 // Synthetic valid skinned draw, submitted through actual native GX queue.
 bp(0x40000011);bp(0x41000008);bp(0x00000000);bp(0x4a000000 | (527u<<10) | 639u);bp(0x49000000);
 auto put=[&](unsigned a,float f){uint32_t b;std::memcpy(&b,&f,4);xf(a,1,reinterpret_cast<uint8_t*>(&b));};
 auto word=[&](unsigned a,uint32_t b){xf(a,1,reinterpret_cast<uint8_t*>(&b));};
 word(0x1009,1);word(0x100e,6);word(0x1026,0);
 put(0x101a,320);put(0x101b,264);put(0x101d,320);put(0x101e,264);put(0x101c,16777216);put(0x1020,1);put(0x1022,1);put(0x1024,-.5);put(0x60a,10);put(0x60b,10);put(0x60c,10);
 for(int m:{0,12}){put(m,1);put(m+5,1);put(m+10,1);put(m+11,-10);}
 std::vector<uint8_t> rec;append(rec,30);for(unsigned i=0;i<30;++i){GVtx v{};v.pos[0]=float(i%3)*.1f;v.pos[1]=float(i%5)*.1f;v.pos[2]=float(i%7)*.1f;v.mtx[0]=i%2?3:0;std::memcpy(rec.data()+4+i*sizeof(v),&v,sizeof(v));}
 auto shadow_frame=[&](){for(int i=0;i<4;++i)draw(0x90,VTX_COL0|VTX_NRM,rec.data(),1,1);native_flush();bp(0x52004000);native_flush();};
 shadow_frame();assert(R::plans==1);native_mark_thp_frame();for(int i=0;i<3;++i)shadow_frame();assert(R::plans==1);shadow_frame();assert(R::plans==2);
 puts("PASS: original GX draw capture attached one shadow plan to its XFB across a capacity flush, three THP copies suppressed, fourth eligible");
 native_shadow_key(false);shadow_frame();assert(R::plans==3&&R::last_strength==2);
 native_shadow_key(true);shadow_frame();assert(R::plans==3);
 native_shadow_key(true);shadow_frame();assert(R::plans==4&&R::last_strength==2);
 native_shadow_key(false);shadow_frame();assert(R::plans==5&&R::last_strength==0);
 puts("PASS: native F5/F6 shadow controls are captured in ordered XFB plans");}

'''
with tempfile.TemporaryDirectory() as t:
 d=Path(t);(d/'stub.hpp').write_text(stub);(d/'test.cpp').write_text(s.replace('#include "tls_vk_native_gx_renderer.hpp"','#include "stub.hpp"')+fixture)
 subprocess.run(['g++','-std=c++17','-O0','-g','-DTLS_NATIVE_VULKAN','-fsanitize=address,undefined','-fno-omit-frame-pointer','-ffunction-sections','-fdata-sections','-Wl,--gc-sections','-no-pie','-I',str(rt),str(d/'test.cpp'),str(rt/'gxshader.cpp'),str(rt/'gx_render_commands.cpp'),str(rt/'tls_vk_runtime_shaders.cpp'),'-o',str(d/'test')],check=True)
 subprocess.run([str(d/'test')],check=True,env={**os.environ,'TLS_VK_BATCH_PROFILE':'baseline'})
