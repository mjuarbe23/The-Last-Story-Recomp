#version 450 core
layout(set=0,binding=0) uniform sampler2D u_input;
layout(push_constant) uniform UtilityParams { float u_sharp; };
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
