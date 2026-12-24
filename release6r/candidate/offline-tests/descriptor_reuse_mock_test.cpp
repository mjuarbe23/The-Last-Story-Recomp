// Tests the actual descriptor allocator and dynamic offsets with mocked Vulkan
// dispatch. No game data or GPU; generated shader header is needed for parsing.
#include "tls_vk_live_raster.cpp"
#include <cassert>
using namespace tls_vk_live_raster;
static uint64_t allocations=0,updates=0,resets=0,calls=0,allocate_lookups=0,update_lookups=0;
static std::unordered_map<H,std::vector<uint8_t>> mapped_memory;
static std::unordered_set<H> active_maps;
static H fail_map=nullptr;
static R map_mock(H,H memory,Sz offset,Sz bytes,U,void** ptr){
    assert(offset==0);if(memory==fail_map)return -1;
    assert(active_maps.insert(memory).second);auto& data=mapped_memory[memory];data.resize(bytes);*ptr=data.data();return 0;
}
static void unmap_mock(H,H memory){assert(active_maps.erase(memory)==1);}

static R alloc(H,const DescAlloc* info,H* out){assert(info->count>=1&&info->count<=16);++calls;for(U i=0;i<info->count;++i)out[i]=reinterpret_cast<H>(uintptr_t(++allocations+100));return 0;}
static void update(H,U n,const DescWrite*,U,const void*){assert(n==11);++updates;}
static R reset(H,H,U){++resets;return 0;}
static void* device_proc(H,const char* n){
    if(!strcmp(n,"vkAllocateDescriptorSets")){++allocate_lookups;return reinterpret_cast<void*>(&alloc);}
    if(!strcmp(n,"vkUpdateDescriptorSets")){++update_lookups;return reinterpret_cast<void*>(&update);}
    if(!strcmp(n,"vkMapMemory"))return reinterpret_cast<void*>(&map_mock);
    if(!strcmp(n,"vkUnmapMemory"))return reinterpret_cast<void*>(&unmap_mock);
    if(!strcmp(n,"vkResetDescriptorPool"))return reinterpret_cast<void*>(&reset);
    assert(false);return nullptr;
}
static void* instance_proc(H,const char* n){assert(!strcmp(n,"vkGetDeviceProcAddr"));return reinterpret_cast<void*>(&device_proc);}
int main(){
    Api api{nullptr,nullptr,reinterpret_cast<H>(1),nullptr,instance_proc};Res res(api);
    res.view=reinterpret_cast<H>(2);res.sampler=reinterpret_cast<H>(3);
    TEVGpu tev(api,res,true);tev.draw_xf_offsets={0,16896,33792};tev.draw_ps_offsets={0,512,1024};
    tls_vk_tev::DrawState draw{};draw.shader_id=0;
    const std::unordered_map<uint64_t,U> versions;const std::vector<GpuTexture> textures;
    const std::unordered_map<U,EfbTexture> efb;const std::vector<EfbTexture> retired;
    H first{},next{};uint32_t offsets[3]{};DescFailure reason{};
    auto run=[&](size_t i,H& set){return tev.descriptor(draw,i,versions,textures,efb,retired,set,offsets,reason);};
    assert(run(0,first)&&allocations==3&&calls==1&&updates==1&&offsets[0]==0&&offsets[1]==0&&offsets[2]==16384);
    assert(run(1,next)&&first==next&&allocations==3&&calls==1&&updates==1&&offsets[0]==512&&offsets[1]==16896&&offsets[2]==33280);
    assert(tev.descriptor_last_hits==1);
    res.view=reinterpret_cast<H>(4);assert(run(2,next)&&first!=next&&allocations==3&&calls==1&&updates==2);assert(tev.descriptor_last_hits==1);
    res.view=reinterpret_cast<H>(2);assert(run(2,next)&&first==next&&allocations==3&&calls==1&&updates==2);
    tev.prepare({},{});assert(resets==1&&tev.descriptor_cache.empty()&&!tev.last_descriptor_set);
    tev.draw_xf_offsets={0};tev.draw_ps_offsets={0};assert(run(0,next)&&next!=first&&allocations==4&&calls==2&&updates==3);
    assert(tev.descriptor_allocated==3&&tev.descriptor_reused==2&&tev.descriptor_unused==1);
    tev.prepare({},{});tev.draw_xf_offsets.assign(33,0);tev.draw_ps_offsets.assign(33,0);
    auto base_calls=calls,base_alloc=allocations,base_updates=updates;
    std::array<H,33> handles{};
    for(unsigned i=0;i<33;++i){res.view=reinterpret_cast<H>(uintptr_t(1000+i));assert(run(i,handles[i]));}
    assert(calls-base_calls==3&&allocations-base_alloc==33&&updates-base_updates==33);
    for(unsigned i=0;i<33;++i){res.view=reinterpret_cast<H>(uintptr_t(1000+i));assert(run(i,next)&&next==handles[i]);}
    assert(calls-base_calls==3&&updates-base_updates==33);
    tev.prepare({},{});
    tev.raw_vertex=reinterpret_cast<H>(10);tev.raw_memory=reinterpret_cast<H>(11);
    tev.ps_buffer=reinterpret_cast<H>(12);tev.ps_memory=reinterpret_cast<H>(13);
    tev.xf_buffer=reinterpret_cast<H>(14);tev.xf_memory=reinterpret_cast<H>(15);tev.pool=reinterpret_cast<H>(16);
    tev.alternate={reinterpret_cast<H>(20),reinterpret_cast<H>(21),reinterpret_cast<H>(22),reinterpret_cast<H>(23),reinterpret_cast<H>(24),reinterpret_cast<H>(25),reinterpret_cast<H>(26)};
    tev.alternate_ready=true;tev.select_slot(1);assert(tev.raw_vertex==reinterpret_cast<H>(20)&&tev.pool==reinterpret_cast<H>(26)&&tev.ps_buffer==reinterpret_cast<H>(22)&&tev.xf_buffer==reinterpret_cast<H>(24));
    tev.prepare({},{});assert(resets==4&&tev.descriptor_cache.empty());
    tev.select_slot(0);assert(tev.raw_vertex==reinterpret_cast<H>(10)&&tev.pool==reinterpret_cast<H>(16)&&tev.ps_buffer==reinterpret_cast<H>(12)&&tev.xf_buffer==reinterpret_cast<H>(14));
    tev.prepare({},{});assert(resets==5);
    puts("PASS: alternate TEV slot selects independent vertex, PS/XF and descriptor resources");
    std::vector<GVtx> verts(8192);for(size_t i=0;i<verts.size();++i)verts[i].pos[0]=float(i);
    std::vector<tls_vk_tev::DrawState> draws(128);
    auto a=std::make_shared<tls_vk_tev::XFState>();auto b=std::make_shared<tls_vk_tev::XFState>();(*b)[3]=42;
    for(size_t i=0;i<draws.size();++i){draws[i].xf=(i%2)?a:b;draws[i].ps.alpha[0]=int(i/16);}
    tev.prepare(verts,draws);assert(active_maps.empty());assert(tev.worker_batches==1&&tev.ps_reused==120);
    assert(!memcmp(mapped_memory[tev.raw_memory].data(),verts.data(),verts.size()*sizeof(GVtx)));
    for(size_t i=0;i<draws.size();++i){
        assert(tev.draw_ps_offsets[i]==(i/16)*TEVGpu::PS_STRIDE);
        assert(!memcmp(mapped_memory[tev.ps_memory].data()+tev.draw_ps_offsets[i],&draws[i].ps,sizeof(draws[i].ps)));
        assert(!memcmp(mapped_memory[tev.xf_memory].data()+tev.draw_xf_offsets[i],draws[i].xf->data(),sizeof(tls_vk_tev::XFState)));
    }
    fail_map=tev.ps_memory;bool caught=false;try{tev.prepare(verts,draws);}catch(const std::runtime_error&){caught=true;}
    assert(caught&&active_maps.empty()&&tev.worker_batches==2);
    assert(!memcmp(mapped_memory[tev.raw_memory].data(),verts.data(),verts.size()*sizeof(GVtx)));
    fail_map=nullptr;tev.prepare(verts,draws);assert(active_maps.empty()&&tev.worker_batches==3);
    puts("PASS: independent parallel raw vertex upload, exact PS/XF contents, joined before unmap including failure recovery");
    tev.index_buffer=reinterpret_cast<H>(31);tev.index_memory=reinterpret_cast<H>(32);
    tev.alternate_index=reinterpret_cast<H>(33);tev.alternate_index_memory=reinterpret_cast<H>(34);
    std::vector<uint32_t> indices={0,1,2,0,2,3};
    tev.prepare(verts,draws,&indices);assert(active_maps.empty());
    assert(!memcmp(mapped_memory[tev.index_memory].data(),indices.data(),indices.size()*4));
    tev.select_slot(1);assert(tev.index_buffer==reinterpret_cast<H>(33)&&tev.index_memory==reinterpret_cast<H>(34));
    tev.prepare(verts,draws,&indices);assert(!memcmp(mapped_memory[tev.index_memory].data(),indices.data(),indices.size()*4));
    tev.select_slot(0);assert(tev.index_buffer==reinterpret_cast<H>(31)&&tev.index_memory==reinterpret_cast<H>(32));
    assert(tev.indexed_vertices==verts.size()*2&&tev.indexed_indices==indices.size()*2);
    puts("PASS: two independent index uploads retain exact indices and slot ownership");
    // No actual Vulkan handles exist. Prevent unrelated destructor dispatch.
    assert(allocate_lookups==1&&update_lookups==1);
    puts("PASS: device-scoped descriptor entry points resolved only once each");
    api.dev=nullptr;
    puts("PASS: actual TEVGpu::descriptor skips allocate/update on exact binding reuse, keeps distinct PS/XF offsets, invalidates on image change and pool reset");
}
