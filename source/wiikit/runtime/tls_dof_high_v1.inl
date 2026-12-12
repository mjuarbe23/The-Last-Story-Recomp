// TLS DoF High v1: opt-in, guarded two-pass background blur.
// Included in video.cpp after the EFB/copy data structures and shader linking helpers.
// Uses the actual GX copy ancestry; no shader/program IDs or chapter-specific addresses.
// Original mode does not create resources or alter renderer state.
namespace tls_dof_high_v1 {

enum class Mode { Original, Observe, High };
Mode mode() {
    static const Mode chosen = []() {
        const char* p = std::getenv("TLS_DOF_QUALITY");
        if (p && (std::strcmp(p, "High") == 0 || std::strcmp(p, "high") == 0)) return Mode::High;
        if (p && (std::strcmp(p, "Observe") == 0 || std::strcmp(p, "observe") == 0)) return Mode::Observe;
        return Mode::Original;
    }();
    return chosen;
}

struct Chain {
    int stage = 0; // 0 none; 1 depth; 2 scene color; 3 source; 4 draw1; 5 copy1; 6 draw2; 7 copy2
    uint64_t frame = 0, base_draw = 0, blur1_draw = 0, blur2_draw = 0;
    uint32_t depth = 0, color = 0, source = 0, pass1 = 0, pass2 = 0;
    int w = 0, h = 0, half_w = 0, half_h = 0;
    bool snap_ok = false;
};
Chain chain;
Tex original_background, filtered_h, filtered_v;
GLuint source_fbo = 0, snap_fbo = 0, blur_h_fbo = 0, blur_v_fbo = 0, gaussian = 0;
bool disabled = false;
uint64_t matched = 0, applied = 0;

void reset() { chain = Chain{}; }
bool slot_is(int slot, uint32_t addr, int w, int h) {
    if (!(used_maps() & (1u << slot)) || !(map_src[slot] >> 32) || (uint32_t)map_src[slot] != addr) return false;
    auto it = efb_copies.find(addr);
    return it != efb_copies.end() && it->second.name && it->second.w == w*S && it->second.h == h*S;
}
bool framebuffer(GLuint fb, GLuint texture) {
    glNamedFramebufferTexture(fb, GL_COLOR_ATTACHMENT0, texture, 0);
    return glCheckNamedFramebufferStatus(fb, GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
}
void prepare_texture(Tex& t, int w, int h) {
    ensure_tex(t, w, h, 1);
    glTextureParameteri(t.name, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTextureParameteri(t.name, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTextureParameteri(t.name, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTextureParameteri(t.name, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}

bool resources(int w, int h) {
    if (disabled || w < 128 || h < 128 || w > 2048 || h > 2048) return false;
    if (!gaussian) {
        const std::string vertex = R"GLSL(#version 450 core
out vec2 uv;
void main() {
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    uv = p;
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)GLSL";
        const std::string fragment = R"GLSL(#version 450 core
in vec2 uv;
layout(location=0) out vec4 frag;
layout(binding=0) uniform sampler2D source;
layout(location=0) uniform ivec2 axis;
layout(location=1) uniform float step_px;
void main() {
    vec2 d = vec2(axis) * step_px / vec2(textureSize(source,0));
    vec4 c = texture(source, uv) * 0.2270270270;
    c += (texture(source, uv + 1.0*d) + texture(source, uv - 1.0*d)) * 0.1945945946;
    c += (texture(source, uv + 2.0*d) + texture(source, uv - 2.0*d)) * 0.1216216216;
    c += (texture(source, uv + 3.0*d) + texture(source, uv - 3.0*d)) * 0.0540540541;
    c += (texture(source, uv + 4.0*d) + texture(source, uv - 4.0*d)) * 0.0162162162;
    frag = c;
}
)GLSL";
        gaussian = link(vertex, fragment);
        if (!gaussian) {
            disabled = true;
            rt_log("TLS_DOF_HIGH_V1 FALLBACK: GLSL compile/link failed");
            return false;
        }
        glCreateFramebuffers(1, &source_fbo);
        glCreateFramebuffers(1, &snap_fbo);
        glCreateFramebuffers(1, &blur_h_fbo);
        glCreateFramebuffers(1, &blur_v_fbo);
    }
    prepare_texture(original_background, w, h);
    prepare_texture(filtered_h, w, h);
    prepare_texture(filtered_v, w, h);
    if (!framebuffer(snap_fbo, original_background.name) ||
        !framebuffer(blur_h_fbo, filtered_h.name) ||
        !framebuffer(blur_v_fbo, filtered_v.name)) {
        disabled = true;
        rt_log("TLS_DOF_HIGH_V1 FALLBACK: private framebuffer incomplete");
        return false;
    }
    return true;
}

bool snapshot(uint32_t source_addr, int w, int h) {
    if (!resources(w*S, h*S)) return false;
    auto it = efb_copies.find(source_addr);
    if (it == efb_copies.end() || !it->second.name || it->second.w != w*S || it->second.h != h*S) return false;
    if (!framebuffer(source_fbo, it->second.name)) return false;
    // DSA copy: the original GX framebuffers and game EFB texture remain untouched.
    glBlitNamedFramebuffer(source_fbo, snap_fbo,
                           0, 0, w*S, h*S, 0, 0, w*S, h*S,
                           GL_COLOR_BUFFER_BIT, GL_NEAREST);
    return true;
}

GLuint render_blur() {
    const int w = chain.half_w * S, h = chain.half_h * S;
    if (!chain.snap_ok || !resources(w,h)) return 0;
    // This is invoked before the original GX composite reestablishes its full GL state.
    glBindVertexArray(empty_vao);
    glDisable(GL_BLEND);
    glDisable(GL_COLOR_LOGIC_OP);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE);
    glViewport(0,0,w,h);
    glUseProgram(gaussian);
    glProgramUniform1f(gaussian, 1, 0.60f * S);
    glBindSampler(0,0);
    glBindFramebuffer(GL_FRAMEBUFFER,blur_h_fbo);
    glProgramUniform2i(gaussian,0,1,0);
    glBindTextureUnit(0,original_background.name);
    glDrawArrays(GL_TRIANGLES,0,3);
    glBindFramebuffer(GL_FRAMEBUFFER,blur_v_fbo);
    glProgramUniform2i(gaussian,0,0,1);
    glBindTextureUnit(0,filtered_h.name);
    glDrawArrays(GL_TRIANGLES,0,3);
    glBindVertexArray(vao);
    // Draw() restores target FBO, viewport, program, scissor, blend and depth state.
    return filtered_v.name;
}

void after_copy(uint32_t address, int w, int h, bool is_depth, bool xfb) {
    if (mode() == Mode::Original) return;
    if (xfb) { reset(); return; }
    const uint64_t frame=cnt.frames, draw=cnt.draws;
    if (chain.stage && chain.frame != frame) reset();
    auto begin_depth = [&] {
        reset();
        if (is_depth && w == EFB_W && h >= 200 && h <= EFB_H && !(h & 1)) {
            chain.stage=1; chain.frame=frame; chain.base_draw=draw;
            chain.depth=address; chain.w=w; chain.h=h;
        }
    };
    switch (chain.stage) {
    case 0: begin_depth(); break;
    case 1:
        if (!is_depth && w==chain.w && h==chain.h && draw==chain.base_draw) {
            chain.stage=2; chain.color=address;
        } else begin_depth();
        break;
    case 2:
        if (!is_depth && w*2==chain.w && h*2==chain.h && draw==chain.base_draw) {
            chain.stage=3;chain.source=address;chain.half_w=w;chain.half_h=h;
            if (mode()==Mode::High) chain.snap_ok=snapshot(address,w,h);
        } else begin_depth();
        break;
    case 4:
        if (!is_depth && w==chain.half_w && h==chain.half_h && draw==chain.blur1_draw && address!=chain.source) {
            chain.stage=5;chain.pass1=address;
        } else begin_depth();
        break;
    case 6:
        if (!is_depth && w==chain.half_w && h==chain.half_h && draw==chain.blur2_draw && address!=chain.pass1) {
            chain.stage=7;chain.pass2=address;
        } else begin_depth();
        break;
    default: begin_depth();break;
    }
}

GLuint before_draw() {
    if (mode()==Mode::Original || !chain.stage || chain.frame!=cnt.frames) return 0;
    const uint64_t draw=cnt.draws;
    if (chain.stage==3) {
        if (draw==chain.base_draw+1 && slot_is(0,chain.source,chain.half_w,chain.half_h)) {
            chain.stage=4;chain.blur1_draw=draw;
        } else reset();
        return 0;
    }
    if (chain.stage==5) {
        if (draw==chain.blur1_draw+1 && slot_is(0,chain.pass1,chain.half_w,chain.half_h)) {
            chain.stage=6;chain.blur2_draw=draw;
        } else reset();
        return 0;
    }
    if (chain.stage==7) {
        const bool same = draw==chain.blur2_draw+1;
        const bool inputs = slot_is(0,chain.color,chain.w,chain.h)
            && slot_is(1,chain.depth,chain.w,chain.h)
            && slot_is(2,chain.pass2,chain.half_w,chain.half_h);
        if (!same || !inputs) {reset();return 0;}
        ++matched;
        if (matched<=5 || matched%600==0)
            rt_log("TLS_DOF_HIGH_V1 MATCH frame=%llu draw=%llu mode=%s",
                   (unsigned long long)cnt.frames,(unsigned long long)draw,
                   mode()==Mode::High?"High":"Observe");
        GLuint texture = mode()==Mode::High ? render_blur() : 0;
        if (texture) {
            ++applied;
            if (applied<=5 || applied%600==0)
                rt_log("TLS_DOF_HIGH_V1 APPLIED frame=%llu draw=%llu size=%dx%d",
                       (unsigned long long)cnt.frames,(unsigned long long)draw,
                       chain.half_w*S,chain.half_h*S);
        }
        reset();
        return texture;
    }
    return 0;
}
}
