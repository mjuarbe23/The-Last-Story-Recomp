#version 450 core
// Attachment write mask lives in the Vulkan graphics pipeline, not the shader.
layout(push_constant) uniform EfbMaskedClear { vec4 rgba; } u_clear;
layout(location=0) out vec4 o;
void main() { o=u_clear.rgba; }
