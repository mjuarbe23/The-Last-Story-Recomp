"""Actual retirement bridge, mocked presenter; verifies draw snapshots before retirement."""
from pathlib import Path
import os
import tempfile,subprocess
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
 static inline size_t total=0,batches=0,copies=0;
 static inline std::vector<unsigned> sampled;
 static inline uint64_t last_draw=0,split_ranges=0;
 static inline std::vector<bool> thp_xfb,thp_draw;
 void open(const char*,int,int,bool,bool,bool,int=1){} void close(){} SDL_Window* window()const{return nullptr;}
 void wait(){} void present(uint32_t,uint32_t){} void read_efb(std::vector<uint32_t>&,std::vector<uint32_t>&){}
 void read_copy(uint32_t,int,int,std::vector<uint8_t>&){}
 tls_vk_live_raster::Result frame(const std::vector<float>& p,const std::vector<tls_gx_shared::DrawRange>& ranges,const tls_gx_shared::Stream& gx,const std::vector<tls_gx_shared::EfbEvent>& events,const std::vector<GVtx>& staged,const std::vector<tls_vk_tev::DrawState>& states,bool,const std::vector<uint32_t>& indices,size_t direct=0){
 if(direct)assert(staged.empty()&&direct<=mapped.size());const auto compact=direct?std::vector<GVtx>(mapped.begin(),mapped.begin()+direct):staged;
 std::vector<GVtx> v; for(auto idx:indices){assert(idx<compact.size());v.push_back(compact[idx]);} assert(compact.size()<=indices.size());
 assert(p.empty() && v.size()<=262144 && ranges.size()<=4096 && events.size()<=8192 && ranges.size()==states.size());
 size_t at=0;std::unordered_set<const void*> xf;for(size_t i=0;i<ranges.size();++i){auto& r=ranges[i];auto& s=states[i];if(r.texture_id){auto* tex=gx.find_version(r.texture_id,r.texture_revision);assert(tex);sampled.push_back(tex->rgba.at(0));} assert(r.first_vertex==at && s.first_vertex==at && r.vertex_count==s.vertex_count && s.has_xf());assert(r.logical_draw && r.logical_draw>=last_draw);if(r.logical_draw==last_draw)++split_ranges;last_draw=r.logical_draw;thp_draw.push_back(r.thp_protected);at+=r.vertex_count;xf.insert(s.xf_identity());}
 assert(at==v.size() && xf.size()*sizeof(tls_vk_tev::XFState)<=tls_vk_tev::DrawCapture::MAX_XF_BYTES);
 for(auto& e:events){assert(e.first_vertex<=v.size() && e.serial==copies+1 && e.logical_draw>0);if(e.to_xfb)thp_xfb.push_back(e.thp_protected);++copies;}
 total+=v.size();++batches;tls_vk_live_raster::Result r;r.ok=true;r.vertices=uint32_t(v.size());return r;}
};}
'''
fixture=r'''
using namespace tls_vk_live;using R=tls_vk_native::NativeGxRenderer;
void append(std::vector<uint8_t>& rec,uint32_t n){size_t at=rec.size();rec.resize(at+4+size_t(n)*sizeof(GVtx));std::memcpy(rec.data()+at,&n,4);}
void submit(uint8_t prim,uint32_t n){std::vector<uint8_t> rec;append(rec,n);draw(prim,0,rec.data(),1,0);}
int main(){start_native("stub",640,528,false,false,true);
 std::vector<uint8_t> a(64,17),b(64,29),c(64,43);
 bp(0x28000040); // stage 0 uses regular texture map 0
 auto textured=[&](){std::vector<uint8_t> rec;append(rec,3);draw(0x90,0,rec.data(),1,1);};
 texup(0,1,4,4,1,a.data(),a.size());textured();
 texup(0,1,4,4,1,b.data(),b.size());textured();
 texup(0,2,4,4,1,c.data(),c.size());textured();
 assert(shared_gx.find(1)&&shared_gx.retained_frame_bytes()==64);
 texretire(1); // actual bridge must submit ALL previous draws before erasing ID 1
 assert((R::sampled==std::vector<unsigned>{17,29,43}));
 assert(!shared_gx.find(1)&&shared_gx.find(2)&&shared_gx.retained_frame_bytes()==0);
 assert(native_retired_textures==1);
 texup(0,3,4,4,1,a.data(),a.size());textured();texretire(2);
 assert((R::sampled==std::vector<unsigned>{17,29,43,17}));
 assert(!shared_gx.find(2)&&shared_gx.find(3));
 puts("PASS: actual Vulkan bridge submits prior draw revisions before producer retirement; re-upload visible in later draw");}

'''
with tempfile.TemporaryDirectory() as t:
 d=Path(t);(d/'stub.hpp').write_text(stub);(d/'test.cpp').write_text(s.replace('#include "tls_vk_native_gx_renderer.hpp"','#include "stub.hpp"')+fixture)
 subprocess.run(['g++','-std=c++17','-O0','-g','-DTLS_NATIVE_VULKAN','-fsanitize=address,undefined','-fno-omit-frame-pointer','-ffunction-sections','-fdata-sections','-Wl,--gc-sections','-no-pie','-I',str(rt),str(d/'test.cpp'),str(rt/'gxshader.cpp'),str(rt/'gx_render_commands.cpp'),str(rt/'tls_vk_runtime_shaders.cpp'),'-o',str(d/'test')],check=True)
 subprocess.run([str(d/'test')],check=True,env={**os.environ,'TLS_VK_BATCH_PROFILE':'baseline'})
