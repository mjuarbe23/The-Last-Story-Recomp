#version 450 core
layout(std140, set = 0, binding = 8) uniform PS {
    ivec4 u_reg[4];       // PREV, C0, C1, C2 as set by the game
    ivec4 u_konst[4];
    ivec4 u_alpha;        // alpha test references, destination alpha value
    vec4 u_texdim[8];     // xy: 1 / (map size * 128); zw: texcoord scale * 128
    ivec4 u_indscale[4];  // indirect stage: coordinate shift s, t
    ivec4 u_indmtx[6];    // indirect matrices, two rows each: (a, b, c, shift)
    ivec4 u_fogi;         // fog: B's magnitude, B's shift, colour (0xRRGGBB), EFB scale
    vec4 u_fogf;          // fog: A, C, the range's centre and half width (EFB pixels)
    vec4 u_fogk[3];       // fog range: the ten k coefficients (and the tenth again)
};
layout(set = 0, binding = 0) uniform sampler2D s0;
layout(set = 0, binding = 1) uniform sampler2D s1;
layout(set = 0, binding = 2) uniform sampler2D s2;
layout(set = 0, binding = 3) uniform sampler2D s3;
layout(set = 0, binding = 4) uniform sampler2D s4;
layout(set = 0, binding = 5) uniform sampler2D s5;
layout(set = 0, binding = 6) uniform sampler2D s6;
layout(set = 0, binding = 7) uniform sampler2D s7;
layout(location = 0) in vec4 v_col0;
layout(location = 1) in vec4 v_col1;
layout(location = 2) in vec3 v_tc[8];
layout(location = 0) out vec4 o_col;
vec4 o_blend;
ivec4 S(sampler2D s, int map, ivec2 c) {
    // c is in texels * 128; half a unit in, a sample that sits exactly on a
    // texel's edge (common under indirect offsets) picks the texel the
    // hardware's floor would, whatever the float rounding
    return ivec4(round(texture(s, (vec2(c) + 0.5) * u_texdim[map].xy) * 255.0));
}
int idot(ivec3 a, ivec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
void main() {
    ivec4 prev = u_reg[0], c0 = u_reg[1], c1 = u_reg[2], c2 = u_reg[3];
    ivec4 col0 = ivec4(round(v_col0 * 255.0)), col1 = ivec4(round(v_col1 * 255.0));
    int alphabump = 0;
    ivec2 tevcoord = ivec2(0), wrapped;
    ivec4 tex, ras, konst;
    ivec2 uv0 = ivec2(round((v_tc[0].z == 0.0 ? v_tc[0].xy : v_tc[0].xy / v_tc[0].z) * u_texdim[0].zw));
    ivec2 uv1 = ivec2(round((v_tc[1].z == 0.0 ? v_tc[1].xy : v_tc[1].xy / v_tc[1].z) * u_texdim[1].zw));
    ivec2 uv2 = ivec2(round((v_tc[2].z == 0.0 ? v_tc[2].xy : v_tc[2].xy / v_tc[2].z) * u_texdim[2].zw));
    ivec2 uv3 = ivec2(round((v_tc[3].z == 0.0 ? v_tc[3].xy : v_tc[3].xy / v_tc[3].z) * u_texdim[3].zw));
    ivec2 uv4 = ivec2(round((v_tc[4].z == 0.0 ? v_tc[4].xy : v_tc[4].xy / v_tc[4].z) * u_texdim[4].zw));
    ivec2 uv5 = ivec2(round((v_tc[5].z == 0.0 ? v_tc[5].xy : v_tc[5].xy / v_tc[5].z) * u_texdim[5].zw));
    ivec3 ind0 = S(s1, 1, uv1 >> u_indscale[0].xy).abg;
    ivec3 ind1 = S(s3, 3, uv3 >> u_indscale[1].xy).abg;
    // stage 0
    {
        ivec2 tr = ivec2(0);
        wrapped.x = uv0.x;
        wrapped.y = uv0.y;
        tevcoord = wrapped + tr;
        tevcoord = (tevcoord << 8) >> 8;
        tex = ivec4(0);
        ras = col0.rgba;
        konst = ivec4(u_konst[1].rgb, u_konst[1].a);
        ivec4 ta = ivec4(ivec3(0), 0) & 255;
        ivec4 tb = ivec4(ras.rgb, ras.a) & 255;
        ivec4 tc = ivec4(konst.rgb, konst.a) & 255;
        ivec4 td = ivec4(ivec3(0), 0);
        ivec3 rc = (((td.rgb) << 0) + ((((ta.rgb << 8) + (tb.rgb - ta.rgb) * (tc.rgb + (tc.rgb >> 7))) << 0) + 128 >> 8));
        rc = clamp(rc, ivec3(0), ivec3(255));
        int ra = (((td.a) << 0) + ((((ta.a << 8) + (tb.a - ta.a) * (tc.a + (tc.a >> 7))) << 0) + 128 >> 8));
        ra = clamp(ra, int(0), int(255));
        c1.rgb = rc;
        prev.a = ra;
    }
    // stage 1
    {
        ivec2 tr = ivec2(0);
        wrapped.x = uv2.x;
        wrapped.y = uv2.y;
        tevcoord = wrapped + tr;
        tevcoord = (tevcoord << 8) >> 8;
        tex = S(s2, 2, tevcoord).rgba;
        ras = col0.rgba;
        konst = ivec4(u_konst[0].rrr, u_konst[0].a);
        ivec4 ta = ivec4(tex.rgb, 0) & 255;
        ivec4 tb = ivec4(ivec3(0), 0) & 255;
        ivec4 tc = ivec4(ivec3(0), 0) & 255;
        ivec4 td = ivec4(konst.rgb, prev.a);
        ivec3 rc = (((td.rgb - 128) << 0) + ((((ta.rgb << 8) + (tb.rgb - ta.rgb) * (tc.rgb + (tc.rgb >> 7))) << 0) + 128 >> 8));
        rc = clamp(rc, ivec3(0), ivec3(255));
        int ra = (((td.a) << 0) + ((((ta.a << 8) + (tb.a - ta.a) * (tc.a + (tc.a >> 7))) << 0) + 128 >> 8));
        ra = clamp(ra, int(0), int(255));
        c0.rgb = rc;
        prev.a = ra;
    }
    // stage 2
    {
        ivec3 ic = ind1 & 255;
        ic.x += -128;
        ic.y += -128;
        ic.z += -128;
        ivec2 tr = ivec2(idot(u_indmtx[2].xyz, ic), idot(u_indmtx[3].xyz, ic)) >> 3;
        int sh = u_indmtx[2].w;
        tr = sh >= 0 ? tr >> sh : tr << -sh;
        wrapped.x = uv2.x;
        wrapped.y = uv2.y;
        tevcoord = wrapped + tr;
        tevcoord = (tevcoord << 8) >> 8;
        tex = S(s2, 2, tevcoord).rgba;
        ras = col0.rgba;
        konst = ivec4(u_konst[0].rgb, u_konst[0].a);
        ivec4 ta = ivec4(ivec3(0), 0) & 255;
        ivec4 tb = ivec4(c1.rgb, 0) & 255;
        ivec4 tc = ivec4(tex.rgb, 0) & 255;
        ivec4 td = ivec4(ivec3(0), prev.a);
        ivec3 rc = (((td.rgb) << 0) + ((((ta.rgb << 8) + (tb.rgb - ta.rgb) * (tc.rgb + (tc.rgb >> 7))) << 0) + 128 >> 8));
        rc = clamp(rc, ivec3(0), ivec3(255));
        int ra = (((td.a) << 0) + ((((ta.a << 8) + (tb.a - ta.a) * (tc.a + (tc.a >> 7))) << 0) + 128 >> 8));
        ra = clamp(ra, int(0), int(255));
        prev.rgb = rc;
        prev.a = ra;
    }
    // stage 3
    {
        ivec3 ic = ind0 & 255;
        ic.x += -128;
        ic.y += -128;
        ic.z += -128;
        ivec2 tr = ivec2(idot(u_indmtx[0].xyz, ic), idot(u_indmtx[1].xyz, ic)) >> 3;
        int sh = u_indmtx[0].w;
        tr = sh >= 0 ? tr >> sh : tr << -sh;
        wrapped.x = uv0.x;
        wrapped.y = uv0.y;
        tevcoord = wrapped + tr;
        tevcoord = (tevcoord << 8) >> 8;
        tex = S(s0, 0, tevcoord).rgba;
        ras = col0.rgba;
        konst = ivec4(u_konst[0].rrr, u_konst[0].a);
        ivec4 ta = ivec4(prev.rgb, 0) & 255;
        ivec4 tb = ivec4(tex.rgb, 0) & 255;
        ivec4 tc = ivec4(ivec3(255), 0) & 255;
        ivec4 td = ivec4(ivec3(0), prev.a);
        ivec3 rc = (((td.rgb) << 0) + ((((ta.rgb << 8) + (tb.rgb - ta.rgb) * (tc.rgb + (tc.rgb >> 7))) << 0) + 128 >> 8));
        rc = clamp(rc, ivec3(0), ivec3(255));
        int ra = (((td.a) << 0) + ((((ta.a << 8) + (tb.a - ta.a) * (tc.a + (tc.a >> 7))) << 0) + 128 >> 8));
        ra = clamp(ra, int(0), int(255));
        c2.rgb = rc;
        prev.a = ra;
    }
    // stage 4
    {
        ivec2 tr = ivec2(0);
        wrapped.x = uv0.x;
        wrapped.y = uv0.y;
        tevcoord = wrapped + tr;
        tevcoord = (tevcoord << 8) >> 8;
        tex = ivec4(0);
        ras = col0.rgba;
        konst = ivec4(u_konst[0].rgb, u_konst[0].a);
        ivec4 ta = ivec4(prev.rgb, 0) & 255;
        ivec4 tb = ivec4(c2.rgb, 0) & 255;
        ivec4 tc = ivec4(c0.rgb, 0) & 255;
        ivec4 td = ivec4(ivec3(0), prev.a);
        ivec3 rc = (((td.rgb) << 1) + ((((ta.rgb << 8) + (tb.rgb - ta.rgb) * (tc.rgb + (tc.rgb >> 7))) << 1) + 128 >> 8));
        rc = clamp(rc, ivec3(0), ivec3(255));
        int ra = (((td.a) << 0) + ((((ta.a << 8) + (tb.a - ta.a) * (tc.a + (tc.a >> 7))) << 0) + 128 >> 8));
        ra = clamp(ra, int(0), int(255));
        prev.rgb = rc;
        prev.a = ra;
    }
    // stage 5
    {
        ivec2 tr = ivec2(0);
        wrapped.x = uv4.x;
        wrapped.y = uv4.y;
        tevcoord = wrapped + tr;
        tevcoord = (tevcoord << 8) >> 8;
        tex = S(s4, 4, tevcoord).raba;
        ras = ivec4(0);
        konst = ivec4(ivec3(64), 255);
        ivec4 ta = ivec4(ivec3(0), 0) & 255;
        ivec4 tb = ivec4(ivec3(0), 0) & 255;
        ivec4 tc = ivec4(ivec3(0), 0) & 255;
        ivec4 td = ivec4(tex.rgb, prev.a);
        ivec3 rc = (((td.rgb) << 0) + ((((ta.rgb << 8) + (tb.rgb - ta.rgb) * (tc.rgb + (tc.rgb >> 7))) << 0) + 128 >> 8));
        rc = clamp(rc, ivec3(0), ivec3(255));
        int ra = (((td.a) << 0) + ((((ta.a << 8) + (tb.a - ta.a) * (tc.a + (tc.a >> 7))) << 0) + 128 >> 8));
        ra = clamp(ra, int(0), int(255));
        c0.rgb = rc;
        prev.a = ra;
    }
    // stage 6
    {
        ivec2 tr = ivec2(0);
        wrapped.x = uv5.x;
        wrapped.y = uv5.y;
        tevcoord = wrapped + tr;
        tevcoord = (tevcoord << 8) >> 8;
        tex = S(s5, 5, tevcoord).agba;
        ras = ivec4(0);
        konst = ivec4(ivec3(64), 255);
        ivec4 ta = ivec4(c0.rgb, 0) & 255;
        ivec4 tb = ivec4(tex.rgb, 0) & 255;
        ivec4 tc = ivec4(ivec3(255), 0) & 255;
        ivec4 td = ivec4(ivec3(0), prev.a);
        ivec3 rc = td.rgb + (((ta.r | ta.g << 8) > (tb.r | tb.g << 8)) ? tc.rgb : ivec3(0));
        rc = clamp(rc, ivec3(-1024), ivec3(1023));
        int ra = (((td.a) << 0) + ((((ta.a << 8) + (tb.a - ta.a) * (tc.a + (tc.a >> 7))) << 0) + 128 >> 8));
        ra = clamp(ra, int(0), int(255));
        c1.rgb = rc;
        prev.a = ra;
    }
    // stage 7
    {
        ivec2 tr = ivec2(0);
        wrapped.x = uv0.x;
        wrapped.y = uv0.y;
        tevcoord = wrapped + tr;
        tevcoord = (tevcoord << 8) >> 8;
        tex = ivec4(0);
        ras = ivec4(0);
        konst = ivec4(u_konst[3].rgb, 255);
        ivec4 ta = ivec4(ivec3(0), 0) & 255;
        ivec4 tb = ivec4(konst.rgb, 0) & 255;
        ivec4 tc = ivec4(prev.rgb, 0) & 255;
        ivec4 td = ivec4(ivec3(0), prev.a);
        ivec3 rc = (((td.rgb) << 0) + ((((ta.rgb << 8) + (tb.rgb - ta.rgb) * (tc.rgb + (tc.rgb >> 7))) << 0) + 128 >> 8));
        rc = clamp(rc, ivec3(0), ivec3(255));
        int ra = (((td.a) << 0) + ((((ta.a << 8) + (tb.a - ta.a) * (tc.a + (tc.a >> 7))) << 0) + 128 >> 8));
        ra = clamp(ra, int(0), int(255));
        c0.rgb = rc;
        prev.a = ra;
    }
    // stage 8
    {
        ivec2 tr = ivec2(0);
        wrapped.x = uv0.x;
        wrapped.y = uv0.y;
        tevcoord = wrapped + tr;
        tevcoord = (tevcoord << 8) >> 8;
        tex = ivec4(0);
        ras = ivec4(0);
        konst = ivec4(ivec3(64), 255);
        ivec4 ta = ivec4(prev.rgb, 0) & 255;
        ivec4 tb = ivec4(c0.rgb, 0) & 255;
        ivec4 tc = ivec4(c1.rgb, 0) & 255;
        ivec4 td = ivec4(ivec3(0), prev.a);
        ivec3 rc = (((td.rgb) << 0) + ((((ta.rgb << 8) + (tb.rgb - ta.rgb) * (tc.rgb + (tc.rgb >> 7))) << 0) + 128 >> 8));
        rc = clamp(rc, ivec3(0), ivec3(255));
        int ra = (((td.a) << 0) + ((((ta.a << 8) + (tb.a - ta.a) * (tc.a + (tc.a >> 7))) << 0) + 128 >> 8));
        ra = clamp(ra, int(0), int(255));
        prev.rgb = rc;
        prev.a = ra;
    }
    ivec4 fin = prev & 255;
    o_blend = vec4(fin) / 255.0;
    o_col = o_blend;
}
