#version 450 core
// Same sample-zero policy as tls_msaa_v1.inl in the preserved OpenGL master.
layout(set=0,binding=0) uniform sampler2DMS tls_ms_depth;
void main() {
    gl_FragDepth=texelFetch(tls_ms_depth, ivec2(gl_FragCoord.xy), 0).r;
}
