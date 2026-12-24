#pragma once
#include <cstdint>
#include "tls_graphics_render_state.hpp"
// Vulkan 1.0 VkBlendFactor/VkBlendOp/VkLogicOp numeric values, matching the
// existing x64 dispatch ABI. Decode the same BP 0x41 state as WiiKit OpenGL.
// Source-1 RGB/alpha is the TEV result before the destination-alpha override.
namespace tls_vk_pe {
struct State {uint32_t blend,src,dst,op,mask,logic,logic_op;};
constexpr State decode(uint32_t cm,bool has_alpha) noexcept {
    const auto v=tls_graphics::blend_state(cm,has_alpha);
    constexpr uint32_t factors[]={0,1,4,5,2,3,6,7,8,9,15,16,17,18};
    return {v.blend,factors[static_cast<unsigned>(v.src)],factors[static_cast<unsigned>(v.dst)],
            v.subtract?2u:0u,(v.rgb?7u:0u)|(v.alpha?8u:0u),v.logic,v.logic_op};
}
// The shipped TEV modules are audited at build time: o_col == o_blend
// on every non-discarded fragment. Dolphin selects ordinary source factors
// when there is no separate destination-alpha override. These are exact
// substitutions ONLY for the audited pack, never for arbitrary GX shaders.
constexpr uint32_t single_factor(uint32_t factor) noexcept {
    switch(factor){case 15:return 2;case 16:return 3;case 17:return 6;case 18:return 7;default:return factor;}
}
constexpr State decode_single_source(uint32_t cm,bool has_alpha) noexcept {
    auto out=decode(cm,has_alpha);
    out.src=single_factor(out.src);out.dst=single_factor(out.dst);
    return out;
}
// WiiKit GL efb_clear: color clear is issued only for an enabled RGB/alpha
// write. For RGB8/Z formats its RGBA8 backing image stores opaque alpha.
struct ClearState {bool rgb,alpha,depth;uint32_t rgba;};
constexpr ClearState clear_state(uint32_t rgba,bool rgb,bool alpha,bool depth,
                                 uint32_t format) noexcept {
    const bool color_clear=rgb||alpha;
    return {rgb,color_clear&&(alpha||format!=1u),depth,
            format==1u?rgba:(rgba|0xffu)};
}
}
