#pragma once
// Original self-shadow v3 shader math with Vulkan interface-only adaptation.
// Development-only native Vulkan shader sources; SDK compilation and visual validation pending.
#include "tls_graphics_selfshadow_plan.hpp"
#include <array>
namespace tls_graphics::shadow {
using PushConstants=std::array<float,17>;
static_assert(sizeof(PushConstants)==68);
inline PushConstants parameters(const Plan& plan,const Group& group,int scale,unsigned strength_index){
    return {group.minU,group.minV,group.invSpan,group.maxZ,group.invZ,
        float(plan.copy_x),float(plan.copy_y),1.f/float(plan.copy_w),1.f/float(plan.copy_h),
        strength[std::min(strength_index,2u)],group.biasWorld,group.dir[0],group.dir[1],group.dir[2],
        float(plan.copy_x*scale),float(plan.copy_y*scale),0.00015f};
}
inline constexpr const char* LIGHT_VS=R"SS(#version 450
layout(push_constant) uniform ShadowParams {
 layout(offset=0) float u_minU;
 layout(offset=4) float u_minV;
 layout(offset=8) float u_invSpan;
 layout(offset=12) float u_maxZ;
 layout(offset=16) float u_invDepthSpan;
 layout(offset=20) float u_copyX;
 layout(offset=24) float u_copyY;
 layout(offset=28) float u_invCopyW;
 layout(offset=32) float u_invCopyH;
 layout(offset=36) float u_strength;
 layout(offset=40) float u_biasWorld;
 layout(offset=44) float u_lightX;
 layout(offset=48) float u_lightY;
 layout(offset=52) float u_lightZ;
 layout(offset=56) float u_efbOffsetX;
 layout(offset=60) float u_efbOffsetY;
 layout(offset=64) float u_depthTolerance;
} shadow;
layout(location=0) in vec3 eye;
vec3 lightVector(){ return normalize(vec3(shadow.u_lightX,shadow.u_lightY,shadow.u_lightZ)); }
void main() {
 vec3 L=lightVector();
 vec3 R=normalize(cross(L,abs(L.y)>.94?vec3(1.,0.,0.):vec3(0.,1.,0.)));
 vec3 U=cross(L,R);
 vec2 xy=(vec2(dot(eye,R)-shadow.u_minU,dot(eye,U)-shadow.u_minV)*shadow.u_invSpan)*2.-1.;
 float z=(shadow.u_maxZ-dot(eye,L))*shadow.u_invDepthSpan;
 gl_Position=vec4(xy,z,1.);
}
)SS";
inline constexpr const char* DEPTH_FS=R"SS(#version 450
layout(location=0) out vec4 col;
void main(){col=vec4(1.);}
)SS";
inline constexpr const char* RECEIVER_VS=R"SS(#version 450
layout(push_constant) uniform ShadowParams {
 layout(offset=0) float u_minU;
 layout(offset=4) float u_minV;
 layout(offset=8) float u_invSpan;
 layout(offset=12) float u_maxZ;
 layout(offset=16) float u_invDepthSpan;
 layout(offset=20) float u_copyX;
 layout(offset=24) float u_copyY;
 layout(offset=28) float u_invCopyW;
 layout(offset=32) float u_invCopyH;
 layout(offset=36) float u_strength;
 layout(offset=40) float u_biasWorld;
 layout(offset=44) float u_lightX;
 layout(offset=48) float u_lightY;
 layout(offset=52) float u_lightZ;
 layout(offset=56) float u_efbOffsetX;
 layout(offset=60) float u_efbOffsetY;
 layout(offset=64) float u_depthTolerance;
} shadow;
layout(location=0) in vec3 eye;
layout(location=1) in vec2 pixel;
layout(location=2) in float clipz;
layout(location=3) in float clipw;
layout(location=0) out vec3 eyeFrag;
void main() {
 eyeFrag=eye;
 vec2 ndc=2.*(pixel-vec2(shadow.u_copyX,shadow.u_copyY))*vec2(shadow.u_invCopyW,shadow.u_invCopyH)-1.;
 gl_Position=vec4(ndc*clipw,clipz,clipw);
}
)SS";
inline constexpr const char* RECEIVER_FS=R"SS(#version 450
layout(push_constant) uniform ShadowParams {
 layout(offset=0) float u_minU;
 layout(offset=4) float u_minV;
 layout(offset=8) float u_invSpan;
 layout(offset=12) float u_maxZ;
 layout(offset=16) float u_invDepthSpan;
 layout(offset=20) float u_copyX;
 layout(offset=24) float u_copyY;
 layout(offset=28) float u_invCopyW;
 layout(offset=32) float u_invCopyH;
 layout(offset=36) float u_strength;
 layout(offset=40) float u_biasWorld;
 layout(offset=44) float u_lightX;
 layout(offset=48) float u_lightY;
 layout(offset=52) float u_lightZ;
 layout(offset=56) float u_efbOffsetX;
 layout(offset=60) float u_efbOffsetY;
 layout(offset=64) float u_depthTolerance;
} shadow;
layout(set=0,binding=7) uniform sampler2D lightDepth;
layout(set=0,binding=6) uniform sampler2D efbDepth;
vec3 lightVector(){ return normalize(vec3(shadow.u_lightX,shadow.u_lightY,shadow.u_lightZ)); }
layout(location=0) in vec3 eyeFrag;
layout(location=0) out vec4 col;
void main() {
 // Only shade pixels which still contain the geometry rendered in the EFB.
 // The XFB may contain HUD or post effects that do not write depth, so the
 // depth test is not a guarantee that a later HUD overlay is unaffected.
 ivec2 ep=ivec2(gl_FragCoord.xy)+ivec2(shadow.u_efbOffsetX,shadow.u_efbOffsetY);
 if(any(lessThan(ep,ivec2(0))) || any(greaterThanEqual(ep,textureSize(efbDepth,0)))) discard;
 float originalZ=texelFetch(efbDepth,ep,0).r;
 if(originalZ>=0.999999 || abs(originalZ-gl_FragCoord.z)>shadow.u_depthTolerance) discard;
 vec3 L=lightVector();
 vec3 R=normalize(cross(L,abs(L.y)>.94?vec3(1.,0.,0.):vec3(0.,1.,0.)));
 vec3 U=cross(L,R);
 vec2 uv=vec2(dot(eyeFrag,R)-shadow.u_minU,dot(eyeFrag,U)-shadow.u_minV)*shadow.u_invSpan;
 if(any(lessThan(uv,vec2(0.))) || any(greaterThan(uv,vec2(1.)))) discard;
 float z=(shadow.u_maxZ-dot(eyeFrag,L))*shadow.u_invDepthSpan;
 float bias=shadow.u_biasWorld*shadow.u_invDepthSpan;
 // Small, native shadow-map PCF, unlike yesterday's broad silhouette blur.
 float occluded=0.;
 vec2 stepTex=1./vec2(textureSize(lightDepth,0));
 for(int y=0;y<2;y++)for(int x=0;x<2;x++) {
  vec2 at=clamp(uv+(vec2(x,y)-0.5)*stepTex,0.5*stepTex,vec2(1.)-0.5*stepTex);
  occluded+=z>texture(lightDepth,at).r+bias?0.25:0.;
 }
 if(occluded<0.001)discard;
 col=vec4(0.,0.,0.,shadow.u_strength*occluded);
}
)SS";
} // namespace tls_graphics::shadow
