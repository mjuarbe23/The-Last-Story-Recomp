"""Actual Stream and raster texture-selection block, simulated GPU allocations."""
from pathlib import Path
import tempfile,subprocess
rt=Path(__file__).resolve().parents[1]/'source/wiikit/runtime'
s=(rt/'tls_vk_live_raster.cpp').read_text()
a=s.index('        // Native submission waits all shared-resource fences')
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
struct GpuTexture { U id=0; uint64_t revision=0,last_frame=0; Sz allocation_bytes=0; bool staging=false; };
struct Cache {
 std::vector<GpuTexture> gpu_textures=std::vector<GpuTexture>(128);
 std::array<H,129> descriptor_sets{};
 static constexpr Sz NATIVE_TEXTURE_BUDGET=768ull*1024*1024;
 Sz texture_allocated_bytes=0; uint64_t submitted=1; unsigned skipped_textures=0, uploads=0, freed_staging=0;
 void release(GpuTexture& t){texture_allocated_bytes-=t.allocation_bytes;t={};}
 void release_texture_staging(GpuTexture& t){if(t.staging){++freed_staging;t.staging=false;}}
 void upload_texture(GpuTexture& t,const tls_gx_shared::Texture& src,H set){assert(!set);release(t);t.id=src.id;t.revision=src.revision;t.allocation_bytes=src.rgba.size();t.staging=true;texture_allocated_bytes+=t.allocation_bytes;++uploads;}
 std::unordered_map<uint64_t,U> run(const tls_gx_shared::Stream& gx_state,const std::unordered_map<uint64_t,U>& needed,bool native=true){
 std::vector<bool> in_frame(gpu_textures.size(),false);std::unordered_map<uint64_t,U> bound_versions;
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
