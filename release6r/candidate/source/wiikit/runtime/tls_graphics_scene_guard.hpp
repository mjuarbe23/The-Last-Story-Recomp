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
    // Native opted-in recovery; OpenGL keeps its original sticky behavior.
    bool recover_native=false, clean_composite_marker=false, saw_thp=false;
    unsigned clean_frames=0;
    uint64_t recoveries=0;
    static constexpr unsigned recovery_frames=60;
    std::array<float,10> camera{};
    std::array<float,4> camera_viewport{}; // XF scale XY and origin XY
    std::array<float,4> camera_rect{0.f,0.f,1.f,1.f}; // resolved viewport normalized to EFB
    unsigned camera_changes=0;
    static float fp(uint32_t w) noexcept { float v; std::memcpy(&v,&w,4); return v; }
    // GL v08 counts frames at XFB copy, not VI present or GPU submission.
    // Keep this state alive across capacity flushes and draw-done interrupts.
    void next_xfb() noexcept {
        if(redraws){suspicious=true;clean_frames=0;}
        else if(recover_native&&suspicious){
            if(clean_composite_marker&&!saw_thp&&eligible>=20&&clears>=3){
                if(++clean_frames>=recovery_frames){suspicious=false;clean_frames=0;++recoveries;}
            }else clean_frames=0;
        }
        clean_composite_marker=false;saw_thp=false;
        ++frame; snapped=false;snapshot_ready=false;have_camera=false;applied=false;
        eligible=clears=redraws=camera_changes=0;
    }
    void clear() noexcept { if(snapped) ++clears; }
    Action before_draw_regs(uint32_t depth,uint32_t blend,const uint32_t* xf,bool thp) noexcept {
        if(!xf)return Action::None;
        saw_thp|=thp;
        const bool perspective=xf[0x26]==0;
        const bool write=(depth&0x10)!=0, opaque=(blend&1)==0;
        if(snapped && perspective && write && opaque){++redraws;return Action::None;}
        if(perspective && write && opaque && !snapped){
            const std::array<float,10> test={fp(xf[0x20]),fp(xf[0x21]),fp(xf[0x22]),fp(xf[0x23]),
                fp(xf[0x24]),fp(xf[0x25]),fp(xf[0x1c])/16777216.f,fp(xf[0x1f])/16777216.f,
                fp(xf[0x1a])<0?-1.f:1.f,fp(xf[0x1b])<0?-1.f:1.f};
            bool good=std::fabs(test[0])>0.001f&&std::fabs(test[2])>0.001f&&
                std::fabs(test[5])>0.0000001f&&std::fabs(test[6])>0.0000001f;
            for(float v:test)good=good&&std::isfinite(v);
            if(good){
                const std::array<float,4> viewport={fp(xf[0x1a]),fp(xf[0x1b]),fp(xf[0x1d]),fp(xf[0x1e])};
                if(have_camera&&(camera!=test||camera_viewport!=viewport))++camera_changes;
                camera=test;camera_viewport=viewport;have_camera=true;++eligible;
            }
        }else if(!perspective&&!snapped&&have_camera&&eligible>=20){
            snapped=true;
            if(suspicious||thp)return Action::None;
            return Action::Snapshot;
        }
        if(snapped&&!perspective&&have_camera&&eligible>=20&&clears>=3&&redraws==0&&!thp&&
           (depth&0x1f)==0x0e&&blend==0x0004b9){
            clean_composite_marker=true;
            if(!snapshot_ready||applied||suspicious)return Action::None;
            // Caller must report successful GPU execution before setting applied.
            return Action::Composite;
        }
        return Action::None;
    }
    Action before_draw(uint32_t depth,uint32_t blend,const uint32_t* xf,bool thp) noexcept {return before_draw_regs(depth,blend,xf?xf+0x1000:nullptr,thp);}
    void snapshot_succeeded() noexcept { if(snapped) snapshot_ready=true; }
    void composite_succeeded() noexcept { applied=true; }
};
}
