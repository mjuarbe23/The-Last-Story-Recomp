#pragma once
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <thread>
namespace tls_vk_batch {
// One immutable profile per process, shared by capture, validation and GPU
// allocations. No draw reordering or quality changes. Small CPUs retain 6B.
struct Limits {size_t vertices,xf_bytes,xf_slots;};
inline constexpr Limits baseline{262144,16u*1024u*1024u,1024};
inline constexpr Limits expanded{524288,32u*1024u*1024u,2048};
inline constexpr Limits choose(unsigned logical,const char* override_mode=nullptr) noexcept {
    if(override_mode&&std::strcmp(override_mode,"baseline")==0)return baseline;
    if(override_mode&&std::strcmp(override_mode,"expanded")==0)return expanded;
    return logical>=12?expanded:baseline;
}
inline const Limits& native() noexcept {
    static const Limits limits=choose(std::thread::hardware_concurrency(),std::getenv("TLS_VK_BATCH_PROFILE"));
    return limits;
}
inline unsigned descriptor_block() noexcept {
    static const unsigned size=[] {const char* s=std::getenv("TLS_VK_6C_SCALAR_DESCRIPTORS");return s&&std::strcmp(s,"1")==0?1u:16u;}();
    return size;
}
}
