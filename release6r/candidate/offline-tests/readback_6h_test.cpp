#include "tls_vk_readback_6h.hpp"
#include <cassert>
#include <cstdio>
#include <random>
using namespace tls_vk_readback_6h;
int main(){
 std::mt19937 rng(0x6a);
 for(unsigned i=0;i<20000;++i){
  const uint32_t w=rng()%97,h=rng()%79,scale=1+rng()%6,ow=1+rng()%45,oh=1+rng()%37;
  std::vector<uint8_t> src(size_t(w)*h*4),ref(size_t(ow)*oh*4,0),actual;for(auto& c:src)c=rng();
  for(uint32_t y=0;y<oh&&y*scale<h;++y)for(uint32_t x=0;x<ow&&x*scale<w;++x)std::memcpy(ref.data()+(size_t(y)*ow+x)*4,src.data()+(size_t(y)*scale*w+size_t(x)*scale)*4,4);
  sample_rgba(src.data(),w,h,scale,ow,oh,actual);assert(actual==ref);
 }
 Cache c;std::vector<uint8_t> a(32*32*4,17),b(32*32*4,87),out;
 Key k{1234,7,32,32};assert(!c.get(k,out));c.put(k,a);assert(c.get(k,out)&&out==a);
 assert(!c.get({1234,8,32,32},out)&&!c.get({1234,7,16,32},out));
 c.put({4321,7,32,32},b);c.invalidate(1234);assert(!c.get(k,out)&&c.get({4321,7,32,32},out)&&out==b);
 c.put(k,b);assert(c.get(k,out)&&out==b);c.invalidate(1234);assert(!c.get(k,out));
 for(uint32_t i=0;i<32;++i)c.put({i,1,32,32},a);
 for(uint32_t i=0;i<24;++i)assert(!c.get({i,1,32,32},out));
 for(uint32_t i=24;i<32;++i)assert(c.get({i,1,32,32},out)&&out==a);
 c.put({3000,1,640,529},a);assert(!c.get({3000,1,640,529},out));
 puts("PASS: 20,000 randomized legacy/direct sample equivalence cases; exact revision, extent, invalidation, same-serial replacement, bounded eviction");
}
