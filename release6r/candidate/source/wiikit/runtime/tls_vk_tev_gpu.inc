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
    static constexpr U MAX_XF=1024; // legacy and baseline
    size_t vertex_capacity()const noexcept{return native_mips?tls_vk_batch::native().vertices:MAX_LIVE_FLOATS/GX_VERTEX_FLOATS;}
    size_t xf_capacity()const noexcept{return native_mips?tls_vk_batch::native().xf_slots:MAX_XF;}
    static constexpr U PS_STRIDE=512;
    U ps_stride()const noexcept {
#ifdef TLS_NATIVE_VULKAN
        if(native_mips&&tls_vk_hybrid::requested())return tls_vk_hybrid::stride;
#endif
        return PS_STRIDE;
    }
    size_t ps_range()const noexcept {
#ifdef TLS_NATIVE_VULKAN
        if(native_mips&&tls_vk_hybrid::requested())return sizeof(tls_vk_hybrid::Packet);
#endif
        return sizeof(tls_vk_tev::PSUniforms);
    }
    static constexpr U XF_STRIDE=16896; // round_up(0x1058*4, 256)
    static constexpr U XF_A_BYTES=16384;
    static constexpr U XF_B_BYTES=352;
    static_assert(XF_STRIDE%256u==0u && PS_STRIDE%256u==0u);
    static_assert(sizeof(tls_vk_tev::XFState)==XF_A_BYTES+XF_B_BYTES);
    Api& vk;
    Res& res;
    H raw_vertex{},raw_memory{},ps_buffer{},ps_memory{},xf_buffer{},xf_memory{};
    H layout{},pool{},pipeline_layout{},line_module{},point_module{};
    H hybrid_layout{},hybrid_pipeline_layout{};
    H index_buffer{},index_memory{},alternate_index{},alternate_index_memory{};
    uint64_t indexed_vertices=0,indexed_indices=0;
    struct Alternate {H vertex{},vertex_mem{},ps{},ps_mem{},xf{},xf_mem{},pool{};} alternate;
    U current_slot=0;
    void* direct_ptr=nullptr;
    uint64_t direct_batches=0,direct_bytes=0;
    GVtx* begin_direct(U slot){
        if(!native_mips||direct_ptr)throw std::logic_error("invalid direct vertex reservation");
        select_slot(slot);
        vk.ok<R(*)(H,H,Sz,Sz,U,void**)>("vkMapMemory",vk.dev,raw_memory,0,Sz(vertex_capacity())*sizeof(GVtx),0,&direct_ptr);
        return static_cast<GVtx*>(direct_ptr);
    }
    void end_direct(){if(direct_ptr){vk.devaddr<void(*)(H,H)>("vkUnmapMemory")(vk.dev,raw_memory);direct_ptr=nullptr;}}
    bool alternate_ready=false;
    void select_slot(U slot){
        if(slot>1||(!native_mips&&slot))throw std::logic_error("invalid TEV stream slot");
        if(slot==current_slot)return;
        if(direct_ptr)throw std::logic_error("GX direct stream slot changed before submission");
        if(!alternate_ready){
            make_buffer(vk,vertex_capacity()*sizeof(GVtx),0x80,VK_HOST_VISIBLE|VK_HOST_COHERENT,alternate.vertex,alternate.vertex_mem);
            make_buffer(vk,Sz(MAX_SETS)*ps_stride(),0x10,VK_HOST_VISIBLE|VK_HOST_COHERENT,alternate.ps,alternate.ps_mem);
            make_buffer(vk,Sz(xf_capacity())*XF_STRIDE,0x10,VK_HOST_VISIBLE|VK_HOST_COHERENT,alternate.xf,alternate.xf_mem);
            DescPoolSize sizes[2]={{1,MAX_SETS*8},{8,MAX_SETS*3}};
            DescPoolInfo pi{33,nullptr,0,MAX_SETS,2,sizes};
            vk.ok<R(*)(H,const DescPoolInfo*,const void*,H*)>("vkCreateDescriptorPool",vk.dev,&pi,nullptr,&alternate.pool);
            alternate_ready=true;
        }
        std::swap(raw_vertex,alternate.vertex);std::swap(raw_memory,alternate.vertex_mem);
        std::swap(ps_buffer,alternate.ps);std::swap(ps_memory,alternate.ps_mem);
        std::swap(xf_buffer,alternate.xf);std::swap(xf_memory,alternate.xf_mem);
        std::swap(pool,alternate.pool);
        std::swap(index_buffer,alternate_index);std::swap(index_memory,alternate_index_memory);current_slot=slot;
    }
    #ifdef TLS_NATIVE_VULKAN
    static constexpr U PROGRAM_LIMIT=tls_vk_runtime_shaders::LIMIT;
