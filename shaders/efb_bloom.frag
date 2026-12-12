#version 450 core
layout(set=0,binding=0) uniform sampler2D u_source;
layout(push_constant) uniform BloomParams { ivec2 u_direction; int u_radius; float u_gain; ivec2 u_output_size; };
layout(location=0) out vec4 o;
void main(){
    vec2 sz=vec2(textureSize(u_source,0));
    // The source and destination sizes are distinct when upscaling.
    // The explicit destination size comes from location 3.
    vec2 pos=gl_FragCoord.xy/vec2(u_output_size);
    vec2 stepv=vec2(u_direction)/sz;
    vec4 acc=vec4(0);float sum=0;
    float sigma=float(u_radius)*0.48;
    for(int i=-10;i<=10;++i){
        if(abs(i)>u_radius)continue;
        float w=exp(-0.5*float(i*i)/(sigma*sigma));
        acc+=texture(u_source,clamp(pos+float(i)*stepv,vec2(0),vec2(1)))*w;
        sum+=w;
    }
    vec4 blurred=acc/max(sum,0.001);
    if (u_direction.y == 0) {
        // Horizontal pass: keep the game's existing glow mask, no exposure change.
        o=blurred;
        return;
    }
    if (u_gain <= 0.0) {
        o=vec4(0.0); // Exactly zero added bloom at 0%.
        return;
    }
    // The Last Story's 80x56 bloom mask is extremely dim (often ~2/255 average).
    // Plain multiplication by 0..2 barely changes the composite. Extract the
    // glow signal above the texture's black/ambient floor, rather than lifting
    // a uniform dim tint across the entire screen.
    // Camera-independent, neutral baseline; avoid frame-to-frame RGB shifts
    // caused by subtracting colors sampled at the four screen corners.
    vec3 floor_rgb=vec3(2.0/255.0);
    vec3 signal=max(blurred.rgb-floor_rgb,vec3(0.0));
    // Nonlinear exposure makes faint original-mask highlights visible while
    // preserving their spatial structure. No new scene-derived bloom is added.
    vec3 glow=0.60*sqrt(signal);
    o=vec4(clamp(glow*u_gain,vec3(0.0),vec3(1.0)),blurred.a);
}
