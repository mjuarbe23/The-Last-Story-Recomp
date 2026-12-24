#!/usr/bin/env python3
"""Exercise actual SSAO record commands with mock Vulkan, plus source parity."""
from pathlib import Path
import tempfile, subprocess, sys
root=Path(__file__).resolve().parents[1]; rt=root/'source/wiikit/runtime';sys.path.insert(0,str(root))
import compile_spirv
compile_spirv.verify_ssao_sources()
fixture=r'''
#include "tls_vk_live_raster.cpp"
#include <cassert>
using namespace tls_vk_live_raster;
H handle(unsigned n){return reinterpret_cast<H>(uintptr_t(n));}
unsigned phase=0,draws=0,copies=0,barriers=0,half=0,ended=0,active=0,local_half=0;bool repeat=false;int mode=2;
static void sync(H,U,U,U,U,const void*,U,const void*,U count,const ImageBarrier* b){assert(count==1);++barriers;if(b->range.aspect==2){assert(b->image==handle(20)||b->image==handle(21));}else{assert(b->image==handle(30)||b->image==handle(31));}}
static void copy(H,H src,U sl,H dst,U dl,U count,const void* data){assert(src==handle(20)&&dst==handle(21)&&sl==6&&dl==7&&count==1);struct Region{SubLayers src;Offset3 so;SubLayers dst;Offset3 d;Extent3 e;};auto r=static_cast<const Region*>(data);assert(r->src.aspect==2&&r->dst.aspect==2&&r->e.w==1280&&r->e.h==1056);++copies;local_half=0;}
static void begin(H,const RenderPassBegin* p,U){assert(!active&&p->area.e.w==640&&p->area.e.h==528);active=1;++half;++local_half;}
static void end(H){assert(active==1&&phase==6);active=0;phase=0;++ended;}
static void viewport(H,U f,U n,const Viewport* v){assert(!phase&&f==0&&n==1&&v->width==(active?640:1280)&&v->height==(active?528:1056));phase=1;}
static void scissor(H,U,U,const Rect2* s){assert(phase==1&&s->e.w==(active?640:1280)&&s->e.h==(active?528:1056));phase=2;}
static void bind(H,U,H p){assert(phase==2&&p==handle(active?40+(local_half-1)%2:mode>=3?43:42));phase=3;}
static void desc(H,U,H,U,U,const H* set,U offsets,const U*){assert(phase==3&&!offsets&&*set==handle(active?50+(local_half-1)%2:mode==3?51:mode==5?50:52));phase=4;}
static void push(H,H,U stage,U off,U n,const void* p){assert(phase==4&&stage==16&&!off);if(active&&local_half%2){auto a=static_cast<const SsaoGpu::AoPush*>(p);assert(n==64&&a->viewport[0]==.125f&&a->viewport[3]==.75f&&a->a[0]==1&&a->b[0]==5&&a->sign[0]==9&&a->inv[0]==1.f/640);}else if(active){auto f=static_cast<const SsaoGpu::FilterPush*>(p);assert(n==48&&f->viewport[0]==.125f&&f->viewport[3]==.75f&&f->b[0]==5&&f->inv[1]==1.f/528);}else{auto b=static_cast<const SsaoGpu::BlendPush*>(p);assert(n==48&&b->viewport[0]==.125f&&b->viewport[3]==.75f&&b->mode==mode&&b->b[0]==5&&b->inv[0]==1.f/1280);}phase=5;}
static void draw(H,U n,U inst,U first,U fi){assert(phase==5&&n==3&&inst==1&&!first&&!fi);++draws;phase=active?6:0;}
static void destroy(H,H,const void*){}
static void* device(H,const char* name){
#define M(n,f) if(std::strcmp(name,n)==0)return reinterpret_cast<void*>(f)
 M("vkCmdPipelineBarrier",sync);M("vkCmdCopyImage",copy);M("vkCmdBeginRenderPass",begin);M("vkCmdEndRenderPass",end);M("vkCmdSetViewport",viewport);M("vkCmdSetScissor",scissor);M("vkCmdBindPipeline",bind);M("vkCmdBindDescriptorSets",desc);M("vkCmdPushConstants",push);M("vkCmdDraw",draw);if(std::strncmp(name,"vkDestroy",9)==0||std::strcmp(name,"vkFreeMemory")==0)return reinterpret_cast<void*>(destroy);return nullptr;
#undef M
}
static void* inst(H,const char* name){return std::strcmp(name,"vkGetDeviceProcAddr")==0?reinterpret_cast<void*>(device):nullptr;}
int main(){Api api{handle(1),handle(1),handle(1),{},inst};Res res(api);res.depth=handle(20);SsaoGpu ao(api,1280,1056,4,2);ao.depth=handle(21);ao.pipelines={handle(40),handle(41),handle(42)};ao.sets={handle(50),handle(51),handle(52)};ao.debug_pipeline=handle(43);for(unsigned i=0;i<2;++i)ao.targets[i].image=handle(30+i);std::array<float,10> cam{1,2,3,4,5,6,7,8,9,10};std::array<float,4> rect{.125f,.1f,.75f,.75f};
for(unsigned i=0;i<3;++i){ao.snapshot(handle(1),res);ao.prepare(handle(1),cam,rect);ao.composite(handle(1),cam,rect);assert(ao.snapped&&ao.targets[0].ready&&ao.targets[1].ready&&!phase);}
assert(copies==3&&half==6&&ended==6&&draws==9&&barriers==24);mode=1;ao.mode=1;ao.snapshot(handle(1),res);ao.prepare(handle(1),cam,rect);ao.composite(handle(1),cam,rect);assert(copies==4&&half==6&&draws==10&&barriers==28);// Depth-only mode requires no AO targets, and binds the depth-only set.
mode=5;ao.mode=5;ao.snapshot(handle(1),res);ao.prepare(handle(1),cam,rect);ao.composite(handle(1),cam,rect);assert(copies==5&&half==6&&draws==11&&barriers==32);
// Raw mode records only the first half-res pass and reads the raw texture.
mode=3;ao.mode=3;ao.snapshot(handle(1),res);ao.prepare(handle(1),cam,rect);ao.composite(handle(1),cam,rect);assert(copies==6&&half==7&&draws==13&&barriers==38);
// Filtered uses both passes.
mode=4;ao.mode=4;ao.snapshot(handle(1),res);ao.prepare(handle(1),cam,rect);ao.composite(handle(1),cam,rect);assert(copies==7&&half==9&&draws==16&&barriers==46);
// Back to normal: both passes and the multiply pipeline must be restored.
mode=2;ao.mode=2;ao.snapshot(handle(1),res);ao.prepare(handle(1),cam,rect);ao.composite(handle(1),cam,rect);assert(copies==8&&half==11&&draws==19&&barriers==54);
res.depth=nullptr;puts("PASS: SSAO depth snapshot, repeated image transitions, exact push constants, half-resolution passes and RGB composite command sequence (mock Vulkan)");}
'''
with tempfile.TemporaryDirectory() as tmp:
 d=Path(tmp); names=['vert','frag','mask_frag','msaa_depth','bloom_frag','dof_vert','dof_frag','gx_line','gx_point','utility_vert','utility_fxaa','utility_cas','utility_easu','utility_rcas','utility_smaa_edge','utility_smaa_weight','utility_smaa_blend','ssao_ao','ssao_filter','ssao_blend','shadow_light','shadow_depth','shadow_receiver','shadow_overlay']; (d/'tls_vk_efb_copy_spirv.hpp').write_text('#pragma once\n#include <array>\n#include <cstdint>\nnamespace tls_vk_efb_copy_spirv {\n'+''.join('inline constexpr std::array<uint32_t,1> '+n+'={0};\n' for n in names)+'}\n'); (d/'test.cpp').write_text(fixture)
 subprocess.run(['g++','-std=c++17','-O0','-g','-fsanitize=address,undefined','-fno-omit-frame-pointer','-ffunction-sections','-fdata-sections','-Wl,--gc-sections','-no-pie','-I',str(d),'-I',str(rt),str(d/'test.cpp'),'-o',str(d/'test')],check=True); subprocess.run([str(d/'test')],check=True)
