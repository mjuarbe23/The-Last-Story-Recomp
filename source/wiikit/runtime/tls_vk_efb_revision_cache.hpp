#pragma once
// Temporal EFB-copy identity. Wii EFB copy destinations are guest addresses,
// not immutable image identities: successive copies to the same address may
// have different content, dimensions, and serials. Immutable draw descriptors
// must resolve the precise producer captured when the GX draw was recorded.
// Policy follows Dolphin's address-indexed cache/invalidation/resource-lifetime
// principles but is implemented independently for the native recomp.
#include <cstdint>
#include <array>
#include <cstddef>
#include <type_traits>

namespace tls_vk_efb_revision_cache {
// Scale squared: each retained RGBA copy grows in both dimensions. The heap
// capacity is an upper bound, not current free VRAM. Reserve at least three
// quarters of it for all other renderer/driver/application allocations.
inline constexpr uint64_t BASE_BUDGET = 512ull * 1024 * 1024;
inline constexpr uint64_t scaled_budget(int scale, uint64_t local_heap_bytes) {
    const uint64_t s = scale < 1 ? 1 : scale > 6 ? 6 : scale;
    const uint64_t target = BASE_BUDGET * s * s;
    const uint64_t cap = local_heap_bytes ? local_heap_bytes / 4 : BASE_BUDGET;
    return target < cap ? target : cap;
}
inline constexpr uint64_t remaining_budget(uint64_t budget, uint64_t used) {
    return used < budget ? budget - used : 0;
}

template<typename Active, typename Retired>
auto find(const Active& active, const Retired& retired,
          uint32_t address, uint32_t required_serial)
    -> const typename Active::mapped_type* {
    // Exact producer is mandatory when the GX capture recorded a serial.
    // Do NOT accept a newer copy merely because serial >= required_serial.
    const auto it=active.find(address);
    if (it!=active.end() && it->second.has_pixels &&
        (!required_serial || it->second.serial==required_serial))
        return &it->second;
    if (required_serial) {
        for (auto old=retired.rbegin(); old!=retired.rend(); ++old) {
            if (old->addr==address && old->serial==required_serial && old->has_pixels)
                return &*old;
        }
    }
    return nullptr;
}

template<typename Handle, std::size_t N, typename Active, typename Retired>
Handle unused_descriptor_set(const std::array<Handle,N>& all,
                             std::size_t first, std::size_t count,
                             const Active& active, const Retired& retired) {
    if(first>N || count>N-first)return Handle{};
    for(std::size_t i=first;i<first+count;++i) {
        const Handle handle=all[i];
        if(handle==Handle{})continue;
        bool taken=false;
        for(const auto& [address,entry]:active) {
            (void)address;
            if(entry.set==handle){taken=true;break;}
        }
        if(!taken)for(const auto& entry:retired)
            if(entry.set==handle){taken=true;break;}
        if(!taken)return handle;
    }
    return Handle{};
}
}
