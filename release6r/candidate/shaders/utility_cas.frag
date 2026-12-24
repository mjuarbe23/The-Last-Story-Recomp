#version 450 core
layout(set=0,binding=0) uniform sampler2D u_frame;
layout(push_constant) uniform UtilityParams { int u_strength; }; // 0..100, zero bypasses enhancement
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