#else
    static constexpr U PROGRAM_LIMIT=88;
#endif
    std::array<H,PROGRAM_LIMIT> vert_modules{},frag_modules{};
#ifdef TLS_NATIVE_VULKAN
    std::unordered_map<std::string,H> native_vs_modules,native_fs_modules;
    uint64_t native_module_hits=0;
#endif
    std::unordered_map<uint64_t,H> samplers;
    U set_count=0;
    using AllocateSetsFn=R(*)(H,const DescAlloc*,H*);
    using UpdateSetsFn=void(*)(H,U,const DescWrite*,U,const void*);
    AllocateSetsFn allocate_sets=nullptr;
    UpdateSetsFn update_sets=nullptr;
    void allocate_descriptors(const DescAlloc& info,H* out){
        tls_6e_trace::Scope trace("6f_descriptor_allocate",info.count,0,250);
        if(!allocate_sets)allocate_sets=vk.devaddr<AllocateSetsFn>("vkAllocateDescriptorSets");
        const auto rc=allocate_sets(vk.dev,&info,out);
        if(rc!=0)throw std::runtime_error("vkAllocateDescriptorSets returned "+std::to_string(rc));
    }
    // Allocate small blocks from this batch's fence-retired pool. Unused
    // handles are discarded on reset; no cross-batch or in-flight mutation.
    std::array<H,16> descriptor_block{};
    U descriptor_reserved=0,descriptor_next=0,descriptor_end=0;
    uint64_t descriptor_alloc_calls=0,descriptor_reserved_total=0,descriptor_unused=0;
    void reset_descriptor_block() noexcept {
        descriptor_unused+=descriptor_end-descriptor_next;
        descriptor_reserved=descriptor_next=descriptor_end=0;
    }
    tls_vk_descriptor_reuse::Cache<H> descriptor_cache;
    uint64_t descriptor_allocated=0,descriptor_reused=0,descriptor_last_hits=0;
    tls_vk_descriptor_reuse::Key<H> last_descriptor_key{};
    H last_descriptor_set=nullptr;
    std::unordered_map<const void*, U> xf_offsets;
#ifdef TLS_NATIVE_VULKAN
    // Each bank corresponds to a physical fence-owned UBO allocation. Keep
    // page references alive until that slot is retired and overwritten.
    std::array<std::vector<std::shared_ptr<const tls_vk_xf_pages::Snapshot>>,2> previous_xf{};
#endif
    uint64_t xf_written=0;
    const bool xf_exact_compare=[] {const char* off=std::getenv("TLS_VK_6G_LEGACY_XF");return !off||std::strcmp(off,"1");}();
    std::array<tls_vk_prepare::PsBank<tls_vk_tev::PSUniforms>,2> ps_banks;
#ifdef TLS_NATIVE_VULKAN
    std::array<tls_vk_prepare::PsBank<tls_vk_hybrid::Packet>,2> hybrid_ps_banks;
