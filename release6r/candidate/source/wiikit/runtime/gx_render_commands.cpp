#include "gx_render_commands.hpp"
#include "tls_vk_mip_chain.hpp"
#include <algorithm>
#include <cstring>
#include <limits>
#include <stdexcept>

namespace tls_gx_shared {
void Stream::bp(uint32_t word) noexcept {
    const uint32_t index=(word>>24)&255u;
    const uint32_t value=word&0x00ffffffu;
    bp_[index]=value;
    if(index>=0xE0u&&index<0xE8u){
        // Match OpenGL video.cpp::bp_set: signed 11-bit TEV components.
        auto sign11=[](uint32_t x) noexcept ->int32_t {
            x &= 0x7FFu;
            return (x & 0x400u) ? int32_t(x)-2048 : int32_t(x);
        };
        auto& target=(value&0x800000u)?tev_konst_regs_:tev_color_regs_;
        auto& r=target[(index-0xE0u)/2u];
        if(!(index&1u)){r[0]=sign11(value);r[3]=sign11(value>>12u);}
        else{r[2]=sign11(value);r[1]=sign11(value>>12u);}
    }
}
void Stream::bind(uint8_t map,uint64_t ref) noexcept {
    if(map<texture_bindings_.size()) {
        texture_bindings_[map]=ref;
        // The upper 32 bits mark an EFB texture, not an ordinary decoded upload.
        efb_binding_generations_[map]=(ref>>32)?efb_copy_generations_[(uint32_t)ref]:0;
    }
}
EfbEvent Stream::copy_event(uint32_t at_vertex) noexcept {
    EfbEvent e{};
    e.first_vertex=at_vertex;
    e.serial=++copy_serial_;
    e.copy_word=bp_[0x52];
    e.x=(uint16_t)(bp_[0x49]&1023u);
    e.y=(uint16_t)((bp_[0x49]>>10)&1023u);
    e.w=(uint16_t)((bp_[0x4A]&1023u)+1u);
    e.h=(uint16_t)(((bp_[0x4A]>>10)&1023u)+1u);
    e.destination=(bp_[0x4B]&0x00ffffffu)<<5u;
    e.to_xfb=(uint8_t)((e.copy_word>>14)&1u);
    e.intensity_format=(uint8_t)((e.copy_word>>15)&1u);
    e.clear_after=(uint8_t)((e.copy_word>>11)&1u);
    e.half_scale=(uint8_t)((e.copy_word>>9)&1u);
    e.out_w=e.half_scale?(e.w+1)/2:e.w;
    e.out_h=e.half_scale?(e.h+1)/2:e.h;
    e.color_rgba=(((bp_[0x4F]&0xffu)<<24) | (((bp_[0x50]>>8)&255u)<<16)
                 | ((bp_[0x50]&255u)<<8) | ((bp_[0x4F]>>8)&255u));
    e.clear_depth24=bp_[0x51]&0xffffffu;
    e.color_write=(uint8_t)((bp_[0x41]>>3)&1u);
    e.alpha_write=(uint8_t)((bp_[0x41]>>4)&1u);
    e.depth_write=(uint8_t)((bp_[0x40]>>4)&1u);
    e.format=(uint8_t)((e.copy_word>>3)&15u);
    e.source_pixel_format=(uint8_t)(bp_[0x43]&7u);
    if(!e.to_xfb){
        efb_copy_generations_[e.destination]=e.serial;
        // A GX copy to an already-bound EFB texture address updates the
        // logical image contents. Later draws must observe the new producer
        // even without another bind command. Earlier draw snapshots remain
        // immutable and continue to resolve the previous serial.
        for(size_t slot=0;slot<texture_bindings_.size();++slot){
            if((texture_bindings_[slot]>>32u) &&
               (uint32_t)texture_bindings_[slot]==e.destination)
                efb_binding_generations_[slot]=e.serial;
        }
    }
    return e;
}
void Stream::keep_frame_version(Texture&& t){
    // Keep exact bytes, not a pointer to mutable texture memory. The bound
    // guest address may be re-used later in the same command buffer.
    const size_t size=t.rgba.size();
    if(size && size<=MAX_FRAME_VERSION_BYTES-frame_version_bytes_){
        const uint64_t revision=t.revision;
        auto result=frame_versions_.emplace(revision,std::move(t));
        if(result.second)frame_version_bytes_+=size;
    }
    else if(retain_producer_ids_ && size)throw std::runtime_error("native decoded revision retention exhausted; flush required");
    // If bounded retention is exhausted, the consumer fails closed instead
    // of binding a different revision. This is surfaced by skip counters.
}
void Stream::retire(uint32_t id){
    if(!retain_producer_ids_ || !id)throw std::runtime_error("invalid native texture retirement");
    if(std::find(texture_bindings_.begin(),texture_bindings_.end(),uint64_t(id))!=texture_bindings_.end())
        throw std::runtime_error("native texture retirement of bound ID="+std::to_string(id));
    if(!frame_versions_.empty())throw std::runtime_error("native texture retirement before batch flush");
    auto it=textures_.find(id);
    if(it==textures_.end())throw std::runtime_error("native texture retirement of unknown ID="+std::to_string(id));
    bytes_-=it->second.rgba.size();textures_.erase(it);
}
void Stream::make_room(size_t incoming,uint32_t except){
    while(bytes_+incoming>MAX_CACHE_BYTES && !textures_.empty()){
        auto victim=textures_.end();
        for(auto it=textures_.begin();it!=textures_.end();++it){
            if(it->first==except)continue;
            if(victim==textures_.end()||it->second.last_used<victim->second.last_used)
                victim=it;
        }
        if(victim==textures_.end())break;
        bytes_-=victim->second.rgba.size();
        keep_frame_version(std::move(victim->second));
        textures_.erase(victim);
    }
}
bool Stream::upload(uint8_t map,uint32_t id,uint16_t w,uint16_t h,
                    const uint8_t* base,size_t length,uint8_t levels){
    bind(map,id);
    if(!id||!base||!w||!h)return false;
    // Reject impossible or oversized data before copying anything.
    const auto chain=tls_vk_mip::layout(w,h,levels);
    if(!chain.count || chain.bytes>length)return false;
    const size_t needed=chain.bytes;
    auto old=textures_.find(id);
    if(retain_producer_ids_){
        const size_t old_bytes=old==textures_.end()?0:old->second.rgba.size();
        if(needed>NATIVE_CACHE_BYTES-(bytes_-old_bytes))
            throw std::runtime_error("native decoded texture cache safety budget exceeded; id="+std::to_string(id));
        if(needs_revision_flush(id))throw std::runtime_error("native decoded revision retention requires flush");
    }
    if(old!=textures_.end()) {
        bytes_-=old->second.rgba.size();
        keep_frame_version(std::move(old->second));
        textures_.erase(old);
    }
    if(!retain_producer_ids_){
        make_room((size_t)needed,id);
        if(bytes_+needed>MAX_CACHE_BYTES)return false;
    }
    Texture t; t.id=id;t.width=w;t.height=h;t.levels=levels;
    t.revision=++revision_;t.last_used=++clock_;
    t.rgba.assign(base,base+(size_t)needed);
    bytes_+=t.rgba.size();textures_[id]=std::move(t);
    return true;
}
DrawRange Stream::range(uint8_t prim,uint8_t flags,uint32_t first,uint32_t count,uint32_t active_maps){
    DrawRange d;d.primitive=prim;d.vertex_flags=flags;
    d.first_vertex=first;d.vertex_count=count;
    d.used_maps=(uint8_t)(active_maps&255u);
    d.bp_depth=bp_[0x40];d.bp_blend=bp_[0x41];
    d.bp_format=bp_[0x43];d.bp_alpha=bp_[0xF3];
    d.bp_gen=bp_[0x00];
    d.bp_linepoint=bp_[0x22];
    for(unsigned i=0;i<8;++i){
        d.line_tex_mask |= ((bp_[0x30+2*i]>>18)&1u)<<i;
        d.point_tex_mask |= ((bp_[0x30+2*i]>>19)&1u)<<i;
    }
    d.bp_scissor_tl=bp_[0x20];d.bp_scissor_br=bp_[0x21];
    d.bp_scissor_offset=bp_[0x59];
    d.textures=texture_bindings_;
    d.efb_binding_generation=efb_binding_generations_;
    d.bp_copy_generation=copy_serial_;
    d.tev_color_regs=tev_color_regs_;
    d.tev_indirect_ref=bp_[0x27];
    d.tev_konst_regs=tev_konst_regs_;
    d.tev_stage_count=(uint8_t)std::min(16u,((bp_[0x00]>>10)&15u)+1u);
    d.tev_indirect_count=(uint8_t)std::min(4u,(bp_[0x00]>>16)&7u);
    for(unsigned i=0;i<16;++i) {
        d.tev_color[i]=bp_[0xc0+2*i];
        d.tev_alpha[i]=bp_[0xc1+2*i];
        d.tev_indirect[i]=bp_[0x10+i];
    }
    for(unsigned i=0;i<8;++i) {
        d.tev_order[i]=bp_[0x28+i];
        d.tev_konstsel[i]=bp_[0xf6+i];
        d.tev_registers[i]=bp_[0xe0+i];
        d.tev_swap[i]=bp_[0xf6+i];
    }
    // Preserve ALL texture units needed by TEV's ordered direct and indirect
    // stages. The Stage 13 fallback still samples only one texture; future
    // multi-TEV Vulkan pipelines must bind this complete map set.
    for(unsigned st=0;st<d.tev_stage_count;++st){
        const uint32_t order=(d.tev_order[st/2u]>>(12u*(st&1u)))&0xFFFu;
        if(order&0x40u)d.tev_required_maps|=(uint8_t)(1u<<(order&7u));
    }
    for(unsigned i=0;i<d.tev_indirect_count;++i)
        d.tev_required_maps|=(uint8_t)(1u<<((d.tev_indirect_ref>>(6u*i))&7u));
    for(unsigned map=0;map<8;++map){
        if(!(d.tev_required_maps&(1u<<map)))continue;
        const uint64_t ref=d.textures[map];
        if(ref>>32u){d.tev_map_source[map]=2;continue;}
        const uint32_t id=(uint32_t)ref;
        auto it=textures_.find(id);
        if(id&&it!=textures_.end()){
            d.tev_map_source[map]=1;
            d.tev_map_texture_id[map]=id;
            d.tev_map_texture_revision[map]=it->second.revision;
            it->second.last_used=++clock_;
        }else d.tev_map_source[map]=3; // missing real map; no white fallback
    }
    // Select the SAME texture slot for sampling and GX UV projection.
    // A draw may use multiple TEV maps; stage 9 still samples one map, but
    // never applies slot-0 coordinates to a slot-1 texture by accident.
    for(uint8_t slot=0;slot<8;++slot){
        if(!(d.used_maps&(1u<<slot)))continue;
        if(d.sample_source==0){
            d.selected_slot=slot;
            d.sample_source=(d.textures[slot]>>32)?2:3;
        }
        if(d.textures[slot]>>32)continue; // EFB copy has its own producer and serial
        const uint32_t id=(uint32_t)d.textures[slot];
        auto it=textures_.find(id);
        if(it!=textures_.end()){
            d.selected_slot=slot;
            d.sample_source=1;
            d.texture_id=id;
            d.texture_revision=it->second.revision;
            it->second.last_used=++clock_;
            break;
        }
    }
    // GX TEV order encodes texture map [0:2] and coordinate generator [3:5]
    // separately. The Vulkan single-sampler preview previously conflated them.
    // Select the first enabled stage referencing the chosen map; indirect
    // stages do not automatically imply a matching direct texture coordinate.
    d.selected_texcoord=d.selected_slot;
    for(unsigned st=0;st<d.tev_stage_count;++st){
        const uint32_t order=(bp_[0x28u+st/2u]>>(12u*(st&1u)))&0xFFFu;
        if((order&0x40u)&&((order&7u)==d.selected_slot)){
            d.selected_texcoord=(uint8_t)((order>>3u)&7u);break;
        }
    }
    return d;
}
const Texture* Stream::find(uint32_t id) const noexcept {
    auto it=textures_.find(id);
    return it==textures_.end()?nullptr:&it->second;
}
const Texture* Stream::find_version(uint32_t id,uint64_t revision) const noexcept {
    if(!id || !revision)return nullptr;
    auto it=textures_.find(id);
    if(it!=textures_.end() && it->second.revision==revision)return &it->second;
    auto historic=frame_versions_.find(revision);
    return historic!=frame_versions_.end() && historic->second.id==id ?
        &historic->second : nullptr;
}
void Stream::release_frame_versions() noexcept {
    frame_versions_.clear();
    frame_version_bytes_=0;
}
} // namespace tls_gx_shared
