#pragma once
// Exact per-map GX state for 8 Vulkan descriptor bindings, separate from the
// legacy single-map preview. No untrusted GPU calls; all source state is bounded.
#include "gx_render_commands.hpp"
#include "tls_graphics_render_state.hpp"
#include <array>
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <cstdint>
namespace tls_vk_tev {
struct Binding {
    uint64_t source_ref=0; // upper 32 bits signal GX EFB copy
    uint64_t upload_revision=0;
    uint32_t required_serial=0;
    uint32_t sampler0=0,sampler1=0;
    uint8_t source=0; // 0 unused, 1 RGBA, 2 EFB, 3 missing
};
struct Bindings {
    std::array<Binding,8> slots{};
    uint8_t needed=0,missing=0,efb=0;
    bool complete() const noexcept {return missing==0;}
};
inline Bindings make_bindings(const tls_gx_shared::DrawRange& draw,const uint32_t* bp) noexcept {
    Bindings out{};out.needed=draw.tev_required_maps;
    if(!bp){out.missing=out.needed;return out;}
    for(unsigned map=0;map<8;++map){
        const uint8_t bit=(uint8_t)(1u<<map);
        if(!(out.needed&bit))continue;
        auto& slot=out.slots[map];
        slot.source_ref=draw.textures[map];
        slot.source=draw.tev_map_source[map];
        slot.upload_revision=draw.tev_map_texture_revision[map];
        slot.required_serial=draw.efb_binding_generation[map];
        const unsigned off=(map&3u)+(map>=4u?0x20u:0u);
        slot.sampler0=bp[0x80u+off];slot.sampler1=bp[0x84u+off];
        if(slot.source==2)out.efb|=bit;
        // An unbound GX texture unit is explicitly bound to texture 0 in the
        // working OpenGL backend. Its defined incomplete-texture result is
        // opaque black, not a reason to discard the whole draw. A nonzero
        // reference which failed to decode must still fail closed.
        if(slot.source!=1 && slot.source!=2 &&
           !(slot.source==3 && slot.source_ref==0))out.missing|=bit;
    }
    return out;
}
struct SamplerMode {
    uint32_t wrap_s,wrap_t,mag,min,mipmap;
    float lod_bias,min_lod,max_lod;
};
inline SamplerMode gx_sampler(uint32_t m0,uint32_t m1,bool native_mips=false) noexcept {
    // GL's GX wrap array: CLAMP_TO_EDGE, REPEAT, MIRRORED_REPEAT, REPEAT.
    // Vulkan enums: REPEAT 0, MIRRORED_REPEAT 1, CLAMP_TO_EDGE 2.
    constexpr uint32_t wrap[4]={2,0,1,0};
    constexpr uint32_t minf[8]={0,0,0,0,1,1,1,1};
    constexpr uint32_t mipmode[8]={0,0,1,0,0,0,1,0};
    const auto regs=tls_graphics::sampler_registers(m0,m1);
    const bool use_mips=(regs.min&3u)!=0;
    auto mode=SamplerMode{wrap[regs.wrap_s],wrap[regs.wrap_t],regs.mag,
            minf[regs.min],mipmode[regs.min],regs.bias,regs.min_lod,regs.max_lod};
    if(native_mips){
        // Dolphin RenderState::Generate: reserved wrap 3 behaves as clamp;
        // disabled mipmaps clamp LOD/bias to zero; max LOD wins over min.
        if((m0&3u)==3u)mode.wrap_s=2;
        if(((m0>>2u)&3u)==3u)mode.wrap_t=2;
        if(!use_mips)mode.lod_bias=mode.min_lod=mode.max_lod=0.f;
        else if(mode.min_lod>mode.max_lod)mode.min_lod=mode.max_lod;
    }
    return mode;
}
// Keep EFB copies and absent textures at the original GX sampling policy.
struct FilterOverrides {
    unsigned mode=0; float anisotropy=1.f;
    static FilterOverrides from_env(float limit) noexcept {
        const char* f=std::getenv("TLS_TEXTURE_FILTER");
        const char* a=std::getenv("TLS_ANISOTROPY");
        char* end=nullptr;const long requested=a?std::strtol(a,&end,10):1;
        return {f && !std::strcmp(f,"bilinear")?1u:f && !std::strcmp(f,"trilinear")?2u:0u,
                std::min(std::max(1.f,limit),float(a&&end!=a&&!*end?std::clamp(requested,1l,16l):1l))};
    }
};
struct EffectiveSampler {SamplerMode mode;float anisotropy;};
inline EffectiveSampler effective_sampler(uint32_t m0,uint32_t m1,bool native,unsigned surface,FilterOverrides opts) noexcept {
    auto g=gx_sampler(m0,m1,native);
    if(!native||!surface)return {g,1.f};
    if(opts.mode){
        g.mag=g.min=1;g.mipmap=surface==2 && opts.mode==2?1u:0u;
        if(surface==1)g.lod_bias=g.min_lod=g.max_lod=0.f;
        else {const auto regs=tls_graphics::sampler_registers(m0,m1);g.lod_bias=regs.bias;g.max_lod=regs.max_lod;g.min_lod=std::min(regs.min_lod,regs.max_lod);}
    }
    return {g,opts.anisotropy};
}
// BP payloads are 24 bits each. Surface class is part of the cache identity.
constexpr unsigned sampler_surface_class(bool native,unsigned surface,FilterOverrides opts) noexcept {
    if(!native || !surface || (!opts.mode && opts.anisotropy<=1.f))return 0;
    return opts.mode?surface:1u;
}
constexpr uint64_t sampler_key(uint32_t m0,uint32_t m1,unsigned surface) noexcept {
    return uint64_t(m0&0xffffffu)|(uint64_t(m1&0xffffffu)<<24)|(uint64_t(surface)<<48);
}
} // namespace tls_vk_tev
