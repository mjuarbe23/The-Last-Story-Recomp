#pragma once
// Register-driven native fallback only. The original GL/TEV PS ABI is untouched.
#include "tls_graphics_pixel_uniforms.hpp"
#include "tls_vk_cache_io.hpp"
#include <array>
#include <cstdint>
#include <cstddef>
#include <cstdlib>
#include <cstring>
namespace tls_vk_hybrid {
enum class Mode {Disabled, Marker, Explicit, SaltDisabled, BadEnvironment, MarkerUnavailable};
inline Mode mode() noexcept {
    static const Mode enable=[] {
        if(std::getenv("WIIKIT_SHADERSALT"))return Mode::SaltDisabled;
        if(const char* on=std::getenv("TLS_VK_6K_HYBRID")){
            if(!std::strcmp(on,"1"))return Mode::Explicit;
            if(!std::strcmp(on,"0"))return Mode::Disabled;
            return Mode::BadEnvironment;
        }
        try{
            std::error_code ec;
            const auto file=tls_vk_cache_io::root()/"TLS_6O_HYBRID_ONCE";
            const bool exists=std::filesystem::is_regular_file(file,ec);
            if(exists){
                // Consume before any experimental pipeline calls. A driver
                // process crash cannot force the next launch back into hybrid.
                if(std::filesystem::remove(file,ec)&&!ec)return Mode::Marker;
                return Mode::MarkerUnavailable;
            }
            if(ec&&ec!=std::errc::no_such_file_or_directory)return Mode::MarkerUnavailable;
            return Mode::Disabled;
        }catch(...){return Mode::MarkerUnavailable;}
    }();
    return enable;
}
inline bool requested() noexcept {return mode()==Mode::Marker||mode()==Mode::Explicit;}
inline const char* reason() noexcept {
    switch(mode()){
    case Mode::Marker:return "marker";
    case Mode::Explicit:return "explicit environment";
    case Mode::SaltDisabled:return "shader salt diagnostic";
    case Mode::BadEnvironment:return "invalid environment";
    case Mode::MarkerUnavailable:return "marker lookup error";
    default:return "not enabled";
    }
}
struct alignas(16) Control {std::array<uint32_t,72> words{};};
struct alignas(16) Packet {tls_graphics::PSUniforms ps{};Control ctrl{};};
static_assert(sizeof(Control)==288&&offsetof(Packet,ctrl)==512&&sizeof(Packet)==800);
inline constexpr uint32_t stride=1024;
// Keep full BP words for all inputs read by the exact source generator; the
// caller freezes them before the next BP/XF command. No mutable GX pointer.
inline Control capture(const uint32_t* bp,bool col1,unsigned fog) noexcept {
    Control c;auto& w=c.words;
    w[0]=bp[0];w[1]=bp[0x27];w[2]=bp[0xf3];w[3]=bp[0x42];w[4]=bp[0xf1];w[5]=bp[0xe8];w[6]=col1;w[7]=fog;
    for(unsigned j=0;j<16;++j)w[8+j]=bp[0x10+j];
    for(unsigned j=0;j<8;++j)w[24+j]=bp[0x28+j];
    for(unsigned j=0;j<32;++j)w[32+j]=bp[0xc0+j];
    for(unsigned j=0;j<8;++j)w[64+j]=bp[0xf6+j];
    return c;
}
inline bool eligible(const uint32_t* bp,const uint32_t* xf) noexcept {
    // An emboss texgen at index zero reads an uninitialized v_tc[0] in the
    // legacy generator. Never substitute a generic path for undefined state.
    return bp&&xf&&(bp[0]&15u)<=8&&(xf[0x103f]&15u)<=8&&(xf[0x1009]&3u)<=2&&
        (!(xf[0x103f]&15u)||((xf[0x1040]>>4u)&7u)!=1u);
}
}
