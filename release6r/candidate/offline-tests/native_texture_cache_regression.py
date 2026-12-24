"""Actual Stream and raster texture-selection block, simulated GPU allocations."""
from pathlib import Path
import tempfile,subprocess
rt=Path(__file__).resolve().parents[1]/'source/wiikit/runtime'
s=(rt/'tls_vk_live_raster.cpp').read_text()
a=s.index('        // Free only completed staging')
b=s.index('        if(trace)trace->reset',a)
block=s[a:b]
fixture=r'''
#include "gx_render_commands.hpp"
#include <cassert>
#include <vector>
#include <unordered_map>
#include <array>
#include <stdexcept>
#include <string>
#include <cstdio>
using U=uint32_t; using Sz=uint64_t; using H=void*;
struct GpuTexture { U id=0; uint64_t revision=0,last_frame=0; Sz allocation_bytes=0; bool staging=false; H image=nullptr,view=nullptr; U w=0,h=0,mip_levels=1; };
// Compile the native exact-shape victim selection (without a Vulkan GPU).
#define TLS_NATIVE_VULKAN
struct Cache {
 bool pooled_uploads=true;
 uint64_t early_texture_reuses=0;
 // This fixture tests the pinning/selection caller. Actual spare storage,
 // page leases and cleanup are exercised in upload_arena_6i_regression.py.
 bool park_texture(GpuTexture& t){assert(!t.id||t.last_frame<=gx_completed);return false;}
 Sz texture_budget_left()const{return NATIVE_TEXTURE_BUDGET-texture_allocated_bytes;}
 void clear_texture_spares(){}
 void trim_texture_pages(bool){}
 std::vector<GpuTexture> gpu_textures=std::vector<GpuTexture>(128);
 std::array<H,129> descriptor_sets{};
 static constexpr Sz NATIVE_TEXTURE_BUDGET=768ull*1024*1024;
 Sz texture_allocated_bytes=0; uint64_t submitted=1,gx_serial=0,gx_completed=0; unsigned skipped_textures=0, uploads=0, freed_staging=0;
 void release(GpuTexture& t){assert(!t.id||t.last_frame<=gx_completed);texture_allocated_bytes-=t.allocation_bytes;t={};}
 void release_texture_staging(GpuTexture& t){if(t.staging){++freed_staging;t.staging=false;}}
 void upload_texture(GpuTexture& t,const tls_gx_shared::Texture& src,H set){assert(!set);release(t);t.id=src.id;t.revision=src.revision;t.allocation_bytes=src.rgba.size();t.staging=true;t.image=t.view=reinterpret_cast<H>(1);t.w=src.width;t.h=src.height;t.mip_levels=src.levels;texture_allocated_bytes+=t.allocation_bytes;++uploads;}
 std::unordered_map<uint64_t,U> run(const tls_gx_shared::Stream& gx_state,const std::unordered_map<uint64_t,U>& needed,bool native=true,bool overlap=false){
 gx_serial=submitted+1;gx_completed=overlap?gx_serial-2:gx_serial-1;
 std::vector<bool> in_frame(gpu_textures.size(),false);std::unordered_map<uint64_t,U> bound_versions;
 auto phase_end=[](const char*,uint64_t=0){};auto scan_lookahead=[](size_t){};
'''+block+r'''
 ++submitted;return bound_versions;}
};
int main(){
 tls_gx_shared::Stream gx(true);std::vector<uint8_t> data(512*512*4,42);std::unordered_map<uint64_t,U> needed;
 // The producer may reuse an unchanged ID without resending it. Retain
 // >64 MiB of current decoded images, including the oldest ID.
 for(U i=1;i<=80;i++)assert(gx.upload(0,i,512,512,data.data(),data.size()));
 assert(gx.cache_bytes()==80ull*data.size() && gx.find_version(1,1));
 gx.release_frame_versions();assert(gx.find_version(1,1));
 // 180 distinct IDs plus exact older revision of a replaced texture.
 for(U i=81;i<=180;i++)assert(gx.upload(0,i,4,4,data.data(),64));
 for(U i=1;i<=180;i++)needed.emplace(i,i);
 Cache c;std::unordered_map<uint64_t,U> first;for(U i=1;i<=128;i++)first.emplace(i,i);
 auto old=c.run(gx,first);assert(old.size()==128 && c.uploads==128);
 auto all=c.run(gx,needed);assert(all.size()==180 && c.gpu_textures.size()==180 && c.uploads==180 && c.freed_staging==128);
 for(auto [rev,id]:needed){const auto& t=c.gpu_textures[all.at(rev)-1];assert(t.id==id && t.revision==rev);}
 assert(gx.upload(0,1,4,4,data.data(),64));needed.emplace(181,1);
 auto versions=c.run(gx,needed);assert(versions.size()==181 && c.gpu_textures.size()==181 && c.uploads==181);
 assert(versions.at(1)!=versions.at(181));gx.release_frame_versions();assert(!gx.find_version(1,1)&&gx.find_version(1,181));
 needed.erase(1);auto next=c.run(gx,needed);assert(next.size()==180 && c.uploads==181);
 // Simulate disjoint next batch while previous GPU work is incomplete.
 Cache async;auto a=async.run(gx,needed);assert(a.size()==180); // revisions 2..181
 std::unordered_map<uint64_t,U> newset;for(U i=182;i<=220;i++){assert(gx.upload(0,i,4,4,data.data(),64));newset.emplace(i,i);}
 auto b=async.run(gx,newset,true,true);assert(b.size()==39&&async.freed_staging==0&&async.gpu_textures.size()==219);
 for(auto [rev,id]:needed){auto& t=async.gpu_textures[a.at(rev)-1];assert(t.id==id&&t.revision==rev&&t.staging);}
 auto c2=async.run(gx,newset,true,true);assert(c2.size()==39&&async.freed_staging==180);
 // Historical retention must trigger a flush BEFORE discarding data.
 tls_gx_shared::Stream hist(true);assert(hist.upload(0,1,512,512,data.data(),data.size()));
 for(int i=0;i<64;i++){assert(!hist.needs_revision_flush(1));assert(hist.upload(0,1,512,512,data.data(),data.size()));}
 assert(hist.needs_revision_flush(1));assert(hist.find_version(1,1));hist.release_frame_versions();assert(!hist.needs_revision_flush(1));assert(hist.upload(0,1,512,512,data.data(),data.size()));
 // Legacy retains its historical 64 MiB policy.
 tls_gx_shared::Stream legacy;for(U i=1;i<=65;i++)assert(legacy.upload(0,i,512,512,data.data(),data.size()));assert(legacy.cache_bytes()==64ull*data.size());
 puts("PASS: 181 simultaneous exact revisions, pinned reuse, completed staging retirement, 80 MiB producer IDs, revision flush threshold, legacy behavior");
}
'''
with tempfile.TemporaryDirectory() as t:
 d=Path(t);(d/'test.cpp').write_text(fixture)
 subprocess.run(['g++','-std=c++17','-O1','-g','-fsanitize=address,undefined','-fno-omit-frame-pointer','-no-pie','-I',str(rt),str(d/'test.cpp'),str(rt/'gx_render_commands.cpp'),'-o',str(d/'test')],check=True)
 subprocess.run([str(d/'test')],check=True)
