#!/usr/bin/env python3
"""Actual common scene-pass command recorder with mock Vulkan; original GLSL source and lineage parity."""
from pathlib import Path
import subprocess, tempfile, sys
root=Path(__file__).resolve().parents[1]; rt=root/'source/wiikit/runtime'
sys.path.insert(0,str(root));import compile_spirv
compile_spirv.verify_bloom_source();compile_spirv.verify_dof_sources()
fixture=r'''
#include "tls_vk_live_raster.cpp"
#include <cassert>
using namespace tls_vk_live_raster;
namespace bl=tls_graphics::bloom;
namespace df=tls_graphics::dof;
static H h(unsigned n){return reinterpret_cast<H>(uintptr_t(n));}
static unsigned step=0,passes=0,allocated=0,reset_count=0;
static bool use_dof=false,reused=false;
static int W=320,Ht=224,scale=1,radius=5;
static float gain=.75f;
static H set{};
static void sync(H cmd,U src,U dst,U,U mc,const void*,U bc,const void*,U ic,const ImageBarrier* b){
 assert(cmd==h(1)&&mc==0&&bc==0&&ic==1&&b->range.aspect==1&&b->image==h(10+(passes%2)));
 if(step==0){assert(b->oldLayout==(reused?LAYOUT_SHADER:LAYOUT_UNDEF)&&b->newLayout==LAYOUT_COLOR&&src==(reused?FRAGMENT_STAGE:TOP)&&dst==COLOR_STAGE);step=1;}
 else {assert(step==11&&b->oldLayout==LAYOUT_COLOR&&b->newLayout==LAYOUT_SHADER&&src==COLOR_STAGE&&dst==FRAGMENT_STAGE);step=0;++passes;}
}
static R allocate(H,const DescAlloc* a,H* out){assert(step==1&&a->pool==h(2)&&a->count==1);*out=set=h(100+(++allocated));step=2;return 0;}
static void update(H,U n,const DescWrite* w,U,const void*){assert(step==2&&n==1&&w->set==set&&w->images->view==((passes%2)?h(20):h(30))&&w->images->sampler==((passes%2||use_dof)?h(4):h(5)));step=3;}
static void begin(H,const RenderPassBegin* b,U){assert(step==3&&b->frame==h(40+(passes%2))&&b->area.e.w==unsigned(W)&&b->area.e.h==unsigned(Ht));step=4;}
static void viewport(H,U first,U n,const Viewport* v){assert(step==4&&!first&&n==1&&v->width==W&&v->height==Ht);step=5;}
static void scissor(H,U first,U n,const Rect2* r){assert(step==5&&!first&&n==1&&r->e.w==unsigned(W)&&r->e.h==unsigned(Ht));step=6;}
static void pipeline(H,U point,H p){assert(step==6&&!point&&p==h(6));step=7;}
static void bind(H,U point,H layout,U first,U n,const H* s,U offsets,const U*){assert(step==7&&!point&&layout==h(7)&&!first&&n==1&&*s==set&&!offsets);step=8;}
static void push(H,H layout,U stage,U offset,U size,const void* data){assert(step==8&&layout==h(7)&&stage==16&&!offset);int32_t axis[2];std::memcpy(axis,data,8);assert(axis[0]==int(!(passes%2))&&axis[1]==int(passes%2));if(use_dof){float px;std::memcpy(&px,(const char*)data+8,4);assert(size==12&&px==0.60f*scale);}else{auto p=static_cast<const SceneBlurGpu::Push*>(data);assert(size==24&&p->radius==radius&&p->gain==(passes%2?gain:1.f)&&p->output_size[0]==W&&p->output_size[1]==Ht);}step=9;}
static void draw(H,U n,U instances,U first,U inst){assert(step==9&&n==3&&instances==1&&!first&&!inst);step=10;}
static void end(H){assert(step==10);step=11;}
static R reset(H,H pool,U flags){assert(pool==h(2)&&!flags&&step==0);++reset_count;return 0;}
static void destroy(H,H,const void*){}
static void* device(H,const char* name){
#define M(n,f) if(std::strcmp(name,n)==0)return reinterpret_cast<void*>(f)
 M("vkCmdPipelineBarrier",sync);M("vkAllocateDescriptorSets",allocate);M("vkUpdateDescriptorSets",update);M("vkCmdBeginRenderPass",begin);M("vkCmdSetViewport",viewport);M("vkCmdSetScissor",scissor);M("vkCmdBindPipeline",pipeline);M("vkCmdBindDescriptorSets",bind);M("vkCmdPushConstants",push);M("vkCmdDraw",draw);M("vkCmdEndRenderPass",end);M("vkResetDescriptorPool",reset);
 if(std::strncmp(name,"vkDestroy",9)==0||std::strcmp(name,"vkFreeMemory")==0)return reinterpret_cast<void*>(destroy);return nullptr;
#undef M
}
static void* instance(H,const char* name){if(std::strcmp(name,"vkGetDeviceProcAddr")==0)return reinterpret_cast<void*>(device);return nullptr;}
static void recorder(SceneBlurGpu& b){
 W=b.config.width;Ht=b.config.height;scale=b.scale;radius=b.config.radius;use_dof=b.dof;
 b.pool=h(2);b.set_layout=h(3);b.sampler=h(4);b.source_sampler=h(5);b.pipeline=h(6);b.pipe_layout=h(7);b.pass=h(8);
 for(unsigned i=0;i<2;++i)b.target[i]={h(10+i),{},h(20+i),h(40+i),false};
 reused=false;assert(b.record(h(1),h(30),gain)==h(21));assert(step==0&&b.matches==1);
 reused=true;assert(b.record(h(1),h(30),gain)==h(21));assert(step==0&&b.matches==2);
 b.begin_batch();assert(b.matches==0);assert(b.record(h(1),h(30),gain)==h(21));assert(step==0&&b.matches==1);
}
static unsigned old_producer(bl::Registers r,bool s320,bool s80,unsigned prev){
 if(r.depth==15&&r.format==64&&r.blend==0x003118&&r.gen==0x004001&&s320)return 1;
 if(r.depth==15&&r.format==64&&r.blend==0x003219&&r.gen==0x004001&&s80&&prev==1)return 2;
 if(r.depth==15&&r.format==64&&r.blend==0x003438&&r.gen==0x005015&&s80&&(prev==2||prev==3))return prev+1;return 0;
}
static df::Chain chain(uint64_t draw){
 df::Chain c;assert(!c.copy({1,1,640,448},draw,true,false));assert(c.stage==1);assert(!c.copy({2,2,640,448},draw,false,false));assert(c.stage==2);assert(c.copy({3,3,320,224},draw,false,false));assert(c.stage==3);return c;
}
int main(){
 size_t states=0;for(U depth:{0u,15u,16u})for(U format:{0u,64u,65u})for(U blend:{0u,0x3118u,0x3219u,0x3438u,0x3139u})for(U gen:{0u,0x4001u,0x5015u,0x4011u})for(unsigned dims=0;dims<4;++dims)for(unsigned stage=0;stage<6;++stage){bl::Registers r{depth,format,blend,gen};assert(bl::producer(r,dims&1,dims&2,stage)==old_producer(r,dims&1,dims&2,stage));for(unsigned slot=0;slot<8;++slot)assert(bl::composite(r,slot,dims&2,stage)==(slot==0&&blend==0x3139&&depth==15&&gen==0x4011&&format==64&&(dims&2)&&stage==4));++states;}
 bl::Lineage l;l.pending=1;l.copy(5,1,80,56,false);assert(l.stage(5,1)==1);assert(l.stage(5,2)==0);l.pending=2;l.copy(5,2,80,56,false);assert(l.stage(5,1)==0&&l.stage(5,2)==2);l.copy(5,3,320,224,false);assert(!l.stage(5,3));l.pending=4;l.copy(5,4,80,56,false);assert(l.stage(5,4)==4);l.copy(6,5,640,448,true);assert(!l.stage(5,4)&&!l.pending);
 auto c=chain(10);assert(!c.before_draw(11,{{{3,3,320,224},{},{}}}));assert(c.stage==4);assert(!c.copy({4,4,320,224},11,false,false));assert(c.stage==5);assert(!c.before_draw(12,{{{4,4,320,224},{},{}}}));assert(c.stage==6);assert(!c.copy({5,5,320,224},12,false,false));assert(c.stage==7);auto bad=c;assert(!bad.before_draw(13,{{{2,2,640,448},{1,1,640,448},{5,6,320,224}}}));assert(!bad.stage);assert(c.before_draw(13,{{{2,2,640,448},{1,1,640,448},{5,5,320,224}}}));assert(!c.stage);
 auto stale=chain(20);assert(!stale.before_draw(22,{{{3,3,320,224},{},{}}}));assert(!stale.stage);auto xfb=chain(30);xfb.copy({0,4,640,448},30,false,true);assert(!xfb.stage);assert(df::supported_extent(320,224)&&!df::supported_extent(320,100)&&!df::supported_extent(2049,1000));
 Api api{h(1),h(1),h(1),{},instance};SceneBlurGpu high(api,1),ultra(api,2),dof(api,960,672,3);recorder(high);recorder(ultra);recorder(dof);assert(passes==18&&allocated==18&&reset_count==3);
 printf("PASS: %zu original bloom classifier states (all 8 slots), version/frame guards, DoF exact ordered chain + rejection cases, 18 actual utility pass recordings with reuse/pool reset (mock Vulkan)\n",states);
}
'''
with tempfile.TemporaryDirectory() as tmp:
    d=Path(tmp)
    names=['vert','frag','mask_frag','msaa_depth','bloom_frag','dof_vert','dof_frag','gx_line','gx_point','utility_vert','utility_fxaa','utility_cas','utility_easu','utility_rcas','utility_smaa_edge','utility_smaa_weight','utility_smaa_blend','ssao_ao','ssao_filter','ssao_blend','shadow_light','shadow_depth','shadow_receiver','shadow_overlay']
    (d/'tls_vk_efb_copy_spirv.hpp').write_text('#pragma once\n#include <array>\n#include <cstdint>\nnamespace tls_vk_efb_copy_spirv {\n'+''.join('inline constexpr std::array<uint32_t,1> '+n+'={0};\n' for n in names)+'}\n')
    (d/'test.cpp').write_text(fixture)
    subprocess.run(['g++','-std=c++17','-O0','-g','-fsanitize=address,undefined','-fno-omit-frame-pointer','-ffunction-sections','-fdata-sections','-Wl,--gc-sections','-no-pie','-I',str(d),'-I',str(rt),str(d/'test.cpp'),'-o',str(d/'test')],check=True)
    subprocess.run([str(d/'test')],check=True)
