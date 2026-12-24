#include "tls_vk_runtime_shaders.hpp"
#include "tls_graphics_scene_guard.hpp"
#include "tls_vk_pipeline_recipes.hpp"
#include <cassert>
#include <array>
#include <atomic>
#include <cstdio>
using namespace tls_vk_runtime_shaders;
void gx_shader_gen(const uint32_t*,const uint32_t*,uint8_t,std::string&,std::string&);
std::atomic<unsigned> verts{0},frags{0};
std::atomic<bool> release_job{false};
std::vector<uint32_t> compiler(const std::string&,const char* stage,uint16_t){
    while(!release_job.load())std::this_thread::yield();
    if(std::string(stage)=="vert")++verts;else ++frags;
    return {0x07230203,0x10000,0,1,0,0x10000};
}
int main(){
 std::array<uint32_t,256> bp{};std::array<uint32_t,0x1058> xf{};
 std::string vs,fs;gx_shader_gen(bp.data(),xf.data(),0,vs,fs);
 Cache c;
 // All IDs must be returned while the first compiler is blocked.
 auto a=c.resolve_deferred("a",vs,fs,compiler);
 auto b=c.resolve_deferred("b",vs,fs+"\n// fragment b",compiler);
 auto d=c.resolve_deferred("d",vs+"\n// vertex d",fs+"\n// fragment b",compiler);
 assert(a==88&&b==89&&d==90&&c.pending(a)&&c.pending(b)&&c.pending(d));
 assert(!c.poll_ready(a)&&c.resolve_deferred("alias",vs,fs,compiler)==a);
 release_job=true;
 assert(valid_binary(c.ready(d)->fs)&&valid_binary(c.ready(a)->vs)&&valid_binary(c.ready(b)->fs));
 assert(verts==2&&frags==2&&!c.pending(a)&&!c.pending(b)&&!c.pending(d));
 puts("PASS: multiple exact queued pairs return before blocked compiler; in-flight stage dedup; out-of-order join; alias and publication");
 using namespace tls_graphics;using A=SsaoSceneGuard::Action;
 auto set=[&](size_t n,float f){std::memcpy(&xf[n],&f,4);};
 set(0x1020,1);set(0x1022,1);set(0x1025,1);set(0x101c,16777216.f);set(0x101a,1);set(0x101b,-1);
 auto frame=[&](SsaoSceneGuard& guard,bool redraw,bool movie,bool marker){
   xf[0x1026]=0;
   for(int i=0;i<20;++i)assert(guard.before_draw(0x10,0,xf.data(),false)==A::None);
   xf[0x1026]=1;
   auto snap=guard.before_draw(0,0,xf.data(),movie);
   if(snap==A::Snapshot)guard.snapshot_succeeded();
   guard.clear();guard.clear();guard.clear();
   if(marker){auto a=guard.before_draw(0xe,0x4b9,xf.data(),movie);if(a==A::Composite)guard.composite_succeeded();}
   if(redraw){xf[0x1026]=0;guard.before_draw(0x10,0,xf.data(),false);}
   guard.next_xfb();
 };
 SsaoSceneGuard native,gl;native.recover_native=true;
 frame(native,true,false,true);frame(gl,true,false,true);
 assert(native.suspicious&&gl.suspicious);
 for(unsigned i=0;i<59;++i){frame(native,false,false,true);frame(gl,false,false,true);}
 assert(native.suspicious&&native.clean_frames==59);
 frame(native,false,true,true);assert(native.suspicious&&native.clean_frames==0);
 for(unsigned i=0;i<59;++i)frame(native,false,false,true);
 frame(native,true,false,true);assert(native.suspicious&&native.clean_frames==0);
 for(unsigned i=0;i<60;++i){frame(native,false,false,true);frame(gl,false,false,true);}
 assert(!native.suspicious&&native.recoveries==1&&gl.suspicious);
 frame(native,true,false,true);assert(native.suspicious);
 puts("PASS: Vulkan-only 60 clean XFB recovery; THP/late redraw reset quarantine; GL sticky behavior preserved");
 using namespace tls_vk_recipes;
 Book book;auto key=State::make(0,false,false,0,0,3).key();
 for(unsigned i=0;i<1600;++i)assert(book.remember(std::string("vs")+char(0)+"fs"+std::to_string(i),key));
 assert(book.size()==1600&&book.groups().size()==1600);
 assert(book.rejection("bad",key)&&book.rejection(std::string("v")+char(0)+"f",0xffffffff));
 assert(decode(encode(book)).size()==1600);
 puts("PASS: >1024 exact recipe groups persisted and restored; invalid-state/source rejection");
 using namespace tls_6e_trace;
 assert(start(default_detail,false));
 // A synthetic multi-hour replay: early full records, 30M ignored marks and
 // 432K unique presentations, plus important shader spans late in the run.
 for(unsigned i=0;i<1048576;++i)mark("ordinary",i);
 for(unsigned i=0;i<432000;++i){
    for(unsigned j=0;j<70;++j)span("ordinary",i,0,j);
    mark("xfb_unique_present",i);
    if(i%300==0)span("6f_pipeline_foreground",i,10000);
 }
 assert(present_cursor==432000&&cursor==1048576+1440&&filtered==432000ull*70);
 assert(records[detail_capacity+431999].ready&&records[detail_capacity+431999].a==431999);
 assert(records[1048576+1439].ready);
 enabled=false; // no 100-MB CSV from synthetic host test
 puts("PASS: 30.24M filtered events; all 432,000 presents and 1,440 late pipeline events retained");
}
