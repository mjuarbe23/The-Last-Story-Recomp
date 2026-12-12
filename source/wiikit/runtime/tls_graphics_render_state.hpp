#pragma once
#include <cstdint>
namespace tls_graphics {
struct DepthState {bool test,write; uint32_t compare;};
constexpr DepthState depth_state(uint32_t bp) noexcept {return {bool(bp&1u),bool(bp&16u),(bp>>1)&7u};}
enum class BlendFactor {Zero,One,DstColor,InvDstColor,SrcColor,InvSrcColor,SrcAlpha,InvSrcAlpha,DstAlpha,InvDstAlpha,SecondColor,InvSecondColor,SecondAlpha,InvSecondAlpha};
struct BlendState {bool blend,subtract,logic,rgb,alpha; uint32_t logic_op; BlendFactor src,dst;};
constexpr BlendState blend_state(uint32_t cm,bool has_alpha) noexcept {
    using F=BlendFactor;
    BlendState out{bool(cm&1u),bool((cm&1u)&&(cm&2048u)),bool(!(cm&1u)&&(cm&2u)),bool(cm&8u),bool((cm&16u)&&has_alpha),0,F::One,F::Zero};
    if(out.logic)out.logic_op=(cm>>12)&15u;
    if(out.blend){
        if(out.subtract)out.src=out.dst=F::One;
        else {
            const F da=has_alpha?F::DstAlpha:F::One, ida=has_alpha?F::InvDstAlpha:F::Zero;
            const F src[]={F::Zero,F::One,F::DstColor,F::InvDstColor,F::SecondAlpha,F::InvSecondAlpha,da,ida};
            const F dst[]={F::Zero,F::One,F::SecondColor,F::InvSecondColor,F::SecondAlpha,F::InvSecondAlpha,da,ida};
            out.src=src[(cm>>8)&7u];out.dst=dst[(cm>>5)&7u];
        }
    }
    return out;
}
struct SamplerRegisters {uint32_t wrap_s,wrap_t,mag,min;float bias,min_lod,max_lod;};
constexpr SamplerRegisters sampler_registers(uint32_t m0,uint32_t m1) noexcept {
    return {m0&3u,(m0>>2)&3u,(m0>>4)&1u,(m0>>5)&7u,float(int8_t((m0>>9)&255u))/32.f,float(m1&255u)/16.f,float((m1>>8)&255u)/16.f};
}
}
