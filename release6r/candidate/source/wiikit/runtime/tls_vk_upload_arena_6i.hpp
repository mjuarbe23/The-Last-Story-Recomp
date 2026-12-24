#pragma once
#include <array>
#include <cstdint>
#include <stdexcept>
namespace tls_vk_upload_arena_6i {
// RGBA8 mip offsets are multiples of four. Align each texture's base to
// 256 for predictable host writes; Vulkan copy offsets remain texel-aligned.
// Failure leaves cursor unchanged. No wrap/overwrite within a recording slot.
inline uint64_t reserve(uint64_t& cursor,uint64_t capacity,uint64_t bytes) noexcept {
    if(!bytes||cursor>capacity||cursor>UINT64_MAX-255)return UINT64_MAX;
    const uint64_t start=(cursor+255)&~uint64_t(255);
    if(start>capacity||bytes>capacity-start)return UINT64_MAX;
    cursor=start+bytes;return start;
}
class Slots {
    std::array<uint64_t,2> serials{};
public:
    void begin(unsigned slot,uint64_t serial,uint64_t completed){
        if(slot>=serials.size()||!serial||completed>=serial||
           serial<=serials[slot]||serials[slot]>completed)
            throw std::logic_error("upload arena slot reused before its fence");
        serials[slot]=serial;
    }
};
inline constexpr uint64_t efb_pool_budget(uint64_t total) noexcept{
    constexpr uint64_t M=1024*1024;
    // Remain inside existing total EFB accounting. Scale the spare image
    // pool to heap/scale-derived EFB budget, not unbounded GPU memory.
    const auto target=total/8;
    return target>=512*M?512*M:target>=128*M?target:total/4<128*M?total/4:128*M;
}
}
