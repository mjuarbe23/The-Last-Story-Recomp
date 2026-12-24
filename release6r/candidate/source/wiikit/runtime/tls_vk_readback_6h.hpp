#pragma once
// Native-only CPU copy readback cache. Images are immutable after the EFB
// conversion; the owner invalidates the destination BEFORE any replacement.
#include <array>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <cstddef>
#include <vector>
#include <new>
namespace tls_vk_readback_6h {
struct Key {uint32_t address,serial,w,h; bool operator==(const Key& o)const noexcept{return address==o.address&&serial==o.serial&&w==o.w&&h==o.h;}};
class Cache {
    struct Entry {Key key{};bool valid=false;std::vector<uint8_t> data;};
    std::array<Entry,8> entries{};size_t next=0;
public:
    void invalidate(uint32_t addr) noexcept {for(auto& e:entries)if(e.valid&&e.key.address==addr)e.valid=false;}
    bool get(Key key,std::vector<uint8_t>& out) const {for(const auto& e:entries)if(e.valid&&e.key==key){out=e.data;return true;}return false;}
    void put(Key key,const std::vector<uint8_t>& out) noexcept {
        // Bound memory to 8 x 640 x 528 x 4 bytes, independent of scale.
        if(!key.w||!key.h||key.w>640||key.h>528||out.size()!=size_t(key.w)*key.h*4)return;
        auto& e=entries[next++%entries.size()];e.valid=false;
        try{e.data=out;e.key=key;e.valid=true;}catch(const std::bad_alloc&){} // optional cache
    }
};
// Same top-left physical sample and zero padding as 6G; no full-size
// intermediate CPU allocation. Caller must wait for the GPU fence first.
inline void sample_rgba(const uint8_t* raw,uint32_t w,uint32_t h,uint32_t scale,uint32_t out_w,uint32_t out_h,std::vector<uint8_t>& out){
    out.assign(size_t(out_w)*out_h*4,0);
    if(!raw||!w||!h||!scale)return;
    const auto cols=std::min(out_w,(w-1)/scale+1),rows=std::min(out_h,(h-1)/scale+1);
    for(uint32_t y=0;y<rows;++y){const auto* src=raw+size_t(y)*scale*w*4;auto* dst=out.data()+size_t(y)*out_w*4;
        if(scale==1)std::memcpy(dst,src,size_t(cols)*4);
        else for(uint32_t x=0;x<cols;++x)std::memcpy(dst+size_t(x)*4,src+size_t(x)*scale*4,4);
    }
}
}
