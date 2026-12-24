// Exercise the shipping cache with real translated GX sources and a deterministic
// blocked compiler. No timing assertion about Windows or real GPU compilation.
#include "tls_vk_runtime_shaders.hpp"
#include <array>
#include <cassert>
#include <atomic>
#include <chrono>
#include <mutex>
#include <thread>
#include <vector>
using namespace tls_vk_runtime_shaders;
using namespace std::chrono_literals;
void gx_shader_gen(const uint32_t*,const uint32_t*,uint8_t,std::string&,std::string&);
struct Run {uint16_t id;bool fs;};
std::mutex log_mutex;
std::vector<Run> runs;
std::atomic<bool> entered{false},release{false};
std::atomic<uint16_t> gated{0};
std::vector<uint32_t> compiler(const std::string&,const char* stage,uint16_t id){
    const bool fs=std::string_view(stage)=="frag";
    {std::lock_guard<std::mutex> lock(log_mutex);runs.push_back({id,fs});}
    if(id==gated.load()&&!fs){entered=true;while(!release.load())std::this_thread::yield();}
    return {0x07230203,0x10000,0,1,0,0x10000};
}
std::vector<uint32_t> failing(const std::string&,const char*,uint16_t){throw std::runtime_error("compiler exception");}
template<class F> void wait_for(F&& f){auto end=std::chrono::steady_clock::now()+5s;while(!f()){assert(std::chrono::steady_clock::now()<end);std::this_thread::yield();}}
int main(){
    std::array<uint32_t,256> bp{};std::array<uint32_t,0x1058> xf{};std::string v,f;
    gx_shader_gen(bp.data(),xf.data(),0,v,f);
    {
        Cache c;
        auto add=[&](std::string name){return c.resolve_lazy(name,v+"\n// v "+name,f+"\n// f "+name,compiler);};
        auto blocked=add("blocked"),old=add("old"),urgent_v=add("urgent_v"),urgent_f=add("urgent_f");
        auto alias=c.resolve_lazy("alias",v+"\n// v urgent_v",f+"\n// f urgent_f",compiler);
        auto rejected=add("rejected");
        gated=blocked;
        assert(c.prefetch_captured(blocked,16));
        wait_for([]{return entered.load();});
        assert(c.prefetch_captured(old,16));
        assert(c.prefetch_captured(urgent_v,16));
        assert(c.prefetch_captured(urgent_f,16));
        // Seven pending stages, one in flight. The cap rejects a new pair
        // atomically, but shared existing stages can still be reused.
        assert(!c.prefetch_captured(rejected,16)&&!c.requested_pending(rejected));
        assert(c.speculative_rejected()==1);
        assert(c.request_background(alias,16)&&c.requested_pending(alias));
        assert(!c.poll_ready(alias));
        // The compiler cannot advance until the production ready() path has
        // promoted BOTH exact shared-stage tickets. No sleep-based ordering.
        std::thread unblock([&]{wait_for([&]{return c.demand_promotions()==2;});release=true;});
        const Binary* result=c.ready(alias);
        unblock.join();
        assert(result&&valid_binary(result->vs)&&valid_binary(result->fs));
        assert(c.bypassed_jobs()>=2);
        {
            std::lock_guard<std::mutex> lock(log_mutex);
            assert(runs.size()>=3);
            assert(runs[0].id==blocked&&!runs[0].fs);
            assert(runs[1].id==urgent_v&&!runs[1].fs);
            assert(runs[2].id==urgent_f&&runs[2].fs);
        }
        for(auto id:{blocked,old,urgent_v,urgent_f,rejected})
            assert(valid_binary(c.ready(id)->vs));
        // Exact sharing: ten unique stages, including the rejected pair's
        // synchronous first use; the alias did not compile either stage again.
        {std::lock_guard<std::mutex> lock(log_mutex);assert(runs.size()==10);}
        assert(c.ready(alias)==result);
        c.report();
    }
    {
        Cache c;
        const auto cold=c.resolve_lazy("low-core",v,f,compiler);
        assert(!c.prefetch_captured(cold,8)&&!c.requested_pending(cold));
        assert(valid_binary(c.ready(cold)->fs)&&c.demand_promotions()==0);
        auto bad=c.resolve_lazy("bad",v,f+"\n// broken",failing);
        assert(c.request_background(bad,16));
        for(int i=0;i<2;++i){try{c.ready(bad);assert(false);}catch(const std::runtime_error&){}}
        assert(c.find(bad)->vs.empty()&&c.find(bad)->fs.empty());
    }
    puts("PASS 6Q bounded prefetch, demanded VS/FS ahead of older speculative jobs, exact shared-stage aliases, single execution, synchronous fallback, low-core gate, failure and drain.");
}
