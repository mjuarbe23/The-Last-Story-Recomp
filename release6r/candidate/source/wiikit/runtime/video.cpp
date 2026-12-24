// wiikit runtime — the renderer: a window, and the GX record drawn with OpenGL 4.5.
//
// It runs on the host's main thread, which owns the window and the GL
// context; the game runs on its own threads and hands over its GX record
// (video.h) in chunks, at most --frames-ahead frames ahead. The renderer keeps a mirror
// of the BP and XF registers from the record and turns each draw into GL
// state and a program generated from the TEV configuration (gxshader.cpp).
//
// The EFB is a framebuffer of 640 x 528 (times --scale), stored top row
// first as on the console. EFB copies stay on the host GPU: to the XFB they
// become the frames VI shows, by address; to textures they are converted to
// what the target format would decode to, and the game's later binds of that
// address find them (gx.cpp). On each VI retrace the XFB that VI's top-field
// register names is presented on a 4:3 or 16:9 screen (SYSCONF), as large as
// the window allows.
#include "video.h"
#include "tls_graphics_backend.hpp"
#include "tls_graphics_pixel_uniforms.hpp"
#include "tls_graphics_texture.hpp"
#include "tls_graphics_efb_geometry.hpp"
#include "tls_graphics_utility_shaders.hpp"
#include "tls_graphics_bloom.hpp"
#include "tls_graphics_render_state.hpp"
#include "tls_vk_live_bridge.hpp"
#include "tls_vk_cpu_profile.hpp"
#include "tls_6e_trace.hpp"
#include "tls_vk_retrace_priority.hpp"
#include "tls_vk_vi_field.hpp"
#ifdef TLS_NATIVE_VULKAN
#include "tls_vk_gx_record_player.hpp"
#include <exception>
#endif
#include "gl.h"
#include "rt.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdlib>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <filesystem>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include "tls_smaa_vendor.hpp"
#include "tls_precache_font.hpp"

#define WIIKIT_GL_DEFINE(T, n) T n = nullptr;
WIIKIT_GL_FUNCS(WIIKIT_GL_DEFINE)
#undef WIIKIT_GL_DEFINE

std::string gx_shader_key(const uint32_t* bp, const uint32_t* xf, uint8_t vflags);
void gx_shader_gen(const uint32_t* bp, const uint32_t* xf, uint8_t vflags, std::string& vs, std::string& fs);

