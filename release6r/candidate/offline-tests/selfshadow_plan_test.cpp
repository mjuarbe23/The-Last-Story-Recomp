#include "tls_graphics_selfshadow_shaders.hpp"
#include <cassert>
#include <cstdio>
using namespace tls_graphics::shadow;
static void set(std::array<uint32_t,0x1058>& xf,unsigned i,float f){std::memcpy(&xf[i],&f,4);}
int main(){
 std::array<uint32_t,256> bp{}; std::array<uint32_t,0x1058> xf{}; std::array<uint64_t,8> maps{};
 bp[0x40]=0x11;bp[0x41]=8;xf[0x1009]=1;xf[0x100e]=6;
 set(xf,0x101a,320);set(xf,0x101b,264);set(xf,0x101d,320);set(xf,0x101e,264);
 set(xf,0x101c,16777216);set(xf,0x1020,1);set(xf,0x1022,1);set(xf,0x1024,-.5);set(xf,0x60a,10);set(xf,0x60b,10);set(xf,0x60c,10);
 for(int m:{0,12}){set(xf,m,1);set(xf,m+5,1);set(xf,m+10,1);set(xf,m+11,-10);}
 const uint32_t n=30;std::vector<uint8_t> rec(4+n*sizeof(GVtx));std::memcpy(rec.data(),&n,4);
 for(unsigned i=0;i<n;++i){GVtx v{};v.pos[0]=float(i%3)*.1f;v.pos[1]=float(i%5)*.1f;v.pos[2]=float(i%7)*.1f;v.mtx[0]=i%2?3:0;std::memcpy(rec.data()+4+i*sizeof(v),&v,sizeof(v));}
 Capture c;auto draw=[&](uint8_t flags=VTX_COL0|VTX_NRM){c.capture(0x90,flags,rec.data(),1,bp.data(),xf.data(),1,maps.data());};
 auto frame=[&](bool thp=false,int scale=1){return c.finish_xfb(0,0,640,528,640*scale,528*scale,scale,thp);};
 for(int scale=1;scale<=6;scale++){for(int i=0;i<4;++i)draw();auto p=frame(false,scale);assert(p.groups.size()==1&&p.vertices.size()==120);auto g=p.groups[0];assert(g.begin==0&&g.end==120&&g.draw_count==4);assert(g.biasWorld>=.008f&&g.biasWorld<=.25f);auto u=parameters(p,g,scale,1);assert(u[9]==.16f&&u[16]==.00015f&&u[7]==1.f/640.f);assert(frame().groups.empty());}
 for(int i=0;i<4;++i)draw();assert(frame(true).groups.empty());assert(frame().groups.empty());
 for(int i=0;i<3;++i)draw();assert(frame().groups.empty());
 for(int i=0;i<2;++i)draw();draw(0);for(int i=0;i<2;++i)draw();assert(frame().groups.empty());
 maps[0]=1ull<<32;for(int i=0;i<4;++i)draw();assert(frame().groups.empty());maps[0]=0;
 for(int i=0;i<9000;++i)draw();assert(frame().groups.empty());for(int i=0;i<4;++i)draw();assert(frame().groups.size()==1);
 for(int i=0;i<4;++i)draw();assert(c.finish_xfb(1,0,640,528,640,528,1,false).groups.empty());assert(frame().groups.empty());
 puts("PASS: self-shadow v3 bounded original geometry grouping, light parameters, six scales, THP skip, state separation, EFB exclusion, overflow and reset");
}
