#pragma once
// Bounded, opt-in capture of EXACT missing GX shader keys, using the same
// register field selection as the working OpenGL shader generator.
// Used only in the isolated Vulkan bridge when TLS_VK_MISSING_SHADER_LOG is set.
#include "tls_vk_tev_capture.hpp"
#include <cstdio>
#include <cstdint>
#include <string>
#include <unordered_set>

namespace tls_vk_tev {
class MissingShaderLogger {
    std::FILE* file_ = nullptr;
    std::unordered_set<std::string> keys_;
    size_t written_ = 0, duplicate_ = 0, invalid_ = 0;
public:
    static constexpr size_t MAX_UNIQUE = 1024;
    MissingShaderLogger() = default;
    MissingShaderLogger(const MissingShaderLogger&) = delete;
    MissingShaderLogger& operator=(const MissingShaderLogger&) = delete;
    ~MissingShaderLogger() { close(); }
    bool open(const char* path) {
        close();
        if(!path || !*path) return false;
        file_ = std::fopen(path, "wb");
        return file_ != nullptr;
    }
    void close() {
        if(file_) { std::fflush(file_); std::fclose(file_); file_ = nullptr; }
        keys_.clear();
        written_ = duplicate_ = invalid_ = 0;
    }
    size_t written() const noexcept { return written_; }
    size_t duplicate() const noexcept { return duplicate_; }
    size_t invalid() const noexcept { return invalid_; }
    bool enabled() const noexcept { return file_ != nullptr; }
    bool record(const uint32_t* bp, const uint32_t* xf, uint8_t flags) {
        if(!file_ || written_ >= MAX_UNIQUE) return false;
        const Key key = make_key(bp,xf,flags);
        if(!key.valid) { ++invalid_; return false; }
        // Retain full keys rather than trusting an FNV hash alone.
        std::string bytes(reinterpret_cast<const char*>(key.bytes.data()),key.size);
        if(!keys_.insert(bytes).second) { ++duplicate_; return false; }
        GxShaderReg regs[GX_SHADER_REGS_MAX]{};
        const int n = gx_shader_regs(bp,xf,flags,regs);
        if(n<=0 || n>GX_SHADER_REGS_MAX) { ++invalid_; return false; }
        std::string line;
        char token[64];
        for(int i=0;i<n;++i){
            if(regs[i].space=='v') std::snprintf(token,sizeof(token),"%sv=%X",i?" ":"",regs[i].value);
            else std::snprintf(token,sizeof(token),"%s%c%02X=%X",i?" ":"",regs[i].space,regs[i].addr,regs[i].value);
            line+=token;
        }
        line+='\n';
        if(std::fwrite(line.data(),1,line.size(),file_)!=line.size() || std::fflush(file_)!=0) {
            std::fclose(file_); file_=nullptr; return false;
        }
        ++written_;
        return true;
    }
};
} // namespace tls_vk_tev
