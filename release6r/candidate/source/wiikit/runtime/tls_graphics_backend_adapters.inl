// Included inside video.cpp's anonymous namespace after the original GL functions.
// Existing backend operations are retained verbatim; only their ownership changes.
class OpenGLBackend final : public tls_graphics::Backend {
public:
    tls_graphics::Api api() const noexcept override { return tls_graphics::Api::OpenGL; }
    tls_graphics::Capabilities capabilities() const noexcept override { return {6, true}; }
    void open(const char* title) override {
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 4);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 5);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
        SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
        bool debug = std::getenv("WIIKIT_GLDEBUG") != nullptr;
        if (debug) SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_DEBUG_FLAG);
        // 720 lines at the screen's shape unless --window says otherwise;
        // fullscreen is SDL's borderless one at the desktop's mode: the other
        // windows stay, and the picture keeps its shape with bars at the sides
        int w0 = opt.window_w ? opt.window_w : (opt.widescreen ? 1280 : 960), h0 = opt.window_h ? opt.window_h : 720;
        SDL_WindowFlags wflags = SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE;
        if (opt.fullscreen) wflags |= SDL_WINDOW_FULLSCREEN;
        win = SDL_CreateWindow(title, w0, h0, wflags);
        if (!win) rt_die("video: SDL_CreateWindow: %s", SDL_GetError());
        SDL_GLContext ctx = SDL_GL_CreateContext(win);
        if (!ctx) rt_die("video: no OpenGL 4.5 context: %s", SDL_GetError());
        SDL_GL_MakeCurrent(win, ctx);
        SDL_GL_SetSwapInterval(0);                   // VI paces the presents
        if (!gl_load()) rt_die("video: OpenGL functions missing");
        rt_log("video: %s, %s", (const char*)glGetString(GL_RENDERER), (const char*)glGetString(GL_VERSION));
        tls_vk_live::start(); // Experimental offscreen Vulkan device + live GX mirror; GL remains presenter.
        if (debug) {
            glEnable(GL_DEBUG_OUTPUT_SYNCHRONOUS);
            glDebugMessageCallback(gl_debug, nullptr);
        }
    }
    void initialize() override {
        if (opt.scale <= 0) {
            // enough EFB lines for the screen's height at the window's first
            // size: 3 for 1080 or 1440 lines, 2 for 720
            int ww = 0, wh = 0;
            SDL_GetWindowSizeInPixels(win, &ww, &wh);
            float aspect = opt.widescreen ? 16.0f / 9 : 4.0f / 3;
            float sh = std::min((float)wh, (float)ww / aspect);
            S = std::clamp((int)std::ceil(sh / 480 - 0.01f), 1, 4);
        }
        rt_log("video: internal resolution x%d (EFB %d x %d)", S, EFB_W * S, EFB_H * S);
        setup();
        warm_start();
    }
    void poll() override { warm_poll(); }
    void execute_records(const std::vector<uint8_t>& data) override { exec(data); }
    void readback(uint32_t copy_address) override {
        if (copy_address) copy_readback(copy_address); else efb_readback();
    }
    void present_retrace() override { present(); }
    void finish() override { tls_vk_live::finish(); tls_shader_profile_save(); }
};
#ifdef TLS_NATIVE_VULKAN
class VulkanBackend final : public tls_graphics::Backend {
    tls_vk_record_player::Player player_;
public:
    tls_graphics::Api api() const noexcept override { return tls_graphics::Api::Vulkan; }
    tls_graphics::Capabilities capabilities() const noexcept override { return {1, false}; }
    void open(const char* title) override {
        const char* dev_scale=std::getenv("TLS_VK_DEV_SCALE");
        if(opt.scale<1||opt.scale>6||(opt.scale!=1&&(!dev_scale||std::strcmp(dev_scale,"1")!=0)))
            rt_die("native Vulkan currently verified only at --scale 1; higher scales development-only");
        const int w=opt.window_w?opt.window_w:(opt.widescreen?1280:960);
        const int h=opt.window_h?opt.window_h:720;
        win=tls_vk_live::start_native(title,w,h,opt.fullscreen,false,opt.widescreen,opt.scale);
        rt_log("video: NATIVE VULKAN ONLY; no OpenGL context; EFB %dx%d",640*opt.scale,528*opt.scale);
    }
    void initialize() override {} // Native window/device already initialized by open().
    void poll() override {}       // GL-only shader warmup must not execute here.
    void execute_records(const std::vector<uint8_t>& data) override {
        const auto stats=player_.replay(data,{
            []{tls_vk_live::native_flush(true);gx_draw_done_reached();},
            []{tls_vk_live::native_mark_thp_frame();} // FIFO-ordered three-XFB protection.
        });
        cnt.frames+=stats.frames;cnt.draws+=stats.draw;
    }
    void readback(uint32_t copy_address) override {
        std::lock_guard<std::mutex> lk(rb_mx);
        if(copy_address)tls_vk_live::native_read_copy(copy_address,rb_w,rb_h,*rb_rgba);
        else tls_vk_live::native_read_efb(*rb_argb,*rb_z);
        rb_ready=true;rb_cv.notify_all();
    }
    void present_retrace() override {
        int w=0,h=0;SDL_GetWindowSizeInPixels(win,&w,&h);
        if(w>0&&h>0){
            if(video_field_output_enabled())tls_vk_live::native_present(dispatch_field.address,dispatch_field.lines);
            else tls_vk_live::native_present(xfb_addr.load(),vi_lines.load());
            ++cnt.presents;
        }
    }
    void finish() override { tls_vk_live::finish(); }
};
#endif
std::unique_ptr<tls_graphics::Backend> make_graphics_backend(tls_graphics::Api api) {
    switch(api) {
    case tls_graphics::Api::OpenGL: return std::make_unique<OpenGLBackend>();
#ifdef TLS_NATIVE_VULKAN
    case tls_graphics::Api::Vulkan: return std::make_unique<VulkanBackend>();
#else
    case tls_graphics::Api::Vulkan: throw std::runtime_error("Vulkan is not compiled into this build");
#endif
    case tls_graphics::Api::Direct3D12: throw std::runtime_error("Direct3D 12 is not implemented");
    }
    throw std::runtime_error("Invalid graphics API");
}
