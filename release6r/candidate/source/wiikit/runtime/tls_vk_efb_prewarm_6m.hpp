#pragma once
#include <array>
#include <cstdint>
#include <algorithm>
// Shape/count-only data from 6L's actual EFB target allocations (native
// guest extents, independent of internal scale). Startup and later burst
// combined; no game image contents or guest addresses are retained.
namespace tls_vk_efb_prewarm {
struct Shape {uint32_t w,h,count;};
inline constexpr std::array<Shape,4> observed={{{320,224,13},{640,448,6},{80,56,6},{160,112,2}}};
inline constexpr uint64_t budget(uint64_t pool,uint64_t native) noexcept {
    return std::min({uint64_t(192)*1024*1024,pool/2,native/16});
}
}
