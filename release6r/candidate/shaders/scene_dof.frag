#version 450 core
layout(location=0) in vec2 uv;
layout(location=0) out vec4 frag;
layout(set=0,binding=0) uniform sampler2D source;
layout(push_constant) uniform DofParams { ivec2 axis; float step_px; };
void main() {
    vec2 d = vec2(axis) * step_px / vec2(textureSize(source,0));
    vec4 c = texture(source, uv) * 0.2270270270;
    c += (texture(source, uv + 1.0*d) + texture(source, uv - 1.0*d)) * 0.1945945946;
    c += (texture(source, uv + 2.0*d) + texture(source, uv - 2.0*d)) * 0.1216216216;
    c += (texture(source, uv + 3.0*d) + texture(source, uv - 3.0*d)) * 0.0540540541;
    c += (texture(source, uv + 4.0*d) + texture(source, uv - 4.0*d)) * 0.0162162162;
    frag = c;
}
