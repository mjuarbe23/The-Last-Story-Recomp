#pragma once
// Exact GX viewport / supported XF texgen-0 projection for the Vulkan mirror.
// Verified against formulas used in wiikit/runtime/video.cpp and gxshader.cpp.
// Vulkan's positive-height viewport is top-first; GX scissor/copy is bottom-first.
// This module has no Vulkan, GL, driver, allocation, or operating-system dependencies.
#include "video.h"
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <algorithm>

namespace tls_vk_gx_projection {
inline float bits_float(uint32_t v) noexcept {
    float out; std::memcpy(&out,&v,sizeof(out));return out;
}
inline float xf_float(const uint32_t* xf,unsigned addr) noexcept {return bits_float(xf[addr]);}
inline int sign10(uint32_t v) noexcept {return (v&512u) ? int(v&1023u)-1024 : int(v&1023u);}
inline bool finite(float x) noexcept {return std::isfinite(x);}
// WiiKit GL stores Wii row 0 at GL texture row 0. The recovered Vulkan
// TEV shader preserves that numerical Y convention (it does not add an
// API-specific flip). With positive VkViewport height, the identical XY
// transform places Wii row 0 at Vulkan image row 0. No second flip.
struct NativeViewport {float x,y,width,height;};
inline bool native_viewport_regs(const uint32_t* xf,uint32_t scissor_offset,NativeViewport& out) noexcept {
    const float wd=std::fabs(xf_float(xf,0x01A)),ht=std::fabs(xf_float(xf,0x01B));
    const float x=xf_float(xf,0x01D)-wd-float(sign10(scissor_offset)*2);
    const float y=xf_float(xf,0x01E)-ht-float(sign10(scissor_offset>>10)*2);
    out={x,y,2.f*wd,2.f*ht};
    return finite(x)&&finite(y)&&finite(out.width)&&finite(out.height)&&out.width>0&&out.height>0;
}
inline bool native_viewport(const uint32_t* xf,uint32_t scissor_offset,NativeViewport& out) noexcept {return native_viewport_regs(xf+0x1000,scissor_offset,out);}
// GX EFB copy/scissor coordinates in this WiiKit build are top-first. The
// legacy diagnostic CPU projector instead inverted Y; retain that old path.
inline int efb_rect_y(int y,int h,int efb_h,bool native) noexcept {
    return native?y:efb_h-y-h;
}
inline bool row(const uint32_t* xf,uint32_t idx,const std::array<float,4>& v,float& result) noexcept {
    if(idx > 0x1058u-4u) return false;
    result=0;
    for(unsigned c=0;c<4;++c){const float f=xf_float(xf,idx+c);
        if(!finite(f))return false;
        result+=f*v[c];
    }
    return finite(result);
}
// Mirror the supported matrix type-0 transform from gxshader.cpp (including
// source selection, matrix indexing, dual texture matrix and q=0 behavior).
// Returns false for unsupported types so callers never silently substitute an
// unrelated direct UV. The full shader is still required for complete parity.
inline bool texcoord(const uint32_t* xf,const GVtx& v,unsigned coord,
                     std::array<float,2>& uv) noexcept {
    if(coord>=8u)return false;
    const uint32_t num=xf[0x103F]&15u;
    if(coord>=num){uv={0.f,0.f};return true;}
    const uint32_t tg=xf[0x1040+coord];
    const uint32_t type=(tg>>4)&7u, src=(tg>>7)&31u;
    const bool proj=((tg>>1)&1u)!=0;
    if(type!=0)return false; // emboss/color texgens need previous varying & lighting
    std::array<float,4> source{0,0,1,1};
    switch(src){
        case 0:source={v.pos[0],v.pos[1],v.pos[2],1};break;
        case 1:source={v.nrm[0],v.nrm[1],v.nrm[2],1};break;
        case 3:source={v.tan[0],v.tan[1],v.tan[2],1};break;
        case 4:source={v.bin[0],v.bin[1],v.bin[2],1};break;
        default:
            if(src>=5&&src<=12){source={v.tc[src-5][0],v.tc[src-5][1],1,1};}
            break;
    }
    if(!((tg>>2)&1u))source[2]=1.0f;
    static constexpr unsigned map_to_index[8]={1,2,3,4,5,6,7,8};
    const uint32_t matrix=uint32_t(v.mtx[map_to_index[coord]])*4u;
    // XF0-0x3FF: position/tex matrices. Never index unknown guest memory.
    if(matrix+11u>=0x400u)return false;
    float u,t,q=1.f;
    if(!row(xf,matrix,source,u)||!row(xf,matrix+4,source,t))return false;
    if(proj&&!row(xf,matrix+8,source,q))return false;
    const bool dual=(xf[0x1012]&1u)!=0;
    if(dual){
        const uint32_t pt=xf[0x1050+coord];
        std::array<float,4> post{u,t,q,1.f};
        if(pt&0x100u){
            const float sq=u*u+t*t+q*q;
            if(sq>0&&finite(sq)){const float inv=1.f/std::sqrt(sq);post={u*inv,t*inv,q*inv,1.f};}
        }
        const uint32_t post_matrix=0x500u+(pt&63u)*4u;
        float pu,ptv,pq;
        if(!row(xf,post_matrix,post,pu)||!row(xf,post_matrix+4,post,ptv)
           ||!row(xf,post_matrix+8,post,pq))return false;
        u=pu;t=ptv;q=pq;
    }
    if(proj||dual){
        if(q==0.f && proj){u=std::clamp(u/2.f,-1.f,1.f);t=std::clamp(t/2.f,-1.f,1.f);}
        else if(q!=0.f){u/=q;t/=q;}
    }
    if(!finite(u)||!finite(t))return false;
    uv={u,t};return true;
}
// Transform exactly as OpenGL vertex GLSL + GL viewport, then re-express the
// resulting EFB pixel position as Vulkan NDC for its positive-height viewport.
inline bool position_depth(const uint32_t* xf,uint32_t bp_scissor_offset,
                     const GVtx& v,std::array<float,3>& ndc) noexcept {
    if(xf[0x1026]>1u)return false;
    const uint32_t matrix=uint32_t(v.mtx[0])*4u;
    if(matrix+11u>=0x400u)return false;
    const std::array<float,4> object{v.pos[0],v.pos[1],v.pos[2],1.f};
    float ex,ey,ez;
    if(!row(xf,matrix,object,ex)||!row(xf,matrix+4,object,ey)
       ||!row(xf,matrix+8,object,ez))return false;
    const float a=xf_float(xf,0x1020),b=xf_float(xf,0x1021),
                c=xf_float(xf,0x1022),d=xf_float(xf,0x1023);
    const float p4=xf_float(xf,0x1024),p5=xf_float(xf,0x1025);
    const float depth_range=xf_float(xf,0x101C),far_depth=xf_float(xf,0x101F);
    const float xs=xf_float(xf,0x101A),ys=xf_float(xf,0x101B),
                xo=xf_float(xf,0x101D),yo=xf_float(xf,0x101E);
    if(!finite(a)||!finite(b)||!finite(c)||!finite(d)||!finite(p4)||!finite(p5)||
       !finite(depth_range)||!finite(far_depth)||
       !finite(xs)||!finite(ys)||!finite(xo)||!finite(yo))return false;
    float clipx,clipy,w;
    if(xf[0x1026]==0){clipx=a*ex+b*ez;clipy=c*ey+d*ez;w=-ez;}
    else{clipx=a*ex+b;clipy=c*ey+d;w=1;}
    if(!(w>0.000001f)||!finite(clipx)||!finite(clipy))return false;
    if(xs<0)clipx=-clipx;
    if(ys<0)clipy=-clipy;
    const float x=clipx/w,y=clipy/w;
    const int offx=sign10(bp_scissor_offset)*2,offy=sign10(bp_scissor_offset>>10)*2;
    const float pixel_x=(xo-float(offx))+x*std::fabs(xs);
    const float pixel_y_bottom=(yo-float(offy))+y*std::fabs(ys);
    const float vx=pixel_x*(2.f/640.f)-1.f;
    const float vy=1.f-pixel_y_bottom*(2.f/528.f);
    // The working OpenGL shader uses GL_ZERO_TO_ONE clip control.
    // Reproduce its GX depth-range transform without inventing a z=0 plane.
    const float z=((p4*ez+p5)*(depth_range/16777216.f) + w*(far_depth/16777216.f))/w;
    if(!finite(vx)||!finite(vy)||!finite(z)||std::fabs(vx)>64.f||std::fabs(vy)>64.f)return false;
    ndc={vx,vy,z};return true;
}
inline bool position(const uint32_t* xf,uint32_t bp_scissor_offset,
                     const GVtx& v,std::array<float,2>& ndc) noexcept {
    std::array<float,3> xyz{};
    if(!position_depth(xf,bp_scissor_offset,v,xyz))return false;
    ndc={xyz[0],xyz[1]};return true;
}
} // namespace tls_vk_gx_projection
