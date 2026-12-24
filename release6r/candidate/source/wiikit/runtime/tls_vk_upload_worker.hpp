#pragma once
#include <condition_variable>
#include <cstddef>
#include <cstring>
#include <mutex>
#include <thread>
#include <stdexcept>
namespace tls_vk_upload {
class Worker {
    std::mutex mutex;
    std::condition_variable cv;
    std::thread worker;
    bool pending=false,stop=false;
    void* dst=nullptr;const void* src=nullptr;size_t bytes=0;
    void loop(){
        std::unique_lock<std::mutex> lock(mutex);
        for(;;){
            cv.wait(lock,[&]{return pending||stop;});
            if(stop)return;
            auto d=dst;auto s=src;auto n=bytes;
            lock.unlock();std::memcpy(d,s,n);lock.lock();
            pending=false;cv.notify_all();
        }
    }
public:
    Worker()=default;
    Worker(const Worker&)=delete;Worker& operator=(const Worker&)=delete;
    void start(void* d,const void* s,size_t n){
        std::lock_guard<std::mutex> lock(mutex);
        if(pending)throw std::logic_error("upload worker already busy");
        if(!worker.joinable())worker=std::thread([this]{loop();});
        dst=d;src=s;bytes=n;pending=true;cv.notify_all();
    }
    void wait(){std::unique_lock<std::mutex> lock(mutex);cv.wait(lock,[&]{return !pending;});}
    ~Worker(){wait();{std::lock_guard<std::mutex> lock(mutex);stop=true;cv.notify_all();}if(worker.joinable())worker.join();}
};
}
