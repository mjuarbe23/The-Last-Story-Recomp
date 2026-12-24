#include "tls_vk_draw_prepare.hpp"
#include <cassert>
#include <random>
#include <cstdio>
int main(){std::mt19937 rng(0x6b4);std::array<uint32_t,64> camera{};
 auto f=[&](int i,float x){std::memcpy(&camera[i],&x,4);};
 for(unsigned i=0;i<20000;++i){tls_gx_shared::DrawRange r{};r.bp_scissor_tl=rng()&0x7fffff;r.bp_scissor_br=rng()&0x7fffff;r.bp_scissor_offset=rng()&0xfffff;int scale=1+rng()%6;
 f(0x1a,i%11?320.f:0.f);f(0x1b,-224.f);f(0x1d,662.f);f(0x1e,566.f);
 for(bool native:{false,true}){auto out=tls_vk_draw_prepare::prepare(r,camera.data(),scale,528*scale,native);
 auto signed10=[](unsigned n){int x=n&1023;return x>=512?x-1024:x;};int ox=signed10(r.bp_scissor_offset)*2,oy=signed10(r.bp_scissor_offset>>10)*2;
 int x0=std::clamp(int(r.bp_scissor_tl>>12&2047)-ox,0,640)*scale,y0=std::clamp(int(r.bp_scissor_tl&2047)-oy,0,528)*scale;
 int x1=std::clamp(int(r.bp_scissor_br>>12&2047)-ox+1,0,640)*scale,y1=std::clamp(int(r.bp_scissor_br&2047)-oy+1,0,528)*scale;
 bool nonempty=x1>x0&&y1>y0;assert(out.nonempty==nonempty);
 if(!nonempty)continue;
 assert(out.x==x0&&out.y==(native?y0:528*scale-y1)&&out.w==x1-x0&&out.h==y1-y0);
 assert(out.viewport_valid==(native&&i%11!=0));if(out.viewport_valid){assert(out.viewport.x==342.f-ox&&out.viewport.y==342.f-oy&&out.viewport.width==640.f&&out.viewport.height==448.f);}
 }}puts("PASS: 40000 native/legacy scissor and viewport cases compared to independent original formulas");}
