#version 450 core
layout(set = 0, binding = 0) uniform sampler2D u_frame;
layout(location = 0) out vec4 o;
float lum(vec3 rgb) { return dot(rgb, vec3(0.299, 0.587, 0.114)); }
void main() {
    vec2 pixel = 1.0 / vec2(textureSize(u_frame, 0));
    vec2 uv = gl_FragCoord.xy * pixel;
    vec4 c = texture(u_frame, uv);
    float m = lum(c.rgb);
    float nw = lum(texture(u_frame, uv + pixel * vec2(-1.0,  1.0)).rgb);
    float ne = lum(texture(u_frame, uv + pixel * vec2( 1.0,  1.0)).rgb);
    float sw = lum(texture(u_frame, uv + pixel * vec2(-1.0, -1.0)).rgb);
    float se = lum(texture(u_frame, uv + pixel * vec2( 1.0, -1.0)).rgb);
    float low = min(m, min(min(nw, ne), min(sw, se)));
    float high = max(m, max(max(nw, ne), max(sw, se)));
    if (high - low < max(0.0312, high * 0.125)) { o = c; return; }
    vec2 dir = vec2(-((nw + ne) - (sw + se)), (nw + sw) - (ne + se));
    float reduce = max((nw + ne + sw + se) * (0.25 * 0.03125), 0.0078125);
    float rcp = 1.0 / (min(abs(dir.x), abs(dir.y)) + reduce);
    dir = clamp(dir * rcp, vec2(-8.0), vec2(8.0)) * pixel;
    vec3 a = 0.5 * (texture(u_frame, uv + dir * (1.0/3.0 - 0.5)).rgb +
                    texture(u_frame, uv + dir * (2.0/3.0 - 0.5)).rgb);
    vec3 b = a * 0.5 + 0.25 * (
        texture(u_frame, uv + dir * -0.5).rgb +
        texture(u_frame, uv + dir *  0.5).rgb);
    float lb = lum(b);
    o = vec4((lb < low || lb > high) ? a : b, c.a);
}
