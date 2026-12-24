#include "tls_ssao_runtime_mode.hpp"
#include "tls_graphics_scene_guard.hpp"
#include <cassert>
#include <cstring>
#include <cstdio>
using M=tls_graphics::SsaoRuntimeMode;
int main(){
    M m;
    assert(m.active==M::Off&&!m.commit());
    m.request(false);assert(m.requested==M::On&&m.active==M::Off);
    assert(!std::strcmp(m.status(),"ON (pending)"));
    assert(m.commit()&&m.active==M::On&&!m.commit());
    m.request(true);assert(m.active==M::On&&m.requested==M::Mask);assert(m.commit());
    m.request(true);assert(m.requested==M::On);assert(m.commit());
    m.request(false);assert(m.requested==M::Off);assert(m.commit());
    m.request(true);assert(m.commit()&&m.active==M::Mask);
    m.request(true);assert(m.commit()&&m.active==M::Off);
    m.request(false);m.request(false);assert(!m.commit()&&m.active==M::Off);
    m.request(true);m.request(false);assert(m.commit()&&m.active==M::On);
    for(int initial=0;initial<3;++initial){
        for(unsigned bits=0;bits<1024;++bits){M mode;mode.active=mode.requested=static_cast<M::Mode>(initial);
            for(unsigned i=0;i<10;++i){const auto before=mode.active;mode.request(bool(bits&(1u<<i)));assert(mode.active==before);if(i%3==0)mode.commit();}
            mode.commit();assert(mode.active==mode.requested);assert(!mode.commit());
        }
    }
    for(int initial=0;initial<3;++initial){
        M mode;mode.active=mode.requested=static_cast<M::Mode>(initial);
        for(auto expected:{M::Raw,M::Filtered,M::Depth,static_cast<M::Mode>(initial)}){
            mode.request(false,true);assert(mode.requested==expected);assert(mode.commit());assert(mode.active==expected);
        }
    }
    M d;d.request(false,true);assert(d.requested==M::Raw);d.request(false,true);assert(d.requested==M::Filtered);d.request(false,true);assert(d.requested==M::Depth);d.request(false,true);assert(d.requested==M::Off&&!d.commit());
    d.request(false,true);d.commit();d.request(true);assert(d.commit()&&d.active==M::Mask);d.request(true);assert(d.commit()&&d.active==M::Off);
    puts("PASS: diagnostic cycle and restore; pending requests; mask escape");
    puts("PASS: SSAO mode toggles, mask restore, deferred boundary commit and repeated requests (3072 sequences)");
}
