#pragma once
// 6P: release-low-overhead or explicit full timeline, independently
// checkpointed by a bounded writer. Same crash-safe publication protocol.
// No producer file I/O, GPU commands or render-thread waits while running.
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>
#include <algorithm>
#include <condition_variable>
#include <mutex>
#include <thread>
namespace tls_6e_trace {
using Clock=std::chrono::steady_clock;
inline uint64_t now() noexcept {return uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(Clock::now().time_since_epoch()).count());}
struct Entry {std::atomic<bool> ready{false};const char* event=nullptr;uint64_t start=0,duration=0,a=0,b=0;};
inline std::unique_ptr<Entry[]> records;
inline size_t capacity=0,detail_capacity=0;
inline bool adaptive=false;
inline bool release_lean=false;
inline std::atomic<size_t> present_cursor{0},filtered{0};
inline constexpr size_t default_detail=1572864, lean_detail=262144, present_capacity=786432;
inline bool marker_exists(const char* name) noexcept {
    if(auto* f=std::fopen(name,"rb")){std::fclose(f);return true;}
    return false;
}
inline bool important(const char* event,uint64_t duration,uint64_t b) noexcept {
    // Most long-run marks have zero duration. Avoid scanning the wait
    // name list on that hot path. Preserve meaningful nested waits, cold
    // pipeline activity and every unique present in its independent lane.
    if(duration>=5000){
        if(std::strcmp(event,"gx_batch")==0||std::strcmp(event,"gx_vk_record")==0||
           std::strcmp(event,"native_flush")==0||std::strcmp(event,"tev_prepare")==0)
            return duration>=20000;
        return true;
    }
    if(duration>=1000&&(std::strcmp(event,"gx_fence_wait")==0||
       std::strcmp(event,"gx_drain")==0||std::strcmp(event,"gx_vkQueueSubmit")==0||
       std::strcmp(event,"gx_submit_join")==0||std::strcmp(event,"wsi_image_fence")==0||
       std::strcmp(event,"wsi_vkQueuePresent")==0||std::strcmp(event,"wsi_vkAcquireNextImageKHR")==0||
       std::strcmp(event,"vi_clock_lateness")==0||std::strcmp(event,"6h_efb_target")==0||
       std::strcmp(event,"6h_memory_allocate")==0||std::strcmp(event,"6h_image_create")==0))
        return true;
    if(event[0]=='6')return std::strcmp(event,"6i_shader_queued")==0||
        std::strcmp(event,"6f_shader_compile_miss")==0||std::strcmp(event,"6f_pipeline_foreground")==0||
        std::strcmp(event,"6j_shader_queue_backpressure")==0||std::strcmp(event,"6j_ssao_recovered")==0||
        std::strcmp(event,"6k_hybrid_promote")==0||std::strcmp(event,"6l_texture_page_allocate")==0||
        std::strcmp(event,"6l_texture_new_image")==0||std::strcmp(event,"6m_efb_prewarm_shape")==0||
        std::strcmp(event,"6m_efb_prewarm_hit")==0||std::strcmp(event,"6n_efb_page_allocate")==0||
        std::strcmp(event,"6n_efb_suballocate")==0||std::strcmp(event,"6o_capture_prefetch")==0||
        std::strcmp(event,"6o_pipeline_ready")==0||std::strcmp(event,"6q_shader_promote")==0;
    return b>=10000&&std::strcmp(event,"gpu_batch_duration")==0;
}
// Unlike the 6O full profile, release mode never records routine idle or
// the millions of short per-batch events. Important cold-pipeline, resource,
// queue/clock and window-operation events survive from the FIRST frame.
// Keep this separate from the legacy/full profile: its semantics stay intact.
inline bool lean_important(const char* event,uint64_t duration,uint64_t b) noexcept {
    // Fast reject common short/zero-duration markers before string scans.
    // The only informative zero-duration marks are the existing selected 6x
    // events and GPU durations encoded in b (present lane handled separately).
    if(duration<1000){
        if(event[0]=='6'){
            switch(event[1]){
                case 'f':case 'i':case 'j':case 'k':case 'l':case 'm':case 'n':case 'o':case 'q':
                    return important(event,duration,b);
                default:return false;
            }
        }
        return b>=10000&&event[0]=='g'&&std::strcmp(event,"gpu_batch_duration")==0;
    }
    if(event[0]=='i'&&std::strcmp(event,"idle")==0)return duration>=20000;
    if(duration>=1000&&(std::strcmp(event,"events")==0||
        std::strcmp(event,"6p_sdl_poll")==0||std::strcmp(event,"6p_sdl_handler")==0||
        std::strcmp(event,"guest_queue_wait")==0||std::strcmp(event,"6g_field_lateness")==0||
        std::strcmp(event,"6i_pipeline_join")==0||std::strcmp(event,"6i_pipeline_sync")==0||
        std::strcmp(event,"6i_shader_join")==0||std::strcmp(event,"6k_vkCreateGraphicsPipelines")==0||
        std::strcmp(event,"6k_pipeline_build")==0||std::strcmp(event,"6h_texture_resolve_upload")==0||
        std::strcmp(event,"6h_buffer_create")==0||std::strcmp(event,"vkAllocateMemory")==0||
        std::strcmp(event,"wsi_acquire")==0||std::strcmp(event,"wsi_frame_fence")==0))return true;
    return important(event,duration,b);
}
inline std::atomic<size_t> cursor{0};
inline std::atomic<bool> enabled{false};
inline bool active() noexcept{return enabled.load(std::memory_order_acquire);}
// Single writer owns the stream. Readers only access entries after the
// producer's release publication. A reserved but not published entry is
// deferred, not skipped, while running. No slot is overwritten.
struct Writer {
    FILE* file=nullptr;
    char name[96]{};
    std::mutex mutex;
    std::condition_variable cv;
    std::thread worker;
    bool stop=false,failed=false;
    size_t detail_next=0,present_next=0,written=0,present_written=0;
    size_t checkpoints=0,max_rows=0,max_pending_detail=0;
    uint64_t max_checkpoint_us=0,max_flush_us=0;
    bool write(size_t index,bool presentation){
        const auto& e=records[index];
        if(!e.ready.load(std::memory_order_acquire))return false;
        if(std::fprintf(file,"%s,%llu,%llu,%llu,%llu\n",e.event,
            (unsigned long long)e.start,(unsigned long long)e.duration,
            (unsigned long long)e.a,(unsigned long long)e.b)<0){failed=true;return false;}
        ++written;if(presentation)++present_written;return true;
    }
    void checkpoint(bool final){
        if(!file||failed)return;
        const auto begin=now();
        const auto before=written;
        const size_t dl=std::min(cursor.load(std::memory_order_acquire),detail_capacity);
        const size_t pl=adaptive?std::min(present_cursor.load(std::memory_order_acquire),present_capacity):0;
        // In release mode bound detail output to 4096 rows per checkpoint;
        // the full diagnostic profile keeps the old 65536-row budget.
        // Presentation records are independent of the detail limit.
        max_pending_detail=std::max(max_pending_detail,dl>detail_next?dl-detail_next:size_t(0));
        const size_t row_budget=release_lean?4096:65536;
        const size_t detail_stop=final?dl:std::min(dl,detail_next+row_budget);
        while(detail_next<detail_stop){
            if(!write(detail_next,false)&&!final)break;
            ++detail_next;if(failed)break;
        }
        while(!failed&&present_next<pl){
            if(!write(detail_capacity+present_next,true)&&!final)break;
            ++present_next;
        }
        const auto flush_begin=now();
        if(std::fflush(file)!=0)failed=true;
        if(!final){
            ++checkpoints;max_rows=std::max(max_rows,written-before);
            max_checkpoint_us=std::max(max_checkpoint_us,now()-begin);
            max_flush_us=std::max(max_flush_us,now()-flush_begin);
        }
    }
    void run(){
        std::unique_lock<std::mutex> lock(mutex);
        for(;;){
            if(cv.wait_for(lock,std::chrono::seconds(1),[&]{return stop;}))return;
            lock.unlock();checkpoint(false);lock.lock();
        }
    }
};
inline std::atomic<bool> dump_started{false};
inline Writer* writer=nullptr; // released by dump, never destroyed under a producer
inline void dump() noexcept;
inline bool start(size_t count=default_detail,bool persist=true) noexcept {
 if(records||!count)return false;
 const char* off=std::getenv("TLS_VK_6E_TRACE_OFF");
 if((off&&std::strcmp(off,"1")==0)||marker_exists("TLS_6P_TRACE_OFF")){
     std::fprintf(stderr,"[TLS 6P trace] profile=off\n");return false;
 }
 adaptive=count==default_detail;
 const char* full=std::getenv("TLS_VK_6P_FULL_TRACE");
 // Test/explicit-size callers retain raw fixed-size behavior.
 release_lean=adaptive&&persist&&!(full&&std::strcmp(full,"1")==0)&&!marker_exists("TLS_6P_FULL_TRACE");
 detail_capacity=release_lean?lean_detail:count;
 capacity=detail_capacity+(adaptive?present_capacity:0);
 records.reset(new(std::nothrow) Entry[capacity]);if(!records){capacity=detail_capacity=0;return false;}
 present_cursor.store(0,std::memory_order_relaxed);filtered.store(0,std::memory_order_relaxed);
 cursor.store(0,std::memory_order_relaxed);
 if(persist){
     try{
         writer=new Writer;
         const auto stamp=std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
         std::snprintf(writer->name,sizeof writer->name,"TLS_6R_trace_%lld.csv",(long long)stamp);
         writer->file=std::fopen(writer->name,"wb");
         if(writer->file){
             std::setvbuf(writer->file,nullptr,_IOFBF,65536);
             std::fprintf(writer->file,"event,start_us,duration_us,a,b\n");
             std::fflush(writer->file);
             try{writer->worker=std::thread([w=writer]{w->run();});}catch(...){}
             std::fprintf(stderr,"[TLS 6P trace] profile=%s file=%s periodic=%u checkpoint_ms=1000 detail_capacity=%zu row_budget=%u\n",
                 release_lean?"lean":"full",writer->name,unsigned(writer->worker.joinable()),detail_capacity,release_lean?4096u:65536u);
         }else std::fprintf(stderr,"[TLS 6O trace] cannot open %s\n",writer->name);
         std::atexit(dump);
     }catch(...){std::fprintf(stderr,"[TLS 6O trace] writer unavailable; tracing remains memory-only\n");}
 }
 enabled.store(true,std::memory_order_release);return true;
}
inline void span(const char* event,uint64_t t,uint64_t duration=0,uint64_t a=0,uint64_t b=0) noexcept {
 if(!active())return;
 size_t i;
 if(adaptive&&std::strcmp(event,"xfb_unique_present")==0){
     const auto pos=present_cursor.fetch_add(1,std::memory_order_relaxed);
     if(pos>=present_capacity)return;
     i=detail_capacity+pos;
 }else{
     // Reserve the last third of the ordinary timeline for significant events.
     if((release_lean&&!lean_important(event,duration,b))||
        (adaptive&&!release_lean&&cursor.load(std::memory_order_relaxed)>=1048576&&!important(event,duration,b))){
         filtered.fetch_add(1,std::memory_order_relaxed);return;
     }
     i=cursor.fetch_add(1,std::memory_order_relaxed);if(i>=detail_capacity)return;
 }
 auto& e=records[i];e.event=event;e.start=t;e.duration=duration;e.a=a;e.b=b;e.ready.store(true,std::memory_order_release);
}
inline void mark(const char* event,uint64_t a=0,uint64_t b=0) noexcept {if(active())span(event,now(),0,a,b);}
struct Scope {
 const char* name;uint64_t t,a,b,min_us;bool on;
 Scope(const char* event,uint64_t x=0,uint64_t y=0,uint64_t minimum=0,bool capture=true) noexcept:name(event),t(0),a(x),b(y),min_us(minimum),on(capture&&active()){if(on)t=now();}
 ~Scope(){if(on){const auto d=now()-t;if(d>=min_us)span(name,t,d,a,b);}}
 Scope(const Scope&)=delete;Scope& operator=(const Scope&)=delete;
};
inline void dump() noexcept {
 if(dump_started.exchange(true,std::memory_order_acq_rel))return;
 enabled.store(false,std::memory_order_release);
 auto* w=writer;
 if(!w)return;
 writer=nullptr;
 {std::lock_guard<std::mutex> lock(w->mutex);w->stop=true;w->cv.notify_all();}
 if(w->worker.joinable())w->worker.join();
 w->checkpoint(true);
 const auto details=cursor.load(std::memory_order_acquire),presents=present_cursor.load(std::memory_order_acquire);
 const auto n=details+presents;
 const bool ok=w->file&&!w->failed&&std::ferror(w->file)==0;
 const int closed=w->file?std::fclose(w->file):-1;
 std::fprintf(stderr,"[TLS 6E trace] file=%s written=%zu reserved=%zu capacity=%zu lost=%zu filtered=%zu present_written=%zu present_lost=%zu status=%s\n",
     w->name,w->written,n,capacity,n-w->written,filtered.load(),w->present_written,presents-w->present_written,ok&&closed==0?"OK":"ERROR");
 std::fprintf(stderr,"[TLS 6P trace] writer checkpoints=%zu max_rows=%zu max_pending_detail=%zu max_checkpoint_us=%llu max_flush_us=%llu\n",
     w->checkpoints,w->max_rows,w->max_pending_detail,(unsigned long long)w->max_checkpoint_us,(unsigned long long)w->max_flush_us);
 delete w;
 // Do not release the records while a producer may be finishing a write.
}
}
