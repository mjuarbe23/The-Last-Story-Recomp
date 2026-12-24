"""Actual GX capture and batch flush; mocked presenter, not GPU verification."""
from pathlib import Path
import tempfile,subprocess
rt=Path(__file__).resolve().parents[1]/'source/wiikit/runtime'
s=(rt/'tls_vk_live_bridge.cpp').read_text()
stub=r'''
#include "tls_vk_live_raster.hpp"
#include <cassert>
#include "tls_vk_batch_limits.hpp"
#include <unordered_set>
struct SDL_Window;
namespace tls_vk_native {struct NativeGxRenderer {
 static inline std::vector<GVtx> mapped; GVtx* begin_vertex_stream(){mapped.resize(tls_vk_batch::native().vertices);return mapped.data();}
 void ssao_key(bool,bool){} const char* ssao_status()const{return "OFF";}
 static inline size_t total=0,batches=0,copies=0; static inline bool check_geometry=false; static inline std::vector<float> received;
 void open(const char*,int,int,bool,bool,bool,int=1){} void close(){} SDL_Window* window()const{return nullptr;}
 void wait(){} void present(uint32_t,uint32_t){} void read_efb(std::vector<uint32_t>&,std::vector<uint32_t>&){}
 void read_copy(uint32_t,int,int,std::vector<uint8_t>&){}
 tls_vk_live_raster::Result frame(const std::vector<float>& p,const std::vector<tls_gx_shared::DrawRange>& ranges,const tls_gx_shared::Stream&,const std::vector<tls_gx_shared::EfbEvent>& events,const std::vector<GVtx>& staged,const std::vector<tls_vk_tev::DrawState>& states,bool,const std::vector<uint32_t>& indices,size_t direct=0){
 if(direct)assert(staged.empty()&&direct<=mapped.size());const auto compact=direct?std::vector<GVtx>(mapped.begin(),mapped.begin()+direct):staged;
 std::vector<GVtx> v; for(auto idx:indices){assert(idx<compact.size());v.push_back(compact[idx]);} assert(compact.size()<=indices.size());
 assert(p.empty() && v.size()<=tls_vk_batch::native().vertices && ranges.size()<=4096 && events.size()<=8192 && ranges.size()==states.size());
 size_t at=0;std::unordered_set<const void*> xf;for(size_t i=0;i<ranges.size();++i){auto& r=ranges[i];auto& s=states[i];assert(r.first_vertex==at && s.first_vertex==at && r.vertex_count==s.vertex_count && s.has_xf());at+=r.vertex_count;xf.insert(s.xf_identity());}
 assert(at==v.size() && xf.size()*sizeof(tls_vk_tev::XFState)<=tls_vk_batch::native().xf_bytes);
 if(check_geometry){ for(auto& r:ranges){auto prim=r.primitive&0xf8u;assert(prim>=0xa8);assert(r.vertex_count%(prim==0xb8?1:2)==0);assert(r.bp_linepoint==0x000A1812 && r.line_tex_mask==0x81 && r.point_tex_mask==0x80);}
 for(auto& vertex:v)received.push_back(vertex.pos[0]); }
 for(auto& e:events){assert(e.first_vertex<=v.size() && e.serial==copies+1);++copies;}
 total+=v.size();++batches;tls_vk_live_raster::Result r;r.ok=true;r.vertices=uint32_t(v.size());return r;}
};}
'''
fixture=r'''
using namespace tls_vk_live;using R=tls_vk_native::NativeGxRenderer;
void append(std::vector<uint8_t>& rec,uint32_t n){size_t at=rec.size();rec.resize(at+4+size_t(n)*sizeof(GVtx));std::memcpy(rec.data()+at,&n,4);}
void submit(uint8_t prim,uint32_t n){std::vector<uint8_t> rec;append(rec,n);draw(prim,0,rec.data(),1,0);}
int main(){start_native("stub",640,528,false,false,true);
 std::vector<uint8_t> group;for(uint32_t n:{65535u,0u,2u,40000u,15000u,65535u})append(group,n);
 draw(0x98,0,group.data(),6,0);bp(0x52000000);submit(0xa0,65535);submit(0x80,65535);submit(0x90,65535);native_flush();
 size_t expected=3ull*(65533+39998+14998+65533+65533)+6ull*(65535/4)+3+65535;
 assert(R::total==expected && R::batches>1 && R::copies==1);
 size_t old=R::batches;for(uint32_t i=0;i<2250;++i){xf(0,1,reinterpret_cast<const uint8_t*>(&i));submit(0x90,3);}native_flush();assert(R::batches>=old+2);
 old=R::batches;for(uint32_t i=0;i<4200;++i)submit(0x90,3);native_flush();assert(R::batches>=old+2);
 old=R::batches;for(uint32_t i=0;i<8200;++i)bp(0x52000000);native_flush();assert(R::batches>=old+2 && R::copies==8201);
 assert(R::total==expected+3ull*(2250+4200) && whole_frame_skipped==0 && tev_capture.dropped()==0);
 printf("PASS: %zu vertices, %zu ordered copies, %zu batches, zero drops\n",R::total,R::copies,R::batches);
 auto piece=[](std::vector<uint8_t>& buf,std::initializer_list<float> ids){uint32_t n=ids.size();size_t at=buf.size();buf.resize(at+4+n*sizeof(GVtx));std::memcpy(buf.data()+at,&n,4);at+=4;for(float id:ids){GVtx v{};v.pos[0]=id;std::memcpy(buf.data()+at,&v,sizeof(v));at+=sizeof(v);}};
 bp(0x220a1812);bp(0x30040000);bp(0x3e0c0000);bp(0x0000c000);
 R::check_geometry=true;std::vector<uint8_t> lines;piece(lines,{1,2,3,4,5});piece(lines,{6,7});draw(0xa8,0,lines.data(),2,0);
 std::vector<uint8_t> strip;piece(strip,{11,12,13});piece(strip,{14});piece(strip,{15,16});draw(0xb0,0,strip.data(),3,0);
 std::vector<uint8_t> points;piece(points,{21});piece(points,{22,23});draw(0xb8,0,points.data(),2,0);native_flush();
 assert((R::received==std::vector<float>{1,2,3,4,6,7,11,12,12,13,15,16,21,22,23}));R::received.clear();
 auto previous=R::total;auto batches=R::batches;std::vector<uint8_t> large;for(int i=0;i<3;++i)append(large,65535);draw(0xb0,0,large.data(),3,0);native_flush();
 assert(R::total-previous==3*2ull*65534 && R::batches>=batches+(tls_vk_batch::native().vertices==262144?2:1) && whole_frame_skipped==0 && tev_capture.dropped()==0);
 printf("PASS: GX line list/strip/point order, texture offsets, cull-all, 393204 expanded vertices, zero drops\n");}
'''
with tempfile.TemporaryDirectory() as t:
 d=Path(t);(d/'stub.hpp').write_text(stub);(d/'test.cpp').write_text(s.replace('#include "tls_vk_native_gx_renderer.hpp"','#include "stub.hpp"')+fixture)
 subprocess.run(['g++','-std=c++17','-O0','-g','-DTLS_NATIVE_VULKAN','-fsanitize=address,undefined','-fno-omit-frame-pointer','-ffunction-sections','-fdata-sections','-Wl,--gc-sections','-no-pie','-I',str(rt),str(d/'test.cpp'),str(rt/'gxshader.cpp'),str(rt/'gx_render_commands.cpp'),str(rt/'tls_vk_runtime_shaders.cpp'),'-o',str(d/'test')],check=True)
 import os
 for profile in ('baseline','expanded'):
  for staged in ('0','1'):
   print('PROFILE',profile,'STAGED',staged,flush=True)
   subprocess.run([str(d/'test')],env={**os.environ,'TLS_VK_BATCH_PROFILE':profile,'TLS_VK_6B_STAGING':staged},check=True)
