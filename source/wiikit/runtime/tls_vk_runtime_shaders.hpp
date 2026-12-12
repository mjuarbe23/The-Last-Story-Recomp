#pragma once
// Native-only synchronous shader generation/cache. Uses the exact GX generator
// and the same descriptor and varying ABI as the audited precompiled pack.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <stdexcept>
#include <vector>
#include <unordered_map>
namespace tls_vk_runtime_shaders {
inline constexpr uint16_t FIRST=88, LIMIT=2048;
struct Sources {std::string vs,fs; bool dual=false;};
inline void replace_exact(std::string& s,const std::string& a,const std::string& b){
    auto at=s.find(a);if(at==std::string::npos||s.find(a,at+a.size())!=std::string::npos)
        throw std::runtime_error("unexpected GX shader interface");s.replace(at,a.size(),b);
}
inline Sources translate(std::string vs,std::string fs){
    replace_exact(vs,"layout(std140, binding = 0) uniform XFMem { uvec4 xf4[0x416]; };\nuint XU(uint a) { return xf4[a >> 2][a & 3u]; }",
      "layout(std140, set = 0, binding = 9) uniform XFMemA { uvec4 xf4a[0x400]; };\nlayout(std140, set = 0, binding = 10) uniform XFMemB { uvec4 xf4b[0x16]; };\nuint XU(uint a) { return (a < 0x1000u) ? xf4a[a >> 2][a & 3u] : xf4b[(a - 0x1000u) >> 2][a & 3u]; }");
    const char* varyings[]={"vec4 v_col0;","vec4 v_col1;","vec3 v_tc[8];"};
    for(unsigned i=0;i<3;++i){auto loc="layout(location = "+std::to_string(i)+") ";replace_exact(vs,std::string("out ")+varyings[i],loc+"out "+varyings[i]);replace_exact(fs,std::string("in ")+varyings[i],loc+"in "+varyings[i]);}
    replace_exact(fs,"layout(std140, binding = 1) uniform PS {","layout(std140, set = 0, binding = 8) uniform PS {");
    for(unsigned i=0;i<8;++i){auto n=std::to_string(i);replace_exact(fs,"layout(binding = "+n+") uniform sampler2D s"+n+";","layout(set = 0, binding = "+n+") uniform sampler2D s"+n+";");}
    // The GX generator has one possible output difference: destination alpha.
    // Preserve both outputs when it is present. Otherwise use the audited
    // ordinary-source interface, which restored the user's menu.
    const bool dual=fs.find("o_col.a = float(u_alpha.z) / 255.0;")!=std::string::npos;
    if(!dual){replace_exact(fs,"layout(location = 0, index = 0) out vec4 o_col;","layout(location = 0) out vec4 o_col;");replace_exact(fs,"layout(location = 0, index = 1) out vec4 o_blend;","vec4 o_blend;");}
    return {std::move(vs),std::move(fs),dual};
}
struct Binary {std::vector<uint32_t> vs,fs; bool dual=false;};
using CompileFn=std::vector<uint32_t>(*)(const std::string&,const char*,uint16_t);
std::vector<uint32_t> compile_sdk(const std::string&,const char*,uint16_t);
inline bool valid_binary(const std::vector<uint32_t>& w){
    if(w.size()<5||w[0]!=0x07230203||w[4]!=0)return false;
    for(size_t i=5;i<w.size();){size_t n=w[i]>>16;if(!n||n>w.size()-i)return false;i+=n;}return true;
}
class Cache {
    std::vector<Binary> programs_;
    std::unordered_map<std::string,uint16_t> keys_,sources_;
public:
    uint16_t resolve(const std::string& key,const std::string& vs,const std::string& fs,CompileFn compile){
        if(auto it=keys_.find(key);it!=keys_.end())return it->second;
        auto s=translate(vs,fs);auto identity=s.vs+std::string(1,'\0')+s.fs;
        if(auto it=sources_.find(identity);it!=sources_.end()){if(keys_.size()<16384)keys_.emplace(key,it->second);return it->second;}
        if(programs_.size()>=LIMIT-FIRST)throw std::runtime_error("runtime GX shader cache capacity reached");
        const auto id=uint16_t(FIRST+programs_.size());
        auto v=compile(s.vs,"vert",id);auto f=compile(s.fs,"frag",id);
        if(!valid_binary(v)||!valid_binary(f))throw std::runtime_error("runtime shader compiler returned malformed SPIR-V");
        programs_.push_back({std::move(v),std::move(f),s.dual});sources_.emplace(std::move(identity),id);
        if(keys_.size()<16384)keys_.emplace(key,id);
        std::fprintf(stderr,"native Vulkan runtime shader %u compiled (dual=%u)\n",unsigned(id),unsigned(s.dual));return id;
    }
    const Binary* find(uint16_t id) const noexcept {return id>=FIRST&&size_t(id-FIRST)<programs_.size()?&programs_[id-FIRST]:nullptr;}
    uint16_t lookup(const std::string& key) const noexcept {auto i=keys_.find(key);return i==keys_.end()?UINT16_MAX:i->second;}
    size_t size()const noexcept{return programs_.size();}
};
// All capture and draw operations run on the video thread. Binaries persist
// until process exit and IDs are never recycled while a pipeline may use them.
inline Cache& cache(){static Cache c;return c;}
}
