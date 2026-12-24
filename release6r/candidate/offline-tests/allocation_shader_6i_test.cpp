#include "tls_vk_upload_arena_6i.hpp"
#include "tls_vk_runtime_shaders.hpp"
#include "tls_vk_pipeline_lookahead.hpp"
#include <cassert>
#include <atomic>
#include <random>
#include <chrono>
#include <thread>
#include <cstdio>
void gx_shader_gen(const uint32_t*,const uint32_t*,uint8_t,std::string&,std::string&);
using namespace tls_vk_runtime_shaders;
std::atomic<unsigned> vert{0},frag{0};
std::atomic<bool> permit{true},entered{false};
std::vector<uint32_t> compiler(const std::string& text,const char* stage,uint16_t id){
    assert(!text.empty()&&id>=88);
    entered=true;
    while(!permit.load())std::this_thread::yield();
    if(std::string(stage)=="vert")++vert;else ++frag;
    return {0x07230203,0x10000,0,1,0,0x10000};
}
std::vector<uint32_t> failure(const std::string&,const char*,uint16_t){throw std::runtime_error("test failure");}
int main(){
 using namespace tls_vk_upload_arena_6i;
 uint64_t cursor=0;assert(reserve(cursor,4096,4)==0&&cursor==4);
 assert(reserve(cursor,4096,257)==256&&cursor==513);
 assert(reserve(cursor,4096,4096)==UINT64_MAX&&cursor==513);
 assert(reserve(cursor,4096,0)==UINT64_MAX&&cursor==513);
 cursor=UINT64_MAX-1;assert(reserve(cursor,UINT64_MAX,1)==UINT64_MAX);
 std::mt19937_64 rng(20);
 for(unsigned k=0;k<1000;++k){cursor=0;uint64_t capacity=4096+(rng()%65536);
    for(unsigned i=0;i<400;++i){auto old=cursor,n=rng()%8192;auto start=reserve(cursor,capacity,n);
      if(start==UINT64_MAX)assert(cursor==old);
      else assert(n&&start%256==0&&start>=old&&cursor==start+n&&cursor<=capacity);
    }
 }
 Slots slots;slots.begin(0,1,0);slots.begin(1,2,0);
 try{slots.begin(0,3,0);assert(false);}catch(const std::logic_error&){}
 slots.begin(0,3,1);
 try{slots.begin(1,4,1);assert(false);}catch(const std::logic_error&){}
 slots.begin(1,5,4);slots.begin(0,7,5); // read-only submissions can leave gaps
 assert(efb_pool_budget(512ull<<20)==128ull<<20);
 assert(efb_pool_budget(6140ull<<20)==512ull<<20);
 assert(efb_pool_budget(256ull<<20)==64ull<<20);
 puts("PASS: aligned bounded upload suballocation (400,000 randomized requests), independent fence slots, adaptive EFB cap");
 std::array<uint32_t,256> bp{};std::array<uint32_t,0x1058> xf{};std::string vs,fs;
 gx_shader_gen(bp.data(),xf.data(),0,vs,fs);
 Cache c;permit=false;
 auto id=c.resolve_deferred("first",vs,fs,compiler);
 while(!entered.load())std::this_thread::yield();
 assert(id==88&&c.pending(id)&&c.find(id)->vs.empty()&&!c.poll_ready(id));
 assert(c.resolve_deferred("alias",vs,fs,compiler)==id);
 assert(c.lookup("first")==id&&c.find(id)->identity==translate(vs,fs).vs+std::string(1,'\0')+translate(vs,fs).fs);
 permit=true;
 auto* ready=c.ready(id);assert(ready&&valid_binary(ready->vs)&&valid_binary(ready->fs)&&!c.pending(id));
 assert(vert==1&&frag==1);
 auto id2=c.resolve_deferred("fragment",vs,fs+"\n// different",compiler);
 assert(id2==89);c.ready(id2);assert(vert==1&&frag==2);
 auto id3=c.resolve_deferred("vertex",vs+"\n// vertex change",fs,compiler);
 c.ready(id3);assert(id3==90&&vert==2&&frag==2);
 auto id4=c.resolve_deferred("fail",vs,fs+"\n// failure",failure);
 assert(c.pending(id4));for(unsigned i=0;i<2;++i){try{c.ready(id4);assert(false);}catch(const std::runtime_error&){}}
 puts("PASS: asynchronous actual translated source identity, pending ID aliases, exact shader stage reuse, full binary publication only after join, fail-closed compiler error");
 tls_vk_lookahead::Batch<int,2> jobs;std::atomic<bool> go=false;std::atomic<int> in=0;
 auto task=[&](int result){return [&,result]{++in;while(!go.load())std::this_thread::yield();return result;};};
 assert(jobs.start(1,task(101))&&jobs.start(2,task(202)));
 while(in.load()!=2)std::this_thread::yield();
 assert(!jobs.start(1,task(0))&&!jobs.start(3,task(0))&&jobs.take(99)==0);
 go=true;assert(jobs.take(2)==202&&jobs.take(1)==101&&jobs.used==2&&jobs.started==2);
 assert(jobs.start(7,[]{return 707;}));int destroyed=0;jobs.clear([&](int h){destroyed=h;});assert(destroyed==707&&jobs.discarded==1);
 assert(jobs.start(8,[]()->int{throw std::runtime_error("test");}));assert(!jobs.take(8)&&jobs.failed==1);
 puts("PASS: bounded concurrent exact-key pipeline workers, duplicate suppression, out-of-order join, unused cleanup, failure fallback");
}
