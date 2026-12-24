#pragma once
// Native-only synchronous shader generation/cache. Uses the exact GX generator
// and the same descriptor and varying ABI as the audited precompiled pack.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <stdexcept>
#include <vector>
#include <unordered_map>
#include <unordered_set>
#include <string_view>
#include <deque>
#include <future>
#include <memory>
#include <algorithm>
#include <initializer_list>
#include "tls_vk_prepare_worker.hpp"
#include "tls_6e_trace.hpp"
#include "tls_vk_cache_io.hpp"
namespace tls_vk_runtime_shaders {
inline constexpr uint16_t FIRST=88, LIMIT=4096;
inline bool shader_optimizations_6o() noexcept {
    static const bool enabled=[]{
        try{return !std::filesystem::is_regular_file(tls_vk_cache_io::root()/"TLS_6O_SHADER_OPT_DISABLED");}
        catch(...){return true;}
    }();
    return enabled;
}
struct Sources {std::string vs,fs; bool dual=false;};
inline void replace_exact(std::string& s,const std::string& a,const std::string& b){
    auto at=s.find(a);if(at==std::string::npos||s.find(a,at+a.size())!=std::string::npos)
        throw std::runtime_error("unexpected GX shader interface");s.replace(at,a.size(),b);
}
inline Sources translate(std::string vs,std::string fs){
    replace_exact(vs,"layout(std140, binding = 0) uniform XFMem { uvec4 xf4[0x416]; };\nuint XU(uint a) { return xf4[a >> 2][a & 3u]; }",
      "layout(std140, set = 0, binding = 9) uniform XFMemA { uvec4 xf4a[0x400]; };\nlayout(std140, set = 0, binding = 10) uniform XFMemB { uvec4 xf4b[0x16]; };\nuint XU(uint a) { return (a < 0x1000u) ? xf4a[a >> 2][a & 3u] : xf4b[(a - 0x1000u) >> 2][a & 3u]; }");
    const char* varyings[]={"vec4 v_col0;","vec4 v_col1;","vec3 v_tc[8];"};
    for(unsigned i=0;i<3;++i){auto loc="layout(location = "+std::to_string(i)+") ";replace_exact(vs,std::string("out ")+varyings[i],loc+"out "+varyings[i]);replace_exact(fs,std::string("in ")+varyings[i],loc+"in "+varyings[i]);}
    replace_exact(fs,"layout(std140, binding = 1) uniform PS {","layout(std140, set = 0, binding = 8) uniform PS {");
    for(unsigned i=0;i<8;++i){auto n=std::to_string(i);replace_exact(fs,"layout(binding = "+n+") uniform sampler2D s"+n+";","layout(set = 0, binding = "+n+") uniform sampler2D s"+n+";");}
    // The GX generator has one possible output difference: destination alpha.
    // Preserve both outputs when it is present. Otherwise use the audited
    // ordinary-source interface, which restored the user's menu.
    const bool dual=fs.find("o_col.a = float(u_alpha.z) / 255.0;")!=std::string::npos;
    if(!dual){replace_exact(fs,"layout(location = 0, index = 0) out vec4 o_col;","layout(location = 0) out vec4 o_col;");replace_exact(fs,"layout(location = 0, index = 1) out vec4 o_blend;","vec4 o_blend;");}
    return {std::move(vs),std::move(fs),dual};
}
struct Binary {std::vector<uint32_t> vs,fs; bool dual=false; std::string identity;};
// Disk-only lookup for startup prewarming; never spawns the compiler.
Binary load_cached_pair(const std::string&) noexcept;
using CompileFn=std::vector<uint32_t>(*)(const std::string&,const char*,uint16_t);
std::vector<uint32_t> compile_sdk(const std::string&,const char*,uint16_t);
inline bool valid_binary(const std::vector<uint32_t>& w){
    if(w.size()<5||w[0]!=0x07230203||w[4]!=0)return false;
    for(size_t i=5;i<w.size();){size_t n=w[i]>>16;if(!n||n>w.size()-i)return false;i+=n;}return true;
}
// Recreate only an exact, previously learned translated pair. The startup
// caller serializes repairs to avoid competing writes to the same disk cache.
inline Binary repair_recipe_pair(const std::string& identity,uint16_t id,CompileFn compile){
    const auto sep=identity.find('\0');
    if(sep==std::string::npos||!sep||sep+1>=identity.size()||identity.find('\0',sep+1)!=std::string::npos)
        throw std::runtime_error("invalid learned shader source pair");
    const auto vs=identity.substr(0,sep),fs=identity.substr(sep+1);
    auto v=compile(vs,"vert",id),f=compile(fs,"frag",id);
    if(!valid_binary(v)||!valid_binary(f))throw std::runtime_error("invalid learned shader SPIR-V");
    return {std::move(v),std::move(f),fs.find("o_col.a = float(u_alpha.z) / 255.0;")!=std::string::npos,identity};
}
// One stage compiler, with exact-source shared futures and demand priority.
// Pending jobs can be reordered; running jobs are never interrupted. Only
// the video owner mutates maps and promotes tickets, under the worker mutex.
// No Vulkan objects or shader identities are changed by scheduling.
class Cache {
    using Task=std::packaged_task<std::vector<uint32_t>()>;
    struct Stage {
        std::shared_future<std::vector<uint32_t>> future;
        uint64_t ticket=0;
        bool valid() const noexcept{return future.valid();}
        std::future_status wait_for(std::chrono::seconds time)const{return future.wait_for(time);}
        const std::vector<uint32_t>& get()const{return future.get();}
    };
    struct Job {uint64_t ticket;Task task;};
    struct Pair {Stage vs,fs;bool published=false;CompileFn compile=nullptr;};
    std::vector<Binary> programs_;
    std::vector<Pair> stages_;
    std::unordered_map<std::string,uint16_t> keys_,sources_;
    std::unordered_map<std::string,Stage> vertex_sources_,fragment_sources_;
    uint64_t stage_hits_=0,source_bytes_=0,program_bytes_=0,enqueued_=0,queue_peak_=0,metadata_only_=0,materialized_=0;
    // Hashes are ONLY a non-authoritative prefetch hint. A collision can
    // skip a speculative request, but can never select a shader/pipeline.
    std::unordered_set<size_t> warmed_hints_;
    uint64_t capture_prefetches_=0,capture_warm_skips_=0,capture_deferred_=0;
    std::atomic<uint64_t> stage_bytes_{0};
    std::mutex mx_;
    std::condition_variable cv_;
    std::deque<Job> jobs_;
    std::thread worker_;
    bool stop_=false;
    static constexpr size_t queue_limit=32;
    // Capture speculation uses a stricter cap; legacy explicit deferred
    // registration retains its hard bound. One executing stage is additional.
    static constexpr size_t speculative_limit=8;
    std::atomic<uint64_t> demand_promotions_{0};
    uint64_t bypassed_jobs_=0,speculative_rejected_=0;
    void promote_required(const Pair& pair,uint16_t id){
        // Move required queued VS and FS to the front atomically in VS/FS
        // order; leave all other work in its existing order. A ticket no
        // longer queued is executing or finished, so never resubmit it.
        size_t promoted=0,bypassed=0;
        {
            std::lock_guard<std::mutex> lock(mx_);
            auto next=jobs_.begin();
            for(auto ticket:{pair.vs.ticket,pair.fs.ticket}){
                if(!ticket)continue;
                auto at=std::find_if(next,jobs_.end(),[&](const Job& job){return job.ticket==ticket;});
                if(at==jobs_.end())continue;
                if(at!=next){
                    bypassed+=size_t(at-next);
                    std::rotate(next,at,at+1);
                    ++promoted;
                }
                ++next;
            }
        }
        if(promoted){
            bypassed_jobs_+=bypassed;demand_promotions_.fetch_add(promoted,std::memory_order_relaxed);
            tls_6e_trace::mark("6q_shader_promote",id,bypassed);
        }
    }
    void work(){
        std::unique_lock<std::mutex> lock(mx_);
        for(;;){
            cv_.wait(lock,[&]{return stop_||!jobs_.empty();});
            if(jobs_.empty()&&stop_)return;
            auto task=std::move(jobs_.front());jobs_.pop_front();cv_.notify_all();
            lock.unlock();task.task();lock.lock();
        }
    }
    bool enable_worker(){
        if(worker_.joinable())return true;
        try{worker_=std::thread([this]{work();});return true;}
        catch(const std::system_error&){return false;}
    }
    Stage stage(std::unordered_map<std::string,Stage>& map,const std::string& src,
                const char* kind,uint16_t id,CompileFn compile,bool deferred){
        if(auto i=map.find(src);i!=map.end()){
            ++stage_hits_;std::fprintf(stderr,"[TLS Vulkan 6G] exact stage reuse: id=%u %s\n",unsigned(id),kind);
            return i->second;
        }
        Task task([this,src,kind,id,compile]{
            auto words=compile(src,kind,id);
            if(!valid_binary(words))throw std::runtime_error("runtime shader compiler returned malformed SPIR-V");
            stage_bytes_.fetch_add(words.size()*sizeof(uint32_t),std::memory_order_relaxed);
            return words;
        });
        Stage future{task.get_future().share(),0};
        if(deferred){
            tls_6e_trace::Scope wait("6j_shader_queue_backpressure",id,0,100);
            std::unique_lock<std::mutex> lock(mx_);
            cv_.wait(lock,[&]{return jobs_.size()<queue_limit;});
            future.ticket=enqueued_+1; jobs_.push_back(Job{future.ticket,std::move(task)});++enqueued_;queue_peak_=std::max<uint64_t>(queue_peak_,jobs_.size());cv_.notify_one();
        }else {task();(void)future.get();} // synchronous failure never publishes a failed stage
        map.emplace(src,future);source_bytes_+=src.size();
        return future;
    }
    // Metadata is captured before the renderer knows whether a specialized
    // pipeline already exists. Do not enqueue any compiler work here.
    uint16_t register_metadata(const std::string& key,const std::string& vs,const std::string& fs,CompileFn compile){
        if(auto i=keys_.find(key);i!=keys_.end())return i->second;
        auto s=translate(vs,fs);auto identity=s.vs+std::string(1,'\0')+s.fs;
        if(auto i=sources_.find(identity);i!=sources_.end()){if(keys_.size()<16384)keys_.emplace(key,i->second);return i->second;}
        if(programs_.size()>=LIMIT-FIRST)throw std::runtime_error("runtime GX shader cache capacity reached");
        const auto id=uint16_t(FIRST+programs_.size());
        programs_.push_back({{}, {}, s.dual,identity});stages_.push_back({{}, {},false,compile});
        source_bytes_+=2*identity.size();sources_.emplace(std::move(identity),id);
        if(keys_.size()<16384)keys_.emplace(key,id);
        ++metadata_only_;return id;
    }
    bool request(uint16_t id,bool speculative){
        if(!find(id))return true;
        auto& pair=stages_[id-FIRST];if(pair.published||(pair.vs.valid()&&pair.fs.valid()))return true;
        const auto& identity=programs_[id-FIRST].identity;
        const auto sep=identity.find('\0');
        const auto vs=identity.substr(0,sep),fs=identity.substr(sep+1);
        const bool deferred=speculative&&enable_worker();
        if(speculative&&!deferred)return false;
        if(deferred){
            // Only one producer; consumer can only free slots after this check.
            const size_t needed=unsigned(!pair.vs.valid()&&!vertex_sources_.count(vs))+unsigned(!pair.fs.valid()&&!fragment_sources_.count(fs));
            {std::lock_guard<std::mutex> lock(mx_);if(jobs_.size()+needed>speculative_limit){++speculative_rejected_;return false;}}
        }
        // Synchronous first use when necessary, even on low-core hosts. A
        // preexisting stage future is reused, never compiled twice.
        if(!pair.vs.valid())pair.vs=stage(vertex_sources_,vs,"vert",id,pair.compile,deferred);
        if(!pair.fs.valid())pair.fs=stage(fragment_sources_,fs,"frag",id,pair.compile,deferred);
        ++materialized_;
        if(deferred)tls_6e_trace::mark("6i_shader_queued",id,0);
        return true;
    }
    uint16_t register_pair(const std::string& key,const std::string& vs,const std::string& fs,CompileFn compile,bool deferred){
        if(auto i=keys_.find(key);i!=keys_.end())return i->second;
        auto s=translate(vs,fs);auto identity=s.vs+std::string(1,'\0')+s.fs;
        if(auto i=sources_.find(identity);i!=sources_.end()){if(keys_.size()<16384)keys_.emplace(key,i->second);return i->second;}
        if(programs_.size()>=LIMIT-FIRST)throw std::runtime_error("runtime GX shader cache capacity reached");
        const auto id=uint16_t(FIRST+programs_.size());
        const unsigned hits=unsigned(vertex_sources_.count(s.vs))|(unsigned(fragment_sources_.count(s.fs))<<1);
        auto v=stage(vertex_sources_,s.vs,"vert",id,compile,deferred);
        auto f=stage(fragment_sources_,s.fs,"frag",id,compile,deferred);
        programs_.push_back({{}, {}, s.dual,identity});stages_.push_back({std::move(v),std::move(f),false,compile});
        source_bytes_+=2*identity.size();sources_.emplace(std::move(identity),id);
        if(keys_.size()<16384)keys_.emplace(key,id);
        if(deferred)tls_6e_trace::mark("6i_shader_queued",id,hits);
        return id;
    }
public:
    Cache(){std::fprintf(stderr,"[TLS Vulkan 6Q] shader demand priority enabled; speculative_limit=%zu hard_limit=%zu worker=1\n",speculative_limit,queue_limit);}
    ~Cache(){
        {std::lock_guard<std::mutex> lock(mx_);stop_=true;cv_.notify_all();}
        if(worker_.joinable())worker_.join();
    }
    const Binary* ready(uint16_t id){
        if(!find(id))return nullptr;
        auto& pair=stages_[id-FIRST];auto& b=programs_[id-FIRST];
        if(!pair.published){
            tls_6e_trace::Scope wait("6i_shader_join",id);
            request(id,false);
            promote_required(pair,id);
            // Shared futures retain exception and prevent partial publication.
            auto v=pair.vs.get(),f=pair.fs.get();
            program_bytes_+=(v.size()+f.size())*sizeof(uint32_t);
            b.vs=std::move(v);b.fs=std::move(f);pair.published=true;
        }
        return &b;
    }
    bool pending(uint16_t id)const noexcept{return find(id)&&!stages_[id-FIRST].published;}
    bool requested_pending(uint16_t id)const noexcept {
        return pending(id)&&stages_[id-FIRST].vs.valid()&&stages_[id-FIRST].fs.valid();
    }
    bool poll_ready(uint16_t id){
        if(!pending(id))return true;
        const auto& pair=stages_[id-FIRST];
        if(!pair.vs.valid()||!pair.fs.valid())return false;
        const auto zero=std::chrono::seconds(0);
        if(pair.vs.wait_for(zero)!=std::future_status::ready||pair.fs.wait_for(zero)!=std::future_status::ready)return false;
        ready(id);return true;
    }
    uint16_t resolve_lazy(const std::string& key,const std::string& vs,const std::string& fs,CompileFn compile){
        return register_metadata(key,vs,fs,compile);
    }
    bool request_background(uint16_t id,unsigned logical=std::thread::hardware_concurrency()){
        const char* sync=std::getenv("TLS_VK_6I_SYNC_SHADER");
        if(logical<16||(sync&&!std::strcmp(sync,"1")))return false;
        return request(id,true);
    }
    void clear_warm_hints() noexcept {warmed_hints_.clear();}
    void note_warm_source(const std::string& source) noexcept {
        try{warmed_hints_.insert(std::hash<std::string_view>{}(source));}catch(...){}
    }
    bool prefetch_captured(uint16_t id,unsigned logical=std::thread::hardware_concurrency()) noexcept {
        // Called once for newly registered runtime identity, not per draw.
        // Existing owner-only maps, ONE bounded stage worker, no queue wait.
        const char* off=std::getenv("TLS_VK_6O_CAPTURE_PREFETCH_OFF");
        if(logical<16||!shader_optimizations_6o()||(off&&!std::strcmp(off,"1")))return false;
        const auto* binary=find(id);
        if(!binary||!pending(id)||requested_pending(id))return false;
        if(warmed_hints_.count(std::hash<std::string_view>{}(binary->identity))){
            ++capture_warm_skips_;return false;
        }
        try{
            if(request_background(id,logical)){++capture_prefetches_;tls_6e_trace::mark("6o_capture_prefetch",id);return true;}
        }catch(...){/* exact first-use remains authoritative */}
        ++capture_deferred_;return false;
    }
    uint64_t capture_prefetches()const noexcept{return capture_prefetches_;}
    uint64_t capture_warm_skips()const noexcept{return capture_warm_skips_;}
    uint16_t resolve_deferred(const std::string& key,const std::string& vs,const std::string& fs,CompileFn compile){
        const bool deferred=enable_worker();
        const auto id=register_pair(key,vs,fs,compile,deferred);
        if(!deferred)ready(id);
        return id;
    }
    uint16_t resolve(const std::string& key,const std::string& vs,const std::string& fs,CompileFn compile){
        const auto id=register_pair(key,vs,fs,compile,worker_.joinable());
        ready(id);return id;
    }
    const Binary* find(uint16_t id) const noexcept {return id>=FIRST&&size_t(id-FIRST)<programs_.size()?&programs_[id-FIRST]:nullptr;}
    uint16_t lookup(const std::string& key) const noexcept {auto i=keys_.find(key);return i==keys_.end()?UINT16_MAX:i->second;}
    size_t size()const noexcept{return programs_.size();}
    uint64_t stage_hits()const noexcept{return stage_hits_;}
    uint64_t demand_promotions()const noexcept{return demand_promotions_.load(std::memory_order_relaxed);}
    uint64_t bypassed_jobs()const noexcept{return bypassed_jobs_;}
    uint64_t speculative_rejected()const noexcept{return speculative_rejected_;}
    void report() const noexcept {
        std::fprintf(stderr,"[TLS Vulkan 6Q] shader priority: speculative_limit=%zu hard_limit=%zu promoted_stages=%llu bypassed_jobs=%llu speculative_rejected=%llu\n",
            speculative_limit,queue_limit,(unsigned long long)demand_promotions_.load(std::memory_order_relaxed),(unsigned long long)bypassed_jobs_,(unsigned long long)speculative_rejected_);
        std::fprintf(stderr,"[TLS Vulkan 6O] capture prefetch: queued=%llu warm_skips=%llu deferred=%llu\n",(unsigned long long)capture_prefetches_,(unsigned long long)capture_warm_skips_,(unsigned long long)capture_deferred_);
        std::fprintf(stderr,"[TLS Vulkan 6K] lazy shaders: metadata=%llu materialized=%llu never_requested=%llu\n",(unsigned long long)metadata_only_,(unsigned long long)materialized_,(unsigned long long)(metadata_only_>=materialized_?metadata_only_-materialized_:0));
        std::fprintf(stderr,"[TLS Vulkan 6J] shader cache footprint: pairs=%zu stages=%zu source_bytes=%llu stage_spirv_bytes=%llu program_spirv_bytes=%llu enqueued=%llu queue_peak=%llu\n",
            programs_.size(),vertex_sources_.size()+fragment_sources_.size(),(unsigned long long)source_bytes_,(unsigned long long)stage_bytes_.load(std::memory_order_relaxed),
            (unsigned long long)program_bytes_,(unsigned long long)enqueued_,(unsigned long long)queue_peak_);
    }
};
// All capture and draw operations run on the video thread. Binaries persist
// until process exit and IDs are never recycled while a pipeline may use them.
inline Cache& cache(){static Cache c;return c;}
}
