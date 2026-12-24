#pragma once
// Present a Wii XFB copy, not the entire 640x528 embedded framebuffer.
// This is only the readback-based diagnostic preview; Vulkan still rasterizes
// all pixels and remains separate from the original OpenGL renderer.
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>
namespace tls_vk_xfb {
struct Rect { int x, y, width, height; };
// WiiKit's OpenGL backend uses bottom-origin GX EFB copy coordinates. The
// Vulkan renderer stores the EFB top-first with a positive-height viewport.
inline bool from_gx(int x,int y,int w,int h,int efb_w,int efb_h,Rect& out) noexcept {
    if(x<0||y<0||w<=0||h<=0||efb_w<=0||efb_h<=0||
       x>efb_w||y>efb_h||w>efb_w-x||h>efb_h-y)return false;
    out={x,efb_h-y-h,w,h};
    return true;
}
inline bool to_preview(const std::uint8_t* raw,std::size_t raw_size,
                       int efb_w,int efb_h,Rect r,
                       int dest_w,int dest_h,
                       std::vector<std::uint8_t>& out) {
    if(!raw||efb_w<=0||efb_h<=0||dest_w<=0||dest_h<=0 ||
       r.x<0||r.y<0||r.width<=0||r.height<=0 ||
       r.x>efb_w||r.y>efb_h||r.width>efb_w-r.x||r.height>efb_h-r.y ||
       raw_size/4 < (std::size_t)efb_w*(std::size_t)efb_h ||
       (std::size_t)dest_w > SIZE_MAX/4/(std::size_t)dest_h)
        return false;
    out.resize((std::size_t)dest_w*(std::size_t)dest_h*4u);
    for(int dy=0;dy<dest_h;++dy){
        const int sy=r.y+(int)((std::uint64_t)dy*(std::uint64_t)r.height/dest_h);
        for(int dx=0;dx<dest_w;++dx){
            const int sx=r.x+(int)((std::uint64_t)dx*(std::uint64_t)r.width/dest_w);
            const std::size_t src=((std::size_t)sy*efb_w+sx)*4;
            const std::size_t dst=((std::size_t)dy*dest_w+dx)*4;
            std::memcpy(out.data()+dst,raw+src,4);
        }
    }
    return true;
}
} // namespace tls_vk_xfb
