#pragma once
// Backend-independent decoder for the already-decoded WiiKit VC_* GX records.
// This is NOT Dolphin's opcode decoder: WiiKit has already decoded FIFO/GX
// memory accesses on the guest thread. Its purpose is Dolphin's separation
// of graphics-command decoding from the API-specific draw implementation.
//
// Source contract: wiikit/runtime/video.h and video.cpp::exec() (Stage 19).
// No SDL, OpenGL, Vulkan or guest-memory accesses here.
#include "video.h"
#include "tls_vk_mip_chain.hpp"
#include <array>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace tls_gx_record {
struct ParseError : std::runtime_error { using std::runtime_error::runtime_error; };
struct Stats {
  uint64_t bp=0, xf=0, draw=0, vertices=0, texup=0, texbind=0,
           texefb=0, frames=0, thp=0, drawdone=0, texretire=0;
};

class Decoder {
  std::array<uint32_t,256> bp_{};
  // Exact used_maps() bit derivation from the OpenGL video.cpp.
  uint32_t used_maps() const noexcept {
    const uint32_t gen=bp_[0];
    const unsigned ntev=((gen>>10)&15u)+1u, nind=(gen>>16)&7u;
    uint32_t used=0;
    for(unsigned s=0;s<ntev;++s) {
      uint32_t t=bp_[0x28+s/2]>>(12*(s&1));
      if(t&0x40u)used|=1u<<(t&7u);
    }
    for(unsigned i=0;i<nind&&i<4;++i)
      used|=1u<<((bp_[0x27]>>(6*i))&7u);
    return used;
  }
  struct Reader {
    const std::vector<uint8_t>& bytes;
    size_t pos=0;
    explicit Reader(const std::vector<uint8_t>& v):bytes(v){}
    size_t left() const noexcept{return bytes.size()-pos;}
    const uint8_t* ptr() const noexcept {return bytes.data()+pos;}
    const uint8_t* take(size_t n) {
      if(n>left())throw ParseError("truncated GX record");
      const uint8_t* q=ptr();pos+=n;return q;
    }
    template<typename T> T get() {
      T x{};const auto* q=take(sizeof(T));std::memcpy(&x,q,sizeof(T));return x;
    }
  };
 public:
  // This decoder retains BP state across record chunks, just as video.cpp does.
  // Each completed command is sent to Sink in its original stream order.
  // Sink API: bp(u32), xf(u16,u16,ptr), draw(u8,u8,ptr,u32,u32),
  // texup(u8,u32,u16,u16,u8,ptr,size_t), texbind(u8,u32),
  // texefb(u8,u32), texretire(u32), frame(), thp_frame(), draw_done().
  template<class Sink> Stats replay(const std::vector<uint8_t>& data,Sink& sink) {
    Reader r(data);Stats stats{};
    while(r.left()) {
      const uint8_t op=r.get<uint8_t>();
      switch(op) {
        case VC_BP: {
          const uint32_t word=r.get<uint32_t>();
          bp_[word>>24]=word&0xFFFFFFu;
          sink.bp(word);++stats.bp;break;
        }
        case VC_XF: {
          const uint16_t a=r.get<uint16_t>(),n=r.get<uint16_t>();
          if(a>=0x1058u||n>0x1058u-a)throw ParseError("XF record outside register array");
          const uint8_t* words=r.take(size_t(n)*4u);
          sink.xf(a,n,words);++stats.xf;break;
        }
        case VC_DRAW: {
          const uint8_t prim=r.get<uint8_t>(),flags=r.get<uint8_t>();
          const uint32_t pieces=r.get<uint32_t>();
          const uint8_t* first=r.ptr();
          // Bounded by remaining bytes; no unchecked pointer arithmetic.
          if(pieces>r.left()/4u)throw ParseError("GX draw piece count exceeds payload");
          uint64_t verts=0;
          for(uint32_t i=0;i<pieces;++i) {
            const uint32_t count=r.get<uint32_t>();
            if(count>r.left()/sizeof(GVtx))throw ParseError("GX vertices exceed payload");
            r.take(size_t(count)*sizeof(GVtx));verts+=count;
          }
          sink.draw(prim,flags,first,pieces,used_maps());
          ++stats.draw;stats.vertices+=verts;break;
        }
        case VC_TEXUP: {
          const uint8_t map=r.get<uint8_t>();const uint32_t id=r.get<uint32_t>();
          const uint16_t w=r.get<uint16_t>(),h=r.get<uint16_t>();
          const uint8_t levels=r.get<uint8_t>();
          const auto chain=tls_vk_mip::layout(w,h,levels);
          if(map>=8||!chain.count)throw ParseError("invalid GX texture upload geometry");
          const uint8_t* base=r.take(chain.bytes);
          sink.texup(map,id,w,h,levels,base,chain.bytes);
          ++stats.texup;break;
        }
        case VC_TEXBIND: {
          const uint8_t map=r.get<uint8_t>();const uint32_t id=r.get<uint32_t>();
          if(map>=8)throw ParseError("invalid GX texture bind unit");
          sink.texbind(map,id);++stats.texbind;break;
        }
        case VC_TEXEFB: {
          const uint8_t map=r.get<uint8_t>();const uint32_t addr=r.get<uint32_t>();
          if(map>=8)throw ParseError("invalid GX EFB bind unit");
          sink.texefb(map,addr);++stats.texefb;break;
        }
        case VC_TEXRETIRE: {
          const uint32_t id=r.get<uint32_t>();
          if(!id)throw ParseError("invalid GX texture retirement ID");
          sink.texretire(id);++stats.texretire;break;
        }
        case VC_FRAME:sink.frame();++stats.frames;break;
        case VC_THP_FRAME:sink.thp_frame();++stats.thp;break;
        case VC_DRAWDONE:sink.draw_done();++stats.drawdone;break;
        default:throw ParseError("unknown GX record opcode " + std::to_string(op));
      }
    }
    return stats;
  }
};
} // namespace tls_gx_record
