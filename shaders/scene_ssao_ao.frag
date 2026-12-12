#version 450 core
layout(set=0,binding=0) uniform sampler2D depthImage;
layout(push_constant) uniform SsaoParams { vec4 cameraA; vec4 cameraB; vec2 signFlip; vec2 invSize; };
layout(location=0) out vec4 color;
vec3 unproject(vec2 uv,float d){
    float den=d-cameraB.w+cameraB.z*cameraB.x;
    if(abs(den)<1e-8)return vec3(0.0,0.0,-1e8);
    float z=-cameraB.z*cameraB.y/den;
    vec2 ndc=(uv*2.0-1.0)*signFlip;
    return vec3(-z*(ndc.x+cameraA.y)/cameraA.x,
                -z*(ndc.y+cameraA.w)/cameraA.z,z);
}
bool validDepth(float d){return d>0.00001&&d<0.99999;}
vec3 fetchPos(vec2 uv){
    float d=texture(depthImage,clamp(uv,vec2(0.000001),vec2(0.999999))).r;
    return validDepth(d)?unproject(uv,d):vec3(0.0,0.0,-1e8);
}
bool validPos(vec3 p){return all(lessThan(abs(p),vec3(1e5)))&&p.z < -0.001;}
// Stable per-pixel hash avoids repeating Bayer-row/column patterns. Not animated:
// camera motion never changes the seed for a given screen pixel.
float randomRotation(ivec2 pixel){
    uint h=uint(pixel.x)*0x9E3779B9u ^ uint(pixel.y)*0x85EBCA77u;
    h^=h>>16; h*=0x7FEB352Du; h^=h>>15; h*=0x846CA68Bu; h^=h>>16;
    return (float(h & 0x00FFFFFFu)+0.5)*(6.28318530718/16777216.0);
}
void main(){
    vec2 uv=gl_FragCoord.xy*invSize;
    float d=texture(depthImage,uv).r;
    if(!validDepth(d)){color=vec4(1.0);return;}
    vec3 P=unproject(uv,d);
    if(!validPos(P)){color=vec4(1.0);return;}

    // Sample one AO texel (two full-resolution depth texels) on either side.
    // Choose the neighbor on the same surface, not one across a silhouette.
    vec2 aoStep=invSize;
    vec3 R=fetchPos(uv+vec2(aoStep.x,0.0));
    vec3 L=fetchPos(uv-vec2(aoStep.x,0.0));
    vec3 U=fetchPos(uv+vec2(0.0,aoStep.y));
    vec3 D=fetchPos(uv-vec2(0.0,aoStep.y));
    float r=validPos(R)?abs(R.z-P.z):1e12;
    float l=validPos(L)?abs(L.z-P.z):1e12;
    float u=validPos(U)?abs(U.z-P.z):1e12;
    float b=validPos(D)?abs(D.z-P.z):1e12;
    float threshold=max(0.08,abs(P.z)*0.025);
    if(min(r,l)>threshold||min(u,b)>threshold){color=vec4(1.0);return;}
    vec3 dx=(r<=l)?(R-P):(P-L);
    vec3 dy=(u<=b)?(U-P):(P-D);
    if(length(dx)<1e-6||length(dy)<1e-6){color=vec4(1.0);return;}
    vec3 N=normalize(cross(dx,dy));
    if(dot(N,P)>0.0)N=-N;

    // Stable, nonperiodic per-pixel direction offsets eliminate the exact
    // repeated 4x4 screen-space pattern from v0.7. The bilateral pass below
    // reduces any remaining random sample variance.
    float rotation=randomRotation(ivec2(gl_FragCoord.xy));
    vec2 px=1.0/vec2(textureSize(depthImage,0));
    float occ=0.0;
    for(int k=0;k<32;++k){
        float t=(float(k)+0.5)/32.0;
        float angle=float(k)*2.39996323+rotation;
        float rad=mix(3.0,24.0,sqrt(t))*float(textureSize(depthImage,0).x)/1920.0;
        vec2 suv=clamp(uv+vec2(cos(angle),sin(angle))*rad*px,
                       vec2(0.000001),vec2(0.999999));
        vec3 Q=fetchPos(suv);
        if(!validPos(Q))continue;
        vec3 delta=Q-P;
        float dist=length(delta);
        // Contact-oriented sampling, not broad full-scene dimming.
        if(dist<0.02||dist>0.9)continue;
        float hemi=max(dot(N,delta/dist)-0.16,0.0);
        occ+=hemi*(1.0-smoothstep(0.10,0.9,dist));
    }
    // Missing/invalid taps are unoccluded, NOT removed from the denominator.
    // v0.7 divided by only valid taps, exaggerating AO at depth silhouettes.
    // Normalizing by the full fixed kernel prevents those false dark fringes.
    float darkness=clamp((occ/32.0)*1.45,0.0,0.16);
    color=vec4(vec3(1.0-darkness),1.0);
}
