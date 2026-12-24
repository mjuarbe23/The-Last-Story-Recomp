"""Actual GX capture and batch flush; mocked presenter, not GPU verification."""
from pathlib import Path
import os
import tempfile,subprocess,os
rt=Path(__file__).resolve().parents[1]/'source/wiikit/runtime'
s=(rt/'tls_vk_live_bridge.cpp').read_text()
stub=r'''
#include "tls_vk_live_raster.hpp"
#include <cassert>
#include <unordered_set>
struct SDL_Window;
namespace tls_vk_native {struct NativeGxRenderer {
 static inline std::vector<GVtx> mapped; GVtx* begin_vertex_stream(){mapped.resize(262144);return mapped.data();}
 void ssao_key(bool,bool){} const char* ssao_status()const{return "OFF";}
 static inline size_t total=0,batches=0,copies=0,unique=0; static inline bool check_geometry=false; static inline std::vector<float> received; static inline std::vector<GVtx> raw_received;
 void open(const char*,int,int,bool,bool,bool,int=1){} void close(){} SDL_Window* window()const{return nullptr;}
 void wait(){} void present(uint32_t,uint32_t){} void read_efb(std::vector<uint32_t>&,std::vector<uint32_t>&){}
 void read_copy(uint32_t,int,int,std::vector<uint8_t>&){}
 tls_vk_live_raster::Result frame(const std::vector<float>& p,const std::vector<tls_gx_shared::DrawRange>& ranges,const tls_gx_shared::Stream&,const std::vector<tls_gx_shared::EfbEvent>& events,const std::vector<GVtx>& staged,const std::vector<tls_vk_tev::DrawState>& states,bool,const std::vector<uint32_t>& indices,size_t direct=0){
 if(direct)assert(staged.empty()&&direct<=mapped.size());const auto compact=direct?std::vector<GVtx>(mapped.begin(),mapped.begin()+direct):staged;
 std::vector<GVtx> v; for(auto idx:indices){assert(idx<compact.size());v.push_back(compact[idx]);} assert(compact.size()<=indices.size());unique+=compact.size();
 assert(p.empty() && v.size()<=262144 && ranges.size()<=4096 && events.size()<=8192 && ranges.size()==states.size());
 size_t at=0;std::unordered_set<const void*> xf;for(size_t i=0;i<ranges.size();++i){auto& r=ranges[i];auto& s=states[i];assert(r.first_vertex==at && s.first_vertex==at && r.vertex_count==s.vertex_count && s.has_xf());at+=r.vertex_count;xf.insert(s.xf_identity());}
 assert(at==v.size() && xf.size()*sizeof(tls_vk_tev::XFState)<=tls_vk_tev::DrawCapture::MAX_XF_BYTES);
 if(check_geometry){ for(auto& r:ranges){auto prim=r.primitive&0xf8u;assert(prim>=0xa8);assert(r.vertex_count%(prim==0xb8?1:2)==0);assert(r.bp_linepoint==0x000A1812 && r.line_tex_mask==0x81 && r.point_tex_mask==0x80);}
 for(auto& vertex:v)received.push_back(vertex.pos[0]); }
 for(auto& e:events){assert(e.first_vertex<=v.size() && e.serial==copies+1);++copies;}
 if(!check_geometry)raw_received.insert(raw_received.end(),v.begin(),v.end()); total+=v.size();++batches;tls_vk_live_raster::Result r;r.ok=true;r.vertices=uint32_t(v.size());return r;}
};}
'''
fixture=r'''
using namespace tls_vk_live;using R=tls_vk_native::NativeGxRenderer;
int main(){start_native("stub",640,528,false,false,true);
 std::vector<GVtx> expected;
 auto test=[&](uint8_t prim,unsigned n,const std::vector<unsigned>& order){
   std::vector<uint8_t> buf(4+size_t(n)*sizeof(GVtx)); std::memcpy(buf.data(),&n,4);
   std::vector<GVtx> verts(n);for(unsigned i=0;i<n;++i){
     auto* bytes=reinterpret_cast<unsigned char*>(&verts[i]);
     for(size_t j=0;j<sizeof(GVtx);++j)bytes[j]=uint8_t((i*43+j*17+prim)%256);
     std::memcpy(buf.data()+4+i*sizeof(GVtx),&verts[i],sizeof(GVtx));
   }
   for(auto i:order)expected.push_back(verts.at(i));
   draw(prim,0,buf.data(),1,0);
 };
 test(0x80,7,{0,1,2,0,2,3,4,5,6});test(0x88,4,{0,1,2,0,2,3});
 test(0x90,7,{0,1,2,3,4,5});test(0x98,5,{0,1,2,2,1,3,2,3,4});
 test(0xa0,5,{0,1,2,0,2,3,0,3,4});
 bp(0x52000000);assert(whole_frame_events.back().first_vertex==expected.size());
 test(0xa8,5,{0,1,2,3});
 test(0xb0,4,{0,1,1,2,2,3});test(0xb8,3,{0,1,2});
 test(0x90,2,{});test(0xb0,1,{});test(0xb8,0,{});
 native_flush();assert(R::raw_received.size()==expected.size());assert(R::unique<expected.size());printf("PASS: indexed capture compacted %zu original expanded vertices to %zu input records\n",expected.size(),R::unique);
 assert(std::memcmp(R::raw_received.data(),expected.data(),expected.size()*sizeof(GVtx))==0);
 printf("PASS: all eight GX opcodes, tails, degenerate pieces, %zu complete raw GVtx records byte-identical\n",expected.size());
 const uint32_t a=0x12345678,b=0x87654321;xf(0,1,reinterpret_cast<const uint8_t*>(&a));
 auto revision=gx_xf_revision;R::raw_received.clear();
 for(unsigned i=0;i<1500;++i){xf(0,1,reinterpret_cast<const uint8_t*>(&a));test(0x90,3,{0,1,2});}
 assert(gx_xf_revision==revision);assert(tev_capture.snapshot_bytes()==sizeof(tls_vk_tev::XFState));
 assert(whole_frame_tev_states.front().xf_identity()==whole_frame_tev_states.back().xf_identity());
 xf(0,1,reinterpret_cast<const uint8_t*>(&b));test(0x90,3,{0,1,2});
 assert(gx_xf_revision==revision+1 && tev_capture.snapshot_bytes()==2*sizeof(tls_vk_tev::XFState));
 tls_vk_tev::XFState first,last;whole_frame_tev_states.front().copy_xf(first.data());whole_frame_tev_states.back().copy_xf(last.data());assert(first[0]==a && last[0]==b);
 native_flush();assert(whole_frame_skipped==0 && tev_capture.dropped()==0);
 puts("PASS: 1500 repeated XF writes share one immutable snapshot; changed state retained separately");
}
'''

with tempfile.TemporaryDirectory() as t:
 d=Path(t);(d/'stub.hpp').write_text(stub);(d/'test.cpp').write_text(s.replace('#include "tls_vk_native_gx_renderer.hpp"','#include "stub.hpp"')+fixture)
 subprocess.run(['g++','-std=c++17','-O0','-g','-DTLS_NATIVE_VULKAN','-fsanitize=address,undefined','-fno-omit-frame-pointer','-ffunction-sections','-fdata-sections','-Wl,--gc-sections','-no-pie','-I',str(rt),str(d/'test.cpp'),str(rt/'gxshader.cpp'),str(rt/'gx_render_commands.cpp'),str(rt/'tls_vk_runtime_shaders.cpp'),'-o',str(d/'test')],check=True)
 subprocess.run([str(d/'test')],check=True,env={**os.environ,'TLS_VK_BATCH_PROFILE':'baseline'})
 subprocess.run([str(d/'test')],check=True,env={**os.environ,'TLS_VK_BATCH_PROFILE':'baseline','TLS_VK_6B_STAGING':'1','TLS_VK_6B_LEGACY_XF':'1'})
