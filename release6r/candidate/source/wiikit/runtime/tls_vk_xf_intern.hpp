#pragma once
#include <cstdint>
#include <cstddef>
#include <cstring>
#include <memory>
#include <unordered_map>
namespace tls_vk_xf_intern {
// Zero-initialized register image has fingerprint zero. XOR each changed
// indexed word out/in; never rely on this fingerprint for identity alone.
inline uint64_t contribution(size_t index,uint32_t word) noexcept {
    if(!word)return 0;
    uint64_t x=(uint64_t(index)<<32)|word;
    x=(x^(x>>30))*0xbf58476d1ce4e5b9ull;
    x=(x^(x>>27))*0x94d049bb133111ebull;
    return x^(x>>31);
}
inline bool write(uint32_t* image,size_t address,size_t count,const uint8_t* words,uint64_t& signature) noexcept {
    if(!std::memcmp(image+address,words,count*4))return false;
    for(size_t i=0;i<count;++i){
        uint32_t value;std::memcpy(&value,words+i*4,4);
        auto& old=image[address+i];
        if(old!=value){signature^=contribution(address+i,old)^contribution(address+i,value);old=value;}
    }
    return true;
}
template<class State> class Batch {
    std::unordered_multimap<uint64_t,std::shared_ptr<const State>> entries;
public:
    std::shared_ptr<const State> find(uint64_t signature,const State& state) const {
        const auto range=entries.equal_range(signature);
        for(auto it=range.first;it!=range.second;++it)
            if(!std::memcmp(it->second->data(),state.data(),sizeof(State)))return it->second;
        return {};
    }
    void remember(uint64_t signature,const std::shared_ptr<const State>& state){entries.emplace(signature,state);}
    void clear() noexcept {entries.clear();}
};
}
