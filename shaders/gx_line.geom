#version 450
// Independent WiiKit implementation of GX screen-space expansion; reference:
// Dolphin GeometryShaderGen / GeometryShaderManager / ShaderGenCommon.
layout(lines) in;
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
    // GX uses horizontal/vertical caps depending on the dominant screen axis.
    vec4 a=gl_in[0].gl_Position, b=gl_in[1].gl_Position;
    vec2 delta=abs(a.xy/a.w-b.xy/b.w)*p.dimensions.xy;
    vec2 off=(delta.y>delta.x)?vec2(p.dimensions.z/p.dimensions.x,0.0):vec2(0.0,p.dimensions.z/p.dimensions.y);
    float t=p.tex.z==0u?0.0:1.0/float(p.tex.z);
    for(int i=0;i<2;++i){
        emit_corner(i,-off,vec2(0.0),p.tex.x);
        emit_corner(i, off,vec2(t,0.0),p.tex.x);
    }
    EndPrimitive();
}
