#include "tls_vk_xf_pages.hpp"
#include "tls_vk_xf_intern.hpp"
#include <cassert>
#include <random>
#include <vector>
#include <cstdio>
using namespace tls_vk_xf_pages;
int main(){
 Tracker t;std::array<uint32_t,WORDS> raw{},gpu{},reconstructed{};uint64_t sig=0;
 std::mt19937 rng(0x6b);std::shared_ptr<const Snapshot> last;
 std::vector<std::pair<std::shared_ptr<const Snapshot>,decltype(raw)>> old;
 uint64_t logical=0,written=0;
 for(unsigned i=0;i<10000;++i){
   if(i%128==0){t.reset_batch();old.clear();}
   size_t addr=rng()%WORDS,n=std::min<size_t>(1+rng()%20,WORDS-addr);std::array<uint32_t,20> data{};
   for(size_t j=0;j<n;++j)data[j]=(i%3)?rng():raw[addr+j];
   if(tls_vk_xf_intern::write(raw.data(),addr,n,reinterpret_cast<const uint8_t*>(data.data()),sig))t.mark(addr,n);
   // Force a fingerprint collision on some iterations: identity must still be exact.
   auto snap=t.capture(i%5?sig:0,raw.data());
   snap->copy(reconstructed.data());assert(raw==reconstructed);
   written+=snap->copy_delta(gpu.data(),last.get());assert(gpu==raw);logical+=sizeof(raw);
   assert(std::memcmp(snap->camera_regs(),raw.data()+0x1000,64*4)==0);
   if(i%8==0)old.emplace_back(snap,raw);
   if(i%11==0)for(const auto& saved:old){saved.first->copy(reconstructed.data());assert(reconstructed==saved.second);}
   last=snap;
 }
 assert(t.copied_bytes<logical/5&&written<logical/5);
 printf("PASS: 10000 dirty-range snapshots and delta uploads, forced hash collisions, immutable history and exact camera words; full logical=%llu capture=%llu upload=%llu bytes\n",(unsigned long long)logical,(unsigned long long)t.copied_bytes,(unsigned long long)written);
}
