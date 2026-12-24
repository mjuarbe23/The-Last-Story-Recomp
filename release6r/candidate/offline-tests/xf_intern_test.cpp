#include "tls_vk_xf_intern.hpp"
#include <array>
#include <cassert>
#include <cstdio>
using State=std::array<uint32_t,0x1058>;
int main(){
 State a{},b{};uint64_t sig=0;
 uint32_t data[]={1,2,3,4};assert(tls_vk_xf_intern::write(a.data(),13,4,reinterpret_cast<const uint8_t*>(data),sig));
 uint64_t manual=0;for(size_t i=0;i<a.size();++i)manual^=tls_vk_xf_intern::contribution(i,a[i]);assert(sig==manual);
 assert(!tls_vk_xf_intern::write(a.data(),13,4,reinterpret_cast<const uint8_t*>(data),sig));
 auto frozen=std::make_shared<const State>(a);tls_vk_xf_intern::Batch<State> cache;cache.remember(sig,frozen);
 assert(cache.find(sig,a)==frozen);
 b=a;b[12]=17;assert(!cache.find(sig,b));auto other=std::make_shared<const State>(b);cache.remember(sig,other);assert(cache.find(sig,b)==other&&cache.find(sig,a)==frozen);
 uint32_t zeros[4]{};assert(tls_vk_xf_intern::write(a.data(),13,4,reinterpret_cast<const uint8_t*>(zeros),sig));assert(sig==0&&(*frozen)[13]==1);
 cache.clear();assert(!cache.find(manual,*frozen));puts("PASS: exact XF intern collision safety, immutable snapshot, incremental signature and reset");
}
