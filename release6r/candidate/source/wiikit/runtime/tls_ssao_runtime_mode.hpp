#pragma once
// Render-thread-only mode requests. Commit at the next emulated XFB boundary.
namespace tls_graphics {
struct SsaoRuntimeMode {
    enum Mode { Off=0, Mask=1, On=2, Raw=3, Filtered=4, Depth=5 };
    Mode active=Off, requested=Off, restore=Off, debug_restore=Off;
    static bool debug(Mode m) noexcept { return m>=Raw && m<=Depth; }
    void request(bool shift, bool diagnostic=false) noexcept {
        if(diagnostic){
            if(!debug(requested)){debug_restore=requested;requested=Raw;}
            else if(requested==Raw)requested=Filtered;
            else if(requested==Filtered)requested=Depth;
            else requested=debug_restore;
        }else if(shift){
            if(requested==Mask)requested=restore;
            else {restore=debug(requested)?debug_restore:requested;requested=Mask;}
        }else requested=requested==On?Off:On;
    }
    bool commit() noexcept {
        if(active==requested)return false;
        active=requested;return true;
    }
    static const char* name(Mode m) noexcept {
        switch(m){case On:return "ON";case Mask:return "SCENE MASK";case Raw:return "RAW AO";case Filtered:return "FILTERED AO";case Depth:return "EYE DEPTH";default:return "OFF";}
    }
    const char* status() const noexcept {
        if(active==requested)return name(active);
        switch(requested){case On:return "ON (pending)";case Mask:return "SCENE MASK (pending)";case Raw:return "RAW AO (pending)";case Filtered:return "FILTERED AO (pending)";case Depth:return "EYE DEPTH (pending)";default:return "OFF (pending)";}
    }
};
}
