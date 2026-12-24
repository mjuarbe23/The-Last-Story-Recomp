// Compile exact adapter implementation with mocked GPU/window functions;
// use the actual Vulkan GX record player and decoder, not a rewritten copy.
#include "video.h"
#include "tls_graphics_backend.hpp"
#include "tls_vk_live_bridge.hpp"
#ifdef TLS_NATIVE_VULKAN
#include "tls_vk_gx_record_player.hpp"
#endif
#include <algorithm>
#include <atomic>
#include <cassert>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>
#include <cstdio>
struct SDL_Window {};
using SDL_WindowFlags=unsigned;
using SDL_GLContext=void*;
enum {SDL_GL_CONTEXT_MAJOR_VERSION,SDL_GL_CONTEXT_MINOR_VERSION,SDL_GL_CONTEXT_PROFILE_MASK,SDL_GL_CONTEXT_PROFILE_CORE,SDL_GL_DOUBLEBUFFER,SDL_GL_CONTEXT_FLAGS,SDL_GL_CONTEXT_DEBUG_FLAG,GL_RENDERER,GL_VERSION,GL_DEBUG_OUTPUT_SYNCHRONOUS};
constexpr SDL_WindowFlags SDL_WINDOW_OPENGL=1,SDL_WINDOW_RESIZABLE=2,SDL_WINDOW_FULLSCREEN=4;
static std::vector<std::string> events;
static SDL_Window window;
static int sw=960,sh=720;
static void ev(const char* s){events.emplace_back(s);}
static void SDL_GL_SetAttribute(int,int){}
static SDL_Window* SDL_CreateWindow(const char*,int,int,SDL_WindowFlags flags){assert(flags&SDL_WINDOW_OPENGL);ev("gl-window");return &window;}
static SDL_GLContext SDL_GL_CreateContext(SDL_Window*){ev("gl-context");return &window;}
static void SDL_GL_MakeCurrent(SDL_Window*,SDL_GLContext){}
static void SDL_GL_SetSwapInterval(int n){assert(n==0);}
static bool gl_load(){return true;}
static const char* glGetString(int){return "test";}
static void glEnable(int){}
static void gl_debug(){}
static void glDebugMessageCallback(void(*)(),void*){}
static const char* SDL_GetError(){return "mock";}
static void SDL_GetWindowSizeInPixels(SDL_Window*,int* w,int* h){*w=sw;*h=sh;}
[[noreturn]] static void rt_die(const char* msg,...){throw std::runtime_error(msg);}
static void rt_log(const char*,...){}
static VideoOptions opt;
static SDL_Window* win=nullptr;
static int S=1;
constexpr int EFB_W=640,EFB_H=528;
static struct {uint64_t frames=0,draws=0,presents=0;} cnt;
static std::mutex rb_mx;
static std::condition_variable rb_cv;
static bool rb_ready=false;
static std::vector<uint32_t> argb,z;
static std::vector<uint8_t> rgba;
static auto* rb_argb=&argb;
static auto* rb_z=&z;
static auto* rb_rgba=&rgba;
static int rb_w=2,rb_h=3;
static std::atomic<uint32_t> xfb_addr{0x1234},vi_lines{480};
static void setup(){ev("gl-setup");}
static void warm_start(){ev("gl-warm-start");}
static void warm_poll(){ev("gl-warm-poll");}
static void exec(const std::vector<uint8_t>&){ev("gl-exec");}
static void efb_readback(){ev("gl-read-efb");}
static void copy_readback(uint32_t a){assert(a==0x5678);ev("gl-read-copy");}
static void present(){ev("gl-present");}
static void tls_shader_profile_save(){ev("gl-profile-save");}
static void gx_draw_done_reached(){ev("gx-finish-irq");}
namespace tls_vk_live {
void start(){ev("legacy-start");}
void finish(){ev("finish");}
#ifdef TLS_NATIVE_VULKAN
SDL_Window* start_native(const char*,int,int,bool,bool vsync,bool,int scale){assert(!vsync&&scale==1);ev("vk-window");return &window;}
void native_mark_thp_frame(){ev("vk-thp");}
void native_flush(bool wait){assert(wait);ev("vk-flush");}
void native_present(uint32_t a,uint32_t lines){assert(a==0x1234&&lines==480);ev("vk-present");}
void native_read_efb(std::vector<uint32_t>& a,std::vector<uint32_t>& b){a={1};b={2};ev("vk-read-efb");}
void native_read_copy(uint32_t a,int w,int h,std::vector<uint8_t>& b){assert(a==0x5678&&w==2&&h==3);b={3};ev("vk-read-copy");}
#endif
void bp(uint32_t){ev("bp");}
void xf(uint16_t,uint16_t,const uint8_t*){ev("xf");}
void texup(uint8_t,uint32_t,uint16_t,uint16_t,uint8_t,const uint8_t*,size_t){ev("texup");}
void texbind(uint8_t,uint32_t){ev("texbind");}
void texretire(uint32_t){ev("texretire");}
void texefb(uint8_t,uint32_t){ev("texefb");}
void draw(uint8_t,uint8_t,const uint8_t*,uint32_t,uint32_t){ev("draw");}
void frame(){ev("frame");}
}
#include "tls_graphics_backend_adapters.inl"
using tls_graphics::Api;
template<class F> static void rejects(F f){bool threw=false;try{f();}catch(const std::exception&){threw=true;}assert(threw);}
int main(){
 assert(tls_graphics::parse_api("")==Api::OpenGL);
 assert(tls_graphics::parse_api("gl")==Api::OpenGL);
 assert(tls_graphics::parse_api("opengl")==Api::OpenGL);
 assert(tls_graphics::parse_api("vulkan")==Api::Vulkan);
 assert(tls_graphics::parse_api("d3d12")==Api::Direct3D12);
 rejects([]{tls_graphics::parse_api("bad");});
 rejects([]{make_graphics_backend(Api::Direct3D12);});
 auto gl=make_graphics_backend(Api::OpenGL);
 assert(gl->capabilities().max_efb_scale==6&&gl->capabilities().gl_enhancement_path);
 opt.scale=0;gl->open("test");gl->initialize();assert(S==2);gl->poll();gl->execute_records({VC_FRAME});gl->readback(0);gl->readback(0x5678);gl->present_retrace();gl->finish();
 assert((events==std::vector<std::string>{"gl-window","gl-context","legacy-start","gl-setup","gl-warm-start","gl-warm-poll","gl-exec","gl-read-efb","gl-read-copy","gl-present","finish","gl-profile-save"}));
#ifdef TLS_NATIVE_VULKAN
 events.clear();auto vk=make_graphics_backend(Api::Vulkan);
 assert(vk->capabilities().max_efb_scale==1&&!vk->capabilities().gl_enhancement_path);
 opt.scale=3;rejects([&]{vk->open("test");});assert(events.empty());opt.scale=1;
 vk->open("test");vk->initialize();vk->poll();
 // real decoder tests split records, ordering, completion and THP marker
 vk->execute_records({VC_BP,1,2,3,4,VC_FRAME});
 vk->execute_records({VC_THP_FRAME,VC_DRAWDONE,VC_FRAME});assert(cnt.frames==2);
 vk->execute_records({VC_TEXRETIRE,1,0,0,0});
 rejects([&]{vk->execute_records({VC_TEXRETIRE,0,0,0,0});});
 rejects([&]{vk->execute_records({VC_TEXRETIRE,1});});
 vk->readback(0);assert(rb_ready&&argb[0]==1&&z[0]==2);rb_ready=false;
 vk->readback(0x5678);assert(rb_ready&&rgba[0]==3);
 sw=0;vk->present_retrace();assert(cnt.presents==0);sw=960;vk->present_retrace();assert(cnt.presents==1);
 vk->finish();
 assert((events==std::vector<std::string>{"vk-window","bp","frame","vk-thp","vk-flush","gx-finish-irq","frame","texretire","vk-read-efb","vk-read-copy","vk-present","finish"}));
 puts("PASS dual API: actual adapters + actual GX record player, window isolation, scale gate, readback, completion, presentation, shutdown");
#else
 rejects([]{make_graphics_backend(Api::Vulkan);});
 puts("PASS OpenGL-only: actual GL adapter, default selection, unsupported API rejection, lifecycle/readback/presentation");
#endif
}
