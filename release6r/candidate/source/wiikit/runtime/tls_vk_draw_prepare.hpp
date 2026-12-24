#pragma once
#include "tls_vk_gx_projection.hpp"
#include "tls_graphics_efb_geometry.hpp"
#include "gx_render_commands.hpp"
#include <algorithm>
namespace tls_vk_draw_prepare {
struct State {
 int x=0,y=0,w=0,h=0;
 bool nonempty=false,viewport_valid=false;
 tls_vk_gx_projection::NativeViewport viewport{};
};
inline State prepare(const tls_gx_shared::DrawRange& r,const uint32_t* camera,int scale,int height,bool native) noexcept {
 State out;
 const int offx=tls_vk_gx_projection::sign10(r.bp_scissor_offset)*2;
 const int offy=tls_vk_gx_projection::sign10(r.bp_scissor_offset>>10)*2;
 int x0=int((r.bp_scissor_tl>>12)&2047u)-offx;
 int y0=int(r.bp_scissor_tl&2047u)-offy;
 int x1=int((r.bp_scissor_br>>12)&2047u)-offx+1;
 int y1=int(r.bp_scissor_br&2047u)-offy+1;
 x0=std::clamp(x0,0,tls_graphics::EFB_W)*scale;y0=std::clamp(y0,0,tls_graphics::EFB_H)*scale;
 x1=std::clamp(x1,0,tls_graphics::EFB_W)*scale;y1=std::clamp(y1,0,tls_graphics::EFB_H)*scale;
 if(x1<=x0||y1<=y0)return out;
 out.x=x0;out.y=tls_vk_gx_projection::efb_rect_y(y0,y1-y0,height,native);out.w=x1-x0;out.h=y1-y0;out.nonempty=true;
 if(native&&camera)out.viewport_valid=tls_vk_gx_projection::native_viewport_regs(camera,r.bp_scissor_offset,out.viewport);
 return out;
}
}
