#include "tls_vk_runtime_shaders.hpp"
#include "tls_vk_shader_disk_cache.hpp"
#include <filesystem>
#include <fstream>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif
namespace tls_vk_runtime_shaders {
namespace fs=std::filesystem;
std::vector<uint32_t> compile_sdk(const std::string& source,const char* stage,uint16_t id){
#ifdef _WIN32
    std::wstring raw(32768,L'\0');
    DWORD len=GetEnvironmentVariableW(L"TLS_VK_GLSLANG",raw.data(),DWORD(raw.size()));
    if(!len||len>=raw.size())throw std::runtime_error("native runtime shader compiler not configured");
    raw.resize(len);
    const fs::path exe(raw);if(!exe.is_absolute()||!fs::is_regular_file(exe))throw std::runtime_error("invalid native shader compiler path");
    // Working directory is the newly created isolated test root; never the master.
    const auto dir=fs::current_path()/"runtime-shaders";fs::create_directories(dir);
    const auto disk=fs::current_path()/"vulkan-shader-cache-v1";
    // Compiler identity is computed once per process, not once per GX draw.
    static const auto compiler_id=tls_vk_shader_disk_cache::compiler_identity(exe);
    const auto key=tls_vk_shader_disk_cache::identity(compiler_id,stage,source);
    if(auto hit=tls_vk_shader_disk_cache::load(disk,key);!hit.empty()){
        std::fprintf(stderr,"native Vulkan disk shader hit %u.%s\n",unsigned(id),stage);return hit;
    }
    const std::string stem="gx_"+std::to_string(id)+"."+stage;
    const auto input=dir/stem,output=dir/(stem+".spv");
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
    std::vector<uint32_t> words(size_t(bytes/4));std::ifstream in(output,std::ios::binary);in.read(reinterpret_cast<char*>(words.data()),bytes);if(!in||!valid_binary(words))throw std::runtime_error("invalid runtime SPIR-V");tls_vk_shader_disk_cache::save(disk,key,words);return words;
#else
    (void)source;(void)stage;(void)id;throw std::runtime_error("SDK subprocess implementation is Windows-only");
#endif
}
}
