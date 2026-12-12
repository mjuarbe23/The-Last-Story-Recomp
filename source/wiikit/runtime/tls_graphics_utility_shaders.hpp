#pragma once
// Original TLS enhancement shader kernels, preserved verbatim for OpenGL.
// CAS and FSR algorithms derived from AMD GPUOpen FidelityFX (MIT), as in
// original video.cpp. These are not Dolphin shader code.
#include <string>
#include <stdexcept>
#include "tls_graphics_smaa.hpp"
namespace tls_graphics::utility {
inline constexpr const char* FULLSCREEN_VS = R"(#version 450 core
void main() {
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)";

inline constexpr const char* TLS_CAS_FS = R"(#version 450 core
layout(binding=0) uniform sampler2D u_frame;
layout(location=0) uniform int u_strength; // 0..100, zero bypasses enhancement
layout(location=0) out vec4 o;
vec3 fetchCas(ivec2 p) {
    ivec2 dims=textureSize(u_frame,0);
    vec3 c=texelFetch(u_frame,clamp(p,ivec2(0),dims-ivec2(1)),0).rgb;
    return c*c; // AMD's recommended gamma 2.0 approximation for UNORM images
}
void main() {
    ivec2 p=ivec2(gl_FragCoord.xy);
    vec4 original=texelFetch(u_frame,p,0);
    if (u_strength<=0) { o=original; return; }
    vec3 b=fetchCas(p+ivec2( 0,-1));
    vec3 d=fetchCas(p+ivec2(-1, 0));
    vec3 e=fetchCas(p);
    vec3 f=fetchCas(p+ivec2( 1, 0));
    vec3 h=fetchCas(p+ivec2( 0, 1));
    vec3 mn=min(min(min(d,e),f),min(b,h));
    vec3 mx=max(max(max(d,e),f),max(b,h));
    vec3 amp=sqrt(clamp(min(mn,vec3(1.0)-mx)/max(mx,vec3(1e-6)),0.0,1.0));
    // AMD CasSetup: sharp = -1 / mix(8,5,strength).
    float peak=-1.0/mix(8.0,5.0,clamp(float(u_strength)/100.0,0.0,1.0));
    float wg=amp.g*peak;
    vec3 filtered=clamp((e+(b+d+f+h)*wg)/(1.0+4.0*wg),0.0,1.0);
    o=vec4(sqrt(filtered),original.a);
}
)";

inline constexpr const char* TLS_FXAA_FS = R"(#version 450 core
layout(binding = 0) uniform sampler2D u_frame;
layout(location = 0) out vec4 o;
float lum(vec3 rgb) { return dot(rgb, vec3(0.299, 0.587, 0.114)); }
void main() {
    vec2 pixel = 1.0 / vec2(textureSize(u_frame, 0));
    vec2 uv = gl_FragCoord.xy * pixel;
    vec4 c = texture(u_frame, uv);
    float m = lum(c.rgb);
    float nw = lum(texture(u_frame, uv + pixel * vec2(-1.0,  1.0)).rgb);
    float ne = lum(texture(u_frame, uv + pixel * vec2( 1.0,  1.0)).rgb);
    float sw = lum(texture(u_frame, uv + pixel * vec2(-1.0, -1.0)).rgb);
    float se = lum(texture(u_frame, uv + pixel * vec2( 1.0, -1.0)).rgb);
    float low = min(m, min(min(nw, ne), min(sw, se)));
    float high = max(m, max(max(nw, ne), max(sw, se)));
    if (high - low < max(0.0312, high * 0.125)) { o = c; return; }
    vec2 dir = vec2(-((nw + ne) - (sw + se)), (nw + sw) - (ne + se));
    float reduce = max((nw + ne + sw + se) * (0.25 * 0.03125), 0.0078125);
    float rcp = 1.0 / (min(abs(dir.x), abs(dir.y)) + reduce);
    dir = clamp(dir * rcp, vec2(-8.0), vec2(8.0)) * pixel;
    vec3 a = 0.5 * (texture(u_frame, uv + dir * (1.0/3.0 - 0.5)).rgb +
                    texture(u_frame, uv + dir * (2.0/3.0 - 0.5)).rgb);
    vec3 b = a * 0.5 + 0.25 * (
        texture(u_frame, uv + dir * -0.5).rgb +
        texture(u_frame, uv + dir *  0.5).rgb);
    float lb = lum(b);
    o = vec4((lb < low || lb > high) ? a : b, c.a);
}
)";

