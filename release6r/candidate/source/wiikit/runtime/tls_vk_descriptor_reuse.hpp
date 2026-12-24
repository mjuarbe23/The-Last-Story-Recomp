#pragma once
#include <array>
#include <cstdint>
#include <cstddef>
#include <unordered_map>
namespace tls_vk_descriptor_reuse {
// All eight image views and samplers must match exactly. Uniform buffers
// and image layout are fixed by the owner; per-draw dynamic offsets remain
// separate. A cache is cleared BEFORE its descriptor pool is reset.
template<class H> struct Key {
    std::array<H,16> handles{};
    bool generic=false; // distinct set-layout ABI
    bool operator==(const Key& rhs)const noexcept{return generic==rhs.generic&&handles==rhs.handles;}
};
template<class H> struct Hash {
    size_t operator()(const Key<H>& k)const noexcept {
        uint64_t h=14695981039346656037ull;
        for(auto v:k.handles){h^=static_cast<uint64_t>(reinterpret_cast<uintptr_t>(v));h*=1099511628211ull;}
        h^=static_cast<uint64_t>(k.generic);h*=1099511628211ull;
        return static_cast<size_t>(h);
    }
};
template<class H> using Cache=std::unordered_map<Key<H>,H,Hash<H>>;
}
