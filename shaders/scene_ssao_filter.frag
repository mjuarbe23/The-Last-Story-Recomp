#version 450 core
layout(set=0,binding=0) uniform sampler2D sceneDepth;
layout(set=0,binding=1) uniform sampler2D rawAO;
layout(push_constant) uniform SsaoParams { layout(offset=0) vec2 invSize; layout(offset=16) vec4 cameraDepth; };
layout(location=0) out vec4 outputColor;
float eyeDepth(float d){
    float den=d-cameraDepth.w+cameraDepth.z*cameraDepth.x;
    return abs(den)>1e-8?-cameraDepth.z*cameraDepth.y/den:-1e8;
}
bool valid(float d){return d>0.00001&&d<0.99999;}
void main(){
    ivec2 center=ivec2(gl_FragCoord.xy);
    ivec2 dimensions=textureSize(rawAO,0);
    vec2 uv=(vec2(center)+0.5)*invSize;
    float centerD=texture(sceneDepth,uv).r;
    if(!valid(centerD)){outputColor=vec4(1.0);return;}
    float z0=eyeDepth(centerD);
    float sigmaZ=max(0.04,abs(z0)*0.014);
    float total=0.0,weight=0.0;
    for(int j=-2;j<=2;++j){
        for(int i=-2;i<=2;++i){
            ivec2 q=clamp(center+ivec2(i,j),ivec2(0),dimensions-ivec2(1));
            vec2 qUV=(vec2(q)+0.5)*invSize;
            float d=texture(sceneDepth,qUV).r;
            if(!valid(d))continue;
            float dz=abs(eyeDepth(d)-z0);
            float spatial=exp(-0.30*float(i*i+j*j));
            float edge=exp(-dz/sigmaZ);
            float w=spatial*edge;
            total+=texelFetch(rawAO,q,0).r*w;
            weight+=w;
        }
    }
    float a=weight>1e-5?total/weight:texelFetch(rawAO,center,0).r;
    outputColor=vec4(vec3(clamp(a,0.84,1.0)),1.0);
}
