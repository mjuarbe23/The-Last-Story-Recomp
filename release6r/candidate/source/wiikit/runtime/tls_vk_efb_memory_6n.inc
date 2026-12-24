// Native EFB copies use their own device-local OPTIMAL image pages.
// Never mix linear buffers, decoded textures, depth or MSAA attachments.
// Contents are not aliased: range recycling follows exact image retirement.
    struct EfbPage{H mem=nullptr;U type=UINT32_MAX;tls_vk_texture_pool_6l::Ranges ranges;};
    std::array<EfbPage,32> efb_pages{};
    bool efb_pages_enabled=false;
    Sz efb_page_size=32ull*1024*1024,efb_page_cap=128ull*1024*1024;
    Sz efb_page_committed=0,efb_page_live=0,efb_page_peak=0;
    uint64_t efb_page_allocs=0,efb_page_suballocs=0,efb_dedicated=0,efb_page_fallbacks=0;
    uint64_t efb_startup_pages=0,efb_startup_dedicated=0;
    Sz efb_physical_bytes()const noexcept {return tls_vk_efb_memory::physical(efb_allocated_bytes,efb_page_committed,efb_page_live);}
    Sz efb_budget_left()const noexcept {return tls_vk_efb_memory::left(native_efb_budget,efb_physical_bytes());}
    void trim_efb_pages(bool all){
        bool kept=false;
        for(auto& p:efb_pages)if(p.mem&&p.ranges.empty()){
            if(!all&&!kept){kept=true;continue;}
            vk.devaddr<void(*)(H,H,const void*)>("vkFreeMemory")(vk.dev,p.mem,nullptr);
            efb_page_committed-=p.ranges.capacity();p={};
        }
    }
    bool add_efb_page(U type,U& index){
        if(!efb_pages_enabled||type>=texture_mem_props.typeCount||type>=32||
           !(texture_mem_props.types[type].flags&1u)||efb_page_size>tls_vk_efb_memory::left(efb_page_cap,efb_page_committed)||
           efb_page_size>efb_budget_left())return false;
        for(U i=0;i<efb_pages.size();++i)if(!efb_pages[i].mem){
            tls_vk_texture_pool_6l::Ranges ranges(efb_page_size);
            H mem=nullptr;MemAlloc ai{5,nullptr,efb_page_size,type};R rc;
            {tls_6e_trace::Scope trace("6n_efb_page_allocate",efb_page_size,type);
                rc=vk.devaddr<R(*)(H,const MemAlloc*,const void*,H*)>("vkAllocateMemory")(vk.dev,&ai,nullptr,&mem);}
            if(rc!=0||!mem)return false;
            auto& p=efb_pages[i];p.mem=mem;p.type=type;p.ranges=std::move(ranges);
            index=i;efb_page_committed+=efb_page_size;efb_page_peak=std::max(efb_page_peak,efb_page_committed);++efb_page_allocs;
            return true;
        }
        return false;
    }
    bool take_efb_range(const MemReq& req,EfbTexture& t){
        if(!efb_pages_enabled||!req.size||req.size>efb_page_size||!req.align||(req.align&(req.align-1)))return false;
        auto place=[&](U i){
            auto& p=efb_pages[i];const Sz off=p.ranges.allocate(req.size,req.align);
            if(off==tls_vk_texture_pool_6l::none)return false;
            t.memory=p.mem;t.memory_page=i;t.memory_offset=off;
            efb_page_live+=req.size;++efb_page_suballocs;return true;
        };
        for(U i=0;i<efb_pages.size();++i){
            const auto& p=efb_pages[i];if(p.mem&&(req.bits&(1u<<p.type))&&place(i))return true;
        }
        // Free only already-empty pages if a compatible type is needed and
        // committed bytes prevent growth. Never evict a pinned image.
        if(efb_page_size>tls_vk_efb_memory::left(efb_page_cap,efb_page_committed)||efb_page_size>efb_budget_left())
            trim_efb_pages(true);
        for(U type=0;type<texture_mem_props.typeCount&&type<32;++type)if(req.bits&(1u<<type)){
            U index=UINT32_MAX;
            if(add_efb_page(type,index))return place(index);
        }
        return false;
    }
    void return_efb_range(EfbTexture& t){
        if(t.memory_page>=efb_pages.size()||efb_pages[t.memory_page].mem!=t.memory||
            !efb_pages[t.memory_page].ranges.release(t.memory_offset,t.allocation_bytes))
            throw std::logic_error("invalid EFB memory page lease");
        efb_page_live-=t.allocation_bytes;
    }
    // Caller owns the image and rolls back every partially-created object if
    // creation, binding, view or framebuffer creation fails.
    void create_efb_image(EfbTexture& t,Sz logical_limit){
        constexpr U usage=IMG_COLOR|IMG_TX_DST|IMG_TX_SRC|4;
        if(!native_recording||!texture_requirements2){
            Sz bytes=0;
            make_image(vk,t.w,t.h,usage,t.image,t.memory,1,native_recording?&bytes:nullptr,
                       native_recording?std::min(logical_limit,efb_budget_left()):UINT64_MAX);
            t.allocation_bytes=bytes;efb_allocated_bytes+=bytes;
            if(native_recording)++efb_dedicated;
            return;
        }
        tls_6e_trace::Scope create("6h_image_create",t.w,t.h,100);
        const ImageInfo ci{14,nullptr,0,1,FMT_RGBA8,{t.w,t.h,1},1,1,1,0,usage,0,0,nullptr,LAYOUT_UNDEF};
        vk.ok<R(*)(H,const ImageInfo*,const void*,H*)>("vkCreateImage",vk.dev,&ci,nullptr,&t.image);
        DedicatedReq dedicated{1000127000,nullptr,0,0};MemReq2 req2{1000146003,&dedicated,{}};
        ImageReq2Info ii{1000146001,nullptr,t.image};
        vk.devaddr<void(*)(H,const ImageReq2Info*,MemReq2*)>("vkGetImageMemoryRequirements2KHR")(vk.dev,&ii,&req2);
        const auto& req=req2.requirements;
        if(!req.size||req.size>logical_limit)throw std::runtime_error("EFB image exceeds logical reserve budget");
        if(!dedicated.requires_dedicated&&!dedicated.prefers&&take_efb_range(req,t)){
            t.allocation_bytes=req.size;efb_allocated_bytes+=req.size;
            tls_6e_trace::mark("6n_efb_suballocate",req.size,t.memory_page);
        }else{
            if(efb_pages_enabled&&!dedicated.requires_dedicated&&!dedicated.prefers)++efb_page_fallbacks;
            if(req.size>efb_budget_left())trim_efb_pages(true);
            if(req.size>efb_budget_left())throw std::runtime_error("EFB committed-memory budget exhausted");
            DedicatedAlloc da{1000127001,nullptr,t.image,nullptr};
            for(U type=0;type<texture_mem_props.typeCount&&type<32;++type)if((req.bits&(1u<<type))&&(texture_mem_props.types[type].flags&1u)){
                const MemAlloc ai{5,&da,req.size,type};H mem=nullptr;R rc;
                {tls_6e_trace::Scope trace("6h_memory_allocate",req.size,1,100);
                    rc=vk.devaddr<R(*)(H,const MemAlloc*,const void*,H*)>("vkAllocateMemory")(vk.dev,&ai,nullptr,&mem);}
                if(rc==0&&mem){t.memory=mem;break;}
            }
            if(!t.memory)throw std::runtime_error("dedicated EFB allocation failed");
            t.allocation_bytes=req.size;efb_allocated_bytes+=req.size;++efb_dedicated;
        }
        vk.ok<R(*)(H,H,H,Sz)>("vkBindImageMemory",vk.dev,t.image,t.memory,t.memory_offset);
    }
    void reserve_efb_headroom(){
        if(!efb_pages_enabled)return;
        // One additional bounded empty page, using the actual validated
        // memory type from prewarm. No fake requirements or guessed type.
        // High-scale first gameplay copies can consume a whole shape reserve
        // before any previous image retires.
        U type=UINT32_MAX;
        for(const auto& p:efb_pages)if(p.mem){
            if(p.ranges.empty())return;
            type=p.type;
        }
        if(type==UINT32_MAX)return;
        U index=UINT32_MAX;try{add_efb_page(type,index);}catch(const std::exception&){}
    }
