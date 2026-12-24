#!/usr/bin/env python3
"""Actual TEVGpu::prepare with mock mapped buffers, not a GPU test."""
from pathlib import Path
import tempfile,subprocess,os
rt=Path(__file__).resolve().parents[1]/'source/wiikit/runtime'
fixture=r'''
#include "tls_vk_live_raster.cpp"
#include <cassert>
using namespace tls_vk_live_raster;
H handle(unsigned n){return reinterpret_cast<H>(uintptr_t(n));}
std::array<std::vector<uint8_t>,9> storage,expected;
std::array<bool,9> mapped{};
std::thread::id owner;
bool fail_reset=false;unsigned unmaps=0;
static R map(H,H h,Sz off,Sz bytes,U flags,void** ptr){assert(std::this_thread::get_id()==owner&&!off&&!flags);auto i=uintptr_t(h);assert(i>0&&i<9&&!mapped[i]&&bytes<=storage[i].size());mapped[i]=true;*ptr=storage[i].data();return 0;}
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
 std::vector<tls_vk_tev::DrawState> draws(500);std::array<std::shared_ptr<tls_vk_tev::XFState>,20> states;for(size_t i=0;i<states.size();++i){states[i]=std::make_shared<tls_vk_tev::XFState>();states[i]->fill(uint32_t(i+7));}for(size_t i=0;i<draws.size();++i){draws[i].xf=states[i%20];draws[i].hybrid_control.words[0]=0x1234;if(i%3==0)std::memset(&draws[i].ps,0,sizeof(draws[i].ps));else draws[i].ps=draws[i-1].ps;}
 storage[1].resize(v.size()*sizeof(GVtx),0xab);storage[2].resize(draws.size()*gpu.ps_stride(),0xab);storage[3].resize(gpu.xf_capacity()*TEVGpu::XF_STRIDE,0xab);storage[4].resize(idx.size()*4,0xab);expected=storage;
 std::memcpy(expected[1].data(),v.data(),storage[1].size());std::memcpy(expected[4].data(),idx.data(),storage[4].size());if(tls_vk_hybrid::requested()){tls_vk_hybrid::Packet packet{draws[0].ps,draws[0].hybrid_control};std::memcpy(expected[2].data(),&packet,sizeof packet);}else std::memcpy(expected[2].data(),&draws[0].ps,sizeof(draws[0].ps));for(size_t i=0;i<states.size();++i)std::memcpy(expected[3].data()+i*TEVGpu::XF_STRIDE,states[i]->data(),sizeof(tls_vk_tev::XFState));
 for(unsigned k=0;k<4;++k){gpu.prepare(v,draws,&idx);for(size_t i=0;i<draws.size();++i){assert(gpu.draw_xf_offsets[i]==(i%20)*TEVGpu::XF_STRIDE&&gpu.draw_ps_offsets[i]==0);}assert(unmaps==(k+1)*4);}
 fail_reset=true;try{gpu.prepare(v,draws,&idx);assert(false);}catch(const std::runtime_error&){}assert(unmaps==17);for(bool b:mapped)assert(!b);fail_reset=false;gpu.prepare(v,draws,&idx);assert(unmaps==21&&gpu.xf_jobs==5&&gpu.index_jobs==5);printf("PASS: actual TEVGpu preparation, ordered offsets, exact mapped bytes and exception-safe unmap; hardware budget=%u XF jobs=%llu index jobs=%llu\n",gpu.prep_budget,(unsigned long long)gpu.xf_jobs,(unsigned long long)gpu.index_jobs);
 // Direct capture: mapped memory is fence-safe in the scheduler test; this mock
 // checks actual upload code skips the staged vertex copy and preserves bytes.
 storage[1].resize(gpu.vertex_capacity()*sizeof(GVtx),0xab);expected[1]=storage[1];
 auto* raw=gpu.begin_direct(0);std::memcpy(raw,v.data(),v.size()*sizeof(GVtx));
 bool prep_done=false;gpu.prepare({},draws,&idx,v.size(),[&]{assert(std::this_thread::get_id()!=owner);prep_done=true;});
 assert(prep_done&&gpu.direct_batches==1&&gpu.direct_bytes==v.size()*sizeof(GVtx)&&gpu.draw_jobs==1);
 // The actual XF upload path must write only differing immutable pages in a
 // reused UBO slot, with identical bytes, dynamic offsets and padding.
 tls_vk_xf_pages::Tracker tracker;std::array<std::shared_ptr<const tls_vk_xf_pages::Snapshot>,20> pages;
 for(size_t i=0;i<states.size();++i){tracker.mark(0,tls_vk_xf_pages::WORDS);pages[i]=tracker.capture(i,states[i]->data());}
 for(size_t i=0;i<draws.size();++i){draws[i].xf.reset();draws[i].paged_xf=pages[i%20];}
 auto before=gpu.xf_written;gpu.prepare(v,draws,&idx);assert(gpu.xf_written-before==20*sizeof(tls_vk_tev::XFState));
 before=gpu.xf_written;gpu.prepare(v,draws,&idx);assert(gpu.xf_written==before);
 // Change only one page of the last state. All other offset banks remain intact.
 (*states.back())[3]=999;tracker.mark(3,1);pages.back()=tracker.capture(999,states.back()->data());
 for(size_t i=0;i<draws.size();++i)draws[i].paged_xf=pages[i%20];
 std::memcpy(expected[3].data()+19*TEVGpu::XF_STRIDE,states.back()->data(),sizeof(tls_vk_tev::XFState));
 gpu.prepare(v,draws,&idx);assert(gpu.xf_written-before==256);
 // Independent slot banks must never reuse the other slot's XF contents.
 gpu.alternate_ready=true;gpu.alternate.vertex_mem=handle(5);gpu.alternate.ps_mem=handle(6);gpu.alternate.xf_mem=handle(7);gpu.alternate_index_memory=handle(8);gpu.alternate_index=handle(10);
 for(unsigned i=5;i<9;++i){storage[i].resize(storage[i-4].size(),0xab);expected[i]=expected[i-4];}
 gpu.select_slot(1);before=gpu.xf_written;gpu.prepare(v,draws,&idx);assert(gpu.xf_written-before==20*sizeof(tls_vk_tev::XFState));
 gpu.select_slot(0);before=gpu.xf_written;gpu.prepare(v,draws,&idx);assert(gpu.xf_written==before);
 puts("PASS: actual direct mapped vertex streaming, parallel draw job, zero-byte identical XF slot reuse, 256-byte changed-page upload, independent slot banks");
 if(tls_vk_hybrid::requested()){
   // Distinct BP controls must not alias even when the original PS bytes match.
   draws.back().hybrid_control.words[0]=0x4321;
   tls_vk_hybrid::Packet packet{draws.back().ps,draws.back().hybrid_control};
   std::memcpy(expected[2].data()+gpu.ps_stride(),&packet,sizeof packet);
   gpu.prepare(v,draws,&idx);
   assert(gpu.draw_ps_offsets.back()==gpu.ps_stride()&&gpu.draw_ps_offsets.front()==0);
   puts("PASS actual hybrid 800-byte PS/control packets, 1024-byte offsets and non-aliasing of distinct BP controls");
 }
 if(gpu.vertex_capacity()>262144){
   // Exercise actual mapped ranges beyond BOTH 6B limits, not just the new
   // allocation sizes. Preserve compact vertex, index and XF offset order.
   constexpr size_t count=300000, nstates=1200;
   std::vector<tls_vk_tev::DrawState> big(nstates);
   for(size_t i=0;i<big.size();++i){auto state=std::make_shared<tls_vk_tev::XFState>();state->fill(uint32_t(i+100));big[i].xf=state;std::memcpy(expected[3].data()+i*TEVGpu::XF_STRIDE,state->data(),sizeof(*state));}
   storage[2].resize(big.size()*gpu.ps_stride(),0xab);expected[2]=storage[2];if(tls_vk_hybrid::requested()){tls_vk_hybrid::Packet packet{big[0].ps,big[0].hybrid_control};std::memcpy(expected[2].data(),&packet,sizeof packet);}else std::memcpy(expected[2].data(),&big[0].ps,sizeof(big[0].ps));
   std::vector<uint32_t> large_indices(count);for(size_t i=0;i<count;++i)large_indices[i]=uint32_t(i);
   storage[4].resize(count*4);expected[4]=storage[4];std::memcpy(expected[4].data(),large_indices.data(),count*4);
   auto* data=gpu.begin_direct(0);std::memset(data,0x37,count*sizeof(GVtx));std::memset(expected[1].data(),0x37,count*sizeof(GVtx));
   gpu.prepare({},big,&large_indices,count);
   assert(gpu.draw_xf_offsets.back()==(nstates-1)*TEVGpu::XF_STRIDE&&gpu.direct_batches==2);
   puts("PASS: actual expanded slot: 300,000 direct vertices/indices, 1,200 unique XF states and exact mapped bytes");
 }
}
'''
with tempfile.TemporaryDirectory() as tmp:
 d=Path(tmp);names=['vert','frag','mask_frag','msaa_depth','bloom_frag','dof_vert','dof_frag','gx_line','gx_point','utility_vert','utility_fxaa','utility_cas','utility_easu','utility_rcas','utility_smaa_edge','utility_smaa_weight','utility_smaa_blend','ssao_ao','ssao_filter','ssao_blend','shadow_light','shadow_depth','shadow_receiver','shadow_overlay','uber_vert','uber_frag','uber_dual_frag']
 (d/'tls_vk_efb_copy_spirv.hpp').write_text('#pragma once\n#include <array>\n#include <cstdint>\nnamespace tls_vk_efb_copy_spirv {\n'+''.join('inline constexpr std::array<uint32_t,1> '+n+'={0};\n' for n in names)+'}\n')
 (d/'test.cpp').write_text(fixture)
 subprocess.run(['g++','-DTLS_NATIVE_VULKAN','-I',os.environ['TLS_TEST_VULKAN_INCLUDE'],'-I',os.environ['TLS_TEST_SDL_INCLUDE'],'-std=c++20','-O0','-g','-pthread','-fsanitize=address,undefined','-fno-omit-frame-pointer','-ffunction-sections','-fdata-sections','-Wl,--gc-sections','-no-pie','-I',str(d),'-I',str(rt),str(d/'test.cpp'),str(rt/'tls_vk_runtime_shaders.cpp'),str(rt/'gxshader.cpp'),'-o',str(d/'test')],check=True)
 for profile in ('baseline','expanded'):
  for hybrid in ('0','1'):
   print('PROFILE',profile,'HYBRID',hybrid,flush=True)
   subprocess.run([str(d/'test')],env={**os.environ,'TLS_VK_BATCH_PROFILE':profile,'TLS_VK_6K_HYBRID':hybrid},check=True)
