// ISOLATED native Vulkan TEV implementation. Included inside the raster's
// anonymous namespace, following GpuTexture and EfbTexture definitions.
// No OpenGL state is mutated. Draws are opt-in until GPU parity testing.
// Rejections are counted by reason; missing texture versions are never
// silently substituted with a later upload at the same guest address.
enum class DescFailure : unsigned {
    None=0, InvalidState, IncompleteBinding, PoolExhausted,
    DecodedTextureAbsent, DecodedTextureWrongVersion,
    EfbTextureAbsent, EfbCopyNotReady, InvalidTextureSource, Count
};
struct DescBufferInfo { H buffer; Sz offset, range; };
static_assert(sizeof(DescBufferInfo)==24,"VkDescriptorBufferInfo x64 ABI");
struct TEVGpu {
    static constexpr U MAX_SETS=4096;
    static constexpr U MAX_XF=1024;
    static constexpr U PS_STRIDE=512;
    static constexpr U XF_STRIDE=16896; // round_up(0x1058*4, 256)
    static constexpr U XF_A_BYTES=16384;
    static constexpr U XF_B_BYTES=352;
    static_assert(XF_STRIDE%256u==0u && PS_STRIDE%256u==0u);
    static_assert(sizeof(tls_vk_tev::XFState)==XF_A_BYTES+XF_B_BYTES);
    Api& vk;
    Res& res;
    H raw_vertex{},raw_memory{},ps_buffer{},ps_memory{},xf_buffer{},xf_memory{};
    H layout{},pool{},pipeline_layout{},line_module{},point_module{};
    #ifdef TLS_NATIVE_VULKAN
    static constexpr U PROGRAM_LIMIT=tls_vk_runtime_shaders::LIMIT;
#else
    static constexpr U PROGRAM_LIMIT=88;
#endif
    std::array<H,PROGRAM_LIMIT> vert_modules{},frag_modules{};
    std::unordered_map<uint64_t,H> samplers;
    U set_count=0;
    std::unordered_map<const tls_vk_tev::XFState*, U> xf_offsets;
    std::vector<U> draw_xf_offsets;
    bool enabled=false;
    const bool native_mips;

