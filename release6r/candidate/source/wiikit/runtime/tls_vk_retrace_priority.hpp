#pragma once
#include <cstdint>
namespace tls_vk_retrace_priority {
// Only defer a chunk queued AFTER the pending retrace. Never reorder GX
// records or readbacks relative to each other; pre-signal work retains 6E policy.
constexpr bool defer(bool enabled, uint32_t seen, uint32_t signaled,
                     uint64_t front, uint64_t cutoff) noexcept {
    return enabled && seen != signaled && front > cutoff;
}
}
