#pragma once
// Disposable driver pipeline cache. Independent of shader source/cache identity.
// Vulkan header version 1: little-endian length/version/vendor/device + 16-byte UUID.
#include <array>
#include <chrono>
#include "tls_vk_cache_io.hpp"
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <stdexcept>
#include <utility>
#include <vector>
namespace tls_vk_pipeline_cache {
namespace fs=std::filesystem;
using Bytes=std::vector<uint8_t>;
inline constexpr size_t max_bytes=64u*1024u*1024u;
struct Identity {uint32_t vendor{},device{},driver{};std::array<uint8_t,16> uuid{};};
inline uint32_t le(const uint8_t* p){return uint32_t(p[0])|uint32_t(p[1])<<8|uint32_t(p[2])<<16|uint32_t(p[3])<<24;}
inline bool valid(const Bytes& b,const Identity& id){
    return b.size()>=32&&b.size()<=max_bytes&&le(b.data())>=32&&le(b.data())<=b.size()&&
        le(b.data()+4)==1&&le(b.data()+8)==id.vendor&&le(b.data()+12)==id.device&&
        std::memcmp(b.data()+16,id.uuid.data(),16)==0;
}
inline uint64_t checksum(const Bytes& b){uint64_t h=14695981039346656037ull;for(auto c:b){h^=c;h*=1099511628211ull;}return h;}
inline fs::path path(const fs::path& dir,const Identity& id){
    static constexpr char hex[]="0123456789abcdef";std::string uuid;for(auto c:id.uuid){uuid+=hex[c>>4];uuid+=hex[c&15];}
    return dir/(std::to_string(id.vendor)+"-"+std::to_string(id.device)+"-"+std::to_string(id.driver)+"-"+uuid+".bin");
}
enum class LoadStatus {Missing, Size, Header, Read, Checksum, Identity, Io, Ok};
inline const char* label(LoadStatus s) noexcept {
    switch(s){case LoadStatus::Missing:return "missing";case LoadStatus::Size:return "size";
    case LoadStatus::Header:return "header";case LoadStatus::Read:return "read";
    case LoadStatus::Checksum:return "checksum";case LoadStatus::Identity:return "identity";
    case LoadStatus::Io:return "io";case LoadStatus::Ok:return "ok";}return "unknown";
}
inline Bytes load(const fs::path& file,const Identity& id,LoadStatus* status=nullptr) noexcept {
    auto set=[&](LoadStatus v){if(status)*status=v;};
    try {
        if(!fs::is_regular_file(file)){set(LoadStatus::Missing);return {};}
        auto n=fs::file_size(file);if(n<48||n>max_bytes+16){set(LoadStatus::Size);return {};}
        std::ifstream in(file,std::ios::binary);uint64_t header[2]{};
        if(!in.read(reinterpret_cast<char*>(header),sizeof(header))||header[0]!=n-16){set(LoadStatus::Header);return {};}
        Bytes b(size_t(header[0]),0);
        if(!in.read(reinterpret_cast<char*>(b.data()),std::streamsize(b.size()))||in.peek()!=std::char_traits<char>::eof()){set(LoadStatus::Read);return {};}
        if(checksum(b)!=header[1]){set(LoadStatus::Checksum);return {};}
        if(!valid(b,id)){set(LoadStatus::Identity);return {};}
        set(LoadStatus::Ok);return b;
    }catch(...){set(LoadStatus::Io);return {};}
}
inline fs::path previous_path(fs::path file){file+=".previous";return file;}
inline Bytes recover(const fs::path& file,const Identity& id,LoadStatus& primary,LoadStatus& previous) noexcept {
    auto b=load(file,id,&primary);if(!b.empty()){previous=LoadStatus::Missing;return b;}
    try{return load(previous_path(file),id,&previous);}catch(...){previous=LoadStatus::Io;return {};}
}
inline bool save(const fs::path& file,const Identity& id,const Bytes& b) noexcept {
    fs::path temp;
    try {
        if(!valid(b,id))return false;
        fs::create_directories(file.parent_path());
        temp=tls_vk_cache_io::temporary(file);
        uint64_t header[]={uint64_t(b.size()),checksum(b)};
        {std::ofstream out(temp,std::ios::binary|std::ios::trunc);out.write(reinterpret_cast<const char*>(header),sizeof(header));out.write(reinterpret_cast<const char*>(b.data()),std::streamsize(b.size()));out.close();if(!out)throw std::runtime_error("pipeline cache write");}
        if(!tls_vk_cache_io::replace(temp,file)){tls_vk_cache_io::cleanup(temp);return false;}return true;
    }catch(...){if(!temp.empty()){std::error_code ec;fs::remove(temp,ec);}return false;}
}
// Keep a checked previous generation. Never replace a good primary when
// retrieval fails, or destroy a good backup with corrupt primary bytes.
inline bool save_recoverable(const fs::path& file,const Identity& id,const Bytes& b) noexcept {
    try {
        if(!valid(b,id))return false;
        auto old=load(file,id);
        if(old==b)return true;
        if(!old.empty()&&!save(previous_path(file),id,old))return false;
        return save(file,id,b);
    }catch(...){return false;}
}
// Shared fallback and retrieval policy; backend supplies the typed Vulkan calls.
template<class Handle,class Create> Handle create(const Bytes& data,Create fn){
    Handle h{};if(!data.empty()&&fn(data.size(),data.data(),&h))return h;
    h={};if(fn(0,nullptr,&h))return h;return {};
}
template<class Read> Bytes retrieve(const Identity& id,Read fn) noexcept {
    try{size_t n=0;if(!fn(&n,nullptr)||n<32||n>max_bytes)return {};Bytes b(n);if(!fn(&n,b.data())||n>b.size())return {};b.resize(n);return valid(b,id)?std::move(b):Bytes{};}catch(...){return {};}
}
}
