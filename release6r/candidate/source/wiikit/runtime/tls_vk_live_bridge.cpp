// The Last Story / WiiKit - opt-in, in-process Vulkan GX mirror (development).
// No Vulkan SDK required at build or run time. This intentionally does NOT
// replace OpenGL's framebuffer, shader generator, or VI presentation.
// It establishes a real VkInstance/VkDevice and receives the live decoded GX
// records, preparing the seam for implementing Vk EFB rendering.
#include "tls_vk_live_bridge.hpp"
#include "tls_6e_trace.hpp"
#include "tls_vk_live_raster.hpp"
#include "gx_render_commands.hpp"
#include "tls_vk_gx_projection.hpp"
#include "tls_vk_tev_capture.hpp"
#include "tls_vk_batch_limits.hpp"
#include "tls_graphics_scene_guard.hpp"
#include "tls_graphics_selfshadow_plan.hpp"
#include "tls_vk_missing_shaders.hpp"
#include "video.h"
#ifdef TLS_NATIVE_VULKAN
#include "tls_vk_native_gx_renderer.hpp"
#endif
#include <stdexcept>
#include <algorithm>
#include <array>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <limits>
#include <cmath>
#include <vector>
#include <string>
#ifdef _WIN32
# define WIN32_LEAN_AND_MEAN
# include <windows.h>
# ifdef DrawState
#  undef DrawState  // winuser.h aliases DrawState to DrawStateA; our GX snapshot is a type.
# endif
#else
# include <dlfcn.h>
#endif

