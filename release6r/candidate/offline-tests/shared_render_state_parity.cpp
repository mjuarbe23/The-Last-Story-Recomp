// Extracted baseline calculations from Unified Step 1 (see README).
#include "tls_graphics_pixel_uniforms.hpp"
#include "tls_vk_tev_uniforms.hpp"
#include "tls_vk_pe_state.hpp"
#include "tls_vk_tev_bindings.hpp"
#include "tls_vk_mip_chain.hpp"
#include <cassert>
#include <cstdio>
#include <random>
#include <array>
#include <cstring>
struct OldGLUniforms {                                // gxshader.cpp's uniform block PS (std140)
    int32_t reg[4][4], konst[4][4], alpha[4];
    float texdim[8][4];
    int32_t indscale[4][4], indmtx[6][4];
    int32_t fogi[4];
    float fogf[4], fogk[3][4];
};
namespace old_gl {
uint32_t bp[256],xf[0x1058];int32_t tev_reg[4][4],tev_konst[4][4];int S;
int32_t s11(uint32_t v) { return (int32_t)((v & 0x7FF) << 21) >> 21; }
int32_t s10(uint32_t v) { return (int32_t)((v & 0x3FF) << 22) >> 22; }
float fx(uint32_t a) { float f; std::memcpy(&f, &xf[a], 4); return f; }
OldGLUniforms build(){
    OldGLUniforms u{};
    std::memcpy(u.reg, tev_reg, sizeof u.reg);
    std::memcpy(u.konst, tev_konst, sizeof u.konst);
    u.alpha[0] = (int32_t)(bp[0xF3] & 255);
    u.alpha[1] = (int32_t)(bp[0xF3] >> 8 & 255);
    u.alpha[2] = (int32_t)(bp[0x42] & 255);
    for (int m = 0; m < 8; ++m) {
        uint32_t img0 = bp[0x88 + (m & 3) + (m >= 4 ? 0x20 : 0)];
        u.texdim[m][0] = 1.0f / (float)(((img0 & 0x3FF) + 1) * 128);
        u.texdim[m][1] = 1.0f / (float)(((img0 >> 10 & 0x3FF) + 1) * 128);
        u.texdim[m][2] = (float)(((bp[0x30 + 2 * m] & 0xFFFF) + 1) * 128);
        u.texdim[m][3] = (float)(((bp[0x31 + 2 * m] & 0xFFFF) + 1) * 128);
    }
    for (int i = 0; i < 4; ++i) {
        uint32_t r = bp[0x25 + i / 2] >> (8 * (i & 1));
        u.indscale[i][0] = (int32_t)(r & 15);
        u.indscale[i][1] = (int32_t)(r >> 4 & 15);
    }
    for (int m = 0; m < 3; ++m) {
        uint32_t c0 = bp[0x06 + 3 * m], c1 = bp[0x07 + 3 * m], c2 = bp[0x08 + 3 * m];
        int32_t scale = (int32_t)((c0 >> 22 & 3) | (c1 >> 22 & 3) << 2 | (c2 >> 22 & 3) << 4);
        int32_t r0[4] = {s11(c0), s11(c1), s11(c2), 17 - scale};
        int32_t r1[4] = {s11(c0 >> 11), s11(c1 >> 11), s11(c2 >> 11), 17 - scale};
        std::memcpy(u.indmtx[2 * m], r0, sizeof r0);
        std::memcpy(u.indmtx[2 * m + 1], r1, sizeof r1);
    }
    if (bp[0xF1] >> 21 & 7) {                                  // fog (gxshader.cpp)
        // A and C: a sign, an 8-bit exponent and an 11-bit mantissa, a float's
        // top 20 bits
        uint32_t a = (bp[0xEE] & 0xFFFFF) << 12, c = (bp[0xF1] & 0xFFFFF) << 12;
        std::memcpy(&u.fogf[0], &a, 4);
        std::memcpy(&u.fogf[1], &c, 4);
        // the range's centre is in the viewport's coordinates, the scissor offset in
        u.fogf[2] = (float)((int)(bp[0xE8] & 0x3FF) - s10(bp[0x59]) * 2);
        u.fogf[3] = std::fabs(fx(0x101A));
        u.fogi[0] = (int32_t)(bp[0xEF] & 0xFFFFFF);
        u.fogi[1] = (int32_t)(bp[0xF0] & 31);
        u.fogi[2] = (int32_t)(bp[0xF2] & 0xFFFFFF);
        u.fogi[3] = S;
        for (int i = 0; i < 12; ++i) {
            int j = i < 10 ? i : 9;
            u.fogk[i / 4][i % 4] = (float)(bp[0xE9 + j / 2] >> (12 * (j & 1)) & 0xFFF) / 256.0f;
        }
    }
return u;}
}

