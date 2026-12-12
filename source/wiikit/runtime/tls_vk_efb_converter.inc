// Native Vulkan EFB-to-texture conversion. Uses the exact conversion equations
// of this recompilation's working OpenGL COPY_FS, not an unformatted image blit.
// The SPIR-V modules are produced offline from shaders/efb_copy.{vert,frag}.
// This implementation is isolated from the working OpenGL backend.
struct EfbCopyPush { int32_t rect[4]; int32_t mode[4]; };
static_assert(sizeof(EfbCopyPush)==32,"EFB copy push constant ABI");
struct EfbConverter {
    Api& vk;
    H set_layout{},pool{},set{},pipe_layout{},pass{},pipeline{},sampler{},vs{},fs{};
    const tls_graphics::EfbGeometry geometry;
    EfbConverter(Api& a, Res& res,int scale=1):vk(a),geometry(scale) {
        DescBinding bindings[2]={{0,1,1,16,nullptr},{1,1,1,16,nullptr}};
        DescLayoutInfo dl{32,nullptr,0,2,bindings};
        vk.ok<R(*)(H,const DescLayoutInfo*,const void*,H*)>(
            "vkCreateDescriptorSetLayout",vk.dev,&dl,nullptr,&set_layout);
        DescPoolSize size{1,2};
        DescPoolInfo dp{33,nullptr,0,1,1,&size};
        vk.ok<R(*)(H,const DescPoolInfo*,const void*,H*)>(
            "vkCreateDescriptorPool",vk.dev,&dp,nullptr,&pool);
        DescAlloc alloc{34,nullptr,pool,1,&set_layout};
        vk.ok<R(*)(H,const DescAlloc*,H*)>(
            "vkAllocateDescriptorSets",vk.dev,&alloc,&set);
        SamplerInfo nearest{31,nullptr,0,0,0,0,2,2,2,0.f,0,1.f,0,0,0.f,0.f,0,0};
        vk.ok<R(*)(H,const SamplerInfo*,const void*,H*)>(
            "vkCreateSampler",vk.dev,&nearest,nullptr,&sampler);
        DescImage images[2]={{sampler,res.outputView,LAYOUT_SHADER},
                             {sampler,res.depthView,LAYOUT_DEPTH_READ_ONLY}};
        DescWrite writes[2]={{35,nullptr,set,0,0,1,1,&images[0],nullptr,nullptr},
                             {35,nullptr,set,1,0,1,1,&images[1],nullptr,nullptr}};
        vk.devaddr<void(*)(H,U,const DescWrite*,U,const void*)>(
            "vkUpdateDescriptorSets")(vk.dev,2,writes,0,nullptr);
        PushRange push{16,0,sizeof(EfbCopyPush)};
        PipelineLayoutInfo pl{30,nullptr,0,1,&set_layout,1,&push};
        vk.ok<R(*)(H,const PipelineLayoutInfo*,const void*,H*)>(
            "vkCreatePipelineLayout",vk.dev,&pl,nullptr,&pipe_layout);
        Attachment color{0,FMT_RGBA8,1,2,0,2,0,LAYOUT_COLOR,LAYOUT_COLOR};
        AttachmentRef ref{0,LAYOUT_COLOR};
        Subpass sub{0,0,0,nullptr,1,&ref,nullptr,nullptr,0,nullptr};
        RenderPassInfo pass_info{38,nullptr,0,1,&color,1,&sub,0,nullptr};
        vk.ok<R(*)(H,const RenderPassInfo*,const void*,H*)>(
            "vkCreateRenderPass",vk.dev,&pass_info,nullptr,&pass);
        shader(vk,tls_vk_efb_copy_spirv::vert.data(),tls_vk_efb_copy_spirv::vert.size()*4,vs);
        shader(vk,tls_vk_efb_copy_spirv::frag.data(),tls_vk_efb_copy_spirv::frag.size()*4,fs);
        StageInfo stages[2]={{18,nullptr,0,1,vs,"main",nullptr},
                             {18,nullptr,0,16,fs,"main",nullptr}};
        VertexInput vi{19,nullptr,0,0,nullptr,0,nullptr};
        InputAssembly ia{20,nullptr,0,3,0};
        Viewport viewport{0,0,F(geometry.width()),F(geometry.height()),0,1};
        Rect2 scissors{{0,0},{U(geometry.width()),U(geometry.height())}};
        ViewportState vp{22,nullptr,0,1,&viewport,1,&scissors};
        Raster raster{23,nullptr,0,0,0,0,0,1,0,0,0,0,1};
        Multisample ms{24,nullptr,0,1,0,0,nullptr,0,0};
        DepthStencilInfo depth{25,nullptr,0,0,0,7,0,0,{},{},0,1};
        ColorAttachment attachment{0,1,0,0,1,0,0,0xf};
        ColorBlend blend{26,nullptr,0,0,0,1,&attachment,{0,0,0,0}};
        const U dynamic_states[2]={0,1};
        DynamicStateInfo dyn{27,nullptr,0,2,dynamic_states};
        GraphicsPipeline gp{28,nullptr,0,2,stages,&vi,&ia,nullptr,&vp,&raster,&ms,&depth,
                            &blend,&dyn,pipe_layout,pass,0,nullptr,-1};
        vk.ok<R(*)(H,H,U,const GraphicsPipeline*,const void*,H*)>(
            "vkCreateGraphicsPipelines",vk.dev,vk.pipeline_cache,1,&gp,nullptr,&pipeline);
    }
    ~EfbConverter() noexcept {
        if(!vk.dev)return;
        auto destroy=vk.devaddr<void(*)(H,H,const void*)>("vkDestroyPipeline");
        if(pipeline)destroy(vk.dev,pipeline,nullptr);
        auto sm=vk.devaddr<void(*)(H,H,const void*)>("vkDestroyShaderModule");
        if(vs)sm(vk.dev,vs,nullptr);if(fs)sm(vk.dev,fs,nullptr);
        if(pass)vk.devaddr<void(*)(H,H,const void*)>("vkDestroyRenderPass")(vk.dev,pass,nullptr);
        if(pipe_layout)vk.devaddr<void(*)(H,H,const void*)>("vkDestroyPipelineLayout")(vk.dev,pipe_layout,nullptr);
        if(pool)vk.devaddr<void(*)(H,H,const void*)>("vkDestroyDescriptorPool")(vk.dev,pool,nullptr);
        if(set_layout)vk.devaddr<void(*)(H,H,const void*)>("vkDestroyDescriptorSetLayout")(vk.dev,set_layout,nullptr);
        if(sampler)vk.devaddr<void(*)(H,H,const void*)>("vkDestroySampler")(vk.dev,sampler,nullptr);
    }
    H create_frame(H view,U w,U h) {
        FrameInfo fi{37,nullptr,0,pass,1,&view,w,h,1};
        H frame{};
        vk.ok<R(*)(H,const FrameInfo*,const void*,H*)>("vkCreateFramebuffer",vk.dev,&fi,nullptr,&frame);
        return frame;
    }
    void copy(H command,const EfbTexture& dest,const tls_gx_shared::EfbEvent& e,bool native){
        // Native WiiKit EFB row 0 is the top row, as in COPY_FS and GX.
        const auto rect_scaled=geometry.scaled({e.x,e.y,e.w,e.h});
        const int source_top=tls_vk_gx_projection::efb_rect_y(rect_scaled.y,rect_scaled.h,geometry.height(),native);
        const U fmt=U(e.format)/2u+U(e.format&1u)*8u;
        // Match video.cpp::efb_copy exactly. Pixel format 3 selects EFB Z;
        // BP copy control bit 15 requests intensity conversion for color copies.
        // The two controls are distinct and must never be swapped.
        EfbCopyPush values{{rect_scaled.x,source_top,int(e.half_scale),0},
                           {int(fmt),int(e.source_pixel_format==3),
                            int(e.intensity_format),int(e.source_pixel_format==1)}};
        RenderPassBegin begin{43,nullptr,pass,dest.frame,{{0,0},{dest.w,dest.h}},0,nullptr};
        vk.devaddr<void(*)(H,const RenderPassBegin*,U)>("vkCmdBeginRenderPass")(command,&begin,0);
        vk.devaddr<void(*)(H,U,H)>("vkCmdBindPipeline")(command,0,pipeline);
        vk.devaddr<void(*)(H,U,H,U,U,const H*,U,const U*)>("vkCmdBindDescriptorSets")(
            command,0,pipe_layout,0,1,&set,0,nullptr);
        const Viewport viewport{0,0,F(dest.w),F(dest.h),0,1};
        const Rect2 rect{{0,0},{dest.w,dest.h}};
        vk.devaddr<void(*)(H,U,U,const Viewport*)>("vkCmdSetViewport")(command,0,1,&viewport);
        vk.devaddr<void(*)(H,U,U,const Rect2*)>("vkCmdSetScissor")(command,0,1,&rect);
        vk.devaddr<void(*)(H,H,U,U,U,const void*)>("vkCmdPushConstants")(
            command,pipe_layout,16,0,sizeof(values),&values);
        vk.devaddr<void(*)(H,U,U,U,U)>("vkCmdDraw")(command,3,1,0,0);
        vk.devaddr<void(*)(H)>("vkCmdEndRenderPass")(command);
    }
};
