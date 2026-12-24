#pragma once
#include "tls_vk_texture_pool_6l.hpp"
#include <algorithm>
#include <cstdint>
namespace tls_vk_efb_memory {
using Size=uint64_t;
inline constexpr Size MiB=1024ull*1024ull;
struct Limits{Size page,cap;};
inline Limits limits(Size local_heap,Size efb_budget) noexcept {
    const Size page=local_heap>=8192*MiB?64*MiB:local_heap>=2048*MiB?32*MiB:16*MiB;
    const Size requested=local_heap>=8192*MiB?512*MiB:local_heap>=2048*MiB?128*MiB:48*MiB;
    return {page,std::min(requested,efb_budget/4)};
}
inline Size physical(Size allocated,Size committed,Size leased) noexcept {
    return allocated+(committed-leased);
}
inline Size left(Size budget,Size used) noexcept{return used<budget?budget-used:0;}
}
