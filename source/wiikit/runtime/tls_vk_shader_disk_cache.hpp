#pragma once
// Local, disposable SPIR-V cache. Exact translated source and compiler identity
// are checked on lookup. A corrupt/missing entry is always a cache miss.
#include "tls_vk_runtime_shaders.hpp"
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <chrono>
namespace tls_vk_shader_disk_cache {
namespace fs=std::filesystem;
inline constexpr size_t max_source=2*1024*1024,max_binary=4*1024*1024;
inline uint64_t hash(const void* p,size_t n,uint64_t h=14695981039346656037ull){
    auto b=static_cast<const unsigned char*>(p);while(n--){h^=*b++;h*=1099511628211ull;}return h;
}
inline std::string hex(uint64_t n){std::ostringstream s;s<<std::hex<<std::setw(16)<<std::setfill('0')<<n;return s.str();}
inline std::string identity(const std::string& compiler,const char* stage,const std::string& source){
    return std::string("TLS-SPIRV-CACHE-v1|vulkan1.0|")+compiler+'\0'+stage+'\0'+source;
}
inline fs::path entry(const fs::path& dir,const std::string& key){return dir/(hex(hash(key.data(),key.size()))+".bin");}
inline bool read_exact(std::istream& in,void* p,size_t n){return bool(in.read(static_cast<char*>(p),std::streamsize(n)));}
inline std::vector<uint32_t> load(const fs::path& dir,const std::string& key) noexcept {
    try {
        if(key.size()>max_source)return {};
        const auto file=entry(dir,key);
        if(!fs::is_regular_file(file)||fs::file_size(file)>max_source+max_binary+32)return {};
        std::ifstream in(file,std::ios::binary);uint64_t sizes[3]{};
        if(!read_exact(in,sizes,sizeof(sizes))||sizes[0]!=key.size()||sizes[1]<20||sizes[1]>max_binary||sizes[1]%4)return {};
        std::string stored(size_t(sizes[0]),'\0');if(!read_exact(in,stored.data(),stored.size())||stored!=key)return {};
        std::vector<uint32_t> words(size_t(sizes[1]/4));
        if(!read_exact(in,words.data(),size_t(sizes[1]))||in.peek()!=std::char_traits<char>::eof()||hash(words.data(),size_t(sizes[1]))!=sizes[2]||!tls_vk_runtime_shaders::valid_binary(words))return {};
        return words;
    }catch(...){return {};}
}
inline void save(const fs::path& dir,const std::string& key,const std::vector<uint32_t>& words) noexcept {
    fs::path temp;
    try{
        if(key.size()>max_source||words.size()>max_binary/4||!tls_vk_runtime_shaders::valid_binary(words))return;
        fs::create_directories(dir);
        const auto file=entry(dir,key);
        if(!load(dir,key).empty())return;
        // Bounded cache; full cache falls back to session-only compilation.
        size_t count=0;uintmax_t bytes=0;
        for(const auto& e:fs::directory_iterator(dir)){if(e.is_regular_file()){++count;bytes+=e.file_size();}if(count>=4096||bytes>256ull*1024*1024)return;}
        temp=file;temp+=std::string(".tmp-")+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
        uint64_t sizes[]={uint64_t(key.size()),uint64_t(words.size()*4),hash(words.data(),words.size()*4)};
        {std::ofstream out(temp,std::ios::binary|std::ios::trunc);out.write(reinterpret_cast<const char*>(sizes),sizeof(sizes));out.write(key.data(),key.size());out.write(reinterpret_cast<const char*>(words.data()),words.size()*4);out.close();if(!out)throw std::runtime_error("cache write failed");}
        // Never remove a valid entry produced by another process. Windows rename
        // refuses replacement; a corrupt existing entry simply remains a miss.
        std::error_code ec;fs::rename(temp,file,ec);if(ec)fs::remove(temp,ec);
    }catch(...){if(!temp.empty()){std::error_code ec;fs::remove(temp,ec);}}
}
inline std::string compiler_identity(const fs::path& exe){
    // The executable's bytes, not merely the path or SDK folder, distinguish versions.
    std::ifstream in(exe,std::ios::binary);if(!in)throw std::runtime_error("cannot read local shader compiler");
    char b[65536];uint64_t h=14695981039346656037ull;uint64_t n=0;
    while(in){in.read(b,sizeof(b));auto got=in.gcount();h=hash(b,size_t(got),h);n+=uint64_t(got);}
    if(!in.eof()||!n)throw std::runtime_error("cannot identify local shader compiler");
    return hex(h)+":"+std::to_string(n);
}
}
