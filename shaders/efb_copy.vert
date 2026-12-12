#version 450 core
// Fullscreen triangle, Vulkan positive-height viewport, origin top-left.
const vec2 fullscreen[3] = vec2[3](vec2(-1.0,-1.0), vec2(3.0,-1.0), vec2(-1.0,3.0));
void main() { gl_Position = vec4(fullscreen[gl_VertexIndex],0.0,1.0); }
