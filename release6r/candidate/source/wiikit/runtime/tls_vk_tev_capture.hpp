#pragma once
// Verified GPU input ABI and bounded, draw-order-correct Wii GX/TEV snapshots.
// The OpenGL gx_shader_regs function remains the SINGLE source of truth for
// shader-program selection. All output here is host memory, never guest RAM.
#include "video.h"
#include "gx_render_commands.hpp"
#include "tls_vk_tev_uniforms.hpp"
#include "tls_vk_tev_bindings.hpp"
#include "tls_vk_tev_program_db.hpp"
#ifdef TLS_NATIVE_VULKAN
#include "tls_vk_runtime_shaders.hpp"
#include "tls_vk_hybrid_6k.hpp"
#include "tls_vk_xf_intern.hpp"
#include "tls_vk_xf_pages.hpp"
#endif
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <vector>
#include <unordered_map>
#include <cstdlib>
#include <string>

// Same generator used by the working OpenGL renderer.
void gx_shader_gen(const uint32_t*,const uint32_t*,uint8_t,std::string&,std::string&);

namespace tls_vk_tev {
// Exactly matches the OpenGL GVtx buffer; no lossy CPU projection or position
// flattening in a full GX vertex shader pipeline. R8 channels are normalized
// only for colors, and integer for matrix indices.
struct Attribute {uint32_t location,format,offset;};
inline constexpr uint32_t GX_VERTEX_STRIDE=132;
inline constexpr std::array<Attribute,13> GX_VERTEX_ATTRIBUTES = {{
  {0,106,0}, {1,106,12}, {2,106,24}, {3,106,36},
  {4,37,112}, {5,37,116},
  {6,109,48}, {7,109,64}, {8,109,80}, {9,109,96},
  {10,41,120}, {11,41,124}, {12,41,128}
}};
static_assert(sizeof(GVtx)==GX_VERTEX_STRIDE,"Vulkan must use GX's exact 132-byte vertex ABI");
static_assert(offsetof(GVtx,col)==112 && offsetof(GVtx,tc)==48 && offsetof(GVtx,mtx)==120,"unexpected GX layout");

// Generate the *exact* shader key in the same register order as the working
// OpenGL gx_shader_key. Explicit little endian, matching Windows x64 OpenGL.
struct Key {
    std::array<uint8_t,GX_SHADER_REGS_MAX*8> bytes{};
    size_t size=0;
    uint64_t hash=14695981039346656037ull;
    bool valid=false;
};
inline Key make_key(const uint32_t* bp,const uint32_t* xf,uint8_t flags) {
    Key out{};
    if(!bp||!xf)return out;
    const uint32_t channels=xf[0x1009]&3u;
    const uint32_t texgens=xf[0x103f]&15u;
    // Do not call a potentially unbounded code generator with corrupt counts.
    if(channels>2||texgens>8)return out;
    GxShaderReg regs[GX_SHADER_REGS_MAX]{};
    const int n=gx_shader_regs(bp,xf,flags,regs);
    if(n<=0||n>GX_SHADER_REGS_MAX)return out;
    for(int i=0;i<n;++i){
        const uint32_t a=(uint32_t(uint8_t(regs[i].space))<<16)|regs[i].addr;
        for(uint32_t v:{a,regs[i].value})for(unsigned j=0;j<4;++j){
            uint8_t b=uint8_t(v>>(8*j));
            out.bytes[out.size++]=b;
            out.hash^=b;
            out.hash*=1099511628211ull;
        }
    }
    out.valid=true;
    return out;
}
inline uint16_t lookup_program(const Key& key) noexcept {
    if(!key.valid)return UINT16_MAX;
    const auto& index=tls_vk_tev_db::entries;
    auto it=std::lower_bound(index.begin(),index.end(),key.hash,
            [](const tls_vk_tev_db::Entry& e,uint64_t h){return e.hash<h;});
    for(;it!=index.end()&&it->hash==key.hash;++it){
        if(it->length==key.size &&
           std::memcmp(tls_vk_tev_db::key_blob.data()+it->offset,key.bytes.data(),key.size)==0)
            return it->program;
    }
    return UINT16_MAX; // deliberate miss: never guess another shader
}

using XFState=std::array<uint32_t,0x1058>;
// Host shader configuration is part of the native cache identity, as in
// Dolphin ShaderCache. The shipped pack is strictly original fog, no salt.
// Read once, matching gx_shader_gen's process-lifetime configuration.
struct HostShaderConfig {
    int fog=0;
    bool salted=false;
    std::string salt;
    bool use_original_pack(const uint32_t* bp) const noexcept {
        return !salted && (fog==0 || ((bp[0xF1]>>21)&7u)==0);
    }
    std::string runtime_key(const Key& k,const uint32_t* bp) const {
        std::string bytes(reinterpret_cast<const char*>(k.bytes.data()),k.size);
        if(use_original_pack(bp))return bytes;
        // Packed GX keys have a length divisible by eight. Include an explicit
        // separator and host config length, making a distinct namespace.
        return std::string("TLS_HOST_V1:")+std::to_string(fog)+":"+
            (salted?"1:":"0:")+std::to_string(salt.size())+":"+salt+":"+bytes;
    }
};
inline const HostShaderConfig& host_shader_config(){
    static const HostShaderConfig config=[] {
        HostShaderConfig c;const char* f=std::getenv("TLS_FOG_QUALITY");
        if(f && (!std::strcmp(f,"High")||!std::strcmp(f,"high")))c.fog=1;
        if(f && (!std::strcmp(f,"Ultra")||!std::strcmp(f,"ultra")))c.fog=2;
        if(const char* v=std::getenv("WIIKIT_SHADERSALT")){c.salted=true;c.salt=v;}
        return c;
    }();return config;
}

// Native-only cache-miss resolution. Reconstruct representative GX states
// from the exact packed keys, generate the ORIGINAL shader pair and compare
// complete source strings, not register similarity or a source hash alone.
// No different shader or omitted draw is permitted. A genuinely new program
// still needs compilation; the existing 88 modules are unchanged.
class ExactSourceCache {
    struct Program { std::string vs,fs; bool valid=false; };
    std::array<Program,88> programs_{};
    std::unordered_map<std::string,uint16_t> resolved_;
    bool initialized_=false;
    static uint32_t read_word(const uint8_t* p) noexcept {
        return uint32_t(p[0])|(uint32_t(p[1])<<8)|(uint32_t(p[2])<<16)|(uint32_t(p[3])<<24);
    }
    void initialize() {
        // The first (lowest offset) entry per program is its original
        // compilation key; aliases must not define the reference.
        std::array<const tls_vk_tev_db::Entry*,88> representatives{};
        for(const auto& e:tls_vk_tev_db::entries)
            if(e.program<representatives.size() && (!representatives[e.program] ||
                    e.offset<representatives[e.program]->offset)) representatives[e.program]=&e;
        for(size_t i=0;i<representatives.size();++i){
            const auto* e=representatives[i];
            if(!e||e->length%8||size_t(e->offset)+e->length>tls_vk_tev_db::key_blob.size())continue;
            std::array<uint32_t,256> bp{};XFState xf{};uint8_t flags=0;bool valid=true;
            const auto* p=tls_vk_tev_db::key_blob.data()+e->offset;
            for(size_t j=0;j<e->length;j+=8){
                const uint32_t a=read_word(p+j),v=read_word(p+j+4),addr=a&65535u;
                if((a>>16)=='b'&&addr<bp.size())bp[addr]=v;
                else if((a>>16)=='x'&&addr<xf.size())xf[addr]=v;
                else if((a>>16)=='v'&&addr==0&&v<=255)flags=uint8_t(v);
                else {valid=false;break;}
            }
            if(!valid)continue;
            const auto check=make_key(bp.data(),xf.data(),flags);
            if(!check.valid||check.size!=e->length||std::memcmp(check.bytes.data(),p,e->length)!=0)continue;
            gx_shader_gen(bp.data(),xf.data(),flags,programs_[i].vs,programs_[i].fs);
            programs_[i].valid=true;
        }
        initialized_=true;
    }
public:
    static constexpr size_t MAX_KEYS=4096;
    size_t cached_keys() const noexcept {return resolved_.size();}
    uint16_t resolve_miss(const Key& key,const uint32_t* bp,const uint32_t* xf,uint8_t flags) {
        if(!key.valid||!bp||!xf||key.size>key.bytes.size())return UINT16_MAX;
        // The precompiled pack was built with original fog and no shader salt.
        // Do not claim equivalent binaries if generator settings differ.
        const char* fog=std::getenv("TLS_FOG_QUALITY");
        if((fog&&std::strcmp(fog,"Original")!=0&&std::strcmp(fog,"original")!=0&&*fog)||
            std::getenv("WIIKIT_SHADERSALT"))return UINT16_MAX;
        const std::string bytes(reinterpret_cast<const char*>(key.bytes.data()),key.size);
        if(const auto it=resolved_.find(bytes);it!=resolved_.end())return it->second;
        if(!initialized_)initialize();
        std::string vs,fs;gx_shader_gen(bp,xf,flags,vs,fs);
        uint16_t result=UINT16_MAX;
        for(uint16_t i=0;i<programs_.size();++i){
            const auto& p=programs_[i];
            if(p.valid&&p.vs==vs&&p.fs==fs){result=i;break;}
        }
        if(resolved_.size()<MAX_KEYS)resolved_.emplace(bytes,result);
        return result;
    }
};
struct DrawState {
    uint16_t shader_id=UINT16_MAX; // program_000..087 or unknown
    uint16_t reserved=0;
    uint32_t first_vertex=0,vertex_count=0;
    uint64_t key_hash=0;
    std::shared_ptr<const XFState> xf;
#ifdef TLS_NATIVE_VULKAN
    std::shared_ptr<const tls_vk_xf_pages::Snapshot> paged_xf;
#endif
    bool has_xf()const noexcept {
#ifdef TLS_NATIVE_VULKAN
        if(paged_xf)return true;
#endif
        return bool(xf);
    }
    const void* xf_identity()const noexcept {
#ifdef TLS_NATIVE_VULKAN
        if(paged_xf)return paged_xf.get();
#endif
        return xf.get();
    }
    const uint32_t* camera_regs()const noexcept {
#ifdef TLS_NATIVE_VULKAN
        if(paged_xf)return paged_xf->camera_regs();
#endif
        return xf?xf->data()+0x1000:nullptr;
    }
    void copy_xf(void* dst)const noexcept {
#ifdef TLS_NATIVE_VULKAN
        if(paged_xf){paged_xf->copy(dst);return;}
#endif
        std::memcpy(dst,xf->data(),sizeof(XFState));
    }
    PSUniforms ps{};
#ifdef TLS_NATIVE_VULKAN
    tls_vk_hybrid::Control hybrid_control{};
    bool hybrid_eligible=false;
#endif
    Bindings bindings{};
};
class DrawCapture {
    int efb_scale_=1;
    uint64_t held_revision_=UINT64_MAX;
    std::shared_ptr<const XFState> held_xf_;
    size_t held_bytes_=0;
    size_t dropped_=0;
#ifdef TLS_NATIVE_VULKAN
    ExactSourceCache source_cache_;
    tls_vk_xf_intern::Batch<XFState> xf_intern_;
    uint64_t intern_hits_=0,intern_new_=0;
    tls_vk_xf_pages::Tracker pages_;
    std::shared_ptr<const tls_vk_xf_pages::Snapshot> held_pages_;
    static bool paged_enabled(){static const bool enabled=[] {const char* v=std::getenv("TLS_VK_6B_LEGACY_XF");return !v||std::strcmp(v,"1");}();return enabled;}
#endif
public:
    // 16 MiB max XF snapshots per frame. Each new draw with unchanged XF
    // shares a single immutable copy (not 16.7 KB copied per draw).
    static constexpr size_t MAX_XF_BYTES=16u*1024u*1024u;
private:
    size_t xf_budget_=MAX_XF_BYTES;
public:
    void set_native_xf_budget(size_t bytes) noexcept {xf_budget_=bytes;}
    void reset_frame() noexcept {
        held_revision_=UINT64_MAX;held_xf_.reset();held_bytes_=0;dropped_=0;
#ifdef TLS_NATIVE_VULKAN
        xf_intern_.clear();held_pages_.reset();pages_.reset_batch();
#endif
    }
    void set_efb_scale(int scale) noexcept {efb_scale_=scale;}
    size_t snapshot_bytes() const noexcept{return held_bytes_;}
    size_t dropped() const noexcept{return dropped_;}
#ifdef TLS_NATIVE_VULKAN
    bool fits_xf(const XFState& xf,uint64_t revision,uint64_t signature)const {
        if(paged_enabled())return held_bytes_<=xf_budget_-sizeof(XFState)||
            (held_pages_&&held_revision_==revision)||bool(pages_.find(signature,xf.data()));
        return held_bytes_<=xf_budget_-sizeof(XFState)||
            (held_xf_&&held_revision_==revision)||bool(xf_intern_.find(signature,xf));
    }
    uint64_t intern_hits()const noexcept{return intern_hits_;}
    uint64_t intern_new()const noexcept{return intern_new_;}
    void mark_xf(size_t addr,size_t count){pages_.mark(addr,count);}
    uint64_t xf_page_bytes()const noexcept{return pages_.copied_bytes;}
    uint64_t xf_page_copies()const noexcept{return pages_.page_copies;}
    void reset_intern_stats() noexcept {intern_hits_=intern_new_=0;pages_.reset();held_pages_.reset();}
#endif
    bool capture(const uint32_t* bp,const XFState& xf,uint64_t xf_revision,
                 const tls_gx_shared::DrawRange& d,DrawState& out,const uint64_t* signature=nullptr) {
        if(!bp){++dropped_;return false;}
        const auto key=make_key(bp,xf.data(),d.vertex_flags);
        if(!key.valid){++dropped_;return false;}
        // Allocate a new immutable XF snapshot only when the state changed.
        // No in-flight state can be retroactively modified by a later draw.
#ifdef TLS_NATIVE_VULKAN
        if(signature&&paged_enabled()){
            if(!held_pages_||held_revision_!=xf_revision){
                const bool known=bool(pages_.find(*signature,xf.data()));
                if(!known&&held_bytes_>xf_budget_-sizeof(XFState)){++dropped_;return false;}
                held_pages_=pages_.capture(*signature,xf.data());held_revision_=xf_revision;
                if(known)++intern_hits_;else{held_bytes_+=sizeof(XFState);++intern_new_;}
            }
            out.paged_xf=held_pages_;
        }else
#endif
        if(!held_xf_||held_revision_!=xf_revision){
            std::shared_ptr<const XFState> found;
#ifdef TLS_NATIVE_VULKAN
            if(signature)found=xf_intern_.find(*signature,xf);
#endif
            if(found){
                held_xf_=std::move(found);
#ifdef TLS_NATIVE_VULKAN
                ++intern_hits_;
#endif
            }else{
                if(held_bytes_ > xf_budget_-sizeof(XFState)){++dropped_;return false;}
                held_xf_=std::make_shared<const XFState>(xf);
                held_bytes_+=sizeof(XFState);
#ifdef TLS_NATIVE_VULKAN
                if(signature){xf_intern_.remember(*signature,held_xf_);++intern_new_;}
#endif
            }
            held_revision_=xf_revision;
        }
        out.shader_id=lookup_program(key);
#ifdef TLS_NATIVE_VULKAN
        const auto& host=host_shader_config();
        const bool original=host.use_original_pack(bp);
        if(!original)out.shader_id=UINT16_MAX;
        if(original && out.shader_id==UINT16_MAX)
            out.shader_id=source_cache_.resolve_miss(key,bp,xf.data(),d.vertex_flags);
        if(out.shader_id==UINT16_MAX && std::getenv("TLS_VK_GLSLANG")){
            const std::string bytes=host.runtime_key(key,bp);
            auto& runtime=tls_vk_runtime_shaders::cache();
            out.shader_id=runtime.lookup(bytes);
            if(out.shader_id==UINT16_MAX){
                std::string vs,fs;gx_shader_gen(bp,xf.data(),d.vertex_flags,vs,fs);
                // Early exact stage preparation only for a NEW source
                // identity on a high-headroom CPU; warmed hints skip it.
                // Aliases and existing IDs retain lazy lookup.
                const auto before=runtime.size();
                out.shader_id=runtime.resolve_lazy(bytes,vs,fs,tls_vk_runtime_shaders::compile_sdk);
                if(runtime.size()!=before)runtime.prefetch_captured(out.shader_id);
            }
        }
#endif
        out.key_hash=key.hash;
        out.first_vertex=d.first_vertex;
        out.vertex_count=d.vertex_count;
        out.xf=held_xf_;
        // PS uniforms must be frozen on *this* draw, before any next BP/XF
        // update. OpenGL updates them on draw; frame-end snapshots are wrong.
        std::array<uint32_t,256> bp_copy{};
        std::memcpy(bp_copy.data(),bp,256*4);
        out.ps=build_ps(bp_copy,xf,d,efb_scale_);
#ifdef TLS_NATIVE_VULKAN
        if(tls_vk_hybrid::requested()){
            out.hybrid_eligible=tls_vk_hybrid::eligible(bp,xf.data());
            if(out.hybrid_eligible)out.hybrid_control=tls_vk_hybrid::capture(bp,(d.vertex_flags&VTX_COL1)!=0,host_shader_config().fog);
        }
#endif
        out.bindings=make_bindings(d,bp);
        return true;
    }
};
} // namespace tls_vk_tev