inline constexpr const char* TLS_FSR_EASU_FS = R"(#version 450 core
layout(binding=0) uniform sampler2D u_input;
layout(location=0) uniform ivec2 u_inputSize;
layout(location=1) uniform ivec2 u_outputSize;
layout(location=0) out vec4 o;
vec3 px(ivec2 p) { return texelFetch(u_input, clamp(p,ivec2(0),u_inputSize-1),0).rgb; }
float lum(vec3 v) { return v.g+0.5*(v.r+v.b); }
void direction(inout vec2 dir, inout float len, vec2 frac, float weight,
               float a,float b,float c,float d,float e) {
    float dc=d-c, cb=c-b;
    float dx=d-b;
    float x=clamp(abs(dx)/max(max(abs(dc),abs(cb)),1e-6),0.0,1.0);
    dir.x+=dx*weight; len+=x*x*weight;
    float ec=e-c, ca=c-a;
    float dy=e-a;
    float y=clamp(abs(dy)/max(max(abs(ec),abs(ca)),1e-6),0.0,1.0);
    dir.y+=dy*weight; len+=y*y*weight;
}
void tap(inout vec3 acc,inout float wSum,vec2 offset,vec2 dir,vec2 axes,float lob,float clip,vec3 col) {
    vec2 rotated=vec2(dot(offset,dir),dot(offset,vec2(-dir.y,dir.x)))*axes;
    float d2=min(dot(rotated,rotated),clip);
    float wb=0.4*d2-1.0, wa=lob*d2-1.0;
    float w=(1.5625*wb*wb-0.5625)*wa*wa;
    acc+=col*w; wSum+=w;
}
void main() {
    ivec2 ip=ivec2(gl_FragCoord.xy);
    vec2 pos=(vec2(ip)+0.5)*vec2(u_inputSize)/vec2(u_outputSize)-0.5;
    ivec2 base=ivec2(floor(pos));
    vec2 frac=fract(pos);
    vec3 b=px(base+ivec2( 0,-1)), c=px(base+ivec2(1,-1));
    vec3 e=px(base+ivec2(-1, 0)), f=px(base), g=px(base+ivec2(1,0)), h=px(base+ivec2(2,0));
    vec3 i=px(base+ivec2(-1, 1)), j=px(base+ivec2(0,1)), k=px(base+ivec2(1,1)), l=px(base+ivec2(2,1));
    vec3 n=px(base+ivec2( 0, 2)), o2=px(base+ivec2(1,2));
    float bL=lum(b),cL=lum(c),eL=lum(e),fL=lum(f),gL=lum(g),hL=lum(h);
    float iL=lum(i),jL=lum(j),kL=lum(k),lL=lum(l),nL=lum(n),oL=lum(o2);
    vec2 dir=vec2(0);float edgeLen=0.0;
    direction(dir,edgeLen,frac,(1.-frac.x)*(1.-frac.y),bL,eL,fL,gL,jL);
    direction(dir,edgeLen,frac,frac.x*(1.-frac.y),cL,fL,gL,hL,kL);
    direction(dir,edgeLen,frac,(1.-frac.x)*frac.y,fL,iL,jL,kL,nL);
    direction(dir,edgeLen,frac,frac.x*frac.y,gL,jL,kL,lL,oL);
    float d2=dot(dir,dir);
    if(d2<1.0/32768.0)dir=vec2(1.,0.);else dir*=inversesqrt(d2);
    edgeLen=pow(edgeLen*0.5,2.0);
    float stretch=dot(dir,dir)/max(max(abs(dir.x),abs(dir.y)),1e-6);
    vec2 axes=vec2(mix(1.,stretch,edgeLen),mix(1.,0.5,edgeLen));
    float lob=mix(0.5,0.21,edgeLen);
    float clip=1.0/lob;
    vec3 mn=min(min(f,g),min(j,k));vec3 mx=max(max(f,g),max(j,k));
    vec3 sum=vec3(0.);float ws=0.;
    tap(sum,ws,vec2( 0,-1)-frac,dir,axes,lob,clip,b);
    tap(sum,ws,vec2( 1,-1)-frac,dir,axes,lob,clip,c);
    tap(sum,ws,vec2(-1, 1)-frac,dir,axes,lob,clip,i);
    tap(sum,ws,vec2( 0, 1)-frac,dir,axes,lob,clip,j);
    tap(sum,ws,vec2( 0, 0)-frac,dir,axes,lob,clip,f);
    tap(sum,ws,vec2(-1, 0)-frac,dir,axes,lob,clip,e);
    tap(sum,ws,vec2( 1, 1)-frac,dir,axes,lob,clip,k);
    tap(sum,ws,vec2( 2, 1)-frac,dir,axes,lob,clip,l);
    tap(sum,ws,vec2( 2, 0)-frac,dir,axes,lob,clip,h);
    tap(sum,ws,vec2( 1, 0)-frac,dir,axes,lob,clip,g);
    tap(sum,ws,vec2( 1, 2)-frac,dir,axes,lob,clip,o2);
    tap(sum,ws,vec2( 0, 2)-frac,dir,axes,lob,clip,n);
    o=vec4(clamp(sum/max(ws,1e-6),mn,mx),1.0);
}
)";

