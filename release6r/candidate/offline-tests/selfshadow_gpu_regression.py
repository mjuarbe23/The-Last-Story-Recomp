#!/usr/bin/env python3
"""Actual native self-shadow pipeline and command-recording code; mocked Vulkan, no pixel claims."""
from pathlib import Path
import tempfile,subprocess,sys
root=Path(__file__).resolve().parents[1];rt=root/'source/wiikit/runtime';sys.path.insert(0,str(root))
import compile_spirv
compile_spirv.verify_selfshadow_sources()
fixture=r'''
#include "tls_vk_live_raster.cpp"
#include <cassert>
using namespace tls_vk_live_raster;
H handle(unsigned n){return reinterpret_cast<H>(uintptr_t(n));}
unsigned pipelines=0,copies=0,draws=0,passes=0,ended=0,barriers=0,active=0,step=0;
std::array<unsigned char,4096> staging{};std::vector<unsigned> order;
static R create_pipeline(H,H,U n,const GraphicsPipeline* p,const void*,H* out){
 assert(n==1&&p->stages==2&&p->vertex->bindings[0].stride==28&&p->assembly->topology==3);
 auto ds=static_cast<const DepthStencilInfo*>(p->depth);assert(ds->test==1);
 unsigned i=pipelines++;assert(i<3);assert(p->vertex->attribCount==(i?4:1));
 assert(ds->write==(i==2?0:1)&&ds->compare==(i==2?2:1));
 if(i==0)assert(p->blend->attachmentCount==0&&p->pass==handle(40));
 else{assert(p->blend->attachmentCount==1&&p->pass==handle(41));auto a=p->blend->attachments;assert(a->mask==(i==2?7:0)&&a->blend==(i==2?1:0));if(i==2)assert(a->srcColor==6&&a->dstColor==7&&a->srcAlpha==0&&a->dstAlpha==1);}
 *out=handle(50+i);return 0;
}
static R map(H,H mem,Sz off,Sz size,U,void** p){assert(mem==handle(31)&&off==0&&size<=staging.size());*p=staging.data();return 0;}
static void unmap(H,H mem){assert(mem==handle(31));}
static void sync(H,U,U,U,U,const void*,U,const void*,U n,const ImageBarrier* b){assert(n==1&&!active);++barriers;
 if(b->image==handle(20))assert(b->range.aspect==1);
 else{assert(b->image==handle(21)||b->image==handle(22)||b->image==handle(23));assert(b->range.aspect==2);}
}
struct Copy{SubLayers src;Offset3 so;SubLayers dst;Offset3 d;Extent3 extent;};
static void copy(H,H src,U sl,H dst,U dl,U n,const Copy* r){assert(!active&&src==handle(10)&&dst==handle(20)&&sl==6&&dl==7&&n==1);assert(r->so.x==14&&r->so.y==22&&r->d.x==14&&r->d.y==22&&r->extent.w==600&&r->extent.h==400);++copies;}
static void begin(H,const RenderPassBegin* p,U){assert(!active&&step==0);active=p->pass==handle(40)?1:2;++passes;
 if(active==1){assert(p->frame==handle(42)&&p->area.e.w==1024&&p->area.e.h==1024&&p->clearCount==1&&p->clears[0].rgba[0]==1);}
 else{assert(p->pass==handle(41)&&p->frame==handle(43)&&p->area.o.x==14&&p->area.o.y==22&&p->area.e.w==600&&p->area.e.h==400&&p->clearCount==2&&p->clears[1].rgba[0]==1);}}
static void end(H){assert(active&&step==0);active=0;++ended;}
static void viewport(H,U first,U count,const Viewport* v){assert(active&&first==0&&count==1);assert(v->width==(active==1?1024:600)&&v->height==(active==1?1024:400));assert(v->x==(active==1?0:14)&&v->y==(active==1?0:22));}
static void scissor(H,U,U,const Rect2* r){assert(active&&r->e.w==(active==1?1024:600));}
static void bind(H,U,H p){assert(active&&!step);unsigned i=unsigned(reinterpret_cast<uintptr_t>(p))-50;assert(i<3&&((i==0)==(active==1)));order.push_back(i);step=1;}
static void desc(H,U,H layout,U first,U n,const H* set,U offsets,const U*){assert(step==1&&order.back()==2&&layout==handle(60)&&!first&&n==1&&*set==handle(61)&&!offsets);}
static void push(H,H layout,U stage,U off,U size,const void* raw){assert(step==1&&layout==handle(60)&&stage==17&&!off&&size==68);const float* p=static_cast<const float*>(raw);assert(p[5]==7&&p[6]==11&&p[7]==1.f/300&&p[8]==1.f/200&&p[9]==.16f&&p[14]==0&&p[15]==0&&p[16]==.00015f);step=2;}
static void vertex(H,U first,U n,const H* b,const Sz* off){assert(step==2&&!first&&n==1&&*b==handle(30)&&!*off);step=3;}
static void draw(H,U n,U instances,U first,U fi){assert(step==3&&n==30&&instances==1&&!fi&&(first==0||first==30));++draws;step=0;}
static void destroy(H,H,const void*){}
static void* device(H,const char* name){
#define M(n,f) if(std::strcmp(name,n)==0)return reinterpret_cast<void*>(f)
 M("vkCreateGraphicsPipelines",create_pipeline);M("vkMapMemory",map);M("vkUnmapMemory",unmap);M("vkCmdPipelineBarrier",sync);M("vkCmdCopyImage",copy);M("vkCmdBeginRenderPass",begin);M("vkCmdEndRenderPass",end);M("vkCmdSetViewport",viewport);M("vkCmdSetScissor",scissor);M("vkCmdBindPipeline",bind);M("vkCmdBindDescriptorSets",desc);M("vkCmdPushConstants",push);M("vkCmdBindVertexBuffers",vertex);M("vkCmdDraw",draw);if(std::strncmp(name,"vkDestroy",9)==0||std::strcmp(name,"vkFreeMemory")==0)return reinterpret_cast<void*>(destroy);return nullptr;
#undef M
}
static void* inst(H,const char* name){return std::strcmp(name,"vkGetDeviceProcAddr")==0?reinterpret_cast<void*>(device):nullptr;}
int main(){Api api{handle(1),handle(1),handle(1),{},inst};Res res(api);res.output=handle(10);res.depth=handle(21);SelfShadowGpu sh(api,1280,1056,2);sh.output=handle(20);sh.receiverDepth=handle(22);sh.lightDepth=handle(23);sh.vertex=handle(30);sh.vertexMem=handle(31);sh.lightPass=handle(40);sh.receiverPass=handle(41);sh.lightFrame=handle(42);sh.receiverFrame=handle(43);sh.layout=handle(60);sh.set=handle(61);for(unsigned i=0;i<3;++i)sh.pipelines[i]=sh.pipeline(i);
 tls_graphics::shadow::Plan p;p.copy_x=7;p.copy_y=11;p.copy_w=300;p.copy_h=200;p.vertices.resize(60);p.groups={{0,30,4,{0,0,1},0,0,1,2,1,.01f},{30,60,4,{0,1,0},0,0,1,2,1,.01f}};
 for(int i=0;i<3;++i)assert(sh.record(handle(1),res,p)==handle(20));
 assert(copies==3&&draws==18&&passes==12&&ended==12&&barriers==36);assert(order.size()==18);for(size_t i=0;i<order.size();++i)assert(order[i]==i%3);
 auto bad=p;bad.groups[0].end=61;try{sh.record(handle(1),res,bad);assert(false);}catch(const std::runtime_error&){}assert(copies==3);
 res.output=res.depth=nullptr;puts("PASS: three self-shadow pipeline states, 18 actual draw recordings, repeated light/receiver depth transitions, cropped XFB copy, exact uniforms, RGB-only overlay and invalid plan rejection (mock Vulkan)");}
'''
with tempfile.TemporaryDirectory() as tmp:
 d=Path(tmp);names=['vert','frag','mask_frag','msaa_depth','bloom_frag','dof_vert','dof_frag','gx_line','gx_point','utility_vert','utility_fxaa','utility_cas','utility_easu','utility_rcas','utility_smaa_edge','utility_smaa_weight','utility_smaa_blend','ssao_ao','ssao_filter','ssao_blend','shadow_light','shadow_depth','shadow_receiver','shadow_overlay'];(d/'tls_vk_efb_copy_spirv.hpp').write_text('#pragma once\n#include <array>\n#include <cstdint>\nnamespace tls_vk_efb_copy_spirv {\n'+''.join('inline constexpr std::array<uint32_t,1> '+n+'={0};\n' for n in names)+'}\n');(d/'test.cpp').write_text(fixture)
 subprocess.run(['g++','-std=c++17','-O0','-g','-fsanitize=address,undefined','-fno-omit-frame-pointer','-ffunction-sections','-fdata-sections','-Wl,--gc-sections','-no-pie','-I',str(d),'-I',str(rt),str(d/'test.cpp'),'-o',str(d/'test')],check=True)
 subprocess.run([str(d/'test')],check=True)
