#pragma once
#include <cstdint>
#include <cstddef>
#include <algorithm>
#include <array>
namespace tls_graphics {
inline constexpr int EFB_W=640, EFB_H=528;
enum class TextureFormat {RGBA8, Depth32F};
// Backend-neutral resource description. Current adapters consume 2D single-layer
// resources; sample count is explicitly represented for the later MSAA port.
struct TextureConfig {
    int width,height,levels=1,samples=1;
    TextureFormat format=TextureFormat::RGBA8;
    constexpr bool operator==(const TextureConfig& o) const noexcept {
        return width==o.width && height==o.height && levels==o.levels && samples==o.samples && format==o.format;
    }
};
constexpr TextureConfig efb_color(int scale) noexcept {return {EFB_W*scale,EFB_H*scale,1,1,TextureFormat::RGBA8};}
constexpr TextureConfig efb_depth(int scale) noexcept {return {EFB_W*scale,EFB_H*scale,1,1,TextureFormat::Depth32F};}
struct FramebufferConfig {TextureConfig color,depth;};
constexpr FramebufferConfig efb_config(int scale) noexcept {return {efb_color(scale),efb_depth(scale)};}
constexpr int mip_extent(int base,int level) noexcept {return std::max(1,base>>level);}
struct Level {uint32_t width=0,height=0; size_t offset=0,bytes=0;};
struct Chain {std::array<Level,11> levels{}; uint32_t count=0; size_t bytes=0;};
// Wii GX texture dimensions <=1024; no invented mips or duplicate 1x1 levels.
inline Chain layout(uint32_t w,uint32_t h,uint32_t count) noexcept {
    Chain c{};
    if(!w||!h||w>1024||h>1024||!count||count>c.levels.size())return c;
    uint32_t full=1;for(uint32_t d=std::max(w,h);d>1;d>>=1)++full;
    if(count>full)return c;
    for(uint32_t i=0;i<count;++i){
        const uint32_t lw=std::max(1u,w>>i),lh=std::max(1u,h>>i);
        const size_t bytes=size_t(lw)*lh*4u;
        c.levels[i]={lw,lh,c.bytes,bytes};c.bytes+=bytes;
    }
    c.count=count;return c;
}
}
