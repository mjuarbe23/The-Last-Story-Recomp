#pragma once
#include "tls_graphics_texture.hpp"
#include <cstdint>
#include <stdexcept>
#include <string_view>
namespace tls_graphics {
// The existing OpenGL master resolves depth from sample 0, never an average.
// Keep that policy for all backends; color resolve uses the API's UNORM resolve.
constexpr unsigned msaa_depth_sample=0;
constexpr unsigned parse_msaa(std::string_view setting) noexcept {
    return setting=="2"?2:setting=="4"?4:setting=="8"?8:1;
}
constexpr bool valid_samples(unsigned samples) noexcept {return samples==1||samples==2||samples==4||samples==8;}
constexpr bool supports_msaa(unsigned samples,uint32_t color_mask,uint32_t depth_mask) noexcept {
    return valid_samples(samples) && (color_mask&depth_mask&samples)!=0;
}
struct MultisampledEfbConfig {
    FramebufferConfig draw, resolved;
    unsigned samples;
    constexpr bool needs_resolve() const noexcept{return samples>1;}
    // Additional allocation estimate; backend must check actual allocation requirements too.
    constexpr uint64_t extra_bytes() const noexcept {
        return needs_resolve()?uint64_t(draw.color.width)*draw.color.height*8u*samples:0u;
    }
};
inline MultisampledEfbConfig multisampled_efb(int scale,unsigned samples) {
    if(scale<1||scale>6||!valid_samples(samples))throw std::invalid_argument("invalid EFB multisample configuration");
    auto resolved=efb_config(scale),draw=resolved;
    draw.color.samples=draw.depth.samples=int(samples);
    return {draw,resolved,samples};
}
}
