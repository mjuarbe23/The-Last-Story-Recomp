#pragma once
#include <chrono>
#include <cstdint>
#include <mutex>
namespace tls_vk_vi_field {
// Existing TLS models one full top-XFB picture at each field. Use its
// programmed field-start blanking (EQU and odd PRB), not a guessed sleep.
// Invalid/unprogrammed modes retain the immediate legacy output phase.
inline std::chrono::nanoseconds active_offset(uint32_t hlw, uint32_t equ,
        uint32_t prb, uint32_t acv, uint32_t halflines, uint32_t sample_hz) noexcept {
    const uint64_t start=3ull*equ+prb;
    if(!hlw||!sample_hz||!acv||!start||start+2ull*acv>halflines)return {};
    return std::chrono::nanoseconds(start*hlw*1000000000ull/sample_hz);
}
struct Request {uint32_t sequence=0,address=0,lines=480;uint64_t cutoff=0;};
// Single writer (hardware clock), one reader (renderer). Publish the address,
// dimensions and FIFO boundary as one immutable request, not separate atomics.
class Mailbox {
    std::mutex mutex_; Request value_{};
public:
    Request publish(uint32_t address,uint32_t lines,uint64_t cutoff) {
        std::lock_guard<std::mutex> lock(mutex_);value_={value_.sequence+1,address,lines,cutoff};return value_;
    }
    Request read(){std::lock_guard<std::mutex> lock(mutex_);return value_;}
};
constexpr bool ready(Request r,uint32_t seen,bool empty,uint64_t front) noexcept {
    return r.sequence!=seen&&(empty||front>r.cutoff);
}
}
