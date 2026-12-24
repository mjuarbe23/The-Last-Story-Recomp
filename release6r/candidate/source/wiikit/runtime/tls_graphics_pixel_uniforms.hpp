#pragma once
// Shared Wii GX pixel-stage std140 data for every graphics backend.
// Pure CPU state conversion. API adapters own buffer allocation and upload.
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
namespace tls_graphics {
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
template<class Registers>
inline PSUniforms build_ps(const uint32_t* bp, const uint32_t* xf,
                          const Registers& reg, const Registers& konst,
                          int efb_scale) noexcept {
    PSUniforms u{};
    for(int i=0;i<4;i++) for(int j=0;j<4;j++){
        u.reg[i][j]=reg[i][j];
        u.konst[i][j]=konst[i][j];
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
} // namespace tls_graphics
