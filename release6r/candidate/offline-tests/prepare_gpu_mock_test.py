#!/usr/bin/env python3
"""Actual TEVGpu::prepare with mock mapped buffers, not a GPU test."""
from pathlib import Path
import os
import tempfile,subprocess
rt=Path(__file__).resolve().parents[1]/'source/wiikit/runtime'
fixture=r'''
#include "tls_vk_live_raster.cpp"
#include <cassert>
using namespace tls_vk_live_raster;
H handle(unsigned n){return reinterpret_cast<H>(uintptr_t(n));}
std::array<std::vector<uint8_t>,5> storage,expected;
std::array<bool,5> mapped{};
std::thread::id owner;
bool fail_reset=false;unsigned unmaps=0;
static R map(H,H h,Sz off,Sz bytes,U flags,void** ptr){assert(std::this_thread::get_id()==owner&&!off&&!flags);auto i=uintptr_t(h);assert(i>0&&i<5&&!mapped[i]&&bytes<=storage[i].size());mapped[i]=true;*ptr=storage[i].data();return 0;}
static void unmap(H,H h){assert(std::this_thread::get_id()==owner);auto i=uintptr_t(h);assert(mapped[i]);mapped[i]=false;++unmaps;if(!fail_reset||i==1)assert(storage[i]==expected[i]);}
static R reset(H,H,U){assert(std::this_thread::get_id()==owner);return fail_reset?-1:0;}
static void destroy(H,H,const void*){}
static R idle(H){return 0;}
static void* device(H,const char* n){
#define M(name,f) if(!std::strcmp(n,name))return reinterpret_cast<void*>(f)
 M("vkMapMemory",map);M("vkUnmapMemory",unmap);M("vkResetDescriptorPool",reset);M("vkDeviceWaitIdle",idle);if(!std::strncmp(n,"vkDestroy",9)||!std::strcmp(n,"vkFreeMemory"))return reinterpret_cast<void*>(destroy);return nullptr;
#undef M
}
static void* inst(H,const char* n){return !std::strcmp(n,"vkGetDeviceProcAddr")?reinterpret_cast<void*>(device):nullptr;}
int main(){owner=std::this_thread::get_id();Api api{handle(9),handle(9),handle(9),{},inst};Res res(api);TEVGpu gpu(api,res,true,1.f,16);gpu.raw_memory=handle(1);gpu.ps_memory=handle(2);gpu.xf_memory=handle(3);gpu.index_memory=handle(4);gpu.index_buffer=handle(8);
 std::vector<GVtx> v(10000);for(size_t i=0;i<v.size();++i)std::memset(&v[i],i%251,sizeof(GVtx));std::vector<uint32_t> idx(100000);for(size_t i=0;i<idx.size();++i)idx[i]=i%v.size();
 std::vector<tls_vk_tev::DrawState> draws(500);std::array<std::shared_ptr<tls_vk_tev::XFState>,20> states;for(size_t i=0;i<states.size();++i){states[i]=std::make_shared<tls_vk_tev::XFState>();states[i]->fill(uint32_t(i+7));}for(size_t i=0;i<draws.size();++i){draws[i].xf=states[i%20];if(i%3==0)std::memset(&draws[i].ps,0,sizeof(draws[i].ps));else draws[i].ps=draws[i-1].ps;}
 storage[1].resize(v.size()*sizeof(GVtx),0xab);storage[2].resize(draws.size()*TEVGpu::PS_STRIDE,0xab);storage[3].resize(TEVGpu::MAX_XF*TEVGpu::XF_STRIDE,0xab);storage[4].resize(idx.size()*4,0xab);expected=storage;
 std::memcpy(expected[1].data(),v.data(),storage[1].size());std::memcpy(expected[4].data(),idx.data(),storage[4].size());std::memcpy(expected[2].data(),&draws[0].ps,sizeof(draws[0].ps));for(size_t i=0;i<states.size();++i)std::memcpy(expected[3].data()+i*TEVGpu::XF_STRIDE,states[i]->data(),sizeof(tls_vk_tev::XFState));
 for(unsigned k=0;k<4;++k){gpu.prepare(v,draws,&idx);for(size_t i=0;i<draws.size();++i){assert(gpu.draw_xf_offsets[i]==(i%20)*TEVGpu::XF_STRIDE&&gpu.draw_ps_offsets[i]==0);}assert(unmaps==(k+1)*4);}
 fail_reset=true;try{gpu.prepare(v,draws,&idx);assert(false);}catch(const std::runtime_error&){}assert(unmaps==17);for(bool b:mapped)assert(!b);fail_reset=false;gpu.prepare(v,draws,&idx);assert(unmaps==21&&gpu.xf_jobs==5&&gpu.index_jobs==5);printf("PASS: actual TEVGpu preparation, ordered offsets, exact mapped bytes and exception-safe unmap; hardware budget=%u XF jobs=%llu index jobs=%llu\n",gpu.prep_budget,(unsigned long long)gpu.xf_jobs,(unsigned long long)gpu.index_jobs);}
'''
with tempfile.TemporaryDirectory() as tmp:
 d=Path(tmp);names=['vert','frag','mask_frag','msaa_depth','bloom_frag','dof_vert','dof_frag','gx_line','gx_point','utility_vert','utility_fxaa','utility_cas','utility_easu','utility_rcas','utility_smaa_edge','utility_smaa_weight','utility_smaa_blend','ssao_ao','ssao_filter','ssao_blend','shadow_light','shadow_depth','shadow_receiver','shadow_overlay']
 (d/'tls_vk_efb_copy_spirv.hpp').write_text('#pragma once\n#include <array>\n#include <cstdint>\nnamespace tls_vk_efb_copy_spirv {\n'+''.join('inline constexpr std::array<uint32_t,1> '+n+'={0};\n' for n in names)+'}\n')
 (d/'test.cpp').write_text(fixture)
 subprocess.run(['g++','-std=c++17','-O0','-g','-pthread','-fsanitize=address,undefined','-fno-omit-frame-pointer','-ffunction-sections','-fdata-sections','-Wl,--gc-sections','-no-pie','-I',str(d),'-I',str(rt),str(d/'test.cpp'),'-o',str(d/'test')],check=True)
 subprocess.run([str(d/'test')],check=True,env={**os.environ,'TLS_VK_BATCH_PROFILE':'baseline'})
