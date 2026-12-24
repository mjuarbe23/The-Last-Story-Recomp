#include "tls_vk_texture_pool_6l.hpp"
#include <cassert>
#include <random>
#include <map>
#include <cstdio>
using namespace tls_vk_texture_pool_6l;
int main(){
 std::mt19937_64 rng(6001);
 for(unsigned trial=0;trial<200;++trial){
  Ranges page(4*MiB);std::map<Size,Size> active;Size total=0;
  for(unsigned j=0;j<2000;++j){
   if(!active.empty()&&rng()%3==0){
    auto i=active.begin();std::advance(i,rng()%active.size());
    auto [off,n]=*i;assert(page.release(off,n));assert(!page.release(off,n));total-=n;active.erase(i);
   }else{
    Size n=1+rng()%65536,align=1ull<<(rng()%17);Size off=page.allocate(n,align);
    if(off!=none){
     assert(off%align==0&&off+n<=4*MiB);
     auto it=active.lower_bound(off);
     assert(it==active.end()||off+n<=it->first);
     assert(it==active.begin()||std::prev(it)->first+std::prev(it)->second<=off);
     assert(active.emplace(off,n).second);total+=n;
    }
   }
   assert(page.used()==total);
  }
  for(auto [off,n]:active)assert(page.release(off,n));
  assert(page.empty()&&!page.used());assert(page.allocate(4*MiB,65536)==0);
  assert(page.release(0,4*MiB));assert(page.allocate(1,3)==none);
 }
 Ranges tiny(1*MiB);std::array<Size,1024> off{};
 for(auto& v:off){v=tiny.allocate(1,256);assert(v!=none);}
 assert(tiny.allocate(1,1)==none);
 for(auto v:off)assert(tiny.release(v,1));
 assert(tiny.allocate(MiB,4096)==0);
 unsigned n=0;for(auto shape:observed_burst)n+=shape.count;assert(n==64);
 puts("PASS 400,000 randomized page allocation/release operations, alignment, no overlapping intervals, coalescence, max-live metadata cap, double-release rejection, 64 exact shapes");
}
