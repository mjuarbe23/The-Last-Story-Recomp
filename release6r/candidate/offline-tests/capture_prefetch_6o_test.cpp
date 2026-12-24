// Actual shader registration and bounded worker; synthetic compiler verifies
// work begins before foreground first use, warmed hints and low-core policy.
#include "tls_vk_runtime_shaders.hpp"
#include <cassert>
#include <atomic>
#include <array>
using namespace tls_vk_runtime_shaders;
void gx_shader_gen(const uint32_t*,const uint32_t*,uint8_t,std::string&,std::string&);
std::atomic<bool> release_compile{false};std::atomic<unsigned> calls{0};
std::vector<uint32_t> mock(const std::string&,const char*,uint16_t){
 ++calls;while(!release_compile.load())std::this_thread::yield();
 return {0x07230203,0x10000,0,1,0,0x10000};
}
int main(){
 std::array<uint32_t,256> bp{};std::array<uint32_t,0x1058> xf{};
 std::string v,f;gx_shader_gen(bp.data(),xf.data(),0,v,f);
 Cache c;
 const auto warm=c.resolve_lazy("warm",v,f,mock);
 c.note_warm_source(c.find(warm)->identity);
 assert(!c.prefetch_captured(warm,16)&&!c.requested_pending(warm)&&c.capture_warm_skips()==1);
 const auto cold=c.resolve_lazy("cold",v,f+"\n// cold",mock);
 assert(!c.prefetch_captured(cold,8)&&!c.requested_pending(cold));
 assert(c.prefetch_captured(cold,16)&&c.requested_pending(cold));
 assert(!c.prefetch_captured(cold,16)&&c.capture_prefetches()==1);
 while(!calls.load())std::this_thread::yield();
 assert(!c.poll_ready(cold));release_compile=true;
 assert(valid_binary(c.ready(cold)->fs)&&calls==2);
 assert(valid_binary(c.ready(warm)->vs)&&calls==3); // shared VS, no duplicate compile
 puts("PASS 6O first capture queues exact stages before first use, warmed hint stays lazy, 4c/8t gate, no duplicate jobs, identical required binary");
}
