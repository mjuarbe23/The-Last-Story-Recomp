#include "tls_vk_retrace_priority.hpp"
#include "tls_vk_pipeline_disk_cache.hpp"
#include <cassert>
#include <iostream>
#include <deque>
int main(){
 using tls_vk_retrace_priority::defer;
 assert(!defer(false,1,2,5,4));assert(!defer(true,2,2,5,4));
 assert(!defer(true,1,2,4,4));assert(!defer(true,1,2,3,4));
 assert(defer(true,1,2,5,4));assert(defer(true,UINT32_MAX,0,5,4));
 // A frame and a readback already queued remain FIFO; new work waits for dispatch.
 std::deque<uint64_t> q{3,4,5,6};uint32_t seen=1,signal=2;uint64_t cutoff=4;
 assert(!defer(true,seen,signal,q.front(),cutoff));q.pop_front();seen=signal;
 assert(!defer(true,seen,signal,q.front(),cutoff));q.pop_front();
 signal=3;assert(defer(true,seen,signal,q.front(),cutoff));seen=signal;
 assert(!defer(true,seen,signal,q.front(),cutoff));q.pop_front();assert(q.front()==6);
 using namespace tls_vk_pipeline_cache;
 Identity id{0x1002,0x744c,42,{1,2,3}};Bytes b(48,0);
 auto put=[&](size_t i,uint32_t n){for(unsigned k=0;k<4;++k)b[i+k]=uint8_t(n>>(8*k));};
 put(0,32);put(4,1);put(8,id.vendor);put(12,id.device);std::memcpy(b.data()+16,id.uuid.data(),16);
 auto dir=fs::temp_directory_path()/("tls-6f-test-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));auto f=path(dir,id);
 LoadStatus primary{},previous{};assert(recover(f,id,primary,previous).empty()&&primary==LoadStatus::Missing);
 assert(save_recoverable(f,id,b));auto c=b;c.back()=7;assert(save_recoverable(f,id,c));assert(load(previous_path(f),id)==b);
 assert(recover(f,id,primary,previous)==c&&primary==LoadStatus::Ok);
 {std::fstream out(f,std::ios::in|std::ios::out|std::ios::binary);out.seekp(-1,std::ios::end);out.put('x');}
 assert(recover(f,id,primary,previous)==b&&primary==LoadStatus::Checksum&&previous==LoadStatus::Ok);
 assert(!save_recoverable(f,id,{}));assert(load(previous_path(f),id)==b);
 assert(save_recoverable(f,id,c));assert(load(previous_path(f),id)==b);assert(load(f,id)==c);
 auto other=id;other.uuid[0]=7;assert(recover(f,other,primary,previous).empty()&&primary==LoadStatus::Identity&&previous==LoadStatus::Identity);
 fs::remove_all(dir);std::cout<<"PASS: retrace cutoff FIFO policy, wrap, rollback, cache diagnosis and previous-generation recovery\n";
}
