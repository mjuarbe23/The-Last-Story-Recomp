#pragma once
// Local, disposable SPIR-V cache. Exact translated source and compiler identity
// are checked on lookup. A corrupt/missing entry is always a cache miss.
#include "tls_vk_runtime_shaders.hpp"
#include "tls_vk_cache_io.hpp"
#include <mutex>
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
enum class ReadStatus {hit,missing,corrupt,collision,io_error};
inline const char* label(ReadStatus s){switch(s){case ReadStatus::hit:return "hit";case ReadStatus::missing:return "missing";case ReadStatus::corrupt:return "corrupt";case ReadStatus::collision:return "identity-mismatch";default:return "io-error";}}
inline std::vector<uint32_t> load(const fs::path& dir,const std::string& key,ReadStatus* status=nullptr) noexcept {
    auto fail=[&](ReadStatus s){if(status)*status=s;return std::vector<uint32_t>{};};
    try {
        if(key.size()>max_source)return fail(ReadStatus::corrupt);
        const auto file=entry(dir,key);
        if(!fs::exists(file))return fail(ReadStatus::missing);
        if(!fs::is_regular_file(file))return fail(ReadStatus::io_error);
        if(fs::file_size(file)>max_source+max_binary+32)return fail(ReadStatus::corrupt);
        std::ifstream in(file,std::ios::binary);if(!in)return fail(ReadStatus::io_error);
        uint64_t sizes[3]{};
        if(!read_exact(in,sizes,sizeof(sizes))||sizes[0]>max_source||sizes[1]<20||sizes[1]>max_binary||sizes[1]%4)return fail(ReadStatus::corrupt);
        std::string stored(size_t(sizes[0]),'\0');if(!read_exact(in,stored.data(),stored.size()))return fail(ReadStatus::corrupt);
        std::vector<uint32_t> words(size_t(sizes[1]/4));
        if(!read_exact(in,words.data(),size_t(sizes[1]))||in.peek()!=std::char_traits<char>::eof()||hash(words.data(),size_t(sizes[1]))!=sizes[2]||!tls_vk_runtime_shaders::valid_binary(words))return fail(ReadStatus::corrupt);
        if(stored!=key)return fail(ReadStatus::collision);
        if(status)*status=ReadStatus::hit;return words;
    }catch(...){return fail(ReadStatus::io_error);}
}
inline constexpr size_t max_entries=16384;
inline constexpr uintmax_t max_cache_bytes=512ull*1024*1024;
enum class WriteStatus {saved,repaired,exists,full,invalid,collision,io_error};
inline const char* label(WriteStatus s){switch(s){case WriteStatus::saved:return "saved";case WriteStatus::repaired:return "repaired";case WriteStatus::exists:return "exists";case WriteStatus::full:return "full";case WriteStatus::invalid:return "invalid";case WriteStatus::collision:return "identity-mismatch";default:return "io-error";}}
inline WriteStatus save(const fs::path& dir,const std::string& key,const std::vector<uint32_t>& words) noexcept {
    fs::path temp;
    try{
        static std::mutex mutex;std::lock_guard<std::mutex> lock(mutex);
        if(key.size()>max_source||words.size()>max_binary/4||!tls_vk_runtime_shaders::valid_binary(words))return WriteStatus::invalid;
        fs::create_directories(dir);
        const auto file=entry(dir,key);ReadStatus old;
        if(!load(dir,key,&old).empty())return WriteStatus::exists;
        if(old==ReadStatus::collision)return WriteStatus::collision;
        if(old==ReadStatus::io_error)return WriteStatus::io_error;
        // Count only entries, not abandoned temporary files or compiler scratch.
        // A repair may replace its existing entry even when the count is full.
        size_t count=0;uintmax_t bytes=0;
        for(const auto& e:fs::directory_iterator(dir))if(e.is_regular_file()&&e.path().extension()==".bin"){++count;bytes+=e.file_size();}
        const auto prior=old==ReadStatus::corrupt?fs::file_size(file):0;
        const uintmax_t required=24+key.size()+words.size()*4;
        if(prior>bytes||(old==ReadStatus::missing&&count>=max_entries)||bytes-prior+required>max_cache_bytes)return WriteStatus::full;
        temp=tls_vk_cache_io::temporary(file);
        uint64_t sizes[]={uint64_t(key.size()),uint64_t(words.size()*4),hash(words.data(),words.size()*4)};
        {std::ofstream out(temp,std::ios::binary|std::ios::trunc);out.write(reinterpret_cast<const char*>(sizes),sizeof(sizes));out.write(key.data(),key.size());out.write(reinterpret_cast<const char*>(words.data()),words.size()*4);out.close();if(!out)throw std::runtime_error("cache write failed");}
        if(!tls_vk_cache_io::replace(temp,file)){tls_vk_cache_io::cleanup(temp);return WriteStatus::io_error;}
        // Read back exact key and binary; do not report persistence unless verified.
        if(load(dir,key)!=words)return WriteStatus::io_error;
        return old==ReadStatus::corrupt?WriteStatus::repaired:WriteStatus::saved;
    }catch(...){tls_vk_cache_io::cleanup(temp);return WriteStatus::io_error;}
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
