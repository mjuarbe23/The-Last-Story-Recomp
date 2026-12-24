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
