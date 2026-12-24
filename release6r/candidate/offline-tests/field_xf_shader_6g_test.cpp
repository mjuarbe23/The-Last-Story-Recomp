#include "tls_vk_vi_field.hpp"
#include "tls_vk_xf_pages.hpp"
#include "tls_vk_runtime_shaders.hpp"
#include <array>
#include <atomic>
#include <cassert>
#include <cstdio>
#include <random>
#include <thread>
void gx_shader_gen(const uint32_t*,const uint32_t*,uint8_t,std::string&,std::string&);
using namespace tls_vk_vi_field;
using namespace tls_vk_xf_pages;
using namespace tls_vk_runtime_shaders;
static unsigned vert_calls=0,frag_calls=0;
static std::vector<uint32_t> compile(const std::string& s,const char* stage,uint16_t){
 assert(!s.empty());if(std::string(stage)=="vert")++vert_calls;else ++frag_calls;
 return {0x07230203,0x10000,0,1,0,0x10000}; // structural mock, not GPU code
}
static std::vector<uint32_t> fail(const std::string&,const char*,uint16_t){throw std::runtime_error("mock failure");}
int main(){
 assert(active_offset(429,6,24,240,525,13500000).count()==1334666);
 assert(active_offset(432,5,35,288,625,13500000).count()==0); // impossible field, fallback
 assert(active_offset(432,5,30,288,625,13500000).count()==1440000);
 assert(active_offset(429,6,24,0,525,13500000).count()==0);
 assert(active_offset(0,6,24,240,525,13500000).count()==0);
 Mailbox m;auto r=m.publish(0x1000,480,5);assert(r.sequence==1&&!ready(r,0,false,5));
 assert(ready(r,0,false,6)&&ready(r,0,true,0)&&!ready(r,1,true,0));
 auto n=m.publish(0x2000,448,8);assert(n.sequence==2&&n.address==0x2000&&n.lines==448&&n.cutoff==8);
 assert(r.address==0x1000&&r.cutoff==5); // earlier snapshot cannot mutate
 Mailbox mailbox;std::atomic<bool> done=false;std::thread writer([&]{for(uint32_t i=1;i<=100000;++i)mailbox.publish(i*32,i%480,uint64_t(i)*3);done=true;});
 uint32_t last=0;while(!done){const auto v=mailbox.read();if(v.sequence){assert(v.sequence>=last&&v.address==v.sequence*32&&v.lines==v.sequence%480&&v.cutoff==uint64_t(v.sequence)*3);last=v.sequence;}}writer.join();assert(mailbox.read().sequence==100000);
 puts("PASS: register-derived VI phase, invalid-mode fallback, pre/post FIFO cutoff, immutable requests and 100000 concurrent publications");
 Tracker t;std::array<uint32_t,WORDS> raw{},gpu{},legacy{};auto a=t.capture(1,raw.data());raw[4]=99;t.mark(4,1);auto b=t.capture(2,raw.data());t.reset_batch();raw[4]=0;t.mark(4,1);auto c=t.capture(3,raw.data());assert(a->pages[0]!=c->pages[0]);a->copy(gpu.data());a->copy(legacy.data());assert(c->copy_delta(gpu.data(),a.get(),true)==0);assert(c->copy_delta(legacy.data(),a.get())==256);assert(gpu==legacy&&gpu==raw);
 std::mt19937 rng(42);auto prev=c;uint64_t oldbytes=0,newbytes=0;
 for(unsigned i=0;i<20000;++i){t.reset_batch();auto k=rng()%WORDS;raw[k]=(i%3)?rng()%4:0;t.mark(k,1);auto next=t.capture(i+4,raw.data());oldbytes+=next->copy_delta(legacy.data(),prev.get());newbytes+=next->copy_delta(gpu.data(),prev.get(),true);assert(gpu==raw&&legacy==raw);prev=next;}
 assert(newbytes<=oldbytes);printf("PASS: 20000 XF snapshot equivalence checks and equal-content distinct page reuse (%llu <= %llu bytes)\n",(unsigned long long)newbytes,(unsigned long long)oldbytes);
 std::array<uint32_t,256> bp{};std::array<uint32_t,WORDS> xf{};std::string vs,fs;gx_shader_gen(bp.data(),xf.data(),0,vs,fs);
 Cache cache;auto first=cache.resolve("a",vs,fs,compile);assert(first==88&&vert_calls==1&&frag_calls==1);
 assert(cache.resolve("alias",vs,fs,compile)==first&&vert_calls==1&&frag_calls==1);
 auto fs2=fs+"\n// distinct fragment source\n";auto second=cache.resolve("b",vs,fs2,compile);assert(second==89&&vert_calls==1&&frag_calls==2&&cache.stage_hits()==1);
 auto vs2=vs+"\n// distinct vertex source\n";auto third=cache.resolve("c",vs2,fs2,compile);assert(third==90&&vert_calls==2&&frag_calls==2&&cache.stage_hits()==2);
 try{cache.resolve("bad",vs2,fs2+"\n// failed",fail);assert(false);}catch(const std::runtime_error&){}assert(cache.size()==3&&cache.lookup("bad")==UINT16_MAX);
 assert(cache.resolve("retry",vs2,fs2+"\n// failed",compile)==91&&vert_calls==2&&frag_calls==3);
 assert(cache.find(second)->identity==translate(vs,fs2).vs+std::string(1,'\0')+translate(vs,fs2).fs);
 puts("PASS: actual GX-generated source translation; exact vertex/fragment stage reuse, source identity, alias, failure and retry (mock SPIR-V compiler)");
}
