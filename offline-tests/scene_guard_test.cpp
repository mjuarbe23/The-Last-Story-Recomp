#include "tls_graphics_scene_guard.hpp"
#include <cassert>
#include <cstdio>
using namespace tls_graphics;
using A=SsaoSceneGuard::Action;
int main(){
 ThpProtection thp;assert(!thp.active());thp.mark();assert(thp.copies==3);
 for(int i=0;i<2;++i){assert(thp.active());thp.finish_xfb();}
 assert(thp.active());thp.finish_xfb();assert(!thp.active());thp.finish_xfb();
 thp.mark();thp.finish_xfb();thp.mark();assert(thp.copies==3);
 std::array<uint32_t,0x1058> xf{};
 auto set=[&](size_t n,float f){std::memcpy(&xf[n],&f,4);};
 auto perspective=[&]{xf[0x1026]=0;};auto ortho=[&]{xf[0x1026]=1;};
 set(0x1020,1);set(0x1022,1);set(0x1025,1);set(0x101c,16777216.f);set(0x101a,1);set(0x101b,-1);
 auto seed=[&](SsaoSceneGuard& g,int count){perspective();for(int i=0;i<count;++i)assert(g.before_draw(0x10,0,xf.data(),false)==A::None);ortho();};
 SsaoSceneGuard g;seed(g,19);assert(g.before_draw(0x0e,0x4b9,xf.data(),false)==A::None);
 g.next_xfb();seed(g,20);assert(g.before_draw(0,0,xf.data(),false)==A::Snapshot);g.snapshot_succeeded();
 g.clear();g.clear();assert(g.before_draw(0xe,0x4b9,xf.data(),false)==A::None);g.clear();
 assert(g.before_draw(0xe,0x4b8,xf.data(),false)==A::None);
 assert(g.before_draw(0xe,0x4b9,xf.data(),true)==A::None);
 assert(g.before_draw(0xe,0x4b9,xf.data(),false)==A::Composite);g.composite_succeeded();
 assert(g.before_draw(0xe,0x4b9,xf.data(),false)==A::None);
 perspective();g.before_draw(0x10,0,xf.data(),false);assert(g.redraws==1);g.next_xfb();assert(g.suspicious);
 seed(g,20);assert(g.before_draw(0,0,xf.data(),false)==A::None);
 SsaoSceneGuard movie;seed(movie,20);assert(movie.before_draw(0,0,xf.data(),true)==A::None);
 movie.clear();movie.clear();movie.clear();assert(movie.before_draw(0xe,0x4b9,xf.data(),true)==A::None);
 SsaoSceneGuard failed;seed(failed,20);assert(failed.before_draw(0,0,xf.data(),false)==A::Snapshot);
 failed.clear();failed.clear();failed.clear();assert(failed.before_draw(0xe,0x4b9,xf.data(),false)==A::None);
 puts("PASS: three-XFB THP window, retrigger, SSAO camera threshold, exact HUD boundary, clear count, one composite, late redraw and THP protection");
}
