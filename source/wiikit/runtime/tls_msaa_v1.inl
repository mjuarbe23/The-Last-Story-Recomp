// TLS MSAA V1: native OpenGL 4.5, opt-in multisampled EFB.
// Independent implementation of the EFB render/resolve architecture used by Dolphin.
// No Dolphin code is included. This file is included inside video.cpp's anonymous namespace,
// after the existing GL shader link helper and EFB diagnostics declarations.
namespace tls_msaa_v1 {
static GLuint color_ms = 0, depth_ms = 0, framebuffer_ms = 0;
static GLuint depth_shader = 0;
static int samples = 1;
static uint64_t resolves = 0;

static int requested_samples() {
    static const int setting = [] {
        const char* e = std::getenv("TLS_MSAA_SAMPLES");
        if (!e || !*e || std::strcmp(e, "0") == 0 || std::strcmp(e, "1") == 0)
            return 1;
        if (std::strcmp(e, "2") == 0) return 2;
        if (std::strcmp(e, "4") == 0) return 4;
        if (std::strcmp(e, "8") == 0) return 8; // TLS_MSAA_8X
        rt_log("TLS_MSAA_V1 OFF unsupported TLS_MSAA_SAMPLES value (supported: 1, 2, 4, 8)");
        return 1;
    }();
    return setting;
}

// With glClipControl(GL_LOWER_LEFT,GL_ZERO_TO_ONE), this fragment's coordinate
// addresses exactly the same MSAA depth texel as the renderer's single-sample EFB.
// Deterministically choose sample zero for depth; never average depth values.
// A later fidelity enhancement could select a different sample policy, but must
// not silently change the Wii depth-copy packing or compare conventions.
static constexpr const char* depth_vs = R"MSAA(#version 450 core
void main() {
    vec2 p=vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    gl_Position=vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)MSAA";
static constexpr const char* depth_fs = R"MSAA(#version 450 core
layout(binding=0) uniform sampler2DMS tls_ms_depth;
void main() {
    gl_FragDepth=texelFetch(tls_ms_depth, ivec2(gl_FragCoord.xy), 0).r;
}
)MSAA";

static void init() {
    const int want = requested_samples();
    if (want == 1) return;
    // TLS_MSAA_8X: multisampled color/depth textures have separate GL limits.
    // Do not allocate unless the device reports support for BOTH attachment types.
    GLint max_samples = 0, max_color_samples = 0, max_depth_samples = 0;
    glGetIntegerv(GL_MAX_SAMPLES, &max_samples);
    glGetIntegerv(GL_MAX_COLOR_TEXTURE_SAMPLES, &max_color_samples);
    glGetIntegerv(GL_MAX_DEPTH_TEXTURE_SAMPLES, &max_depth_samples);
    const GLint max_supported = std::min(max_samples, std::min(max_color_samples, max_depth_samples));
    if (max_supported < want) {
        rt_log("TLS_MSAA_V1 FALLBACK requested=%d max_supported=%d generic=%d color_tex=%d depth_tex=%d",
               want,(int)max_supported,(int)max_samples,(int)max_color_samples,(int)max_depth_samples);
        return;
    }
    GLuint shader = link(depth_vs, depth_fs);
    if (!shader) {
        rt_log("TLS_MSAA_V1 FALLBACK unable to link depth resolve shader");
        return;
    }
    GLuint col = 0, dep = 0, fbo = 0;
    glCreateTextures(GL_TEXTURE_2D_MULTISAMPLE, 1, &col);
    glCreateTextures(GL_TEXTURE_2D_MULTISAMPLE, 1, &dep);
    if (col && dep) {
        glTextureStorage2DMultisample(col,want,GL_RGBA8,EFB_W*S,EFB_H*S,GL_TRUE);
        glTextureStorage2DMultisample(dep,want,GL_DEPTH_COMPONENT32F,EFB_W*S,EFB_H*S,GL_TRUE);
        glCreateFramebuffers(1,&fbo);
        if (fbo) {
            glNamedFramebufferTexture(fbo,GL_COLOR_ATTACHMENT0,col,0);
            glNamedFramebufferTexture(fbo,GL_DEPTH_ATTACHMENT,dep,0);
        }
    }
    GLenum status = fbo ? glCheckNamedFramebufferStatus(fbo,GL_FRAMEBUFFER) : 0;
    GLenum error = glGetError();
    if (status != GL_FRAMEBUFFER_COMPLETE || error != GL_NO_ERROR) {
        rt_log("TLS_MSAA_V1 FALLBACK incomplete multisampled EFB status=0x%04X error=0x%04X",
               (unsigned)status,(unsigned)error);
        if (fbo) glDeleteFramebuffers(1,&fbo);
        if (col) glDeleteTextures(1,&col);
        if (dep) glDeleteTextures(1,&dep);
        glDeleteProgram(shader);
        return;
    }
    color_ms=col;depth_ms=dep;framebuffer_ms=fbo;depth_shader=shader;samples=want;
    rt_log("TLS_MSAA_V1 READY samples=%d size=%dx%d",samples,EFB_W*S,EFB_H*S);
}

static GLuint draw_fbo() { return framebuffer_ms ? framebuffer_ms : efb_fbo; }

// The ordinary EFB texture remains the only source for existing GX copy shaders.
// Resolve color to it using a legal MSAA->single-sample framebuffer blit.
// Resolve depth with a shader, writing gl_FragDepth into the old EFB depth texture;
// this preserves its usual sampler2D and CPU readback interfaces, unlike a
// depth blit whose cross-sample-count behavior varies among drivers.
static void resolve() {
    if (!framebuffer_ms) return;
    const GLsizei w=EFB_W*S, h=EFB_H*S;
    glDisable(GL_SCISSOR_TEST);
    glBlitNamedFramebuffer(framebuffer_ms,efb_fbo,0,0,w,h,0,0,w,h,
                           GL_COLOR_BUFFER_BIT,GL_NEAREST);
    glBindFramebuffer(GL_FRAMEBUFFER,efb_fbo);
    glViewport(0,0,w,h);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_COLOR_LOGIC_OP);
    glDisable(GL_CULL_FACE);
    glColorMask(GL_FALSE,GL_FALSE,GL_FALSE,GL_FALSE);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_ALWAYS);
    glDepthMask(GL_TRUE);
    glUseProgram(depth_shader);
    glBindTextureUnit(0,depth_ms);
    glBindSampler(0,0);
    glBindVertexArray(empty_vao);
    glDrawArrays(GL_TRIANGLES,0,3);
    glBindVertexArray(vao);
    ++resolves;
    if (resolves==1) rt_log("TLS_MSAA_V1 RESOLVE first color/depth copies complete");
}
}
