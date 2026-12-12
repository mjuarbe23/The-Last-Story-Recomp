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
vec3 lightVector(){ return normalize(vec3(shadow.u_lightX,shadow.u_lightY,shadow.u_lightZ)); }
void main() {
 vec3 L=lightVector();
 vec3 R=normalize(cross(L,abs(L.y)>.94?vec3(1.,0.,0.):vec3(0.,1.,0.)));
 vec3 U=cross(L,R);
 vec2 xy=(vec2(dot(eye,R)-shadow.u_minU,dot(eye,U)-shadow.u_minV)*shadow.u_invSpan)*2.-1.;
 float z=(shadow.u_maxZ-dot(eye,L))*shadow.u_invDepthSpan;
 gl_Position=vec4(xy,z,1.);
}
