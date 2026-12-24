#version 450 core
// a uniform block, not a storage buffer: the renderer rewrites it between
// draws, and drivers stream uniform updates without waiting for the GPU
layout(std140, set = 0, binding = 9) uniform XFMemA { uvec4 xf4a[0x400]; };
layout(std140, set = 0, binding = 10) uniform XFMemB { uvec4 xf4b[0x16]; };
uint XU(uint a) { return (a < 0x1000u) ? xf4a[a >> 2][a & 3u] : xf4b[(a - 0x1000u) >> 2][a & 3u]; }
layout(location = 0) in vec3 a_pos;
layout(location = 1) in vec3 a_nrm;
layout(location = 2) in vec3 a_bin;
layout(location = 3) in vec3 a_tan;
layout(location = 4) in vec4 a_col0;
layout(location = 5) in vec4 a_col1;
layout(location = 6) in vec4 a_tc01;
layout(location = 7) in vec4 a_tc23;
layout(location = 8) in vec4 a_tc45;
layout(location = 9) in vec4 a_tc67;
layout(location = 10) in uvec4 a_mtx0;
layout(location = 11) in uvec4 a_mtx1;
layout(location = 12) in uvec4 a_mtx2;
layout(location = 0) out vec4 v_col0;
layout(location = 1) out vec4 v_col1;
layout(location = 2) out vec3 v_tc[8];
float X(uint a) { return uintBitsToFloat(XU(a)); }
vec4 R(uint a) { return vec4(X(a), X(a + 1u), X(a + 2u), X(a + 3u)); }
vec3 R3(uint a) { return vec3(X(a), X(a + 1u), X(a + 2u)); }
vec4 C(uint a) {
    uint c = XU(a);
    return vec4(float(c >> 24), float((c >> 16) & 255u), float((c >> 8) & 255u), float(c & 255u)) / 255.0;
}
// light i (XF 0x600 + 16 i): colour at +3, cos attenuation +4, distance
// attenuation +7, position +10, direction +13
vec4 light(uint i, uint attn_fn, uint diff_fn, vec3 pos, vec3 nrm) {
    uint L = 0x600u + i * 16u;
    vec3 lpos = R3(L + 10u), ldir = R3(L + 13u), cosatt = R3(L + 4u), distatt = R3(L + 7u);
    vec3 t = lpos - pos;
    vec3 ld = dot(t, t) > 0.0 ? normalize(t) : nrm;
    float attn = 1.0;
    if (attn_fn == 3u) {                                  // spot
        float d2 = dot(t, t), d = sqrt(d2);
        attn = max(0.0, dot(ld, ldir));
        attn = max(0.0, cosatt.x + cosatt.y * attn + cosatt.z * attn * attn) / dot(distatt, vec3(1.0, d, d2));
    } else if (attn_fn == 1u) {                           // specular
        attn = dot(nrm, ld) >= 0.0 ? max(0.0, dot(nrm, ldir)) : 0.0;
        vec3 da = diff_fn == 0u ? distatt : normalize(distatt);
        attn = max(0.0, dot(cosatt, vec3(1.0, attn, attn * attn))) / dot(da, vec3(1.0, attn, attn * attn));
    }
    float df = diff_fn == 0u ? 1.0 : diff_fn == 1u ? dot(ld, nrm) : max(0.0, dot(ld, nrm));
    return attn * df * C(L + 3u);
}
void main() {
    vec4 p = vec4(a_pos, 1.0);
    uint pm = a_mtx0.x * 4u;
    vec3 pos = vec3(dot(R(pm), p), dot(R(pm + 4u), p), dot(R(pm + 8u), p));
    uint nm = 0x400u + (a_mtx0.x & 31u) * 3u;
    vec3 nrm = vec3(dot(R3(nm), a_nrm), dot(R3(nm + 3u), a_nrm), dot(R3(nm + 6u), a_nrm));
    if (dot(nrm, nrm) > 0.0) nrm = normalize(nrm);
    vec4 clip;
    float p0 = X(0x1020u), p1 = X(0x1021u), p2 = X(0x1022u), p3 = X(0x1023u), p4 = X(0x1024u), p5 = X(0x1025u);
    if (XU(0x1026u) == 0u) clip = vec4(p0 * pos.x + p1 * pos.z, p2 * pos.y + p3 * pos.z, p4 * pos.z + p5, -pos.z);
    else clip = vec4(p0 * pos.x + p1, p2 * pos.y + p3, p4 * pos.z + p5, 1.0);
    // GX clip z runs from -w (near) to 0 (far); the viewport maps it to
    // farZ + zRange * z / w, in units of 2^24
    clip.z = clip.w * (X(0x101Fu) / 16777216.0) + clip.z * (X(0x101Cu) / 16777216.0);
    // the EFB is stored top row first: a negative viewport height (the usual
    // one) means no flip here
    if (X(0x101Au) < 0.0) clip.x = -clip.x;
    if (X(0x101Bu) < 0.0) clip.y = -clip.y;
    gl_Position = clip;
    {
        vec4 vc = a_col0, mreg = C(0x100Cu), areg = C(0x100Au);
        vec4 mat = vec4(vc.rgb, vc.a);
        {
        vec4 lacc = areg;
        lacc += light(0u, 3u, 2u, pos, nrm);
        mat.rgb *= clamp(lacc.rgb, 0.0, 1.0);
        }
        v_col0 = mat;
    }
    {
        vec4 vc = a_col1, mreg = C(0x100Du), areg = C(0x100Bu);
        vec4 mat = vec4(mreg.rgb, mreg.a);
        {
        vec4 lacc = areg;
        lacc += light(1u, 1u, 0u, pos, nrm);
        mat.rgb *= clamp(lacc.rgb, 0.0, 1.0);
        }
        v_col1 = mat;
    }
    {
        vec4 s = vec4(a_tc01.xy, 1.0, 1.0);
        s.z = 1.0;
        vec3 t;
        uint m = a_mtx0.y * 4u;
        t = vec3(dot(R(m), s), dot(R(m + 4u), s), 1.0);
        uint pm = 0x500u + (XU(0x1050u) & 63u) * 4u;
        vec4 t4 = vec4(t, 1.0);
        t = vec3(dot(R(pm), t4), dot(R(pm + 4u), t4), dot(R(pm + 8u), t4));
        v_tc[0] = t;
    }
    {
        vec4 s = vec4(a_tc01.xy, 1.0, 1.0);
        s.z = 1.0;
        vec3 t;
        uint m = a_mtx0.z * 4u;
        t = vec3(dot(R(m), s), dot(R(m + 4u), s), 1.0);
        uint pm = 0x500u + (XU(0x1051u) & 63u) * 4u;
        vec4 t4 = vec4(t, 1.0);
        t = vec3(dot(R(pm), t4), dot(R(pm + 4u), t4), dot(R(pm + 8u), t4));
        v_tc[1] = t;
    }
    {
        vec4 s = vec4(a_tc01.xy, 1.0, 1.0);
        s.z = 1.0;
        vec3 t;
        uint m = a_mtx0.w * 4u;
        t = vec3(dot(R(m), s), dot(R(m + 4u), s), 1.0);
        uint pm = 0x500u + (XU(0x1052u) & 63u) * 4u;
        vec4 t4 = vec4(t, 1.0);
        t = vec3(dot(R(pm), t4), dot(R(pm + 4u), t4), dot(R(pm + 8u), t4));
        v_tc[2] = t;
    }
    {
        vec4 s = vec4(a_pos, 1.0);
        vec3 t;
        uint m = a_mtx1.x * 4u;
        t = vec3(dot(R(m), s), dot(R(m + 4u), s), dot(R(m + 8u), s));
        uint pm = 0x500u + (XU(0x1053u) & 63u) * 4u;
        vec4 t4 = vec4(t, 1.0);
        t = vec3(dot(R(pm), t4), dot(R(pm + 4u), t4), dot(R(pm + 8u), t4));
        if (t.z == 0.0) t.xy = clamp(t.xy / 2.0, vec2(-1.0), vec2(1.0));
        v_tc[3] = t;
    }
    {
        vec4 s = vec4(a_nrm, 1.0);
        vec3 t;
        uint m = a_mtx1.y * 4u;
        t = vec3(dot(R(m), s), dot(R(m + 4u), s), dot(R(m + 8u), s));
        t = normalize(t);
        uint pm = 0x500u + (XU(0x1054u) & 63u) * 4u;
        vec4 t4 = vec4(t, 1.0);
        t = vec3(dot(R(pm), t4), dot(R(pm + 4u), t4), dot(R(pm + 8u), t4));
        if (t.z == 0.0) t.xy = clamp(t.xy / 2.0, vec2(-1.0), vec2(1.0));
        v_tc[4] = t;
    }
    {
        vec4 s = vec4(a_nrm, 1.0);
        vec3 t;
        uint m = a_mtx1.z * 4u;
        t = vec3(dot(R(m), s), dot(R(m + 4u), s), dot(R(m + 8u), s));
        t = normalize(t);
        uint pm = 0x500u + (XU(0x1055u) & 63u) * 4u;
        vec4 t4 = vec4(t, 1.0);
        t = vec3(dot(R(pm), t4), dot(R(pm + 4u), t4), dot(R(pm + 8u), t4));
        if (t.z == 0.0) t.xy = clamp(t.xy / 2.0, vec2(-1.0), vec2(1.0));
        v_tc[5] = t;
    }
    {
        vec4 s = vec4(a_pos, 1.0);
        vec3 t;
        uint m = a_mtx1.w * 4u;
        t = vec3(dot(R(m), s), dot(R(m + 4u), s), dot(R(m + 8u), s));
        uint pm = 0x500u + (XU(0x1056u) & 63u) * 4u;
        vec4 t4 = vec4(t, 1.0);
        t = vec3(dot(R(pm), t4), dot(R(pm + 4u), t4), dot(R(pm + 8u), t4));
        if (t.z == 0.0) t.xy = clamp(t.xy / 2.0, vec2(-1.0), vec2(1.0));
        v_tc[6] = t;
    }
    v_tc[7] = vec3(0.0);
}
