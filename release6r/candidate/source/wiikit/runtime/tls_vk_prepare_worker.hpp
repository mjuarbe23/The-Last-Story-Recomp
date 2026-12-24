#pragma once
// Bounded persistent CPU-only jobs. No Vulkan calls or GX state mutations here.
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <exception>
#include <functional>
#include <mutex>
#include <stdexcept>
#include <system_error>
#include <thread>
#include <utility>
#include <cstring>
#include <limits>
#include <vector>
#include <array>
#include <type_traits>
namespace tls_vk_prepare {
using Clock=std::chrono::steady_clock;
inline uint64_t micros(Clock::time_point t) noexcept {
    return uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(Clock::now()-t).count());
}
// Includes the existing vertex upload worker. Unknown/small CPUs stay serial.
inline unsigned budget(unsigned logical) noexcept {return logical>=12?3u:logical>=8?2u:logical>=4?1u:0u;}
class Worker {
    std::mutex mx; std::condition_variable cv; std::thread thread;
    bool busy=false,stop=false; std::function<void()> task; std::exception_ptr error;
    uint64_t elapsed=0;
    void run(){
        std::unique_lock<std::mutex> lock(mx);
        for(;;){
            cv.wait(lock,[&]{return busy||stop;});if(stop)return;
            auto job=std::move(task);lock.unlock();auto t=Clock::now();std::exception_ptr failure;
            try{job();}catch(...){failure=std::current_exception();}
            auto us=micros(t);job=nullptr;lock.lock();error=failure;elapsed=us;busy=false;cv.notify_all();
        }
    }
public:
    Worker()=default; Worker(const Worker&)=delete; Worker& operator=(const Worker&)=delete;
    // Failure to start a thread is safe: caller runs the same job synchronously.
    bool start(std::function<void()> fn){
        std::lock_guard<std::mutex> lock(mx);if(busy)throw std::logic_error("prepare worker still busy");
        if(!thread.joinable()){try{thread=std::thread([this]{run();});}catch(const std::system_error&){return false;}}
        error=nullptr;elapsed=0;task=std::move(fn);busy=true;cv.notify_one();return true;
    }
    bool finished(){std::lock_guard<std::mutex> lock(mx);return !busy;}
    void wait() noexcept {std::unique_lock<std::mutex> lock(mx);cv.wait(lock,[&]{return !busy;});}
    uint64_t finish(){wait();std::lock_guard<std::mutex> lock(mx);if(error)std::rethrow_exception(error);return elapsed;}
    ~Worker(){wait();{std::lock_guard<std::mutex> lock(mx);stop=true;cv.notify_one();}if(thread.joinable())thread.join();}
};
// Shared by the renderer and host parity tests. Offset order is first encounter,
// not unordered-map iteration order. All destination buffers are disjoint.
template<class Draws,class Map,class Offsets>
size_t xf(const Draws& draws,Map& offsets,Offsets& per_draw,void* dst,uint32_t stride,size_t limit){
    offsets.clear();per_draw.assign(draws.size(),UINT32_MAX);
    for(size_t i=0;i<draws.size();++i){
        if(!draws[i].xf)continue;
        auto it=offsets.find(draws[i].xf.get());
        if(it==offsets.end()){
            if(offsets.size()>=limit)throw std::runtime_error("TEV frame exceeds bounded XF UBO snapshots");
            const uint32_t off=uint32_t(offsets.size())*stride;
            std::memcpy(static_cast<uint8_t*>(dst)+off,draws[i].xf->data(),sizeof(*draws[i].xf));
            it=offsets.emplace(draws[i].xf.get(),off).first;
        }
        per_draw[i]=it->second;
    }
    return offsets.size();
}
template<class Draws,class Map,class Offsets,class Copy>
size_t xf_snapshot(const Draws& draws,Map& offsets,Offsets& per_draw,void* dst,uint32_t stride,size_t limit,Copy copy){
    offsets.clear();per_draw.assign(draws.size(),UINT32_MAX);
    for(size_t i=0;i<draws.size();++i){
        const void* identity=draws[i].xf_identity();if(!identity)continue;
        auto it=offsets.find(identity);
        if(it==offsets.end()){
            if(offsets.size()>=limit)throw std::runtime_error("TEV frame exceeds bounded XF UBO snapshots");
            const uint32_t off=uint32_t(offsets.size())*stride;
            copy(draws[i],static_cast<uint8_t*>(dst)+off,offsets.size());
            it=offsets.emplace(identity,off).first;
        }
        per_draw[i]=it->second;
    }
    return offsets.size();
}
template<class Draws,class Offsets>
uint64_t ps(const Draws& draws,Offsets& per_draw,void* dst,uint32_t stride,bool reuse){
    per_draw.assign(draws.size(),UINT32_MAX);uint32_t count=0;uint64_t reused=0;
    for(size_t i=0;i<draws.size();++i){
        if(reuse&&i&&!std::memcmp(&draws[i-1].ps,&draws[i].ps,sizeof(draws[i].ps))){per_draw[i]=per_draw[i-1];++reused;}
        else{const uint32_t off=count++*stride;std::memcpy(static_cast<uint8_t*>(dst)+off,&draws[i].ps,sizeof(draws[i].ps));per_draw[i]=off;}
    }
    return reused;
}
// Byte-exact per-slot host mirror. Do not read back write-combined GPU memory.
template<class State> struct PsBank {
    std::vector<std::array<uint8_t,sizeof(State)>> bytes;
    size_t valid=0;
    uint64_t written=0,skipped=0;
    void copy(size_t i,const State& state,void* dst){
        if(i<valid&&!std::memcmp(bytes[i].data(),&state,sizeof(State))){skipped+=sizeof(State);return;}
        if(bytes.size()<=i)bytes.resize(i+1);
        std::memcpy(dst,&state,sizeof(State));std::memcpy(bytes[i].data(),&state,sizeof(State));
        if(i==valid)++valid;written+=sizeof(State);
    }
};
template<class Draws,class Offsets,class Bank>
uint64_t ps_mirrored(const Draws& draws,Offsets& per_draw,void* dst,uint32_t stride,Bank& bank){
    per_draw.assign(draws.size(),UINT32_MAX);uint32_t count=0;uint64_t reused=0;
    for(size_t i=0;i<draws.size();++i){
        if(i&&!std::memcmp(&draws[i-1].ps,&draws[i].ps,sizeof(draws[i].ps))){per_draw[i]=per_draw[i-1];++reused;}
        else{const uint32_t off=count*stride;bank.copy(count++,draws[i].ps,static_cast<uint8_t*>(dst)+off);per_draw[i]=off;}
    }
    return reused;
}

}
