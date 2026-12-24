#!/usr/bin/env python3
"""CPU policy, real raster C++ syntax and actual depth resolve recorder under mocked Vulkan dispatch.
No SPIR-V is executed; placeholder arrays exist only in a temporary directory.
"""
from pathlib import Path
import subprocess,tempfile,sys
root=Path(__file__).resolve().parents[1]; rt=root/'source/wiikit/runtime'
sys.path.insert(0,str(root))
import compile_spirv
compile_spirv.verify_msaa_source()
fixture=r'''
#include "tls_vk_live_raster.cpp"
#include <cassert>
using namespace tls_vk_live_raster;
static H handle(unsigned n){return reinterpret_cast<H>(uintptr_t(n));}
static std::vector<int> trace;
static U mask=15;
static Rect2 expected{{0,0},{1280,1056}};
static R format(H,U fmt,U type,U tiling,U usage,U flags,MsImageProperties* p){
    assert(type==1&&tiling==0&&flags==0);
    assert((fmt==FMT_RGBA8&&usage==MS_COLOR_USAGE)||(fmt==FMT_D32_SFLOAT&&usage==MS_DEPTH_USAGE));
    *p={{3840,3168,1},1,1,mask,UINT64_MAX};return 0;
}
static void sync(H cmd,U src,U dst,U flags,U mc,const void*,U bc,const void*,U ic,const ImageBarrier* b){
    assert(cmd==handle(4)&&flags==0&&mc==0&&bc==0&&ic==1&&b->range.aspect==2);
    if(trace.empty()){assert(b->image==handle(2)&&b->oldLayout==LAYOUT_DEPTH&&b->newLayout==LAYOUT_DEPTH_READ_ONLY&&src==DEPTH_STAGE&&dst==FRAGMENT_STAGE);trace.push_back(1);}
    else if(trace.size()==1){assert(b->image==handle(3)&&b->oldLayout==LAYOUT_DEPTH&&b->newLayout==LAYOUT_DEPTH);trace.push_back(2);}
    else{assert(trace.size()==8&&b->image==handle(2)&&b->oldLayout==LAYOUT_DEPTH_READ_ONLY&&b->newLayout==LAYOUT_DEPTH&&src==FRAGMENT_STAGE&&dst==DEPTH_STAGE);trace.push_back(9);}
}
static void begin(H cmd,const RenderPassBegin* b,U contents){assert(cmd==handle(4)&&b->pass==handle(5)&&b->frame==handle(6)&&b->area.o.x==expected.o.x&&b->area.o.y==expected.o.y&&b->area.e.w==expected.e.w&&b->area.e.h==expected.e.h&&contents==0&&b->clearCount==0&&trace.size()==2);trace.push_back(3);}
static void pipeline(H cmd,U point,H p){assert(cmd==handle(4)&&point==0&&p==handle(7)&&trace.size()==3);trace.push_back(4);}
static void scissor(H cmd,U first,U count,const Rect2* r){assert(cmd==handle(4)&&first==0&&count==1&&r->o.x==expected.o.x&&r->o.y==expected.o.y&&r->e.w==expected.e.w&&r->e.h==expected.e.h&&trace.size()==4);trace.push_back(5);}
static void sets(H cmd,U point,H layout,U first,U count,const H* sets,U offsets,const U*){assert(cmd==handle(4)&&point==0&&layout==handle(8)&&first==0&&count==1&&sets[0]==handle(9)&&offsets==0&&trace.size()==5);trace.push_back(6);}
static void draw(H cmd,U n,U instances,U first,U inst){assert(cmd==handle(4)&&n==3&&instances==1&&!first&&!inst&&trace.size()==6);trace.push_back(7);}
static void end(H cmd){assert(cmd==handle(4)&&trace.size()==7);trace.push_back(8);}
static void destroy(H,H,const void*){}
static R idle(H){return 0;}
static void* device(H,const char* name){
#define M(n,f) if(std::strcmp(name,n)==0)return reinterpret_cast<void*>(f)
 M("vkCmdPipelineBarrier",sync);M("vkCmdBeginRenderPass",begin);M("vkCmdBindPipeline",pipeline);M("vkCmdBindDescriptorSets",sets);M("vkCmdSetScissor",scissor);M("vkCmdDraw",draw);M("vkCmdEndRenderPass",end);M("vkDeviceWaitIdle",idle);
 if(std::strncmp(name,"vkDestroy",9)==0||std::strcmp(name,"vkFreeMemory")==0)return reinterpret_cast<void*>(destroy);
 return nullptr;
#undef M
}
static void* instance(H,const char* name){if(std::strcmp(name,"vkGetDeviceProcAddr")==0)return reinterpret_cast<void*>(device);if(std::strcmp(name,"vkGetPhysicalDeviceImageFormatProperties")==0)return reinterpret_cast<void*>(format);return nullptr;}
int main(){
 using namespace tls_graphics;
 size_t configs=0,capabilities=0;
 for(int scale=1;scale<=6;++scale)for(unsigned samples:{1,2,4,8}){
    const auto c=multisampled_efb(scale,samples);assert(c.draw.color.samples==int(samples)&&c.draw.depth.samples==int(samples));
    assert(c.resolved.color.samples==1&&c.resolved.depth.samples==1&&c.draw.color.width==640*scale&&c.draw.depth.height==528*scale);
    assert(c.extra_bytes()==(samples==1?0:640ull*528*scale*scale*8*samples));++configs;
 }
 for(unsigned col=0;col<16;++col)for(unsigned dep=0;dep<16;++dep)for(unsigned s=0;s<16;++s){assert(supports_msaa(s,col,dep)==((s==1||s==2||s==4||s==8)&&bool(col&dep&s)));++capabilities;}
 assert(msaa_depth_sample==0&&parse_msaa("8")==8&&parse_msaa("4")==4&&parse_msaa("2")==2&&parse_msaa("1")==1&&parse_msaa("0")==1&&parse_msaa("16")==1&&parse_msaa("")==1);
 for(int scale:{0,7}){bool threw=false;try{multisampled_efb(scale,4);}catch(const std::invalid_argument&){threw=true;}assert(threw);}
 for(unsigned sample:{0,3,16}){bool threw=false;try{multisampled_efb(1,sample);}catch(const std::invalid_argument&){threw=true;}assert(threw);}
 Api api{handle(1),handle(1),handle(1),{},instance};
 assert(msaa_format_mask(api,FMT_RGBA8,MS_COLOR_USAGE,3840,3168)==15);
 assert(msaa_format_mask(api,FMT_D32_SFLOAT,MS_DEPTH_USAGE,3841,3168)==0);
 mask=3;assert(msaa_format_mask(api,FMT_D32_SFLOAT,MS_DEPTH_USAGE,640,528)==3);
 Res res(api);res.msDepth=handle(2);res.depth=handle(3);
 MsaaDepthResolve resolve(api,1280,1056);resolve.pass=handle(5);resolve.frame=handle(6);resolve.pipeline=handle(7);resolve.layout=handle(8);resolve.set=handle(9);
 for(int i=0;i<32;++i){trace.clear();resolve.resolve(handle(4),res);assert((trace==std::vector<int>{1,2,3,4,5,6,7,8,9}));}
 expected={{17,23},{101,59}};trace.clear();resolve.resolve(handle(4),res,expected);assert((trace==std::vector<int>{1,2,3,4,5,6,7,8,9}));
 assert(resolve.calls==33&&resolve.full_calls==32&&resolve.pixels==32ull*1280*1056+101*59);
 for(Rect2 invalid: {Rect2{{-1,0},{1,1}},Rect2{{0,0},{0,1}},Rect2{{1279,0},{2,1}}}){trace.clear();try{resolve.resolve(handle(4),res,invalid);assert(false);}catch(const std::invalid_argument&){}assert(trace.empty());}
 resolve.cache_enabled=true;trace.clear();resolve.resolve(handle(4),res,expected);assert(trace.size()==9);
 trace.clear();resolve.resolve(handle(4),res,expected);assert(trace.empty()&&resolve.cache_hits==1);
 resolve.mark_write({{500,500},{10,10}});resolve.resolve(handle(4),res,expected);assert(trace.empty()&&resolve.cache_hits==2);
 resolve.mark_write({{17,23},{1,1}});resolve.resolve(handle(4),res,expected);assert(trace.size()==9&&resolve.cache_hits==2);
 std::printf("PASS: exact region reuse, non-overlapping write preservation, overlapping write invalidation\n");
 std::printf("PASS: %zu EFB configurations, %zu sample capability combinations, format/extent checks, 32 full + 1 regional resolve command recordings (mock Vulkan)\n",configs,capabilities);
}
'''
with tempfile.TemporaryDirectory() as temp:
    d=Path(temp)
    # No real shader binaries available in this environment; this is only syntax
    # and mock command verification, not a shader compile or game test.
    names=['vert','frag','mask_frag','msaa_depth','bloom_frag','dof_vert','dof_frag','gx_line','gx_point','utility_vert','utility_fxaa','utility_cas','utility_easu','utility_rcas','utility_smaa_edge','utility_smaa_weight','utility_smaa_blend','ssao_ao','ssao_filter','ssao_blend','shadow_light','shadow_depth','shadow_receiver','shadow_overlay']
    (d/'tls_vk_efb_copy_spirv.hpp').write_text('#pragma once\n#include <array>\n#include <cstdint>\nnamespace tls_vk_efb_copy_spirv {\n'+''.join('inline constexpr std::array<uint32_t,1> '+n+'={0};\n' for n in names)+'}\n')
    (d/'test.cpp').write_text(fixture)
    subprocess.run(['g++','-std=c++17','-O0','-g','-fsanitize=address,undefined','-fno-omit-frame-pointer','-ffunction-sections','-fdata-sections','-Wl,--gc-sections','-no-pie','-I',str(d),'-I',str(rt),str(d/'test.cpp'),'-o',str(d/'test')],check=True)
    subprocess.run([str(d/'test')],check=True)