    const tls_vk_tev::FilterOverrides filtering;
    TEVGpu(Api& a,Res& r,bool native,float limit=1.f):vk(a),res(r),native_mips(native),filtering(tls_vk_tev::FilterOverrides::from_env(limit)){}
    void initialize(){
        if(!tls_vk_tev_spirv::available)
            throw std::runtime_error("TEV GPU mode requested, but all-88 SPIR-V pack is missing; run compile_full_tev.py first");
        make_buffer(vk,(MAX_LIVE_FLOATS/GX_VERTEX_FLOATS)*sizeof(GVtx),0x80,
                    VK_HOST_VISIBLE|VK_HOST_COHERENT,raw_vertex,raw_memory);
        make_buffer(vk,Sz(MAX_SETS)*PS_STRIDE,0x10,
                    VK_HOST_VISIBLE|VK_HOST_COHERENT,ps_buffer,ps_memory);
        make_buffer(vk,Sz(MAX_XF)*XF_STRIDE,0x10,
                    VK_HOST_VISIBLE|VK_HOST_COHERENT,xf_buffer,xf_memory);
        std::array<DescBinding,11> bindings{};
        for(U i=0;i<8;++i)bindings[i]={i,1,1,16,nullptr};
        bindings[8]={8,8,1,16,nullptr}; // dynamic fragment PS UBO
        bindings[9]={9,8,1,1,nullptr};  // dynamic vertex XF A UBO (16 KiB)
        bindings[10]={10,8,1,1,nullptr}; // dynamic vertex XF B UBO
        DescLayoutInfo li{32,nullptr,0,(U)bindings.size(),bindings.data()};
        vk.ok<R(*)(H,const DescLayoutInfo*,const void*,H*)>(
            "vkCreateDescriptorSetLayout",vk.dev,&li,nullptr,&layout);
        DescPoolSize sizes[2]={{1,MAX_SETS*8},{8,MAX_SETS*3}};
        DescPoolInfo pi{33,nullptr,0,MAX_SETS,2,sizes};
        vk.ok<R(*)(H,const DescPoolInfo*,const void*,H*)>(
            "vkCreateDescriptorPool",vk.dev,&pi,nullptr,&pool);
        // Push constants are used only by native geometry expansion. Existing
        // triangle shaders and the offscreen legacy layout are unchanged.
        PushRange primitive_push{8u,0u,32u};
        PipelineLayoutInfo pli{30,nullptr,0,1,&layout,native_mips?1u:0u,native_mips?&primitive_push:nullptr};
        vk.ok<R(*)(H,const PipelineLayoutInfo*,const void*,H*)>(
            "vkCreatePipelineLayout",vk.dev,&pli,nullptr,&pipeline_layout);
        enabled=true;
    }
    ~TEVGpu() noexcept {
        // The owning Persistent context is queue-idle before this destructor.
        if(!vk.dev)return;
        auto gp=vk.devaddr<void(*)(H,H,const void*)>("vkDestroyShaderModule");
        for(H h:vert_modules)if(h)gp(vk.dev,h,nullptr);
        for(H h:frag_modules)if(h)gp(vk.dev,h,nullptr);
        for(H h:{line_module,point_module})if(h)gp(vk.dev,h,nullptr);
        auto ds=vk.devaddr<void(*)(H,H,const void*)>("vkDestroySampler");
        for(auto& kv:samplers)if(kv.second)ds(vk.dev,kv.second,nullptr);
        if(pipeline_layout)vk.devaddr<void(*)(H,H,const void*)>("vkDestroyPipelineLayout")(vk.dev,pipeline_layout,nullptr);
        if(pool)vk.devaddr<void(*)(H,H,const void*)>("vkDestroyDescriptorPool")(vk.dev,pool,nullptr);
        if(layout)vk.devaddr<void(*)(H,H,const void*)>("vkDestroyDescriptorSetLayout")(vk.dev,layout,nullptr);
        auto db=vk.devaddr<void(*)(H,H,const void*)>("vkDestroyBuffer");
        auto dm=vk.devaddr<void(*)(H,H,const void*)>("vkFreeMemory");
        for(H h:{raw_vertex,ps_buffer,xf_buffer})if(h)db(vk.dev,h,nullptr);
        for(H h:{raw_memory,ps_memory,xf_memory})if(h)dm(vk.dev,h,nullptr);
    }
    H geometry_module(U topology){
#ifdef TLS_NATIVE_VULKAN
        if(!native_mips || topology>1)throw std::logic_error("invalid native GX geometry stage");
        H& module=topology==0?point_module:line_module;
        if(!module){
            if(topology==0){const auto& w=tls_vk_efb_copy_spirv::gx_point;shader(vk,w.data(),w.size()*4,module);}
            else {const auto& w=tls_vk_efb_copy_spirv::gx_line;shader(vk,w.data(),w.size()*4,module);}
        }
        return module;
#else
        (void)topology;throw std::logic_error("GX geometry stage requires native Vulkan");
#endif
    }
    void ensure_shader(U id){
        if(id>=PROGRAM_LIMIT)throw std::runtime_error("Unknown GX shader program: no unsafe TEV fallback");
        if(vert_modules[id]&&frag_modules[id])return;
#ifdef TLS_NATIVE_VULKAN
        if(id>=88){
            const auto* pair=tls_vk_runtime_shaders::cache().find(uint16_t(id));
            if(!native_mips||!pair)throw std::runtime_error("unregistered native runtime GX shader");
            if(!vert_modules[id])shader(vk,pair->vs.data(),pair->vs.size()*4,vert_modules[id]);
            if(!frag_modules[id])shader(vk,pair->fs.data(),pair->fs.size()*4,frag_modules[id]);
            return;
        }
#endif
        const auto load_pair=[&](const auto& p,const auto& blob){
            if(!p.vc || !p.fc || uint64_t(p.vo)+p.vc>blob.size() ||
               uint64_t(p.fo)+p.fc>blob.size())
                throw std::runtime_error("Corrupt or partial GX TEV shader pack");
            shader(vk,blob.data()+p.vo,size_t(p.vc)*4,vert_modules[id]);
            shader(vk,blob.data()+p.fo,size_t(p.fc)*4,frag_modules[id]);
        };
        // Native PE selects ordinary source factors for these exact modules.
        // Builder audits every fragment's primary/secondary equivalence.
        load_pair(tls_vk_tev_spirv::programs[id],tls_vk_tev_spirv::words);
    }
    // All CPU snapshots are uploaded BEFORE submitting commands; dynamic offsets
    // preserve the correct state for each draw in one recorded command buffer.
    void prepare(const std::vector<GVtx>& vertices,
                 const std::vector<tls_vk_tev::DrawState>& draws) {
        if(vertices.size()>MAX_LIVE_FLOATS/GX_VERTEX_FLOATS || draws.size()>MAX_SETS)
            throw std::runtime_error("TEV frame exceeds capped vertex/draw allocation");
        if(!vertices.empty()){
            void* dest=nullptr;
            const Sz size=vertices.size()*sizeof(GVtx);
            vk.ok<R(*)(H,H,Sz,Sz,U,void**)>("vkMapMemory",vk.dev,raw_memory,0,size,0,&dest);
            std::memcpy(dest,vertices.data(),size);
            vk.devaddr<void(*)(H,H)>("vkUnmapMemory")(vk.dev,raw_memory);
        }
        xf_offsets.clear();draw_xf_offsets.assign(draws.size(),UINT32_MAX);
        set_count=0;
        vk.ok<R(*)(H,H,U)>("vkResetDescriptorPool",vk.dev,pool,0u);
        if(draws.empty())return;
        void* ps_ptr=nullptr;void* xf_ptr=nullptr;
        const Sz ps_length=Sz(draws.size())*PS_STRIDE;
        vk.ok<R(*)(H,H,Sz,Sz,U,void**)>("vkMapMemory",vk.dev,ps_memory,0,ps_length,0,&ps_ptr);
        try{
            vk.ok<R(*)(H,H,Sz,Sz,U,void**)>("vkMapMemory",vk.dev,xf_memory,0,
                                              Sz(MAX_XF)*XF_STRIDE,0,&xf_ptr);
        } catch(...) {vk.devaddr<void(*)(H,H)>("vkUnmapMemory")(vk.dev,ps_memory);throw;}
        for(size_t i=0;i<draws.size();++i){
            std::memcpy(static_cast<uint8_t*>(ps_ptr)+i*PS_STRIDE,&draws[i].ps,sizeof(draws[i].ps));
            if(!draws[i].xf)continue;
            auto it=xf_offsets.find(draws[i].xf.get());
            if(it==xf_offsets.end()){
                if(xf_offsets.size()>=MAX_XF){
                    vk.devaddr<void(*)(H,H)>("vkUnmapMemory")(vk.dev,ps_memory);
                    vk.devaddr<void(*)(H,H)>("vkUnmapMemory")(vk.dev,xf_memory);
                    throw std::runtime_error("TEV frame exceeds bounded XF UBO snapshots");
                }
                const U offset=(U)xf_offsets.size()*XF_STRIDE;
                std::memcpy(static_cast<uint8_t*>(xf_ptr)+offset,draws[i].xf->data(),sizeof(tls_vk_tev::XFState));
                it=xf_offsets.emplace(draws[i].xf.get(),offset).first;
            }
            draw_xf_offsets[i]=it->second;
        }
        vk.devaddr<void(*)(H,H)>("vkUnmapMemory")(vk.dev,ps_memory);
        vk.devaddr<void(*)(H,H)>("vkUnmapMemory")(vk.dev,xf_memory);
    }
    H sampler_for(const tls_vk_tev::Binding& b,unsigned surface=0){
        const uint64_t key=tls_vk_tev::sampler_key(b.sampler0,b.sampler1,tls_vk_tev::sampler_surface_class(native_mips,surface,filtering));
        auto found=samplers.find(key);
        if(found!=samplers.end())return found->second;
        if(samplers.size()>=512)throw std::runtime_error("Too many distinct GX Vulkan samplers");
        const auto effective=tls_vk_tev::effective_sampler(b.sampler0,b.sampler1,native_mips,surface,filtering);
        const auto& g=effective.mode;
        SamplerInfo si{31,nullptr,0,g.mag,g.min,g.mipmap,g.wrap_s,g.wrap_t,2u,
                       g.lod_bias,effective.anisotropy>1.f?1u:0u,effective.anisotropy,0u,0u,
                       g.min_lod,std::max(g.min_lod,g.max_lod),0u,0u};
        H s=nullptr;
        vk.ok<R(*)(H,const SamplerInfo*,const void*,H*)>("vkCreateSampler",vk.dev,&si,nullptr,&s);
        samplers.emplace(key,s);
        return s;
    }
    // Descriptor sets are NEVER mutated after binding. One immutable set per
    // recorded draw avoids Vulkan's update-after-bind hazards without features.
    bool descriptor(const tls_vk_tev::DrawState& state,size_t i,
                    const std::unordered_map<uint64_t,U>& bound_versions,
                    const std::vector<GpuTexture>& textures,
                    const std::unordered_map<U,EfbTexture>& efb,
                    const std::vector<EfbTexture>& retired_efb,
                    H& out,uint32_t (&offsets)[3],DescFailure& reason,H bloom_view=nullptr,H bloom_sampler=nullptr,H dof_view=nullptr,H dof_sampler=nullptr) {
        reason=DescFailure::None;
        if(i>=draw_xf_offsets.size()||state.shader_id>=PROGRAM_LIMIT ||
           draw_xf_offsets[i]==UINT32_MAX){reason=DescFailure::InvalidState;return false;}
        if(!state.bindings.complete()){reason=DescFailure::IncompleteBinding;return false;}
        if(set_count>=MAX_SETS){reason=DescFailure::PoolExhausted;return false;}
        std::array<DescImage,8> imgs{};
        for(U k=0;k<8;++k){
            const auto& b=state.bindings.slots[k];
            H view=res.view;
            H sampler=res.sampler;
            if(state.bindings.needed&(1u<<k)){
                unsigned surface=0;
                if(b.source==1){
                    const U id=(U)b.source_ref;
                    auto it=bound_versions.find(b.upload_revision);
                    if(it==bound_versions.end() || !it->second || it->second>textures.size()){
                        reason=DescFailure::DecodedTextureAbsent;return false;
                    }
                    const auto& t=textures[it->second-1];
                    if(t.id!=id||t.revision!=b.upload_revision||!t.view){
                        reason=DescFailure::DecodedTextureWrongVersion;return false;
                    }
                    view=t.view;surface=t.mip_levels>1?2u:1u;
                } else if(b.source==2){
                    const U addr=(U)b.source_ref;
                    const auto* copy=tls_vk_efb_revision_cache::find(
                        efb,retired_efb,addr,b.required_serial);
                    if(!copy || !copy->view){
                        // Missing exact producer; never silently use newer
                        // content from the same guest memory address.
                        reason=DescFailure::EfbCopyNotReady;return false;
                    }
                    view=copy->view;
                } else if(b.source==3 && b.source_ref==0){
                    // Only an unbound GX map gets OpenGL's defined opaque
                    // black result. A lost nonzero texture remains an error.
                    view=res.blackView;
                } else {reason=DescFailure::InvalidTextureSource;return false;}
                sampler=sampler_for(b,surface);
            }
            if(k==0 && bloom_view && bloom_sampler && (state.bindings.needed&1u) && b.source==2){view=bloom_view;sampler=bloom_sampler;}
            if(k==2 && dof_view && dof_sampler && (state.bindings.needed&4u) && b.source==2){view=dof_view;sampler=dof_sampler;}
            imgs[k]={sampler,view,LAYOUT_SHADER};
        }
        DescAlloc da{34,nullptr,pool,1,&layout};
        vk.ok<R(*)(H,const DescAlloc*,H*)>("vkAllocateDescriptorSets",vk.dev,&da,&out);
        ++set_count;
        DescBufferInfo infos[3]={{ps_buffer,0u,sizeof(tls_vk_tev::PSUniforms)},
                                 {xf_buffer,0u,XF_A_BYTES},{xf_buffer,0u,XF_B_BYTES}};
        DescWrite writes[11]{};
        for(U k=0;k<8;++k)writes[k]={35,nullptr,out,k,0,1,1,&imgs[k],nullptr,nullptr};
        for(U k=0;k<3;++k)writes[k+8]={35,nullptr,out,k+8,0,1,8,nullptr,&infos[k],nullptr};
        vk.devaddr<void(*)(H,U,const DescWrite*,U,const void*)>("vkUpdateDescriptorSets")(
            vk.dev,11,writes,0,nullptr);
        offsets[0]=(U)i*PS_STRIDE;
        offsets[1]=draw_xf_offsets[i];
        offsets[2]=draw_xf_offsets[i]+XF_A_BYTES;
        return true;
    }
};
