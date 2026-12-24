// Native scene bloom utility drawing, using the shared original TLS kernel.
// Runs outside the GX render pass; the caller restores GX state afterwards.
struct SceneBlurGpu {
    Api& vk;
    const tls_graphics::bloom::Settings config;
    const bool dof;
    const int scale;
    H set_layout{},pool{},pipe_layout{},pass{},pipeline{},sampler{},source_sampler{},vs{},fs{};
    struct Target {H image{},memory{},view{},frame{};bool initialized=false;};
    std::array<Target,2> target{};
    static constexpr U MAX_MATCHES=4096;
    U matches=0,alternate_matches=0,active_slot=0;
    H alternate_pool{};
    struct Push {int32_t direction[2],radius;float gain;int32_t output_size[2];};
    static_assert(sizeof(Push)==24 && offsetof(Push,output_size)==16,"Bloom push ABI");
    SceneBlurGpu(Api& a,int mode):vk(a),config(tls_graphics::bloom::settings(mode)),dof(false),scale(1){}
    SceneBlurGpu(Api& a,int width,int height,int s):vk(a),config{width,height,0},dof(true),scale(s){}
    void initialize(){
        DescBinding binding{0,1,1,16,nullptr};DescLayoutInfo dl{32,nullptr,0,1,&binding};
        vk.ok<R(*)(H,const DescLayoutInfo*,const void*,H*)>("vkCreateDescriptorSetLayout",vk.dev,&dl,nullptr,&set_layout);
        DescPoolSize size{1,2*MAX_MATCHES};DescPoolInfo dp{33,nullptr,0,2*MAX_MATCHES,1,&size};
        vk.ok<R(*)(H,const DescPoolInfo*,const void*,H*)>("vkCreateDescriptorPool",vk.dev,&dp,nullptr,&pool);
        PushRange push{16,0,sizeof(Push)};PipelineLayoutInfo pl{30,nullptr,0,1,&set_layout,1,&push};
        vk.ok<R(*)(H,const PipelineLayoutInfo*,const void*,H*)>("vkCreatePipelineLayout",vk.dev,&pl,nullptr,&pipe_layout);
        // Private intermediate and final texture use GL's linear clamp state.
        SamplerInfo linear{31,nullptr,0,1,1,0,2,2,2,0.f,0,1.f,0,0,0.f,0.f,0,0};
        vk.ok<R(*)(H,const SamplerInfo*,const void*,H*)>("vkCreateSampler",vk.dev,&linear,nullptr,&sampler);
        // Original GL EFB texture has default REPEAT wrapping, linear mag,
        // nearest min sampling of the sole mip (NEAREST_MIPMAP_LINEAR).
        SamplerInfo source=linear;source.min=0;source.mipmap=1;source.addressU=source.addressV=source.addressW=0;
        vk.ok<R(*)(H,const SamplerInfo*,const void*,H*)>("vkCreateSampler",vk.dev,&source,nullptr,&source_sampler);
        Attachment color{0,FMT_RGBA8,1,2,0,2,0,LAYOUT_COLOR,LAYOUT_COLOR};
        AttachmentRef ref{0,LAYOUT_COLOR};
        Subpass sub{0,0,0,nullptr,1,&ref,nullptr,nullptr,0,nullptr};
        RenderPassInfo pass_info{38,nullptr,0,1,&color,1,&sub,0,nullptr};
        vk.ok<R(*)(H,const RenderPassInfo*,const void*,H*)>(
            "vkCreateRenderPass",vk.dev,&pass_info,nullptr,&pass);
        if(dof){
            shader(vk,tls_vk_efb_copy_spirv::dof_vert.data(),tls_vk_efb_copy_spirv::dof_vert.size()*4,vs);
            shader(vk,tls_vk_efb_copy_spirv::dof_frag.data(),tls_vk_efb_copy_spirv::dof_frag.size()*4,fs);
        }else{
            shader(vk,tls_vk_efb_copy_spirv::vert.data(),tls_vk_efb_copy_spirv::vert.size()*4,vs);
            shader(vk,tls_vk_efb_copy_spirv::bloom_frag.data(),tls_vk_efb_copy_spirv::bloom_frag.size()*4,fs);
        }
        StageInfo stages[2]={{18,nullptr,0,1,vs,"main",nullptr},
                             {18,nullptr,0,16,fs,"main",nullptr}};
        VertexInput vi{19,nullptr,0,0,nullptr,0,nullptr};
        InputAssembly ia{20,nullptr,0,3,0};
        Viewport viewport{0,0,F(config.width),F(config.height),0,1};
        Rect2 scissors{{0,0},{U(config.width),U(config.height)}};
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
        for(auto& t:target){
            make_image(vk,U(config.width),U(config.height),IMG_COLOR|4u,t.image,t.memory);
            t.view=image_view(vk,t.image);
            FrameInfo fi{37,nullptr,0,pass,1,&t.view,U(config.width),U(config.height),1};
            vk.ok<R(*)(H,const FrameInfo*,const void*,H*)>("vkCreateFramebuffer",vk.dev,&fi,nullptr,&t.frame);
        }
    }
    // Slot-owned descriptor pools. The target images remain GPU-ordered.
    void begin_batch(U slot=0){
        if(slot>1)throw std::logic_error("invalid blur stream slot");
        if(slot!=active_slot){
            if(!alternate_pool){DescPoolSize size{1,2*MAX_MATCHES};DescPoolInfo dp{33,nullptr,0,2*MAX_MATCHES,1,&size};
                vk.ok<R(*)(H,const DescPoolInfo*,const void*,H*)>("vkCreateDescriptorPool",vk.dev,&dp,nullptr,&alternate_pool);}
            std::swap(pool,alternate_pool);std::swap(matches,alternate_matches);active_slot=slot;
        }
        if(matches){vk.ok<R(*)(H,H,U)>("vkResetDescriptorPool",vk.dev,pool,0);matches=0;}
    }
    H record(H command,H input,float gain){
        if(!input||matches>=MAX_MATCHES)throw std::runtime_error("bloom input or descriptor capacity");
        ++matches;
        for(unsigned i=0;i<2;++i){
            auto& t=target[i];
            // Prior reads (from TEV or the previous vertical pass) must finish
            // before reusing either intermediate image for another match.
            barrier(vk,command,t.image,t.initialized?LAYOUT_SHADER:LAYOUT_UNDEF,LAYOUT_COLOR,
                    t.initialized?ACCESS_SHADER_READ:0,ACCESS_COLOR,t.initialized?FRAGMENT_STAGE:TOP,COLOR_STAGE);
            H set{};DescAlloc da{34,nullptr,pool,1,&set_layout};
            vk.ok<R(*)(H,const DescAlloc*,H*)>("vkAllocateDescriptorSets",vk.dev,&da,&set);
            DescImage di{(i||dof)?sampler:source_sampler,i?target[0].view:input,LAYOUT_SHADER};
            DescWrite dw{35,nullptr,set,0,0,1,1,&di,nullptr,nullptr};
            vk.devaddr<void(*)(H,U,const DescWrite*,U,const void*)>("vkUpdateDescriptorSets")(vk.dev,1,&dw,0,nullptr);
            RenderPassBegin begin{43,nullptr,pass,t.frame,{{0,0},{U(config.width),U(config.height)}},0,nullptr};
            vk.devaddr<void(*)(H,const RenderPassBegin*,U)>("vkCmdBeginRenderPass")(command,&begin,0);
            const Viewport vp{0,0,F(config.width),F(config.height),0,1};const Rect2 sc{{0,0},{U(config.width),U(config.height)}};
            vk.devaddr<void(*)(H,U,U,const Viewport*)>("vkCmdSetViewport")(command,0,1,&vp);
            vk.devaddr<void(*)(H,U,U,const Rect2*)>("vkCmdSetScissor")(command,0,1,&sc);
            vk.devaddr<void(*)(H,U,H)>("vkCmdBindPipeline")(command,0,pipeline);
            vk.devaddr<void(*)(H,U,H,U,U,const H*,U,const U*)>("vkCmdBindDescriptorSets")(command,0,pipe_layout,0,1,&set,0,nullptr);
            if(dof){
                struct DofPush {int32_t axis[2];float step;};
                static_assert(sizeof(DofPush)==12);
                const DofPush p{{i?0:1,i?1:0},0.60f*scale};
                vk.devaddr<void(*)(H,H,U,U,U,const void*)>("vkCmdPushConstants")(command,pipe_layout,16,0,sizeof(p),&p);
            }else{
                const Push p{{i?0:1,i?1:0},config.radius,i?gain:1.f,{config.width,config.height}};
                vk.devaddr<void(*)(H,H,U,U,U,const void*)>("vkCmdPushConstants")(command,pipe_layout,16,0,sizeof(p),&p);
            }
            vk.devaddr<void(*)(H,U,U,U,U)>("vkCmdDraw")(command,3,1,0,0);
            vk.devaddr<void(*)(H)>("vkCmdEndRenderPass")(command);
            barrier(vk,command,t.image,LAYOUT_COLOR,LAYOUT_SHADER,ACCESS_COLOR,ACCESS_SHADER_READ,COLOR_STAGE,FRAGMENT_STAGE);
            t.initialized=true;
        }
        return target[1].view;
    }
    ~SceneBlurGpu() noexcept {try{
        auto destroy=[&](const char* name,H h){if(h)vk.devaddr<void(*)(H,H,const void*)>(name)(vk.dev,h,nullptr);};
        destroy("vkDestroyDescriptorPool",pool);destroy("vkDestroyDescriptorPool",alternate_pool);
        for(auto& t:target){destroy("vkDestroyFramebuffer",t.frame);destroy("vkDestroyImageView",t.view);destroy("vkDestroyImage",t.image);destroy("vkFreeMemory",t.memory);}
        destroy("vkDestroyPipeline",pipeline);destroy("vkDestroyShaderModule",vs);destroy("vkDestroyShaderModule",fs);
        destroy("vkDestroyRenderPass",pass);destroy("vkDestroyPipelineLayout",pipe_layout);destroy("vkDestroyDescriptorSetLayout",set_layout);
        destroy("vkDestroySampler",sampler);destroy("vkDestroySampler",source_sampler);
    }catch(...) {}}
};
using BloomGpu=SceneBlurGpu;
