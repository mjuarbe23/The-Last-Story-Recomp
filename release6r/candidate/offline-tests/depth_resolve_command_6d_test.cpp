// Actual MsaaDepthResolve::resolve commands exercised against a CPU image model.
// No Vulkan driver or shader execution in this test.
#include "tls_vk_live_raster.cpp"
#include <cassert>
#include <random>
using namespace tls_vk_live_raster;
H h(unsigned n){return reinterpret_cast<H>(uintptr_t(n));}
static uint32_t ms[32][32],resolved[32][32];static Rect2 region{};static unsigned phase=0,drawn=0;
static void sync(H,U,U,U,U,const void*,U,const void*,U n,const ImageBarrier* b){assert(n==1&&b->range.aspect==2);if(phase==0){assert(b->image==h(1)&&b->oldLayout==LAYOUT_DEPTH&&b->newLayout==LAYOUT_DEPTH_READ_ONLY);phase=1;}else if(phase==1){assert(b->image==h(2)&&b->oldLayout==LAYOUT_DEPTH&&b->newLayout==LAYOUT_DEPTH);phase=2;}else{assert(phase==8&&b->image==h(1)&&b->oldLayout==LAYOUT_DEPTH_READ_ONLY&&b->newLayout==LAYOUT_DEPTH);phase=0;}}
static void begin(H,const RenderPassBegin* p,U){assert(phase==2);region=p->area;assert(region.e.w&&region.e.h&&region.o.x>=0&&region.o.y>=0&&region.o.x+region.e.w<=32&&region.o.y+region.e.h<=32);phase=3;}
static void bind(H,U,H){assert(phase==3);phase=4;}
static void scissors(H,U,U,const Rect2* r){assert(phase==4&&r->o.x==region.o.x&&r->o.y==region.o.y&&r->e.w==region.e.w&&r->e.h==region.e.h);phase=5;}
static void desc(H,U,H,U,U,const H*,U,const U*){assert(phase==5);phase=6;}
static void draw(H,U n,U inst,U first,U fi){assert(phase==6&&n==3&&inst==1&&!first&&!fi);for(unsigned y=region.o.y;y<region.o.y+region.e.h;++y)for(unsigned x=region.o.x;x<region.o.x+region.e.w;++x)resolved[y][x]=ms[y][x];++drawn;phase=7;}
static void end(H){assert(phase==7);phase=8;}
static void destroy(H,H,const void*){}
static void* dev(H,const char* n){
#define M(name,f) if(!std::strcmp(n,name))return reinterpret_cast<void*>(f)
 M("vkCmdPipelineBarrier",sync);M("vkCmdBeginRenderPass",begin);M("vkCmdBindPipeline",bind);M("vkCmdSetScissor",scissors);M("vkCmdBindDescriptorSets",desc);M("vkCmdDraw",draw);M("vkCmdEndRenderPass",end);if(!std::strncmp(n,"vkDestroy",9)||!std::strcmp(n,"vkFreeMemory"))return reinterpret_cast<void*>(destroy);return nullptr;
#undef M
}
static void* inst(H,const char* n){return !std::strcmp(n,"vkGetDeviceProcAddr")?reinterpret_cast<void*>(dev):nullptr;}
int main(){Api api{h(9),h(9),h(9),{},inst};Res res(api);res.msDepth=h(1);res.depth=h(2);MsaaDepthResolve depth(api,32,32);depth.cache_enabled=true;depth.exact_coverage=true;
 auto write=[&](Rect2 r,uint32_t v){for(unsigned y=r.o.y;y<r.o.y+r.e.h;++y)for(unsigned x=r.o.x;x<r.o.x+r.e.w;++x)ms[y][x]=v;depth.mark_write(r);};
 auto check=[&](Rect2 r,MsaaDepthResolve::Consumer c){depth.resolve(h(9),res,r,c);assert(phase==0);for(unsigned y=r.o.y;y<r.o.y+r.e.h;++y)for(unsigned x=r.o.x;x<r.o.x+r.e.w;++x)assert(ms[y][x]==resolved[y][x]);};
 const Rect2 all{{0,0},{32,32}};write(all,1);check(all,MsaaDepthResolve::Ssao);write({{0,0},{8,32}},2);check(all,MsaaDepthResolve::Shadow);assert(depth.partial_calls==1&&depth.pixels==1280);check(all,MsaaDepthResolve::DepthCopy);assert(depth.calls==2&&depth.cache_hits==1);
 std::mt19937 rng(42);for(unsigned i=0;i<50000;++i){int x=rng()%32,y=rng()%32;Rect2 r{{x,y},{U(1+rng()%(32-x)),U(1+rng()%(32-y))}};if(rng()%2)write(r,i+3);else check(r,MsaaDepthResolve::Consumer(i%5));}
 assert(drawn==depth.calls&&depth.partial_calls>1&&depth.cache_hits>1);printf("PASS actual resolve command sequence, 50000 mixed writes/requests; calls=%llu partial=%llu hits=%llu avoided_pixels=%llu\n",(unsigned long long)depth.calls,(unsigned long long)depth.partial_calls,(unsigned long long)depth.cache_hits,(unsigned long long)depth.avoided_pixels);
 depth.exact_coverage=false;depth.valid_count=0;write(all,100000);check(all,MsaaDepthResolve::Ssao);write({{0,0},{8,32}},100001);auto before=depth.pixels;check(all,MsaaDepthResolve::Shadow);assert(depth.pixels-before==1024);puts("PASS original full-region fallback");res.msDepth=res.depth=nullptr;}
