#version 450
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
