#pragma once
#include <cstdint>
#include <algorithm>
#include <cmath>
#include <unordered_map>
namespace tls_graphics::bloom {
// The original TLS glow-mask lineage: never apply generic scene bloom.
struct Registers { uint32_t depth,format,blend,gen; };
constexpr unsigned producer(Registers r,bool size320,bool size80,unsigned stage) noexcept {
    if(r.depth!=0x00000F || r.format!=0x000040)return 0;
    if(r.blend==0x003118 && r.gen==0x004001 && size320)return 1;
    if(r.blend==0x003219 && r.gen==0x004001 && size80 && stage==1)return 2;
    if(r.blend==0x003438 && r.gen==0x005015 && size80 && (stage==2 || stage==3))return stage+1;
    return 0;
}
constexpr bool composite(Registers r,unsigned slot,bool size80,unsigned stage) noexcept {
    return slot==0 && r.blend==0x003139 && r.depth==0x00000F && r.gen==0x004011 && r.format==0x000040 && size80 && stage==4;
}
// Native copies are immutable versions; scope provenance to the same XFB
// frame (the OpenGL master's cnt.frames increments on XFB copy).
// Batch flushes do not change the frame or invalidate valid provenance.
struct Lineage {
    struct Copy {uint32_t serial;unsigned stage;};
    std::unordered_map<uint32_t,Copy> copies;
    unsigned pending=0;
    unsigned stage(uint32_t address,uint32_t serial) const noexcept {
        auto it=copies.find(address);
        return it!=copies.end() && it->second.serial==serial?it->second.stage:0;
    }
    void copy(uint32_t address,uint32_t serial,int w,int h,bool xfb) {
        if(xfb)copies.clear();
        else {
            copies.erase(address);
            if(w==80&&h==56&&pending)copies.emplace(address,Copy{serial,pending});
        }
        pending=0;
    }
};
struct Settings { int width,height,radius; };
constexpr Settings settings(int mode) noexcept { return mode==2?Settings{640,448,10}:Settings{320,224,5}; }
inline float gain(float value) noexcept {return std::isfinite(value)?std::clamp(value,0.f,2.f):1.f;}
inline constexpr const char* TLS_BLOOM_BLUR_FS=R"(#version 450 core
layout(binding=0) uniform sampler2D u_source;
layout(location=0) uniform ivec2 u_direction;
layout(location=1) uniform int u_radius;
layout(location=2) uniform float u_gain;
layout(location=3) uniform ivec2 u_output_size;
layout(location=0) out vec4 o;
void main(){
    vec2 sz=vec2(textureSize(u_source,0));
    // The source and destination sizes are distinct when upscaling.
    // The explicit destination size comes from location 3.
    vec2 pos=gl_FragCoord.xy/vec2(u_output_size);
    vec2 stepv=vec2(u_direction)/sz;
    vec4 acc=vec4(0);float sum=0;
    float sigma=float(u_radius)*0.48;
    for(int i=-10;i<=10;++i){
        if(abs(i)>u_radius)continue;
        float w=exp(-0.5*float(i*i)/(sigma*sigma));
        acc+=texture(u_source,clamp(pos+float(i)*stepv,vec2(0),vec2(1)))*w;
        sum+=w;
    }
    vec4 blurred=acc/max(sum,0.001);
    if (u_direction.y == 0) {
        // Horizontal pass: keep the game's existing glow mask, no exposure change.
        o=blurred;
        return;
    }
    if (u_gain <= 0.0) {
        o=vec4(0.0); // Exactly zero added bloom at 0%.
        return;
    }
    // The Last Story's 80x56 bloom mask is extremely dim (often ~2/255 average).
    // Plain multiplication by 0..2 barely changes the composite. Extract the
    // glow signal above the texture's black/ambient floor, rather than lifting
    // a uniform dim tint across the entire screen.
    // Camera-independent, neutral baseline; avoid frame-to-frame RGB shifts
    // caused by subtracting colors sampled at the four screen corners.
    vec3 floor_rgb=vec3(2.0/255.0);
    vec3 signal=max(blurred.rgb-floor_rgb,vec3(0.0));
    // Nonlinear exposure makes faint original-mask highlights visible while
    // preserving their spatial structure. No new scene-derived bloom is added.
    vec3 glow=0.60*sqrt(signal);
    o=vec4(clamp(glow*u_gain,vec3(0.0),vec3(1.0)),blurred.a);
}
)";
} // namespace tls_graphics::bloom
