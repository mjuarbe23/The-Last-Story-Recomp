#include "tls_vk_runtime_shaders.hpp"
#include "tls_vk_shader_disk_cache.hpp"
#include "tls_6e_trace.hpp"
#include <filesystem>
#include <fstream>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif
namespace tls_vk_runtime_shaders {
namespace fs=std::filesystem;
#ifdef _WIN32
static const fs::path& compiler_path(){
    static const auto cached=[] {
    std::wstring raw(32768,L'\0');
    DWORD len=GetEnvironmentVariableW(L"TLS_VK_GLSLANG",raw.data(),DWORD(raw.size()));
    if(!len||len>=raw.size())throw std::runtime_error("native runtime shader compiler not configured");
    raw.resize(len);
    const fs::path exe(raw);if(!exe.is_absolute()||!fs::is_regular_file(exe))throw std::runtime_error("invalid native shader compiler path");
    return exe;
    }();return cached;
}
static const std::string& compiler_id(){static const auto id=tls_vk_shader_disk_cache::compiler_identity(compiler_path());return id;}
#endif
Binary load_cached_pair(const std::string& identity) noexcept {
#ifdef _WIN32
    try{
        const auto sep=identity.find('\0');
        if(sep==std::string::npos||!sep||sep+1>=identity.size())return {};
        const auto vs=identity.substr(0,sep),fs_src=identity.substr(sep+1);
        const auto disk=tls_vk_cache_io::root()/"vulkan-shader-cache-v1";
        auto v=tls_vk_shader_disk_cache::load(disk,tls_vk_shader_disk_cache::identity(compiler_id(),"vert",vs));
        auto f=tls_vk_shader_disk_cache::load(disk,tls_vk_shader_disk_cache::identity(compiler_id(),"frag",fs_src));
        if(v.empty()||f.empty())return {};
        return {std::move(v),std::move(f),fs_src.find("o_col.a = float(u_alpha.z) / 255.0;")!=std::string::npos,identity};
    }catch(...){return {};}
#else
    (void)identity;return {};
#endif
}
std::vector<uint32_t> compile_sdk(const std::string& source,const char* stage,uint16_t id){
#ifdef _WIN32
    const auto& exe=compiler_path();
    static const bool logged=[] { const auto path=tls_vk_cache_io::root().u8string();std::fprintf(stderr,"[TLS Vulkan cache] root=%s compiler=%s max_entries=%zu max_bytes=%llu\n",reinterpret_cast<const char*>(path.c_str()),compiler_id().c_str(),tls_vk_shader_disk_cache::max_entries,(unsigned long long)tls_vk_shader_disk_cache::max_cache_bytes);return true;}();(void)logged;
    // Working directory is the newly created isolated test root; never the master.
    const auto dir=tls_vk_cache_io::root()/"runtime-shaders"/std::to_string(GetCurrentProcessId());
    const auto disk=tls_vk_cache_io::root()/"vulkan-shader-cache-v1";
    // Compiler identity is computed once per process, not once per GX draw.
    const auto key=tls_vk_shader_disk_cache::identity(compiler_id(),stage,source);
    tls_vk_shader_disk_cache::ReadStatus status;
    const auto uid=tls_vk_shader_disk_cache::hex(tls_vk_shader_disk_cache::hash(key.data(),key.size()));
    if(auto hit=tls_vk_shader_disk_cache::load(disk,key,&status);!hit.empty()){
        std::fprintf(stderr,"native Vulkan disk shader hit %u.%s key=%s\n",unsigned(id),stage,uid.c_str());return hit;
    }
    tls_6e_trace::Scope trace("6f_shader_compile_miss",id,std::string(stage)=="vert"?0:1);
    const auto started=std::chrono::steady_clock::now();
    fs::create_directories(dir);
    const std::string stem="gx_"+std::to_string(id)+"."+stage;
    const auto input=dir/stem,output=dir/(stem+".spv");
    struct Scratch {fs::path a,b;~Scratch(){tls_vk_cache_io::cleanup(a);tls_vk_cache_io::cleanup(b);}} scratch{input,output};
    {std::ofstream out(input,std::ios::binary|std::ios::trunc);out.write(source.data(),source.size());if(!out)throw std::runtime_error("cannot write runtime shader source");}
    fs::remove(output);
    const auto quote=[](const fs::path& p){return L"\""+p.wstring()+L"\"";};
    std::wstring kind=std::string(stage)=="vert"?L"vert":L"frag";
    auto cmd=quote(exe)+L" -V --target-env vulkan1.0 -S "+kind+L" -o "+quote(output)+L" "+quote(input);
    STARTUPINFOW si{};si.cb=sizeof(si);PROCESS_INFORMATION pi{};
    if(!CreateProcessW(exe.c_str(),cmd.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,dir.c_str(),&si,&pi))throw std::runtime_error("cannot start existing glslangValidator");
    CloseHandle(pi.hThread);
    const auto wait=WaitForSingleObject(pi.hProcess,35000);
    DWORD code=1;
    if(wait==WAIT_OBJECT_0)GetExitCodeProcess(pi.hProcess,&code);
    else {TerminateProcess(pi.hProcess,1);WaitForSingleObject(pi.hProcess,5000);}
    CloseHandle(pi.hProcess);
    if(wait!=WAIT_OBJECT_0||code!=0)throw std::runtime_error("runtime GX shader compilation failed: "+stem);
    const auto bytes=fs::file_size(output);if(bytes<20||bytes%4||bytes>4*1024*1024)throw std::runtime_error("invalid runtime shader byte count");
    std::vector<uint32_t> words(size_t(bytes/4));std::ifstream in(output,std::ios::binary);in.read(reinterpret_cast<char*>(words.data()),bytes);if(!in||!valid_binary(words))throw std::runtime_error("invalid runtime SPIR-V");const auto saved=tls_vk_shader_disk_cache::save(disk,key,words);
    const auto ms=std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-started).count();
    std::fprintf(stderr,"[TLS Vulkan perf] shader disk miss: id=%u stage=%s elapsed_ms=%lld key=%s reason=%s persistence=%s\n",unsigned(id),stage,(long long)ms,uid.c_str(),tls_vk_shader_disk_cache::label(status),tls_vk_shader_disk_cache::label(saved));return words;
#else
    (void)source;(void)stage;(void)id;throw std::runtime_error("SDK subprocess implementation is Windows-only");
#endif
}
}