inline constexpr const char* TLS_FSR_RCAS_FS = R"(#version 450 core
layout(binding=0) uniform sampler2D u_input;
layout(location=0) uniform float u_sharp;
layout(location=0) out vec4 o;
vec3 p(ivec2 x){ivec2 sz=textureSize(u_input,0);return texelFetch(u_input,clamp(x,ivec2(0),sz-1),0).rgb;}
void main(){
    ivec2 pos=ivec2(gl_FragCoord.xy);
    vec3 b=p(pos+ivec2(0,-1)),d=p(pos+ivec2(-1,0)),e=p(pos),f=p(pos+ivec2(1,0)),h=p(pos+ivec2(0,1));
    vec3 mn=min(min(b,d),min(f,h)),mx=max(max(b,d),max(f,h));
    vec3 hitMin=min(mn,e)/max(4.0*mx,vec3(1e-6));
    vec3 hitMax=(1.0-max(mx,e))/min(4.0*mn-4.0,vec3(-1e-6));
    vec3 lobes=max(-hitMin,hitMax);
    float lobe=clamp(max(max(lobes.r,lobes.g),lobes.b),-0.1875,0.0)*u_sharp;
    o=vec4(clamp((lobe*(b+d+f+h)+e)/(1.0+4.0*lobe),0.0,1.0),1.0);
}
)";
// Shared kernel bodies and API-specific shader interfaces. Vulkan execution
// is development-only and requires full SDK and GPU validation.
enum class Pass { FXAA, CAS, EASU, RCAS, SMAA_EDGE, SMAA_WEIGHT, SMAA_BLEND };
inline bool is_smaa(Pass p){return p==Pass::SMAA_EDGE||p==Pass::SMAA_WEIGHT||p==Pass::SMAA_BLEND;}
inline const char* gl_fragment(Pass p){
    switch(p){case Pass::FXAA:return TLS_FXAA_FS;case Pass::CAS:return TLS_CAS_FS;
              case Pass::EASU:return TLS_FSR_EASU_FS;case Pass::RCAS:return TLS_FSR_RCAS_FS;default:break;}
    throw std::invalid_argument("invalid utility pass");
}
inline void replace_one(std::string& src,const std::string& old,const std::string& next){
    auto i=src.find(old);if(i==std::string::npos||src.find(old,i+old.size())!=std::string::npos)
       throw std::logic_error("utility shader interface changed");
    src.replace(i,old.size(),next);
}
inline std::string vk_vertex(){std::string s=FULLSCREEN_VS;for(int i=0;i<2;++i){auto at=s.find("gl_VertexID");if(at==std::string::npos)throw std::logic_error("vertex interface changed");s.replace(at,11,"gl_VertexIndex");}if(s.find("gl_VertexID")!=std::string::npos)throw std::logic_error("vertex interface changed");return s;}
inline std::string vk_fragment(Pass pass){
    if(is_smaa(pass)){
        auto s=tls_smaa_source(pass==Pass::SMAA_EDGE?TLS_SMAA_EDGE_WRAP:pass==Pass::SMAA_WEIGHT?TLS_SMAA_WEIGHT_WRAP:TLS_SMAA_BLEND_WRAP);
        replace_one(s,"layout(binding=0) uniform sampler2D u_tex0;","layout(set=0,binding=0) uniform sampler2D u_tex0;");
        if(pass==Pass::SMAA_WEIGHT){replace_one(s,"layout(binding=1) uniform sampler2D u_area;","layout(set=0,binding=1) uniform sampler2D u_area;");replace_one(s,"layout(binding=2) uniform sampler2D u_search;","layout(set=0,binding=2) uniform sampler2D u_search;");}
        if(pass==Pass::SMAA_BLEND)replace_one(s,"layout(binding=1) uniform sampler2D u_blend;","layout(set=0,binding=1) uniform sampler2D u_blend;");
        return s;
    }
    std::string s=gl_fragment(pass);
    if(pass==Pass::FXAA){replace_one(s,"layout(binding = 0)","layout(set = 0, binding = 0)");}
    else{replace_one(s,"layout(binding=0)","layout(set=0,binding=0)");}
    switch(pass){
      case Pass::FXAA:break;
      case Pass::CAS:replace_one(s,"layout(location=0) uniform int u_strength;","layout(push_constant) uniform UtilityParams { int u_strength; };");break;
      case Pass::EASU:replace_one(s,"layout(location=0) uniform ivec2 u_inputSize;\nlayout(location=1) uniform ivec2 u_outputSize;","layout(push_constant) uniform UtilityParams { ivec2 u_inputSize; ivec2 u_outputSize; };");break;
      case Pass::RCAS:replace_one(s,"layout(location=0) uniform float u_sharp;","layout(push_constant) uniform UtilityParams { float u_sharp; };");break;
      default:throw std::logic_error("invalid non-SMAA pass");
    }
    return s;
}
} // namespace tls_graphics::utility
