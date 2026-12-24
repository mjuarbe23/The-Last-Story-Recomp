#version 450 core
layout(set=0,binding=0) uniform sampler2D depthImage;
layout(push_constant) uniform SsaoParams { vec4 cameraA; vec4 cameraB; vec2 signFlip; vec2 invSize; vec4 cameraViewport; };
layout(location=0) out vec4 color;
vec3 unproject(vec2 uv,float d){
    float den=d-cameraB.w+cameraB.z*cameraB.x;
    if(abs(den)<1e-8)return vec3(0.0,0.0,-1e8);
    float z=-cameraB.z*cameraB.y/den;
    vec2 ndc=(((uv-cameraViewport.xy)/cameraViewport.zw)*2.0-1.0)*signFlip;
    return vec3(-z*(ndc.x+cameraA.y)/cameraA.x,
                -z*(ndc.y+cameraA.w)/cameraA.z,z);
}
bool validDepth(float d){return d>0.00001&&d<0.99999;}
bool inCamera(vec2 uv){return all(greaterThanEqual(uv,max(cameraViewport.xy,vec2(0.0))))&&all(lessThan(uv,min(cameraViewport.xy+cameraViewport.zw,vec2(1.0))));}
vec3 fetchPos(vec2 uv){
    if(!inCamera(uv))return vec3(0.0,0.0,-1e8);
    ivec2 size=textureSize(depthImage,0);
    ivec2 p=clamp(ivec2(floor(uv*vec2(size))),ivec2(0),size-1);
    vec2 center=(vec2(p)+0.5)/vec2(size);
    if(!inCamera(center))return vec3(0.0,0.0,-1e8);
    float d=texelFetch(depthImage,p,0).r;
    return validDepth(d)?unproject(center,d):vec3(0.0,0.0,-1e8);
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
    vec3 P=fetchPos(uv);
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
    // A reference 32-pixel footprint in camera space, not EFB space.
    // Preserve the near-field limit; grow the distance cutoff with projected
    // footprint so distant contacts are not automatically rejected.
    float radius=clamp(1.5*abs(P.z)*(64.0/1920.0)/abs(cameraA.x),0.9,6.0);
    float distanceScale=radius/0.9;
    float occ=0.0;
    for(int k=0;k<32;++k){
        float t=(float(k)+0.5)/32.0;
        float angle=float(k)*2.39996323+rotation;
        float rad=mix(3.0,32.0,t)*cameraViewport.z*float(textureSize(depthImage,0).x)/1920.0;
        vec2 suv=clamp(uv+vec2(cos(angle),sin(angle))*rad*px,
                       vec2(0.000001),vec2(0.999999));
        vec3 Q=fetchPos(suv);
        if(!validPos(Q))continue;
        vec3 delta=Q-P;
        float dist=length(delta);
        // Contact-oriented sampling, not broad full-scene dimming.
        if(dist<0.02*distanceScale||dist>radius)continue;
        float hemi=max(dot(N,delta/dist)-0.10,0.0);
        occ+=hemi*(1.0-smoothstep(0.10*distanceScale,radius,dist));
    }
    // Missing/invalid taps are unoccluded, NOT removed from the denominator.
    // v0.7 divided by only valid taps, exaggerating AO at depth silhouettes.
    // Normalizing by the full fixed kernel prevents those false dark fringes.
    float darkness=clamp((occ/32.0)*2.5,0.0,0.30);
    color=vec4(vec3(1.0-darkness),1.0);
}