namespace tls_vk_live {
namespace {
// Minimal Vulkan 1.0 ABI declarations; no SDK, layers, driver installs, or
// process-wide GL state changes. All pointers below are dispatchable handles.
using Handle = void*;
using Result = int32_t;
using Flags = uint32_t;
constexpr Result LEGACY_VK_SUCCESS = 0;
constexpr uint32_t ST_APPLICATION_INFO = 0;
constexpr uint32_t ST_INSTANCE_CREATE_INFO = 1;
constexpr uint32_t ST_DEVICE_QUEUE_CREATE_INFO = 2;
constexpr uint32_t ST_DEVICE_CREATE_INFO = 3;
constexpr Flags QUEUE_GRAPHICS_BIT = 1;
struct ApplicationInfo {
    uint32_t type; const void* next;
    const char* name; uint32_t app_version;
    const char* engine; uint32_t engine_version; uint32_t api_version;
};
struct InstanceCreateInfo {
    uint32_t type; const void* next; Flags flags;
    const ApplicationInfo* app; uint32_t layer_count; const char* const* layers;
    uint32_t extension_count; const char* const* extensions;
};
struct QueueFamilyProperties {
    Flags flags; uint32_t count; uint32_t timestamp_bits;
    uint32_t granularity_x, granularity_y, granularity_z;
};
struct DeviceQueueCreateInfo {
    uint32_t type; const void* next; Flags flags;
    uint32_t family; uint32_t count; const float* priorities;
};
struct DeviceCreateInfo {
    uint32_t type; const void* next; Flags flags;
    uint32_t queues_count; const DeviceQueueCreateInfo* queues;
    uint32_t layer_count; const char* const* layers;
    uint32_t extension_count; const char* const* extensions;
    const void* enabled_features;
};
static_assert(sizeof(ApplicationInfo) == 48 && sizeof(InstanceCreateInfo) == 64,
              "Vulkan application/instance ABI must be 64-bit");
static_assert(sizeof(QueueFamilyProperties) == 24 && sizeof(DeviceQueueCreateInfo) == 40
              && sizeof(DeviceCreateInfo) == 72, "Vulkan device ABI must be 64-bit");
using GetProc = void* (*)(Handle, const char*);
using CreateInstance = Result (*)(const InstanceCreateInfo*, const void*, Handle*);
using DestroyInstance = void (*)(Handle, const void*);
using EnumPhysical = Result (*)(Handle, uint32_t*, Handle*);
using GetFamilies = void (*)(Handle, uint32_t*, QueueFamilyProperties*);
using CreateDevice = Result (*)(Handle, const DeviceCreateInfo*, const void*, Handle*);
using DestroyDevice = void (*)(Handle, const void*);
using GetDeviceQueue = void (*)(Handle, uint32_t, uint32_t, Handle*);

#ifdef _WIN32
HMODULE module = nullptr;
void* load_symbol(const char* name) {
    return reinterpret_cast<void*>(GetProcAddress(module, name));
}
void open_loader() {
    // Only the system Vulkan loader; do not trust DLLs placed in the game dir.
    module = LoadLibraryExW(L"vulkan-1.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
}
void close_loader() { if (module) FreeLibrary(module); module = nullptr; }
#else
void* module = nullptr;
void* load_symbol(const char* name) { return dlsym(module, name); }
void open_loader() { module = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL); }
void close_loader() { if (module) dlclose(module); module = nullptr; }
#endif
Handle instance = nullptr, device = nullptr, queue = nullptr, gpu_physical = nullptr;
GetProc gpu_get = nullptr;
bool gpu_draw_requested = false, gpu_draw_attempted = false, gpu_draw_ok = false;
std::array<uint32_t, 0x1058> gx_xf_state{};
uint64_t gx_xf_revision=0;
#ifdef TLS_NATIVE_VULKAN
uint64_t gx_xf_signature=0;
#endif
std::vector<float> gx_live_triangles;
uint64_t candidate_source_vertices = 0;
// One aggressive in-game pass: project as much of the live frame as possible,
// then rasterize the collected triangles through Vulkan. F10 compares output.
bool whole_frame_requested=false, whole_frame_failed=false, whole_frame_show=true;
bool whole_frame_native_tev=false; // GPU clips raw GX geometry; legacy preview retains CPU clip
uint32_t whole_frame_period=1;
// A Vulkan graphics-API request must consume EVERY GX frame, even when F10
// temporarily displays the preserved OpenGL baseline. Legacy diagnostic
// captures can still sample frames for backwards-compatible testing.
bool continuous_vulkan_stream=false;
constexpr size_t WHOLE_FRAME_STRIDE=5u;
constexpr size_t WHOLE_FRAME_MAX_FLOATS=262144u*WHOLE_FRAME_STRIDE;
std::vector<float> whole_frame_triangles;
// Lossless raw Wii vertex stream, recorded in the EXACT same triangle order.
// Separate from Stage13's 5-float diagnostic projection; neither is overwritten.
std::vector<GVtx> whole_frame_gx_vertices;
std::vector<uint32_t> native_indices;
#ifdef TLS_NATIVE_VULKAN
std::unique_ptr<tls_vk_native::NativeGxRenderer> native_renderer;
GVtx* direct_vertex_ptr=nullptr;
size_t direct_vertex_count=0;
bool direct_stream_enabled=false;
#endif
std::vector<tls_vk_tev::DrawState> whole_frame_tev_states;
tls_vk_tev::DrawCapture tev_capture;
tls_vk_tev::MissingShaderLogger missing_shaders;
uint64_t missing_tev_programs=0;
std::vector<tls_gx_shared::DrawRange> whole_frame_ranges;
std::vector<tls_gx_shared::EfbEvent> whole_frame_events;
tls_gx_shared::Stream shared_gx;
uint64_t native_retired_textures=0;
std::vector<uint8_t> whole_frame_rgba;
uint64_t whole_frame_serial=0, whole_frame_submitted=0, whole_frame_skipped=0;
#ifdef TLS_NATIVE_VULKAN
uint64_t native_capacity_flushes=0,native_vertex_flushes=0,native_draw_flushes=0,native_xf_flushes=0,native_event_flushes=0;
#endif
uint64_t whole_frame_gpu_vertices=0, whole_frame_source_draws=0;
uint64_t native_logical_draw=0;
tls_graphics::ThpProtection native_thp;
#ifdef TLS_NATIVE_VULKAN
// Development-only capture and execution. Public support remains gated until
// native compilation and cumulative visual validation are complete.
tls_graphics::shadow::Capture native_shadow_capture;
bool native_shadow_plan=false;
bool native_shadow_on=true;
unsigned native_shadow_strength=1;
int native_shadow_scale=1;
#endif
uint32_t last_submitted_draw_ranges=0;


float fp(uint32_t word) { float out; std::memcpy(&out, &word, sizeof(out)); return out; }

// Bounded diagnostic GX triangle-strip replay, based on the validated Stage 5B XF path.
// A frame may carry many draws; we capture exactly one, with no guest-memory reads.
bool capture_live_strip(const uint8_t* p, uint32_t pieces, std::vector<float>& triangles, uint64_t& source) {
    if (pieces < 1 || pieces > 32 || gx_xf_state[0x1026] > 1) return false;
    float proj[6];
    for (int i=0; i<6; ++i) proj[i] = fp(gx_xf_state[0x1020+i]);
    for (float f: proj) if (!std::isfinite(f)) return false;
    const bool flip_x=fp(gx_xf_state[0x101A])<0.f;
    const bool flip_y=fp(gx_xf_state[0x101B])<0.f;
    std::vector<std::vector<std::array<float,4>>> strips;
    source=0;
    for(uint32_t piece=0;piece<pieces;++piece){
        uint32_t n=0; std::memcpy(&n,p,4);p+=4;
        if(n<3 || n>256 || source+n>768) return false;
        std::vector<std::array<float,4>> strip;strip.reserve(n);
        for(uint32_t j=0;j<n;++j){
            GVtx v; std::memcpy(&v,p,sizeof(v));p+=sizeof(v);
            const uint32_t base=(uint32_t)v.mtx[0]*4;
            if(base+11>=0x400) return false;
            const float obj[4]={v.pos[0],v.pos[1],v.pos[2],1.f};
            float eye[3]={};
            for(uint32_t r=0;r<3;r++) for(uint32_t c=0;c<4;c++) eye[r]+=fp(gx_xf_state[base+r*4+c])*obj[c];
            float cx,cy,w;
            if(gx_xf_state[0x1026]==0){
                cx=proj[0]*eye[0]+proj[1]*eye[2];
                cy=proj[2]*eye[1]+proj[3]*eye[2];w=-eye[2];
            }else{cx=proj[0]*eye[0]+proj[1];cy=proj[2]*eye[1]+proj[3];w=1.f;}
            if(flip_x)cx=-cx;if(flip_y)cy=-cy;
            if(!(w>0.000001f) || !std::isfinite(cx) || !std::isfinite(cy))return false;
            const float x=cx/w,y=cy/w,u=v.tc[0][0],t=v.tc[0][1];
            if(!std::isfinite(x)||!std::isfinite(y)||!std::isfinite(u)||!std::isfinite(t)||std::abs(x)>1000||std::abs(y)>1000)return false;
            strip.push_back({x,y,u,t});
        }
        source+=n;strips.push_back(std::move(strip));
    }
    // Prefer meaningful geometry (not splash-screen quads) while bounding CPU work.
    if(source<12)return false;
    float minx=1e8f,maxx=-1e8f,miny=1e8f,maxy=-1e8f;
    for(const auto& strip:strips)for(const auto& v:strip){
        minx=std::min(minx,v[0]);maxx=std::max(maxx,v[0]);
        miny=std::min(miny,v[1]);maxy=std::max(maxy,v[1]);
    }
    const float width=maxx-minx,height=maxy-miny;
    if(width<=0.000001f || height<=0.000001f || width>=10.f || height>=10.f)return false;
    const float scale=std::min(1.6f/width,1.6f/height);
    const float centerx=(maxx+minx)*0.5f,centery=(maxy+miny)*0.5f;
    triangles.clear();triangles.reserve((size_t)source*3*4);
    for(const auto& strip:strips)for(size_t j=0;j+2<strip.size();++j){
        const auto& a=strip[j];const auto& b=strip[j+1];const auto& c=strip[j+2];
        const std::array<float,4>* vs[3]={(j&1)?&b:&a,(j&1)?&a:&b,&c};
        for(const auto* v:vs){
            triangles.push_back(((*v)[0]-centerx)*scale);
            triangles.push_back(((*v)[1]-centery)*scale);
            triangles.push_back((*v)[2]);triangles.push_back((*v)[3]);
        }
    }
    return !triangles.empty() && triangles.size()<=4*8192;
}


// Immediate-mode GX CPU projection mirrors the position-matrix logic used
// successfully in Stage 5B/7, but does NOT recenter/zoom each draw. That is
// essential when multiple independently positioned pieces share a frame.
bool project_live_gx_vertex(const GVtx& v,std::array<float,5>& out,
                            uint8_t texcoord_index,uint32_t scissor_offset) {
    std::array<float,3> pos{};
    std::array<float,2> uv{};
    if(!tls_vk_gx_projection::position_depth(gx_xf_state.data(),scissor_offset,v,pos))return false;
    if(!tls_vk_gx_projection::texcoord(gx_xf_state.data(),v,texcoord_index,uv))return false;
    out={pos[0],pos[1],pos[2],uv[0],uv[1]};
    return true;
}
struct LiveVertex {std::array<float,5> projected;GVtx raw;};
void add_live_triangle(const LiveVertex& a,const LiveVertex& b,const LiveVertex& c) {
    if(whole_frame_triangles.size()+3u*WHOLE_FRAME_STRIDE>WHOLE_FRAME_MAX_FLOATS){++whole_frame_skipped;return;}
    // When full TEV GPU is enabled, Vulkan performs homogeneous clipping.
    // Never drop near-plane-crossing triangles merely because the legacy CPU
    // diagnostic projection cannot divide by a non-positive clip W.
    if(!whole_frame_native_tev){
        const auto& ap=a.projected;const auto& bp=b.projected;const auto& cp=c.projected;
        const float minx=std::min({ap[0],bp[0],cp[0]}),maxx=std::max({ap[0],bp[0],cp[0]});
        const float miny=std::min({ap[1],bp[1],cp[1]}),maxy=std::max({ap[1],bp[1],cp[1]});
        if(minx>1.f || maxx< -1.f || miny>1.f || maxy< -1.f)return;
    }
    for(const LiveVertex* v:{&a,&b,&c}){
        for(float f:v->projected)whole_frame_triangles.push_back(f);
        whole_frame_gx_vertices.push_back(v->raw);
    }
}
// Native line/point vertices retain their complete original XF input. The
// GPU geometry stage expands them after projection, not in object space.
void add_native_vertex(const LiveVertex& v){
    if(whole_frame_triangles.size()+WHOLE_FRAME_STRIDE>WHOLE_FRAME_MAX_FLOATS){++whole_frame_skipped;return;}
    for(float f:v.projected)whole_frame_triangles.push_back(f);
    whole_frame_gx_vertices.push_back(v.raw);
}
void capture_whole_frame_draw(uint8_t primitive,uint8_t flags,const uint8_t* p,
                              uint32_t pieces,uint32_t used_maps,bool native_batch=false) {
    const uint32_t start_vertex=(uint32_t)(native_batch?native_indices.size():whole_frame_triangles.size()/WHOLE_FRAME_STRIDE);
    if(size_t(start_vertex)+(native_batch?1u:3u)>(native_batch?tls_vk_batch::native().vertices:WHOLE_FRAME_MAX_FLOATS/WHOLE_FRAME_STRIDE) || pieces>16384){++whole_frame_skipped;return;}
    const uint8_t prim=(primitive & 0xF8u);
    if(prim!=0x80 && prim!=0x88 && prim!=0x90 && prim!=0x98 && prim!=0xA0 &&
       !(native_batch && (prim==0xA8 || prim==0xB0 || prim==0xB8))){++whole_frame_skipped;return;}
    auto state=shared_gx.range(primitive,flags,start_vertex,0,used_maps);
    state.logical_draw=native_batch?native_logical_draw:0;
    state.thp_protected=native_batch && native_thp.active();
    // Match the known-good OpenGL's early-cull rule. Previously Vulkan drew
    // geometry whose GX BP state explicitly said "cull all".
    if(prim<0xA8 && (state.bp_gen>>14&3u)==3u)return;
    const uint8_t selected_coord=state.selected_texcoord;
    for(uint32_t piece=0;piece<pieces;++piece){
        uint32_t count;std::memcpy(&count,p,4);p+=4;
        if(count>(native_batch?65535u:8192u)){++whole_frame_skipped;return;}
        const uint32_t minimum=prim==0xB8?1u:prim>=0xA8?2u:3u;
        if(count<minimum){p+=(size_t)count*sizeof(GVtx);continue;}
        if(native_batch && whole_frame_native_tev){
            // Native shaders consume the original GVtx data. Do not transform
            // vertices on the CPU or allocate a temporary projected vertex
            // array. Keep the diagnostic stream's size contract only.
            const uint8_t* raw=p;
            p+=size_t(count)*sizeof(GVtx);
            const size_t previous=native_indices.size();
            const size_t expanded=prim==0x90?size_t(count/3)*3:
                prim==0xA8?size_t(count/2)*2:prim==0xB8?count:
                prim==0xB0?size_t(count-1)*2:
                (prim==0x98 || prim==0xA0)?size_t(count-2)*3:
                size_t(count/4)*6+(count%4==3?3:0);
            if(expanded>tls_vk_batch::native().vertices-previous){++whole_frame_skipped;return;}
            // Omit only unreferenced incomplete primitive tails. Each original
            // vertex is copied once, with the same winding and first vertex.
            const uint32_t unique=prim==0x90?count/3*3:prim==0xA8?count/2*2:
                (prim==0x80||prim==0x88)?count/4*4+(count%4==3?3:0):count;
            if(!expanded)continue;
            uint32_t base=uint32_t(whole_frame_gx_vertices.size());
#ifdef TLS_NATIVE_VULKAN
            if(direct_stream_enabled){
                if(!direct_vertex_ptr)direct_vertex_ptr=native_renderer->begin_vertex_stream();
                base=uint32_t(direct_vertex_count);
                if(size_t(base)+unique>tls_vk_batch::native().vertices)throw std::logic_error("direct vertex capacity exceeded");
                std::memcpy(direct_vertex_ptr+base,raw,size_t(unique)*sizeof(GVtx));direct_vertex_count+=unique;
            }else
#endif
            {
                whole_frame_gx_vertices.resize(size_t(base)+unique);
                std::memcpy(whole_frame_gx_vertices.data()+base,raw,size_t(unique)*sizeof(GVtx));
            }
            native_indices.resize(previous+expanded);
            uint32_t* dest=native_indices.data()+previous;
            auto emit=[&](uint32_t i){*dest++=base+i;};
            auto tri=[&](uint32_t a,uint32_t b,uint32_t c){emit(a);emit(b);emit(c);};
            if(prim==0x90 || prim==0xA8 || prim==0xB8){
                for(uint32_t j=0;j<unique;++j)emit(j);
            }else if(prim==0xB0){
                for(uint32_t j=0;j+1<count;++j){emit(j);emit(j+1);}
            }else if(prim==0x98){
                for(uint32_t j=0;j+2<count;++j){if(j&1)tri(j+1,j,j+2);else tri(j,j+1,j+2);}
            }else if(prim==0xA0){
                for(uint32_t j=1;j+1<count;++j)tri(0,j,j+1);
            }else{
                for(uint32_t j=0;j+3<count;j+=4){tri(j,j+1,j+2);tri(j,j+2,j+3);}
                if(count%4==3)tri(count-3,count-2,count-1);
            }
            if(dest!=native_indices.data()+previous+expanded){++whole_frame_skipped;return;}
            ++whole_frame_source_draws;
            continue;
        }
        std::vector<LiveVertex> vs;
        vs.reserve(count);
        bool good=true;
        for(uint32_t i=0;i<count;i++){
            GVtx v;std::memcpy(&v,p,sizeof(v));p+=sizeof(v);
            std::array<float,5> out{};
            const bool projected=project_live_gx_vertex(v,out,selected_coord,state.bp_scissor_offset);
            if(!projected && !whole_frame_native_tev)good=false;
            // In GPU mode projected floats are just an aligned diagnostic
            // placeholder. The GPU reads the independent raw GVtx stream.
            if(!projected)out={};
            if(good)vs.push_back({out,v});
        }
        if(!good || vs.size()!=count)continue;
        ++whole_frame_source_draws;
        if(prim==0xA8 || prim==0xB0){
            const size_t step=prim==0xA8?2u:1u;
            for(size_t j=0;j+1<vs.size();j+=step){add_native_vertex(vs[j]);add_native_vertex(vs[j+1]);}
        } else if(prim==0xB8){
            for(const auto& v:vs)add_native_vertex(v);
        } else if(prim==0x90)for(size_t j=0;j+2<vs.size();j+=3)
            add_live_triangle(vs[j],vs[j+1],vs[j+2]);
        else if(prim==0x98)for(size_t j=0;j+2<vs.size();++j)
            if(j&1)add_live_triangle(vs[j+1],vs[j],vs[j+2]);
            else add_live_triangle(vs[j],vs[j+1],vs[j+2]);
        else if(prim==0xA0)for(size_t j=1;j+1<vs.size();++j)
            add_live_triangle(vs[0],vs[j],vs[j+1]);
        else for(size_t j=0;j+3<vs.size();j+=4){
            add_live_triangle(vs[j],vs[j+1],vs[j+2]);
            add_live_triangle(vs[j],vs[j+2],vs[j+3]);
        }
        // Dolphin also emits a triangle for a GX quad command's 3-vertex tail.
        if(native_batch && (prim==0x80 || prim==0x88) && vs.size()%4==3){
            const size_t j=vs.size()-3;add_live_triangle(vs[j],vs[j+1],vs[j+2]);
        }
    }
    const uint32_t end_vertex=(uint32_t)(native_batch?native_indices.size():whole_frame_triangles.size()/WHOLE_FRAME_STRIDE);
    if(end_vertex>start_vertex && whole_frame_ranges.size()>=16384){++whole_frame_skipped;return;}
    if(end_vertex>start_vertex && whole_frame_ranges.size()<16384){
        state.vertex_count=end_vertex-start_vertex;
        // Freeze all TEV/lighting inputs at the moment of the GX draw. The
        // old path retained only the final XF state for the entire frame.
        tls_vk_tev::DrawState snapshot{};
        if(!tev_capture.capture(shared_gx.bp_snapshot().data(),gx_xf_state,
                                gx_xf_revision,state,snapshot
#ifdef TLS_NATIVE_VULKAN
                                ,native_batch?&gx_xf_signature:nullptr
#endif
                                )){
            // A captured triangle range must still have an aligned metadata
            // record; UINT16_MAX means no verified full GX program available.
            snapshot.first_vertex=start_vertex;
            snapshot.vertex_count=state.vertex_count;
        }
        if(snapshot.shader_id==UINT16_MAX) {
            ++missing_tev_programs;
            if(snapshot.has_xf()) missing_shaders.record(shared_gx.bp_snapshot().data(),
                                                    gx_xf_state.data(), state.vertex_flags);
        }
        whole_frame_tev_states.push_back(std::move(snapshot));
        whole_frame_ranges.push_back(state);
    }
}

DestroyInstance destroy_instance = nullptr;
DestroyDevice destroy_device = nullptr;
bool running = false;
FILE* report = nullptr;
uint64_t frames = 0, draws = 0, vertices = 0, uploads = 0, binds = 0;
uint64_t bp_updates = 0, xf_words = 0;
uint32_t last_tex[8] = {};

void log(const char* fmt, ...) {
    char msg[512];
    va_list ap; va_start(ap, fmt);
    std::vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    std::fprintf(stderr, "[TLS Vulkan live] %s\n", msg);
    if (report) {
        std::fprintf(report, "[TLS Vulkan live] %s\n", msg);
        std::fflush(report);
    }
}

template <typename T> T proc(GetProc p, Handle h, const char* name) {
    return reinterpret_cast<T>(p ? p(h, name) : nullptr);
}
void unload() {
    if (device && destroy_device) destroy_device(device, nullptr);
    if (instance && destroy_instance) destroy_instance(instance, nullptr);
    device = nullptr; queue = nullptr; instance = nullptr; gpu_physical=nullptr; gpu_get=nullptr;
    destroy_device = nullptr; destroy_instance = nullptr;
    close_loader();
}
} // namespace

bool active() { return running; }
#ifdef TLS_NATIVE_VULKAN
// Only the isolated native video loop may call this; SDL is already initialized.
// Never call start() too: that entry point is the older offscreen diagnostic.
SDL_Window* start_native(const char* title,int width,int height,bool fullscreen,bool vsync,bool widescreen,int scale){
    if(running || module || native_renderer)throw std::logic_error("GX renderer already active");
    // One runtime session per process. Reset all capture state before opening.
    shared_gx=tls_gx_shared::Stream{true};native_retired_textures=0;gx_xf_state={};gx_xf_revision=0;gx_xf_signature=0;tev_capture.reset_intern_stats();
    whole_frame_triangles.clear();whole_frame_gx_vertices.clear();native_indices.clear();whole_frame_ranges.clear();
    whole_frame_events.clear();whole_frame_tev_states.clear();tev_capture.reset_frame();
    whole_frame_skipped=0;whole_frame_failed=false;whole_frame_submitted=0;native_logical_draw=0;native_capacity_flushes=0;native_vertex_flushes=native_draw_flushes=native_xf_flushes=native_event_flushes=0;
    const auto& batch=tls_vk_batch::native();tev_capture.set_native_xf_budget(batch.xf_bytes);
    log("[TLS Vulkan 6C] batch profile vertices=%zu XF_bytes=%zu XF_slots=%zu",batch.vertices,batch.xf_bytes,batch.xf_slots);
    native_thp={};
    direct_vertex_ptr=nullptr;direct_vertex_count=0;
    const char* staging=std::getenv("TLS_VK_6B_STAGING");direct_stream_enabled=!staging||std::strcmp(staging,"1");
    log("[TLS Vulkan 6B] direct vertex streaming=%s",direct_stream_enabled?"ON":"OFF");
    native_shadow_capture.reset();native_shadow_scale=scale;native_shadow_on=true;native_shadow_strength=1;
    const char* shadow_plan=std::getenv("TLS_VK_DEV_SHADOW_PLAN");
    const char* shadow_gpu=std::getenv("TLS_VK_DEV_SHADOW_GPU");
    const char* shadow_requested=std::getenv("TLS_SELF_SHADOW_V1");
    native_shadow_plan=(shadow_plan && std::strcmp(shadow_plan,"1")==0) ||
        (shadow_gpu && !std::strcmp(shadow_gpu,"1") && shadow_requested && !std::strcmp(shadow_requested,"1"));
    gpu_draw_requested=false;whole_frame_requested=true;whole_frame_native_tev=true;
    whole_frame_show=true;continuous_vulkan_stream=true;whole_frame_period=1;
    if(const char* path=std::getenv("TLS_VK_LIVE_LOG"))if(*path)report=std::fopen(path,"wb");
    if(const char* path=std::getenv("TLS_VK_MISSING_SHADER_LOG"))if(*path)missing_shaders.open(path);
    auto next=std::make_unique<tls_vk_native::NativeGxRenderer>();
    next->open(title,width,height,fullscreen,vsync,widescreen,scale);
    tev_capture.set_efb_scale(scale);
    auto* window=next->window();native_renderer=std::move(next);running=true;
    log("native Vulkan GX/TEV capture and swapchain initialized; parity unverified");
    return window;
}
#endif
#ifdef TLS_NATIVE_VULKAN
void native_ssao_key(bool shift,bool diagnostic){if(native_renderer)native_renderer->ssao_key(shift,diagnostic);}
const char* native_ssao_status(){return native_renderer?native_renderer->ssao_status():"OFF";}
void native_shadow_key(bool toggle){
    if(!native_renderer||!native_shadow_plan)return;
    if(toggle){native_shadow_on=!native_shadow_on;native_shadow_capture.reset();}
    else native_shadow_strength=(native_shadow_strength+1u)%3u;
    log("TLS_SELF_SHADOW_V3 native %s strength=%.2f",native_shadow_on?"ON":"OFF",tls_graphics::shadow::strength[native_shadow_strength]);
}
#endif
void start() {
    if (running || module) return;
    // Stable launcher-facing API selector. The working OpenGL renderer is
    // always the default and is NOT replaced by this experimental Vulkan path.
    // Vulkan still uses the OpenGL window to display its GPU readback pixels.
    // DX12 is a reserved future option, not a renderer implementation.
    const char* api = std::getenv("TLS_GRAPHICS_API");
    const bool explicit_api = api && *api;
    const bool selected_vulkan = explicit_api && std::strcmp(api, "vulkan") == 0;
    if (explicit_api && !selected_vulkan) {
        if (std::strcmp(api, "opengl") != 0 && std::strcmp(api, "gl") != 0) {
            std::fprintf(stderr,
                "[TLS graphics] Unsupported graphics API '%s'; using OpenGL. "
                "DX12 is not implemented.\n", api);
        }
        return;
    }
    const char* enabled = std::getenv("TLS_VK_LIVE");
    if (!selected_vulkan && (!enabled || std::strcmp(enabled, "1") != 0)) return;
    continuous_vulkan_stream = selected_vulkan;
    const char* path = std::getenv("TLS_VK_LIVE_LOG");
    if (path && *path) report = std::fopen(path, "wb");
    log("starting native Vulkan GX mirror; DISPLAY BACKEND IS STILL OPENGL");
    if(const char* path=std::getenv("TLS_VK_MISSING_SHADER_LOG")) {
        if(*path && !missing_shaders.open(path))
            log("WARNING: could not open isolated missing shader log: %s",path);
        else if(*path) log("Capturing missing GX shader keys (max %zu unique): %s",
                            tls_vk_tev::MissingShaderLogger::MAX_UNIQUE,path);
    }
    open_loader();
    if (!module) { log("Vulkan system loader unavailable; OpenGL continues normally"); goto fail; }
    {
        auto get = reinterpret_cast<GetProc>(load_symbol("vkGetInstanceProcAddr"));
        gpu_get = get;
        auto create = proc<CreateInstance>(get, nullptr, "vkCreateInstance");
        if (!get || !create) { log("Vulkan loader entry points missing"); goto fail; }
        ApplicationInfo app{ST_APPLICATION_INFO, nullptr, "The Last Story Vulkan live GX bridge", 1,
                            "WiiKit", 1, (1u << 22)}; // Vulkan 1.0, no optional requirements
        InstanceCreateInfo info{ST_INSTANCE_CREATE_INFO, nullptr, 0, &app, 0, nullptr, 0, nullptr};
        Result result = create(&info, nullptr, &instance);
        if (result != LEGACY_VK_SUCCESS || !instance) { log("vkCreateInstance failed (%d)", result); goto fail; }
        destroy_instance = proc<DestroyInstance>(get, instance, "vkDestroyInstance");
        auto enumerate = proc<EnumPhysical>(get, instance, "vkEnumeratePhysicalDevices");
        auto get_families = proc<GetFamilies>(get, instance, "vkGetPhysicalDeviceQueueFamilyProperties");
        auto make_device = proc<CreateDevice>(get, instance, "vkCreateDevice");
        if (!destroy_instance || !enumerate || !get_families || !make_device) {
            log("Vulkan instance entry points missing"); goto fail;
        }
        uint32_t count = 0;
        if (enumerate(instance, &count, nullptr) != LEGACY_VK_SUCCESS || !count || count > 64) {
            log("no usable Vulkan physical devices"); goto fail;
        }
        std::array<Handle, 64> physical{};
        if (enumerate(instance, &count, physical.data()) != LEGACY_VK_SUCCESS) {
            log("physical-device enumeration failed"); goto fail;
        }
        for (uint32_t i = 0; i < count; ++i) {
            uint32_t family_count = 0;
            get_families(physical[i], &family_count, nullptr);
            if (!family_count || family_count > 128) continue;
            std::array<QueueFamilyProperties, 128> families{};
            get_families(physical[i], &family_count, families.data());
            for (uint32_t family = 0; family < family_count; ++family) {
                if (!(families[family].flags & QUEUE_GRAPHICS_BIT) || !families[family].count) continue;
                const float priority = 1.f;
                DeviceQueueCreateInfo qinfo{ST_DEVICE_QUEUE_CREATE_INFO, nullptr, 0,
                                            family, 1, &priority};
                DeviceCreateInfo dinfo{ST_DEVICE_CREATE_INFO, nullptr, 0,
                                       1, &qinfo, 0, nullptr, 0, nullptr, nullptr};
                const Result result = make_device(physical[i], &dinfo, nullptr, &device);
                if (result != LEGACY_VK_SUCCESS || !device) continue;
                destroy_device = proc<DestroyDevice>(get, instance, "vkDestroyDevice");
                auto get_queue = proc<GetDeviceQueue>(get, instance, "vkGetDeviceQueue");
                if (!destroy_device || !get_queue) { log("device commands missing"); goto fail; }
                get_queue(device, family, 0, &queue);
                if (!queue) { log("graphics queue unavailable"); goto fail; }
                gpu_physical = physical[i];
                tls_vk_live_raster::set_queue_family(family);
                gpu_draw_requested = std::getenv("TLS_VK_GPU_DRAW") && std::strcmp(std::getenv("TLS_VK_GPU_DRAW"),"1")==0;
                whole_frame_requested = continuous_vulkan_stream ||
                    (std::getenv("TLS_VK_WHOLE_FRAME") &&
                     std::strcmp(std::getenv("TLS_VK_WHOLE_FRAME"),"1")==0);
                whole_frame_native_tev = continuous_vulkan_stream ||
                    (std::getenv("TLS_VK_TEV_GPU") &&
                     std::strcmp(std::getenv("TLS_VK_TEV_GPU"),"1")==0);
                if(whole_frame_requested){
                    const char* env=std::getenv("TLS_VK_FRAME_PERIOD");
                    if(!continuous_vulkan_stream && env && *env)
                        whole_frame_period=std::clamp((uint32_t)std::strtoul(env,nullptr,10),1u,30u);
                    // Full-stream mode never skips GX frames, regardless of the
                    // old diagnostic sampling interval or F10 presentation state.
                    if(continuous_vulkan_stream) whole_frame_period=1;
                    whole_frame_triangles.reserve(WHOLE_FRAME_MAX_FLOATS);
                    log("Vulkan GX capture: %s; processing interval=%u frame(s); F10 compares with OpenGL",
                        continuous_vulkan_stream ? "continuous (experimental)" : "sampled diagnostic",whole_frame_period);
                    log("GX depth-tested XYZ vertices and per-draw Z pipelines are enabled; EFB copy order preserved");
                    log("GX BP 0x52 EFB copy/clear events are ordered with draws; per-draw TEV state captured");
                    log("TEV GPU mode: %s; NO main-menu parity claimed",whole_frame_native_tev?"REQUESTED (shader pack required)":"disabled (diagnostic preview)");
                    log("LIMITATIONS: Vulkan GPU and EFB conversion parity not yet validated");
                }

                running = true;
                log("Vulkan VkInstance + VkDevice + graphics queue READY (adapter=%u family=%u)", i, family);
                log("live GX stream attached; GPU draw mode %s (offscreen; OpenGL presentation)",gpu_draw_requested?"REQUESTED":"disabled");
                return;
            }
        }
        log("could not create a Vulkan graphics device; OpenGL continues");
    }
fail:
    missing_shaders.close();
    unload();
    if (report) { std::fclose(report); report = nullptr; }
}

void bp(uint32_t word) {
    if(!running)return;
    ++bp_updates;
#ifdef TLS_NATIVE_VULKAN
    if(native_renderer && (word>>24)==0x52 && whole_frame_events.size()>=8192){
        ++native_capacity_flushes;++native_event_flushes;
        if(native_capacity_flushes==1 || native_capacity_flushes%120==0)
            log("Native GX capacity flush: total=%llu EFB events=%zu",(unsigned long long)native_capacity_flushes,whole_frame_events.size());
        native_flush();
    }
#endif
    shared_gx.bp(word);
    if ((word>>24)==0x52 && whole_frame_requested && !whole_frame_failed &&
        (continuous_vulkan_stream || whole_frame_show) &&
        whole_frame_events.size()<8192 &&
        (continuous_vulkan_stream || (frames+1)%whole_frame_period==0)) {
        uint32_t at=uint32_t(whole_frame_triangles.size()/WHOLE_FRAME_STRIDE);
#ifdef TLS_NATIVE_VULKAN
        if(native_renderer)at=uint32_t(native_indices.size());
#endif
        auto event=shared_gx.copy_event(at);
        event.logical_draw=native_logical_draw;
#ifdef TLS_NATIVE_VULKAN
        if(native_renderer){
            event.thp_protected=native_thp.active();
            if(event.to_xfb){
                if(native_shadow_plan && native_shadow_on){
                    auto plan=native_shadow_capture.finish_xfb(event.x,event.y,event.w,event.h,
                        int(event.w)*native_shadow_scale,int(event.h)*native_shadow_scale,
                        native_shadow_scale,event.thp_protected);
                    plan.strength_index=native_shadow_strength;
                    if(!plan.groups.empty())event.shadow_plan=std::make_shared<const tls_graphics::shadow::Plan>(std::move(plan));
                }
                native_thp.finish_xfb();
            }
        }
#endif
        whole_frame_events.push_back(event);
#ifdef TLS_NATIVE_VULKAN
        // Bound plan ownership to one submitted batch; never retain an
        // unbounded number of 7 MiB captures across repeated XFB copies.
        if(event.shadow_plan)native_flush();
#endif
    }
}
void xf(uint16_t address, uint16_t count, const uint8_t* words) {
    if (!running) return;
    xf_words += count;
    if (words && address < gx_xf_state.size() && count <= gx_xf_state.size()-address) {
        const size_t bytes=size_t(count)*4;
#ifdef TLS_NATIVE_VULKAN
        // Repeated identical XF writes do not create a new state snapshot.
        // Never coalesce changed bytes; the raw register image is authoritative.
        if(native_renderer){
            if(tls_vk_xf_intern::write(gx_xf_state.data(),address,count,words,gx_xf_signature)){++gx_xf_revision;tev_capture.mark_xf(address,count);}
            return;
        }
#endif
        std::memcpy(gx_xf_state.data()+address,words,bytes);
        ++gx_xf_revision;
    }
}
void texup(uint8_t map, uint32_t id, uint16_t w, uint16_t h, uint8_t levels,
           const uint8_t* base_level, size_t base_bytes) {
    if (!running) return;
    if (map < 8) last_tex[map] = id;
#ifdef TLS_NATIVE_VULKAN
    if(native_renderer){
        if(shared_gx.needs_revision_flush(id))native_flush();
        if(!shared_gx.upload(map,id,w,h,base_level,base_bytes,levels))
            throw std::runtime_error("native GX invalid or unavailable texture mip chain");
    }else
#endif
        shared_gx.upload(map,id,w,h,base_level,base_bytes);
    ++uploads;
}
void texbind(uint8_t map, uint32_t id) {
    if (!running) return;
    if (map < 8) last_tex[map] = id;
    shared_gx.bind(map,id);
    ++binds;
}
void texretire(uint32_t id) {
#ifdef TLS_NATIVE_VULKAN
    if(native_renderer){
        // Earlier draw snapshots can reference this now-unbound ID. Submit
        // those draws first; frame() copies CPU RGBA into GPU staging before
        // returning. GPU image/staging lifetime remains owned by the raster's
        // existing fence-protected, revision-keyed resource cache.
        native_flush();
        shared_gx.retire(id);++native_retired_textures;
        return;
    }
#endif
    throw std::runtime_error("texture retirement outside native Vulkan");
}
void texefb(uint8_t map, uint32_t address) {
    if(running)shared_gx.bind(map,(1ull<<32)|address);
}
#ifdef TLS_NATIVE_VULKAN
// Native GX staging is a bounded work batch, not a complete video frame.
// Each piece is a complete GX primitive (16-bit count). Never split a strip,
// fan or quad in the middle. Flush before capacity is exceeded, preserving
// the EFB, copy events, texture bindings and XF/BP registers across batches.
static size_t native_expanded_vertices(uint8_t primitive,uint32_t count){
    if(count>65535u)throw std::runtime_error("native GX piece exceeds 16-bit count");
    switch(primitive&0xf8u){
        case 0x80: case 0x88: return size_t(count/4)*6+(count%4==3?3:0);
        case 0x90: return size_t(count/3)*3;
        case 0x98: case 0xa0: return count>=3?size_t(count-2)*3:0;
        case 0xa8: return size_t(count/2)*2;
        case 0xb0: return count>=2?size_t(count-1)*2:0;
        case 0xb8: return count;
        default: throw std::runtime_error("native GX unsupported primitive "+std::to_string(primitive&0xf8u));
    }
}
static void capture_native_draw(uint8_t primitive,uint8_t flags,const uint8_t* p,
                                uint32_t pieces,uint32_t used_maps){
    const size_t vertex_limit=tls_vk_batch::native().vertices;
    constexpr size_t draw_limit=4096; // TEVGpu::MAX_SETS
    constexpr uint32_t piece_limit=16384; // legacy capture parser bound
    while(pieces){
        uint32_t first_count;std::memcpy(&first_count,p,4);
        const size_t first_vertices=native_expanded_vertices(primitive,first_count);
        if(!first_vertices){p+=4+size_t(first_count)*sizeof(GVtx);--pieces;continue;}
        const size_t used=native_indices.size();
        const bool vertex_full=first_vertices>vertex_limit-used;
        const bool draw_full=whole_frame_ranges.size()>=draw_limit;
        const bool xf_full=!tev_capture.fits_xf(gx_xf_state,gx_xf_revision,gx_xf_signature);
        if(vertex_full || draw_full || xf_full){
            ++native_capacity_flushes;native_vertex_flushes+=vertex_full;native_draw_flushes+=draw_full;native_xf_flushes+=xf_full;
            if(native_capacity_flushes==1 || native_capacity_flushes%120==0)
                log("Native GX capacity flush: total=%llu vertices=%zu draws=%zu XF_bytes=%zu next_vertices=%zu",
                    (unsigned long long)native_capacity_flushes,used,whole_frame_ranges.size(),tev_capture.snapshot_bytes(),first_vertices);
            native_flush();
        }
        const size_t remaining=vertex_limit-native_indices.size();
        const uint8_t* end=p;size_t expanded=0;uint32_t group=0;
        while(group<pieces && group<piece_limit){
            uint32_t count;std::memcpy(&count,end,4);
            const size_t needed=native_expanded_vertices(primitive,count);
            if(needed>remaining-expanded)break;
            expanded+=needed;end+=4+size_t(count)*sizeof(GVtx);++group;
        }
        if(!group)throw std::runtime_error("native GX single primitive cannot fit staging buffer");
        capture_whole_frame_draw(primitive,flags,p,group,used_maps,true);
        if(whole_frame_skipped||tev_capture.dropped())
            throw std::runtime_error("native GX capture rejected: primitive="+std::to_string(primitive&0xf8u)+
                " pieces="+std::to_string(group)+" planned_vertices="+std::to_string(expanded)+
                " dropped_triangles_or_ranges="+std::to_string(whole_frame_skipped)+
                " dropped_XF_states="+std::to_string(tev_capture.dropped()));
        p=end;pieces-=group;
    }
}
#endif
void draw(uint8_t primitive, uint8_t flags, const uint8_t* p, uint32_t pieces,
          uint32_t active_texture_maps) {
    if (!running) return;
    ++draws;
    // The pointer is to a fully decoded, variable-length VC_DRAW payload.
    // Read piece counts only; never cache pointers into the recyclable GX queue.
    const uint8_t* const raw_p=p;
    uint64_t n = 0;
    for (uint32_t i = 0; i < pieces; ++i) {
        uint32_t k;
        std::memcpy(&k, p, sizeof(k));
        p += sizeof(k) + static_cast<size_t>(k) * sizeof(GVtx);
        n += k;
    }
    vertices += n;
    if(whole_frame_requested && !whole_frame_failed &&
       (continuous_vulkan_stream || whole_frame_show) &&
       (continuous_vulkan_stream || (frames+1)%whole_frame_period==0)){
#ifdef TLS_NATIVE_VULKAN
        if(native_renderer){
            if((primitive&0xf8u)>=0xA8 || ((shared_gx.bp_snapshot()[0]>>14)&3u)!=3u)++native_logical_draw;
            if(native_shadow_plan && native_shadow_on && !native_thp.active())
                native_shadow_capture.capture(primitive&0xf8u,flags,raw_p,pieces,
                    shared_gx.bp_snapshot().data(),gx_xf_state.data(),active_texture_maps&255u,
                    shared_gx.texture_bindings().data());
            capture_native_draw(primitive,flags,raw_p,pieces,active_texture_maps);
        }
        else
#endif
        capture_whole_frame_draw(primitive,flags,raw_p,pieces,active_texture_maps);
    }

    if(gpu_draw_requested && !gpu_draw_attempted && gx_live_triangles.empty() &&
       frames >= 720 && frames <= 3600 && primitive==0x98 &&
       n>=12 && n<=768 && pieces<=32){
        std::vector<float> sample;
        uint64_t count=0;
        if(capture_live_strip(raw_p,pieces,sample,count)){
            gx_live_triangles=std::move(sample);
            candidate_source_vertices=count;
        }
    }
}
#ifdef TLS_NATIVE_VULKAN
void native_mark_thp_frame(){
    if(!native_renderer)throw std::logic_error("native GX renderer inactive");
    native_thp.mark();
    native_shadow_capture.reset();
}
void native_flush(bool wait){
    tls_6e_trace::Scope trace("native_flush",whole_frame_ranges.size(),wait);
    if(!native_renderer)throw std::logic_error("native GX renderer inactive");
    if(whole_frame_skipped||tev_capture.dropped())throw std::runtime_error("native GX capture overflow");
    if(whole_frame_submitted && whole_frame_ranges.empty() && whole_frame_events.empty()){
        if(wait)native_renderer->wait();
        shared_gx.release_frame_versions(); // no pending draw references
        return;
    }
    const auto result=native_renderer->frame(whole_frame_triangles,whole_frame_ranges,
        shared_gx,whole_frame_events,whole_frame_gx_vertices,whole_frame_tev_states,wait,native_indices,direct_vertex_count);
    direct_vertex_ptr=nullptr;direct_vertex_count=0;
    ++whole_frame_submitted;whole_frame_gpu_vertices+=result.vertices;
    if(result.dof_overrides && (whole_frame_submitted%120==0 || whole_frame_submitted==1))log("Native DoF: %u guarded composite ranges",result.dof_overrides);
    if(result.bloom_overrides && (whole_frame_submitted%120==0 || whole_frame_submitted==1))
      log("Native bloom: %u lineage-verified composite draws",result.bloom_overrides);
    if(whole_frame_submitted==1||whole_frame_submitted%120==0)
      log("Native GX submitted=%llu ranges=%u GPU_TEV=%u vertices=%u XFB=%u EFB=%u viewport=%u nonfull=%u empty_scissor=%u invalid_viewport=%u",
          (unsigned long long)whole_frame_submitted,result.gx_draw_ranges,result.tev_gpu_draws,
          result.vertices,result.xfb_copies,result.efb_color_copies,result.native_viewport_draws,
          result.nonfull_viewport_draws,result.empty_scissor_draws,result.invalid_viewport_draws);
    whole_frame_triangles.clear();whole_frame_gx_vertices.clear();native_indices.clear();whole_frame_tev_states.clear();
    whole_frame_ranges.clear();whole_frame_events.clear();tev_capture.reset_frame();shared_gx.release_frame_versions();
}
void native_present(uint32_t addr,uint32_t lines){native_renderer->present(addr,lines);}
void native_read_efb(std::vector<uint32_t>& a,std::vector<uint32_t>& z){native_flush();native_renderer->read_efb(a,z);}
void native_read_copy(uint32_t a,int w,int h,std::vector<uint8_t>& rgba){native_flush();native_renderer->read_copy(a,w,h,rgba);}
#endif
void frame() {
    if (!running) return;
    ++frames;
#ifdef TLS_NATIVE_VULKAN
    if(native_renderer){
        native_flush();
        if(frames%1800==0)log("Native decoded textures: live=%zu bytes=%zu retired=%llu retained=%zu",shared_gx.cache_count(),shared_gx.cache_bytes(),(unsigned long long)native_retired_textures,shared_gx.retained_frame_bytes());
        return;
    }
#endif
    if(whole_frame_requested && !whole_frame_failed &&
       (continuous_vulkan_stream || frames%whole_frame_period==0)){
        if(!whole_frame_show && !continuous_vulkan_stream){whole_frame_triangles.clear();whole_frame_gx_vertices.clear();native_indices.clear();
            whole_frame_tev_states.clear();tev_capture.reset_frame();
            whole_frame_ranges.clear();whole_frame_events.clear();}
        if((whole_frame_show || continuous_vulkan_stream) &&
           (!whole_frame_triangles.empty() || !whole_frame_events.empty())){
            auto result=tls_vk_live_raster::render_live_frame(instance,gpu_physical,device,queue,
                              gpu_get,whole_frame_triangles,whole_frame_ranges,shared_gx,whole_frame_events,
                              whole_frame_gx_vertices,whole_frame_tev_states,whole_frame_rgba);
            if(!result.ok){
                whole_frame_failed=true; whole_frame_show=false;
                whole_frame_rgba.clear();
                log("WHOLE FRAME VULKAN ERROR: %s; reverting visual output to GL",result.message.c_str());
            }else{
                ++whole_frame_serial;++whole_frame_submitted;
                whole_frame_gpu_vertices+=result.vertices;
                last_submitted_draw_ranges=result.gx_draw_ranges;
                if(whole_frame_submitted==1 || whole_frame_submitted%30==0)
                    log("Vulkan EFB/TEV frame: frame=%llu vertices=%u gx_batches=%u real_tex=%u uploads=%u skipped_EFB=%u missing=%u untextured=%u alpha_tested=%u blend_created=%u mask_skipped=%u logic_skipped=%u pipeline_skipped=%u pixels=%u efb_copies=%u efb_samples=%u efb_unsupported=%u clear_events=%u xfb_copies=%u xfb_invalid=%u xfb_cropped=%u alpha_only_clears_deferred=%u depth_tested=%u depth_clears=%u",
                        (unsigned long long)frames,result.vertices,result.gx_draw_ranges,
                        result.real_texture_draws,result.gpu_texture_uploads,
                        result.skipped_efb_draws,result.skipped_missing_draws,
                        result.untextured_draws,result.alpha_tested_draws,result.blend_variants_created,
                        result.skipped_color_mask_draws,result.skipped_unsupported_logic_draws,
                        result.skipped_blend_pipeline_draws,result.nonzero_pixels,
                        result.efb_color_copies,result.efb_sample_draws,
                        result.efb_unsupported_copies,result.efb_clear_events,
                        result.xfb_copies,result.xfb_invalid_copies,
                        result.xfb_cropped_previews,result.deferred_alpha_only_clears,
                        result.depth_tested_draws,result.depth_clear_events);
                if(whole_frame_submitted==1 || whole_frame_submitted%30==0)
                    log("Vulkan TEV: matched=%u unknown=%u missing_textures=%u unique_XF=%u XF_bytes=%llu GPU_TEV_draws=%u GPU_TEV_skips=%u (visual parity unverified)",
                        result.tev_profiles_captured,result.tev_profiles_unknown,
                        result.tev_missing_texture_draws,result.tev_xf_snapshots,
                        (unsigned long long)tev_capture.snapshot_bytes(),
                        result.tev_gpu_draws,result.tev_gpu_skipped_draws);
                if(whole_frame_submitted==1 || whole_frame_submitted%30==0)
                    log("Vulkan EFB versions: replaced=%u historic_samples=%u",result.efb_reallocated_targets,result.efb_historic_samples);
                if(whole_frame_submitted==1 || whole_frame_submitted%30==0)
                    log("Vulkan TEV rejection reasons: invalid=%u incomplete=%u pool=%u decoded_absent=%u wrong_revision=%u efb_absent=%u efb_not_ready=%u invalid_source=%u pipeline=%u CPU_texture_versions_missing=%u",
                        result.tev_descriptor_rejections[1],result.tev_descriptor_rejections[2],
                        result.tev_descriptor_rejections[3],result.tev_descriptor_rejections[4],
                        result.tev_descriptor_rejections[5],result.tev_descriptor_rejections[6],
                        result.tev_descriptor_rejections[7],result.tev_descriptor_rejections[8],
                        result.tev_pipeline_rejections, result.unavailable_cpu_texture_versions);
            }
        }
        whole_frame_triangles.clear();whole_frame_gx_vertices.clear();native_indices.clear();
        whole_frame_tev_states.clear();tev_capture.reset_frame();
        whole_frame_ranges.clear();whole_frame_events.clear();
    }
    // Vulkan work for this frame has now completed or was explicitly skipped.
    // Do not keep old upload snapshots beyond their GX draw lifetime.
    shared_gx.release_frame_versions();
    if(gpu_draw_requested && !gpu_draw_attempted && !gx_live_triangles.empty()){
        gpu_draw_attempted=true;
        const char* out=std::getenv("TLS_VK_RASTER_OUTPUT");
        const std::string dest=(out&&*out)?out:"";
        const auto r=tls_vk_live_raster::execute(instance,gpu_physical,device,queue,
                    gpu_get,gx_live_triangles,dest);
        gpu_draw_ok=r.ok;
        log("VULKAN GPU DRAW %s: gx_source_vertices=%llu submitted_triangles=%u touched_pixels=%u checksum=0x%016llX detail=%s file=%s",
            r.ok?"SUCCESS":"FAILED",(unsigned long long)candidate_source_vertices,
            r.vertices/3,r.nonzero_pixels,(unsigned long long)r.checksum,
            r.message.c_str(),dest.empty()?"<none>":dest.c_str());
        gx_live_triangles.clear();gx_live_triangles.shrink_to_fit();
    }
    if (frames == 3601 && gpu_draw_requested && !gpu_draw_attempted)
        log("VULKAN GPU DRAW SKIPPED: no bounded, projectable triangle strip found");
    if (frames % 120 == 0 && whole_frame_requested)
        log("STAGE8 shared GX: decoded_rgba_textures=%llu cpu_cache_mib=%llu last_frame_draw_ranges=%llu",
            (unsigned long long)shared_gx.cache_count(),
            (unsigned long long)(shared_gx.cache_bytes()/(1024u*1024u)),
            (unsigned long long)last_submitted_draw_ranges);
    if (frames % 120 == 0)
        log("GX live frames=%llu draws=%llu vertices=%llu texup=%llu bind=%llu BP=%llu XF_words=%llu",
            (unsigned long long)frames, (unsigned long long)draws,
            (unsigned long long)vertices, (unsigned long long)uploads,
            (unsigned long long)binds, (unsigned long long)bp_updates,
            (unsigned long long)xf_words);
}
void finish() {
    if (!module && !running && !report) return;
    log("STOP frames=%llu draws=%llu vertices=%llu texup=%llu bind=%llu",
        (unsigned long long)frames, (unsigned long long)draws,
        (unsigned long long)vertices, (unsigned long long)uploads,
        (unsigned long long)binds);
    running = false;
    if(gpu_draw_requested) log("VULKAN GPU DRAW FINAL attempted=%u success=%u",gpu_draw_attempted?1:0,gpu_draw_ok?1:0);
    log("WHOLE FRAME VULKAN FINAL submitted=%llu vertices=%llu dropped=%llu failed=%u",
        (unsigned long long)whole_frame_submitted,(unsigned long long)whole_frame_gpu_vertices,
        (unsigned long long)whole_frame_skipped,whole_frame_failed?1:0);
    log("UNKNOWN GX SHADER CAPTURE: unique=%zu duplicate=%zu invalid=%zu cap=%zu",
        missing_shaders.written(),missing_shaders.duplicate(),missing_shaders.invalid(),
        tls_vk_tev::MissingShaderLogger::MAX_UNIQUE);
    missing_shaders.close();
#ifdef TLS_NATIVE_VULKAN
    if(native_renderer){
        log("[TLS Vulkan 6B] XF dirty pages=%llu copied_bytes=%llu",(unsigned long long)tev_capture.xf_page_copies(),(unsigned long long)tev_capture.xf_page_bytes());
        log("[TLS Vulkan perf] capacity flush summary: total=%llu",(unsigned long long)native_capacity_flushes);
        log("[TLS Vulkan 6C] capacity reasons: vertex=%llu draw=%llu XF=%llu events=%llu (reasons may overlap)",(unsigned long long)native_vertex_flushes,(unsigned long long)native_draw_flushes,(unsigned long long)native_xf_flushes,(unsigned long long)native_event_flushes);
        log("[TLS Vulkan perf] XF intern summary: reused=%llu new=%llu",(unsigned long long)tev_capture.intern_hits(),(unsigned long long)tev_capture.intern_new());
    }
    native_renderer.reset(); // retire, free GX resources, then destroy WSI device
#endif
    tls_vk_live_raster::shutdown_live_frame(); // Destroy Vk resources BEFORE VkDevice.
    whole_frame_rgba.clear();whole_frame_triangles.clear();whole_frame_gx_vertices.clear();native_indices.clear();
    whole_frame_tev_states.clear();tev_capture.reset_frame();
    whole_frame_ranges.clear();whole_frame_events.clear();
    unload();
    if (report) { std::fclose(report); report = nullptr; }
}
void toggle_preview() {
#ifdef TLS_NATIVE_VULKAN
    if(native_renderer)return; // no GL preview exists in native mode
#endif
    if(!whole_frame_requested || whole_frame_failed)return;
    whole_frame_show=!whole_frame_show;
    log("F10 display compare: %s", whole_frame_show
        ? "Vulkan preview visible"
        : (continuous_vulkan_stream
            ? "OpenGL output visible; Vulkan GX processing CONTINUES offscreen"
            : "OpenGL output visible; sampled Vulkan diagnostic paused"));
}
bool preview_rgba(const uint8_t*& data,uint64_t& serial) {
    if(!running || !whole_frame_requested || !whole_frame_show || whole_frame_failed || whole_frame_rgba.size()!=640u*528u*4u)return false;
    data=whole_frame_rgba.data();serial=whole_frame_serial;return true;
}
} // namespace tls_vk_live
