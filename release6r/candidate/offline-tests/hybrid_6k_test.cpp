#include "tls_vk_hybrid_6k.hpp"
#include "tls_vk_runtime_shaders.hpp"
#include "tls_vk_pipeline_lookahead.hpp"
#include <cassert>
#include <atomic>
#include <random>
#include <cstdio>
void gx_shader_gen(const uint32_t*,const uint32_t*,uint8_t,std::string&,std::string&);
using namespace tls_vk_runtime_shaders;
std::atomic<unsigned> calls{0};
std::atomic<bool> permit{true},started{false};
std::vector<uint32_t> compiler(const std::string& s,const char*,uint16_t){assert(!s.empty());started=true;while(!permit)std::this_thread::yield();++calls;return {0x07230203,0x10000,0,1,0,0x10000};}
int main(){
 std::array<uint32_t,256> bp{};std::array<uint32_t,0x1058> xf{};
 assert(tls_vk_hybrid::eligible(bp.data(),xf.data()));
 bp[0]=9;assert(!tls_vk_hybrid::eligible(bp.data(),xf.data()));bp[0]=0;
 xf[0x103f]=1;xf[0x1040]=16;assert(!tls_vk_hybrid::eligible(bp.data(),xf.data()));xf[0x1040]=0;xf[0x103f]=0;
 std::string vs,fs;gx_shader_gen(bp.data(),xf.data(),0,vs,fs);
 std::mt19937 rng(67);
 for(unsigned i=0;i<10000;++i){
   for(auto& v:bp)v=rng()&0xffffff;
   auto c=tls_vk_hybrid::capture(bp.data(),i&1,i%3);
   auto& w=c.words;assert(w[0]==bp[0]&&w[1]==bp[0x27]&&w[2]==bp[0xf3]&&w[3]==bp[0x42]&&w[4]==bp[0xf1]&&w[5]==bp[0xe8]&&w[6]==(i&1)&&w[7]==i%3);
   for(unsigned j=0;j<16;++j)assert(w[8+j]==bp[0x10+j]);
   for(unsigned j=0;j<8;++j)assert(w[24+j]==bp[0x28+j]&&w[64+j]==bp[0xf6+j]);
   for(unsigned j=0;j<32;++j)assert(w[32+j]==bp[0xc0+j]);
 }
 puts("PASS 10,000 randomized immutable hybrid control captures plus invalid-state gates");
 Cache c;auto first=c.resolve_lazy("first",vs,fs,compiler);
 for(unsigned i=0;i<100;++i){auto id=c.resolve_lazy("key"+std::to_string(i),vs,fs+"//"+std::to_string(i),compiler);assert(c.pending(id)&&!c.requested_pending(id));}
 assert(!calls&&!c.poll_ready(first)&&!c.request_background(first,8));
 assert(c.resolve_lazy("alias",vs,fs,compiler)==first);
 c.ready(first);assert(calls==2);
 c.ready(first+1);assert(calls==3);
 puts("PASS lazy metadata-only capture (101 pairs), 8-thread speculation disabled, exact stage dedup and synchronous first use");
 permit=false;started=false;
 auto id=c.resolve_lazy("new",vs+"// different",fs+"// different",compiler);
 assert(c.request_background(id,16));while(!started)std::this_thread::yield();
 assert(c.requested_pending(id)&&!c.poll_ready(id));
 unsigned queued=0;for(unsigned i=2;i<101;++i){if(c.request_background(first+i,16))++queued;}
 assert(queued<99); // queue saturation must refuse, not block
 permit=true;c.ready(id);assert(c.poll_ready(id));
 puts("PASS saturated speculative queue returns without waiting; exact request publishes both stages");
 tls_vk_lookahead::Batch<int,2> jobs;
 std::atomic<bool> go=false;assert(jobs.start(7,[&]{while(!go)std::this_thread::yield();return 70;}));
 assert(jobs.start(9,[]{return 90;}));
 unsigned count=0;for(unsigned i=0;i<10000&&!count;++i){jobs.collect_ready([&](uint64_t key,int result){assert(key==9&&result==90);++count;});std::this_thread::sleep_for(std::chrono::microseconds(10));}
 assert(count==1&&jobs.matches(7));go=true;assert(jobs.take(7)==70&&!jobs.active());
 puts("PASS independent ready-only promotion with exact keys; blocked worker not joined");
}
