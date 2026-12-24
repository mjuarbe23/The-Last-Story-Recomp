// Explicit GX PE write-mask clears. vkCmdClearAttachments has no per-channel
// color mask, so it is wrong for RGB-only and alpha-only EFB clears.
// This matches the pipeline + masked color attachment approach used by Dolphin.
// The shader uses an RGBA push constant; only enabled attachment channels write.
struct EfbMaskedClear {
    Api& vk;
    H pipeline_layout{},vs{},fs{},rgb_pipeline{},alpha_pipeline{};
    const tls_graphics::EfbGeometry geometry;
    explicit EfbMaskedClear(Api& a,Res& res,int scale=1,U samples=1):vk(a),geometry(scale) {
        PushRange push{16u,0u,16u};
        PipelineLayoutInfo pli{30,nullptr,0,0,nullptr,1,&push};
        vk.ok<R(*)(H,const PipelineLayoutInfo*,const void*,H*)>(
            "vkCreatePipelineLayout",vk.dev,&pli,nullptr,&pipeline_layout);
        shader(vk,tls_vk_efb_copy_spirv::vert.data(),
               tls_vk_efb_copy_spirv::vert.size()*4,vs);
        shader(vk,tls_vk_efb_copy_spirv::mask_frag.data(),
               tls_vk_efb_copy_spirv::mask_frag.size()*4,fs);
        StageInfo stages[2]={{18,nullptr,0,1,vs,"main",nullptr},
                             {18,nullptr,0,16,fs,"main",nullptr}};
        VertexInput vertex{19,nullptr,0,0,nullptr,0,nullptr};
        InputAssembly assembly{20,nullptr,0,3,0};
        Viewport viewport{0,0,F(geometry.width()),F(geometry.height()),0,1};
        Rect2 scissor{{0,0},{U(geometry.width()),U(geometry.height())}};
        ViewportState vp{22,nullptr,0,1,&viewport,1,&scissor};
        Raster raster{23,nullptr,0,0,0,0,0,1,0,0,0,0,1};
        Multisample ms{24,nullptr,0,samples,0,0,nullptr,0,0};
        DepthStencilInfo ds{25,nullptr,0,0,0,7,0,0,{},{},0,1};
        const U dynamic_scissor=1;
        DynamicStateInfo dynamic{27,nullptr,0,1,&dynamic_scissor};
        auto make_pipeline=[&](U channels,H& handle){
            ColorAttachment attachment{0,1,0,0,1,0,0,channels};
            ColorBlend blend{26,nullptr,0,0,0,1,&attachment,{0,0,0,0}};
            GraphicsPipeline gp{28,nullptr,0,2,stages,&vertex,&assembly,nullptr,
                                &vp,&raster,&ms,&ds,&blend,&dynamic,
                                pipeline_layout,res.pass,0,nullptr,-1};
            vk.ok<R(*)(H,H,U,const GraphicsPipeline*,const void*,H*)>(
                "vkCreateGraphicsPipelines",vk.dev,vk.pipeline_cache,1,&gp,nullptr,&handle);
        };
        make_pipeline(0x7u,rgb_pipeline);    // R/G/B only, preserve alpha
        make_pipeline(0x8u,alpha_pipeline);  // alpha only, preserve R/G/B
    }
    ~EfbMaskedClear() noexcept {
        if(!vk.dev)return;
        auto destroy_pipeline=vk.devaddr<void(*)(H,H,const void*)>("vkDestroyPipeline");
        if(rgb_pipeline)destroy_pipeline(vk.dev,rgb_pipeline,nullptr);
        if(alpha_pipeline)destroy_pipeline(vk.dev,alpha_pipeline,nullptr);
        auto destroy_module=vk.devaddr<void(*)(H,H,const void*)>("vkDestroyShaderModule");
        if(vs)destroy_module(vk.dev,vs,nullptr);
        if(fs)destroy_module(vk.dev,fs,nullptr);
        if(pipeline_layout)
            vk.devaddr<void(*)(H,H,const void*)>("vkDestroyPipelineLayout")(
                vk.dev,pipeline_layout,nullptr);
    }
    void clear(H cmd,const tls_gx_shared::EfbEvent& e,bool native) {
        if(e.color_write==e.alpha_write || !e.w || !e.h)
            throw std::runtime_error("EFB masked clear requires exactly one write channel group");
        const H pipeline=e.color_write ? rgb_pipeline : alpha_pipeline;
        const auto r=geometry.scaled({e.x,e.y,e.w,e.h});
        const Rect2 rect{{r.x,int32_t(tls_vk_gx_projection::efb_rect_y(r.y,r.h,geometry.height(),native))},{U(r.w),U(r.h)}};
        const F rgba[4]={F((e.color_rgba>>24)&255u)/255.f,
                         F((e.color_rgba>>16)&255u)/255.f,
                         F((e.color_rgba>>8)&255u)/255.f,
                         F(e.color_rgba&255u)/255.f};
        vk.devaddr<void(*)(H,U,H)>("vkCmdBindPipeline")(cmd,0,pipeline);
        vk.devaddr<void(*)(H,U,U,const Rect2*)>("vkCmdSetScissor")(cmd,0,1,&rect);
        vk.devaddr<void(*)(H,H,U,U,U,const void*)>("vkCmdPushConstants")(
            cmd,pipeline_layout,16u,0,16u,rgba);
        vk.devaddr<void(*)(H,U,U,U,U)>("vkCmdDraw")(cmd,3,1,0,0);
    }
};
