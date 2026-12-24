#pragma once
// Driver-keyed startup completion marker; not an index or GPU object cache.
// An interrupted attempt (even with a valid partial cache) stays conservative.
#include "tls_vk_cache_io.hpp"
#include <fstream>
namespace tls_vk_startup_recovery {
namespace fs=std::filesystem;
inline fs::path marker(fs::path cache){cache+=".prewarm-incomplete";return cache;}
struct Start {bool conservative=true,interrupted=false,marked=false;};
inline Start begin(const fs::path& cache,bool cold_or_unavailable) noexcept {
    Start result;
    if(cache.empty())return result;
    fs::path temp;
    try {
        const auto file=marker(cache);
        std::error_code ec;
        result.interrupted=fs::exists(file,ec)||bool(ec);
        fs::create_directories(file.parent_path());
        temp=tls_vk_cache_io::temporary(file);
        {std::ofstream out(temp,std::ios::binary|std::ios::trunc);
         out<<"TLS startup prewarm incomplete v1\n";out.close();
         if(!out){tls_vk_cache_io::cleanup(temp);return result;}}
        result.marked=tls_vk_cache_io::replace(temp,file);
        if(!result.marked)tls_vk_cache_io::cleanup(temp);
        result.conservative=cold_or_unavailable||result.interrupted||!result.marked;
    }catch(...){tls_vk_cache_io::cleanup(temp);}
    return result;
}
// Never clear the marker on teardown, an incomplete prewarm, or an
// unsuccessful conservative final checkpoint. Missing cache is not warm.
inline bool finish(const fs::path& cache,bool complete,bool conservative,bool saved) noexcept {
    if(cache.empty()||!complete||(conservative&&!saved))return false;
    try{std::error_code ec;const auto file=marker(cache);
        fs::remove(file,ec);return !ec&&!fs::exists(file,ec)&&!ec;
    }catch(...){return false;}
}
}