// Wii GX pixel-stage std140 uniform data for Vulkan, independent of OpenGL.
// Copied mathematically from *working* wiikit/runtime/video.cpp::set_ps_uniforms.
// Read-only inputs; never touches guest memory, GPU, or existing build files.
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include "gx_render_commands.hpp"
namespace old_vk {
struct alignas(16) PSUniforms {
    int32_t reg[4][4]{},konst[4][4]{},alpha[4]{};
    float texdim[8][4]{};
    int32_t indscale[4][4]{},indmtx[6][4]{},fogi[4]{};
    float fogf[4]{},fogk[3][4]{};
};
static_assert(sizeof(PSUniforms)==512 && alignof(PSUniforms)==16);
static_assert(offsetof(PSUniforms,konst)==64 && offsetof(PSUniforms,alpha)==128 &&
              offsetof(PSUniforms,texdim)==144 && offsetof(PSUniforms,indscale)==272 &&
              offsetof(PSUniforms,indmtx)==336 && offsetof(PSUniforms,fogi)==432 &&
              offsetof(PSUniforms,fogf)==448 && offsetof(PSUniforms,fogk)==464);
inline int32_t s11(uint32_t value) noexcept {
    value &=2047u; return (value&1024u)?int32_t(value)-2048:int32_t(value);
}
inline int32_t s10(uint32_t value) noexcept {
    value &=1023u; return (value&512u)?int32_t(value)-1024:int32_t(value);
}
inline float bit_float(uint32_t value) noexcept {
    float f;std::memcpy(&f,&value,4);return f;
}
// `bp` is the game's current 256-word BP snapshot; `xf` is its 0x1058-word
// XF snapshot. Both must be captured at the specific GX draw's state boundary.
inline PSUniforms build_ps(const std::array<uint32_t,256>& bp,
                          const std::array<uint32_t,0x1058>& xf,
                          const tls_gx_shared::DrawRange& d,
                          int efb_scale=1) noexcept {
    PSUniforms u{};
    for(int i=0;i<4;i++) for(int j=0;j<4;j++){
        u.reg[i][j]=d.tev_color_regs[i][j];
        u.konst[i][j]=d.tev_konst_regs[i][j];
    }
    u.alpha[0]=(int32_t)(bp[0xF3]&255u);
    u.alpha[1]=(int32_t)((bp[0xF3]>>8)&255u);
    u.alpha[2]=(int32_t)(bp[0x42]&255u);
    for(int m=0;m<8;m++){
        uint32_t img0=bp[0x88+(m&3)+(m>=4?0x20:0)];
        u.texdim[m][0]=1.0f / (float)(((img0&0x3ffu)+1u)*128u);
        u.texdim[m][1]=1.0f / (float)((((img0>>10)&0x3ffu)+1u)*128u);
        u.texdim[m][2]=(float)(((bp[0x30+2*m]&0xffffu)+1u)*128u);
        u.texdim[m][3]=(float)(((bp[0x31+2*m]&0xffffu)+1u)*128u);
    }
    for(int i=0;i<4;i++){
        const uint32_t r=bp[0x25+i/2]>>(8*(i&1));
        u.indscale[i][0]=(int32_t)(r&15u);
        u.indscale[i][1]=(int32_t)((r>>4)&15u);
    }
    for(int m=0;m<3;m++){
        const uint32_t c0=bp[0x06+3*m],c1=bp[0x07+3*m],c2=bp[0x08+3*m];
        const int32_t scale=(int32_t)(((c0>>22)&3u)|(((c1>>22)&3u)<<2)|(((c2>>22)&3u)<<4));
        const int32_t row0[4]={s11(c0),s11(c1),s11(c2),17-scale};
        const int32_t row1[4]={s11(c0>>11),s11(c1>>11),s11(c2>>11),17-scale};
        std::memcpy(u.indmtx[2*m],row0,sizeof(row0));
        std::memcpy(u.indmtx[2*m+1],row1,sizeof(row1));
    }
    if((bp[0xF1]>>21)&7u){
        u.fogf[0]=bit_float((bp[0xEE]&0xfffffu)<<12);
        u.fogf[1]=bit_float((bp[0xF1]&0xfffffu)<<12);
        u.fogf[2]=(float)((int)(bp[0xE8]&0x3ffu)-s10(bp[0x59])*2);
        u.fogf[3]=std::fabs(bit_float(xf[0x101A]));
        u.fogi[0]=(int32_t)(bp[0xEF]&0xffffffu);
        u.fogi[1]=(int32_t)(bp[0xF0]&31u);
        u.fogi[2]=(int32_t)(bp[0xF2]&0xffffffu);
        u.fogi[3]=efb_scale;
        for(int i=0;i<12;i++){
            const int j=i<10?i:9;
            u.fogk[i/4][i%4]=(float)((bp[0xE9+j/2]>>(12*(j&1)))&0xfffu)/256.0f;
        }
    }
    return u;
}
} // namespace old_vk


