#pragma once
// Cache paths are independent of the process working directory for the installed
// launcher layouts. Keep the v1 files in their existing run-vulkan directory.
#include <atomic>
#include <chrono>
#include <filesystem>
#include <string>
#include <system_error>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
// WinUser maps DrawState to DrawStateA/W; our GX DrawState is a C++ type.
#ifdef DrawState
#undef DrawState
#endif
#else
#include <unistd.h>
#endif
namespace tls_vk_cache_io {
namespace fs=std::filesystem;
inline fs::path root_for(const fs::path& exe,const fs::path& cwd){
    const auto parent=exe.parent_path();
    if(parent.filename()=="unified-graphics-r2")return parent/"run-vulkan";
    if(parent.filename()=="unified-graphics")return parent.parent_path()/"run-vulkan";
    return cwd;
}
inline const fs::path& root(){
    static const auto p=[] {
        auto cwd=fs::current_path();
#ifdef _WIN32
        std::wstring raw(32768,L'\0');
        const auto n=GetModuleFileNameW(nullptr,raw.data(),DWORD(raw.size()));
        if(n&&n<raw.size()){raw.resize(n);return root_for(fs::path(raw),cwd);}
#endif
        return cwd;
    }();return p;
}
inline fs::path temporary(const fs::path& file){
    static std::atomic<unsigned long long> seq{0};
#ifdef _WIN32
    auto pid=GetCurrentProcessId();
#else
    auto pid=getpid();
#endif
    auto tmp=file;tmp+=".tmp-"+std::to_string(pid)+"-"+
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())+"-"+
        std::to_string(seq.fetch_add(1));return tmp;
}
inline bool replace(const fs::path& temp,const fs::path& dest) noexcept {
#ifdef _WIN32
    return MoveFileExW(temp.c_str(),dest.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)!=0;
#else
    std::error_code ec;fs::rename(temp,dest,ec);return !ec;
#endif
}
inline void cleanup(const fs::path& temp) noexcept {if(!temp.empty()){std::error_code ec;fs::remove(temp,ec);}}
}
