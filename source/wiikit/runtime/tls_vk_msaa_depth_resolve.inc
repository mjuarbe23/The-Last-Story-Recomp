// Included inside the existing Vulkan raster implementation. A distinct utility
// pass resolves sample zero into the existing single-sample D32F EFB texture.
// The existing EFB converter, XFB capture and CPU readback keep their interfaces.
struct MsaaDepthResolve {
    Api& vk;
    H set_layout{},pool{},set{},sampler{},layout{},pass{},frame{},vs{},fs{},pipeline{};
    U width,height;
    MsaaDepthResolve(Api& api,U w,U h):vk(api),width(w),height(h){}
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
        GraphicsPipeline gp{28,nullptr,0,2,stages,&vertex,&ia,nullptr,&vp,&raster,&ms,&ds,&blend,nullptr,layout,pass,0,nullptr,-1};
        vk.ok<R(*)(H,H,U,const GraphicsPipeline*,const void*,H*)>("vkCreateGraphicsPipelines",vk.dev,vk.pipeline_cache,1,&gp,nullptr,&pipeline);
    }
    void resolve(H cmd,Res& res){
        // Caller has ended the GX render pass. Both source and destination are
        // in depth-attachment layout; restore source for the next GX pass.
        barrier(vk,cmd,res.msDepth,LAYOUT_DEPTH,LAYOUT_DEPTH_READ_ONLY,
                ACCESS_DEPTH_WRITE,ACCESS_SHADER_READ,DEPTH_STAGE,FRAGMENT_STAGE,2);
        // Destination may have been read by a previous copy or CPU readback.
        barrier(vk,cmd,res.depth,LAYOUT_DEPTH,LAYOUT_DEPTH,
                ACCESS_DEPTH_WRITE|0x200u,ACCESS_DEPTH_WRITE,DEPTH_STAGE,DEPTH_STAGE,2);
        RenderPassBegin begin{43,nullptr,pass,frame,{{0,0},{width,height}},0,nullptr};
        vk.devaddr<void(*)(H,const RenderPassBegin*,U)>("vkCmdBeginRenderPass")(cmd,&begin,0);
        vk.devaddr<void(*)(H,U,H)>("vkCmdBindPipeline")(cmd,0,pipeline);
        vk.devaddr<void(*)(H,U,H,U,U,const H*,U,const U*)>("vkCmdBindDescriptorSets")(cmd,0,layout,0,1,&set,0,nullptr);
        vk.devaddr<void(*)(H,U,U,U,U)>("vkCmdDraw")(cmd,3,1,0,0);
        vk.devaddr<void(*)(H)>("vkCmdEndRenderPass")(cmd);
        barrier(vk,cmd,res.msDepth,LAYOUT_DEPTH_READ_ONLY,LAYOUT_DEPTH,
                ACCESS_SHADER_READ,ACCESS_DEPTH_WRITE|0x200u,FRAGMENT_STAGE,DEPTH_STAGE,2);
    }
    ~MsaaDepthResolve() noexcept {try{
        auto destroy=[&](const char* name,H h){if(h)vk.devaddr<void(*)(H,H,const void*)>(name)(vk.dev,h,nullptr);};
        destroy("vkDestroyPipeline",pipeline);destroy("vkDestroyShaderModule",fs);destroy("vkDestroyShaderModule",vs);
        destroy("vkDestroyFramebuffer",frame);destroy("vkDestroyRenderPass",pass);destroy("vkDestroyPipelineLayout",layout);
        destroy("vkDestroyDescriptorPool",pool);destroy("vkDestroyDescriptorSetLayout",set_layout);destroy("vkDestroySampler",sampler);
    }catch(...) {}}
};
