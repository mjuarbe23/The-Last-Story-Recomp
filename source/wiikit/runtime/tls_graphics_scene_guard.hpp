#pragma once
// API-independent scene protection derived from the preserved TLS self-shadow
// v3 and SSAO v08 implementations. No API calls or effect execution here.
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
namespace tls_graphics {
struct ThpProtection {
    unsigned copies=0;
    void mark() noexcept { copies=3; }
    bool active() const noexcept { return copies!=0; }
    void finish_xfb() noexcept { if(copies) --copies; }
};
struct SsaoSceneGuard {
    enum class Action : uint8_t { None, Snapshot, Composite };
    uint64_t frame=0;
    bool snapped=false, snapshot_ready=false, have_camera=false, applied=false, suspicious=false;
    unsigned eligible=0, clears=0, redraws=0;
    std::array<float,10> camera{};
    static float fp(uint32_t w) noexcept { float v; std::memcpy(&v,&w,4); return v; }
    // GL v08 counts frames at XFB copy, not VI present or GPU submission.
    // Keep this state alive across capacity flushes and draw-done interrupts.
    void next_xfb() noexcept {
        if(redraws) suspicious=true;
        ++frame; snapped=false;snapshot_ready=false;have_camera=false;applied=false;
        eligible=clears=redraws=0;
    }
    void clear() noexcept { if(snapped) ++clears; }
    Action before_draw(uint32_t depth,uint32_t blend,const uint32_t* xf,bool thp) noexcept {
        if(!xf)return Action::None;
        const bool perspective=xf[0x1026]==0;
        const bool write=(depth&0x10)!=0, opaque=(blend&1)==0;
        if(snapped && perspective && write && opaque){++redraws;return Action::None;}
        if(perspective && write && opaque && !snapped){
            const std::array<float,10> test={fp(xf[0x1020]),fp(xf[0x1021]),fp(xf[0x1022]),fp(xf[0x1023]),
                fp(xf[0x1024]),fp(xf[0x1025]),fp(xf[0x101c])/16777216.f,fp(xf[0x101f])/16777216.f,
                fp(xf[0x101a])<0?-1.f:1.f,fp(xf[0x101b])<0?-1.f:1.f};
            bool good=std::fabs(test[0])>0.001f&&std::fabs(test[2])>0.001f&&
                std::fabs(test[5])>0.0000001f&&std::fabs(test[6])>0.0000001f;
            for(float v:test)good=good&&std::isfinite(v);
            if(good){camera=test;have_camera=true;++eligible;}
        }else if(!perspective&&!snapped&&have_camera&&eligible>=20){
            snapped=true;
            if(suspicious||thp)return Action::None;
            return Action::Snapshot;
        }
        if(snapped&&snapshot_ready&&!applied&&!perspective&&have_camera&&eligible>=20&&clears>=3&&redraws==0&&!thp&&!suspicious&&
           (depth&0x1f)==0x0e&&blend==0x0004b9){
            // Caller must report successful GPU execution before setting applied.
            return Action::Composite;
        }
        return Action::None;
    }
    void snapshot_succeeded() noexcept { if(snapped) snapshot_ready=true; }
    void composite_succeeded() noexcept { applied=true; }
};
}
