// Development execution of TLS self-shadow v3. The EFB color and depth
// are never modified by this effect. The private XFB copy is composited
// before the ordinary ordered XFB capture, matching the OpenGL overlay.
// The scheduler fences each shadow upload slot before reuse;
// the bridge bounds this path to one shadow plan per batch.
struct SelfShadowGpu {
    using Plan=tls_graphics::shadow::Plan;
    using Push=tls_graphics::shadow::PushConstants;
    using Vertex=tls_graphics::shadow::Vertex;
    static constexpr U map_size=tls_graphics::shadow::SMAP;
    Api& vk; U w,h;int scale;
    H output{},outputMem{},outputView{},receiverDepth{},receiverMem{},receiverView{};
    H lightDepth{},lightMem{},lightView{},vertex{},vertexMem{},alternateVertex{},alternateVertexMem{};
    U active_slot=0;
    H sampler{},setLayout{},pool{},set{},layout{},lightPass{},lightFrame{},receiverPass{},receiverFrame{};
    std::array<H,4> modules{};
    std::array<H,3> pipelines{};
    bool ready=false;
    SelfShadowGpu(Api& a,U width,U height,int s):vk(a),w(width),h(height),scale(s){}
    void make_depth(U width,U height,H& image,H& memory){
        const U usage=IMG_DEPTH|4u;
        if(!(msaa_format_mask(vk,FMT_D32_SFLOAT,usage,width,height)&1))
            throw std::runtime_error("self-shadow D32 image unsupported");
        ImageInfo ci{14,nullptr,0,1,FMT_D32_SFLOAT,{width,height,1},1,1,1,0,usage,0,0,nullptr,LAYOUT_UNDEF};
        vk.ok<R(*)(H,const ImageInfo*,const void*,H*)>("vkCreateImage",vk.dev,&ci,nullptr,&image);
        MemReq mr{};vk.devaddr<void(*)(H,H,MemReq*)>("vkGetImageMemoryRequirements")(vk.dev,image,&mr);
        alloc_mem(vk,mr,1,memory);vk.ok<R(*)(H,H,H,Sz)>("vkBindImageMemory",vk.dev,image,memory,0);
    }
    H pipeline(U index){
        const bool light=index==0,overlay=index==2;
        StageInfo stages[2]={{18,nullptr,0,1,modules[light?0:2],"main",nullptr},
                            {18,nullptr,0,16,modules[overlay?3:1],"main",nullptr}};
        const VertexBinding vb{0,sizeof(Vertex),0};
        const VertexAttrib va[4]={{0,0,106,offsetof(Vertex,eye)},{1,0,103,offsetof(Vertex,pixel)},
            {2,0,100,offsetof(Vertex,clipz)},{3,0,100,offsetof(Vertex,clipw)}};
        VertexInput vi{19,nullptr,0,1,&vb,light?1u:4u,va};InputAssembly ia{20,nullptr,0,3,0};
        Viewport v{0,0,F(w),F(h),0,1};Rect2 sc{{0,0},{w,h}};ViewportState vp{22,nullptr,0,1,&v,1,&sc};
        Raster raster{23,nullptr,0,0,0,0,0,1,0,0,0,0,1};Multisample ms{24,nullptr,0,1,0,0,nullptr,0,0};
        // GL v3: LESS for both depth prepasses; EQUAL for receiver overlay.
        DepthStencilInfo ds{25,nullptr,0,1,overlay?0u:1u,overlay?2u:1u,0,0,{},{},0,1};
        const ColorAttachment att{overlay?1u:0u,6,7,0,0,1,0,overlay?7u:0u};
        ColorBlend cb{26,nullptr,0,0,0,light?0u:1u,light?nullptr:&att,{0,0,0,0}};
        const U states[2]={0,1};DynamicStateInfo dyn{27,nullptr,0,2,states};
        GraphicsPipeline gp{28,nullptr,0,2,stages,&vi,&ia,nullptr,&vp,&raster,&ms,&ds,&cb,&dyn,layout,light?lightPass:receiverPass,0,nullptr,-1};H out{};
        vk.ok<R(*)(H,H,U,const GraphicsPipeline*,const void*,H*)>("vkCreateGraphicsPipelines",vk.dev,vk.pipeline_cache,1,&gp,nullptr,&out);return out;
    }
    void initialize(Res& res){
        make_image(vk,w,h,IMG_COLOR|IMG_TX_DST|IMG_TX_SRC,output,outputMem);outputView=image_view(vk,output);
        make_depth(w,h,receiverDepth,receiverMem);receiverView=depth_view(vk,receiverDepth);
        make_depth(map_size,map_size,lightDepth,lightMem);lightView=depth_view(vk,lightDepth);
        make_buffer(vk,tls_graphics::shadow::MAX_VERTS*sizeof(Vertex),0x80,VK_HOST_VISIBLE|VK_HOST_COHERENT,vertex,vertexMem);
        SamplerInfo nearest{31,nullptr,0,0,0,0,2,2,2,0.f,0,1.f,0,0,0.f,0.f,0,0};
        vk.ok<R(*)(H,const SamplerInfo*,const void*,H*)>("vkCreateSampler",vk.dev,&nearest,nullptr,&sampler);
        DescBinding bindings[2]={{6,1,1,16,nullptr},{7,1,1,16,nullptr}};DescLayoutInfo dl{32,nullptr,0,2,bindings};
        vk.ok<R(*)(H,const DescLayoutInfo*,const void*,H*)>("vkCreateDescriptorSetLayout",vk.dev,&dl,nullptr,&setLayout);
        DescPoolSize sz{1,2};DescPoolInfo dp{33,nullptr,0,1,1,&sz};vk.ok<R(*)(H,const DescPoolInfo*,const void*,H*)>("vkCreateDescriptorPool",vk.dev,&dp,nullptr,&pool);
        DescAlloc da{34,nullptr,pool,1,&setLayout};vk.ok<R(*)(H,const DescAlloc*,H*)>("vkAllocateDescriptorSets",vk.dev,&da,&set);
        DescImage images[2]={{sampler,res.depthView,LAYOUT_DEPTH_READ_ONLY},{sampler,lightView,LAYOUT_DEPTH_READ_ONLY}};
        DescWrite writes[2]={{35,nullptr,set,6,0,1,1,&images[0],nullptr,nullptr},{35,nullptr,set,7,0,1,1,&images[1],nullptr,nullptr}};
        vk.devaddr<void(*)(H,U,const DescWrite*,U,const void*)>("vkUpdateDescriptorSets")(vk.dev,2,writes,0,nullptr);
        PushRange range{17,0,sizeof(Push)};PipelineLayoutInfo pl{30,nullptr,0,1,&setLayout,1,&range};
        vk.ok<R(*)(H,const PipelineLayoutInfo*,const void*,H*)>("vkCreatePipelineLayout",vk.dev,&pl,nullptr,&layout);
        // Private light depth pass. No GX or XFB color attachment.
        Attachment light{0,FMT_D32_SFLOAT,1,1,0,2,0,LAYOUT_DEPTH,LAYOUT_DEPTH};AttachmentRef lightRef{0,LAYOUT_DEPTH};
        Subpass ls{0,0,0,nullptr,0,nullptr,nullptr,&lightRef,0,nullptr};RenderPassInfo lp{38,nullptr,0,1,&light,1,&ls,0,nullptr};
        vk.ok<R(*)(H,const RenderPassInfo*,const void*,H*)>("vkCreateRenderPass",vk.dev,&lp,nullptr,&lightPass);
        FrameInfo lf{37,nullptr,0,lightPass,1,&lightView,map_size,map_size,1};vk.ok<R(*)(H,const FrameInfo*,const void*,H*)>("vkCreateFramebuffer",vk.dev,&lf,nullptr,&lightFrame);
        // LOAD the copied XFB color, CLEAR the private receiver depth per group.
        Attachment a[2]={{0,FMT_RGBA8,1,0,0,2,0,LAYOUT_COLOR,LAYOUT_COLOR},
                         {0,FMT_D32_SFLOAT,1,1,0,2,0,LAYOUT_DEPTH,LAYOUT_DEPTH}};
        AttachmentRef color{0,LAYOUT_COLOR},depth{1,LAYOUT_DEPTH};Subpass rs{0,0,0,nullptr,1,&color,nullptr,&depth,0,nullptr};
        RenderPassInfo rp{38,nullptr,0,2,a,1,&rs,0,nullptr};vk.ok<R(*)(H,const RenderPassInfo*,const void*,H*)>("vkCreateRenderPass",vk.dev,&rp,nullptr,&receiverPass);
        H views[2]={outputView,receiverView};FrameInfo rf{37,nullptr,0,receiverPass,2,views,w,h,1};vk.ok<R(*)(H,const FrameInfo*,const void*,H*)>("vkCreateFramebuffer",vk.dev,&rf,nullptr,&receiverFrame);
        auto load=[&](const auto& binary,U i){shader(vk,binary.data(),binary.size()*4,modules[i]);};
        load(tls_vk_efb_copy_spirv::shadow_light,0);load(tls_vk_efb_copy_spirv::shadow_depth,1);
        load(tls_vk_efb_copy_spirv::shadow_receiver,2);load(tls_vk_efb_copy_spirv::shadow_overlay,3);
        for(U i=0;i<3;++i)pipelines[i]=pipeline(i);
    }
    void validate(const Plan& p) const {
        if(p.groups.empty()||p.groups.size()>tls_graphics::shadow::MAX_GROUPS||p.vertices.empty()||p.vertices.size()>tls_graphics::shadow::MAX_VERTS||
           p.copy_x<0||p.copy_y<0||p.copy_w<=0||p.copy_h<=0||p.copy_x>640||p.copy_y>528||p.copy_w>640-p.copy_x||p.copy_h>528-p.copy_y)
            throw std::runtime_error("invalid self-shadow capture");
        for(const auto& g:p.groups)if(g.begin>=g.end||g.end>p.vertices.size()||(g.end-g.begin)%3||g.end-g.begin>tls_graphics::shadow::MAX_GROUP_VERTS)
            throw std::runtime_error("invalid self-shadow draw range");
    }
    void draw(H cmd,U index,const tls_graphics::shadow::Group& group,const Push& push){
        vk.devaddr<void(*)(H,U,H)>("vkCmdBindPipeline")(cmd,0,pipelines[index]);
        if(index==2)vk.devaddr<void(*)(H,U,H,U,U,const H*,U,const U*)>("vkCmdBindDescriptorSets")(cmd,0,layout,0,1,&set,0,nullptr);
        vk.devaddr<void(*)(H,H,U,U,U,const void*)>("vkCmdPushConstants")(cmd,layout,17,0,sizeof(Push),push.data());
        const Sz off=0;vk.devaddr<void(*)(H,U,U,const H*,const Sz*)>("vkCmdBindVertexBuffers")(cmd,0,1,&vertex,&off);
        vk.devaddr<void(*)(H,U,U,U,U)>("vkCmdDraw")(cmd,U(group.end-group.begin),1,U(group.begin),0);
    }
    void viewport(H cmd,const Rect2& rect){
        const Viewport vp{F(rect.o.x),F(rect.o.y),F(rect.e.w),F(rect.e.h),0,1};
        vk.devaddr<void(*)(H,U,U,const Viewport*)>("vkCmdSetViewport")(cmd,0,1,&vp);
        vk.devaddr<void(*)(H,U,U,const Rect2*)>("vkCmdSetScissor")(cmd,0,1,&rect);
    }
    // Called only when the previous batch using this vertex buffer has retired.
    H record(H cmd,Res& res,const Plan& p,U slot=0){
        validate(p);
        if(slot>1)throw std::logic_error("invalid shadow stream slot");
        if(slot!=active_slot){
            if(!alternateVertex)make_buffer(vk,tls_graphics::shadow::MAX_VERTS*sizeof(Vertex),0x80,VK_HOST_VISIBLE|VK_HOST_COHERENT,alternateVertex,alternateVertexMem);
            std::swap(vertex,alternateVertex);std::swap(vertexMem,alternateVertexMem);active_slot=slot;
        }
        void* mapped=nullptr;const Sz bytes=p.vertices.size()*sizeof(Vertex);
        vk.ok<R(*)(H,H,Sz,Sz,U,void**)>("vkMapMemory",vk.dev,vertexMem,0,bytes,0,&mapped);
        std::memcpy(mapped,p.vertices.data(),size_t(bytes));vk.devaddr<void(*)(H,H)>("vkUnmapMemory")(vk.dev,vertexMem);
        const Rect2 crop{{p.copy_x*scale,p.copy_y*scale},{U(p.copy_w*scale),U(p.copy_h*scale)}};
        // Render to an EFB-sized PRIVATE texture. Crop pixels are copied at
        // their physical coordinates, so gl_FragCoord already includes the
        // EFB offset. Remove the original cropped-target offset exactly once.
        barrier(vk,cmd,output,ready?LAYOUT_TRANSFER_SRC:LAYOUT_UNDEF,LAYOUT_TRANSFER_DST,ready?ACCESS_TRANSFER_READ:0,ACCESS_TRANSFER_WRITE,ready?TRANSFER_STAGE:TOP,TRANSFER_STAGE);
        struct Copy{SubLayers src;Offset3 so;SubLayers dst;Offset3 d;Extent3 extent;};static_assert(sizeof(Copy)==68);
        const Copy region{{1,0,0,1},{crop.o.x,crop.o.y,0},{1,0,0,1},{crop.o.x,crop.o.y,0},{crop.e.w,crop.e.h,1}};
        vk.devaddr<void(*)(H,H,U,H,U,U,const Copy*)>("vkCmdCopyImage")(cmd,res.output,LAYOUT_TRANSFER_SRC,output,LAYOUT_TRANSFER_DST,1,&region);
        barrier(vk,cmd,output,LAYOUT_TRANSFER_DST,LAYOUT_COLOR,ACCESS_TRANSFER_WRITE,ACCESS_COLOR|0x80u,TRANSFER_STAGE,COLOR_STAGE);
        barrier(vk,cmd,res.depth,LAYOUT_DEPTH,LAYOUT_DEPTH_READ_ONLY,ACCESS_DEPTH_WRITE|0x200u,ACCESS_SHADER_READ,DEPTH_STAGE,FRAGMENT_STAGE,2);
        barrier(vk,cmd,receiverDepth,ready?LAYOUT_DEPTH:LAYOUT_UNDEF,LAYOUT_DEPTH,ready?ACCESS_DEPTH_WRITE|0x200u:0,ACCESS_DEPTH_WRITE|0x200u,ready?DEPTH_STAGE:TOP,DEPTH_STAGE,2);
        bool light_ready=ready;
        auto begin=vk.devaddr<void(*)(H,const RenderPassBegin*,U)>("vkCmdBeginRenderPass");auto end=vk.devaddr<void(*)(H)>("vkCmdEndRenderPass");
        for(size_t i=0;i<p.groups.size();++i){
            const auto& group=p.groups[i];auto push=tls_graphics::shadow::parameters(p,group,scale,p.strength_index);push[14]=push[15]=0;
            barrier(vk,cmd,lightDepth,light_ready?LAYOUT_DEPTH_READ_ONLY:LAYOUT_UNDEF,LAYOUT_DEPTH,light_ready?ACCESS_SHADER_READ:0,ACCESS_DEPTH_WRITE|0x200u,light_ready?FRAGMENT_STAGE:TOP,DEPTH_STAGE,2);
            const ClearColor z{{1.f,0.f,0.f,0.f}};const Rect2 map{{0,0},{map_size,map_size}};
            RenderPassBegin lb{43,nullptr,lightPass,lightFrame,map,1,&z};begin(cmd,&lb,0);viewport(cmd,map);draw(cmd,0,group,push);end(cmd);
            barrier(vk,cmd,lightDepth,LAYOUT_DEPTH,LAYOUT_DEPTH_READ_ONLY,ACCESS_DEPTH_WRITE,ACCESS_SHADER_READ,DEPTH_STAGE,FRAGMENT_STAGE,2);light_ready=true;
            if(i){
                barrier(vk,cmd,output,LAYOUT_COLOR,LAYOUT_COLOR,ACCESS_COLOR,ACCESS_COLOR|0x80u,COLOR_STAGE,COLOR_STAGE);
                barrier(vk,cmd,receiverDepth,LAYOUT_DEPTH,LAYOUT_DEPTH,ACCESS_DEPTH_WRITE|0x200u,ACCESS_DEPTH_WRITE|0x200u,DEPTH_STAGE,DEPTH_STAGE,2);
            }
            const ClearColor clears[2]={{{0,0,0,0}},z};RenderPassBegin rb{43,nullptr,receiverPass,receiverFrame,crop,2,clears};
            begin(cmd,&rb,0);viewport(cmd,crop);draw(cmd,1,group,push);draw(cmd,2,group,push);end(cmd);
        }
        barrier(vk,cmd,res.depth,LAYOUT_DEPTH_READ_ONLY,LAYOUT_DEPTH,ACCESS_SHADER_READ,ACCESS_DEPTH_WRITE|0x200u,FRAGMENT_STAGE,DEPTH_STAGE,2);
        barrier(vk,cmd,output,LAYOUT_COLOR,LAYOUT_TRANSFER_SRC,ACCESS_COLOR,ACCESS_TRANSFER_READ,COLOR_STAGE,TRANSFER_STAGE);ready=true;return output;
    }
    ~SelfShadowGpu() noexcept {try{
        auto destroy=[&](const char* n,H x){if(x)vk.devaddr<void(*)(H,H,const void*)>(n)(vk.dev,x,nullptr);};
        for(H x:pipelines)destroy("vkDestroyPipeline",x);for(H x:modules)destroy("vkDestroyShaderModule",x);
        destroy("vkDestroyDescriptorPool",pool);destroy("vkDestroyFramebuffer",receiverFrame);destroy("vkDestroyFramebuffer",lightFrame);
        destroy("vkDestroyRenderPass",receiverPass);destroy("vkDestroyRenderPass",lightPass);destroy("vkDestroyPipelineLayout",layout);destroy("vkDestroyDescriptorSetLayout",setLayout);destroy("vkDestroySampler",sampler);
        for(H x:{outputView,receiverView,lightView})destroy("vkDestroyImageView",x);for(H x:{output,receiverDepth,lightDepth})destroy("vkDestroyImage",x);
        destroy("vkDestroyBuffer",vertex);destroy("vkDestroyBuffer",alternateVertex);for(H x:{outputMem,receiverMem,lightMem,vertexMem,alternateVertexMem})destroy("vkFreeMemory",x);
    }catch(...) {}}
};
