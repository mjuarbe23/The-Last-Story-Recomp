#pragma once
#include "tls_vk_prepare_worker.hpp"
#include <cstdint>
// Owner thread only manages key and handle. The worker writes result, and
// finish/wait publishes it before the owner reads it. No substitution.
namespace tls_vk_lookahead {
template<class Handle> class Pending {
 tls_vk_prepare::Worker worker; Handle result{}; uint64_t key=0; bool active=false;
public:
 uint64_t started=0,used=0,failed=0,discarded=0,compile_us=0,join_us=0;
 bool start(uint64_t k,std::function<Handle()> f){if(active)return false;result={};key=k;
   if(!worker.start([this,f=std::move(f)]{result=f();}))return false;active=true;++started;return true;}
 bool matches(uint64_t k)const{return active&&key==k;}
 bool busy()const noexcept{return active;}
 bool ready(){return active&&worker.finished();}
 uint64_t exact_key()const noexcept{return key;}
 Handle finish(){if(!active)return {};auto t=tls_vk_prepare::Clock::now();active=false;
   try{compile_us+=worker.finish();}catch(...){++failed;result={};}
   join_us+=tls_vk_prepare::micros(t);auto h=result;result={};return h;}
 Handle take(uint64_t k){if(!matches(k))return {};auto h=finish();if(h)++used;return h;}
 template<class Destroy> void clear(Destroy destroy)noexcept{if(active){auto h=finish();if(h){++discarded;destroy(h);}}}
 ~Pending(){worker.wait();}
};
}

// Multiple independent exact-key jobs, with bounded worker count selected by
// caller. Results are published only after joining the matching job.
namespace tls_vk_lookahead {
template<class Handle,size_t N> class Batch {
    std::array<Pending<Handle>,N> jobs;
    void totals() noexcept {
        started=used=failed=discarded=compile_us=join_us=0;
        for(const auto& j:jobs){started+=j.started;used+=j.used;failed+=j.failed;discarded+=j.discarded;compile_us+=j.compile_us;join_us+=j.join_us;}
    }
public:
    uint64_t started=0,used=0,failed=0,discarded=0,compile_us=0,join_us=0;
    size_t active()const noexcept{size_t n=0;for(const auto& j:jobs)n+=j.busy();return n;}
    bool matches(uint64_t k)const{for(const auto& j:jobs)if(j.matches(k))return true;return false;}
    bool start(uint64_t k,std::function<Handle()> work){
        if(matches(k))return false;
        for(auto& j:jobs)if(j.start(k,work)){totals();return true;}
        return false;
    }
    Handle take(uint64_t k){for(auto& j:jobs)if(j.matches(k)){auto h=j.take(k);totals();return h;}return {};}
    template<class Consumer> void collect_ready(Consumer consume){
        for(auto& j:jobs)if(j.ready()){const auto k=j.exact_key();auto h=j.take(k);consume(k,h);}
        totals();
    }
    template<class Destroy> void clear(Destroy destroy)noexcept{for(auto& j:jobs)j.clear(destroy);totals();}
};
}
