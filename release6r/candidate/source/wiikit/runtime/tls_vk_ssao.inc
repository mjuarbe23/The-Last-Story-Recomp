// SSAO v08: private depth snapshot, two half-resolution R16F passes, then
// in-place RGB-only late composite. GL master plus Vulkan-only contact tuning.
struct SsaoGpu {
    Api& vk; U w,h,aw,ah,samples; int mode;
    H depth{},depthMem{},depthView{},sampler{},setLayout{},pool{},layout{},pass{},vs{};
    std::array<H,3> fs{},pipelines{},sets{};
    H debug_pipeline{};
    struct Target{H image{},mem{},view{},frame{};bool ready=false;};
    std::array<Target,2> targets{};
    bool snapped=false;
    struct AoPush{float a[4],b[4],sign[2],inv[2],viewport[4];};
    struct FilterPush{float inv[2],pad[2],b[4],viewport[4];};
    struct BlendPush{float inv[2];int32_t mode,pad;float b[4],viewport[4];};
    static_assert(sizeof(AoPush)==64 && sizeof(FilterPush)==48 && sizeof(BlendPush)==48);
    static_assert(offsetof(AoPush,viewport)==48 && offsetof(FilterPush,viewport)==32 && offsetof(BlendPush,viewport)==32);
    static_assert(offsetof(FilterPush,b)==16 && offsetof(BlendPush,b)==16);
    SsaoGpu(Api& a,U width,U height,U smp,int m):vk(a),w(width),h(height),aw((w+1)/2),ah((h+1)/2),samples(smp),mode(m){}
    H pipeline(H rp,H fragment,U count,const ColorAttachment& att){
        StageInfo stages[2]={{18,nullptr,0,1,vs,"main",nullptr},{18,nullptr,0,16,fragment,"main",nullptr}};
        VertexInput vi{19,nullptr,0,0,nullptr,0,nullptr};InputAssembly ia{20,nullptr,0,3,0};
        Viewport v{0,0,F(w),F(h),0,1};Rect2 sc{{0,0},{w,h}};ViewportState vp{22,nullptr,0,1,&v,1,&sc};
        Raster raster{23,nullptr,0,0,0,0,0,1,0,0,0,0,1};Multisample ms{24,nullptr,0,count,0,0,nullptr,0,0};
        DepthStencilInfo ds{25,nullptr,0,0,0,7,0,0,{},{},0,1};ColorBlend cb{26,nullptr,0,0,0,1,&att,{0,0,0,0}};
        const U states[2]={0,1};DynamicStateInfo dyn{27,nullptr,0,2,states};
        GraphicsPipeline gp{28,nullptr,0,2,stages,&vi,&ia,nullptr,&vp,&raster,&ms,&ds,&cb,&dyn,layout,rp,0,nullptr,-1};H out{};
        vk.ok<R(*)(H,H,U,const GraphicsPipeline*,const void*,H*)>("vkCreateGraphicsPipelines",vk.dev,vk.pipeline_cache,1,&gp,nullptr,&out);return out;
    }
    void initialize(Res& res,int scale){
        constexpr U R16F=76;
        if(!(msaa_format_mask(vk,R16F,IMG_COLOR|4u,aw,ah)&1))throw std::runtime_error("SSAO R16F target unsupported");
        make_depth_image(vk,depth,depthMem,scale);depthView=depth_view(vk,depth);
        SamplerInfo nearest{31,nullptr,0,0,0,0,2,2,2,0.f,0,1.f,0,0,0.f,0.f,0,0};
        vk.ok<R(*)(H,const SamplerInfo*,const void*,H*)>("vkCreateSampler",vk.dev,&nearest,nullptr,&sampler);
        DescBinding bindings[2]={{0,1,1,16,nullptr},{1,1,1,16,nullptr}};DescLayoutInfo dl{32,nullptr,0,2,bindings};
        vk.ok<R(*)(H,const DescLayoutInfo*,const void*,H*)>("vkCreateDescriptorSetLayout",vk.dev,&dl,nullptr,&setLayout);
        DescPoolSize size{1,6};DescPoolInfo dp{33,nullptr,0,3,1,&size};vk.ok<R(*)(H,const DescPoolInfo*,const void*,H*)>("vkCreateDescriptorPool",vk.dev,&dp,nullptr,&pool);
        H layouts[3]={setLayout,setLayout,setLayout};DescAlloc da{34,nullptr,pool,3,layouts};vk.ok<R(*)(H,const DescAlloc*,H*)>("vkAllocateDescriptorSets",vk.dev,&da,sets.data());
        PushRange range{16,0,sizeof(AoPush)};PipelineLayoutInfo pl{30,nullptr,0,1,&setLayout,1,&range};vk.ok<R(*)(H,const PipelineLayoutInfo*,const void*,H*)>("vkCreatePipelineLayout",vk.dev,&pl,nullptr,&layout);
        Attachment color{0,R16F,1,2,0,2,0,LAYOUT_COLOR,LAYOUT_COLOR};AttachmentRef ref{0,LAYOUT_COLOR};Subpass sub{0,0,0,nullptr,1,&ref,nullptr,nullptr,0,nullptr};RenderPassInfo pi{38,nullptr,0,1,&color,1,&sub,0,nullptr};
        vk.ok<R(*)(H,const RenderPassInfo*,const void*,H*)>("vkCreateRenderPass",vk.dev,&pi,nullptr,&pass);
        for(auto& t:targets){
            ImageInfo ci{14,nullptr,0,1,R16F,{aw,ah,1},1,1,1,0,IMG_COLOR|4u,0,0,nullptr,LAYOUT_UNDEF};
            vk.ok<R(*)(H,const ImageInfo*,const void*,H*)>("vkCreateImage",vk.dev,&ci,nullptr,&t.image);MemReq mr{};vk.devaddr<void(*)(H,H,MemReq*)>("vkGetImageMemoryRequirements")(vk.dev,t.image,&mr);alloc_mem(vk,mr,1,t.mem);vk.ok<R(*)(H,H,H,Sz)>("vkBindImageMemory",vk.dev,t.image,t.mem,0);
            ImageViewInfo vi{15,nullptr,0,t.image,1,R16F,{0,0,0,0},{1,0,1,0,1}};vk.ok<R(*)(H,const ImageViewInfo*,const void*,H*)>("vkCreateImageView",vk.dev,&vi,nullptr,&t.view);
            FrameInfo fi{37,nullptr,0,pass,1,&t.view,aw,ah,1};vk.ok<R(*)(H,const FrameInfo*,const void*,H*)>("vkCreateFramebuffer",vk.dev,&fi,nullptr,&t.frame);
        }
        for(U i=0;i<3;++i){DescImage img[2]={{sampler,depthView,LAYOUT_SHADER},{sampler,(i&&mode==2)?targets[i-1].view:depthView,LAYOUT_SHADER}};DescWrite wr[2]={{35,nullptr,sets[i],0,0,1,1,&img[0],nullptr,nullptr},{35,nullptr,sets[i],1,0,1,1,&img[1],nullptr,nullptr}};vk.devaddr<void(*)(H,U,const DescWrite*,U,const void*)>("vkUpdateDescriptorSets")(vk.dev,2,wr,0,nullptr);}
        const auto& v=tls_vk_efb_copy_spirv::vert;shader(vk,v.data(),v.size()*4,vs);
        const auto load=[&](const auto& src,U i){shader(vk,src.data(),src.size()*4,fs[i]);};load(tls_vk_efb_copy_spirv::ssao_ao,0);load(tls_vk_efb_copy_spirv::ssao_filter,1);load(tls_vk_efb_copy_spirv::ssao_blend,2);
        const ColorAttachment opaque{0,1,0,0,1,0,0,1};pipelines[0]=pipeline(pass,fs[0],1,opaque);pipelines[1]=pipeline(pass,fs[1],1,opaque);
        // GL mask: SRC_ALPHA/ONE_MINUS_SRC_ALPHA; preview: ZERO/SRC_COLOR.
        // Alpha and depth untouched; MSAA RGB samples modified in place.
        const ColorAttachment blend{1,mode==1?6u:0u,mode==1?7u:2u,0,0,1,0,7};pipelines[2]=pipeline(res.pass,fs[2],samples,blend);
        if(mode==2){const ColorAttachment debug{0,1,0,0,1,0,0,7};debug_pipeline=pipeline(res.pass,fs[2],samples,debug);}
    }
    void snapshot(H cmd,Res& res){
        barrier(vk,cmd,res.depth,LAYOUT_DEPTH,LAYOUT_TRANSFER_SRC,ACCESS_DEPTH_WRITE|0x200u,ACCESS_TRANSFER_READ,DEPTH_STAGE,TRANSFER_STAGE,2);
        barrier(vk,cmd,depth,snapped?LAYOUT_SHADER:LAYOUT_UNDEF,LAYOUT_TRANSFER_DST,snapped?ACCESS_SHADER_READ:0,ACCESS_TRANSFER_WRITE,snapped?FRAGMENT_STAGE:TOP,TRANSFER_STAGE,2);
        struct Copy{SubLayers src;Offset3 so;SubLayers dst;Offset3 d;Extent3 extent;};static_assert(sizeof(Copy)==68);
        const Copy region{{2,0,0,1},{0,0,0},{2,0,0,1},{0,0,0},{w,h,1}};
        vk.devaddr<void(*)(H,H,U,H,U,U,const Copy*)>("vkCmdCopyImage")(cmd,res.depth,LAYOUT_TRANSFER_SRC,depth,LAYOUT_TRANSFER_DST,1,&region);
        barrier(vk,cmd,depth,LAYOUT_TRANSFER_DST,LAYOUT_SHADER,ACCESS_TRANSFER_WRITE,ACCESS_SHADER_READ,TRANSFER_STAGE,FRAGMENT_STAGE,2);
        barrier(vk,cmd,res.depth,LAYOUT_TRANSFER_SRC,LAYOUT_DEPTH,ACCESS_TRANSFER_READ,ACCESS_DEPTH_WRITE|0x200u,TRANSFER_STAGE,DEPTH_STAGE,2);snapped=true;
    }
    template<class Push>void record(H cmd,U index,U width,U height,const Push& push){
        Viewport vp{0,0,F(width),F(height),0,1};Rect2 sc{{0,0},{width,height}};
        vk.devaddr<void(*)(H,U,U,const Viewport*)>("vkCmdSetViewport")(cmd,0,1,&vp);vk.devaddr<void(*)(H,U,U,const Rect2*)>("vkCmdSetScissor")(cmd,0,1,&sc);
        const bool diagnostic=index==2 && mode>=3;
        const U set_index=diagnostic?(mode==3?1u:mode==5?0u:2u):index;
        vk.devaddr<void(*)(H,U,H)>("vkCmdBindPipeline")(cmd,0,diagnostic?debug_pipeline:pipelines[index]);
        vk.devaddr<void(*)(H,U,H,U,U,const H*,U,const U*)>("vkCmdBindDescriptorSets")(cmd,0,layout,0,1,&sets[set_index],0,nullptr);
        vk.devaddr<void(*)(H,H,U,U,U,const void*)>("vkCmdPushConstants")(cmd,layout,16,0,sizeof(Push),&push);vk.devaddr<void(*)(H,U,U,U,U)>("vkCmdDraw")(cmd,3,1,0,0);
    }
    template<class Push>void half_pass(H cmd,U index,const Push& push){
        auto& t=targets[index];barrier(vk,cmd,t.image,t.ready?LAYOUT_SHADER:LAYOUT_UNDEF,LAYOUT_COLOR,t.ready?ACCESS_SHADER_READ:0,ACCESS_COLOR,t.ready?FRAGMENT_STAGE:TOP,COLOR_STAGE);
        RenderPassBegin begin{43,nullptr,pass,t.frame,{{0,0},{aw,ah}},0,nullptr};vk.devaddr<void(*)(H,const RenderPassBegin*,U)>("vkCmdBeginRenderPass")(cmd,&begin,0);record(cmd,index,aw,ah,push);vk.devaddr<void(*)(H)>("vkCmdEndRenderPass")(cmd);
        barrier(vk,cmd,t.image,LAYOUT_COLOR,LAYOUT_SHADER,ACCESS_COLOR,ACCESS_SHADER_READ,COLOR_STAGE,FRAGMENT_STAGE);t.ready=true;
    }
    void prepare(H cmd,const std::array<float,10>& cam,const std::array<float,4>& rect){
        if(mode!=2&&mode!=3&&mode!=4)return;AoPush a{};std::copy_n(cam.data(),4,a.a);std::copy_n(cam.data()+4,4,a.b);std::copy_n(cam.data()+8,2,a.sign);a.inv[0]=1.f/aw;a.inv[1]=1.f/ah;std::copy_n(rect.data(),4,a.viewport);half_pass(cmd,0,a);
        if(mode==3)return;
        FilterPush f{{1.f/aw,1.f/ah},{},{},{}};std::copy_n(cam.data()+4,4,f.b);std::copy_n(rect.data(),4,f.viewport);half_pass(cmd,1,f);
    }
    void composite(H cmd,const std::array<float,10>& cam,const std::array<float,4>& rect){BlendPush b{{1.f/w,1.f/h},mode,0,{},{}};std::copy_n(cam.data()+4,4,b.b);std::copy_n(rect.data(),4,b.viewport);record(cmd,2,w,h,b);}
    ~SsaoGpu() noexcept{try{auto destroy=[&](const char* n,H x){if(x)vk.devaddr<void(*)(H,H,const void*)>(n)(vk.dev,x,nullptr);};destroy("vkDestroyDescriptorPool",pool);for(H x:pipelines)destroy("vkDestroyPipeline",x);destroy("vkDestroyPipeline",debug_pipeline);for(H x:fs)destroy("vkDestroyShaderModule",x);destroy("vkDestroyShaderModule",vs);for(auto& t:targets){destroy("vkDestroyFramebuffer",t.frame);destroy("vkDestroyImageView",t.view);destroy("vkDestroyImage",t.image);destroy("vkFreeMemory",t.mem);}destroy("vkDestroyImageView",depthView);destroy("vkDestroyImage",depth);destroy("vkFreeMemory",depthMem);destroy("vkDestroyRenderPass",pass);destroy("vkDestroyPipelineLayout",layout);destroy("vkDestroyDescriptorSetLayout",setLayout);destroy("vkDestroySampler",sampler);}catch(...) {}}
};
