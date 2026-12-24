#version 450
// Independent WiiKit implementation of GX screen-space expansion; reference:
// Dolphin GeometryShaderGen / GeometryShaderManager / ShaderGenCommon.
layout(points) in;
layout(triangle_strip, max_vertices=4) out;
layout(location=0) in vec4 in_col0[];
layout(location=1) in vec4 in_col1[];
layout(location=2) in vec3 in_tc[][8];
layout(location=0) out vec4 v_col0;
layout(location=1) out vec4 v_col1;
layout(location=2) out vec3 v_tc[8];
layout(push_constant) uniform PrimitiveParams {
    vec4 dimensions; // viewport width, height, line width, point width in pixels
    uvec4 tex; // line/point texture masks, offset divisors
} p;
void emit_corner(int index, vec2 clip_offset, vec2 tex_offset, uint mask) {
    gl_Position=gl_in[index].gl_Position;
    gl_Position.xy += clip_offset * gl_Position.w;
    v_col0=in_col0[index]; v_col1=in_col1[index];
    for(int j=0;j<8;++j) {
        v_tc[j]=in_tc[index][j];
        if((mask & (1u << uint(j))) != 0u) v_tc[j].xy += tex_offset;
    }
    EmitVertex();
}
void main() {
    vec2 off=p.dimensions.ww/p.dimensions.xy;
    float t=p.tex.w==0u?0.0:1.0/float(p.tex.w);
    // Existing vertex shader already converts to top-first Vulkan NDC.
    emit_corner(0,vec2(-off.x,-off.y),vec2(0.0,0.0),p.tex.y);
    emit_corner(0,vec2( off.x,-off.y),vec2(t,0.0),p.tex.y);
    emit_corner(0,vec2(-off.x, off.y),vec2(0.0,t),p.tex.y);
    emit_corner(0,vec2( off.x, off.y),vec2(t,t),p.tex.y);
    EndPrimitive();
}