namespace {

VideoOptions opt;
constexpr int EFB_W = tls_graphics::EFB_W, EFB_H = tls_graphics::EFB_H;
using Clock = std::chrono::steady_clock;

// ---- the queue from the game ------------------------------------------------------------------
struct Chunk { std::vector<uint8_t> data; int frames; bool readback = false; uint32_t copy = 0; uint64_t sequence = 0; };   // copy: video_copy_read's
std::mutex qmx;
std::condition_variable q_space;
std::deque<Chunk> q;
// Queue sequence is published only after enqueue, while qmx is held.
std::atomic<uint64_t> queued_sequence{0}, retrace_cutoff{0};
void enqueue_chunk(Chunk c) {
    c.sequence=queued_sequence.load(std::memory_order_relaxed)+1;
    q.push_back(std::move(c));
    queued_sequence.store(q.back().sequence,std::memory_order_release);
}
std::vector<std::vector<uint8_t>> spare;           // record buffers to reuse (under qmx)
int q_frames = 0;
tls_vk_cpu_profile::Profile cpu_profile;
// Called by the window owner once per report interval. No per-draw logging.
void report_cpu_profile(){
    if(!cpu_profile.enabled.load(std::memory_order_relaxed))return;
    const auto attempts=cpu_profile.attempts.exchange(0),timeouts=cpu_profile.timeouts.exchange(0);
    const auto lock=cpu_profile.lock_us.exchange(0),room=cpu_profile.room_us.exchange(0),maxwait=cpu_profile.max_wait_us.exchange(0);
    bool slow=maxwait>=20000 || room>=20000 || lock>=20000;
    for(unsigned i=0;i<tls_vk_cpu_profile::Count;++i)if(cpu_profile.stages[i].max>=20000&&i!=tls_vk_cpu_profile::Records)slow=true;
    if(slow){
        rt_log("[TLS CPU concurrency] queue interval: attempts=%llu timeouts=%llu mutex_us=%llu room_us=%llu max_attempt_us=%llu",(unsigned long long)attempts,(unsigned long long)timeouts,(unsigned long long)lock,(unsigned long long)room,(unsigned long long)maxwait);
    }
    for(unsigned i=0;i<tls_vk_cpu_profile::Count;++i){
        auto a=cpu_profile.stages[i];cpu_profile.stages[i]={};const auto blocked=cpu_profile.blocked_us[i].exchange(0);
        if(slow&&(a.max>=20000||blocked>=1000))rt_log("[TLS CPU concurrency] phase=%s calls=%llu wall_us=%llu max_us=%llu sampled_blocked_us=%llu",tls_vk_cpu_profile::names[i],(unsigned long long)a.calls,(unsigned long long)a.total,(unsigned long long)a.max,(unsigned long long)blocked);
    }
}
SDL_Semaphore* wake = nullptr;
std::atomic<uint32_t> xfb_addr{0}, retraces{0}, vi_lines{480};
tls_vk_vi_field::Mailbox field_requests;
tls_vk_vi_field::Request dispatch_field{}; // renderer-owner only
// an EFB read-back asked for by the CPU (video_efb_read), done in the queue's order
std::mutex rb_mx;
std::condition_variable rb_cv;
bool rb_ready = false;
std::vector<uint32_t>*rb_argb = nullptr, *rb_z = nullptr;
std::vector<uint8_t>* rb_rgba = nullptr;           // video_copy_read's
int rb_w = 0, rb_h = 0;
std::mutex pad_mx;
PadState pad;
ClassicState classic[4];

// ---- GX state, as the record left it --------------------------------------------------------
uint32_t bp[0x100], xf[0x1058];
uint32_t xf_lo = 0, xf_hi = 0x1058;                // XF words not yet uploaded
int32_t tev_reg[4][4], tev_konst[4][4];

using PSUniforms = tls_graphics::PSUniforms;

// ---- GL objects -------------------------------------------------------------------------------
SDL_Window* win = nullptr;
int S = 1;                                         // EFB scale
GLuint efb_fbo, efb_col, efb_dep, copy_fbo, vao, empty_vao, vbo, quad_ibo, xf_ubo, ps_ubo, samplers[8];
GLuint copy_prog;
GLint copy_rect_loc, copy_mode_loc;
constexpr size_t VBO_CAP = 64u << 20;
size_t vbo_off = 0;
// The vertex buffer is a ring mapped once, persistently: draws copy their
// vertices straight into it. glBufferSubData into a buffer the GPU is still
// reading makes the driver order a copy between draws, and at thousands of
// draws a frame the GPU spends its time waiting on those. The ring is fenced
// in quarters: a quarter is written again only when the GPU is done with it.
uint8_t* vbo_ptr = nullptr;
GLsync vbo_fence[4] = {};
constexpr size_t VBO_QUARTER = VBO_CAP / 4;
PSUniforms ps_last;
bool ps_valid = false;
uint32_t sampler_mode[8][2];
bool sampler_set[8];

// TLS FXAA PHASE 2: optional presentation-only postprocessing
// Opt-in via TLS_FXAA=1, read on the GL/main thread. Do not change the game's EFB.
GLuint tls_fxaa_fbo = 0, tls_fxaa_tex = 0, tls_fxaa_program = 0;
int tls_fxaa_w = 0, tls_fxaa_h = 0;
bool tls_fxaa_failed = false;

// TLS POSTPROCESS PATH STAGING: off by default, tested independently before CAS/FSR.
// This is an identity framebuffer pass, NOT an implementation of FSR or CAS.
bool tls_postprocess_test_requested() {
    static const bool enabled = [] {
        const char* value = std::getenv("TLS_POSTPROCESS_TEST");
        return value && std::strcmp(value, "1") == 0;
    }();
    return enabled;
}
GLuint tls_postprocess_test_fbo = 0, tls_postprocess_test_tex = 0;
int tls_postprocess_test_w = 0, tls_postprocess_test_h = 0;
bool tls_postprocess_test_failed = false;
bool tls_cas_requested() {
    static const bool enabled = [] {
        const char* value = std::getenv("TLS_CAS");
        return value && std::strcmp(value, "1") == 0;
    }();
    return enabled;
}
int tls_cas_strength() {
    static const int value = [] {
        const char* str = std::getenv("TLS_CAS_STRENGTH");
        if (!str || !*str) return 50;
        char* end = nullptr;
        long v = std::strtol(str, &end, 10);
        return end && *end == '\0' ? (int)std::clamp(v, 0L, 100L) : 50;
    }();
    return value;
}
GLuint tls_cas_program = 0;
GLint tls_cas_strength_loc = -1;
bool tls_cas_failed = false;


// TLS graphics v0.4: shared framebuffer allocation for the opt-in postprocess
// path. Keep the prior attachment if a resize fails; never touch Wii EFB.
// Called on the GL thread with the owning context current.
bool tls_postprocess_target(GLuint& fbo, GLuint& tex, int w, int h, const char* label) {
    if (w <= 0 || h <= 0) return false;
    if (!fbo) glCreateFramebuffers(1, &fbo);
    if (!fbo) { rt_log("video: TLS %s framebuffer creation failed", label); return false; }
    GLuint next = 0;
    glCreateTextures(GL_TEXTURE_2D, 1, &next);
    if (!next) { rt_log("video: TLS %s texture creation failed", label); return false; }
    glTextureStorage2D(next, 1, GL_RGBA8, w, h);
    glTextureParameteri(next, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTextureParameteri(next, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTextureParameteri(next, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTextureParameteri(next, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glNamedFramebufferTexture(fbo, GL_COLOR_ATTACHMENT0, next, 0);
    if (glCheckNamedFramebufferStatus(fbo, GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        glNamedFramebufferTexture(fbo, GL_COLOR_ATTACHMENT0, tex, 0);
        glDeleteTextures(1, &next);
        rt_log("video: TLS %s framebuffer incomplete (%dx%d)", label, w, h);
        return false;
    }
    if (tex) glDeleteTextures(1, &tex);
    tex = next;
    return true;
}

bool tls_postprocess_test_begin(int w, int h) {
    if (!tls_postprocess_test_requested() || tls_postprocess_test_failed || w <= 0 || h <= 0) return false;
    if (!tls_postprocess_test_tex || tls_postprocess_test_w != w || tls_postprocess_test_h != h) {
        if (!tls_postprocess_target(tls_postprocess_test_fbo, tls_postprocess_test_tex,
                                    w, h, "staging")) {
            tls_postprocess_test_failed = true;
            rt_log("video: TLS postprocess allocation failed; legacy presentation retained");
            return false;
        }
        tls_postprocess_test_w = w;
        tls_postprocess_test_h = h;
        rt_log("video: TLS postprocess staging input %dx%d", w, h);
    }
    return true;
}

bool tls_fxaa_requested() {
    static const bool enabled = [] {
        const char* value = std::getenv("TLS_FXAA");
        return value && std::strcmp(value, "1") == 0;
    }();
    return enabled;
}

// TLS GRAPHICS PHASE 1: optional texture sampling overrides
// Values are passed by the launcher as environment variables and read only
// from the render thread, with the GL context current.
uint8_t tls_sampler_surface[8] = {};  // 0 = EFB/none, 1 = normal, 2 = normal with mips

int tls_filter_mode() {
    static const int mode = [] {
        const char* v = std::getenv("TLS_TEXTURE_FILTER");
        if (v && std::strcmp(v, "bilinear") == 0) return 1;
        if (v && std::strcmp(v, "trilinear") == 0) return 2;
        return 0;
    }();
    return mode;
}

float tls_anisotropy() {
    static const float value = [] {
        const char* raw = std::getenv("TLS_ANISOTROPY");
        int wanted = raw ? std::atoi(raw) : 1;
        wanted = std::clamp(wanted, 1, 16);
        // wiikit's video.cpp runs on the main thread; the GL context is current.
        if (wanted > 1 &&
            (SDL_GL_ExtensionSupported("GL_EXT_texture_filter_anisotropic") ||
             SDL_GL_ExtensionSupported("GL_ARB_texture_filter_anisotropic")))
            return (float)wanted;
        return 1.0f;
    }();
    return value;
}


struct Tex { GLuint name = 0; int w = 0, h = 0, levels = 0; };
std::unordered_map<uint32_t, Tex> texs;            // decoded textures, by id
std::unordered_map<uint32_t, Tex> efb_copies;      // EFB copies to texture, by address
std::unordered_map<uint32_t, Tex> xfbs;            // EFB copies to the XFB, by address
uint64_t map_src[8];                               // per map: texture id, or 1 << 32 | EFB copy address
uint32_t last_xfb = 0;
std::unordered_map<std::string, GLuint> programs;       // by the registers that shape the code (gx_shader_key)
// by the code itself: registers a game rewrites with bits the generator
// ignores give new keys for the same code, and a link costs milliseconds
// (Crystal Bearers: 1 160 keys for 396 programs in its title's first minute)
std::unordered_map<std::string, GLuint> programs_by_source;

struct Counters { uint64_t frames, presents, draws, programs, linked, cached; } cnt;
bool dump_ps = false;                              // WIIKIT_SHADERDUMP: log the next uniforms

int32_t s11(uint32_t v) { return (int32_t)((v & 0x7FF) << 21) >> 21; }
int32_t s10(uint32_t v) { return (int32_t)((v & 0x3FF) << 22) >> 22; }
float fx(uint32_t a) { float f; std::memcpy(&f, &xf[a], 4); return f; }

// ---- GL helpers ---------------------------------------------------------------------------------
bool gl_load() {
    bool ok = true;
#define WIIKIT_GL_LOAD(T, n)                                                   \
    n = reinterpret_cast<T>(SDL_GL_GetProcAddress(#n));                        \
    if (!n) { rt_log("video: no %s", #n); ok = false; }
    WIIKIT_GL_FUNCS(WIIKIT_GL_LOAD)
#undef WIIKIT_GL_LOAD
    return ok;
}

// A link in two halves: started, the driver may compile on its own threads
// (GL_KHR_parallel_shader_compile) while the renderer goes on; finished, it
// waits for the driver if it has to.
struct Linking { GLuint p = 0, v = 0, f = 0; };

Linking link_start(const std::string& vs, const std::string& fs) {
    Linking l;
    auto shader = [](GLenum type, const std::string& src) {
        GLuint sh = glCreateShader(type);
        const char* c = src.c_str();
        glShaderSource(sh, 1, &c, nullptr);
        glCompileShader(sh);
        return sh;
    };
    l.v = shader(GL_VERTEX_SHADER, vs);
    l.f = shader(GL_FRAGMENT_SHADER, fs);
    l.p = glCreateProgram();
    glAttachShader(l.p, l.v);
    glAttachShader(l.p, l.f);
    glProgramParameteri(l.p, GL_PROGRAM_BINARY_RETRIEVABLE_HINT, GL_TRUE);   // for the shader cache
    glLinkProgram(l.p);
    return l;
}

GLuint link_finish(Linking& l, const std::string& vs, const std::string& fs) {
    GLint ok = 0;
    for (auto [sh, src] : {std::pair<GLuint, const std::string*>{l.v, &vs}, {l.f, &fs}}) {
        glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
        if (!ok) {
            char log[4096];
            glGetShaderInfoLog(sh, sizeof log, nullptr, log);
            rt_log("video: shader does not compile:\n%s\n%s", log, src->c_str());
        }
    }
    glDeleteShader(l.v);
    glDeleteShader(l.f);
    glGetProgramiv(l.p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[4096];
        glGetProgramInfoLog(l.p, sizeof log, nullptr, log);
        rt_log("video: program does not link: %s", log);
        glDeleteProgram(l.p);
        return 0;
    }
    return l.p;
}

GLuint link(const std::string& vs, const std::string& fs) {
    Linking l = link_start(vs, fs);
    return link_finish(l, vs, fs);
}

// The shader cache: each program linked is kept on disk as the driver's
// binary (VideoOptions::shader_cache, EXTRACT_DIR/../shadercache), named by
// a hash of its source and of the driver. The next time the game asks for
// it, it loads in microseconds where a link takes milliseconds: a scene seen
// once no longer stutters the first time it is drawn again. A driver that
// changed gives other names; one that refuses a binary gets the program
// linked anew.
uint64_t source_hash(const std::string& source) {
    static const std::string driver = std::string((const char*)glGetString(GL_RENDERER)) + '\0' +
                                      (const char*)glGetString(GL_VERSION) + '\0';
    uint64_t h = 0xCBF29CE484222325ull;                                  // FNV-1a
    for (const std::string* s : {&driver, &source})
        for (unsigned char ch : *s) h = (h ^ ch) * 0x100000001B3ull;
    return h;
}

std::string cache_path(uint64_t hash) {
    char name[32];
    std::snprintf(name, sizeof name, "/%016llx.bin", (unsigned long long)hash);
    return opt.shader_cache + name;
}

GLuint load_program(uint64_t hash) {
    if (opt.shader_cache.empty()) return 0;
    FILE* f = std::fopen(cache_path(hash).c_str(), "rb");
    if (!f) return 0;
    std::vector<uint8_t> data;
    uint8_t buf[65536];
    for (size_t n; (n = std::fread(buf, 1, sizeof buf, f)) > 0;) data.insert(data.end(), buf, buf + n);
    std::fclose(f);
    if (data.size() <= 4) return 0;
    GLenum format;
    std::memcpy(&format, data.data(), 4);
    GLuint p = glCreateProgram();
    glProgramBinary(p, format, data.data() + 4, (GLsizei)(data.size() - 4));
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) { glDeleteProgram(p); return 0; }
    return p;
}

void save_program(GLuint p, uint64_t hash) {
    if (opt.shader_cache.empty()) return;
    static bool made = false;
    if (!made) { made = true; std::error_code ec; std::filesystem::create_directories(opt.shader_cache, ec); }
    GLint len = 0;
    glGetProgramiv(p, GL_PROGRAM_BINARY_LENGTH, &len);
    if (len <= 0) return;
    std::vector<uint8_t> data(4 + (size_t)len);
    GLenum format = 0;
    glGetProgramBinary(p, len, nullptr, &format, data.data() + 4);
    std::memcpy(data.data(), &format, 4);
    if (FILE* f = std::fopen(cache_path(hash).c_str(), "wb")) {
        std::fwrite(data.data(), 1, data.size(), f);
        std::fclose(f);
    }
}

// GL resource adapter. No change to allocation or sampling behavior.
void gl_allocate_2d(GLuint& name, const tls_graphics::TextureConfig& c) {
    glCreateTextures(GL_TEXTURE_2D, 1, &name);
    glTextureStorage2D(name, c.levels,
        c.format == tls_graphics::TextureFormat::RGBA8 ? GL_RGBA8 : GL_DEPTH_COMPONENT32F,
        c.width, c.height);
}

void ensure_tex(Tex& t, int w, int h, int levels) {
    if (t.name && t.w == w && t.h == h && t.levels == levels) return;
    if (t.name) glDeleteTextures(1, &t.name);
    gl_allocate_2d(t.name, {w,h,levels});
    t.w = w; t.h = h; t.levels = levels;
}

void APIENTRY gl_debug(GLenum, GLenum type, GLuint, GLenum severity, GLsizei, const GLchar* msg, const void*) {
    if (severity == GL_DEBUG_SEVERITY_NOTIFICATION) return;
    rt_log("gl: %s%s", type == GL_DEBUG_TYPE_ERROR ? "error: " : "", msg);
}

// ---- the EFB copy pass --------------------------------------------------------------------------
using tls_graphics::utility::FULLSCREEN_VS;

// TLS-BLOOM-PROTOTYPE-V06: only enhance the Wii's original additive glow draw.
// Default = original unmodified. This experimental path never touches the XFB.
int tls_bloom_mode() {
    static int mode=[]() {
        const char* s=std::getenv("TLS_BLOOM_MODE");
        const int selected = !s ? 0 : (std::strcmp(s,"High")==0 ? 1 : (std::strcmp(s,"Ultra")==0 ? 2 : 0));
        rt_log("video: TLS bloom probe v0.6.0b startup raw_mode=%s parsed_mode=%s intensity_env=%s",
               s ? s : "<unset>", selected==2 ? "Ultra" : selected==1 ? "High" : "Original",
               std::getenv("TLS_BLOOM_INTENSITY") ? std::getenv("TLS_BLOOM_INTENSITY") : "<unset>");
        return selected;
    }();
    return mode;
}
float tls_bloom_intensity() {
    static float amount=[]() {
        const char* s=std::getenv("TLS_BLOOM_INTENSITY");
        return s ? std::clamp((float)std::atof(s)/100.0f,0.0f,2.0f) : 1.0f;
    }();
    return amount;
}
using tls_graphics::bloom::TLS_BLOOM_BLUR_FS;

// TLS-BLOOM-OUTPUT-PROBE-V060D: opt-in solid-magenta replacement for a
// lineage-verified original bloom composite. Default graphics are unchanged.
bool tls_bloom_visual_probe() {
    static bool enabled=[]() {
        const char* p=std::getenv("TLS_BLOOM_VISUAL_PROBE");
        const bool on=p && std::strcmp(p,"1")==0;
        if (on) rt_log("video: TLS bloom OUTPUT probe requested (magenta glow texture, enhanced modes only)");
        return on;
    }();
    return enabled;
}
const char* TLS_BLOOM_VISUAL_PROBE_FS=R"(#version 450 core
layout(location=0) out vec4 o;
void main(){o=vec4(1.0,0.0,1.0,1.0);}
)";
// TLS-BLOOM-SOURCE-CAPTURE-V07: opt-in, one-time comparison of actual source
// and enhanced output. No framebuffer changes; performs two small GPU readbacks.
bool tls_bloom_capture_enabled() {
    static bool on=[]() {
        const char* s=std::getenv("TLS_BLOOM_SOURCE_CAPTURE");
        return s && std::strcmp(s,"1")==0;
    }();
    return on;
}
void tls_bloom_capture_texture(GLuint tex, const char* label, int level, int w, int h) {
    if (!tex) return;
    if (w<=0 || h<=0 || w>4096 || h>4096) {
        rt_log("video: TLS bloom capture invalid texture dimensions label=%s tex=%u size=%dx%d",label,tex,w,h);
        return;
    }
    std::vector<uint8_t> rgba((size_t)w*(size_t)h*4);
    glGetTextureImage(tex,level,GL_RGBA,GL_UNSIGNED_BYTE,(GLsizei)rgba.size(),rgba.data());
    const char* mode=tls_bloom_mode()==2?"Ultra":"High";
    const int pct=(int)std::lround(tls_bloom_intensity()*100.0f);
    std::error_code ec;
    const auto dir=std::filesystem::current_path(ec)/"tls_bloom_captures";
    if (ec) {rt_log("video: TLS bloom capture cannot resolve current folder");return;}
    std::filesystem::create_directories(dir,ec);
    if (ec) {rt_log("video: TLS bloom capture cannot create output folder: %s",ec.message().c_str());return;}
    const std::string prefix=std::string(label)+"_"+mode+"_"+std::to_string(pct);
    const auto rgbpath=dir/(prefix+"_rgb.ppm");
    const auto alphapath=dir/(prefix+"_alpha.pgm");
    uint64_t rgb_sum=0, a_sum=0, nonblack=0, bright=0, alpha_nonzero=0;
    int max_rgb=0,max_alpha=0;
    for(size_t i=0;i<rgba.size();i+=4) {
        int r=rgba[i],g=rgba[i+1],b=rgba[i+2],a=rgba[i+3];
        rgb_sum+=(uint64_t)r+g+b;a_sum+=(uint64_t)a;
        max_rgb=std::max(max_rgb,std::max(r,std::max(g,b)));
        max_alpha=std::max(max_alpha,a);
        if(r>8||g>8||b>8)++nonblack;
        if(r>200||g>200||b>200)++bright;
        if(a>8)++alpha_nonzero;
    }
    FILE* rgb=std::fopen(rgbpath.string().c_str(),"wb");
    FILE* alpha=std::fopen(alphapath.string().c_str(),"wb");
    if(rgb) {
        std::fprintf(rgb,"P6\n%d %d\n255\n",w,h);
        for(size_t i=0;i<rgba.size();i+=4) std::fwrite(rgba.data()+i,1,3,rgb);
        std::fclose(rgb);
    }
    if(alpha) {
        std::fprintf(alpha,"P5\n%d %d\n255\n",w,h);
        for(size_t i=0;i<rgba.size();i+=4) std::fwrite(rgba.data()+i+3,1,1,alpha);
        std::fclose(alpha);
    }
    const double pixels=(double)w*h;
    rt_log("video: TLS bloom capture %s tex=%u dimensions=%dx%d intensity=%d avg_rgb=%.2f avg_alpha=%.2f max_rgb=%d max_alpha=%d nonblack_pct=%.2f bright_pct=%.2f alpha_nonzero_pct=%.2f rgb_written=%d alpha_written=%d output_folder=%s",
           label,tex,w,h,pct,(double)rgb_sum/(3.0*pixels),(double)a_sum/pixels,max_rgb,max_alpha,
           100.0*(double)nonblack/pixels,100.0*(double)bright/pixels,100.0*(double)alpha_nonzero/pixels,
           rgb?1:0,alpha?1:0,dir.string().c_str());
}

GLuint tls_bloom_probe_prog=0;
uint64_t tls_bloom_probe_replacements=0;
GLuint tls_bloom_blur_prog=0;
GLuint tls_bloom_a_fbo=0,tls_bloom_a_tex=0,tls_bloom_b_fbo=0,tls_bloom_b_tex=0;
int tls_bloom_alloc_w=0,tls_bloom_alloc_h=0;
bool tls_bloom_failed=false;
uint64_t tls_bloom_matches=0;
uint32_t used_maps();  // forward declaration: implementation is further below
// TLS-BLOOM-PROBE-V060A: observational counters only. No changes to game GL state.
struct TLSBloomProbe {
    uint64_t additive_draws=0, efb_sample_draws=0, small_sample_draws=0, exact_overlap=0;
    uint64_t efb_missing=0, sample_other_size=0, candidate_logs=0;
    uint32_t last_candidate_blend=0;
    uint64_t next_report_frame=300;
    void observe(int mode) {
        if (!mode) return;
        const uint32_t blend=bp[0x41];
        const bool additive=(blend==0x003139);
        if (additive) ++additive_draws;
        const uint32_t maps=used_maps();
        bool any_efb=false, any_small=false;
        for (int m=0;m<8;++m) {
            if (!(maps>>m&1) || !(map_src[m]>>32)) continue;
            any_efb=true;
            const uint32_t addr=(uint32_t)map_src[m];
            auto it=efb_copies.find(addr);
            if (it==efb_copies.end()) { ++efb_missing;continue; }
            const Tex& t=it->second;
            if (t.name && t.w==80*S && t.h==56*S) {
                any_small=true;
                last_candidate_blend=blend;
                // Only the first few samples, to avoid flooding long gameplay logs.
                if (candidate_logs<6) {
                    rt_log("video: TLS bloom probe candidate draw=%llu frame=%llu slot=%d addr=%08X tex=%u GLsize=%dx%d native=80x56 scale=%d bp41=%06X exact=%d",
                           (unsigned long long)cnt.draws,(unsigned long long)cnt.frames,m,addr,t.name,t.w,t.h,S,blend,additive?1:0);
                    ++candidate_logs;
                }
            } else { ++sample_other_size; }
        }
        if (any_efb) ++efb_sample_draws;
        if (any_small) ++small_sample_draws;
        if (any_small && additive) ++exact_overlap;
        if (cnt.frames>=next_report_frame) {
            rt_log("video: TLS bloom probe summary frame=%llu mode=%s scale=%d expectedGL=%dx%d additive=%llu efb_draws=%llu sample80x56=%llu exact_overlap=%llu enhanced_matches=%llu missing_efb=%llu other_size_slots=%llu last_80x56_blend=%06X",
                   (unsigned long long)cnt.frames,mode==2?"Ultra":"High", S,80*S,56*S,
                   (unsigned long long)additive_draws,(unsigned long long)efb_sample_draws,
                   (unsigned long long)small_sample_draws,(unsigned long long)exact_overlap,
                   (unsigned long long)tls_bloom_matches,(unsigned long long)efb_missing,
                   (unsigned long long)sample_other_size,last_candidate_blend);
            next_report_frame=cnt.frames+300;
        }
    }
};
TLSBloomProbe tls_bloom_probe;
// TLS-BLOOM-LINEAGE-V060C: match the captured Wii effect's producer/consumer chain,
// not just any additive draw sampling a small EFB texture. No renderer-state changes.
// F9 trace frame 1796: scene 320x224 -> 80x56 extraction -> 80x56 mask
// -> two 80x56 softening copies -> additive composite (slot 0, bp41=003139).
// Addresses are intentionally not hardcoded: the game reuses copy destinations.
struct TLSBloomLineage {
    struct Copy { unsigned stage=0; uint64_t frame=0; };
    std::unordered_map<uint32_t, Copy> copies;
    unsigned pending_stage=0;
    uint64_t pending_draw=0, pending_frame=0;
    uint64_t candidates=0, accepted=0, stage_copies[4]={0,0,0,0};
    uint64_t next_report=300, rejected=0, first_accept_logs=0;

    unsigned input_stage(unsigned slot) const {
        if (!(used_maps() & (1u<<slot)) || !(map_src[slot]>>32)) return 0;
        auto it=copies.find((uint32_t)map_src[slot]);
        if (it==copies.end() || it->second.frame!=cnt.frames) return 0;
        return it->second.stage;
    }
    bool input_size(unsigned slot, int w, int h) const {
        if (!(used_maps() & (1u<<slot)) || !(map_src[slot]>>32)) return false;
        auto it=efb_copies.find((uint32_t)map_src[slot]);
        return it!=efb_copies.end() && it->second.name && it->second.w==w*S && it->second.h==h*S;
    }
    bool final_match(int slot) const {
        return tls_graphics::bloom::composite({bp[0x40],bp[0x43],bp[0x41],bp[0x00]},unsigned(slot),input_size(0,80,56),input_stage(0));
    }
    void on_draw(int mode) {
        if (!mode) return;
        // Each draw invalidates a pending copy producer, including non-effect draws.
        pending_stage=0; pending_draw=cnt.draws; pending_frame=cnt.frames;
        pending_stage=tls_graphics::bloom::producer({bp[0x40],bp[0x43],bp[0x41],bp[0x00]},input_size(0,320,224),input_size(0,80,56),input_stage(0));
    }
    void on_copy(uint32_t addr, int w, int h, int mode) {
        if (!mode) return;
        // Copies replace destination contents: invalidate stale provenance even
        // when another kind of effect reuses the same memory address.
        copies.erase(addr);
        if (w==80 && h==56 && pending_stage &&
            pending_draw==cnt.draws && pending_frame==cnt.frames) {
            copies[addr]={pending_stage,cnt.frames};
            ++stage_copies[pending_stage-1];
        }
        pending_stage=0;
    }
    void note_candidate(int slot, bool matched) {
        ++candidates;
        if (matched) {
            ++accepted;
            if (first_accept_logs++<3)
                rt_log("video: TLS bloom lineage accepted draw=%llu frame=%llu slot=%d addr=%08X stage=4",
                       (unsigned long long)cnt.draws,(unsigned long long)cnt.frames,
                       slot,(uint32_t)map_src[slot]);
        } else ++rejected;
    }
    void report(int mode) {
        if (!mode || cnt.frames<next_report) return;
        rt_log("video: TLS bloom lineage summary frame=%llu copies_stage1=%llu stage2=%llu stage3=%llu stage4=%llu candidates=%llu accepted=%llu rejected=%llu enhanced=%llu",
               (unsigned long long)cnt.frames,
               (unsigned long long)stage_copies[0],(unsigned long long)stage_copies[1],
               (unsigned long long)stage_copies[2],(unsigned long long)stage_copies[3],
               (unsigned long long)candidates,(unsigned long long)accepted,
               (unsigned long long)rejected,(unsigned long long)tls_bloom_matches);
        next_report=cnt.frames+300;
    }
};
TLSBloomLineage tls_bloom_lineage;
// TLS-BLOOM-V07C: capture the FOUR linked Wii EFB copy stages, not just
// the first non-black stage-4 source (which may be uniform ambient blue).
// Readbacks occur only under TLS_BLOOM_SOURCE_CAPTURE=1; no renderer changes.
struct TLSBloomStageSurvey {
    struct Snapshot {
        std::vector<uint8_t> pixels;
        unsigned long long frame=0;
        int w=0,h=0, lo=255,hi=0, spatial=0;
        unsigned long long bright=0;
    };
    Snapshot stages[4];
    unsigned observed=0, saved=0;
    int best_score=-1;
    bool finished=false;
    void write_image(const std::filesystem::path& dir, unsigned st, const Snapshot& a) {
        if (a.pixels.empty()) return;
        const auto name="stage"+std::to_string(st)+"_best_frame"+std::to_string(a.frame);
        const auto path=dir/(name+".ppm");
        if (FILE* fp=std::fopen(path.string().c_str(),"wb")) {
            std::fprintf(fp,"P6\n%d %d\n255\n",a.w,a.h);
            for(size_t i=0;i<a.pixels.size();i+=4)
                std::fwrite(a.pixels.data()+i,1,3,fp);
            std::fclose(fp);
        }
        const auto alpha=dir/(name+"_alpha.pgm");
        if (FILE* fp=std::fopen(alpha.string().c_str(),"wb")) {
            std::fprintf(fp,"P5\n%d %d\n255\n",a.w,a.h);
            for(size_t i=3;i<a.pixels.size();i+=4)
                std::fwrite(a.pixels.data()+i,1,1,fp);
            std::fclose(fp);
        }
    }
    void after_copy(unsigned st, GLuint tex, int w, int h) {
        if (!tls_bloom_capture_enabled() || !tls_bloom_mode() || st<1 || st>4 ||
            !tex || w<=0 || h<=0 || w>4096 || h>4096 || observed>=180) return;
        Snapshot snap;
        snap.frame=cnt.frames; snap.w=w; snap.h=h;
        snap.pixels.resize((size_t)w*h*4);
        glGetTextureImage(tex,0,GL_RGBA,GL_UNSIGNED_BYTE,(GLsizei)snap.pixels.size(),snap.pixels.data());
        // Contrast and edge variation discriminate an actual light mask from a
        // perfectly flat tint, even when every pixel is nonzero.
        for(int y=0;y<h;y++) for(int x=0;x<w;x++) {
            const size_t pos=((size_t)y*w+x)*4;
            const int r=snap.pixels[pos],g=snap.pixels[pos+1],b=snap.pixels[pos+2];
            const int lum=(r+g+b)/3;
            snap.lo=std::min(snap.lo,lum);snap.hi=std::max(snap.hi,lum);
            if(lum>=48)++snap.bright;
            if(x>0) {
                const size_t prev=pos-4;
                const int last=((int)snap.pixels[prev]+snap.pixels[prev+1]+snap.pixels[prev+2])/3;
                if(std::abs(lum-last)>=5) ++snap.spatial;
            }
        }
        stages[st-1]=std::move(snap);
        if(st!=4) return;
        ++observed;
        bool complete=true;
        for(const auto& a:stages) if(a.pixels.empty() || a.frame!=cnt.frames) complete=false;
        if(!complete) {
            if(observed<=3) rt_log("video: TLS bloom stages v0.7c incomplete frame=%llu sampled=%u",(unsigned long long)cnt.frames,observed);
            return;
        }
        int score=0;
        for(int i=1;i<4;++i) {
            const auto& a=stages[i];
            score=std::max(score,(a.hi-a.lo)*10 + std::min(a.spatial,500));
        }
        if(observed<=3 || observed%20==0 || score>best_score) {
            rt_log("video: TLS bloom stages v0.7c frame=%llu sample=%u score=%d s1=%d..%d edges=%d s2=%d..%d edges=%d s3=%d..%d edges=%d s4=%d..%d edges=%d",
                (unsigned long long)cnt.frames,observed,score,
                stages[0].lo,stages[0].hi,stages[0].spatial,
                stages[1].lo,stages[1].hi,stages[1].spatial,
                stages[2].lo,stages[2].hi,stages[2].spatial,
                stages[3].lo,stages[3].hi,stages[3].spatial);
        }
        if(score>best_score) {
            best_score=score;
            std::error_code ec;
            const auto dir=std::filesystem::current_path(ec)/"tls_bloom_stages";
            if(!ec) std::filesystem::create_directories(dir,ec);
            if(!ec) {
                // Fixed filenames: at most eight outputs, not hundreds of captures.
                for(unsigned j=0;j<4;++j) {
                    const auto& a=stages[j];
                    const auto rgb=dir/("stage"+std::to_string(j+1)+"_rgb.ppm");
                    if(FILE* fp=std::fopen(rgb.string().c_str(),"wb")) {
                        std::fprintf(fp,"P6\n%d %d\n255\n",a.w,a.h);
                        for(size_t i=0;i<a.pixels.size();i+=4) std::fwrite(a.pixels.data()+i,1,3,fp);
                        std::fclose(fp);
                    }
                    const auto alpha=dir/("stage"+std::to_string(j+1)+"_alpha.pgm");
                    if(FILE* fp=std::fopen(alpha.string().c_str(),"wb")) {
                        std::fprintf(fp,"P5\n%d %d\n255\n",a.w,a.h);
                        for(size_t i=3;i<a.pixels.size();i+=4) std::fwrite(a.pixels.data()+i,1,1,fp);
                        std::fclose(fp);
                    }
                }
                ++saved;
                rt_log("video: TLS bloom stages v0.7c SAVED best_score=%d frame=%llu dir=%s",
                    best_score,(unsigned long long)cnt.frames,dir.string().c_str());
            } else rt_log("video: TLS bloom stages v0.7c cannot write: %s",ec.message().c_str());
        }
        if(observed==180 && !finished) {
            finished=true;
            rt_log("video: TLS bloom stages v0.7c DONE samples=%u best_score=%d saves=%u",observed,best_score,saved);
        }
    }
};
TLSBloomStageSurvey tls_bloom_stage_survey;
GLuint tls_bloom_prepare(GLuint source,int mode) {
    if (!mode || tls_bloom_failed) return 0;
    if (!tls_bloom_blur_prog) {
        tls_bloom_blur_prog=link(FULLSCREEN_VS,TLS_BLOOM_BLUR_FS);
        if (!tls_bloom_blur_prog) { tls_bloom_failed=true;rt_log("video: TLS bloom shader unavailable; Wii Original fallback");return 0; }
    }
    const auto bloom_settings=tls_graphics::bloom::settings(mode);
    int w=bloom_settings.width,h=bloom_settings.height;
    if (!tls_bloom_a_tex || w!=tls_bloom_alloc_w || h!=tls_bloom_alloc_h) {
        if (!tls_postprocess_target(tls_bloom_a_fbo,tls_bloom_a_tex,w,h,"bloom-high-A") ||
            !tls_postprocess_target(tls_bloom_b_fbo,tls_bloom_b_tex,w,h,"bloom-high-B")) {
            tls_bloom_failed=true;
            rt_log("video: TLS bloom framebuffer unavailable; Wii Original fallback");
            return 0;
        }
        tls_bloom_alloc_w=w;tls_bloom_alloc_h=h;
    }
    // These are private effect render targets. The draw() routine establishes
    // all game state immediately after this function returns.
    glDisable(GL_DEPTH_TEST);glDisable(GL_STENCIL_TEST);glDisable(GL_BLEND);
    glDisable(GL_COLOR_LOGIC_OP);glDisable(GL_CULL_FACE);glDisable(GL_SCISSOR_TEST);
    glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE);
    glBindVertexArray(empty_vao);
    glUseProgram(tls_bloom_blur_prog);
    int radius=bloom_settings.radius;
    glProgramUniform1i(tls_bloom_blur_prog,1,radius);
    glProgramUniform2i(tls_bloom_blur_prog,3,w,h);
    glViewport(0,0,w,h);
    glBindFramebuffer(GL_FRAMEBUFFER,tls_bloom_a_fbo);
    glBindTextureUnit(0,source);glBindSampler(0,0);
    glProgramUniform2i(tls_bloom_blur_prog,0,1,0);
    glProgramUniform1f(tls_bloom_blur_prog,2,1.0f);
    glDrawArrays(GL_TRIANGLES,0,3);
    glBindFramebuffer(GL_FRAMEBUFFER,tls_bloom_b_fbo);
    const bool visual_probe=tls_bloom_visual_probe();
    if (visual_probe && !tls_bloom_probe_prog) {
        tls_bloom_probe_prog=link(FULLSCREEN_VS,TLS_BLOOM_VISUAL_PROBE_FS);
        rt_log("video: TLS bloom OUTPUT probe shader=%u",tls_bloom_probe_prog);
    }
    if (visual_probe && tls_bloom_probe_prog) {
        // Reuse the exact enhanced texture and lineage-verified composite path.
        // If this appears as magenta on screen, the final override reaches GX.
        glUseProgram(tls_bloom_probe_prog);
        glDrawArrays(GL_TRIANGLES,0,3);
        if (++tls_bloom_probe_replacements==1)
            rt_log("video: TLS bloom OUTPUT probe injected solid magenta into enhanced texture");
    } else {
        glBindTextureUnit(0,tls_bloom_a_tex);
        glProgramUniform2i(tls_bloom_blur_prog,0,0,1);
        glProgramUniform1f(tls_bloom_blur_prog,2,tls_bloom_intensity());
        glDrawArrays(GL_TRIANGLES,0,3);
    }
    // TLS-BLOOM-CAPTURE-V07B: survey lineage-verified bloom draws across frames.
    // Earlier one-shot captures sampled a black draw in both tests. Read back
    // occasionally until a source with meaningful RGB is encountered; never
    // change the texture that is returned to the game.
    if (false && tls_bloom_capture_enabled() && !visual_probe) {
        static uint64_t last_sample_frame=~uint64_t(0);
        static unsigned samples=0;
        static unsigned nonblack_samples=0;
        static bool captured=false;
        static bool finished_log=false;
        constexpr unsigned max_samples=120;
        // 30 rendered frames between samples: bounded overhead during a test.
        if (!captured && samples<max_samples &&
            (last_sample_frame==~uint64_t(0) || cnt.frames>=last_sample_frame+30)) {
            last_sample_frame=cnt.frames;
            ++samples;
            // The lineage-verified stage-4 glow copy is exactly 80x56 Wii
            // pixels, scaled by the renderer's internal EFB scale S.
            // Avoid glGetTextureLevelParameteriv: this runtime does not
            // declare/load that OpenGL entry point in wiikit/gl.h.
            const GLint actual_w=80*S, actual_h=56*S;
            if (actual_w>0 && actual_h>0 && actual_w<=4096 && actual_h<=4096) {
                std::vector<uint8_t> pixels((size_t)actual_w*(size_t)actual_h*4);
                glGetTextureImage(source,0,GL_RGBA,GL_UNSIGNED_BYTE,
                                  (GLsizei)pixels.size(),pixels.data());
                size_t nonzero=0, visible=0;
                int peak=0;
                uint64_t sum=0;
                for (size_t i=0;i<pixels.size();i+=4) {
                    const int r=pixels[i],g=pixels[i+1],b=pixels[i+2];
                    const int maxc=std::max(r,std::max(g,b));
                    peak=std::max(peak,maxc);
                    sum+=(unsigned)r+(unsigned)g+(unsigned)b;
                    if (maxc>0)++nonzero;
                    if (maxc>8)++visible;
                }
                const double px=(double)actual_w*actual_h;
                if (samples==1 || samples%10==0 || visible>32)
                    rt_log("video: TLS bloom survey v0.7b attempt=%u frame=%llu src=%u dimensions=%dx%d rgb_nonzero=%llu rgb_visible=%llu peak=%d avg_rgb=%.3f",
                           samples,(unsigned long long)cnt.frames,source,actual_w,actual_h,
                           (unsigned long long)nonzero,(unsigned long long)visible,peak,(double)sum/(px*3.0));
                if (visible>32) {
                    ++nonblack_samples;
                    captured=true;
                    rt_log("video: TLS bloom survey v0.7b FOUND visible source frame=%llu attempt=%u; capturing source+enhanced",
                           (unsigned long long)cnt.frames,samples);
                    tls_bloom_capture_texture(source,"original",0,actual_w,actual_h);
                    tls_bloom_capture_texture(tls_bloom_b_tex,"enhanced",0,w,h);
                }
            } else {
                rt_log("video: TLS bloom survey v0.7b invalid source dimensions tex=%u %dx%d",
                       source,(int)actual_w,(int)actual_h);
            }
        }
        if (!finished_log && samples==max_samples && !captured) {
            finished_log=true;
            rt_log("video: TLS bloom survey v0.7b NO VISIBLE RGB SOURCE in %u samples; no image files saved. Check if source is alpha-only, uses another texture, or bloom provenance points to an empty draw.",samples);
        }
    }
    glBindVertexArray(vao);
    if (++tls_bloom_matches==1)rt_log("video: TLS enhanced original glow mode=%s target=%dx%d gain=%.2f",mode==2?"Ultra":"High",w,h,tls_bloom_intensity());
    return tls_bloom_b_tex;
}

// TLS-CAS-V0.2: AMD FidelityFX CAS sharpen-only kernel, GLSL 4.50 port.
// Based on AMD GPUOpen FidelityFX-CAS ffx_cas.h (MIT); see README.
// CAS input is display-referred RGBA8: square/sqrt approximates gamma 2.0 conversion.
using tls_graphics::utility::TLS_CAS_FS;

// what a copy to each texture copy format (Dolphin's EFBCopyFormat numbering)
// reads back as when the game samples it
const char* COPY_FS = R"(#version 450 core
layout(binding = 0) uniform sampler2D efb_color;
layout(binding = 1) uniform sampler2D efb_depth;
uniform ivec4 u_rect;   // source x, y (EFB pixels at scale), half size, -
uniform ivec4 u_mode;   // format, from depth, intensity, EFB has alpha
out vec4 o;
vec4 src(ivec2 p) {
    if (u_mode.y != 0) {
        uint z = uint(clamp(texelFetch(efb_depth, p, 0).r, 0.0, 1.0) * 16777215.0);
        return vec4(float(z >> 16), float((z >> 8) & 255u), float(z & 255u), 255.0) / 255.0;
    }
    vec4 c = texelFetch(efb_color, p, 0);
    if (u_mode.w == 0) c.a = 1.0;
    return c;
}
float q(float v, float n) { return floor(v * n + 0.5) / n; }
void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    vec4 c;
    if (u_rect.z != 0) {
        ivec2 s = u_rect.xy + p * 2;
        c = (src(s) + src(s + ivec2(1, 0)) + src(s + ivec2(0, 1)) + src(s + ivec2(1, 1))) * 0.25;
    } else {
        c = src(u_rect.xy + p);
    }
    float i = (u_mode.z != 0 && u_mode.y == 0) ? clamp(0.257 * c.r + 0.504 * c.g + 0.098 * c.b + 16.0 / 255.0, 0.0, 1.0) : c.r;
    switch (u_mode.x) {
    case 0: o = vec4(q(i, 15.0)); break;                                  // R4 / Z4
    case 1: case 8: o = vec4(i); break;                                   // R8 / Z8
    case 2: o = vec4(vec3(q(i, 15.0)), q(c.a, 15.0)); break;              // RA4
    case 3: o = u_mode.y != 0 ? vec4(c.ggg, c.r) : vec4(vec3(i), c.a); break;   // RA8 / Z16
    case 4: o = vec4(q(c.r, 31.0), q(c.g, 63.0), q(c.b, 31.0), 1.0); break;
    case 5: o = c.a >= 0.875 ? vec4(q(c.r, 31.0), q(c.g, 31.0), q(c.b, 31.0), 1.0)
                             : vec4(q(c.r, 15.0), q(c.g, 15.0), q(c.b, 15.0), q(c.a, 7.0)); break;
    case 7: o = vec4(c.a); break;                                         // A8
    case 9: o = vec4(c.g); break;                                         // G8 / Z8M
    case 10: o = vec4(c.b); break;                                        // B8 / Z8L
    // RG8 and GB8 are two channels in an IA8-shaped texture: the second
    // channel first in memory, so it is the alpha (read as IA8: RG8 is
    // I = R, A = G; GB8 is I = G, A = B). A colour-grading pass reads G as
    // the intensity and B as the alpha of a GB8 copy, as Dolphin encodes it.
    case 11: o = vec4(c.rrr, c.g); break;                                 // RG8
    case 12: o = u_mode.y != 0 ? vec4(c.bbb, c.g) : vec4(c.ggg, c.b); break;   // Z16L / GB8
    default: o = c; break;                                                // RGBA8 / Z24X8
    }
}
)";


// Presentation-stage FXAA: reads a complete window-resolution color image.
// Does not touch guest Wii texture formats, depth, EFB or framebuffer copies.
using tls_graphics::utility::TLS_FXAA_FS;

bool tls_fxaa_begin(int w, int h) {
    if (!tls_fxaa_requested() || tls_fxaa_failed || w <= 0 || h <= 0) return false;
    if (!tls_fxaa_program) {
        tls_fxaa_program = link(FULLSCREEN_VS, TLS_FXAA_FS);
        if (!tls_fxaa_program) {
            rt_log("video: TLS FXAA shader failed; falling back to original presentation");
            tls_fxaa_failed = true;
            return false;
        }
        rt_log("video: TLS FXAA enabled (presentation-only)");
    }
    if (!tls_fxaa_fbo) glCreateFramebuffers(1, &tls_fxaa_fbo);
    if (!tls_fxaa_tex || tls_fxaa_w != w || tls_fxaa_h != h) {
        if (tls_fxaa_tex) glDeleteTextures(1, &tls_fxaa_tex);
        tls_fxaa_tex = 0;
        glCreateTextures(GL_TEXTURE_2D, 1, &tls_fxaa_tex);
        glTextureStorage2D(tls_fxaa_tex, 1, GL_RGBA8, w, h);
        glTextureParameteri(tls_fxaa_tex, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTextureParameteri(tls_fxaa_tex, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTextureParameteri(tls_fxaa_tex, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTextureParameteri(tls_fxaa_tex, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glNamedFramebufferTexture(tls_fxaa_fbo, GL_COLOR_ATTACHMENT0, tls_fxaa_tex, 0);
        if (glCheckNamedFramebufferStatus(tls_fxaa_fbo, GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            rt_log("video: TLS FXAA framebuffer incomplete; falling back to original presentation");
            tls_fxaa_failed = true;
            return false;
        }
        tls_fxaa_w = w;
        tls_fxaa_h = h;
    }
    return true;
}

void tls_fxaa_finish(int w, int h) {
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, w, h);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_COLOR_LOGIC_OP);
    glDisable(GL_CULL_FACE);
    glDisable(GL_SCISSOR_TEST);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glUseProgram(tls_fxaa_program);
    glBindTextureUnit(0, tls_fxaa_tex);
    glBindSampler(0, 0);
    glBindVertexArray(empty_vao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    // TLS FXAA VAO HOTFIX v0.3.1: the normal GX draw() path assumes `vao`
    // remains bound; restoring it avoids subsequent drawing with empty_vao.
    glBindVertexArray(vao);
}


// CAS is activated only when the existing experimental offscreen path is active.
// If initialization fails, draw the unprocessed staging texture to preserve output.
void tls_cas_finish(int w, int h, GLuint source_tex = 0, GLuint source_fbo = 0) {
    if (!tls_cas_program && !tls_cas_failed) {
        tls_cas_program = link(FULLSCREEN_VS, TLS_CAS_FS);
        if (!tls_cas_program) {
            tls_cas_failed = true;
            rt_log("video: TLS CAS shader failed; using passthrough fallback");
        } else {
            tls_cas_strength_loc = glGetUniformLocation(tls_cas_program, "u_strength");
            rt_log("video: TLS CAS enabled (AMD FidelityFX CAS sharpen-only kernel)");
        }
    }
    if (!tls_cas_program) {
        glBlitNamedFramebuffer(source_fbo ? source_fbo : tls_postprocess_test_fbo, 0,
                               0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        return;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, w, h);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_COLOR_LOGIC_OP);
    glDisable(GL_CULL_FACE);
    glDisable(GL_SCISSOR_TEST);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glUseProgram(tls_cas_program);
    glProgramUniform1i(tls_cas_program, tls_cas_strength_loc, tls_cas_strength());
    glBindTextureUnit(0, source_tex ? source_tex : tls_postprocess_test_tex);
    glBindSampler(0, 0);
    glBindVertexArray(empty_vao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindVertexArray(vao);
}


// TLS-FSR1-v0.3 — GLSL 4.50 port of AMD's 12-tap EASU edge-directed kernel
// and five-tap RCAS. Original algorithm: Copyright (c) 2021 AMD, MIT license.
// https://github.com/GPUOpen-Effects/FidelityFX-FSR/blob/master/ffx-fsr/ffx_fsr1.h
using tls_graphics::utility::TLS_FSR_EASU_FS;
using tls_graphics::utility::TLS_FSR_RCAS_FS;

// FSR is independent of Wii EFB internal resolution. It applies only to the
// XFB presentation image. Quality ratios control the intermediate buffer,
// NOT the scale chosen in the launcher's Display settings.
int tls_fsr_quality() {
    static const int mode=[] {
        const char* s=std::getenv("TLS_FSR1_MODE");
        if(!s)return 0;
        if(std::strcmp(s,"Ultra Quality")==0)return 1;
        if(std::strcmp(s,"Quality")==0)return 2;
        if(std::strcmp(s,"Balanced")==0)return 3;
        if(std::strcmp(s,"Performance")==0)return 4;
        return 0;
    }();
    return mode;
}
float tls_fsr_ratio() {
    static const float ratios[]={1.0f,1.3f,1.5f,1.7f,2.0f};
    return ratios[tls_fsr_quality()];
}
int tls_fsr_rcas_strength() {
    static const int amount=[] {
        const char* s=std::getenv("TLS_FSR1_SHARPNESS");
        return s?std::clamp(std::atoi(s),0,100):30;
    }();
    return amount;
}
GLuint tls_fsr_easu_tex=0,tls_fsr_easu_fbo=0,tls_fsr_rcas_tex=0,tls_fsr_rcas_fbo=0;
GLuint tls_fsr_easu_prog=0,tls_fsr_rcas_prog=0;
int tls_fsr_w=0,tls_fsr_h=0;
bool tls_fsr_failed=false;
void tls_fsr_draw(GLuint prog,GLuint src,GLuint target,int w,int h) {
    glBindFramebuffer(GL_FRAMEBUFFER,target);
    glViewport(0,0,w,h);
    glDisable(GL_DEPTH_TEST);glDisable(GL_STENCIL_TEST);glDisable(GL_BLEND);
    glDisable(GL_COLOR_LOGIC_OP);glDisable(GL_CULL_FACE);glDisable(GL_SCISSOR_TEST);
    glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE);
    glUseProgram(prog);glBindTextureUnit(0,src);glBindSampler(0,0);
    glBindVertexArray(empty_vao);glDrawArrays(GL_TRIANGLES,0,3);glBindVertexArray(vao);
}
void tls_fsr_finish(int ww,int wh,bool cas) {
    if (!tls_fsr_failed && (!tls_fsr_easu_prog || !tls_fsr_rcas_prog)) {
        tls_fsr_easu_prog=link(FULLSCREEN_VS,TLS_FSR_EASU_FS);
        tls_fsr_rcas_prog=link(FULLSCREEN_VS,TLS_FSR_RCAS_FS);
        if (!tls_fsr_easu_prog || !tls_fsr_rcas_prog) {
            tls_fsr_failed=true;rt_log("video: TLS FSR1 shader failure; scaled blit fallback");
        }
    }
    if (!tls_fsr_failed && (tls_fsr_w!=ww || tls_fsr_h!=wh || !tls_fsr_easu_tex)) {
        const bool easu_ok = tls_postprocess_target(tls_fsr_easu_fbo, tls_fsr_easu_tex,
                                                    ww, wh, "FSR EASU");
        const bool rcas_ok = easu_ok && tls_postprocess_target(tls_fsr_rcas_fbo, tls_fsr_rcas_tex,
                                                               ww, wh, "FSR RCAS");
        if (!easu_ok || !rcas_ok) {
            tls_fsr_failed = true;
            rt_log("video: TLS FSR1 framebuffer failure; scaled blit fallback");
        } else {
            tls_fsr_w=ww;tls_fsr_h=wh;
            rt_log("video: TLS FSR1 buffers %dx%d -> %dx%d (preset %d; Wii EFB unchanged)",
                   tls_postprocess_test_w, tls_postprocess_test_h, ww, wh, tls_fsr_quality());
        }
    }
    if(tls_fsr_failed){
        glBlitNamedFramebuffer(tls_postprocess_test_fbo,0,0,0,tls_postprocess_test_w,tls_postprocess_test_h,
                               0,0,ww,wh,GL_COLOR_BUFFER_BIT,GL_LINEAR);
        glBindFramebuffer(GL_FRAMEBUFFER,0);return;
    }
    glProgramUniform2i(tls_fsr_easu_prog,0,tls_postprocess_test_w,tls_postprocess_test_h);
    glProgramUniform2i(tls_fsr_easu_prog,1,ww,wh);
    tls_fsr_draw(tls_fsr_easu_prog,tls_postprocess_test_tex,tls_fsr_easu_fbo,ww,wh);
    float sharp=std::exp2(-2.0f*(1.0f-tls_fsr_rcas_strength()/100.0f));
    glProgramUniform1f(tls_fsr_rcas_prog,0,sharp);
    tls_fsr_draw(tls_fsr_rcas_prog,tls_fsr_easu_tex,cas?tls_fsr_rcas_fbo:0,ww,wh);
    if(cas)tls_cas_finish(ww,wh,tls_fsr_rcas_tex,tls_fsr_rcas_fbo);
}

// TLS SMAA PHASE 3 v0.4: official SMAA 1x High
// Final presentation only; no changes to EFB, guest textures or 30fps timing.
// OFF by default, opt in with TLS_SMAA=1. FXAA remains a separate mode.
struct TLS_SMAA_State {
    GLuint input_fbo = 0, input_tex = 0;
    GLuint edge_fbo = 0, edge_tex = 0;
    GLuint weight_fbo = 0, weight_tex = 0;
    GLuint area_tex = 0, search_tex = 0;
    GLuint progs[3] = {0, 0, 0};
    int w = 0, h = 0;
    bool failed = false;
};
TLS_SMAA_State tls_smaa;

bool tls_smaa_requested() {
    static const bool enabled = [] {
        const char* v = std::getenv("TLS_SMAA");
        return v && std::strcmp(v, "1") == 0;
    }();
    return enabled;
}

// The existing three-pass SMAA kernels are shared with native Vulkan.
using tls_graphics::utility::tls_smaa_source;
using tls_graphics::utility::TLS_SMAA_EDGE_WRAP;
using tls_graphics::utility::TLS_SMAA_WEIGHT_WRAP;
using tls_graphics::utility::TLS_SMAA_BLEND_WRAP;

void tls_smaa_texture(GLuint& name, GLenum format, int w, int h) {
    if (name) glDeleteTextures(1, &name);
    name = 0;
    glCreateTextures(GL_TEXTURE_2D, 1, &name);
    glTextureStorage2D(name, 1, format, w, h);
    glTextureParameteri(name, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTextureParameteri(name, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTextureParameteri(name, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTextureParameteri(name, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}

bool tls_smaa_begin(int w, int h) {
    if (!tls_smaa_requested() || tls_smaa.failed || w <= 0 || h <= 0) return false;
    TLS_SMAA_State& s = tls_smaa;
    if (!s.progs[0]) {
        const char* wrappers[3] = {TLS_SMAA_EDGE_WRAP, TLS_SMAA_WEIGHT_WRAP, TLS_SMAA_BLEND_WRAP};
        for (int i = 0; i < 3; ++i) {
            std::string fs = tls_smaa_source(wrappers[i]);
            s.progs[i] = link(FULLSCREEN_VS, fs.c_str());
            if (!s.progs[i]) {
                rt_log("video: TLS SMAA shader stage %d failed; falling back to unfiltered presentation", i + 1);
                s.failed = true;
                return false;
            }
        }
        glCreateTextures(GL_TEXTURE_2D, 1, &s.area_tex);
        glTextureStorage2D(s.area_tex, 1, GL_RG8, AREATEX_WIDTH, AREATEX_HEIGHT);
        glTextureSubImage2D(s.area_tex, 0, 0, 0, AREATEX_WIDTH, AREATEX_HEIGHT,
            GL_RG, GL_UNSIGNED_BYTE, tls_smaa_vendor::areaTexBytes);
        glTextureParameteri(s.area_tex, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTextureParameteri(s.area_tex, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTextureParameteri(s.area_tex, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTextureParameteri(s.area_tex, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

        glCreateTextures(GL_TEXTURE_2D, 1, &s.search_tex);
        glTextureStorage2D(s.search_tex, 1, GL_R8, SEARCHTEX_WIDTH, SEARCHTEX_HEIGHT);
        glTextureSubImage2D(s.search_tex, 0, 0, 0, SEARCHTEX_WIDTH, SEARCHTEX_HEIGHT,
            GL_RED, GL_UNSIGNED_BYTE, tls_smaa_vendor::searchTexBytes);
        glTextureParameteri(s.search_tex, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTextureParameteri(s.search_tex, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTextureParameteri(s.search_tex, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTextureParameteri(s.search_tex, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        rt_log("video: TLS SMAA 1x High initialized (official three-pass reference)");
    }
    if (!s.input_fbo) glCreateFramebuffers(1, &s.input_fbo);
    if (!s.edge_fbo) glCreateFramebuffers(1, &s.edge_fbo);
    if (!s.weight_fbo) glCreateFramebuffers(1, &s.weight_fbo);
    if (s.w != w || s.h != h || !s.input_tex) {
        tls_smaa_texture(s.input_tex, GL_RGBA8, w, h);
        tls_smaa_texture(s.edge_tex, GL_RGBA8, w, h);
        tls_smaa_texture(s.weight_tex, GL_RGBA8, w, h);
        glNamedFramebufferTexture(s.input_fbo, GL_COLOR_ATTACHMENT0, s.input_tex, 0);
        glNamedFramebufferTexture(s.edge_fbo, GL_COLOR_ATTACHMENT0, s.edge_tex, 0);
        glNamedFramebufferTexture(s.weight_fbo, GL_COLOR_ATTACHMENT0, s.weight_tex, 0);
        for (GLuint fbo : {s.input_fbo, s.edge_fbo, s.weight_fbo}) {
            if (glCheckNamedFramebufferStatus(fbo, GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
                rt_log("video: TLS SMAA framebuffer incomplete; falling back to unfiltered presentation");
                s.failed = true;
                return false;
            }
        }
        s.w = w;
        s.h = h;
    }
    return true;
}

void tls_smaa_finish(int w, int h) {
    TLS_SMAA_State& s = tls_smaa;
    // The game image was already blitted to input_fbo at window resolution.
    // Fullscreen pass state is isolated from Wii EFB/draw operations.
    glViewport(0, 0, w, h);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_COLOR_LOGIC_OP);
    glDisable(GL_CULL_FACE);
    glDisable(GL_SCISSOR_TEST);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glBindVertexArray(empty_vao);
    // Pass 1: color edge detection. Cleared since the reference shader can discard.
    glBindFramebuffer(GL_FRAMEBUFFER, s.edge_fbo);
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT);
    glUseProgram(s.progs[0]);
    glBindTextureUnit(0, s.input_tex);
    glBindSampler(0, 0);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    // Pass 2: area/search LUT blending weights.
    glBindFramebuffer(GL_FRAMEBUFFER, s.weight_fbo);
    glClear(GL_COLOR_BUFFER_BIT);
    glUseProgram(s.progs[1]);
    glBindTextureUnit(0, s.edge_tex);
    glBindTextureUnit(1, s.area_tex);
    glBindTextureUnit(2, s.search_tex);
    for (int i = 0; i < 3; ++i) glBindSampler(i, 0);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    // Pass 3: blend the original image using the calculated weights.
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, w, h);
    glUseProgram(s.progs[2]);
    glBindTextureUnit(0, s.input_tex);
    glBindTextureUnit(1, s.weight_tex);
    glBindSampler(0, 0);
    glBindSampler(1, 0);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    // Preserve the VAO the GX path expects. This was the FXAA v0.3 regression.
    glBindVertexArray(vao);
    glUseProgram(0);
}

// TLS v0.5: bounded, opt-in EFB effects trace. No GL readbacks or render-state changes.
// Set TLS_DEPTH_TRACE=1; optional TLS_DEPTH_TRACE_FILE=full path.
// Output records copy destinations, depth-copy flag, texture reuse and clears.
struct TlsDepthTrace {
    FILE* file = nullptr;
    uint32_t events = 0;
    static constexpr uint32_t LIMIT = 20000;
    TlsDepthTrace() {
        const char* enabled = std::getenv("TLS_DEPTH_TRACE");
        if (!enabled || std::strcmp(enabled, "1") != 0) return;
        const char* path = std::getenv("TLS_DEPTH_TRACE_FILE");
        if (!path || !*path) path = "tls_depth_trace.csv";
        file = std::fopen(path, "w");
        if (file) {
            std::fputs("event,frame,draw,address,slot,depth,fmt,x,y,w,h,extra\n", file);
            std::fflush(file);
            rt_log("video: TLS depth/effects trace enabled: %s (max %u events)", path, LIMIT);
        } else rt_log("video: TLS depth/effects trace could not open %s", path);
    }
    ~TlsDepthTrace() { if (file) std::fclose(file); }
    void record(const char* kind, uint32_t addr, int slot, int depth, int fmt,
                int x, int y, int w, int h, uint32_t extra) {
        if (!file || events >= LIMIT) return;
        std::fprintf(file, "%s,%llu,%llu,0x%08X,%d,%d,%d,%d,%d,%d,%d,0x%06X\n",
                     kind, (unsigned long long)cnt.frames, (unsigned long long)cnt.draws,
                     addr, slot, depth, fmt, x, y, w, h, extra);
        ++events;
        if (events % 100 == 0 || events == LIMIT) std::fflush(file);
        if (events == LIMIT) rt_log("video: TLS depth trace reached %u-event cap", LIMIT);
    }
};
TlsDepthTrace& tls_depth_trace() { static TlsDepthTrace t; return t; }

uint32_t used_maps();  // used by the optional F9 effect-link trace

// TLS v0.5.2: F9 captures complete frame metadata plus every EFB copy source/destination.
// Avoids saving every ordinary draw so late-frame blur/bloom candidates are retained.
// OpenGL readbacks occur on the renderer thread and deliberately stall it for diagnostics.
// TLS-FULL-GX-TRACE-V1: complete, one-presentation-interval GX command audit.
// Armed by the existing F9 capture; disabled unless TLS_FULL_DRAW_TRACE=1.
// Deliberately records EVERY VC_DRAW (including skipped draws) and EVERY original
// piece coalesced by gx.cpp. No rendering overrides, GPU readbacks or frame caps.
// Source provenance is a renderer-record chunk/offset, NOT a Wii PPC caller PC.
struct TlsFullGXTrace {
    bool active=false;
    FILE *draws=nullptr, *pieces=nullptr, *textures=nullptr, *events=nullptr;
    uint64_t event_id=0, draw_id=0, piece_count=0, texture_count=0, copy_count=0;
    uint64_t first_frame=0, last_frame=0, first_global_draw=0;
    uint64_t chunk_id=0, chunk_offset=0;
    std::string folder;
    struct CopyOrigin { uint64_t copy, event, draw; int w, h; };
    std::unordered_map<uint32_t,CopyOrigin> copies;

    // TLS-GX-MATRIX-V1: opt-in trace for the existing F9 full GX frame recorder.
    // Every record saves the complete live XF/BP state and decoded GX vertices,
    // including the per-vertex position/texture matrix indices. NO GL changes.
    FILE *matrix_bin=nullptr, *matrix_index=nullptr;
    bool matrix_enabled=false, matrix_error=false, matrix_capped=false;
    uint64_t matrix_bytes=0, matrix_records=0, matrix_source_draws=0;
    uint64_t matrix_receiver_draws=0, matrix_copy_records=0;
    static constexpr uint64_t MATRIX_CAP=128ull*1024*1024;
    static constexpr uint32_t MATRIX_HEADER_BYTES=100;
    static constexpr uint32_t MATRIX_XF_WORDS=0x1058;
    static constexpr uint32_t MATRIX_BP_WORDS=0x100;

    void matrix_write(uint32_t kind, uint64_t shader_hash, uint32_t prim,
                      uint32_t flags, const uint8_t *data, uint32_t npieces,
                      uint32_t vertices, uint32_t copy_word=0, uint32_t dest=0) {
        if(!matrix_enabled || matrix_error)return;
        const uint64_t bytes=(uint64_t)MATRIX_HEADER_BYTES
            + 4ull*MATRIX_XF_WORDS + 4ull*MATRIX_BP_WORDS
            + 4ull*npieces + (uint64_t)sizeof(GVtx)*vertices;
        if(bytes>MATRIX_CAP || matrix_bytes>MATRIX_CAP-bytes) {
            matrix_error=matrix_capped=true;
            rt_log("TLS_GX_MATRIX_V1 INCOMPLETE cap=%llu MiB",(unsigned long long)(MATRIX_CAP/1048576));
            return;
        }
        const long offset=std::ftell(matrix_bin);
        if(offset<0) {matrix_error=true;return;}
        bool ok=true;
        auto put=[&](const void* v,size_t sz) {
            if(ok && std::fwrite(v,1,sz,matrix_bin)!=sz)ok=false;
        };
        const char magic[4]={'T','G','M','1'};
        const uint64_t frame=(uint64_t)cnt.frames, global_draw=(uint64_t)cnt.draws;
        const uint32_t serial=(uint32_t)copy_count;
        put(magic,4);
        put(&kind,4);
        put(&draw_id,8);put(&event_id,8);put(&frame,8);put(&global_draw,8);
        put(&shader_hash,8);
        put(&serial,4);put(&dest,4);put(&copy_word,4);
        put(&prim,4);put(&flags,4);put(&npieces,4);put(&vertices,4);
        put(&chunk_id,8);put(&chunk_offset,8);
        const uint32_t xf_words=MATRIX_XF_WORDS,bp_words=MATRIX_BP_WORDS;
        put(&xf_words,4);put(&bp_words,4);
        put(xf,4u*MATRIX_XF_WORDS);
        put(bp,4u*MATRIX_BP_WORDS);
        uint64_t counted_vertices=0;
        for(uint32_t piece=0;piece<npieces && ok;++piece) {
            uint32_t n=0;
            std::memcpy(&n,data,4);
            data+=4;
            counted_vertices+=n;
            if(counted_vertices>vertices) {ok=false;break;}
            put(&n,4);
            put(data,(size_t)n*sizeof(GVtx));
            data+=(size_t)n*sizeof(GVtx);
        }
        if(counted_vertices!=vertices)ok=false;
        if(!ok || std::ferror(matrix_bin)) {
            matrix_error=true;
            rt_log("TLS_GX_MATRIX_V1 INCOMPLETE write error at record=%llu",
                (unsigned long long)(matrix_records+1));
            return;
        }
        const char* label=kind==2 ? "SHADOW_COPY" :
            (copy_count<2 ? "PRE_DEPTH_COPY_DRAW" : "CHARACTER_RECEIVER");
        if(std::fprintf(matrix_index,
            "%llu,%llu,%llu,%s,0x%016llX,%u,0x%08X,%ld,%llu,%u,%u,0x%02X,%u\n",
            (unsigned long long)draw_id,(unsigned long long)event_id,
            (unsigned long long)frame,label,(unsigned long long)shader_hash,
            (unsigned)serial,(unsigned)dest,offset,(unsigned long long)bytes,
            (unsigned)npieces,(unsigned)vertices,(unsigned)prim,(unsigned)flags)<0) {
            matrix_error=true;
            return;
        }
        matrix_bytes+=bytes;
        ++matrix_records;
        if(kind==2)++matrix_copy_records;
        else if(copy_count<2)++matrix_source_draws;
        else ++matrix_receiver_draws;
    }

    void matrix_finish() {
        if(!matrix_bin && !matrix_index)return;
        bool ok=!matrix_error;
        if(matrix_bin) {
            if(std::fflush(matrix_bin)!=0 || std::ferror(matrix_bin))ok=false;
            if(std::fclose(matrix_bin)!=0)ok=false;
            matrix_bin=nullptr;
        }
        if(matrix_index) {
            if(std::fflush(matrix_index)!=0 || std::ferror(matrix_index))ok=false;
            if(std::fclose(matrix_index)!=0)ok=false;
            matrix_index=nullptr;
        }
        const std::string path=folder+"/gx_matrix_manifest.txt";
        if(FILE* f=std::fopen(path.c_str(),"w")) {
            std::fprintf(f,
                "status=%s\nrecords=%llu\nshadow_source_draws=%llu\ncharacter_receiver_draws=%llu\nshadow_copy_snapshots=%llu\nbytes=%llu\nlimit_bytes=%llu\n"
                "schema=TGM1 little-endian; 100-byte header; then XF[0x1058] and BP[0x100] u32; then each piece u32 vertex count + GVtx[vertex count] (132 bytes each)\n"
                "scope=all draws before copy 2; copies 2 and 3; GX hashes DDE1035478133C45 0E0ECEA8F1E77AC7 8B1F2B0C4852E0A0\n",
                ok?"COMPLETE":"INCOMPLETE",
                (unsigned long long)matrix_records,(unsigned long long)matrix_source_draws,
                (unsigned long long)matrix_receiver_draws,(unsigned long long)matrix_copy_records,
                (unsigned long long)matrix_bytes,(unsigned long long)MATRIX_CAP);
            std::fclose(f);
        }
        rt_log("TLS_GX_MATRIX_V1 %s records=%llu source=%llu receivers=%llu copies=%llu bytes=%llu folder=%s",
            ok?"COMPLETE":"INCOMPLETE",(unsigned long long)matrix_records,
            (unsigned long long)matrix_source_draws,(unsigned long long)matrix_receiver_draws,
            (unsigned long long)matrix_copy_records,(unsigned long long)matrix_bytes,folder.c_str());
        matrix_enabled=false;
    }

    void start(const std::string& directory) {
        const char* enabled=std::getenv("TLS_FULL_DRAW_TRACE");
        if (!enabled || std::strcmp(enabled,"1")!=0) return;
        if (active) return;
        folder=directory;
        auto open=[](const std::string& path)->FILE* { return std::fopen(path.c_str(),"w"); };
        draws=open(folder+"/all_gx_draws.csv");
        pieces=open(folder+"/all_gx_pieces.csv");
        textures=open(folder+"/all_gx_textures.csv");
        events=open(folder+"/all_gx_events.csv");
        if (!draws || !pieces || !textures || !events) {
            rt_log("TLS_FULL_GX_TRACE cannot open all output CSVs under %s",folder.c_str());
            if(draws)std::fclose(draws); if(pieces)std::fclose(pieces);
            if(textures)std::fclose(textures); if(events)std::fclose(events);
            draws=pieces=textures=events=nullptr;
            return;
        }
        event_id=draw_id=piece_count=texture_count=copy_count=0;
        first_frame=cnt.frames;last_frame=first_frame;first_global_draw=cnt.draws;
        copies.clear();
        std::fputs("event,frame,trace_draw,global_draw,chunk,byte_offset,source,status,primitive,vflags,npieces,vertices,gl_program,shader_key_hash,bp00,bp40,bp41,bp43,bpF1,bpF3,bpF4,xf_projection,tev_stages,used_maps,depth_test,depth_write,blend_enable,color_write,alpha_write,cull_mode\n",draws);
        std::fputs("trace_draw,piece,vertices,source_primitive,first_mtx,obj_min_x,obj_min_y,obj_min_z,obj_max_x,obj_max_y,obj_max_z\n",pieces);
        std::fputs("trace_draw,slot,kind,address,gl_name,width,height,levels,producer_copy,producer_draw,bp_sampler0,bp_sampler1\n",textures);
        std::fputs("event,frame,kind,draw,copy_serial,addr,rect_x,rect_y,rect_w,rect_h,copy_word,depth_source,bp43,bp40,bp41,chunk,byte_offset\n",events);
        active=true;
        const char* matrix_opt=std::getenv("TLS_GX_MATRIX_TRACE");
        matrix_enabled=matrix_opt && std::strcmp(matrix_opt,"1")==0;
        matrix_error=matrix_capped=false;
        matrix_bytes=matrix_records=matrix_source_draws=matrix_receiver_draws=matrix_copy_records=0;
        if(matrix_enabled) {
            matrix_bin=std::fopen((folder+"/gx_matrix_capture.tgm").c_str(),"wb");
            matrix_index=std::fopen((folder+"/gx_matrix_index.csv").c_str(),"w");
            if(!matrix_bin || !matrix_index) {
                rt_log("TLS_GX_MATRIX_V1 ERROR cannot create output files in %s",folder.c_str());
                matrix_enabled=false;
                matrix_finish();
            } else {
                std::fputs("trace_draw,event,frame,kind,gx_hash,copy_serial,dest,offset,bytes,pieces,vertices,primitive,vflags\n",matrix_index);
                rt_log("TLS_GX_MATRIX_V1 START frame=%llu folder=%s",(unsigned long long)first_frame,folder.c_str());
            }
        }
        rt_log("TLS_FULL_GX_TRACE START frame=%llu path=%s (no draw/event cap)",
               (unsigned long long)first_frame,folder.c_str());
    }
    void on_draw(uint8_t prim,uint8_t flags,const uint8_t* data,uint32_t npieces,
                 uint32_t vertices,GLuint program,const char* status) {
        if (!active) return;
        ++event_id; ++draw_id;
        const uint32_t maps=used_maps();
        const std::string key=gx_shader_key(bp,xf,flags);
        uint64_t h=14695981039346656037ull;
        for(unsigned char c:key) { h^=c;h*=1099511628211ull; }
        if(matrix_enabled && (copy_count<2 ||
            h==0xDDE1035478133C45ull ||
            h==0x0E0ECEA8F1E77AC7ull ||
            h==0x8B1F2B0C4852E0A0ull))
            matrix_write(1,h,prim,flags,data,npieces,vertices);
        std::fprintf(draws,
            "%llu,%llu,%llu,%llu,%llu,%llu,VC_DRAW,%s,0x%02X,%u,%u,%u,%u,0x%016llX,0x%06X,0x%06X,0x%06X,0x%06X,0x%06X,0x%06X,0x%06X,%u,%u,0x%02X,%u,%u,%u,%u,%u,%u\n",
            (unsigned long long)event_id,(unsigned long long)cnt.frames,
            (unsigned long long)draw_id,(unsigned long long)cnt.draws,
            (unsigned long long)chunk_id,(unsigned long long)chunk_offset,
            status,(unsigned)prim,(unsigned)flags,(unsigned)npieces,(unsigned)vertices,
            (unsigned)program,(unsigned long long)h,bp[0x00],bp[0x40],bp[0x41],bp[0x43],
            bp[0xF1],bp[0xF3],bp[0xF4],xf[0x1026],(unsigned)((bp[0x00]>>10&15)+1),
            (unsigned)maps,(unsigned)((bp[0x40]&1)!=0),(unsigned)((bp[0x40]&16)!=0),
            (unsigned)((bp[0x41]&1)!=0),(unsigned)((bp[0x41]&8)!=0),
            (unsigned)((bp[0x41]&16)!=0),(unsigned)((bp[0x00]>>14)&3));
        // gx.cpp merges original FIFO primitive commands into 'pieces'. Trace
        // each one, including their decoded object-space vertex bounds.
        for(uint32_t i=0;i<npieces;++i) {
            uint32_t n=0;std::memcpy(&n,data,sizeof n); data+=4;
            float lo[3]={0,0,0},hi[3]={0,0,0}; uint8_t mtx=0;
            if(n) {
                GVtx first; std::memcpy(&first,data,sizeof first);
                mtx=first.mtx[0];
                for(int axis=0;axis<3;++axis)lo[axis]=hi[axis]=first.pos[axis];
                for(uint32_t j=1;j<n;++j) {
                    GVtx v;std::memcpy(&v,data+(size_t)j*sizeof(GVtx),sizeof v);
                    for(int axis=0;axis<3;++axis) {
                        if(std::isfinite(v.pos[axis])) {
                            lo[axis]=std::min(lo[axis],v.pos[axis]);
                            hi[axis]=std::max(hi[axis],v.pos[axis]);
                        }
                    }
                }
            }
            std::fprintf(pieces,"%llu,%u,%u,0x%02X,%u,%.8g,%.8g,%.8g,%.8g,%.8g,%.8g\n",
                (unsigned long long)draw_id,(unsigned)i,(unsigned)n,(unsigned)prim,(unsigned)mtx,
                lo[0],lo[1],lo[2],hi[0],hi[1],hi[2]);
            ++piece_count;
            data+=(size_t)n*sizeof(GVtx);
        }
        for(int slot=0;slot<8;++slot) {
            if(!(maps&(1u<<slot)))continue;
            const bool efb=(map_src[slot]>>32)!=0;
            const uint32_t addr=(uint32_t)map_src[slot];
            const auto& table=efb?efb_copies:texs;
            auto tex=table.find(addr);
            const int w=tex==table.end()?0:tex->second.w;
            const int ht=tex==table.end()?0:tex->second.h;
            const int lv=tex==table.end()?0:tex->second.levels;
            const unsigned glname=tex==table.end()?0:tex->second.name;
            const auto parent=efb?copies.find(addr):copies.end();
            const uint64_t produced_copy=parent==copies.end()?0:parent->second.copy;
            const uint64_t produced_draw=parent==copies.end()?0:parent->second.draw;
            const unsigned r=(unsigned)(slot&3)+(slot>=4?0x20u:0u);
            std::fprintf(textures,"%llu,%d,%s,0x%08X,%u,%d,%d,%d,%llu,%llu,0x%06X,0x%06X\n",
                (unsigned long long)draw_id,slot,efb?"EFB":"GAME",addr,glname,w,ht,lv,
                (unsigned long long)produced_copy,(unsigned long long)produced_draw,
                bp[0x80+r],bp[0x84+r]);
            ++texture_count;
        }
    }
    void on_copy(uint32_t v) {
        if(!active)return;
        const bool xfb=(v>>14&1)!=0;
        const int x=(int)(bp[0x49]&1023),y=(int)(bp[0x49]>>10&1023);
        const int w=(int)(bp[0x4A]&1023)+1,h=(int)(bp[0x4A]>>10&1023)+1;
        const uint32_t dest=(bp[0x4B]&0xFFFFFF)<<5;
        ++event_id; ++copy_count;
        if(matrix_enabled && !xfb && (copy_count==2 || copy_count==3))
            matrix_write(2,0,0,0,nullptr,0,0,v,dest);
        std::fprintf(events,"%llu,%llu,%s,%llu,%llu,0x%08X,%d,%d,%d,%d,0x%06X,%u,0x%06X,0x%06X,0x%06X,%llu,%llu\n",
            (unsigned long long)event_id,(unsigned long long)cnt.frames,xfb?"XFB_COPY":"EFB_COPY",
            (unsigned long long)draw_id,(unsigned long long)copy_count,dest,x,y,w,h,v,
            (unsigned)((bp[0x43]&7)==3),bp[0x43],bp[0x40],bp[0x41],
            (unsigned long long)chunk_id,(unsigned long long)chunk_offset);
        if(!xfb)copies[dest]={copy_count,event_id,draw_id,w,h};
        last_frame=cnt.frames;
    }
    void on_clear(int x,int y,int w,int h) {
        if(!active)return;
        ++event_id;
        std::fprintf(events,"%llu,%llu,EFB_CLEAR,%llu,0,0x00000000,%d,%d,%d,%d,0,0,0x%06X,0x%06X,0x%06X,%llu,%llu\n",
            (unsigned long long)event_id,(unsigned long long)cnt.frames,
            (unsigned long long)draw_id,x,y,w,h,bp[0x43],bp[0x40],bp[0x41],
            (unsigned long long)chunk_id,(unsigned long long)chunk_offset);
    }
    void end() {
        if(!active)return;
        const bool failed=std::ferror(draws)||std::ferror(pieces)||std::ferror(textures)||std::ferror(events);
        matrix_finish();
        const int fd=std::fflush(draws),fp=std::fflush(pieces);
        const int ft=std::fflush(textures),fe=std::fflush(events);
        const bool flushfailed=fd!=0 || fp!=0 || ft!=0 || fe!=0;
        std::fclose(draws);std::fclose(pieces);std::fclose(textures);std::fclose(events);
        draws=pieces=textures=events=nullptr;
        const std::string file=folder+"/full_trace_manifest.txt";
        if(FILE* f=std::fopen(file.c_str(),"w")) {
            std::fprintf(f,"status=%s\nframe_begin=%llu\nframe_end=%llu\n"
                "renderer_draw_batches=%llu\noriginal_gx_draw_pieces=%llu\n"
                "texture_uses=%llu\nefb_and_xfb_copies=%llu\n"
                "total_events=%llu\nfirst_global_draw=%llu\nlast_global_draw=%llu\n"
                "source=video.cpp VC_DRAW replay record; original guest PPC caller PC NOT captured\n"
                "note=No per-draw screenshots; existing F9 copy screenshots remain in capture directory\n",
                (failed||flushfailed)?"IO_ERROR":"COMPLETE",
                (unsigned long long)first_frame,(unsigned long long)last_frame,
                (unsigned long long)draw_id,(unsigned long long)piece_count,
                (unsigned long long)texture_count,(unsigned long long)copy_count,
                (unsigned long long)event_id,(unsigned long long)first_global_draw,
                (unsigned long long)cnt.draws);
            std::fclose(f);
        }
        rt_log("TLS_FULL_GX_TRACE %s batches=%llu original_pieces=%llu samples=%llu copies=%llu dir=%s",
            (failed||flushfailed)?"IO_ERROR":"COMPLETE",(unsigned long long)draw_id,
            (unsigned long long)piece_count,(unsigned long long)texture_count,
            (unsigned long long)copy_count,folder.c_str());
        active=false;
    }
};
TlsFullGXTrace tls_full_gx_trace;

// TLS-PIXEL-HISTORY-V1: one F9-triggered EFB color history, disabled by default.
// Requires the already-tested TLS_FULL_DRAW_TRACE=1 so every snapshot has a
// matching trace_draw/event identifier. Blits touch a PRIVATE FBO only.
// Eight persistently mapped PBOs move readback off the draw's critical path.
// The disk file contains lossless 16x16 tile changes, NOT thousands of PNGs.
// This traces host GL draw BATCHES, not each merged original GX piece.
struct TlsPixelHistory {
    static constexpr int kRing=8, kTile=16;
    struct Slot {
        GLuint pbo=0;
        void* mapped=nullptr;
        GLsync fence=nullptr;
        uint64_t seq=0, draw=0, event=0, global_draw=0;
        uint32_t kind=0;
        bool pending=false;
    } slots[kRing];
    using BindBufferFn=PFNGLBINDBUFFERPROC;
    using IsEnabledFn=PFNGLISENABLEDPROC;
    using GetIntegerFn=PFNGLGETINTEGERVPROC;
    using UnmapBufferFn=PFNGLUNMAPNAMEDBUFFERPROC;
    using DeleteBufferFn=PFNGLDELETEBUFFERSPROC;
    using DeleteFramebufferFn=PFNGLDELETEFRAMEBUFFERSPROC;
    BindBufferFn bind_buffer=nullptr;
    IsEnabledFn is_enabled=nullptr;
    GetIntegerFn get_integer=nullptr;
    UnmapBufferFn unmap_buffer=nullptr;
    DeleteBufferFn delete_buffers=nullptr;
    DeleteFramebufferFn delete_framebuffers=nullptr;
    FILE *binary=nullptr, *index=nullptr;
    GLuint tex=0, fbo=0;
    bool active=false, error=false, capped=false;
    int w=320,h=264;
    size_t image_bytes=0;
    uint64_t queued=0, drained=0, written=0, max_bytes=0, tiles_total=0;
    std::vector<uint8_t> previous;
    std::string dir, problem;

    template<typename T> static void append(std::vector<uint8_t>& out,T value) {
        for(size_t i=0;i<sizeof(T);++i) out.push_back((uint8_t)((uint64_t)value>>(i*8)));
    }
    void fail(const char* why) {
        if(!error) { problem=why; rt_log("TLS_PIXEL_HISTORY ERROR: %s",why); }
        error=true;
    }
    static bool enabled() {
        const char* v=std::getenv("TLS_PIXEL_HISTORY");
        return v && std::strcmp(v,"1")==0;
    }
    void cleanup() {
        // All GPU work is completed (or explicitly waited on) before deletion.
        for(auto& slot:slots) {
            if(slot.fence){ glDeleteSync(slot.fence);slot.fence=nullptr; }
            if(slot.mapped && slot.pbo && unmap_buffer) unmap_buffer(slot.pbo);
            slot.mapped=nullptr;
            if(slot.pbo && delete_buffers)delete_buffers(1,&slot.pbo);
            slot.pbo=0;slot.pending=false;
        }
        if(fbo && delete_framebuffers)delete_framebuffers(1,&fbo);
        if(tex)glDeleteTextures(1,&tex);
        fbo=tex=0;
        if(binary){ std::fclose(binary);binary=nullptr; }
        if(index){ std::fclose(index);index=nullptr; }
        active=false;
    }
    bool start(const std::string& folder) {
        if(!enabled())return false;
        if(!tls_full_gx_trace.active) {
            rt_log("TLS_PIXEL_HISTORY not started: TLS_FULL_DRAW_TRACE=1 is required");
            return false;
        }
        dir=folder;queued=drained=written=tiles_total=0;
        error=capped=false;problem.clear();previous.clear();
        // Default 320x264 is half native Wii EFB resolution (640x528).
        const char* v=std::getenv("TLS_PIXEL_WIDTH");
        int requested=v?std::atoi(v):320;
        w=std::clamp(requested,128,640);h=w*EFB_H/EFB_W;
        image_bytes=(size_t)w*(size_t)h*4;
        const char* b=std::getenv("TLS_PIXEL_MAX_MB");
        long mb=b?std::atol(b):768;
        max_bytes=(uint64_t)std::clamp(mb,128L,4096L)*1024*1024;
        bind_buffer=reinterpret_cast<BindBufferFn>(SDL_GL_GetProcAddress("glBindBuffer"));
        is_enabled=reinterpret_cast<IsEnabledFn>(SDL_GL_GetProcAddress("glIsEnabled"));
        get_integer=reinterpret_cast<GetIntegerFn>(SDL_GL_GetProcAddress("glGetIntegerv"));
        unmap_buffer=reinterpret_cast<UnmapBufferFn>(SDL_GL_GetProcAddress("glUnmapNamedBuffer"));
        delete_buffers=reinterpret_cast<DeleteBufferFn>(SDL_GL_GetProcAddress("glDeleteBuffers"));
        delete_framebuffers=reinterpret_cast<DeleteFramebufferFn>(SDL_GL_GetProcAddress("glDeleteFramebuffers"));
        if(!bind_buffer || !is_enabled || !get_integer || !unmap_buffer || !delete_buffers || !delete_framebuffers){
            fail("OpenGL readback functions unavailable");return false;
        }
        binary=std::fopen((dir+"/pixel_history.tlspix").c_str(),"wb");
        index=std::fopen((dir+"/pixel_history_index.csv").c_str(),"w");
        if(!binary || !index){fail("Cannot create pixel-history files");cleanup();return false;}
        std::fputs("seq,event,draw,global_draw,kind,byte_offset,record_bytes,changed_tiles\n",index);
        const uint8_t magic[8]={'T','L','S','P','I','X','1',0};
        if(std::fwrite(magic,1,8,binary)!=8){fail("Cannot write pixel-history header");cleanup();return false;}
        std::vector<uint8_t> hdr;
        append<uint32_t>(hdr,(uint32_t)w);append<uint32_t>(hdr,(uint32_t)h);
        append<uint32_t>(hdr,(uint32_t)kTile);append<uint32_t>(hdr,1u); // RGBA8, GL texture row order
        if(std::fwrite(hdr.data(),1,hdr.size(),binary)!=hdr.size()){fail("Cannot write dimensions");cleanup();return false;}
        written=8+hdr.size();
        glCreateTextures(GL_TEXTURE_2D,1,&tex);
        glTextureStorage2D(tex,1,GL_RGBA8,w,h);
        glCreateFramebuffers(1,&fbo);
        glNamedFramebufferTexture(fbo,GL_COLOR_ATTACHMENT0,tex,0);
        if(glCheckNamedFramebufferStatus(fbo,GL_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE){
            fail("Pixel-history framebuffer incomplete");cleanup();return false;
        }
        for(auto& slot:slots) {
            glCreateBuffers(1,&slot.pbo);
            if(!slot.pbo){fail("Could not allocate readback PBO");cleanup();return false;}
            GLbitfield flags=GL_MAP_READ_BIT|GL_MAP_PERSISTENT_BIT|GL_MAP_COHERENT_BIT;
            glNamedBufferStorage(slot.pbo,(GLsizeiptr)image_bytes,nullptr,flags);
            slot.mapped=glMapNamedBufferRange(slot.pbo,0,(GLsizeiptr)image_bytes,flags);
            if(!slot.mapped){fail("Persistent PBO mapping failed");cleanup();return false;}
        }
        previous.assign(image_bytes,0);
        active=true;
        rt_log("TLS_PIXEL_HISTORY START %dx%d tile=%d cap=%llu MiB dir=%s",
            w,h,kTile,(unsigned long long)(max_bytes/(1024*1024)),dir.c_str());
        snapshot(0); // 0=BASE; first image is a complete keyframe
        return active;
    }
    // Wait only during the one F9 capture. No GL state or framebuffer writes.
    bool drain_one() {
        if(drained>=queued)return true;
        Slot& slot=slots[drained%kRing];
        if(!slot.pending || !slot.fence){fail("Readback ring bookkeeping mismatch");return false;}
        GLenum state=GL_TIMEOUT_EXPIRED;
        for(int tries=0;tries<20 && state==GL_TIMEOUT_EXPIRED;++tries)
            state=glClientWaitSync(slot.fence,GL_SYNC_FLUSH_COMMANDS_BIT,500000000ull);
        if(state!=GL_ALREADY_SIGNALED && state!=GL_CONDITION_SATISFIED){
            fail("GPU readback timeout / sync failure");return false;
        }
        glDeleteSync(slot.fence);slot.fence=nullptr;
        const auto* current=static_cast<const uint8_t*>(slot.mapped);
        std::vector<uint8_t> packet;
        // Packet: u32 byte_length, u64 seq/draw/event/global, u32 kind, u32 tile_count, tiles...
        append<uint32_t>(packet,0u); // patched below
        append<uint64_t>(packet,slot.seq);append<uint64_t>(packet,slot.draw);
        append<uint64_t>(packet,slot.event);append<uint64_t>(packet,slot.global_draw);
        append<uint32_t>(packet,slot.kind);
        const size_t count_at=packet.size();append<uint32_t>(packet,0u);
        uint32_t changed=0;
        for(int ty=0;ty<h;ty+=kTile)for(int tx=0;tx<w;tx+=kTile){
            const int tw=std::min(kTile,w-tx),th=std::min(kTile,h-ty);
            bool differs=(slot.seq==1);
            if(!differs) for(int yy=0;yy<th && !differs;++yy) {
                const size_t off=((size_t)(ty+yy)*w+tx)*4;
                differs=std::memcmp(current+off,previous.data()+off,(size_t)tw*4)!=0;
            }
            if(!differs)continue;
            ++changed;
            append<uint16_t>(packet,(uint16_t)tx);append<uint16_t>(packet,(uint16_t)ty);
            append<uint16_t>(packet,(uint16_t)tw);append<uint16_t>(packet,(uint16_t)th);
            for(int yy=0;yy<th;++yy){
                const size_t off=((size_t)(ty+yy)*w+tx)*4;
                packet.insert(packet.end(),current+off,current+off+(size_t)tw*4);
                std::memcpy(previous.data()+off,current+off,(size_t)tw*4);
            }
        }
        const uint32_t record_bytes=(uint32_t)(packet.size()-4);
        for(int k=0;k<4;++k){packet[k]=(uint8_t)(record_bytes>>(8*k));packet[count_at+k]=(uint8_t)(changed>>(8*k));}
        if(packet.size()>max_bytes-written){
            capped=true;fail("Pixel-history disk budget exceeded (partial trace, not complete)");return false;
        }
        const uint64_t offset=written;
        if(std::fwrite(packet.data(),1,packet.size(),binary)!=packet.size()){
            fail("Pixel-history binary write failed");return false;
        }
        const char* labels[]={"BASE","DRAW","CLEAR","PRE_XFB"};
        const char* kind=slot.kind<4?labels[slot.kind]:"UNKNOWN";
        if(std::fprintf(index,"%llu,%llu,%llu,%llu,%s,%llu,%zu,%u\n",
            (unsigned long long)slot.seq,(unsigned long long)slot.event,
            (unsigned long long)slot.draw,(unsigned long long)slot.global_draw,
            kind,(unsigned long long)offset,packet.size(),changed)<0){
            fail("Pixel-history index write failed");return false;
        }
        written+=packet.size();tiles_total+=changed;
        slot.pending=false;++drained;
        return true;
    }
    void snapshot(uint32_t kind) {
        if(!active || error)return;
        if(queued-drained>=kRing && !drain_one())return;
        Slot& slot=slots[queued%kRing];
        if(slot.pending){fail("Readback ring still busy");return;}
        // DSA blit into private FBO; no change to EFB or GL draw bindings.
        const bool scissor_on=is_enabled(GL_SCISSOR_TEST)==GL_TRUE;
        if(scissor_on)glDisable(GL_SCISSOR_TEST);
        glBlitNamedFramebuffer(efb_fbo,fbo,0,0,EFB_W*S,EFB_H*S,0,0,w,h,
            GL_COLOR_BUFFER_BIT,GL_LINEAR);
        if(scissor_on)glEnable(GL_SCISSOR_TEST);
        GLint old_pack=0;get_integer(GL_PIXEL_PACK_BUFFER_BINDING,&old_pack);
        bind_buffer(GL_PIXEL_PACK_BUFFER,slot.pbo);
        glGetTextureImage(tex,0,GL_RGBA,GL_UNSIGNED_BYTE,(GLsizei)image_bytes,nullptr);
        bind_buffer(GL_PIXEL_PACK_BUFFER,(GLuint)old_pack);
        slot.fence=glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE,0);
        if(!slot.fence){fail("Could not create readback fence");return;}
        slot.seq=queued+1;slot.draw=tls_full_gx_trace.draw_id;
        slot.event=tls_full_gx_trace.event_id;slot.global_draw=cnt.draws;
        slot.kind=kind;slot.pending=true;++queued;
    }
    void end() {
        if(!active && !binary && !index)return;
        if(active && !error)while(drained<queued && !error)drain_one();
        bool io_ok=true;
        if(binary && std::fflush(binary)!=0)io_ok=false;
        if(index && std::fflush(index)!=0)io_ok=false;
        if(!io_ok)fail("Error flushing pixel-history files");
        // Write manifest independently, even when partial, so failure is never hidden.
        if(FILE* f=std::fopen((dir+"/pixel_history_manifest.txt").c_str(),"w")){
            std::fprintf(f,"status=%s\nwidth=%d\nheight=%d\ntile=%d\n"
                "snapshots_queued=%llu\nsnapshots_written=%llu\nchanged_tiles=%llu\n"
                "bytes_written=%llu\nmax_bytes=%llu\n"
                "rgba_order=OpenGL texture glGetTextureImage; preview may require vertical flip\n"
                "capture_scope=EFB color after each submitted VC_DRAW batch and EFB clear, plus before XFB copy\n"
                "note=Depth/stencil and each constituent merged GX piece are NOT sampled separately\n"
                "error=%s\n",error?"INCOMPLETE":"COMPLETE",w,h,kTile,
                (unsigned long long)queued,(unsigned long long)drained,
                (unsigned long long)tiles_total,(unsigned long long)written,
                (unsigned long long)max_bytes,error?problem.c_str():"none");
            std::fclose(f);
        }
        rt_log("TLS_PIXEL_HISTORY %s snapshots=%llu/%llu bytes=%llu tiles=%llu dir=%s reason=%s",
            error?"INCOMPLETE":"COMPLETE",(unsigned long long)drained,
            (unsigned long long)queued,(unsigned long long)written,
            (unsigned long long)tiles_total,dir.c_str(),error?problem.c_str():"none");
        cleanup();
    }
};
TlsPixelHistory tls_pixel_history;

struct TlsFrameCapture {
    bool armed=false, active=false, capped=false;
    uint32_t copy_count=0;
    uint64_t start_frame=0, serial=0, bytes=0, max_bytes=1024ull*1024*1024;
    uint32_t files=0;
    std::string dir;
    FILE* csv=nullptr;
    FILE* links=nullptr;
    struct Producer { uint64_t frame=0, draw=0; uint32_t serial=0; int w=0,h=0; };
    std::unordered_map<uint32_t, Producer> producers;
    void link(const char* action, uint32_t addr, int slot, int w, int h, GLuint program=0) {
        if (!active || !links) return;
        const auto found=producers.find(addr);
        const Producer* producer=found == producers.end() ? nullptr : &found->second;
        std::fprintf(links,
            "%llu,%llu,%s,0x%08X,%d,%d,%d,%u,%llu,%llu,%u,0x%06X,0x%06X,0x%06X,0x%06X,0x%06X,%u,%u\n",
            (unsigned long long)cnt.frames,(unsigned long long)cnt.draws,action,addr,slot,w,h,
            producer ? producer->serial : 0,
            producer ? (unsigned long long)producer->frame : 0ull,
            producer ? (unsigned long long)producer->draw : 0ull,
            (unsigned)program,bp[0x40],bp[0x41],bp[0x43],bp[0xF1],bp[0x00],
            (unsigned)((bp[0x41] & 1) != 0),(unsigned)((bp[0x41] >> 11 & 1) != 0));
    }
    void record_copy(uint32_t addr, int w, int h) {
        if (!active || !links) return;
        producers[addr]={cnt.frames,cnt.draws,copy_count,w,h};
        link("copy_producer",addr,-1,w,h);
    }
    void record_draw(GLuint program) {
        if (!active || !links) return;
        const uint32_t used=used_maps();
        for (int slot=0;slot<8;++slot) {
            if ((used >> slot & 1) && (map_src[slot] >> 32)) {
                const uint32_t addr=(uint32_t)map_src[slot];
                const auto it=efb_copies.find(addr);
                const int w=it==efb_copies.end()?0:it->second.w;
                const int h=it==efb_copies.end()?0:it->second.h;
                link("efb_sample",addr,slot,w,h,program);
            }
        }
    }
    void arm() {
        if (active) { rt_log("capture: already recording frame"); return; }
        armed=true;
        rt_log("capture: F9 armed; recording begins AFTER next XFB copy");
    }
    void log(const char* phase, uint32_t addr=0, int slot=-1, int w=0, int h=0, uint32_t extra=0) {
        if (!active || !csv) return;
        std::fprintf(csv,"%llu,%llu,%s,0x%08X,%d,%d,%d,0x%06X,0x%06X,0x%06X,%u,%u,%llu\n",
            (unsigned long long)cnt.frames,(unsigned long long)cnt.draws,phase,addr,slot,w,h,extra,
            bp[0x40],bp[0x41],files,capped?1u:0u,(unsigned long long)bytes);
    }
    bool room(size_t b) {
        if (!active || capped) return false;
        if (files>=700 || b>max_bytes-bytes) {
            capped=true; log("capture_cap_reached");
            rt_log("capture: reached size/file limit; metadata continues until XFB boundary");
            return false;
        }
        bytes+=b;
        ++files;
        return true;
    }
    void color(GLuint tex, int w, int h, const char* what) {
        if (!active || !tex || w<=0 || h<=0) return;
        const size_t n=(size_t)w*h*4;
        if (!room(n+(size_t)h)) return;
        std::vector<uint8_t> px(n);
        glGetTextureImage(tex,0,GL_RGBA,GL_UNSIGNED_BYTE,(GLsizei)n,px.data());
        char filename[160];
        std::snprintf(filename,sizeof filename,"/%04u_%s_%dx%d.png",files,what,w,h);
        write_png(dir+filename,w,h,px.data());
        log(what,0,-1,w,h);
    }
    void depth(const char* what) {
        if (!active) return;
        const int w=EFB_W*S,h=EFB_H*S;
        const size_t n=(size_t)w*h;
        if (!room(n*8+(size_t)h)) return;
        std::vector<float> z(n);
        glGetTextureImage(efb_dep,0,GL_DEPTH_COMPONENT,GL_FLOAT,(GLsizei)(n*sizeof(float)),z.data());
        char f32[160],preview[160];
        std::snprintf(f32,sizeof f32,"/%04u_%s_%dx%d.f32",files,what,w,h);
        std::snprintf(preview,sizeof preview,"/%04u_%s_%dx%d.png",files,what,w,h);
        if (FILE* f=std::fopen((dir+f32).c_str(),"wb")) { std::fwrite(z.data(),sizeof(float),n,f);std::fclose(f); }
        std::vector<uint8_t> rgba(n*4);
        for (size_t i=0;i<n;++i) {
            float v=std::isfinite(z[i])?std::clamp(z[i],0.f,1.f):0.f;
            const uint8_t q=(uint8_t)std::lround(v*255.f);
            rgba[i*4]=rgba[i*4+1]=rgba[i*4+2]=q; rgba[i*4+3]=255;
        }
        write_png(dir+preview,w,h,rgba.data());
        log(what,0,-1,w,h);
    }
    void start() {
        armed=false;active=true;capped=false;bytes=0;files=0;start_frame=cnt.frames;copy_count=0;
        const char* v=std::getenv("TLS_CAPTURE_MAX_MB");
        long mb=v?std::atol(v):1024;
        max_bytes=(uint64_t)std::clamp(mb,64l,8192l)*1024*1024;
        const char* parent=std::getenv("TLS_CAPTURE_DIR");
        std::string root=(parent&&*parent)?parent:"tls_frame_captures";
        dir=root+"/frame_"+std::to_string((unsigned long long)cnt.frames)+"_"+
            std::to_string((unsigned long long)++serial);
        std::error_code ec;
        std::filesystem::create_directories(dir,ec);
        if (ec) { rt_log("capture: unable to create %s (%s)",dir.c_str(),ec.message().c_str());active=false;return; }
        csv=std::fopen((dir+"/events.csv").c_str(),"w");
        if (!csv) { rt_log("capture: unable to open events.csv");active=false;return; }
        std::fputs("frame,draw,phase,address,slot,width,height,extra,bp40,bp41,file_count,cap_hit,raw_budget_bytes\n",csv);
        producers.clear();
        links=std::fopen((dir+"/effect_links.csv").c_str(),"w");
        if (links) std::fputs("frame,draw,event,address,slot,width,height,producer_copy,producer_frame,producer_draw,gl_program,bp40_depth,bp41_blend,bp43_format,bpF1_fog,bp00_genmode,blend_enable,blend_reverse_subtract\n",links);
        else rt_log("capture: unable to open effect_links.csv; image capture continues");
        log("frame_start");
        tls_full_gx_trace.start(dir);
        tls_pixel_history.start(dir);
        rt_log("capture: START %s budget=%llu MiB",dir.c_str(),(unsigned long long)(max_bytes/(1024*1024)));
    }
    void end() {
        if (!active) return;
        log("frame_end");
        tls_pixel_history.end();
        tls_full_gx_trace.end();
        std::fflush(csv);std::fclose(csv);csv=nullptr;
        if (links) { std::fflush(links);std::fclose(links);links=nullptr; }
        rt_log("capture: COMPLETE %s images=%u copies=%u budget=%llu MiB capped=%d",dir.c_str(),files,copy_count,
            (unsigned long long)(bytes/(1024*1024)),capped?1:0);
        active=false;
    }
};
TlsFrameCapture tls_capture;
#include "tls_selfshadow_v1.inl"
#include "tls_msaa_v1.inl"
#include "tls_ssao_experiment_v0.inl"

// TLS-SHADOW-EARLY-PROBE-V3: isolate the seven GX draws between the first
// 0x1038B9C0 texture copy and the second 0x105357E0 texture copy.
// Verified in F9 frames 5814 and 6171. This is a diagnostic, NOT a known shadow.
// 0 = disabled (default); 1 = log only; 2 = omit the seven matching GX draws.
// Values are read once, so set the variable before launching wiiboot.
int tls_shadow_early_probe_mode() {
    static const int mode = [] {
        const char* e = std::getenv("TLS_SHADOW_EARLY_PROBE_V3");
        return e && std::strcmp(e,"2") == 0 ? 2 :
               e && std::strcmp(e,"1") == 0 ? 1 : 0;
    }();
    return mode;
}
struct TlsShadowEarlyProbeV3 {
    bool window=false;
    unsigned seen=0;
    unsigned log_frames=0;
    uint64_t last_frame=~uint64_t(0);
    static constexpr uint8_t prims[7]={0x98,0x90,0x98,0x98,0x90,0x98,0x90};
    static constexpr uint32_t pieces[7]={51,1,31,16,1,79,1};
    static constexpr uint8_t flags[7]={4,4,4,5,5,5,5};
    void on_copy(bool is_xfb,uint32_t dest,int w,int h,uint32_t v) {
        if (!tls_shadow_early_probe_mode()) return;
        if(is_xfb) { window=false;seen=0; return; }
        if(window) {
            if(log_frames<8) rt_log("TLS_SHADOW_EARLY_V3 end frame=%llu dest=%08X matched=%u expected_dest=%d",
                (unsigned long long)cnt.frames,dest,seen,(int)(dest==0x105357E0u && seen==7));
            if(log_frames<8) ++log_frames;
            window=false;seen=0;
            return;
        }
        if(dest==0x1038B9C0u && w==640 && h==448 && v==0x010A43u &&
           last_frame!=cnt.frames) {
            last_frame=cnt.frames;window=true;seen=0;
            if(log_frames<8) rt_log("TLS_SHADOW_EARLY_V3 begin frame=%llu copy_dest=%08X mode=%d",
                (unsigned long long)cnt.frames,dest,tls_shadow_early_probe_mode());
        }
    }
    bool on_draw(uint8_t prim,uint8_t vflags,uint32_t npieces) {
        if (!tls_shadow_early_probe_mode() || !window) return false;
        if(seen>=7) return false;
        const unsigned i=seen;
        if(prim!=prims[i] || vflags!=flags[i] || npieces!=pieces[i] ||
           bp[0x40]!=0x000017u || bp[0x41]!=0x00F4B8u) {
            if(log_frames<8) rt_log("TLS_SHADOW_EARLY_V3 abort frame=%llu index=%u prim=%02X pieces=%u flags=%u z=%06X blend=%06X",
                (unsigned long long)cnt.frames,i+1,prim,npieces,vflags,bp[0x40],bp[0x41]);
            window=false;return false;
        }
        ++seen;
        if(log_frames<8) rt_log("TLS_SHADOW_EARLY_V3 draw frame=%llu index=%u global_draw=%llu action=%s",
            (unsigned long long)cnt.frames,seen,(unsigned long long)cnt.draws,
            tls_shadow_early_probe_mode()==2 ? "skip" : "observe");
        return tls_shadow_early_probe_mode()==2;
    }
};
TlsShadowEarlyProbeV3 tls_shadow_early_v3;


// ---- register side effects ----------------------------------------------------------------------
void efb_clear(int x, int y, int w, int h) {
    bool has_alpha = (bp[0x43] & 7) == 1;
    bool cu = bp[0x41] >> 3 & 1, au = bp[0x41] >> 4 & 1, zu = bp[0x40] >> 4 & 1;
    if (!cu && !au && !zu) return;
    tls_ssao_experiment_v0::on_clear(); // SSAO conservative clear guard
    tls_full_gx_trace.on_clear(x,y,w,h);
    glBindFramebuffer(GL_FRAMEBUFFER, tls_msaa_v1::draw_fbo());
    glEnable(GL_SCISSOR_TEST);
    glScissor(x * S, y * S, w * S, h * S);
    glColorMask(cu, cu, cu, au || !has_alpha);
    glDepthMask(zu);
    float a = (bp[0x4F] >> 8 & 255) / 255.0f, r = (bp[0x4F] & 255) / 255.0f;
    float g = (bp[0x50] >> 8 & 255) / 255.0f, b = (bp[0x50] & 255) / 255.0f;
    glClearColor(r, g, b, has_alpha ? a : 1.0f);
    glClearDepth((bp[0x51] & 0xFFFFFF) / 16777215.0);
    glClear((cu || au ? GL_COLOR_BUFFER_BIT : 0) | (zu ? GL_DEPTH_BUFFER_BIT : 0));
    tls_pixel_history.snapshot(2); // include clear between draw calls
    tls_depth_trace().record("clear", 0, -1, zu, (cu ? 1 : 0) | (au ? 2 : 0), x, y, w, h, bp[0x51]);
    if (tls_capture.active) tls_capture.log("clear"); // metadata only; no early-frame image budget usage
}

// WIIKIT_EFBDUMP=N: the EFB as PNGs during frame N (counted in XFB copies):
// before each EFB copy, and every WIIKIT_EFBDUMP_EVERY draws (debugging)
long efb_dump_frame = std::getenv("WIIKIT_EFBDUMP") ? std::atol(std::getenv("WIIKIT_EFBDUMP")) : -1;
long efb_dump_every = std::getenv("WIIKIT_EFBDUMP_EVERY") ? std::atol(std::getenv("WIIKIT_EFBDUMP_EVERY")) : 0;
bool efb_dumping() { return (long)cnt.frames == efb_dump_frame; }
void efb_dump(const char* tag) {
    tls_msaa_v1::resolve();
    static int k = 0;
    std::vector<uint8_t> px((size_t)EFB_W * S * EFB_H * S * 4);   // top row first, as the EFB is kept
    glGetTextureImage(efb_col, 0, GL_RGBA, GL_UNSIGNED_BYTE, (GLsizei)px.size(), px.data());
    char name[160];
    std::snprintf(name, sizeof name, "efb_%ld_%04d_%s.png", efb_dump_frame, k++, tag);
    write_png(name, EFB_W * S, EFB_H * S, px.data());
}

#include "tls_dof_high_v1.inl"

void efb_copy(uint32_t v) {
    tls_msaa_v1::resolve();
    tls_full_gx_trace.on_copy(v);
    if(v >> 14 & 1) tls_pixel_history.snapshot(3); // before XFB scene copy
    int x = (int)(bp[0x49] & 0x3FF), y = (int)(bp[0x49] >> 10 & 0x3FF);
    int w = (int)(bp[0x4A] & 0x3FF) + 1, h = (int)(bp[0x4A] >> 10 & 0x3FF) + 1;
    uint32_t dest = (bp[0x4B] & 0xFFFFFF) << 5;
    tls_depth_trace().record((v >> 14 & 1) ? "xfb_copy" : "tex_copy", dest, -1,
                             (v >> 15) & 1, (v >> 3) & 15, x, y, w, h, v);
    glDisable(GL_SCISSOR_TEST);
    // Observe actual copy order; no rendering is changed here.
    tls_shadow_early_v3.on_copy((v >> 14 & 1) != 0,dest,w,h,v);
    if (tls_capture.active) {
        ++tls_capture.copy_count;
        tls_capture.log((v >> 14 & 1)?"xfb_copy_begin":"tex_copy_begin",dest,-1,w,h,v);
        if (!(v >> 14 & 1)) {
            const bool half=(v >> 9 & 1) != 0;
            tls_capture.record_copy(dest,half?(w+1)/2:w,half?(h+1)/2:h);
        }
        // The source image is essential for matching the output to a particular GX pass.
        tls_capture.color(efb_col,EFB_W*S,EFB_H*S,"copy_source_color");
        // Depth source on each copy, including raw f32, exposes potential depth-based effects.
        tls_capture.depth("copy_source_depth");
    }
    if (efb_dumping()) {
        char tag[64];
        std::snprintf(tag, sizeof tag, "copy_%06X_%d_%d_%dx%d", v, x, y, w, h);
        efb_dump(tag);
    }
    if (v >> 14 & 1) {                                           // to the XFB
        tls_bloom_lineage.pending_stage=0;
        Tex& t = xfbs[dest];
        ensure_tex(t, w * S, h * S, 1);
        glNamedFramebufferTexture(copy_fbo, GL_COLOR_ATTACHMENT0, t.name, 0);
        glBlitNamedFramebuffer(efb_fbo, copy_fbo, x * S, y * S, (x + w) * S, (y + h) * S, 0, 0, w * S, h * S,
                               GL_COLOR_BUFFER_BIT, GL_NEAREST);
        last_xfb = dest;
        tls_ssao_experiment_v0::finish_xfb(t,x,y,w,h); // XFB-only, guarded preview
        tls_selfshadow_v1::finish_xfb(t,x,y,w,h);
        ++cnt.frames;
    } else {                                                     // to a texture
        bool half = v >> 9 & 1;
        int tw = half ? (w + 1) / 2 : w, th = half ? (h + 1) / 2 : h;
        uint32_t tpf = v >> 3 & 15, fmt = tpf / 2 + (tpf & 1) * 8;
        tls_bloom_lineage.on_copy(dest,tw,th,tls_bloom_mode());
        Tex& t = efb_copies[dest];
        ensure_tex(t, tw * S, th * S, 1);
        glNamedFramebufferTexture(copy_fbo, GL_COLOR_ATTACHMENT0, t.name, 0);
        glBindFramebuffer(GL_FRAMEBUFFER, copy_fbo);
        glViewport(0, 0, tw * S, th * S);
        glDisable(GL_BLEND);
        glDisable(GL_COLOR_LOGIC_OP);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_CULL_FACE);
        glColorMask(1, 1, 1, 1);
        glUseProgram(copy_prog);
        glProgramUniform4i(copy_prog, copy_rect_loc, x * S, y * S, half, 0);
        glProgramUniform4i(copy_prog, copy_mode_loc, (int)fmt, (bp[0x43] & 7) == 3, (int)(v >> 15 & 1),
                           (bp[0x43] & 7) == 1);
        glBindTextureUnit(0, efb_col);
        glBindTextureUnit(1, efb_dep);
        glBindSampler(0, 0);
        glBindSampler(1, 0);
        glBindVertexArray(empty_vao);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glBindVertexArray(vao);
        tls_dof_high_v1::after_copy(dest,tw,th,(bp[0x43] & 7)==3,false);
        // Capture the completed EFB copy while its GL texture is still valid.
        // on_copy registered this stage immediately before the copy.
        auto stage_it=tls_bloom_lineage.copies.find(dest);
        if(stage_it!=tls_bloom_lineage.copies.end() && stage_it->second.frame==cnt.frames)
            tls_bloom_stage_survey.after_copy(stage_it->second.stage,t.name,t.w,t.h);
    }
    if (tls_capture.active) {
        if (v >> 14 & 1) {
            auto it=xfbs.find(dest);
            if (it!=xfbs.end()) tls_capture.color(it->second.name,it->second.w,it->second.h,"xfb_destination");
        } else {
            auto it=efb_copies.find(dest);
            if (it!=efb_copies.end()) tls_capture.color(it->second.name,it->second.w,it->second.h,"texture_destination");
        }
        tls_capture.log("copy_end",dest,-1,w,h,v);
    }
    if (v >> 11 & 1) efb_clear(x, y, w, h);
    if (v >> 14 & 1) {
        tls_dof_high_v1::after_copy(dest,w,h,false,true);
        if (tls_capture.active) tls_capture.end();
        else if (tls_capture.armed) tls_capture.start();
    }
}

void bp_set(uint32_t v) {
    uint32_t reg = v >> 24, val = v & 0xFFFFFF;
    bp[reg] = val;
    if (reg >= 0xE0 && reg < 0xE8) {                             // TEV colour and konst registers
        int32_t* r = (val >> 23 & 1) ? tev_konst[(reg - 0xE0) / 2] : tev_reg[(reg - 0xE0) / 2];
        if (!(reg & 1)) { r[0] = s11(val); r[3] = s11(val >> 12); }   // RA
        else { r[2] = s11(val); r[1] = s11(val >> 12); }              // BG
    }
    if (reg == 0x52) efb_copy(val);
}

// ---- the shader list ----------------------------------------------------------------------------
// A link costs 25-200 ms on a desktop driver (The Last Story: 183 in a
// quarter of an hour of play, each one a stall where something came into
// view). The cache keeps them for the next time, but only on that machine and
// that driver, and a change to the generator (fog) makes them new again. The
// list keeps what is the game's own: for each program, the registers that
// shape it (gx_shader_regs), one line of "b00=... x1009=... v=..." in hex.
// At the start, the list's programs that the cache lacks are generated again
// with today's generator and linked in the background, the driver compiling
// on its own threads (GL_KHR_parallel_shader_compile), a few at a time;
// a draw that needs one before it is ready waits only for what is left.
struct Warm { std::string vs, fs; uint64_t hash; Linking l; bool started = false; };
std::unordered_map<std::string, Warm> warming;     // by source: listed, not linked yet
std::deque<std::string> warm_order;                // sources to start, in the list's order
std::unordered_set<uint64_t> listed;               // sources (source_hash) already in a list
// v0.10: audit the shader-list learning path. This renderer already saves
// reproducible GX configurations; these counters make that mechanism visible
// and prevent silent loss when a list cannot be written.
struct ShaderLearningStats {
    uint64_t runtime_new = 0, persisted = 0, unrepresentable = 0;
    uint64_t write_errors = 0, runtime_binary_hits = 0, runtime_source_links = 0;
    uint64_t startup_listed = 0, startup_ready = 0;
};
ShaderLearningStats shader_learning;
// TLS_SHADER_FAST_V1: actual first-use order from the previous gameplay session.
// Saved on normal exit; does not change the existing .bin shader cache or shader list.
std::unordered_set<uint64_t> tls_shader_used_set;
std::vector<uint64_t> tls_shader_used_order;
std::string tls_shader_profile_path() {
    return opt.shader_cache.empty() ? std::string() : opt.shader_cache + "/tls_shader_recent.txt";
}
void tls_shader_note_used(uint64_t hash) {
    if (tls_shader_used_set.insert(hash).second) tls_shader_used_order.push_back(hash);
}
void tls_shader_profile_save() {
    const std::string path = tls_shader_profile_path();
    if (path.empty() || tls_shader_used_order.empty()) return;
    std::error_code ec;
    std::filesystem::create_directories(opt.shader_cache, ec);
    if (ec) { rt_log("TLS_SHADER_FAST_V1 profile mkdir failed: %s", ec.message().c_str()); return; }
    const std::string tmp = path + ".tmp";
    FILE* f = std::fopen(tmp.c_str(), "wb");
    if (!f) { rt_log("TLS_SHADER_FAST_V1 profile could not be opened"); return; }
    bool ok = true;
    for (uint64_t h : tls_shader_used_order) {
        if (std::fprintf(f, "%016llx\n", (unsigned long long)h) < 0) { ok = false; break; }
    }
    if (std::fclose(f) != 0) ok = false;
    if (ok) std::filesystem::copy_file(tmp, path, std::filesystem::copy_options::overwrite_existing, ec);
    else ec = std::make_error_code(std::errc::io_error);
    std::filesystem::remove(tmp);
    rt_log("TLS_SHADER_FAST_V1 profile_saved=%zu ok=%d", tls_shader_used_order.size(), !ec);
}
size_t tls_shader_priority_sort() {
    const std::string path = tls_shader_profile_path();
    if (path.empty()) return 0;
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return 0;
    std::unordered_map<uint64_t, size_t> rank;
    unsigned long long h = 0;
    while (rank.size() < 65536 && std::fscanf(f, "%llx", &h) == 1)
        rank.emplace((uint64_t)h, rank.size());
    std::fclose(f);
    if (rank.empty()) return 0;
    // Stable sort preserves the shader-list encounter order for shaders
    // that were not present in the most recent play session.
    const size_t last = rank.size();
    std::stable_sort(warm_order.begin(), warm_order.end(),
        [&](const std::string& a, const std::string& b) {
            const auto ia = warming.find(a), ib = warming.find(b);
            if (ia == warming.end() || ib == warming.end()) return false;
            const auto ra = rank.find(ia->second.hash), rb = rank.find(ib->second.hash);
            return (ra == rank.end() ? last : ra->second) <
                   (rb == rank.end() ? last : rb->second);
        });
    return rank.size();
}
int warm_running = 0, warm_total = 0, warm_done = 0;
Clock::time_point warm_t0;

std::string list_line(const GxShaderReg* r, int n) {
    std::string line;
    char buf[24];
    for (int i = 0; i < n; ++i) {
        if (r[i].space == 'v') std::snprintf(buf, sizeof buf, "%sv=%X", i ? " " : "", r[i].value);
        else std::snprintf(buf, sizeof buf, "%s%c%02X=%X", i ? " " : "", r[i].space, r[i].addr, r[i].value);
        line += buf;
    }
    return line;
}

// the code a list line gives, on registers that are zero but for its own
bool list_source(const std::string& line, std::string& vs, std::string& fs) {
    static uint32_t lbp[0x100], lxf[0x1058];
    std::memset(lbp, 0, sizeof lbp);
    std::memset(lxf, 0, sizeof lxf);
    uint8_t vflags = 0;
    const char* p = line.c_str();
    int n = 0;
    while (*p) {
        while (*p == ' ') ++p;
        if (!*p) break;
        char space = *p++;
        unsigned addr = 0, value = 0;
        int used = 0;
        if (space == 'v' ? std::sscanf(p, "=%x%n", &value, &used) != 1
                         : std::sscanf(p, "%x=%x%n", &addr, &value, &used) != 2) return false;
        p += used;
        if (space == 'b' && addr < 0x100) lbp[addr] = value;
        else if (space == 'x' && addr >= 0x1000 && addr < 0x1058) lxf[addr] = value;
        else if (space == 'v') vflags = (uint8_t)value;
        else return false;
        ++n;
    }
    if (!n) return false;
    gx_shader_gen(lbp, lxf, vflags, vs, fs);
    return true;
}

// a program the game uses for the first time in this run, into the list
void list_add(uint8_t vflags, const std::string& source, uint64_t hash) {
    if (opt.shader_list.empty() || listed.count(hash)) return;
    ++shader_learning.runtime_new;
    GxShaderReg r[GX_SHADER_REGS_MAX];
    std::string line = list_line(r, gx_shader_regs(bp, xf, vflags, r)), vs, fs;
    // Only record register descriptions which reproduce the exact shader.
    if (!list_source(line, vs, fs) || vs + '\0' + fs != source) {
        ++shader_learning.unrepresentable;
        static bool told = false;
        if (!told) {
            told = true;
            rt_log("video: shader learning: GX register configuration did not reproduce shader source");
        }
        return;
    }
    line.push_back('\n');
    // One append per shader avoids a partial fprintf/extra allocation path.
    // The newline is written together with the entry. Preserve the existing
    // shader-list format so the current warm_read() can replay it next launch.
    FILE* f = std::fopen(opt.shader_list.c_str(), "ab");
    if (!f) {
        ++shader_learning.write_errors;
        rt_log("video: shader learning: cannot append to shader list %s", opt.shader_list.c_str());
        return;
    }
    const bool good = std::fwrite(line.data(), 1, line.size(), f) == line.size() &&
                      std::fflush(f) == 0;
    const int close_rc = std::fclose(f);
    if (!good || close_rc != 0) {
        ++shader_learning.write_errors;
        rt_log("video: shader learning: failed writing shader list %s", opt.shader_list.c_str());
        // No rollback or file deletion: game rendering and existing cache must
        // not be touched by a logging/persistence failure.
        return;
    }
    listed.insert(hash);
    ++shader_learning.persisted;
    if (shader_learning.persisted <= 3 || shader_learning.persisted % 25 == 0)
        rt_log("video: shader learning v0.10 new_persisted=%llu hash=%016llx", 
               (unsigned long long)shader_learning.persisted, (unsigned long long)hash);
}

void warm_read(const std::string& path) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return;
    std::string text;
    char buf[65536];
    for (size_t n; (n = std::fread(buf, 1, sizeof buf, f)) > 0;) text.append(buf, n);
    std::fclose(f);
    size_t lines = 0, bad = 0, queued = 0;
    for (size_t at = 0; at < text.size();) {
        size_t end = text.find('\n', at);
        if (end == std::string::npos) end = text.size();
        std::string line = text.substr(at, end - at);
        at = end + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        ++lines;
        Warm w;
        if (!list_source(line, w.vs, w.fs)) { ++bad; continue; }
        std::string source = w.vs + '\0' + w.fs;
        w.hash = source_hash(source);
        if (!listed.insert(w.hash).second) continue;              // in a list already
        // v0.9: when blocking precache is requested, queue cached entries too.
        // A .bin on disk is not a live OpenGL program; only glProgramBinary
        // creates the ready GPU-side program that program_for() can reuse.
        const char* blocking = std::getenv("TLS_SHADER_PRECACHE_BLOCKING");
        const bool preload = blocking && std::strcmp(blocking, "1") == 0;
        if (!preload && std::filesystem::exists(cache_path(w.hash))) continue;
        warm_order.push_back(source);
        warming.emplace(std::move(source), std::move(w));
        ++queued;
    }
    rt_log("video: shader list %s: %zu programs, %zu to link%s", path.c_str(), lines, queued,
           bad ? (", " + std::to_string(bad) + " lines not understood").c_str() : "");
}

// v0.9.3: polished, antialiased shader preparation screen.
// Embedded raster glyph alpha tiles keep the loader self-contained. A single
// persistent OpenGL program and texture present the overlay; neither is used
// by the game renderer, and the EFB framebuffer is rebound before gameplay.
constexpr int TLS_UI_W = 1100, TLS_UI_H = 360;
GLuint tls_ui_program = 0, tls_ui_texture = 0;
bool tls_ui_unavailable = false;
std::vector<uint8_t> tls_ui_pixels;
std::vector<uint8_t> tls_ui_font_big, tls_ui_font_small;

bool tls_ui_decode_font(const tls_precache_font::Glyph* glyphs, const uint8_t* src,
                        int w, int h, std::vector<uint8_t>& dst) {
    dst.assign((size_t)95 * w * h, 0);
    for (int glyph = 0; glyph < 95; ++glyph) {
        const auto& g = glyphs[glyph];
        size_t at = 0, pos = g.offset, end = g.offset + g.length;
        uint8_t* out = dst.data() + (size_t)glyph * w * h;
        while (pos < end && at < (size_t)w * h) {
            unsigned token = src[pos++];
            if (token >= 128) {
                unsigned count = token - 128;
                if (pos == end || at + count > (size_t)w * h) return false;
                std::memset(out + at, src[pos++], count);
                at += count;
            } else {
                unsigned count = token;
                if (!count || pos + count > end || at + count > (size_t)w * h) return false;
                std::memcpy(out + at, src + pos, count);
                pos += count;
                at += count;
            }
        }
        if (at != (size_t)w * h || pos != end) return false;
    }
    return true;
}

void tls_ui_pixel(int x, int y, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    if (x < 0 || y < 0 || x >= TLS_UI_W || y >= TLS_UI_H || !a) return;
    const size_t p = ((size_t)y * TLS_UI_W + x) * 4;
    const unsigned old_a = tls_ui_pixels[p + 3];
    // Store premultiplied RGB, matching GL_ONE, GL_ONE_MINUS_SRC_ALPHA.
    const unsigned keep = 255 - a;
    tls_ui_pixels[p + 0] = (uint8_t)std::min(255u, (unsigned)(r * a / 255) + tls_ui_pixels[p + 0] * keep / 255);
    tls_ui_pixels[p + 1] = (uint8_t)std::min(255u, (unsigned)(g * a / 255) + tls_ui_pixels[p + 1] * keep / 255);
    tls_ui_pixels[p + 2] = (uint8_t)std::min(255u, (unsigned)(b * a / 255) + tls_ui_pixels[p + 2] * keep / 255);
    tls_ui_pixels[p + 3] = (uint8_t)std::min(255u, (unsigned)a + old_a * keep / 255);
}
void tls_ui_rect(int x, int y, int w, int h, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    for (int yy = std::max(0, y); yy < std::min(TLS_UI_H, y + h); ++yy)
        for (int xx = std::max(0, x); xx < std::min(TLS_UI_W, x + w); ++xx)
            tls_ui_pixel(xx, yy, r, g, b, a);
}
void tls_ui_line(int y, int x, int w, uint8_t r, uint8_t g, uint8_t b, uint8_t alpha) {
    tls_ui_rect(x, y, w, 1, r, g, b, alpha);
}
void tls_ui_text(const std::string& s, int center_x, int top_y, bool large,
                 int size_px, uint8_t r, uint8_t g, uint8_t b, uint8_t alpha=255) {
    const auto* glyphs = large ? tls_precache_font::glyphs_0 : tls_precache_font::glyphs_1;
    const int src_w = large ? tls_precache_font::WIDTH_0 : tls_precache_font::WIDTH_1;
    const int src_h = large ? tls_precache_font::HEIGHT_0 : tls_precache_font::HEIGHT_1;
    const auto& raster = large ? tls_ui_font_big : tls_ui_font_small;
    const int font_px = large ? 44 : 26;
    const float factor = (float)size_px / font_px;
    float total = 0;
    for (char ch : s) if (ch >= 32 && ch <= 126) total += glyphs[ch - 32].advance * factor;
    float pen = center_x - total * .5f;
    const int draw_w = (int)std::ceil(src_w * factor);
    const int draw_h = (int)std::ceil(src_h * factor);
    for (char ch : s) {
        if (ch < 32 || ch > 126) continue;
        const int idx = ch - 32;
        const uint8_t* glyph = raster.data() + (size_t)idx * src_w * src_h;
        for (int y = 0; y < draw_h; ++y) {
            const int sy = std::min(src_h - 1, (int)(y / factor));
            for (int x = 0; x < draw_w; ++x) {
                const int sx = std::min(src_w - 1, (int)(x / factor));
                const uint8_t coverage = glyph[sy * src_w + sx];
                if (coverage) tls_ui_pixel((int)std::round(pen) + x, top_y + y,
                                           r, g, b, (uint8_t)(coverage * alpha / 255));
            }
        }
        pen += glyphs[idx].advance * factor;
    }
}

bool tls_ui_initialize() {
    if (tls_ui_unavailable) return false;
    if (tls_ui_program) return true;
    if (!tls_ui_decode_font(tls_precache_font::glyphs_0, tls_precache_font::bytes_0,
                            tls_precache_font::WIDTH_0, tls_precache_font::HEIGHT_0, tls_ui_font_big) ||
        !tls_ui_decode_font(tls_precache_font::glyphs_1, tls_precache_font::bytes_1,
                            tls_precache_font::WIDTH_1, tls_precache_font::HEIGHT_1, tls_ui_font_small)) {
        rt_log("video: TLS precache UI: glyph data invalid");
        tls_ui_unavailable = true; return false;
    }
    const std::string vs = R"GLSL(#version 450 core
        out vec2 tx;
        void main() {
            vec2 p = vec2((gl_VertexID == 1) ? 3.0 : -1.0,
                          (gl_VertexID == 2) ? 3.0 : -1.0);
            gl_Position = vec4(p, 0.0, 1.0);
            tx = p * .5 + .5;
        }
    )GLSL";
    const std::string fs = R"GLSL(#version 450 core
        layout(binding=0) uniform sampler2D overlay;
        layout(location=0) uniform ivec4 rect; // left, bottom, width, height
        layout(location=0) out vec4 outColor;
        void main() {
            vec2 p = (gl_FragCoord.xy - vec2(rect.xy)) / vec2(rect.zw);
            // Generated image is top-to-bottom; GL texture row zero is bottom.
            outColor = texture(overlay, vec2(p.x, 1.0 - p.y));
        }
    )GLSL";
    tls_ui_program = link(vs, fs);
    if (!tls_ui_program) { tls_ui_unavailable = true; return false; }
    glCreateTextures(GL_TEXTURE_2D, 1, &tls_ui_texture);
    glTextureStorage2D(tls_ui_texture, 1, GL_RGBA8, TLS_UI_W, TLS_UI_H);
    glTextureParameteri(tls_ui_texture, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTextureParameteri(tls_ui_texture, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTextureParameteri(tls_ui_texture, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTextureParameteri(tls_ui_texture, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    tls_ui_pixels.resize((size_t)TLS_UI_W * TLS_UI_H * 4);
    rt_log("video: TLS precache UI v0.9.3 antialiased loading overlay initialized");
    return true;
}
void tls_ui_draw_overlay(int done, int total, int width, int height) {
    if (!tls_ui_initialize()) return;
    std::fill(tls_ui_pixels.begin(), tls_ui_pixels.end(), 0);
    const int pct = total ? std::clamp((int)(100LL * done / total), 0, 100) : 100;

    // v0.9.4a: prevent percent/bar overlap by reserving a full label row above the track.
    // Only the self-contained loading overlay changes; the shader cache path is untouched.
    const int cx = TLS_UI_W / 2;
    const int left = 135, barw = TLS_UI_W - 270, by = 250, bh = 12;

    // Extremely restrained frame/cyan accents, so the typography stays readable.
    tls_ui_rect(left, 38, 28, 2, 53, 161, 205, 180);
    tls_ui_rect(left + barw - 28, 38, 28, 2, 53, 161, 205, 180);
    tls_ui_text("THE LAST STORY", cx, 36, true, 49, 240, 243, 247);
    tls_ui_line(110, cx - 30, 60, 61, 163, 205, 210);
    tls_ui_text("Preparing shaders", cx, 125, false, 27, 193, 208, 224);
    tls_ui_text("Optimizing graphics for smoother gameplay", cx, 167, false, 18, 112, 139, 164);

    // Percentage sits above the bar; shader count sits below it.
    // The distinction is much clearer from a distance on a living-room display.
    tls_ui_text(std::to_string(pct) + "%", cx, 202, true, 27, 242, 246, 249);
    tls_ui_rect(left, by, barw, bh, 49, 69, 91, 230);
    tls_ui_rect(left + 1, by + 1, barw - 2, bh - 2, 24, 39, 56, 245);
    const int filled = total ? (int)(1LL * (barw - 2) * done / total) : barw - 2;
    if (filled > 0) {
        tls_ui_rect(left + 1, by + 1, filled, bh - 2, 46, 150, 202, 255);
        // A quiet highlight along the leading edge adds depth without animation.
        tls_ui_rect(left + filled, by + 2, 1, bh - 4, 135, 211, 233, 175);
    }
    tls_ui_text(std::to_string(done) + " / " + std::to_string(total) + " shaders prepared",
                cx, 282, false, 22, 166, 186, 205);
    tls_ui_line(319, cx - 105, 210, 53, 76, 98, 135);
    tls_ui_text("PLEASE WAIT  -  THE GAME WILL START AUTOMATICALLY",
                cx, 327, false, 15, 109, 132, 154);

    glTextureSubImage2D(tls_ui_texture, 0, 0, 0, TLS_UI_W, TLS_UI_H,
                        GL_RGBA, GL_UNSIGNED_BYTE, tls_ui_pixels.data());
    const float scale = std::min(1.0f, std::min(width / 1200.0f, height / 460.0f));
    const int w = std::max(1, (int)(TLS_UI_W * scale));
    const int h = std::max(1, (int)(TLS_UI_H * scale));
    const int x = (width-w)/2, y_bottom=(height-h)/2;
    glEnable(GL_BLEND);
    glBlendEquation(GL_FUNC_ADD);
    glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glEnable(GL_SCISSOR_TEST);
    glScissor(x, y_bottom, w, h);
    glUseProgram(tls_ui_program);
    glProgramUniform4i(tls_ui_program, 0, x, y_bottom, w, h);
    glBindTextureUnit(0, tls_ui_texture);
    glBindSampler(0, 0);
    glBindVertexArray(empty_vao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindVertexArray(vao);
    glBindTextureUnit(0, 0);
    glUseProgram(0);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_BLEND);
}

void tls_precache_progress(int done, int total, const std::string& original_title) {
    if (!win) return;
    const int percent = total > 0 ? std::clamp((int)((100LL * done) / total), 0, 100) : 100;
    SDL_SetWindowTitle(win, (original_title + " | Preparing shaders " + std::to_string(percent) + "% (" +
                             std::to_string(done) + "/" + std::to_string(total) + ")").c_str());
    int width=0, height=0;
    SDL_GetWindowSizeInPixels(win, &width, &height);
    if (width <= 0 || height <= 0) return;
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, width, height);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_COLOR_LOGIC_OP);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glClearColor(0.033f, 0.046f, 0.073f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    tls_ui_draw_overlay(done, total, width, height);
    SDL_GL_SwapWindow(win);
    glBindFramebuffer(GL_FRAMEBUFFER, efb_fbo);
    glViewport(0, 0, EFB_W * S, EFB_H * S);
    glClearColor(0, 0, 0, 1);
}

void warm_start() {
    if (opt.shader_cache.empty()) return;
    for (const std::string& path : opt.shader_lists) warm_read(path);
    if (!opt.shader_list.empty()) warm_read(opt.shader_list);
    warm_total = (int)warming.size();
    shader_learning.startup_listed = listed.size();
    rt_log("video: shader learning v0.10 startup_known=%llu queued=%d list=%s", 
           (unsigned long long)shader_learning.startup_listed, warm_total,
           opt.shader_list.empty() ? "(none)" : opt.shader_list.c_str());
    // Opt-in v0.9: fully prepare each known program on the real GL context,
    // including binaries already present on disk. The draw path's
    // programs_by_source lookup then uses the ready GLuint without linking.
    // All work happens before game rendering, so there is no worker GL context
    // or asynchronous GL object sharing to race with the gameplay thread.
    if (const char* pre = std::getenv("TLS_SHADER_PRECACHE_BLOCKING");
        pre && std::strcmp(pre, "1") == 0) {
        // TLS_SHADER_FAST_V1: Full (default) does exactly the previous
        // blocking preload. A capped mode prepares just the chosen priority
        // count; remaining shaders stay on disk and load on first use.
        const int known = warm_total;
        int total = known;
        if (const char* limit = std::getenv("TLS_SHADER_PRECACHE_LIMIT")) {
            char* tail = nullptr;
            const long requested = std::strtol(limit, &tail, 10);
            if (tail != limit && *tail == '\0' && requested >= 64 && requested < known)
                total = (int)requested;
        }
        const size_t priority_count = total < known ? tls_shader_priority_sort() : 0;
        rt_log("TLS_SHADER_FAST_V1 plan=%s target=%d known=%d recent_profile=%zu",
               total == known ? "full" : "capped", total, known, priority_count);
        int cached = 0, linked = 0, failed = 0;
        double cache_ms = 0.0, link_ms = 0.0;
        auto begin = Clock::now();
        const std::string initial_title = SDL_GetWindowTitle(win);
        tls_precache_progress(0, total, initial_title);
        rt_log("video: TLS shader precache v0.9 START listed_unique=%d phase=load_and_validate", total);
        while (!warm_order.empty() && cached + linked + failed < total) {
            std::string source = std::move(warm_order.front());
            warm_order.pop_front();
            auto it = warming.find(source);
            if (it == warming.end()) continue;
            auto start = Clock::now();
            GLuint p = load_program(it->second.hash);
            cache_ms += std::chrono::duration<double, std::milli>(Clock::now() - start).count();
            if (p) {
                ++cached;
            } else {
                start = Clock::now();
                p = link(it->second.vs, it->second.fs);
                link_ms += std::chrono::duration<double, std::milli>(Clock::now() - start).count();
                if (p) {
                    save_program(p, it->second.hash);
                    ++linked;
                } else {
                    ++failed;
                }
            }
            if (p) {
                // Hash collisions are improbable, but the full shader source
                // remains the authoritative key. Failed links are not cached.
                programs_by_source.emplace(it->first, p);
            }
            warming.erase(it);
            const int done = cached + linked + failed;
            if (done % 32 == 0 || done == total) {
                // Keep the startup screen responsive and visibly advancing.
                SDL_PumpEvents();
                tls_precache_progress(done, total, initial_title);
            }
            if (done % 100 == 0 || done == total)
                rt_log("video: TLS shader precache v0.9 progress=%d/%d cached=%d rebuilt=%d failed=%d",
                       done, total, cached, linked, failed);
        }
        rt_log("video: TLS shader precache v0.9 DONE ready=%d cached=%d rebuilt=%d failed=%d cache_load_ms=%.1f source_link_ms=%.1f elapsed_s=%.2f",
               cached + linked, cached, linked, failed, cache_ms, link_ms,
               std::chrono::duration<double>(Clock::now() - begin).count());
        const int deferred = (int)warming.size();
        // Do not call glProgramBinary for deferred shaders here: each one
        // remains available through the existing program_for() cache path.
        warming.clear();
        warm_order.clear();
        rt_log("TLS_SHADER_FAST_V1 ready=%d deferred=%d cached=%d built=%d failed=%d",
               cached + linked, deferred, cached, linked, failed);
        shader_learning.startup_ready = (uint64_t)(cached + linked);
        rt_log("video: shader learning v0.10 startup_ready=%llu known=%llu failed=%d", 
               (unsigned long long)shader_learning.startup_ready,
               (unsigned long long)shader_learning.startup_listed, failed);
        SDL_SetWindowTitle(win, initial_title.c_str());
        warm_total = 0;
        return;
    }
    if (!warm_total) return;
    bool parallel = SDL_GL_ExtensionSupported("GL_KHR_parallel_shader_compile") ||
                    SDL_GL_ExtensionSupported("GL_ARB_parallel_shader_compile");
    if (parallel) {
        using MaxThreads = void(APIENTRY*)(GLuint);
        auto max_threads = reinterpret_cast<MaxThreads>(SDL_GL_GetProcAddress("glMaxShaderCompilerThreadsKHR"));
        if (!max_threads) max_threads = reinterpret_cast<MaxThreads>(SDL_GL_GetProcAddress("glMaxShaderCompilerThreadsARB"));
        if (max_threads) max_threads(0xFFFFFFFF);            // as many as the driver likes
    } else {
        rt_log("video: shader list: the driver cannot link in the background; the programs link when first drawn");
        warming.clear();
        warm_order.clear();
        warm_total = 0;
        return;
    }
    warm_t0 = Clock::now();
}

// once per turn of the renderer's loop: start a few, finish the ready ones
void warm_poll() {
    if (!warm_total) return;
    constexpr int RUNNING = 16, STARTS = 4;
    for (int k = 0; k < STARTS && warm_running < RUNNING && !warm_order.empty();) {
        std::string source = std::move(warm_order.front());
        warm_order.pop_front();
        auto w = warming.find(source);
        if (w == warming.end()) continue;                       // a draw took it
        w->second.l = link_start(w->second.vs, w->second.fs);
        w->second.started = true;
        ++warm_running;
        ++k;
    }
    for (auto w = warming.begin(); w != warming.end();) {
        if (!w->second.started) { ++w; continue; }
        GLint done = 0;
        glGetProgramiv(w->second.l.p, GL_COMPLETION_STATUS_KHR, &done);
        if (!done) { ++w; continue; }
        GLuint p = link_finish(w->second.l, w->second.vs, w->second.fs);
        if (p) save_program(p, w->second.hash);
        programs_by_source.emplace(w->first, p);                // where the first draw with it looks
        --warm_running;
        ++warm_done;
        w = warming.erase(w);
    }
    if (warming.empty()) {
        rt_log("video: shader list: %d of %d programs linked in the background in %.1f s", warm_done, warm_total,
               std::chrono::duration<double>(Clock::now() - warm_t0).count());
        warm_total = 0;
    }
}

// ---- draws --------------------------------------------------------------------------------------
GLuint program_for(uint8_t vflags) {
    std::string key = gx_shader_key(bp, xf, vflags);
    auto it = programs.find(key);
    if (it != programs.end()) return it->second;
    std::string vs, fs;
    gx_shader_gen(bp, xf, vflags, vs, fs);
    std::string source = vs + '\0' + fs;
    if (auto same = programs_by_source.find(source); same != programs_by_source.end()) {
        if (same->second) tls_shader_note_used(source_hash(source));
        programs.emplace(std::move(key), same->second);
        return same->second;
    }
    uint64_t hash = source_hash(source);
    // WIIKIT_PERF=1: links that hold up the frame (a scene's first sight)
    static const bool tell = std::getenv("WIIKIT_PERF") != nullptr;
    auto t0 = Clock::now();
    GLuint p = 0;
    const char* how = "linked";
    if (auto w = warming.find(source); w != warming.end()) {
        // in the shader list, not linked yet: the draw waits for the rest
        if (w->second.started) { p = link_finish(w->second.l, vs, fs); how = "waited for (listed)"; --warm_running; }
        else p = link(vs, fs);
        warming.erase(w);
        if (p) { ++cnt.linked; save_program(p, hash); }
    } else if ((p = load_program(hash))) {
        ++cnt.cached;
        ++shader_learning.runtime_binary_hits;
    } else if ((p = link(vs, fs))) {
        ++cnt.linked;
        ++shader_learning.runtime_source_links;
        save_program(p, hash);
    }
    double ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
    if (tell && ms >= 20) rt_log("video: program %llu %s in %.1f ms", (unsigned long long)cnt.programs, how, ms);
    if (p) tls_shader_note_used(hash);
    list_add(vflags, source, hash);
    programs_by_source.emplace(std::move(source), p);
    if (const char* dir = std::getenv("WIIKIT_SHADERDUMP")) {           // debugging: the sources
        std::string path = std::string(dir) + "/prog_" + std::to_string(cnt.programs) + ".glsl";
        if (FILE* f = std::fopen(path.c_str(), "w")) {
            std::fprintf(f, "%s\n// ---- fragment\n%s", vs.c_str(), fs.c_str());
            std::fclose(f);
        }
        dump_ps = true;
    }
    programs.emplace(std::move(key), p);
    ++cnt.programs;
    return p;
}

// TLS-SHADOW-AUDIT-V1: environment toggle defaults OFF.
bool tls_shadow_diag_enabled() {
    static const bool enabled = [] {
        const char* value = std::getenv("TLS_SHADOW_DIAG");
        return value && std::strcmp(value, "1") == 0;
    }();
    return enabled;
}

uint32_t used_maps() {
    uint32_t gen = bp[0x00], used = 0;
    int ntev = (int)(gen >> 10 & 15) + 1, nind = (int)(gen >> 16 & 7);
    for (int s = 0; s < ntev; ++s) {
        uint32_t t = bp[0x28 + s / 2] >> (12 * (s & 1));
        if (t & 0x40) used |= 1u << (t & 7);
    }
    for (int i = 0; i < nind && i < 4; ++i) used |= 1u << (bp[0x27] >> (6 * i) & 7);
    return used;
}

void set_ps_uniforms() {
    const PSUniforms u = tls_graphics::build_ps(bp, xf, tev_reg, tev_konst, S);
    if (dump_ps) {
        dump_ps = false;
        std::string t = "video: program " + std::to_string(cnt.programs - 1) + " uniforms:";
        for (int i = 0; i < 4; ++i) t += " reg" + std::to_string(i) + "(" + std::to_string(u.reg[i][0]) + "," + std::to_string(u.reg[i][1]) + "," + std::to_string(u.reg[i][2]) + "," + std::to_string(u.reg[i][3]) + ")";
        for (int i = 0; i < 4; ++i) t += " k" + std::to_string(i) + "(" + std::to_string(u.konst[i][0]) + "," + std::to_string(u.konst[i][1]) + "," + std::to_string(u.konst[i][2]) + "," + std::to_string(u.konst[i][3]) + ")";
        for (int i = 0; i < 8; ++i) t += " td" + std::to_string(i) + "(" + std::to_string(1 / u.texdim[i][0] / 128) + "," + std::to_string(1 / u.texdim[i][1] / 128) + "," + std::to_string(u.texdim[i][2] / 128) + "," + std::to_string(u.texdim[i][3] / 128) + ")";
        for (int i = 0; i < 4; ++i) t += " is" + std::to_string(i) + "(" + std::to_string(u.indscale[i][0]) + "," + std::to_string(u.indscale[i][1]) + ")";
        for (int i = 0; i < 6; ++i) t += " im" + std::to_string(i) + "(" + std::to_string(u.indmtx[i][0]) + "," + std::to_string(u.indmtx[i][1]) + "," + std::to_string(u.indmtx[i][2]) + "," + std::to_string(u.indmtx[i][3]) + ")";
        rt_log("%s", t.c_str());
    }
    if (ps_valid && !std::memcmp(&u, &ps_last, sizeof u)) return;
    glNamedBufferSubData(ps_ubo, 0, sizeof u, &u);
    ps_last = u;
    ps_valid = true;
}

void bind_textures() {
    static const GLint wrap[4] = {GL_CLAMP_TO_EDGE, GL_REPEAT, GL_MIRRORED_REPEAT, GL_REPEAT};
    static const GLint minf[8] = {GL_NEAREST, GL_NEAREST_MIPMAP_NEAREST, GL_NEAREST_MIPMAP_LINEAR, GL_NEAREST,
                                  GL_LINEAR, GL_LINEAR_MIPMAP_NEAREST, GL_LINEAR_MIPMAP_LINEAR, GL_LINEAR};
    uint32_t used = used_maps();
    for (int m = 0; m < 8; ++m) {
        if (!(used >> m & 1)) continue;
        GLuint name = 0;
        if (map_src[m] >> 32) {
            auto it = efb_copies.find((uint32_t)map_src[m]);
            if (it != efb_copies.end()) {
                name = it->second.name;
                static uint64_t last_frame[8] = {};
                static uint32_t last_addr[8] = {};
                if (last_frame[m] != cnt.frames || last_addr[m] != (uint32_t)map_src[m]) {
                    tls_depth_trace().record("efb_texture_bound", (uint32_t)map_src[m], m, -1,
                                             -1, -1, -1, -1, -1, bp[0xF1]);
                    last_frame[m] = cnt.frames;
                    last_addr[m] = (uint32_t)map_src[m];
                }
            }
        } else {
            auto it = texs.find((uint32_t)map_src[m]);
            if (it != texs.end()) name = it->second.name;
        }
        glBindTextureUnit(m, name);
        int off = (m & 3) + (m >= 4 ? 0x20 : 0);
        uint32_t m0 = bp[0x80 + off], m1 = bp[0x84 + off];
    // Only game textures get overrides: EFB copies can encode game effects.
    uint8_t surface = 0;
    if (!(map_src[m] >> 32) && name) {
        auto tex_it = texs.find((uint32_t)map_src[m]);
        if (tex_it != texs.end())
            surface = tex_it->second.levels > 1 ? 2 : 1;
    }

        if (!sampler_set[m] || sampler_mode[m][0] != m0 || sampler_mode[m][1] != m1 || tls_sampler_surface[m] != surface) {
            GLuint s = samplers[m];
            const auto regs = tls_graphics::sampler_registers(m0,m1);
            glSamplerParameteri(s, GL_TEXTURE_WRAP_S, wrap[regs.wrap_s]);
            glSamplerParameteri(s, GL_TEXTURE_WRAP_T, wrap[regs.wrap_t]);
            GLint mag_filter = regs.mag ? GL_LINEAR : GL_NEAREST;
    GLint min_filter = minf[regs.min];
    if (surface && tls_filter_mode() != 0) {
        mag_filter = GL_LINEAR;
        if (surface == 1) min_filter = GL_LINEAR;
        else min_filter = tls_filter_mode() == 2 ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR_MIPMAP_NEAREST;
    }
    glSamplerParameteri(s, GL_TEXTURE_MAG_FILTER, mag_filter);
            glSamplerParameteri(s, GL_TEXTURE_MIN_FILTER, min_filter);
    if (tls_anisotropy() > 1.0f) {
        // GL_EXT_texture_filter_anisotropic; the driver clamps to its maximum.
        glSamplerParameterf(s, 0x84FE, surface ? tls_anisotropy() : 1.0f);
    }
            glSamplerParameterf(s, GL_TEXTURE_LOD_BIAS, regs.bias);
            glSamplerParameterf(s, GL_TEXTURE_MIN_LOD, regs.min_lod);
            glSamplerParameterf(s, GL_TEXTURE_MAX_LOD, regs.max_lod);
            sampler_mode[m][0] = m0;
            sampler_mode[m][1] = m1;
            sampler_set[m] = true;
    tls_sampler_surface[m] = surface;
        }
        glBindSampler(m, samplers[m]);
    }
}

// TLS-SHADOW-EDGE-V1: opt-in, reversible five-sample filter for ONE proven GX
// terrain shader and ONE verified silhouette EFB source. This intentionally
// leaves gxshader.cpp, the game's EFB texture, and the normal shader cache alone.
// No generated-shader binary or shaderlist entry is overwritten.
bool tls_shadow_edge_opt_in() {
    static const bool allowed=[] {
        const char* e=std::getenv("TLS_SHADOW_EDGE");
        return e && std::strcmp(e,"1")==0;
    }();
    return allowed;
}
bool tls_shadow_edge_on=true;
int tls_shadow_edge_level=1;
constexpr float tls_shadow_edge_radii[3]={0.75f,1.25f,2.0f}; // Wii/native pixels
GLuint tls_shadow_edge_glsl=0;

GLuint tls_shadow_edge_variant(uint8_t vflags) {
    static bool failed=false;
    if (failed) return 0;
    if (tls_shadow_edge_glsl) return tls_shadow_edge_glsl;
    // Rebuild the exact live GX configuration, not a similar shaderlist entry.
    std::string vs,fs;
    gx_shader_gen(bp,xf,vflags,vs,fs);
    const std::string needle="tex = S(s3, 3, tevcoord).rgba;";
    const std::string main_marker="void main() {";
    size_t sample=fs.find(needle), main=fs.find(main_marker);
    if (sample==std::string::npos || main==std::string::npos ||
        fs.find(needle,sample+needle.size())!=std::string::npos) {
        failed=true;
        rt_log("TLS_SHADOW_EDGE_V1 FALLBACK: unexpected fragment shader structure");
        return 0;
    }
    fs.replace(sample,needle.size(),"tex = tls_shadow_edge5(s3, 3, tevcoord);");
    main=fs.find(main_marker);
    // Retain the original integer-quantized S() implementation at the centre
    // so alpha and all GX TEV stages after sampling are unchanged. The offset
    // is measured in Wii-native pixels regardless of EFB supersampling scale.
    static const char* helper=R"TLSG(
layout(location = 12) uniform float tls_shadow_radius;
ivec4 tls_shadow_edge5(sampler2D s, int map, ivec2 c) {
    ivec4 centre = S(s, map, c);
    vec2 uv = (vec2(c) + 0.5) * u_texdim[map].xy;
    vec2 texture_dimensions = vec2(textureSize(s, 0));
    // Source copy #3 has a native size of 320x224; the guard in video.cpp
    // verifies its current OpenGL dimensions before using this variant.
    float scaled_radius = tls_shadow_radius * texture_dimensions.x / 320.0;
    vec2 d = scaled_radius / texture_dimensions;
    vec3 rgb = texture(s, uv).rgb * 0.5;
    rgb += (texture(s, uv + vec2(d.x, 0.0)).rgb
          + texture(s, uv - vec2(d.x, 0.0)).rgb
          + texture(s, uv + vec2(0.0, d.y)).rgb
          + texture(s, uv - vec2(0.0, d.y)).rgb) * 0.125;
    return ivec4(ivec3(round(clamp(rgb, 0.0, 1.0) * 255.0)), centre.a);
}
)TLSG";
    fs.insert(main,helper);
    tls_shadow_edge_glsl=link(vs,fs); // Separate live GL program: no disk shader-cache writes.
    if (!tls_shadow_edge_glsl) {
        failed=true;
        rt_log("TLS_SHADOW_EDGE_V1 FALLBACK: enhanced shader failed compilation/linking");
        return 0;
    }
    rt_log("TLS_SHADOW_EDGE_V1 READY exact_GX_hash=79CF9DDD0209865E source=1038B9C0 radius=%.2f",
           tls_shadow_edge_radii[tls_shadow_edge_level]);
    return tls_shadow_edge_glsl;
}

// A VC_DRAW's pieces (each n, then n vertices), drawn with one call.
void draw(uint8_t prim, uint8_t vflags, const uint8_t* pieces, uint32_t npieces) {
    uint32_t n = 0;
    const uint8_t* vtx = pieces + 4;                           // the first vertex
    for (uint32_t i = 0, k; i < npieces; ++i) {
        std::memcpy(&k, pieces + (size_t)n * sizeof(GVtx) + 4 * i, 4);
        n += k;
    }
    uint32_t cull = bp[0x00] >> 14 & 3;
    bool tri = prim < 0xA8;
    if (tri && cull == 3) {
        tls_full_gx_trace.on_draw(prim,vflags,pieces,npieces,n,0,"CULLED_GX");
        return;
    }
    GLuint prog = program_for(vflags);
    if (!prog) {
        tls_full_gx_trace.on_draw(prim,vflags,pieces,npieces,n,0,"NO_SHADER");
        return;
    }
    ++cnt.draws;
    tls_ssao_experiment_v0::before_draw(); // capture before 2D overlays
    const GLuint tls_dof_high_override = tls_dof_high_v1::before_draw();
    // The exact GX shader is not identified by its transient OpenGL ID.
    // Require the same EFB COLOR copy #3 that the 5794 trace bound at slot 3.
    if (tls_shadow_edge_opt_in() && tls_shadow_edge_on &&
        map_src[3] == ((1ull << 32) | 0x1038B9C0ull) && (used_maps() & (1u << 3))) {
        const auto copy=efb_copies.find(0x1038B9C0u);
        if (copy!=efb_copies.end() && copy->second.name &&
            copy->second.w==320*S && copy->second.h==224*S) {
            const std::string key=gx_shader_key(bp,xf,vflags);
            uint64_t hash=14695981039346656037ull;
            for (unsigned char c:key) { hash ^= c; hash *= 1099511628211ull; }
            if (hash==0x79CF9DDD0209865Eull) {
                if (GLuint enhanced=tls_shadow_edge_variant(vflags)) {
                    prog=enhanced;
                    glProgramUniform1f(enhanced,12,tls_shadow_edge_radii[tls_shadow_edge_level]);
                }
            }
        }
    }
    // TLS-EXACT-SHADER-220-DUMP-V1: one-shot, opt-in, no shader overrides.
    // The captured F9 key, not the transient OpenGL program ID, selects the draw.
    // Generate directly from the live GX registers even for cached/preloaded programs.
    static const bool tls_dump_220_enabled = [] {
        const char* e = std::getenv("TLS_EXACT_SHADER220_DUMP");
        return e && std::strcmp(e, "1") == 0;
    }();
    static bool tls_dump_220_complete = false;
    if (tls_dump_220_enabled && !tls_dump_220_complete) {
        const std::string live_key = gx_shader_key(bp, xf, vflags);
        uint64_t live_hash = 14695981039346656037ull;
        for (unsigned char c : live_key) { live_hash ^= c; live_hash *= 1099511628211ull; }
        if (live_hash == 0x79CF9DDD0209865Eull) {
            std::string vert, frag;
            gx_shader_gen(bp, xf, vflags, vert, frag);
            GxShaderReg regs[GX_SHADER_REGS_MAX];
            const std::string regline = list_line(regs, gx_shader_regs(bp, xf, vflags, regs));
            const char* setting = std::getenv("TLS_EXACT_SHADER220_DIR");
            const std::filesystem::path output_dir = (setting && *setting)
                ? std::filesystem::path(setting) : std::filesystem::path("tls_shader220_exact");
            std::error_code ec;
            std::filesystem::create_directories(output_dir, ec);
            auto write = [&](const char* filename, const std::string& contents) -> bool {
                FILE* f = std::fopen((output_dir / filename).string().c_str(), "wb");
                if (!f) return false;
                const bool ok = std::fwrite(contents.data(), 1, contents.size(), f) == contents.size()
                    && std::fflush(f) == 0;
                const int close_ok = std::fclose(f);
                return ok && close_ok == 0;
            };
            const bool ok = !ec
                && write("exact_220.frag", frag)
                && write("exact_220.vert", vert)
                && write("exact_220.gxregs.txt", regline + "\n");
            if (ok) {
                tls_dump_220_complete = true;
                rt_log("TLS_EXACT_SHADER220_DUMP COMPLETE frame=%llu draw=%llu GL_program=%u GX_hash=%016llX folder=%s",
                    (unsigned long long)cnt.frames, (unsigned long long)cnt.draws,
                    (unsigned)prog, (unsigned long long)live_hash, output_dir.string().c_str());
            } else {
                // Do not retry filesystem writes every draw; this is debugging only.
                tls_dump_220_complete = true;
                rt_log("TLS_EXACT_SHADER220_DUMP FAILED folder=%s ec=%d",
                    output_dir.string().c_str(), ec.value());
            }
        }
    }
    // TLS-SHADOW-AUDIT-V1: observational only. Never changes GL/GX state.
    // The candidate flag is deliberately broad; it is NOT proof of a shadow.
    if (tls_shadow_diag_enabled() && cnt.frames < 900) {
        static uint64_t last_frame = ~uint64_t(0);
        static uint64_t total = 0, blended = 0, no_zwrite = 0, candidates = 0;
        static unsigned logged = 0;
        if (last_frame != cnt.frames) {
            if (last_frame != ~uint64_t(0) &&
                (cnt.frames % 120 == 0 || cnt.frames >= 899))
                rt_log("TLS_SHADOW_AUDIT summary frame=%llu draws=%llu blended=%llu zwrite_off=%llu candidates=%llu samples=%u",
                    (unsigned long long)cnt.frames, (unsigned long long)total,
                    (unsigned long long)blended, (unsigned long long)no_zwrite,
                    (unsigned long long)candidates, logged);
            last_frame = cnt.frames;
        }
        ++total;
        const uint32_t sd_z = bp[0x40], sd_blend = bp[0x41];
        const bool sd_alpha = (sd_blend & 1) != 0;
        const bool sd_no_zwrite = (sd_z & 0x10) == 0;
        if (sd_alpha) ++blended;
        if (sd_no_zwrite) ++no_zwrite;
        const uint32_t sd_used = used_maps();
        // A transparent draw with depth writes disabled is one common projected-
        // shadow signature, but decals, particles, UI, and bloom can look alike.
        const bool sd_candidate = sd_alpha && sd_no_zwrite && (sd_used != 0);
        if (sd_candidate) ++candidates;
        // Keep logging bounded so lengthy gameplay doesn't create huge logs.
        // A small noncandidate control group helps detect opaque shadow techniques.
        if (logged < 500 && (sd_candidate || (total <= 80))) {
            ++logged;
            rt_log("TLS_SHADOW_AUDIT draw frame=%llu id=%llu candidate=%d prim=%02X verts=%u pieces=%u vflags=%02X z=%06X blend=%06X pixel=%06X tev=%06X maps=%02X fog=%06X",
                (unsigned long long)cnt.frames, (unsigned long long)cnt.draws,
                sd_candidate ? 1 : 0, prim, n, npieces, vflags, sd_z, sd_blend,
                bp[0x43], bp[0x00], sd_used, bp[0xF1]);
            for (int sd_m = 0; sd_m < 8; ++sd_m) {
                if (!(sd_used & (1u << sd_m))) continue;
                const bool sd_efb = (map_src[sd_m] >> 32) != 0;
                const uint32_t sd_id = (uint32_t)map_src[sd_m];
                const auto& sd_table = sd_efb ? efb_copies : texs;
                auto sd_it = sd_table.find(sd_id);
                const int sd_w = sd_it == sd_table.end() ? 0 : sd_it->second.w;
                const int sd_h = sd_it == sd_table.end() ? 0 : sd_it->second.h;
                const int sd_levels = sd_it == sd_table.end() ? 0 : sd_it->second.levels;
                const int sd_off = (sd_m & 3) + (sd_m >= 4 ? 0x20 : 0);
                rt_log("TLS_SHADOW_AUDIT tex frame=%llu id=%llu slot=%d kind=%s source=%08X size=%dx%d levels=%d mode0=%06X mode1=%06X",
                    (unsigned long long)cnt.frames, (unsigned long long)cnt.draws,
                    sd_m, sd_efb ? "EFB" : "game", sd_id, sd_w, sd_h,
                    sd_levels, bp[0x80 + sd_off], bp[0x84 + sd_off]);
            }
        }
    }
    GLuint tls_bloom_override=0;
    int tls_bloom_override_slot=-1;
    const int tls_bloom_setting=tls_bloom_mode();
    tls_bloom_probe.observe(tls_bloom_setting);
    tls_bloom_lineage.report(tls_bloom_setting);
    if (tls_bloom_setting && bp[0x41]==0x003139) {
        uint32_t maps=used_maps();
        for (int m=0;m<8;++m) {
            if (!(maps>>m&1) || !(map_src[m]>>32)) continue;
            auto it=efb_copies.find((uint32_t)map_src[m]);
            if (it==efb_copies.end() || !it->second.name || it->second.w!=80*S || it->second.h!=56*S) continue;
            const bool verified=tls_bloom_lineage.final_match(m);
            tls_bloom_lineage.note_candidate(m,verified);
            if (verified) {
                tls_bloom_override=tls_bloom_prepare(it->second.name,tls_bloom_setting);
                if (tls_bloom_override) tls_bloom_override_slot=m;
            }
            break;
        }
    }
    glBindFramebuffer(GL_FRAMEBUFFER, tls_msaa_v1::draw_fbo());
    glUseProgram(prog);

    int offx = s10(bp[0x59]) * 2, offy = s10(bp[0x59] >> 10) * 2;
    float wd = std::fabs(fx(0x101A)), ht = std::fabs(fx(0x101B));
    glViewportIndexedf(0, (fx(0x101D) - wd - (float)offx) * (float)S, (fx(0x101E) - ht - (float)offy) * (float)S,
                       2 * wd * (float)S, 2 * ht * (float)S);
    int sx0 = (int)(bp[0x20] >> 12 & 0x7FF) - offx, sy0 = (int)(bp[0x20] & 0x7FF) - offy;
    int sx1 = (int)(bp[0x21] >> 12 & 0x7FF) - offx + 1, sy1 = (int)(bp[0x21] & 0x7FF) - offy + 1;
    sx0 = std::max(sx0, 0); sy0 = std::max(sy0, 0); sx1 = std::min(sx1, EFB_W); sy1 = std::min(sy1, EFB_H);
    if (sx1 <= sx0 || sy1 <= sy0) { tls_bloom_lineage.on_draw(0); tls_bloom_lineage.pending_stage=0; return; }
    glEnable(GL_SCISSOR_TEST);
    glScissor(sx0 * S, sy0 * S, (sx1 - sx0) * S, (sy1 - sy0) * S);

    static const GLenum zf[8] = {GL_NEVER, GL_LESS, GL_EQUAL, GL_LEQUAL, GL_GREATER, GL_NOTEQUAL, GL_GEQUAL, GL_ALWAYS};
    uint32_t zm = bp[0x40];
    const auto depth = tls_graphics::depth_state(zm);
    if (depth.test) { glEnable(GL_DEPTH_TEST); glDepthFunc(zf[depth.compare]); }
    else glDisable(GL_DEPTH_TEST);
    glDepthMask(depth.write);

    uint32_t cm = bp[0x41];
    bool has_alpha = (bp[0x43] & 7) == 1;
    const auto blend = tls_graphics::blend_state(cm, has_alpha);
    glColorMask(blend.rgb, blend.rgb, blend.rgb, blend.alpha);
    if (blend.blend) {
        glDisable(GL_COLOR_LOGIC_OP);
        glEnable(GL_BLEND);
        // Same OpenGL mappings as the legacy draw path. Do not collapse source-1 here.
        static const GLenum factors[] = {GL_ZERO,GL_ONE,GL_DST_COLOR,GL_ONE_MINUS_DST_COLOR,
            GL_SRC_COLOR,GL_ONE_MINUS_SRC_COLOR,GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA,
            GL_DST_ALPHA,GL_ONE_MINUS_DST_ALPHA,GL_SRC1_COLOR,GL_ONE_MINUS_SRC1_COLOR,
            GL_SRC1_ALPHA,GL_ONE_MINUS_SRC1_ALPHA};
        glBlendEquation(blend.subtract ? GL_FUNC_REVERSE_SUBTRACT : GL_FUNC_ADD);
        GLenum sf=factors[static_cast<unsigned>(blend.src)], df=factors[static_cast<unsigned>(blend.dst)];
        glBlendFuncSeparate(sf, df, sf, df);
    } else if (blend.logic) {
        static const GLenum lo[16] = {GL_CLEAR, GL_AND, GL_AND_REVERSE, GL_COPY, GL_AND_INVERTED, GL_NOOP,
                                      GL_XOR, GL_OR, GL_NOR, GL_EQUIV, GL_INVERT, GL_OR_REVERSE,
                                      GL_COPY_INVERTED, GL_OR_INVERTED, GL_NAND, GL_SET};
        glDisable(GL_BLEND);
        glEnable(GL_COLOR_LOGIC_OP);
        glLogicOp(lo[blend.logic_op]);
    } else {
        glDisable(GL_BLEND);
        glDisable(GL_COLOR_LOGIC_OP);
    }
    // GX's front faces are clockwise on screen: counter-clockwise for GL,
    // whose y runs the other way over the same rows
    if (tri && cull) { glEnable(GL_CULL_FACE); glCullFace(cull == 1 ? GL_BACK : GL_FRONT); }
    else glDisable(GL_CULL_FACE);

    if (xf_lo < xf_hi) {
        glNamedBufferSubData(xf_ubo, xf_lo * 4, (xf_hi - xf_lo) * 4, &xf[xf_lo]);
        xf_lo = 0x1058;
        xf_hi = 0;
    }
    set_ps_uniforms();
    bind_textures();
    if (tls_dof_high_override) {
        glBindTextureUnit(2, tls_dof_high_override);
        glBindSampler(2, 0); // private RGBA8 blur; only this verified composite draw
    }
    if (tls_bloom_override_slot>=0) {
        glBindTextureUnit(tls_bloom_override_slot,tls_bloom_override);
        glBindSampler(tls_bloom_override_slot,0); // Linear RGBA8 upsample, not Wii EFB sampler
        if (tls_bloom_visual_probe() && tls_bloom_probe_replacements==1)
            rt_log("video: TLS bloom OUTPUT probe bound texture=%u slot=%d for guarded GX draw=%llu",tls_bloom_override,tls_bloom_override_slot,(unsigned long long)cnt.draws);
    }

    if (efb_dumping() && std::getenv("WIIKIT_DRAWLOG")) {         // debugging: where each draw lands
        static FILE* lf = std::fopen("drawlog.txt", "w");
        const GVtx& v0 = *reinterpret_cast<const GVtx*>(vtx);
        uint32_t pm = v0.mtx[0] * 4u;
        float pos[3];
        for (int r = 0; r < 3; ++r)
            pos[r] = fx(pm + r * 4) * v0.pos[0] + fx(pm + r * 4 + 1) * v0.pos[1] + fx(pm + r * 4 + 2) * v0.pos[2] + fx(pm + r * 4 + 3);
        float c[4];
        if (xf[0x1026] == 0) { c[0] = fx(0x1020) * pos[0] + fx(0x1021) * pos[2]; c[1] = fx(0x1022) * pos[1] + fx(0x1023) * pos[2];
                               c[2] = fx(0x1024) * pos[2] + fx(0x1025); c[3] = -pos[2]; }
        else { c[0] = fx(0x1020) * pos[0] + fx(0x1021); c[1] = fx(0x1022) * pos[1] + fx(0x1023);
               c[2] = fx(0x1024) * pos[2] + fx(0x1025); c[3] = 1; }
        std::fprintf(lf, "%ld prim %02X n %u zm %X cm %X pix %X at %X ztex %X fog %X | vp %g %g %g %g %g %g | proj%u %g %g %g %g %g %g | "
                     "mtx %u obj %g %g %g eye %g %g %g ndc %g %g w %g | tev %u chans %u\n",
                     (long)cnt.draws, prim, n, bp[0x40], bp[0x41], bp[0x43], bp[0xF3], bp[0xF4], bp[0xF1],
                     fx(0x101A), fx(0x101B), fx(0x101C), fx(0x101D), fx(0x101E), fx(0x101F),
                     xf[0x1026], fx(0x1020), fx(0x1021), fx(0x1022), fx(0x1023), fx(0x1024), fx(0x1025),
                     v0.mtx[0], v0.pos[0], v0.pos[1], v0.pos[2], pos[0], pos[1], pos[2], c[0] / c[3], c[1] / c[3], c[3],
                     (bp[0x00] >> 10 & 15) + 1, xf[0x1009] & 3);
    }
    size_t bytes = (size_t)n * sizeof(GVtx);
    // a draw never straddles two quarters; offsets stay whole vertices
    size_t q = vbo_off / VBO_QUARTER;
    if ((vbo_off + bytes - 1) / VBO_QUARTER != q) {          // on to the next quarter: fence this one
        vbo_fence[q] = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
        q = (q + 1) % 4;
        vbo_off = (q * VBO_QUARTER + sizeof(GVtx) - 1) / sizeof(GVtx) * sizeof(GVtx);
        if (vbo_fence[q]) {
            glClientWaitSync(vbo_fence[q], GL_SYNC_FLUSH_COMMANDS_BIT, 1000000000ull);
            glDeleteSync(vbo_fence[q]);
            vbo_fence[q] = nullptr;
        }
    }
    GLint base = (GLint)(vbo_off / sizeof(GVtx));
    static std::vector<GLint> firsts;
    static std::vector<GLsizei> counts;
    static std::vector<const void*> offsets;
    firsts.clear();
    counts.clear();
    for (uint32_t i = 0, at = 0, k; i < npieces; ++i) {       // the pieces' vertices, one after another
        std::memcpy(&k, pieces, 4);
        std::memcpy(vbo_ptr + vbo_off + (size_t)at * sizeof(GVtx), pieces + 4, (size_t)k * sizeof(GVtx));
        firsts.push_back(base + (GLint)at);
        counts.push_back((GLsizei)k);
        pieces += 4 + (size_t)k * sizeof(GVtx);
        at += k;
    }
    vbo_off += bytes;
    // Narrow, frame-relative probe. Off unless explicitly selected in PowerShell.
    // In mode 1, all draws still happen; mode 2 skips only a verified sequence.
    const bool tls_shadow_skip_v3 = tls_shadow_early_v3.on_draw(prim,vflags,npieces);
    // TLS-SHADOW-ISOLATE-V2: opt-in test, OFF by default. This is NOT a confirmed shadow pass.
    // Uses a combined EFB address, GX state, texture slot and GL program signature
    // observed in both F9 captures. Never change save data, shaders or bloom.
    static const bool tls_shadow_isolate_v2 = []() {
        const char* e = std::getenv("TLS_SHADOW_ISOLATE_V2");
        return e && std::strcmp(e, "1") == 0;
    }();
    bool tls_shadow_skip_v2 = false;
    if (tls_shadow_isolate_v2 && prog == 221 && bp[0x40] == 0x000017 &&
        bp[0x41] == 0x00F4B8 && (used_maps() & (1u << 3)) &&
        (map_src[3] >> 32) && (uint32_t)map_src[3] == 0x105357E0u) {
        tls_shadow_skip_v2 = true;
        static unsigned tls_shadow_skipped_v2 = 0;
        ++tls_shadow_skipped_v2;
        if (tls_shadow_skipped_v2 <= 5 || tls_shadow_skipped_v2 % 1000 == 0)
            rt_log("TLS_SHADOW_ISOLATE_V2 skipped draw=%llu shader=%u count=%u",
                   (unsigned long long)cnt.draws, (unsigned)prog, tls_shadow_skipped_v2);
    }
    tls_full_gx_trace.on_draw(prim,vflags,
        // Save the original pointer: `pieces` above has been advanced by
        // VBO upload. `vtx` points at vertex 0, hence the count is 4 bytes back.
        vtx-4,npieces,n,prog,
        tls_shadow_skip_v2 ? "SKIPPED_V2" :
        tls_shadow_skip_v3 ? "SKIPPED_V3" : "SUBMITTED");
    GLenum mode;
    switch (prim) {
    case 0x80: case 0x88:                                      // quads: a static index buffer of their triangles
        for (GLsizei& k : counts) k = k / 4 * 6;
        offsets.assign(npieces, nullptr);
        if (!tls_shadow_skip_v2 && !tls_shadow_skip_v3) {
            if (npieces == 1) glDrawElementsBaseVertex(GL_TRIANGLES, counts[0], GL_UNSIGNED_INT, nullptr, base);
            else glMultiDrawElementsBaseVertex(GL_TRIANGLES, counts.data(), GL_UNSIGNED_INT, offsets.data(),
                                               (GLsizei)npieces, firsts.data());
        }
        mode = 0;
        break;
    case 0x90: mode = GL_TRIANGLES; break;
    case 0x98: mode = GL_TRIANGLE_STRIP; break;
    case 0xA0: mode = GL_TRIANGLE_FAN; break;
    case 0xA8: mode = GL_LINES; break;
    case 0xB0: mode = GL_LINE_STRIP; break;
    default: mode = GL_POINTS; break;
    }
    if (!tls_shadow_skip_v2 && !tls_shadow_skip_v3 && mode && npieces == 1) glDrawArrays(mode, base, counts[0]);
    else if (!tls_shadow_skip_v2 && !tls_shadow_skip_v3 && mode) glMultiDrawArrays(mode, firsts.data(), counts.data(), (GLsizei)npieces);
    tls_selfshadow_v1::capture(prim,vflags,vtx-4,npieces);
    if (!tls_shadow_skip_v2 && !tls_shadow_skip_v3) tls_pixel_history.snapshot(1);
    tls_bloom_lineage.on_draw(tls_bloom_setting);
    if (tls_capture.active) {
        tls_capture.record_draw(prog);
        tls_capture.log("draw",0,(int)prim,(int)npieces,(int)vflags,bp[0xF1]);
        for (int m=0;m<8;++m) if (used_maps() >> m & 1)
            tls_capture.log("texture_slot",(uint32_t)map_src[m],m,0,0,(uint32_t)(map_src[m]>>32));
        // Draw metadata is still logged for ALL draws, but no per-draw PNG is saved.
        // This reserves the image/file budget for every EFB copy and the final XFB.
    }
    if (efb_dump_every && efb_dumping()) {
        static long k = 0;
        if (++k % efb_dump_every == 0) {
            char tag[32];
            std::snprintf(tag, sizeof tag, "draw%05ld", k);
            efb_dump(tag);
        }
    }
}

// ---- the record -----------------------------------------------------------------------------------
template <class T> T rd(const uint8_t*& p) { T v; std::memcpy(&v, p, sizeof v); p += sizeof v; return v; }

// The EFB at its native size: the pixel at each native position's top-left
// sample of the scaled EFB (rows from the top, as the EFB copies read it).
void efb_readback() {
    const tls_graphics::EfbGeometry geometry(S);
    tls_msaa_v1::resolve();
    int W = EFB_W * S, H = EFB_H * S;
    std::vector<uint8_t> px((size_t)W * H * 4);
    std::vector<float> dz((size_t)W * H);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, efb_fbo);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    glReadPixels(0, 0, W, H, GL_DEPTH_COMPONENT, GL_FLOAT, dz.data());
    std::lock_guard<std::mutex> lk(rb_mx);
    rb_argb->resize((size_t)EFB_W * EFB_H);
    rb_z->resize((size_t)EFB_W * EFB_H);
    for (int y = 0; y < EFB_H; ++y)
        for (int x = 0; x < EFB_W; ++x) {
            size_t s = geometry.guest_sample(x,y,W), d = (size_t)y * EFB_W + x;
            const uint8_t* c = &px[s * 4];
            (*rb_argb)[d] = (uint32_t)c[3] << 24 | (uint32_t)c[0] << 16 | (uint32_t)c[1] << 8 | c[2];
            (*rb_z)[d] = (uint32_t)(std::clamp(dz[s], 0.0f, 1.0f) * 16777215.0f);
        }
    rb_ready = true;
    rb_cv.notify_all();
}

// An EFB copy to texture at its native size: the top-left sample of each
// native pixel of the scaled copy (rows from the top, as it was copied).
void copy_readback(uint32_t addr) {
    const tls_graphics::EfbGeometry geometry(S);
    std::lock_guard<std::mutex> lk(rb_mx);
    rb_rgba->assign((size_t)rb_w * rb_h * 4, 0);
    auto it = efb_copies.find(addr);
    if (it != efb_copies.end() && it->second.name) {
        const Tex& t = it->second;
        std::vector<uint8_t> px((size_t)t.w * t.h * 4);
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glGetTextureImage(t.name, 0, GL_RGBA, GL_UNSIGNED_BYTE, (GLsizei)px.size(), px.data());
        for (int y = 0; y < rb_h && y * S < t.h; ++y)
            for (int x = 0; x < rb_w && x * S < t.w; ++x)
                std::memcpy(&(*rb_rgba)[((size_t)y * rb_w + x) * 4], &px[geometry.guest_sample(x,y,t.w) * 4], 4);
    }
    rb_ready = true;
    rb_cv.notify_all();
}

void exec(const std::vector<uint8_t>& data) {
    static uint64_t trace_chunks_seen=0;
    const uint64_t this_chunk=++trace_chunks_seen;
    const uint8_t* p = data.data();
    const uint8_t* end = p + data.size();
    while (p < end) {
        if(tls_full_gx_trace.active) {
            tls_full_gx_trace.chunk_id=this_chunk;
            tls_full_gx_trace.chunk_offset=(uint64_t)(p-data.data());
        }
        switch (*p++) {
        case VC_BP: { uint32_t word = rd<uint32_t>(p); bp_set(word); tls_vk_live::bp(word); break; }
        case VC_XF: {
            uint16_t a = rd<uint16_t>(p), n = rd<uint16_t>(p);
            tls_vk_live::xf(a, n, p);
            std::memcpy(&xf[a], p, 4u * n);
            p += 4u * n;
            xf_lo = std::min<uint32_t>(xf_lo, a);
            xf_hi = std::max<uint32_t>(xf_hi, a + n);
            break;
        }
        case VC_DRAW: {
            uint8_t prim = rd<uint8_t>(p), fl = rd<uint8_t>(p);
            uint32_t pieces = rd<uint32_t>(p);
            tls_vk_live::draw(prim, fl, p, pieces, used_maps());
            draw(prim, fl, p, pieces);
            for (uint32_t i = 0; i < pieces; ++i) {
                uint32_t n = rd<uint32_t>(p);
                p += (size_t)n * sizeof(GVtx);
            }
            break;
        }
        case VC_TEXUP: {
            uint8_t m = rd<uint8_t>(p);
            uint32_t id = rd<uint32_t>(p);
            int w = rd<uint16_t>(p), h = rd<uint16_t>(p), levels = rd<uint8_t>(p);
            const uint8_t* const decoded_rgba = p;
            const size_t base_bytes = (size_t)w * (size_t)h * 4u;
            Tex& t = texs[id];
            ensure_tex(t, w, h, levels);
            for (int l = 0; l < levels; ++l) {
                int lw = tls_graphics::mip_extent(w,l), lh = tls_graphics::mip_extent(h,l);
                glTextureSubImage2D(t.name, l, 0, 0, lw, lh, GL_RGBA, GL_UNSIGNED_BYTE, p);
                p += (size_t)lw * lh * 4;
            }
            map_src[m] = id;
            tls_vk_live::texup(m, id, (uint16_t)w, (uint16_t)h, (uint8_t)levels,
                               decoded_rgba, base_bytes);
            break;
        }
        case VC_TEXBIND: { uint8_t m = rd<uint8_t>(p); uint32_t id = rd<uint32_t>(p); map_src[m] = id; tls_vk_live::texbind(m, id); break; }
        case VC_TEXEFB: { uint8_t m = rd<uint8_t>(p); uint32_t addr = rd<uint32_t>(p);
            map_src[m] = (1ull << 32) | addr; tls_vk_live::texefb(m, addr); break; }
        case VC_FRAME: tls_vk_live::frame(); break;
        case VC_THP_FRAME: tls_selfshadow_v1::mark_thp_frame(); tls_ssao_experiment_v0::mark_thp_frame(); break; // THP protection
        case VC_DRAWDONE: gx_draw_done_reached(); break;
        default: rt_die("video: bad record byte %02X", p[-1]);
        }
    }
}

// ---- presenting -----------------------------------------------------------------------------------
uint32_t crc_table[256];
uint32_t crc32(const uint8_t* p, size_t n, uint32_t c = 0xFFFFFFFFu) {
    if (!crc_table[1])
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t k = i;
            for (int j = 0; j < 8; ++j) k = k & 1 ? 0xEDB88320u ^ (k >> 1) : k >> 1;
            crc_table[i] = k;
        }
    for (size_t i = 0; i < n; ++i) c = crc_table[(c ^ p[i]) & 255] ^ (c >> 8);
    return c;
}

}  // namespace

// a PNG with stored (uncompressed) deflate blocks
void write_png(const std::string& path, int w, int h, const uint8_t* rgba) {
    std::vector<uint8_t> raw;
    for (int y = 0; y < h; ++y) {
        raw.push_back(0);
        raw.insert(raw.end(), rgba + (size_t)y * w * 4, rgba + (size_t)(y + 1) * w * 4);
    }
    std::vector<uint8_t> z = {0x78, 0x01};
    uint32_t a = 1, b = 0;
    for (uint8_t c : raw) { a = (a + c) % 65521; b = (b + a) % 65521; }
    for (size_t off = 0; off < raw.size() || off == 0;) {
        size_t n = std::min<size_t>(65535, raw.size() - off);
        z.push_back(off + n == raw.size() ? 1 : 0);
        z.push_back((uint8_t)n); z.push_back((uint8_t)(n >> 8));
        z.push_back((uint8_t)~n); z.push_back((uint8_t)(~n >> 8));
        z.insert(z.end(), raw.begin() + (ptrdiff_t)off, raw.begin() + (ptrdiff_t)(off + n));
        off += n;
        if (off == raw.size()) break;
    }
    uint32_t ad = b << 16 | a;
    for (int i = 3; i >= 0; --i) z.push_back((uint8_t)(ad >> (8 * i)));
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return;
    auto be = [&](uint32_t v) { uint8_t t[4] = {(uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v};
                                std::fwrite(t, 1, 4, f); };
    auto chunk = [&](const char* type, const std::vector<uint8_t>& d) {
        be((uint32_t)d.size());
        std::vector<uint8_t> td(type, type + 4);
        td.insert(td.end(), d.begin(), d.end());
        std::fwrite(td.data(), 1, td.size(), f);
        be(crc32(td.data(), td.size()) ^ 0xFFFFFFFFu);
    };
    std::fwrite("\x89PNG\r\n\x1a\n", 1, 8, f);
    std::vector<uint8_t> ihdr = {(uint8_t)(w >> 24), (uint8_t)(w >> 16), (uint8_t)(w >> 8), (uint8_t)w,
                                 (uint8_t)(h >> 24), (uint8_t)(h >> 16), (uint8_t)(h >> 8), (uint8_t)h,
                                 8, 6, 0, 0, 0};
    chunk("IHDR", ihdr);
    chunk("IDAT", z);
    chunk("IEND", {});
    std::fclose(f);
}

namespace {

// Where the picture sits in a window of w x h (pixels or window units): the
// TV's screen, 4:3 or 16:9 as SYSCONF says, as large as the window allows and
// centred; of its 480 lines (NTSC) VI scans the XFB out over its active ones,
// centred too (360 for a game letterboxing 16:9 on a 4:3 screen).
struct Rect { float x, y, w, h; };
Rect picture_rect(float w, float h) {
    float aspect = opt.widescreen ? 16.0f / 9 : 4.0f / 3;
    float sw = w, sh = w / aspect;
    if (sh > h) { sh = h; sw = h * aspect; }
    float ph = sh * (float)std::min<uint32_t>(vi_lines.load(), 480) / 480;
    return {(w - sw) / 2, (h - ph) / 2, sw, ph};
}

// The Wii Remote on the mouse and the keyboard. The mouse over the picture
// is the pointer; the buttons come from a key file (--keys, keys.txt next to
// the extracted disc by default), written with the defaults when there is
// none. Home has no key: Esc opens the port's own menu (video_run) instead
// of the Wii's; F11 and Alt+Enter switch fullscreen. The file's
// [Classic Controller] section does the same for the Classic Controller
// (video_classic); a file without one takes the defaults' for it.
// a key or a mouse button (mask); drag: only while the mouse moves fast with the button held;
// classic: bits are the Classic's (KPAD's bits, and the sticks' directions from kStick)
struct Binding { SDL_Scancode key; uint32_t mouse; uint32_t bits; bool shake; bool drag; bool classic; };
// not Remote buttons: the Remote raised, pointing up (PadState::tilt)
constexpr uint32_t kRaisePlus = 1u << 24, kRaiseMinus = 1u << 25;
constexpr uint32_t kWalk = 1u << 26;                // the Nunchuk's stick at half its travel
// the Classic's buttons (KPAD_CL_*), and its sticks pushed to the full by a key
enum : uint32_t { CL_UP = 0x0001, CL_LEFT = 0x0002, CL_ZR = 0x0004, CL_X = 0x0008, CL_A = 0x0010,
                  CL_Y = 0x0020, CL_B = 0x0040, CL_ZL = 0x0080, CL_R = 0x0200, CL_PLUS = 0x0400,
                  CL_HOME = 0x0800, CL_MINUS = 0x1000, CL_L = 0x2000, CL_DOWN = 0x4000, CL_RIGHT = 0x8000 };
constexpr uint32_t kStick = 1u << 16;               // L up, down, left, right, then R's: kStick << 0..7
std::vector<Binding> bindings;
int keys_input = INPUT_MODE_AUTO;                        // the key file's Input
bool face_by_label = false;                         // the key file's Face Buttons = Label
float dead_zone = 0.15f;                            // the key file's Dead Zone: of the sticks' travel, radial

const char* DEFAULT_KEYS =
    "# wiiboot's keys: each Wii Remote button, then the keys and mouse buttons that press it.\n"
    "# Keys by SDL's names (https://wiki.libsdl.org/SDL3/SDL_Scancode): A..Z, 0..9, Return,\n"
    "# Space, Tab, Backspace, Left Shift, Up, Down, Left, Right, Keypad Enter, F1..F10...\n"
    "# Mouse buttons: Mouse Left, Mouse Right, Mouse Middle, Mouse X1, Mouse X2; Drag Left, Drag Right,\n"
    "# Drag Middle: the button held and the mouse moving fast (a swing: Shake = Drag Left).\n"
    "# Fixed: Esc (the pause box), F11 and Alt+Enter (fullscreen), F12 (trace a frame's GX commands). Delete the file for the defaults.\n"
    "A     = Return, Keypad Enter, Mouse Left\n"
    "B     = Backspace, Mouse Right\n"
    "Up    = W, Up\n"
    "Down  = S, Down\n"
    "Left  = A, Left\n"
    "Right = D, Right\n"
    "Plus  = Tab\n"
    "Minus = Q\n"
    "1     = 1\n"
    "2     = 2\n"
    "Shake = Space, Mouse Middle\n"
    "\n"
    "[Classic Controller]\n"
    "# For a game that plays with the Classic Controller: its buttons and sticks on keys and mouse buttons.\n"
    "# A gamepad is a Classic Controller too, on the channels in the order the pads are plugged in. Channel 1\n"
    "# takes the keys, the mouse and the first pad at once (Input = Pad or Keyboard: only one of them;\n"
    "# wiiboot --input says the same).\n"
    "# The pad: its triggers are ZL and ZR, its shoulders L and R, Start +, Back -, its guide button Home.\n"
    "# Face Buttons = Position: the right one is A, the bottom one B, the top one X, the left one Y (the\n"
    "# Classic's own layout); Label: the button labelled A (Cross) is A, B (Circle) B, X (Square) X, Y (Triangle) Y.\n"
    "# Dead Zone: how far the pad's sticks move before they count, of their travel.\n"
    "Input        = Auto\n"
    "Face Buttons = Position\n"
    "Dead Zone    = 0.15\n"
    "A     = Return, Space\n"
    "B     = Backspace, C\n"
    "X     = R\n"
    "Y     = F\n"
    "L     = Left Shift\n"
    "R     = E\n"
    "ZL    = Mouse Right\n"
    "ZR    = Mouse Left\n"
    "Plus  = Tab\n"
    "Minus = Q\n"
    "Home  = H\n"
    "Up    = Up\n"
    "Down  = Down\n"
    "Left  = Left\n"
    "Right = Right\n"
    "Left Stick Up    = W\n"
    "Left Stick Down  = S\n"
    "Left Stick Left  = A\n"
    "Left Stick Right = D\n"
    "Right Stick Up    =\n"
    "Right Stick Down  =\n"
    "Right Stick Left  =\n"
    "Right Stick Right =\n";

std::string trim(const std::string& t) {
    size_t a = t.find_first_not_of(" \t\r"), b = t.find_last_not_of(" \t\r");
    return a == std::string::npos ? std::string() : t.substr(a, b - a + 1);
}

// The bindings of a key file's text: the Remote's lines (before any section,
// or under [Wii Remote]) if remote, the [Classic Controller] section's if
// classic. True if the text has a Classic section.
bool parse_keys(const std::string& text, const std::string& path, bool remote, bool classic) {
    struct Btn { const char* name; uint32_t bits; };
    static const Btn buttons[] = {{"A", 0x0800}, {"B", 0x0400}, {"Up", 0x0008}, {"Down", 0x0004},
                                  {"Left", 0x0001}, {"Right", 0x0002}, {"Plus", 0x0010}, {"Minus", 0x1000},
                                  {"1", 0x0200}, {"2", 0x0100}, {"Shake", 0},
                                  {"Raise", kRaisePlus}, {"Raise Alt", kRaiseMinus},
                                  {"C", 0x4000}, {"Z", 0x2000},                  // the Nunchuk's
                                  {"Stick Up", kStick << 0}, {"Stick Down", kStick << 1},
                                  {"Stick Left", kStick << 2}, {"Stick Right", kStick << 3}, {"Walk", kWalk}};
    static const Btn cl_buttons[] = {{"A", CL_A}, {"B", CL_B}, {"X", CL_X}, {"Y", CL_Y}, {"L", CL_L}, {"R", CL_R},
                                     {"ZL", CL_ZL}, {"ZR", CL_ZR}, {"Plus", CL_PLUS}, {"Minus", CL_MINUS},
                                     {"Home", CL_HOME}, {"Up", CL_UP}, {"Down", CL_DOWN}, {"Left", CL_LEFT},
                                     {"Right", CL_RIGHT},
                                     {"Left Stick Up", kStick << 0}, {"Left Stick Down", kStick << 1},
                                     {"Left Stick Left", kStick << 2}, {"Left Stick Right", kStick << 3},
                                     {"Right Stick Up", kStick << 4}, {"Right Stick Down", kStick << 5},
                                     {"Right Stick Left", kStick << 6}, {"Right Stick Right", kStick << 7}};
    static const Btn mice[] = {{"Mouse Left", SDL_BUTTON_LMASK}, {"Mouse Right", SDL_BUTTON_RMASK},
                               {"Mouse Middle", SDL_BUTTON_MMASK}, {"Mouse X1", SDL_BUTTON_X1MASK},
                               {"Mouse X2", SDL_BUTTON_X2MASK}};
    bool in_classic = false, has_classic = false;
    size_t start = 0;
    for (int line = 1; start < text.size(); ++line) {
        size_t end = text.find('\n', start);
        if (end == std::string::npos) end = text.size();
        std::string l = trim(text.substr(start, end - start));
        start = end + 1;
        if (l.empty() || l[0] == '#') continue;
        if (l[0] == '[') {
            std::string sec = trim(l.substr(1, l.find(']') - 1));
            in_classic = SDL_strcasecmp(sec.c_str(), "Classic Controller") == 0 || SDL_strcasecmp(sec.c_str(), "Classic") == 0;
            has_classic |= in_classic;
            if (!in_classic && SDL_strcasecmp(sec.c_str(), "Wii Remote") != 0 && SDL_strcasecmp(sec.c_str(), "Remote") != 0)
                rt_log("video: %s:%d: no section [%s] ([Wii Remote], [Classic Controller])", path.c_str(), line, sec.c_str());
            continue;
        }
        if (in_classic ? !classic : !remote) continue;
        size_t eq = l.find('=');
        std::string lhs = eq == std::string::npos ? l : trim(l.substr(0, eq));
        std::string rest = eq == std::string::npos ? std::string() : trim(l.substr(eq + 1));
        if (in_classic && eq != std::string::npos) {                   // the section's settings
            if (SDL_strcasecmp(lhs.c_str(), "Input") == 0) {
                static const char* names[] = {"Auto", "Pad", "Keyboard"};
                int v = -1;
                for (int i = 0; i < 3; ++i)
                    if (SDL_strcasecmp(rest.c_str(), names[i]) == 0) v = i;
                if (v < 0) rt_log("video: %s:%d: Input is Auto, Pad or Keyboard", path.c_str(), line);
                else keys_input = v;
                continue;
            }
            if (SDL_strcasecmp(lhs.c_str(), "Face Buttons") == 0) {
                if (SDL_strcasecmp(rest.c_str(), "Label") == 0) face_by_label = true;
                else if (SDL_strcasecmp(rest.c_str(), "Position") == 0) face_by_label = false;
                else rt_log("video: %s:%d: Face Buttons is Position or Label", path.c_str(), line);
                continue;
            }
            if (SDL_strcasecmp(lhs.c_str(), "Dead Zone") == 0) {
                dead_zone = std::clamp((float)std::atof(rest.c_str()), 0.0f, 0.9f);
                continue;
            }
        }
        const Btn* b = nullptr;
        if (eq != std::string::npos) {
            if (in_classic) {
                for (const Btn& c : cl_buttons)
                    if (SDL_strcasecmp(lhs.c_str(), c.name) == 0) b = &c;
            } else {
                for (const Btn& c : buttons)
                    if (SDL_strcasecmp(lhs.c_str(), c.name) == 0) b = &c;
            }
        }
        if (!b) {
            if (in_classic) rt_log("video: %s:%d: not a Classic Controller button (A B X Y L R ZL ZR Plus Minus Home Up Down Left Right, "
                                   "Left Stick Up..., Right Stick Up...) or setting (Input, Face Buttons, Dead Zone)", path.c_str(), line);
            else rt_log("video: %s:%d: not a Remote button (A B Up Down Left Right Plus Minus 1 2 Shake Raise; the Nunchuk's "
                        "C Z Stick Up/Down/Left/Right Walk)", path.c_str(), line);
            continue;
        }
        for (size_t p = 0; p <= rest.size();) {
            size_t q = rest.find(',', p);
            if (q == std::string::npos) q = rest.size();
            std::string name = trim(rest.substr(p, q - p));
            p = q + 1;
            if (name.empty()) continue;
            Binding k{SDL_SCANCODE_UNKNOWN, 0, b->bits, !in_classic && b->bits == 0, false, in_classic};
            for (const Btn& m : mice)
                if (SDL_strcasecmp(name.c_str(), m.name) == 0) k.mouse = m.bits;
            static const Btn drags[] = {{"Drag Left", SDL_BUTTON_LMASK}, {"Drag Right", SDL_BUTTON_RMASK},
                                        {"Drag Middle", SDL_BUTTON_MMASK}};
            for (const Btn& m : drags)
                if (SDL_strcasecmp(name.c_str(), m.name) == 0) { k.mouse = m.bits; k.drag = true; }
            if (!k.mouse) k.key = SDL_GetScancodeFromName(name.c_str());
            if (!k.mouse && k.key == SDL_SCANCODE_UNKNOWN) { rt_log("video: %s:%d: no key named \"%s\"", path.c_str(), line, name.c_str()); continue; }
            bindings.push_back(k);
        }
    }
    return has_classic;
}

void load_keys(const std::string& path) {
    std::string text;
    if (FILE* f = std::fopen(path.c_str(), "rb")) {
        char buf[4096];
        for (size_t n; (n = std::fread(buf, 1, sizeof buf, f)) > 0;) text.append(buf, n);
        std::fclose(f);
    } else {
        text = DEFAULT_KEYS;
        if (FILE* out = std::fopen(path.c_str(), "wb")) {
            std::fputs(DEFAULT_KEYS, out);
            std::fclose(out);
            rt_log("video: wrote the default keys to %s", path.c_str());
        }
    }
    bindings.clear();
    if (!parse_keys(text, path, true, true)) parse_keys(DEFAULT_KEYS, "(the default keys)", false, true);
}

// ---- gamepads, as Classic Controllers ----------------------------------------------------------
// A pad keeps its channel while it stays plugged in; a new one takes the
// lowest free channel (from channel 2 with Input = Keyboard, channel 1 being
// the keyboard's alone).
SDL_Gamepad* chan_pad[4] = {};
std::atomic<bool> rumble_want[4];
int input_mode() { return opt.input >= 0 ? opt.input : keys_input; }

void pad_added(SDL_JoystickID id) {
    for (SDL_Gamepad* g : chan_pad)
        if (g && SDL_GetGamepadID(g) == id) return;
    int first = input_mode() == INPUT_MODE_KEYBOARD ? 1 : 0, chan = -1;
    for (int i = first; i < 4 && chan < 0; ++i)
        if (!chan_pad[i]) chan = i;
    if (chan < 0) { rt_log("video: a fifth pad (%s): no channel for it", SDL_GetGamepadNameForID(id)); return; }
    SDL_Gamepad* g = SDL_OpenGamepad(id);
    if (!g) { rt_log("video: pad %s: %s", SDL_GetGamepadNameForID(id), SDL_GetError()); return; }
    chan_pad[chan] = g;
    rt_log("video: pad \"%s\" (%s) on channel %d%s", SDL_GetGamepadName(g),
           SDL_GetGamepadStringForType(SDL_GetGamepadType(g)), chan + 1,
           chan == 0 && input_mode() == INPUT_MODE_AUTO ? ", with the keyboard and the mouse" : "");
}

void pad_removed(SDL_JoystickID id) {
    for (int i = 0; i < 4; ++i)
        if (chan_pad[i] && SDL_GetGamepadID(chan_pad[i]) == id) {
            rt_log("video: pad \"%s\" off channel %d", SDL_GetGamepadName(chan_pad[i]), i + 1);
            SDL_CloseGamepad(chan_pad[i]);
            chan_pad[i] = nullptr;
        }
}

float axis(SDL_Gamepad* g, SDL_GamepadAxis a) { return std::clamp(SDL_GetGamepadAxis(g, a) / 32767.0f, -1.0f, 1.0f); }

// a stick through the dead zone (radial, the rest of the travel rescaled to
// 0..1), y up
void stick(SDL_Gamepad* g, SDL_GamepadAxis ax, SDL_GamepadAxis ay, float& x, float& y) {
    x = axis(g, ax);
    y = -axis(g, ay);
    float m = std::hypot(x, y);
    float k = m <= dead_zone ? 0.0f : std::min(1.0f, (m - dead_zone) / (1 - dead_zone)) / m;
    x *= k;
    y *= k;
}

// TLS_CONTROLLER_STUDIO_V06_BEGIN
// Optional input translation for the native PC launcher. No effect unless
// TLS_PADMAP is supplied; standard Wii Classic bindings are the fallback.
static bool tls_apply_padmap(SDL_Gamepad* pad, ClassicState& s) {
    const char* env = std::getenv("TLS_PADMAP");
    if (!env || !*env) return false;
    struct Action { const char* name; uint32_t bits; };
    static const Action actions[] = {
        {"A", CL_A}, {"B", CL_B}, {"X", CL_X}, {"Y", CL_Y},
        {"L", CL_L}, {"R", CL_R}, {"ZL", CL_ZL}, {"ZR", CL_ZR},
        {"Plus", CL_PLUS}, {"Minus", CL_MINUS}, {"Home", CL_HOME},
        {"Up", CL_UP}, {"Down", CL_DOWN}, {"Left", CL_LEFT}, {"Right", CL_RIGHT}
    };
    struct Physical { const char* name; SDL_GamepadButton btn; };
    static const Physical physical[] = {
        {"south", SDL_GAMEPAD_BUTTON_SOUTH}, {"east", SDL_GAMEPAD_BUTTON_EAST},
        {"west", SDL_GAMEPAD_BUTTON_WEST}, {"north", SDL_GAMEPAD_BUTTON_NORTH},
        {"leftshoulder", SDL_GAMEPAD_BUTTON_LEFT_SHOULDER},
        {"rightshoulder", SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER},
        {"start", SDL_GAMEPAD_BUTTON_START}, {"back", SDL_GAMEPAD_BUTTON_BACK},
        {"guide", SDL_GAMEPAD_BUTTON_GUIDE},
        {"dpup", SDL_GAMEPAD_BUTTON_DPAD_UP}, {"dpdown", SDL_GAMEPAD_BUTTON_DPAD_DOWN},
        {"dpleft", SDL_GAMEPAD_BUTTON_DPAD_LEFT}, {"dpright", SDL_GAMEPAD_BUTTON_DPAD_RIGHT},
        {"leftstick", SDL_GAMEPAD_BUTTON_LEFT_STICK},
        {"rightstick", SDL_GAMEPAD_BUTTON_RIGHT_STICK}
    };
    std::string spec(env);
    size_t pos = 0;
    uint32_t result = 0;
    uint32_t seen = 0;
    int entries = 0;
    while (pos < spec.size()) {
        size_t end = spec.find(';', pos);
        if (end == std::string::npos) end = spec.size();
        size_t eq = spec.find('=', pos);
        if (eq == std::string::npos || eq >= end) return false;
        std::string action = spec.substr(pos, eq - pos);
        std::string source = spec.substr(eq + 1, end - eq - 1);
        uint32_t bit = 0;
        int action_index = -1;
        for (int i = 0; i < 15; ++i) {
            if (action == actions[i].name) { bit = actions[i].bits; action_index = i; break; }
        }
        if (action_index < 0 || (seen & (1u << action_index))) return false;
        seen |= 1u << action_index;
        bool known = false, down = false;
        if (source == "lefttrigger") {
            known = true;
            down = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER) > 16384;
        } else if (source == "righttrigger") {
            known = true;
            down = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) > 16384;
        } else {
            for (const auto& p : physical) {
                if (source == p.name) {
                    known = true;
                    down = SDL_GetGamepadButton(pad, p.btn);
                    break;
                }
            }
        }
        if (!known) return false;
        if (down) result |= bit;
        ++entries;
        pos = end + 1;
    }
    if (entries != 15 || seen != 0x7FFFu) return false;
    s.buttons = result;
    return true;
}
// TLS_CONTROLLER_STUDIO_V06_END
ClassicState classic_from_pad(SDL_Gamepad* g) {
    ClassicState s;
    s.connected = true;
    if (tls_apply_padmap(g, s)) {
        s.lt = (s.buttons & CL_L) ? 1.0f : 0.0f;
        s.rt = (s.buttons & CL_R) ? 1.0f : 0.0f;
        stick(g, SDL_GAMEPAD_AXIS_LEFTX, SDL_GAMEPAD_AXIS_LEFTY, s.lx, s.ly);
        stick(g, SDL_GAMEPAD_AXIS_RIGHTX, SDL_GAMEPAD_AXIS_RIGHTY, s.rx, s.ry);
        return s;
    }
    static const struct { SDL_GamepadButton b; uint32_t bit; } fixed[] = {
        {SDL_GAMEPAD_BUTTON_DPAD_UP, CL_UP}, {SDL_GAMEPAD_BUTTON_DPAD_DOWN, CL_DOWN},
        {SDL_GAMEPAD_BUTTON_DPAD_LEFT, CL_LEFT}, {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, CL_RIGHT},
        {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, CL_L}, {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, CL_R},
        {SDL_GAMEPAD_BUTTON_START, CL_PLUS}, {SDL_GAMEPAD_BUTTON_BACK, CL_MINUS}, {SDL_GAMEPAD_BUTTON_GUIDE, CL_HOME}};
    for (auto& f : fixed)
        if (SDL_GetGamepadButton(g, f.b)) s.buttons |= f.bit;
    // the face buttons: by position, the Classic's own layout (A right, B
    // bottom, X top, Y left), or by the pad's labels
    static const struct { SDL_GamepadButton b; uint32_t pos; } face[] = {
        {SDL_GAMEPAD_BUTTON_EAST, CL_A}, {SDL_GAMEPAD_BUTTON_SOUTH, CL_B},
        {SDL_GAMEPAD_BUTTON_NORTH, CL_X}, {SDL_GAMEPAD_BUTTON_WEST, CL_Y}};
    for (auto& f : face) {
        if (!SDL_GetGamepadButton(g, f.b)) continue;
        uint32_t bit = f.pos;
        if (face_by_label) switch (SDL_GetGamepadButtonLabel(g, f.b)) {
            case SDL_GAMEPAD_BUTTON_LABEL_A: case SDL_GAMEPAD_BUTTON_LABEL_CROSS: bit = CL_A; break;
            case SDL_GAMEPAD_BUTTON_LABEL_B: case SDL_GAMEPAD_BUTTON_LABEL_CIRCLE: bit = CL_B; break;
            case SDL_GAMEPAD_BUTTON_LABEL_X: case SDL_GAMEPAD_BUTTON_LABEL_SQUARE: bit = CL_X; break;
            case SDL_GAMEPAD_BUTTON_LABEL_Y: case SDL_GAMEPAD_BUTTON_LABEL_TRIANGLE: bit = CL_Y; break;
            default: break;
        }
        s.buttons |= bit;
    }
    // the triggers are ZL and ZR (the Classic Controller Pro's place for
    // them); L and R, digital on the Pro, report their analog value full
    if (axis(g, SDL_GAMEPAD_AXIS_LEFT_TRIGGER) > 0.5f) s.buttons |= CL_ZL;
    if (axis(g, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) > 0.5f) s.buttons |= CL_ZR;
    s.lt = s.buttons & CL_L ? 1.0f : 0.0f;
    s.rt = s.buttons & CL_R ? 1.0f : 0.0f;
    stick(g, SDL_GAMEPAD_AXIS_LEFTX, SDL_GAMEPAD_AXIS_LEFTY, s.lx, s.ly);
    stick(g, SDL_GAMEPAD_AXIS_RIGHTX, SDL_GAMEPAD_AXIS_RIGHTY, s.rx, s.ry);
    return s;
}

// channel 1's two sources as one: buttons OR'd, each stick the one deflected
// more (never summed: WASD and the stick together are no faster)
void merge(ClassicState& a, const ClassicState& b) {
    a.connected |= b.connected;
    a.buttons |= b.buttons;
    if (std::hypot(b.lx, b.ly) > std::hypot(a.lx, a.ly)) { a.lx = b.lx; a.ly = b.ly; }
    if (std::hypot(b.rx, b.ry) > std::hypot(a.rx, a.ry)) { a.rx = b.rx; a.ry = b.ry; }
    a.lt = std::max(a.lt, b.lt);
    a.rt = std::max(a.rt, b.rt);
}

// the Remote's motor on the channel's pad: on and off as the game asks,
// renewed while it stays on (SDL's rumble lasts as long as it is told)
void update_rumble() {
    static bool on[4];
    static Clock::time_point renewed[4];
    auto now = Clock::now();
    for (int i = 0; i < 4; ++i) {
        bool want = rumble_want[i].load() && chan_pad[i];
        if (want && (!on[i] || now - renewed[i] > std::chrono::milliseconds(500))) {
            SDL_RumbleGamepad(chan_pad[i], 0x6000, 0xA000, 1000);
            renewed[i] = now;
        } else if (!want && on[i] && chan_pad[i]) {
            SDL_RumbleGamepad(chan_pad[i], 0, 0, 0);
        }
        on[i] = want;
    }
}

void update_pad() {
    const bool* ks = SDL_GetKeyboardState(nullptr);
    PadState p;
    bool alt = SDL_GetModState() & SDL_KMOD_ALT;           // Alt+Enter is fullscreen, nothing else
    float mx = 0, my = 0;
    SDL_MouseButtonFlags mb = SDL_GetMouseState(&mx, &my);
    // the mouse's speed, in window heights a second over the last 40 ms or so;
    // a drag counts from kDragSpeed, and lasts kDragHold after it slows
    // down, so that a quick flick still gives the game a few samples
    constexpr float kDragSpeed = 1.5f;
    constexpr double kDragHold = 0.12;
    static float lx = mx, ly = my, speed = 0;
    static Clock::time_point lt = Clock::now(), drag_until{};
    {
        auto now = Clock::now();
        double dt = std::chrono::duration<double>(now - lt).count();
        int ww0 = 0, wh0 = 0;
        SDL_GetWindowSize(win, &ww0, &wh0);
        if (dt > 0.002 && wh0 > 0) {
            float v = std::hypot(mx - lx, my - ly) / (float)wh0 / (float)dt;
            float a = (float)std::min(1.0, dt / 0.04);
            speed += (v - speed) * a;
            lx = mx; ly = my; lt = now;
            if (speed > kDragSpeed)
                drag_until = now + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(kDragHold));
        }
    }
    bool dragging = Clock::now() < drag_until;
    uint32_t cl = 0;                                          // the Classic's buttons and stick directions from keys
    for (const Binding& k : bindings) {
        bool down = k.mouse ? (mb & k.mouse) != 0 && (!k.drag || dragging)
                            : ks[k.key] && !(alt && (k.key == SDL_SCANCODE_RETURN || k.key == SDL_SCANCODE_KP_ENTER));
        if (!down) continue;
        if (k.classic) { cl |= k.bits; continue; }
        p.buttons |= k.bits;
        if (k.shake) p.shake = true;
        if (k.bits & kRaisePlus) p.tilt = 1;
        if (k.bits & kRaiseMinus) p.tilt = -1;
    }
    // the Nunchuk's stick from keys (kStick << 0..3 are free among the Remote's bits)
    {
        auto dir = [&](int i) { return p.buttons & (kStick << i) ? 1.0f : 0.0f; };
        p.sx = dir(3) - dir(2);
        p.sy = dir(0) - dir(1);
        if (p.sx && p.sy) { p.sx *= 0.7071f; p.sy *= 0.7071f; }
        if (p.buttons & kWalk) { p.sx *= 0.5f; p.sy *= 0.5f; }
    }
    p.buttons &= ~(kRaisePlus | kRaiseMinus | kWalk | (kStick * 0xF));
    int ww = 0, wh = 0;
    SDL_GetWindowSize(win, &ww, &wh);                        // mouse coordinates are in window units
    if (ww > 0 && wh > 0 && (SDL_GetWindowFlags(win) & SDL_WINDOW_MOUSE_FOCUS)) {
        // -1..1 spans the picture as present() shows it, so that the game's
        // cursor lands under the mouse
        Rect r = picture_rect((float)ww, (float)wh);
        p.x = (mx - r.x) / r.w * 2 - 1;
        p.y = (my - r.y) / r.h * 2 - 1;
        p.pointer = p.x >= -1 && p.x <= 1 && p.y >= -1 && p.y <= 1;
    }
    // over the picture the game draws its own cursor, as on the Wii
    static bool hidden = false;
    if (p.pointer != hidden) {
        hidden = p.pointer;
        if (hidden) SDL_HideCursor(); else SDL_ShowCursor();
    }
    // WIIKIT_PAD="45:A 50.5:@0.2,-0.1 51:A": at each time (seconds from
    // start) press buttons for 150 ms (A B 1 2 + - H U D L R, X = shake), or
    // move the pointer, which stays: reproducible runs for debugging
    static const char* script = std::getenv("WIIKIT_PAD");
    uint32_t scripted = 0;
    static const Clock::time_point t0 = Clock::now();
    static float sx = 0, sy = 0;
    static bool spointer = false;
    if (script) {
        double t = std::chrono::duration<double>(Clock::now() - t0).count();
        for (const char* q = script; *q;) {
            char* e;
            double at = std::strtod(q, &e);
            if (e == q || *e != ':') break;
            q = e + 1;
            if (*q == '@') {
                float x = std::strtof(q + 1, &e), y = std::strtof(e + 1, &e);
                if (t >= at) { sx = x; sy = y; spointer = true; }
                q = e;
            } else {
                for (; *q && *q != ' '; ++q) {
                    static const char names[] = "AB12+-HUDLR";
                    static const uint32_t bits[] = {0x0800, 0x0400, 0x0200, 0x0100, 0x0010, 0x1000,
                                                    0x8000, 0x0008, 0x0004, 0x0001, 0x0002};
                    const char* n = std::strchr(names, *q);
                    if (n && t >= at && t < at + 0.15) scripted |= bits[n - names];
                    if (*q == 'X' && t >= at && t < at + 0.15) p.shake = true;
                }
            }
            while (*q == ' ') ++q;
        }
        if (spointer && !p.pointer) { p.x = sx; p.y = sy; p.pointer = true; }
    }
    p.buttons |= scripted;
    // the Classic Controllers: channel 1 the keys, the mouse's buttons and
    // the script (its Remote buttons as the Classic's: 1 is X, 2 is Y),
    // merged with its pad unless Input says one of them; the others their pads
    ClassicState c[4];
    int mode = input_mode();
    if (mode != INPUT_MODE_PAD) {
        static const uint32_t from_remote[][2] = {{0x0800, CL_A}, {0x0400, CL_B}, {0x0200, CL_X}, {0x0100, CL_Y},
                                                  {0x0010, CL_PLUS}, {0x1000, CL_MINUS}, {0x8000, CL_HOME},
                                                  {0x0008, CL_UP}, {0x0004, CL_DOWN}, {0x0001, CL_LEFT}, {0x0002, CL_RIGHT}};
        for (auto& m : from_remote)
            if (scripted & m[0]) cl |= m[1];
        ClassicState& k = c[0];
        k.connected = true;
        k.buttons = cl & 0xFFFF;
        auto dir = [&](int i) { return cl & (kStick << i) ? 1.0f : 0.0f; };
        k.lx = dir(3) - dir(2);
        k.ly = dir(0) - dir(1);
        k.rx = dir(7) - dir(6);
        k.ry = dir(4) - dir(5);
        if (k.lx && k.ly) { k.lx *= 0.7071f; k.ly *= 0.7071f; }
        if (k.rx && k.ry) { k.rx *= 0.7071f; k.ry *= 0.7071f; }
        k.lt = k.buttons & CL_L ? 1.0f : 0.0f;
        k.rt = k.buttons & CL_R ? 1.0f : 0.0f;
    }
    for (int i = 0; i < 4; ++i)
        if (chan_pad[i] && !(i == 0 && mode == INPUT_MODE_KEYBOARD)) merge(c[i], classic_from_pad(chan_pad[i]));
    update_rumble();
    std::lock_guard<std::mutex> lk(pad_mx);
    pad = p;
    for (int i = 0; i < 4; ++i) classic[i] = c[i];
}

void present() {
    ++cnt.presents;
    int ww = 0, wh = 0;
    SDL_GetWindowSizeInPixels(win, &ww, &wh);
    const bool smaa = tls_smaa_begin(ww, wh);
    const bool fxaa = !smaa && tls_fxaa_begin(ww, wh);
    // Two paths: original framebuffer presentation when disabled, isolated offscreen
    // framebuffer path when explicitly enabled. AA branches stay unchanged.
    // The staging pass currently supports AA=Off only; otherwise fails closed
    // to legacy instead of silently changing SMAA/FXAA behavior.
    const int fsr = tls_postprocess_test_requested() ? tls_fsr_quality() : 0;
    // FSR input dimensions are derived from the presentation output, not EFB.
    // Reject zero-sized/minimized windows and clamp rounding within drawable size.
    const int sw = fsr && ww > 0 ? std::clamp((int)std::lround(ww/tls_fsr_ratio()), 1, ww) : ww;
    const int sh = fsr && wh > 0 ? std::clamp((int)std::lround(wh/tls_fsr_ratio()), 1, wh) : wh;
    const bool staging = !smaa && !fxaa && tls_postprocess_test_begin(sw, sh);
    const GLuint present_target = smaa ? tls_smaa.input_fbo :
                                  (fxaa ? tls_fxaa_fbo : (staging ? tls_postprocess_test_fbo : 0));
    glBindFramebuffer(GL_FRAMEBUFFER, present_target);
    glDisable(GL_SCISSOR_TEST);
    glColorMask(1, 1, 1, 1);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    auto it = xfbs.find(xfb_addr.load());
    if (it == xfbs.end()) it = xfbs.find(last_xfb);
    // Experimental Vulkan geometry display: the actual pixels are rasterized
    // by Vulkan on a separate EFB. OpenGL only transfers them to the existing
    // SDL/GL swap surface so game input/VI and the safe OpenGL path survive.
    // This is NOT a complete Vulkan-native swapchain or Wii TEV implementation.
    bool using_vulkan_frame = false;
    const uint8_t* vk_pixels = nullptr;
    uint64_t vk_serial = 0;
    if (ww > 0 && wh > 0 && tls_vk_live::preview_rgba(vk_pixels,vk_serial)) {
        static GLuint vk_output_tex = 0;
        static uint64_t vk_uploaded_serial = 0;
        if (!vk_output_tex) {
            glCreateTextures(GL_TEXTURE_2D,1,&vk_output_tex);
            glTextureStorage2D(vk_output_tex,1,GL_RGBA8,640,528);
            glTextureParameteri(vk_output_tex,GL_TEXTURE_MIN_FILTER,GL_LINEAR);
            glTextureParameteri(vk_output_tex,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
        }
        if(vk_uploaded_serial != vk_serial) {
            glPixelStorei(GL_UNPACK_ALIGNMENT,1);
            glPixelStorei(GL_UNPACK_ROW_LENGTH,0);
            glTextureSubImage2D(vk_output_tex,0,0,0,640,528,GL_RGBA,GL_UNSIGNED_BYTE,vk_pixels);
            vk_uploaded_serial = vk_serial;
        }
        const Rect r = picture_rect((float)ww,(float)wh);
        int dx = (int)std::lround(r.x),dy = (int)std::lround(r.y);
        int dw = (int)std::lround(r.w),dh = (int)std::lround(r.h);
        if(staging && fsr){
            dx=(int)std::lround(dx*(double)sw/ww);dy=(int)std::lround(dy*(double)sh/wh);
            dw=(int)std::lround(dw*(double)sw/ww);dh=(int)std::lround(dh*(double)sh/wh);
        }
        glNamedFramebufferTexture(copy_fbo,GL_COLOR_ATTACHMENT0,vk_output_tex,0);
        glBlitNamedFramebuffer(copy_fbo,present_target,0,0,640,528,
                               dx,dy+dh,dx+dw,dy,GL_COLOR_BUFFER_BIT,GL_LINEAR);
        using_vulkan_frame=true;
    }
    if (!using_vulkan_frame && it != xfbs.end() && ww > 0 && wh > 0) {
        const Tex& t = it->second;
        Rect r = picture_rect((float)ww, (float)wh);
        int dx = (int)std::lround(r.x), dy = (int)std::lround(r.y);
        int dw = (int)std::lround(r.w), dh = (int)std::lround(r.h);
        glNamedFramebufferTexture(copy_fbo, GL_COLOR_ATTACHMENT0, t.name, 0);
        if (staging && fsr) {
            dx=(int)std::lround(dx*(double)sw/ww);dy=(int)std::lround(dy*(double)sh/wh);
            dw=(int)std::lround(dw*(double)sw/ww);dh=(int)std::lround(dh*(double)sh/wh);
        }
        glBlitNamedFramebuffer(copy_fbo, present_target, 0, 0, t.w, t.h, dx, dy + dh, dx + dw, dy,   // top row first
                               GL_COLOR_BUFFER_BIT, GL_LINEAR);
    }
    if (smaa) tls_smaa_finish(ww, wh);
    else if (fxaa) tls_fxaa_finish(ww, wh);
    if (staging) {
        if (fsr) tls_fsr_finish(ww,wh,tls_cas_requested());
        else if (tls_cas_requested()) tls_cas_finish(ww, wh);
        else {
            glBlitNamedFramebuffer(tls_postprocess_test_fbo, 0,
                                   0, 0, ww, wh, 0, 0, ww, wh,
                                   GL_COLOR_BUFFER_BIT, GL_NEAREST);
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
        }
    }
    if (opt.dump_dir && cnt.presents % (uint64_t)opt.dump_every == 0 && ww > 0 && wh > 0) {
        std::vector<uint8_t> px((size_t)ww * wh * 4), flip(px.size());   // the window, as shown
        glReadPixels(0, 0, ww, wh, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
        for (int y = 0; y < wh; ++y)
            std::memcpy(&flip[(size_t)y * ww * 4], &px[(size_t)(wh - 1 - y) * ww * 4], (size_t)ww * 4);
        char name[64];
        std::snprintf(name, sizeof name, "/frame_%06llu.png", (unsigned long long)cnt.presents);
        write_png(std::string(opt.dump_dir) + name, ww, wh, flip.data());
    }
    SDL_GL_SwapWindow(win);
}

void setup() {
    glClipControl(GL_LOWER_LEFT, GL_ZERO_TO_ONE);
    glDisable(GL_DITHER);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);

    const auto efb = tls_graphics::efb_config(S);
    gl_allocate_2d(efb_col, efb.color);
    gl_allocate_2d(efb_dep, efb.depth);
    for (GLuint t : {efb_col, efb_dep}) {
        glTextureParameteri(t, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTextureParameteri(t, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    }
    glCreateFramebuffers(1, &efb_fbo);
    glNamedFramebufferTexture(efb_fbo, GL_COLOR_ATTACHMENT0, efb_col, 0);
    glNamedFramebufferTexture(efb_fbo, GL_DEPTH_ATTACHMENT, efb_dep, 0);
    if (glCheckNamedFramebufferStatus(efb_fbo, GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        rt_die("video: the EFB framebuffer is incomplete");
    tls_msaa_v1::init();
    glCreateFramebuffers(1, &copy_fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, tls_msaa_v1::draw_fbo());
    glClearColor(0, 0, 0, 1);
    glClearDepth(1.0);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    glCreateBuffers(1, &vbo);
    const GLbitfield map = GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT;
    glNamedBufferStorage(vbo, VBO_CAP, nullptr, map);
    vbo_ptr = static_cast<uint8_t*>(glMapNamedBufferRange(vbo, 0, VBO_CAP, map));
    if (!vbo_ptr) rt_die("video: the vertex buffer cannot be mapped");
    std::vector<uint32_t> qi;
    for (uint32_t k = 0; k < 0x10000 / 4; ++k)
        for (uint32_t d : {0u, 1u, 2u, 0u, 2u, 3u}) qi.push_back(4 * k + d);
    glCreateBuffers(1, &quad_ibo);
    glNamedBufferStorage(quad_ibo, qi.size() * 4, qi.data(), 0);
    glCreateVertexArrays(1, &vao);
    glCreateVertexArrays(1, &empty_vao);
    glVertexArrayVertexBuffer(vao, 0, vbo, 0, sizeof(GVtx));
    glVertexArrayElementBuffer(vao, quad_ibo);
    struct A { GLuint loc; int n; GLenum type; bool norm, integer; size_t off; };
    const A attrs[] = {{0, 3, GL_FLOAT, false, false, offsetof(GVtx, pos)},
                       {1, 3, GL_FLOAT, false, false, offsetof(GVtx, nrm)},
                       {2, 3, GL_FLOAT, false, false, offsetof(GVtx, bin)},
                       {3, 3, GL_FLOAT, false, false, offsetof(GVtx, tan)},
                       {4, 4, GL_UNSIGNED_BYTE, true, false, offsetof(GVtx, col)},
                       {5, 4, GL_UNSIGNED_BYTE, true, false, offsetof(GVtx, col) + 4},
                       {6, 4, GL_FLOAT, false, false, offsetof(GVtx, tc)},
                       {7, 4, GL_FLOAT, false, false, offsetof(GVtx, tc) + 16},
                       {8, 4, GL_FLOAT, false, false, offsetof(GVtx, tc) + 32},
                       {9, 4, GL_FLOAT, false, false, offsetof(GVtx, tc) + 48},
                       {10, 4, GL_UNSIGNED_BYTE, false, true, offsetof(GVtx, mtx)},
                       {11, 4, GL_UNSIGNED_BYTE, false, true, offsetof(GVtx, mtx) + 4},
                       {12, 4, GL_UNSIGNED_BYTE, false, true, offsetof(GVtx, mtx) + 8}};
    for (const A& a : attrs) {
        glEnableVertexArrayAttrib(vao, a.loc);
        if (a.integer) glVertexArrayAttribIFormat(vao, a.loc, a.n, a.type, (GLuint)a.off);
        else glVertexArrayAttribFormat(vao, a.loc, a.n, a.type, a.norm, (GLuint)a.off);
        glVertexArrayAttribBinding(vao, a.loc, 0);
    }
    glBindVertexArray(vao);

    glCreateBuffers(1, &xf_ubo);
    glNamedBufferStorage(xf_ubo, sizeof xf, nullptr, GL_DYNAMIC_STORAGE_BIT);
    glBindBufferBase(GL_UNIFORM_BUFFER, 0, xf_ubo);
    glCreateBuffers(1, &ps_ubo);
    glNamedBufferStorage(ps_ubo, sizeof(PSUniforms), nullptr, GL_DYNAMIC_STORAGE_BIT);
    glBindBufferBase(GL_UNIFORM_BUFFER, 1, ps_ubo);
    glCreateSamplers(8, samplers);

    copy_prog = link(FULLSCREEN_VS, COPY_FS);
    if (!copy_prog) rt_die("video: the EFB copy program does not build");
    copy_rect_loc = glGetUniformLocation(copy_prog, "u_rect");
    copy_mode_loc = glGetUniformLocation(copy_prog, "u_mode");
}

#include "tls_graphics_backend_adapters.inl"

}  // namespace

// ---- the game's side ------------------------------------------------------------------------------
bool video_enabled() { return opt.enabled; }
void video_configure(const VideoOptions& o) { opt = o; S = std::clamp(o.scale, 1, 6); } // TLS_SCALE_6X

VideoPerf g_vperf;
bool g_vperf_on = std::getenv("WIIKIT_PERF") != nullptr;

bool video_submit(std::vector<uint8_t>& rec, int frames, int wait_ms) {
    auto t0 = Clock::now();
    std::unique_lock<std::mutex> lk(qmx);
    const bool profile=cpu_profile.enabled.load(std::memory_order_relaxed);
    const auto locked=profile?Clock::now():t0;
    // frames in flight: each one queued is 33 ms more between what the game
    // decides and what is seen, and one less the game and the renderer can
    // work on side by side
    auto room = [] { return q_frames < opt.frames_ahead && q.size() < 256; };
    const bool blocked=profile&&!room();
    const unsigned phase=profile?cpu_profile.phase.load(std::memory_order_relaxed):0;
    bool ok = true;
    if (wait_ms < 0) q_space.wait(lk, room);
    else ok = q_space.wait_for(lk, std::chrono::milliseconds(wait_ms), room);
    if(profile){const auto end=Clock::now();cpu_profile.submit(blocked,ok,phase,tls_vk_cpu_profile::us(t0,locked),tls_vk_cpu_profile::us(locked,end));
        if(tls_6e_trace::active() && (blocked || !ok)){const auto duration=tls_vk_cpu_profile::us(t0,end);if(duration>=250)tls_6e_trace::span("guest_queue_wait",uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(t0.time_since_epoch()).count()),duration,phase,ok);}}
    const double tls_wait_ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
    const int tls_queued_frames = q_frames;
    const size_t tls_queue_chunks = q.size();
    if (g_vperf_on) g_vperf.wait += (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - t0).count();
    const char* tls_stall_env = std::getenv("TLS_STALL_DIAG");
    const bool tls_log_wait = tls_wait_ms >= 100.0 && tls_stall_env && std::strcmp(tls_stall_env, "1") == 0;
    if (!ok) {
        lk.unlock();
        if (tls_log_wait)
            rt_log("tlsstall: submit_wait_ms=%.1f ok=0 queued_frames=%d queue_chunks=%zu frames_ahead=%d requested_frames=%d",
                   tls_wait_ms, tls_queued_frames, tls_queue_chunks, opt.frames_ahead, frames);
        return false;
    }
    enqueue_chunk(Chunk{std::move(rec), frames});
    q_frames += frames;
    if(frames)tls_6e_trace::mark("guest_frame_enqueue",q_frames,q.size());
    // a buffer the renderer is done with, capacity and pages kept: fresh
    // allocations of megabytes a frame cost page faults and copies as they grow
    if (!spare.empty()) {
        rec = std::move(spare.back());
        spare.pop_back();
    } else {
        rec = std::vector<uint8_t>();
        rec.reserve(2u << 20);
    }
    lk.unlock();
    if (tls_log_wait)
        rt_log("tlsstall: submit_wait_ms=%.1f ok=1 queued_frames=%d queue_chunks=%zu frames_ahead=%d requested_frames=%d",
               tls_wait_ms, tls_queued_frames, tls_queue_chunks, opt.frames_ahead, frames);
    if (wake) SDL_SignalSemaphore(wake);
    return true;
}

bool video_efb_read(std::vector<uint32_t>& argb, std::vector<uint32_t>& z) {
    if (!opt.enabled) return false;
    std::unique_lock<std::mutex> lk(rb_mx);
    rb_argb = &argb;
    rb_z = &z;
    rb_ready = false;
    {
        std::lock_guard<std::mutex> ql(qmx);
        enqueue_chunk(Chunk{{}, 0, true});
    }
    if (wake) SDL_SignalSemaphore(wake);
    // the console's CPU takes its interrupts while it waits: so does this wait
    while (!rb_ready) {
        rb_cv.wait_for(lk, std::chrono::milliseconds(1));
        if (!rb_ready && t_ppc && g_ppc_pending.load(std::memory_order_relaxed)) {
            lk.unlock();
            ppc_poll(*t_ppc);
            lk.lock();
        }
    }
    return true;
}

bool video_copy_read(uint32_t addr, int w, int h, std::vector<uint8_t>& rgba) {
    if (!opt.enabled) return false;
    std::unique_lock<std::mutex> lk(rb_mx);
    rb_rgba = &rgba;
    rb_w = w;
    rb_h = h;
    rb_ready = false;
    {
        std::lock_guard<std::mutex> ql(qmx);
        enqueue_chunk(Chunk{{}, 0, true, addr});
    }
    if (wake) SDL_SignalSemaphore(wake);
    while (!rb_ready) {                              // taking interrupts meanwhile, as video_efb_read
        rb_cv.wait_for(lk, std::chrono::milliseconds(1));
        if (!rb_ready && t_ppc && g_ppc_pending.load(std::memory_order_relaxed)) {
            lk.unlock();
            ppc_poll(*t_ppc);
            lk.lock();
        }
    }
    return true;
}

void video_set_xfb(uint32_t a) {
    const auto before=xfb_addr.exchange(a);
    if(before!=a)tls_6e_trace::mark("vi_xfb_address_change",a,before);
}
void video_set_lines(uint32_t n) { vi_lines.store(n); }
std::atomic<bool> want_relative{false};
std::mutex motion_mx;
float motion_x = 0, motion_y = 0;
void video_set_relative_mouse(bool on) { want_relative = on; }
void video_take_mouse_motion(float& dx, float& dy) {
    std::lock_guard<std::mutex> lk(motion_mx);
    dx = motion_x; dy = motion_y;
    motion_x = motion_y = 0;
}

PadState video_pad() {
    std::lock_guard<std::mutex> lk(pad_mx);
    return pad;
}
ClassicState video_classic(int chan) {
    std::lock_guard<std::mutex> lk(pad_mx);
    return chan >= 0 && chan < 4 ? classic[chan] : ClassicState{};
}
void video_set_rumble(int chan, bool on) {
    if (chan >= 0 && chan < 4) rumble_want[chan] = on;
}
bool video_field_output_enabled() {
#ifdef TLS_NATIVE_VULKAN
    static const bool enabled=[] {
        const char* api=std::getenv("TLS_GRAPHICS_API");
        const char* legacy=std::getenv("TLS_VK_6G_LEGACY_VI");
        return api&&std::strcmp(api,"vulkan")==0&&(!legacy||std::strcmp(legacy,"1"));
    }();return enabled;
#else
    return false;
#endif
}
void video_field_output(uint32_t address,uint32_t lines) {
    tls_vk_vi_field::Request request;
    uint64_t timestamp;
    {
        // Serialize the field publication with FIFO enqueue/dequeue. No
        // qmx owner calls hardware or waits for GPU work while holding it.
        std::lock_guard<std::mutex> lock(qmx);
        timestamp=tls_6e_trace::now();
        request=field_requests.publish(address,lines?lines:vi_lines.load(),queued_sequence.load(std::memory_order_acquire));
        retrace_cutoff.store(request.cutoff,std::memory_order_release);
        retraces.store(request.sequence,std::memory_order_release);
    }
    tls_6e_trace::span("vi_signal",timestamp,0,request.sequence);
    tls_6e_trace::span("vi_signal_address",timestamp,0,request.sequence,address);
    tls_6e_trace::span("6g_field_output",timestamp,0,request.sequence,address);
    if(wake)SDL_SignalSemaphore(wake);
}
void video_retrace() {
    // Publish queue boundary before the retrace counter. A later signal may
    // advance this cutoff, conservatively allowing older queued work.
    const auto cutoff=queued_sequence.load(std::memory_order_acquire);
    retrace_cutoff.store(cutoff,std::memory_order_release);
    const auto retrace= retraces.fetch_add(1)+1;
    tls_6e_trace::mark("vi_signal",retrace);
    tls_6e_trace::mark("vi_signal_address",retrace,xfb_addr.load());
    if (wake) SDL_SignalSemaphore(wake);
}

// ---- the window --------------------------------------------------------------------------------
void video_run(const char* title) {
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) rt_die("video: SDL_Init: %s", SDL_GetError());
    try {
    const char* requested_api=std::getenv("TLS_GRAPHICS_API");
    auto backend=make_graphics_backend(tls_graphics::parse_api(requested_api?requested_api:""));
    const bool native=backend->api()==tls_graphics::Api::Vulkan;
    rt_log("video: shared backend selected: %s",tls_graphics::api_name(backend->api()));
    if(native&&tls_6e_trace::start())rt_log("[TLS 6E trace] enabled; 6P bounded trace checkpoints and final flush");
    backend->open(title);
    wake = SDL_CreateSemaphore(0);
    load_keys(opt.keys.empty() ? std::string("keys.txt") : opt.keys);
    backend->initialize();
    cpu_profile.enabled.store(native,std::memory_order_relaxed);
    if(native)rt_log("[TLS CPU concurrency] phase profiling enabled; queue attribution sampled, durations wall-clock");

    auto t0 = Clock::now(), t_title = t0;
    uint64_t frames_then = 0;
    const bool field_output=native&&video_field_output_enabled();
    uint32_t seen = field_output?field_requests.read().sequence:retraces.load();
    if(native)rt_log("[TLS Vulkan 6G] VI field output=%s",field_output?"ON":"legacy");
    const char* legacy_retrace=std::getenv("TLS_VK_6F_LEGACY_RETRACE");
    const bool retrace_priority=native&&(!legacy_retrace||std::strcmp(legacy_retrace,"1")!=0);
    uint64_t deferred_chunks=0;
    if(native)rt_log("[TLS Vulkan 6F] retrace cutoff priority=%s",retrace_priority?"ON":"OFF");
    std::string base_title = title;
    for (;;) {
        SDL_Event e;
        bool quit = false;
        {
        tls_vk_cpu_profile::Scope event_phase(cpu_profile,tls_vk_cpu_profile::Events);
        // SDL's event pump/handlers must remain on the window owner.
        // Time the individual call/handler without changing event ordering,
        // input delivery, fullscreen, quit or modal behavior.
        while ([&] {
            tls_6e_trace::Scope poll_event("6p_sdl_poll",0,0,1000,native);
            return SDL_PollEvent(&e);
        }()) {
            tls_6e_trace::Scope event_handler("6p_sdl_handler",uint64_t(e.type),0,1000,native);
            if (e.type == SDL_EVENT_QUIT) quit = true;
            if (e.type == SDL_EVENT_GAMEPAD_ADDED) pad_added(e.gdevice.which);
            if (e.type == SDL_EVENT_GAMEPAD_REMOVED) pad_removed(e.gdevice.which);
            // F11 or Alt+Enter: fullscreen and back
            if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat &&
                (e.key.scancode == SDL_SCANCODE_F11 ||
                 ((e.key.scancode == SDL_SCANCODE_RETURN || e.key.scancode == SDL_SCANCODE_KP_ENTER) &&
                  (e.key.mod & SDL_KMOD_ALT))))
                {tls_vk_cpu_profile::Scope fullscreen_phase(cpu_profile,tls_vk_cpu_profile::Fullscreen);SDL_SetWindowFullscreen(win, !(SDL_GetWindowFlags(win) & SDL_WINDOW_FULLSCREEN));}
            if(!native && e.type==SDL_EVENT_KEY_DOWN && !e.key.repeat)
                tls_selfshadow_v1::key(e.key.scancode);
#ifdef TLS_NATIVE_VULKAN
            if(native && e.type==SDL_EVENT_KEY_DOWN && !e.key.repeat && e.key.scancode==SDL_SCANCODE_F4 &&
               !(e.key.mod&(SDL_KMOD_ALT|SDL_KMOD_GUI))){
                tls_vk_live::native_ssao_key((e.key.mod&SDL_KMOD_SHIFT)!=0,(e.key.mod&SDL_KMOD_CTRL)!=0);
                const auto status=base_title+" | SSAO: "+tls_vk_live::native_ssao_status();
                SDL_SetWindowTitle(win,status.c_str());
            }
            if(native && e.type==SDL_EVENT_KEY_DOWN && !e.key.repeat &&
               (e.key.scancode==SDL_SCANCODE_F5 || e.key.scancode==SDL_SCANCODE_F6))
                tls_vk_live::native_shadow_key(e.key.scancode==SDL_SCANCODE_F6);
#endif
            // F8: compare enhanced vs original ground shadow on the same scene.
            // F7: adjust radius without a recompile. Only active when opted in.
            if (!native && tls_shadow_edge_opt_in() && e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat) {
                if (e.key.scancode == SDL_SCANCODE_F8) {
                    tls_shadow_edge_on=!tls_shadow_edge_on;
                    rt_log("TLS_SHADOW_EDGE_V1 %s radius=%.2f",
                           tls_shadow_edge_on?"ON":"OFF",tls_shadow_edge_radii[tls_shadow_edge_level]);
                } else if (e.key.scancode == SDL_SCANCODE_F7) {
                    tls_shadow_edge_level=(tls_shadow_edge_level+1)%3;
                    rt_log("TLS_SHADOW_EDGE_V1 radius=%.2f %s",
                           tls_shadow_edge_radii[tls_shadow_edge_level],tls_shadow_edge_on?"ON":"OFF");
                }
            }
            // F10: show experimental Vulkan GX geometry or the original OpenGL output.
            if (e.type == SDL_EVENT_KEY_DOWN && e.key.scancode == SDL_SCANCODE_F10 && !e.key.repeat)
                tls_vk_live::toggle_preview();
            // F9: bounded one-frame GX/EFB destination capture; no effect on ordinary rendering.
            if (!native && e.type == SDL_EVENT_KEY_DOWN && e.key.scancode == SDL_SCANCODE_F9 && !e.key.repeat)
                tls_capture.arm();
            // F12: the next frame's GX commands to a file (debugging, as WIIKIT_GXTRACE)
            if (e.type == SDL_EVENT_KEY_DOWN && e.key.scancode == SDL_SCANCODE_F12 && !e.key.repeat)
                gx_trace_next_frame();
            // Esc: the port's menu in place of the Wii's Home Button menu.
            // While it is open the renderer stops, and the game with it as
            // soon as its FIFO record queue is full.
            if (e.type == SDL_EVENT_KEY_DOWN && e.key.scancode == SDL_SCANCODE_ESCAPE && !e.key.repeat) {
                const SDL_MessageBoxButtonData buttons[] = {
                    {SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT | SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 0, "Resume"},
                    {0, 1, "Quit"}};
                SDL_MessageBoxData box = {SDL_MESSAGEBOX_INFORMATION, win, base_title.c_str(), "Paused.",
                                          2, buttons, nullptr};
                int choice = 0;
                tls_vk_cpu_profile::Scope pause_phase(cpu_profile,tls_vk_cpu_profile::Modal);
                SDL_SetWindowRelativeMouseMode(win, false);
                if (SDL_ShowMessageBox(&box, &choice) && choice == 1) quit = true;
            }
        }
        }
        auto now = Clock::now();
        if (opt.quit_after > 0 && std::chrono::duration<double>(now - t0).count() > opt.quit_after) quit = true;
        if (quit) {
            report_cpu_profile();
            backend->finish();
            if(native){rt_log("[TLS Vulkan 6F] post-signal chunks deferred=%llu",(unsigned long long)deferred_chunks);tls_6e_trace::dump();}
            rt_log("video: shader learning v0.10 SUMMARY startup_known=%llu startup_ready=%llu runtime_new=%llu persisted=%llu unrepresentable=%llu write_errors=%llu runtime_source_links=%llu runtime_binary_hits=%llu",
                   (unsigned long long)shader_learning.startup_listed,
                   (unsigned long long)shader_learning.startup_ready,
                   (unsigned long long)shader_learning.runtime_new,
                   (unsigned long long)shader_learning.persisted,
                   (unsigned long long)shader_learning.unrepresentable,
                   (unsigned long long)shader_learning.write_errors,
                   (unsigned long long)shader_learning.runtime_source_links,
                   (unsigned long long)shader_learning.runtime_binary_hits);
            rt_log("video: %llu frames, %llu presents, %llu draws, %llu programs (%llu linked, %llu from the shader cache)",
                   (unsigned long long)cnt.frames, (unsigned long long)cnt.presents,
                   (unsigned long long)cnt.draws, (unsigned long long)cnt.programs,
                   (unsigned long long)cnt.linked, (unsigned long long)cnt.cached);
            gx_report();
            std::fflush(stdout);
            std::_Exit(0);
        }
        {
        tls_vk_cpu_profile::Scope input_phase(cpu_profile,tls_vk_cpu_profile::Input);
        update_pad();
        {
            bool rel = want_relative && (SDL_GetWindowFlags(win) & SDL_WINDOW_INPUT_FOCUS);
            if (rel != SDL_GetWindowRelativeMouseMode(win)) SDL_SetWindowRelativeMouseMode(win, rel);
            float dx = 0, dy = 0;
            SDL_GetRelativeMouseState(&dx, &dy);
            if (rel) {
                std::lock_guard<std::mutex> lk(motion_mx);
                motion_x += dx; motion_y += dy;
            }
        }
        }
        if (now - t_title >= std::chrono::seconds(1)) {
            report_cpu_profile();
            tls_vk_cpu_profile::Scope title_phase(cpu_profile,tls_vk_cpu_profile::Title);
            double s = std::chrono::duration<double>(now - t_title).count();
            char buf[256];
            std::snprintf(buf, sizeof buf, "%s  |  %.1f fps", base_title.c_str(), (double)(cnt.frames - frames_then) / s);
#ifdef TLS_NATIVE_VULKAN
            if(native){const auto status=std::string(buf)+" | SSAO: "+tls_vk_live::native_ssao_status();SDL_SetWindowTitle(win,status.c_str());}
            else
#endif
            SDL_SetWindowTitle(win, buf);
            if (g_vperf_on && cnt.frames > frames_then) {
                double f = (double)(cnt.frames - frames_then);
                auto ms = [&](std::atomic<uint64_t>& a) { return (double)a.exchange(0) / 1e6 / f; };
                double vtx = ms(g_vperf.vtx), tex = ms(g_vperf.tex), wait = ms(g_vperf.wait), draw = ms(g_vperf.draw),
                       pres = ms(g_vperf.present);
                rt_log("perf: %.1f fps; frame %.1f ms; game thread: vertices %.1f, textures %.1f, waiting for the renderer %.1f; "
                       "renderer %.1f, presenting %.1f ms", f / s, 1000.0 * s / f, vtx, tex, wait, draw, pres);
            }
            frames_then = cnt.frames;
            t_title = now;
        }
        {tls_vk_cpu_profile::Scope poll_phase(cpu_profile,tls_vk_cpu_profile::Poll);backend->poll();}
        bool busy = false;
        for (int k = 0; k < 16; ++k) {
            Chunk c;
            {
                tls_vk_cpu_profile::Scope queue_phase(cpu_profile,tls_vk_cpu_profile::Queue);
                std::lock_guard<std::mutex> lk(qmx);
                if (q.empty()) break;
                const auto request=field_output?field_requests.read():tls_vk_vi_field::Request{};
                const auto pending=field_output?request.sequence:retraces.load();
                const auto cutoff=field_output?request.cutoff:retrace_cutoff.load(std::memory_order_acquire);
                if(tls_vk_retrace_priority::defer(field_output||retrace_priority,seen,pending,q.front().sequence,cutoff)){
                    ++deferred_chunks;
                    tls_6e_trace::mark("vi_defer_postsignal_chunk",pending,q.front().sequence);
                    break;
                }
                c = std::move(q.front());
                q.pop_front();
                if(c.frames||c.readback)tls_6e_trace::mark("gx_dequeue",q.size(),q_frames);
            }
            if (c.readback) {
                tls_vk_cpu_profile::Scope read_phase(cpu_profile,tls_vk_cpu_profile::Readback);
                backend->readback(c.copy); busy = true;
                if((field_output||retrace_priority)&&retraces.load()!=seen)break;
                continue;
            }
            auto te = Clock::now();
            {tls_6e_trace::Scope trace("gx_chunk",c.data.size(),uint64_t(c.frames),100);tls_vk_cpu_profile::Scope record_phase(cpu_profile,tls_vk_cpu_profile::Records);backend->execute_records(c.data);}
            const double tls_exec_ms = std::chrono::duration<double, std::milli>(Clock::now() - te).count();
            if (tls_exec_ms >= 100.0) {
                const char* diag = std::getenv("TLS_STALL_DIAG");
                if (diag && std::strcmp(diag, "1") == 0)
                    rt_log("tlsstall: render_chunk_ms=%.1f bytes=%zu frames=%d shader_links=%llu binary_cache_loads=%llu",
                           tls_exec_ms, c.data.size(), c.frames,
                           (unsigned long long)cnt.linked, (unsigned long long)cnt.cached);
            }
            if (g_vperf_on) g_vperf.draw += (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - te).count();
            {
                tls_vk_cpu_profile::Scope queue_phase(cpu_profile,tls_vk_cpu_profile::Queue);
                std::lock_guard<std::mutex> lk(qmx);
                q_frames -= c.frames;
                c.data.clear();
                if (spare.size() < 16) spare.push_back(std::move(c.data));
            }
            q_space.notify_all();
            busy = true;
            // Field mode drains all FIFO chunks already queued before the
            // latched output. Post-output chunks are deferred at the head.
            if (!field_output&&retraces.load() != seen) break;
        }
        uint32_t r = retraces.load();
        bool can_dispatch=r!=seen;
        if(field_output){
            std::lock_guard<std::mutex> lk(qmx);
            const auto request=field_requests.read();
            r=request.sequence;
            can_dispatch=tls_vk_vi_field::ready(request,seen,q.empty(),q.empty()?0:q.front().sequence);
            if(can_dispatch)dispatch_field=request;
        }
        if (can_dispatch) {
            tls_6e_trace::mark("vi_dispatch",r,r-seen);
            tls_6e_trace::mark("vi_dispatch_address",r,field_output?dispatch_field.address:xfb_addr.load());
            if(field_output)tls_6e_trace::mark("6g_field_dispatch",r,dispatch_field.address);
            seen = r;
            auto tp = Clock::now();
            {tls_vk_cpu_profile::Scope present_phase(cpu_profile,tls_vk_cpu_profile::Present);backend->present_retrace();}
            if (g_vperf_on) g_vperf.present += (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - tp).count();
            busy = true;
        }
        if (!busy) {tls_vk_cpu_profile::Scope idle_phase(cpu_profile,tls_vk_cpu_profile::Idle);SDL_WaitSemaphoreTimeout(wake, 5);}
    }
    } catch(const std::exception& e) {
        rt_log("graphics backend stopped: %s",e.what());
        tls_vk_live::finish();
        tls_6e_trace::dump();
        rt_die("graphics backend failed; no automatic fallback: %s",e.what());
    }
}
