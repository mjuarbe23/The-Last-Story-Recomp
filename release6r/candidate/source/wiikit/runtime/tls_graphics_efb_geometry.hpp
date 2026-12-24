#pragma once
#include "tls_graphics_texture.hpp"
#include <stdexcept>
namespace tls_graphics {
struct EfbRect {int x,y,w,h;};
struct EfbGeometry {
    int scale;
    explicit EfbGeometry(int s):scale(s) {if(s<1||s>6)throw std::invalid_argument("EFB scale outside 1..6");}
    int width() const noexcept{return EFB_W*scale;}
    int height() const noexcept{return EFB_H*scale;}
    bool contains(EfbRect r) const noexcept {return r.x>=0&&r.y>=0&&r.w>0&&r.h>0&&r.x<EFB_W&&r.y<EFB_H&&r.w<=EFB_W-r.x&&r.h<=EFB_H-r.y;}
    EfbRect scaled(EfbRect r) const noexcept{return {r.x*scale,r.y*scale,r.w*scale,r.h*scale};}
    int copy_extent(int n,bool half) const noexcept{return (half?(n+1)/2:n)*scale;}
    size_t guest_sample(int x,int y,int physical_width) const noexcept{return size_t(y)*scale*physical_width+size_t(x)*scale;}
    FramebufferConfig config() const noexcept{return efb_config(scale);}
};
}
