#pragma once
#include <array>
#include <cstdint>
namespace tls_graphics::dof {
// API-independent representation of the guarded copy ancestry in
// tls_dof_high_v1.inl. Native consumers carry exact immutable copy serials.
struct Ref { uint32_t address=0,serial=0;int w=0,h=0; };
constexpr bool same(Ref a,Ref b) noexcept {
    return a.serial!=0 && a.serial==b.serial && a.address==b.address && a.w==b.w && a.h==b.h;
}
constexpr bool supported_extent(int w,int h) noexcept {return w>=128&&h>=128&&w<=2048&&h<=2048;}
struct Chain {
    unsigned stage=0;
    uint64_t base_draw=0,blur1_draw=0,blur2_draw=0;
    Ref depth{},color{},source{},pass1{},pass2{};
    void reset() noexcept {*this=Chain{};}
    // Return true only for the source that the original High mode snapshots.
    bool copy(Ref r,uint64_t draw,bool is_depth,bool xfb) noexcept {
        if(xfb){reset();return false;}
        auto begin_depth=[&]{reset();if(is_depth&&r.w==640&&r.h>=200&&r.h<=528&&!(r.h&1)){stage=1;depth=r;base_draw=draw;}};
        switch(stage){
        case 1:
            if(!is_depth&&r.w==depth.w&&r.h==depth.h&&draw==base_draw){stage=2;color=r;}
            else begin_depth();break;
        case 2:
            if(!is_depth&&r.w*2==depth.w&&r.h*2==depth.h&&draw==base_draw){stage=3;source=r;return true;}
            else begin_depth();break;
        case 4:
            if(!is_depth&&r.w==source.w&&r.h==source.h&&draw==blur1_draw&&r.address!=source.address){stage=5;pass1=r;}
            else begin_depth();break;
        case 6:
            if(!is_depth&&r.w==source.w&&r.h==source.h&&draw==blur2_draw&&r.address!=pass1.address){stage=7;pass2=r;}
            else begin_depth();break;
        default:begin_depth();break;
        }
        return false;
    }
    bool before_draw(uint64_t draw,const std::array<Ref,3>& slots) noexcept {
        switch(stage){
        case 3:if(draw==base_draw+1&&same(slots[0],source)){stage=4;blur1_draw=draw;}else reset();break;
        case 5:if(draw==blur1_draw+1&&same(slots[0],pass1)){stage=6;blur2_draw=draw;}else reset();break;
        case 7:{bool match=draw==blur2_draw+1&&same(slots[0],color)&&same(slots[1],depth)&&same(slots[2],pass2);reset();return match;}
        default:break;
        }
        return false;
    }
};
} // namespace tls_graphics::dof