#endif
    bool ps_mirror_enabled=true;
    std::vector<U> draw_xf_offsets,draw_ps_offsets;
    tls_vk_upload::Worker vertex_worker;
    tls_vk_prepare::Worker xf_worker,index_worker,draw_worker;
    const unsigned prep_budget;
    uint64_t draw_jobs=0,draw_us=0;
    uint64_t xf_jobs=0,index_jobs=0,xf_us=0,index_us=0,ps_us=0,prepare_us=0,prep_join_us=0,xf_bytes=0;
    uint64_t worker_batches=0,worker_bytes=0,ps_reused=0,worker_join_us=0,worker_join_max_us=0;
    bool enabled=false;
    const bool native_mips;

    const tls_vk_tev::FilterOverrides filtering;
    TEVGpu(Api& a,Res& r,bool native,float limit=1.f,unsigned logical=std::thread::hardware_concurrency()):vk(a),res(r),prep_budget(tls_vk_prepare::budget(logical)),native_mips(native),filtering(tls_vk_tev::FilterOverrides::from_env(limit)){const char* old=std::getenv("TLS_VK_6D_LEGACY_PS");ps_mirror_enabled=!old||std::strcmp(old,"1");}
    void initialize(){
        allocate_sets=vk.devaddr<AllocateSetsFn>("vkAllocateDescriptorSets");
        update_sets=vk.devaddr<UpdateSetsFn>("vkUpdateDescriptorSets");
        if(!tls_vk_tev_spirv::available)
            throw std::runtime_error("TEV GPU mode requested, but all-88 SPIR-V pack is missing; run compile_full_tev.py first");
        make_buffer(vk,vertex_capacity()*sizeof(GVtx),0x80,
                    VK_HOST_VISIBLE|VK_HOST_COHERENT,raw_vertex,raw_memory);
        make_buffer(vk,Sz(MAX_SETS)*ps_stride(),0x10,
                    VK_HOST_VISIBLE|VK_HOST_COHERENT,ps_buffer,ps_memory);
        make_buffer(vk,Sz(xf_capacity())*XF_STRIDE,0x10,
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
    // Separate layout objects: the exact 6K/6L fragment-only ABI is
    // byte-for-byte unchanged regardless of the hybrid request.
    void initialize_hybrid_layout(){
        if(!native_mips||hybrid_pipeline_layout)throw std::logic_error("invalid generic layout initialization");
        std::array<DescBinding,11> bindings{};
        for(U i=0;i<8;++i)bindings[i]={i,1,1,16,nullptr};
        bindings[8]={8,8,1,17,nullptr};
        bindings[9]={9,8,1,1,nullptr};bindings[10]={10,8,1,1,nullptr};
        DescLayoutInfo li{32,nullptr,0,(U)bindings.size(),bindings.data()};
        vk.ok<R(*)(H,const DescLayoutInfo*,const void*,H*)>("vkCreateDescriptorSetLayout",vk.dev,&li,nullptr,&hybrid_layout);
        PushRange push{8u,0u,32u};
        PipelineLayoutInfo pli{30,nullptr,0,1,&hybrid_layout,1u,&push};
        vk.ok<R(*)(H,const PipelineLayoutInfo*,const void*,H*)>("vkCreatePipelineLayout",vk.dev,&pli,nullptr,&hybrid_pipeline_layout);
    }
    void discard_hybrid_layout(){
        if(hybrid_pipeline_layout)vk.devaddr<void(*)(H,H,const void*)>("vkDestroyPipelineLayout")(vk.dev,hybrid_pipeline_layout,nullptr);
        if(hybrid_layout)vk.devaddr<void(*)(H,H,const void*)>("vkDestroyDescriptorSetLayout")(vk.dev,hybrid_layout,nullptr);
        hybrid_pipeline_layout=hybrid_layout=nullptr;
    }
    ~TEVGpu() noexcept {
        // The owning Persistent context is queue-idle before this destructor.
        vertex_worker.wait();xf_worker.wait();index_worker.wait();draw_worker.wait();
        if(!vk.dev)return;
        end_direct();
#ifdef TLS_NATIVE_VULKAN
        if(native_mips&&tls_vk_hybrid::requested())std::fprintf(stderr,"[TLS Vulkan 6K] hybrid PS mirror: written=%llu skipped=%llu\n",(unsigned long long)(hybrid_ps_banks[0].written+hybrid_ps_banks[1].written),(unsigned long long)(hybrid_ps_banks[0].skipped+hybrid_ps_banks[1].skipped));
#endif
        if(native_mips)std::fprintf(stderr,"[TLS Vulkan 6D] PS mirror: written=%llu skipped=%llu enabled=%u\n",(unsigned long long)(ps_banks[0].written+ps_banks[1].written),(unsigned long long)(ps_banks[0].skipped+ps_banks[1].skipped),unsigned(ps_mirror_enabled));
        if(native_mips)std::fprintf(stderr,"[TLS Vulkan 6B] actual XF UBO bytes=%llu logical_bytes=%llu\n",(unsigned long long)xf_written,(unsigned long long)xf_bytes);
        if(native_mips)std::fprintf(stderr,"[TLS Vulkan 6B] draw prep jobs=%llu draw_us=%llu\n",(unsigned long long)draw_jobs,(unsigned long long)draw_us);
        if(native_mips)std::fprintf(stderr,"[TLS Vulkan 6B] direct vertex batches=%llu bytes=%llu\n",(unsigned long long)direct_batches,(unsigned long long)direct_bytes);
        if(native_mips)std::fprintf(stderr,"[TLS Vulkan concurrency] prep summary: budget=%u xf_jobs=%llu index_jobs=%llu xf_bytes=%llu xf_us=%llu index_us=%llu ps_us=%llu prepare_us=%llu additional_join_us=%llu\n",prep_budget,(unsigned long long)xf_jobs,(unsigned long long)index_jobs,(unsigned long long)xf_bytes,(unsigned long long)xf_us,(unsigned long long)index_us,(unsigned long long)ps_us,(unsigned long long)prepare_us,(unsigned long long)prep_join_us);
        if(native_mips)std::fprintf(stderr,"[TLS Vulkan perf] upload worker summary: batches=%llu bytes=%llu ps_reused=%llu join_us=%llu join_max_us=%llu\n",(unsigned long long)worker_batches,(unsigned long long)worker_bytes,(unsigned long long)ps_reused,(unsigned long long)worker_join_us,(unsigned long long)worker_join_max_us);
        if(native_mips)std::fprintf(stderr,"[TLS Vulkan 6G] descriptor last-key hits=%llu XF exact compare=%u\n",(unsigned long long)descriptor_last_hits,unsigned(xf_exact_compare));
        if(native_mips)std::fprintf(stderr,"[TLS Vulkan perf] descriptor summary: allocated=%llu reused=%llu\n",(unsigned long long)descriptor_allocated,(unsigned long long)descriptor_reused);
        if(native_mips)std::fprintf(stderr,"[TLS Vulkan 6C] descriptor blocks: calls=%llu reserved=%llu unused=%llu\n",(unsigned long long)descriptor_alloc_calls,(unsigned long long)descriptor_reserved_total,(unsigned long long)(descriptor_unused+descriptor_end-descriptor_next));
        auto gp=vk.devaddr<void(*)(H,H,const void*)>("vkDestroyShaderModule");
        for(size_t i=0;i<88;++i){if(vert_modules[i])gp(vk.dev,vert_modules[i],nullptr);if(frag_modules[i])gp(vk.dev,frag_modules[i],nullptr);}
#ifdef TLS_NATIVE_VULKAN
        if(native_mips)std::fprintf(stderr,"[TLS Vulkan 6K] exact module reuse: vertex=%zu fragment=%zu hits=%llu\n",native_vs_modules.size(),native_fs_modules.size(),(unsigned long long)native_module_hits);
        for(auto& entry:native_vs_modules)if(entry.second)gp(vk.dev,entry.second,nullptr);
        for(auto& entry:native_fs_modules)if(entry.second)gp(vk.dev,entry.second,nullptr);
#endif
        for(H h:{line_module,point_module})if(h)gp(vk.dev,h,nullptr);
        auto ds=vk.devaddr<void(*)(H,H,const void*)>("vkDestroySampler");
        for(auto& kv:samplers)if(kv.second)ds(vk.dev,kv.second,nullptr);
        for(H h:{pipeline_layout,hybrid_pipeline_layout})if(h)vk.devaddr<void(*)(H,H,const void*)>("vkDestroyPipelineLayout")(vk.dev,h,nullptr);
        for(H h:{pool,alternate.pool})if(h)vk.devaddr<void(*)(H,H,const void*)>("vkDestroyDescriptorPool")(vk.dev,h,nullptr);
        for(H h:{layout,hybrid_layout})if(h)vk.devaddr<void(*)(H,H,const void*)>("vkDestroyDescriptorSetLayout")(vk.dev,h,nullptr);
        if(native_mips)std::fprintf(stderr,"[TLS Vulkan perf] indexed geometry summary: vertices=%llu indices=%llu\n",(unsigned long long)indexed_vertices,(unsigned long long)indexed_indices);
        auto db=vk.devaddr<void(*)(H,H,const void*)>("vkDestroyBuffer");
        auto dm=vk.devaddr<void(*)(H,H,const void*)>("vkFreeMemory");
        for(H h:{raw_vertex,ps_buffer,xf_buffer,alternate.vertex,alternate.ps,alternate.xf,index_buffer,alternate_index})if(h)db(vk.dev,h,nullptr);
        for(H h:{raw_memory,ps_memory,xf_memory,alternate.vertex_mem,alternate.ps_mem,alternate.xf_mem,index_memory,alternate_index_memory})if(h)dm(vk.dev,h,nullptr);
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
            const auto* pair=tls_vk_runtime_shaders::cache().ready(uint16_t(id));
            if(!native_mips||!pair)throw std::runtime_error("unregistered native runtime GX shader");
            const auto sep=pair->identity.find('\0');
            const auto reuse=[&](auto& map,std::string src,const auto& words,H& out){
                if(out)return;
                auto [it,inserted]=map.try_emplace(std::move(src),nullptr);
                if(it->second){out=it->second;++native_module_hits;return;}
                try{shader(vk,words.data(),words.size()*4,it->second);out=it->second;}
                catch(...){map.erase(it);throw;}
            };
            reuse(native_vs_modules,pair->identity.substr(0,sep),pair->vs,vert_modules[id]);
            reuse(native_fs_modules,pair->identity.substr(sep+1),pair->fs,frag_modules[id]);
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
                 const std::vector<tls_vk_tev::DrawState>& draws,const std::vector<uint32_t>* indices=nullptr,size_t direct_vertices=0,const std::function<void()>& draw_prep={}) {
        if(direct_vertices){
            if(!direct_ptr||!vertices.empty()||direct_vertices>vertex_capacity())throw std::logic_error("invalid direct vertex stream count");
            end_direct();++direct_batches;direct_bytes+=direct_vertices*sizeof(GVtx);
        }else if(direct_ptr)throw std::logic_error("uncommitted direct vertex stream");
        if(vertices.size()>vertex_capacity() || (indices&&indices->size()>vertex_capacity()) || draws.size()>MAX_SETS)
            throw std::runtime_error("TEV frame exceeds capped vertex/draw allocation");
        // The selected stream slot is fence-retired before entry. Only CPU
        // writes to disjoint coherent allocations occur on workers. All map,
        // descriptor reset and command submission remain on the owning thread.
        struct Mapping {
            Api& vk;H memory;void* ptr=nullptr;
            Mapping(Api& a,H m):vk(a),memory(m){}
            void map(Sz bytes){vk.ok<R(*)(H,H,Sz,Sz,U,void**)>("vkMapMemory",vk.dev,memory,0,bytes,0,&ptr);}
            ~Mapping(){if(ptr)vk.devaddr<void(*)(H,H)>("vkUnmapMemory")(vk.dev,memory);}
        } raw(vk,raw_memory),ps(vk,ps_memory),xf(vk,xf_memory),idx(vk,index_memory);
        const auto begin=tls_vk_prepare::Clock::now();
        // Destruction order matters: drain all jobs before any mapping (or
        // source) goes away, including if mapping/reset/another job throws.
        struct Join {
            tls_vk_upload::Worker& vertex;tls_vk_prepare::Worker& xf;tls_vk_prepare::Worker& index;tls_vk_prepare::Worker& draw;
            uint64_t& total;uint64_t& max;bool active=false;
            void vertex_done(){if(active){auto t=tls_vk_prepare::Clock::now();vertex.wait();auto us=tls_vk_prepare::micros(t);total+=us;max=std::max(max,us);active=false;}}
            ~Join(){xf.wait();index.wait();draw.wait();vertex_done();}
        } join{vertex_worker,xf_worker,index_worker,draw_worker,worker_join_us,worker_join_max_us};
        unsigned workers=0;
        if(!vertices.empty()){
            const Sz size=vertices.size()*sizeof(GVtx);raw.map(size);
            if(native_mips && prep_budget && size>=1024u*1024u && draws.size()>=128){
                vertex_worker.start(raw.ptr,vertices.data(),size);join.active=true;++workers;++worker_batches;worker_bytes+=size;
            }else std::memcpy(raw.ptr,vertices.data(),size);
        }
        xf_offsets.clear();draw_xf_offsets.clear();draw_ps_offsets.clear();
        set_count=0;descriptor_cache.clear();last_descriptor_set=nullptr;reset_descriptor_block();
        vk.ok<R(*)(H,H,U)>("vkResetDescriptorPool",vk.dev,pool,0u);
        #ifdef TLS_NATIVE_VULKAN
        if(native_mips && previous_xf[current_slot].size()!=xf_capacity())previous_xf[current_slot].resize(xf_capacity());
#endif
        bool xf_async=false,index_async=false;
        if(!draws.empty()){
            ps.map(Sz(draws.size())*ps_stride());xf.map(Sz(xf_capacity())*XF_STRIDE);
            // XF first-use offset assignment plus full immutable snapshot
            // upload is independent of the PS offsets and index buffer.
            auto work=[this,&draws,dst=xf.ptr]{tls_vk_prepare::xf_snapshot(draws,xf_offsets,draw_xf_offsets,dst,XF_STRIDE,xf_capacity(),
                [this](const auto& state,void* dest,size_t index){
#ifdef TLS_NATIVE_VULKAN
                    if(native_mips){auto& prior=previous_xf[current_slot][index];
                        if(state.paged_xf){xf_written+=state.paged_xf->copy_delta(dest,prior.get(),xf_exact_compare);prior=state.paged_xf;return;}
                        prior.reset();
                    }
#endif
                    state.copy_xf(dest);xf_written+=sizeof(tls_vk_tev::XFState);
                });};
            if(native_mips&&workers<prep_budget&&draws.size()>=128){xf_async=xf_worker.start(work);if(xf_async){++workers;++xf_jobs;}}
            if(!xf_async){auto t=tls_vk_prepare::Clock::now();work();xf_us+=tls_vk_prepare::micros(t);}
        }
        bool draw_async=false;
        if(draw_prep){
            if(native_mips&&workers<prep_budget&&draws.size()>=128){draw_async=draw_worker.start(draw_prep);if(draw_async){++workers;++draw_jobs;}}
            if(!draw_async){auto t=tls_vk_prepare::Clock::now();draw_prep();draw_us+=tls_vk_prepare::micros(t);}
        }
        if(indices && !indices->empty()){
            if(!index_buffer)make_buffer(vk,Sz(vertex_capacity())*sizeof(uint32_t),0x40,VK_HOST_VISIBLE|VK_HOST_COHERENT,index_buffer,index_memory);
            idx.memory=index_memory;const Sz bytes=indices->size()*sizeof(uint32_t);idx.map(bytes);
            auto work=[dst=idx.ptr,src=indices->data(),bytes]{std::memcpy(dst,src,bytes);};
            if(native_mips&&workers<prep_budget&&bytes>=256u*1024u){index_async=index_worker.start(work);if(index_async){++workers;++index_jobs;}}
            if(!index_async){auto t=tls_vk_prepare::Clock::now();work();index_us+=tls_vk_prepare::micros(t);}
            indexed_vertices+=direct_vertices?direct_vertices:vertices.size();indexed_indices+=indices->size();
        }
        if(!draws.empty()){
            auto t=tls_vk_prepare::Clock::now();
#ifdef TLS_NATIVE_VULKAN
            if(native_mips&&tls_vk_hybrid::requested()){
                draw_ps_offsets.assign(draws.size(),UINT32_MAX);U count=0;
                tls_vk_hybrid::Packet prior{};bool have=false;
                for(size_t i=0;i<draws.size();++i){
                    tls_vk_hybrid::Packet packet{draws[i].ps,draws[i].hybrid_control};
                    if(have&&!std::memcmp(&prior,&packet,sizeof packet)){draw_ps_offsets[i]=draw_ps_offsets[i-1];++ps_reused;continue;}
                    const U offset=count*tls_vk_hybrid::stride;
                    auto* dst=static_cast<uint8_t*>(ps.ptr)+offset;
                    if(ps_mirror_enabled)hybrid_ps_banks[current_slot].copy(count,packet,dst);
                    else std::memcpy(dst,&packet,sizeof packet);
                    ++count;draw_ps_offsets[i]=offset;prior=packet;have=true;
                }
            }else
#endif
            ps_reused+=native_mips&&ps_mirror_enabled?tls_vk_prepare::ps_mirrored(draws,draw_ps_offsets,ps.ptr,PS_STRIDE,ps_banks[current_slot]):tls_vk_prepare::ps(draws,draw_ps_offsets,ps.ptr,PS_STRIDE,native_mips);
            ps_us+=tls_vk_prepare::micros(t);
        }
        auto t=tls_vk_prepare::Clock::now();
        if(xf_async)xf_us+=xf_worker.finish();
        if(index_async)index_us+=index_worker.finish();
        if(draw_async)draw_us+=draw_worker.finish();
        if(xf_async||index_async||draw_async)prep_join_us+=tls_vk_prepare::micros(t);
        join.vertex_done();xf_bytes+=xf_offsets.size()*sizeof(tls_vk_tev::XFState);
        prepare_us+=tls_vk_prepare::micros(begin);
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
    // Descriptor sets are NEVER mutated after binding. Identical bindings can
    // reuse a set within this batch; UBO dynamic offsets are still per draw.
    bool descriptor(const tls_vk_tev::DrawState& state,size_t i,
                    const std::unordered_map<uint64_t,U>& bound_versions,
                    const std::vector<GpuTexture>& textures,
                    const std::unordered_map<U,EfbTexture>& efb,
                    const std::vector<EfbTexture>& retired_efb,
                    H& out,uint32_t (&offsets)[3],DescFailure& reason,H bloom_view=nullptr,H bloom_sampler=nullptr,H dof_view=nullptr,H dof_sampler=nullptr,bool generic=false) {
        reason=DescFailure::None;
        if(i>=draw_xf_offsets.size()||i>=draw_ps_offsets.size()||state.shader_id>=PROGRAM_LIMIT ||
           draw_xf_offsets[i]==UINT32_MAX){reason=DescFailure::InvalidState;return false;}
        if(!state.bindings.complete()){reason=DescFailure::IncompleteBinding;return false;}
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
        offsets[0]=draw_ps_offsets[i];
        offsets[1]=draw_xf_offsets[i];
        offsets[2]=draw_xf_offsets[i]+XF_A_BYTES;
        tls_vk_descriptor_reuse::Key<H> key;key.generic=generic;
        if(generic&&!hybrid_pipeline_layout){reason=DescFailure::InvalidState;return false;}
        if(native_mips){
            for(U k=0;k<8;++k){key.handles[2*k]=imgs[k].sampler;key.handles[2*k+1]=imgs[k].view;}
            if(last_descriptor_set&&key==last_descriptor_key){
                out=last_descriptor_set;++descriptor_reused;++descriptor_last_hits;return true;
            }
            if(auto hit=descriptor_cache.find(key);hit!=descriptor_cache.end()){
                out=hit->second;last_descriptor_key=key;last_descriptor_set=out;++descriptor_reused;return true;
            }
        }
        if(set_count>=MAX_SETS){reason=DescFailure::PoolExhausted;return false;}
        if(native_mips&&!hybrid_pipeline_layout){
            if(descriptor_next==descriptor_end){
                // Each miss consumes one draw, so never reserve more than
                // the number of possible unique sets in this batch.
                const U remaining=MAX_SETS-descriptor_reserved;
                const U demand=U(std::min<size_t>(MAX_SETS,draw_xf_offsets.size()));
                if(!remaining || descriptor_reserved>=demand){reason=DescFailure::PoolExhausted;return false;}
                const U count=std::min<U>(tls_vk_batch::descriptor_block(),std::min(remaining,demand-descriptor_reserved));
                std::array<H,16> layouts{};layouts.fill(layout);
                DescAlloc da{34,nullptr,pool,count,layouts.data()};
                allocate_descriptors(da,descriptor_block.data());
                descriptor_reserved+=count;descriptor_reserved_total+=count;++descriptor_alloc_calls;
                descriptor_next=0;descriptor_end=count;
            }
            out=descriptor_block[descriptor_next++];
        }else{
            const H chosen=generic?hybrid_layout:layout;
            DescAlloc da{34,nullptr,pool,1,&chosen};
            allocate_descriptors(da,&out);
        }
        ++set_count;
        DescBufferInfo infos[3]={{ps_buffer,0u,generic?ps_range():sizeof(tls_vk_tev::PSUniforms)},
                                 {xf_buffer,0u,XF_A_BYTES},{xf_buffer,0u,XF_B_BYTES}};
        DescWrite writes[11]{};
        for(U k=0;k<8;++k)writes[k]={35,nullptr,out,k,0,1,1,&imgs[k],nullptr,nullptr};
        for(U k=0;k<3;++k)writes[k+8]={35,nullptr,out,k+8,0,1,8,nullptr,&infos[k],nullptr};
        {tls_6e_trace::Scope trace("6f_descriptor_update",0,0,250);
         if(!update_sets)update_sets=vk.devaddr<UpdateSetsFn>("vkUpdateDescriptorSets");
         update_sets(vk.dev,11,writes,0,nullptr);}
        if(native_mips){descriptor_cache.emplace(key,out);last_descriptor_key=key;last_descriptor_set=out;++descriptor_allocated;}
        return true;
    }
};
