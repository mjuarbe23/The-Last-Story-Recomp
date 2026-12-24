// Included inside the existing Vulkan raster implementation. A distinct utility
// pass resolves sample zero into the existing single-sample D32F EFB texture.
// The existing EFB converter, XFB capture and CPU readback keep their interfaces.
struct MsaaDepthResolve {
    Api& vk;
    H set_layout{},pool{},set{},sampler{},layout{},pass{},frame{},vs{},fs{},pipeline{};
    U width,height;
    uint64_t calls=0,pixels=0,full_calls=0,cache_hits=0;
    enum Consumer : unsigned {Legacy,Readback,Shadow,Ssao,DepthCopy,ConsumerCount};
    std::array<uint64_t,ConsumerCount> requested{},executed{},resolved_pixels{};
    bool cache_enabled=false;
    bool exact_coverage=true;
    tls_vk_depth_coverage::Coverage coverage;
    uint64_t partial_calls=0,avoided_pixels=0;
    static tls_vk_depth_coverage::Box box(const Rect2& r){return {r.o.x,r.o.y,int32_t(int64_t(r.o.x)+r.e.w),int32_t(int64_t(r.o.y)+r.e.h)};}
    static Rect2 rect(tls_vk_depth_coverage::Box b){return {{b.x,b.y},{U(b.r-b.x),U(b.b-b.y)}};}
    // Conservative exact rectangles: never infer coverage across gaps. A
    // write invalidates every cached rectangle it intersects. Shared depth
    // images remain ordered across GX submissions by the scheduler barrier.
    std::array<Rect2,8> valid{};size_t valid_count=0;
    static bool contains(const Rect2& a,const Rect2& b){
        return a.o.x<=b.o.x&&a.o.y<=b.o.y&&int64_t(a.o.x)+a.e.w>=int64_t(b.o.x)+b.e.w&&int64_t(a.o.y)+a.e.h>=int64_t(b.o.y)+b.e.h;
    }
    static bool overlaps(const Rect2& a,const Rect2& b){
        return int64_t(a.o.x)+a.e.w>b.o.x&&int64_t(b.o.x)+b.e.w>a.o.x&&int64_t(a.o.y)+a.e.h>b.o.y&&int64_t(b.o.y)+b.e.h>a.o.y;
    }
    void mark_write(const Rect2& r){
        if(!cache_enabled)return;
        if(exact_coverage){coverage.write(box(r));return;}
        for(size_t i=0;i<valid_count;){if(overlaps(valid[i],r))valid[i]=valid[--valid_count];else ++i;}
    }
    void remember(const Rect2& r){
        if(!cache_enabled)return;
        if(exact_coverage){coverage.remember(box(r));return;}
        for(size_t i=0;i<valid_count;){if(contains(r,valid[i]))valid[i]=valid[--valid_count];else ++i;}
        if(valid_count==valid.size())valid[0]=valid[--valid_count];
        valid[valid_count++]=r;
    }
    MsaaDepthResolve(Api& api,U w,U h):vk(api),width(w),height(h){
        const char* old=std::getenv("TLS_VK_6D_LEGACY_DEPTH");exact_coverage=!(old&&std::strcmp(old,"1")==0);
    }
    void initialize(Res& res){
        DescBinding binding{0,1,1,16,nullptr};
        DescLayoutInfo dl{32,nullptr,0,1,&binding};
        vk.ok<R(*)(H,const DescLayoutInfo*,const void*,H*)>("vkCreateDescriptorSetLayout",vk.dev,&dl,nullptr,&set_layout);
        DescPoolSize size{1,1};DescPoolInfo dp{33,nullptr,0,1,1,&size};
        vk.ok<R(*)(H,const DescPoolInfo*,const void*,H*)>("vkCreateDescriptorPool",vk.dev,&dp,nullptr,&pool);
        DescAlloc da{34,nullptr,pool,1,&set_layout};
        vk.ok<R(*)(H,const DescAlloc*,H*)>("vkAllocateDescriptorSets",vk.dev,&da,&set);
        SamplerInfo nearest{31,nullptr,0,0,0,0,2,2,2,0.f,0,1.f,0,0,0.f,0.f,0,0};
        vk.ok<R(*)(H,const SamplerInfo*,const void*,H*)>("vkCreateSampler",vk.dev,&nearest,nullptr,&sampler);
        DescImage image{sampler,res.msDepthView,LAYOUT_DEPTH_READ_ONLY};
        DescWrite dw{35,nullptr,set,0,0,1,1,&image,nullptr,nullptr};
        vk.devaddr<void(*)(H,U,const DescWrite*,U,const void*)>("vkUpdateDescriptorSets")(vk.dev,1,&dw,0,nullptr);
        PipelineLayoutInfo pl{30,nullptr,0,1,&set_layout,0,nullptr};
        vk.ok<R(*)(H,const PipelineLayoutInfo*,const void*,H*)>("vkCreatePipelineLayout",vk.dev,&pl,nullptr,&layout);
        Attachment depth{0,FMT_D32_SFLOAT,1,2,0,2,0,LAYOUT_DEPTH,LAYOUT_DEPTH};
        AttachmentRef ref{0,LAYOUT_DEPTH};
        Subpass sub{0,0,0,nullptr,0,nullptr,nullptr,&ref,0,nullptr};
        RenderPassInfo rp{38,nullptr,0,1,&depth,1,&sub,0,nullptr};
        vk.ok<R(*)(H,const RenderPassInfo*,const void*,H*)>("vkCreateRenderPass",vk.dev,&rp,nullptr,&pass);
        FrameInfo fi{37,nullptr,0,pass,1,&res.depthView,width,height,1};
        vk.ok<R(*)(H,const FrameInfo*,const void*,H*)>("vkCreateFramebuffer",vk.dev,&fi,nullptr,&frame);
        shader(vk,tls_vk_efb_copy_spirv::vert.data(),tls_vk_efb_copy_spirv::vert.size()*4,vs);
        shader(vk,tls_vk_efb_copy_spirv::msaa_depth.data(),tls_vk_efb_copy_spirv::msaa_depth.size()*4,fs);
        StageInfo stages[2]={{18,nullptr,0,1,vs,"main",nullptr},{18,nullptr,0,16,fs,"main",nullptr}};
        VertexInput vertex{19,nullptr,0,0,nullptr,0,nullptr};InputAssembly ia{20,nullptr,0,3,0};
        Viewport viewport{0,0,F(width),F(height),0,1};Rect2 scissors{{0,0},{width,height}};
        ViewportState vp{22,nullptr,0,1,&viewport,1,&scissors};Raster raster{23,nullptr,0,0,0,0,0,1,0,0,0,0,1};
        Multisample ms{24,nullptr,0,1,0,0,nullptr,0,0};
        DepthStencilInfo ds{25,nullptr,0,1,1,7,0,0,{},{},0,1};
        ColorBlend blend{26,nullptr,0,0,0,0,nullptr,{0,0,0,0}};
        const U dynamic_scissor=1;
        DynamicStateInfo dyn{27,nullptr,0,1,&dynamic_scissor};
        GraphicsPipeline gp{28,nullptr,0,2,stages,&vertex,&ia,nullptr,&vp,&raster,&ms,&ds,&blend,&dyn,layout,pass,0,nullptr,-1};
        vk.ok<R(*)(H,H,U,const GraphicsPipeline*,const void*,H*)>("vkCreateGraphicsPipelines",vk.dev,vk.pipeline_cache,1,&gp,nullptr,&pipeline);
    }
    void resolve(H cmd,Res& res,Consumer consumer=Legacy){resolve(cmd,res,{{0,0},{width,height}},consumer);}
    void resolve(H cmd,Res& res,const Rect2& request,Consumer consumer=Legacy){
        Rect2 region=request;
        if(region.o.x<0||region.o.y<0||!region.e.w||!region.e.h||
           uint64_t(region.o.x)+region.e.w>width||uint64_t(region.o.y)+region.e.h>height)
            throw std::invalid_argument("invalid MSAA depth resolve region");
        ++requested[consumer];
        if(cache_enabled&&exact_coverage){
            const auto whole=box(region),missing=coverage.missing(whole);
            if(missing.empty()){++cache_hits;avoided_pixels+=whole.area();return;}
            // Resolve at most one exact hole, only if >=25% of requested
            // pixels are already valid. Same sample-zero shader and layout.
            if(missing.area()*4<=whole.area()*3){region=rect(missing);++partial_calls;avoided_pixels+=whole.area()-missing.area();}
        }else if(cache_enabled)for(size_t i=0;i<valid_count;++i)if(contains(valid[i],region)){++cache_hits;return;}
        ++calls;pixels+=uint64_t(region.e.w)*region.e.h;++executed[consumer];resolved_pixels[consumer]+=uint64_t(region.e.w)*region.e.h;
        if(region.e.w==width&&region.e.h==height)++full_calls;
        // Caller has ended the GX render pass. Both source and destination are
        // in depth-attachment layout; restore source for the next GX pass.
        barrier(vk,cmd,res.msDepth,LAYOUT_DEPTH,LAYOUT_DEPTH_READ_ONLY,
                ACCESS_DEPTH_WRITE,ACCESS_SHADER_READ,DEPTH_STAGE,FRAGMENT_STAGE,2);
        // Destination may have been read by a previous copy or CPU readback.
        barrier(vk,cmd,res.depth,LAYOUT_DEPTH,LAYOUT_DEPTH,
                ACCESS_DEPTH_WRITE|0x200u,ACCESS_DEPTH_WRITE,DEPTH_STAGE,DEPTH_STAGE,2);
        RenderPassBegin begin{43,nullptr,pass,frame,region,0,nullptr};
        vk.devaddr<void(*)(H,const RenderPassBegin*,U)>("vkCmdBeginRenderPass")(cmd,&begin,0);
        vk.devaddr<void(*)(H,U,H)>("vkCmdBindPipeline")(cmd,0,pipeline);
        vk.devaddr<void(*)(H,U,U,const Rect2*)>("vkCmdSetScissor")(cmd,0,1,&region);
        vk.devaddr<void(*)(H,U,H,U,U,const H*,U,const U*)>("vkCmdBindDescriptorSets")(cmd,0,layout,0,1,&set,0,nullptr);
        vk.devaddr<void(*)(H,U,U,U,U)>("vkCmdDraw")(cmd,3,1,0,0);
        vk.devaddr<void(*)(H)>("vkCmdEndRenderPass")(cmd);
        barrier(vk,cmd,res.msDepth,LAYOUT_DEPTH_READ_ONLY,LAYOUT_DEPTH,
                ACCESS_SHADER_READ,ACCESS_DEPTH_WRITE|0x200u,FRAGMENT_STAGE,DEPTH_STAGE,2);
        remember(region);
    }
    ~MsaaDepthResolve() noexcept {try{
        auto destroy=[&](const char* name,H h){if(h)vk.devaddr<void(*)(H,H,const void*)>(name)(vk.dev,h,nullptr);};
        destroy("vkDestroyPipeline",pipeline);destroy("vkDestroyShaderModule",fs);destroy("vkDestroyShaderModule",vs);
        destroy("vkDestroyFramebuffer",frame);destroy("vkDestroyRenderPass",pass);destroy("vkDestroyPipelineLayout",layout);
        destroy("vkDestroyDescriptorPool",pool);destroy("vkDestroyDescriptorSetLayout",set_layout);destroy("vkDestroySampler",sampler);
    }catch(...) {}}
};
