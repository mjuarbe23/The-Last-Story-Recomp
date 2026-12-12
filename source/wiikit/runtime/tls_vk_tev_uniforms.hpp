#pragma once
// Compatibility adapter; existing Vulkan call sites and uniform ABI unchanged.
#include "tls_graphics_pixel_uniforms.hpp"
#include "gx_render_commands.hpp"
namespace tls_vk_tev {
using tls_graphics::PSUniforms;
using tls_graphics::s11;
using tls_graphics::s10;
using tls_graphics::bit_float;
inline PSUniforms build_ps(const std::array<uint32_t,256>& bp,
                          const std::array<uint32_t,0x1058>& xf,
                          const tls_gx_shared::DrawRange& d,
                          int efb_scale=1) noexcept {
    return tls_graphics::build_ps(bp.data(),xf.data(),d.tev_color_regs,d.tev_konst_regs,efb_scale);
}
}
