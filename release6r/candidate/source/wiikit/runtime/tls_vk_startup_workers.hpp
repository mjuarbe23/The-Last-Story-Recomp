#pragma once
// Startup-only bounded job runner. No spin waiting, no in-game thread oversubscription.
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <chrono>
#include <mutex>
#include <thread>
#include <vector>
namespace tls_vk_startup {
inline unsigned budget(unsigned logical,bool conservative=false) noexcept { return !conservative&&logical>=8?2u:1u; }
// A job must catch and report its own failures. Progress runs on the caller.
// If worker creation fails, existing workers or the caller finish all jobs.
template<class Job,class Progress>
void run(size_t count,unsigned requested,Job job,Progress progress){
    if(!count){progress(0);return;}
    const unsigned n=unsigned(std::min<size_t>(count,std::max(1u,std::min(2u,requested))));
    std::atomic<size_t> next{0},completed{0};std::mutex m;std::condition_variable cv;
    auto execute=[&]{for(;;){auto i=next.fetch_add(1);if(i>=count)break;job(i);{std::lock_guard<std::mutex> lock(m);++completed;}cv.notify_one();}};
    std::vector<std::thread> threads;threads.reserve(n);
    struct Join{std::vector<std::thread>& ts;~Join(){for(auto& t:ts)if(t.joinable())t.join();}} join{threads};
    for(unsigned i=0;i<n;++i){try{threads.emplace_back(execute);}catch(...){break;}}
    if(threads.empty())execute();
    size_t last=0;progress(0);
    while(last<count){std::unique_lock<std::mutex> lock(m);cv.wait_for(lock,std::chrono::milliseconds(100),[&]{return completed.load()!=last;});last=completed.load();lock.unlock();progress(last);}
}
// Cold/interrupted prewarm only: keep each exact source group intact and
// checkpoint between joined waves, never during a pipeline creation call.
// The final wave is persisted by the existing end-of-startup transaction.
inline constexpr size_t checkpoint_states=256;
template<class Weight,class Job,class Progress,class Checkpoint>
void run_waves(size_t count,unsigned requested,bool conservative,Weight weight,Job job,Progress progress,Checkpoint checkpoint){
    if(!conservative||!count){run(count,conservative?1u:requested,job,progress);return;}
    size_t first=0;
    while(first<count){
        size_t last=first,states=0;
        do {
            const size_t n=weight(last);
            if(last>first&&(states>=checkpoint_states||n>checkpoint_states-states))break;
            states+=n;++last;
        }while(last<count&&states<checkpoint_states);
        run(last-first,1,[&](size_t i){job(first+i);},[&](size_t n){progress(first+n);});
        // run's local Join guard has finished, including the last worker.
        first=last;
        if(first<count)checkpoint(first);
    }
}

}