#include <cstdint>
// Vulkan 1.0 VkBlendFactor/VkBlendOp/VkLogicOp numeric values, matching the
// existing x64 dispatch ABI. Decode the same BP 0x41 state as WiiKit OpenGL.
// Source-1 RGB/alpha is the TEV result before the destination-alpha override.
namespace old_pe {
struct State {uint32_t blend,src,dst,op,mask,logic,logic_op;};
constexpr State decode(uint32_t cm,bool has_alpha) noexcept {
    State out{0,1,0,0,((cm&8u)?7u:0u)|(((cm&16u)&&has_alpha)?8u:0u),0,0};
    if(cm&1u){
        out.blend=1;
        if(cm&2048u){out.src=out.dst=1;out.op=2;}
        else {
            const uint32_t da=has_alpha?8u:1u, ida=has_alpha?9u:0u;
            const uint32_t src[]={0,1,4,5,17,18,da,ida};
            const uint32_t dst[]={0,1,15,16,17,18,da,ida};
            out.src=src[(cm>>8)&7u];out.dst=dst[(cm>>5)&7u];
        }
    }else if(cm&2u){out.logic=1;out.logic_op=(cm>>12)&15u;}
    return out;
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


#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
namespace old_mip {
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

namespace old_sampler {
struct SamplerMode {
    uint32_t wrap_s,wrap_t,mag,min,mipmap;
    float lod_bias,min_lod,max_lod;
};
inline SamplerMode gx_sampler(uint32_t m0,uint32_t m1,bool native_mips=false) noexcept {
    // GL's GX wrap array: CLAMP_TO_EDGE, REPEAT, MIRRORED_REPEAT, REPEAT.
    // Vulkan enums: REPEAT 0, MIRRORED_REPEAT 1, CLAMP_TO_EDGE 2.
    constexpr uint32_t wrap[4]={2,0,1,0};
    constexpr uint32_t minf[8]={0,0,0,0,1,1,1,1};
    constexpr uint32_t mipmode[8]={0,0,1,0,0,0,1,0};
    const bool use_mips=((m0>>5u)&3u)!=0;
    auto mode=SamplerMode{wrap[m0&3u],wrap[(m0>>2u)&3u],(m0>>4u)&1u,
            minf[(m0>>5u)&7u],mipmode[(m0>>5u)&7u],
            float(int8_t((m0>>9u)&255u))/32.f,
            float(m1&255u)/16.f,float((m1>>8u)&255u)/16.f};
    if(native_mips){
        // Dolphin RenderState::Generate: reserved wrap 3 behaves as clamp;
        // disabled mipmaps clamp LOD/bias to zero; max LOD wins over min.
        if((m0&3u)==3u)mode.wrap_s=2;
        if(((m0>>2u)&3u)==3u)mode.wrap_t=2;
        if(!use_mips)mode.lod_bias=mode.min_lod=mode.max_lod=0.f;
        else if(mode.min_lod>mode.max_lod)mode.min_lod=mode.max_lod;
    }
    return mode;
}
}

int main(){
 std::mt19937 rng(20261210);size_t uniforms=0,blend=0,depth=0,sampler=0,mip=0;
 for(int k=0;k<10000;k++){
  std::array<uint32_t,256> bp;std::array<uint32_t,0x1058> xf;tls_gx_shared::DrawRange d{};
  for(auto& n:bp)n=rng();for(auto& n:xf)n=rng();
  // Avoid NaN canonicalization differences, use finite XF viewport values.
  xf[0x101A]=0x43A00000u+(rng()&0xFFFFu);int scale=1+k%6;
  for(int i=0;i<4;i++)for(int j=0;j<4;j++){
   old_gl::tev_reg[i][j]=d.tev_color_regs[i][j]=int(rng()&2047)-1024;
   old_gl::tev_konst[i][j]=d.tev_konst_regs[i][j]=int(rng()&2047)-1024;}
  memcpy(old_gl::bp,bp.data(),sizeof(old_gl::bp));memcpy(old_gl::xf,xf.data(),sizeof(old_gl::xf));old_gl::S=scale;
  const auto a=old_gl::build();const auto b=old_vk::build_ps(bp,xf,d,scale);
  const auto c=tls_vk_tev::build_ps(bp,xf,d,scale);
  const auto e=tls_graphics::build_ps(old_gl::bp,old_gl::xf,old_gl::tev_reg,old_gl::tev_konst,scale);
  assert(sizeof(a)==sizeof(b)&&sizeof(b)==sizeof(c));assert(!memcmp(&a,&e,sizeof(a)));assert(!memcmp(&b,&c,sizeof(b)));++uniforms;
 }
 for(unsigned a=0;a<2;a++)for(unsigned cm=0;cm<65536;cm++){
  auto o=old_pe::decode(cm,a);auto n=tls_vk_pe::decode(cm,a);assert(!memcmp(&o,&n,sizeof(o)));
  o=old_pe::decode_single_source(cm,a);n=tls_vk_pe::decode_single_source(cm,a);assert(!memcmp(&o,&n,sizeof(o)));++blend;
  auto gl=tls_graphics::blend_state(cm,a);assert(gl.rgb==bool(cm&8)&&gl.alpha==bool((cm&16)&&a));
  // Independently compare old OpenGL factor selection using neutral factors.
  using F=tls_graphics::BlendFactor;const F da=a?F::DstAlpha:F::One,ida=a?F::InvDstAlpha:F::Zero;
  const F src[]={F::Zero,F::One,F::DstColor,F::InvDstColor,F::SecondAlpha,F::InvSecondAlpha,da,ida};
  const F dst[]={F::Zero,F::One,F::SecondColor,F::InvSecondColor,F::SecondAlpha,F::InvSecondAlpha,da,ida};
  assert(gl.blend==bool(cm&1));if(gl.blend){assert(gl.src==((cm&2048)?F::One:src[(cm>>8)&7]));assert(gl.dst==((cm&2048)?F::One:dst[(cm>>5)&7]));}
  else {assert(gl.logic==bool(cm&2));if(gl.logic)assert(gl.logic_op==((cm>>12)&15));}
 }
 for(unsigned z=0;z<256;z++){auto n=tls_graphics::depth_state(z);assert(n.test==bool(z&1)&&n.write==bool(z&16)&&n.compare==((z>>1)&7));++depth;}
 for(unsigned k=0;k<100000;k++){uint32_t m0=rng(),m1=rng();for(bool native:{false,true}){
  auto o=old_sampler::gx_sampler(m0,m1,native);auto n=tls_vk_tev::gx_sampler(m0,m1,native);assert(o.wrap_s==n.wrap_s&&o.wrap_t==n.wrap_t&&o.mag==n.mag&&o.min==n.min&&o.mipmap==n.mipmap&&o.lod_bias==n.lod_bias&&o.min_lod==n.min_lod&&o.max_lod==n.max_lod);++sampler;}}
 for(unsigned w:{0u,1u,2u,3u,7u,16u,31u,640u,1024u,1025u})for(unsigned h:{0u,1u,2u,3u,7u,16u,31u,528u,1024u,1025u})for(unsigned l=0;l<13;l++){
  auto o=old_mip::layout(w,h,l);auto n=tls_vk_mip::layout(w,h,l);assert(o.count==n.count&&o.bytes==n.bytes);for(unsigned i=0;i<n.count;i++){assert(o.levels[i].width==n.levels[i].width&&o.levels[i].height==n.levels[i].height&&o.levels[i].offset==n.levels[i].offset&&o.levels[i].bytes==n.levels[i].bytes);assert(tls_graphics::mip_extent(w,i)==int(n.levels[i].width));}++mip;}
 for(int s=1;s<=6;s++){auto c=tls_graphics::efb_config(s);assert(c.color.width==640*s&&c.color.height==528*s&&c.depth.width==c.color.width&&c.depth.height==c.color.height&&c.depth.format==tls_graphics::TextureFormat::Depth32F&&c.color.samples==1);}
 printf("PASS: %zu uniform snapshots (both original paths), %zu blend states, %zu depth states, %zu sampler states, %zu mip layouts, 6 EFB sizes\n",uniforms,blend,depth,sampler,mip);
}
