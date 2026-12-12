#version 450 core
layout(set=0,binding=0) uniform sampler2D sceneDepth;
layout(set=0,binding=1) uniform sampler2D filteredAO;
layout(push_constant) uniform SsaoParams { layout(offset=0) vec2 invSize; layout(offset=8) int renderMode; layout(offset=16) vec4 cameraDepth; };
layout(location=0) out vec4 outputColor;
float eyeDepth(float d){
    float den=d-cameraDepth.w+cameraDepth.z*cameraDepth.x;
    return abs(den)>1e-8?-cameraDepth.z*cameraDepth.y/den:-1e8;
}
bool valid(float d){return d>0.00001&&d<0.99999;}
void main(){
    vec2 uv=gl_FragCoord.xy*invSize;
    float d=texture(sceneDepth,uv).r;
    bool covered=valid(d);
    if(renderMode==1){
        // Unchanged late-composite scene mask, before the game's HUD draws.
        outputColor=covered?vec4(0.04,0.86,0.20,0.63):vec4(0.0);
        return;
    }
    float ao=1.0;
    if(covered){
        // Explicit 2x2 depth-guided half-res upsampling. Avoid interpolating
        // foreground and background AO together at object silhouettes.
        ivec2 dims=textureSize(filteredAO,0);
        vec2 pos=uv*vec2(dims)-vec2(0.5);
        ivec2 base=ivec2(floor(pos));
        vec2 f=fract(pos);
        float z0=eyeDepth(d);
        float sigmaZ=max(0.04,abs(z0)*0.014);
        float total=0.0, weight=0.0;
        for(int y=0;y<2;++y){
            for(int x=0;x<2;++x){
                ivec2 p=clamp(base+ivec2(x,y),ivec2(0),dims-ivec2(1));
                vec2 tapUV=(vec2(p)+0.5)/vec2(dims);
                float tapD=texture(sceneDepth,tapUV).r;
                if(!valid(tapD))continue;
                float bilinear=(x==0?1.0-f.x:f.x)*(y==0?1.0-f.y:f.y);
                float dz=abs(eyeDepth(tapD)-z0);
                float w=bilinear*exp(-dz/sigmaZ);
                total+=texelFetch(filteredAO,p,0).r*w;
                weight+=w;
            }
        }
        ao=weight>1e-5?total/weight:1.0;
    }
    outputColor=vec4(vec3(clamp(ao,0.84,1.0)),1.0);
}
