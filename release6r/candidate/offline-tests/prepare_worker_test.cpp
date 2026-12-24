#include "tls_vk_prepare_worker.hpp"
#include "tls_vk_cpu_profile.hpp"
#include <array>
#include <cassert>
#include <cstdio>
#include <memory>
#include <random>
#include <unordered_map>
#include <vector>
using State=std::array<uint32_t,0x1058>;
struct Draw{std::shared_ptr<const State> xf;std::array<uint32_t,112> ps{};};
int main(){
 using namespace tls_vk_prepare;
 assert(budget(0)==0&&budget(4)==1&&budget(8)==2&&budget(16)==3&&budget(64)==3);
 constexpr uint32_t xs=16896,pss=512;
 std::mt19937 rng(617);std::vector<std::shared_ptr<const State>> states;
 for(unsigned i=0;i<70;++i){auto p=std::make_shared<State>();for(auto& v:*p)v=rng();states.push_back(p);}
 std::vector<Draw> d(700);for(size_t i=0;i<d.size();++i){if(i%9)d[i].xf=states[rng()%states.size()];if(i%4==0&&i)d[i].ps=d[i-1].ps;else for(auto& v:d[i].ps)v=rng();}
 std::vector<uint8_t> expectx(xs*70,0xa5),expectp(pss*d.size(),0xa5),x=expectx,p=expectp;
 std::vector<uint32_t> ex(d.size(),UINT32_MAX),ep(d.size(),UINT32_MAX),ox,op;
 std::unordered_map<const State*,uint32_t> ref,m;
 uint32_t pc=0;uint64_t reused=0;
 // Original serial loop, independent reference.
 for(size_t i=0;i<d.size();++i){if(i&&!memcmp(&d[i-1].ps,&d[i].ps,sizeof(d[i].ps))){ep[i]=ep[i-1];++reused;}else{ep[i]=pc++*pss;memcpy(expectp.data()+ep[i],&d[i].ps,sizeof(d[i].ps));}
 if(d[i].xf){auto it=ref.find(d[i].xf.get());if(it==ref.end()){auto off=uint32_t(ref.size())*xs;memcpy(expectx.data()+off,d[i].xf->data(),sizeof(State));it=ref.emplace(d[i].xf.get(),off).first;}ex[i]=it->second;}}
 Worker a,b;std::vector<uint32_t> indices(262144),copy(indices.size());for(auto& i:indices)i=rng();
 for(int i=0;i<30;++i){std::fill(x.begin(),x.end(),0xa5);std::fill(p.begin(),p.end(),0xa5);
 assert(a.start([&]{assert(xf(d,m,ox,x.data(),xs,70)==ref.size());}));assert(b.start([&]{memcpy(copy.data(),indices.data(),indices.size()*4);}));
 assert(ps(d,op,p.data(),pss,true)==reused);a.finish();b.finish();assert(x==expectx&&p==expectp&&ox==ex&&op==ep&&m==ref&&copy==indices);}
 assert(a.start([&]{xf(d,m,ox,x.data(),xs,1);}));try{a.finish();assert(false);}catch(const std::runtime_error&){}
 assert(a.start([&]{xf(d,m,ox,x.data(),xs,70);}));a.finish();assert(ox==ex);
 std::vector<Draw> empty;assert(xf(empty,m,ox,x.data(),xs,70)==0&&ox.empty());assert(ps(empty,op,p.data(),pss,false)==0&&op.empty());
 tls_vk_cpu_profile::Profile prof;prof.enabled=true;{tls_vk_cpu_profile::Scope sc(prof,tls_vk_cpu_profile::Events);assert(prof.phase==tls_vk_cpu_profile::Events);prof.submit(true,false,prof.phase,7,1000);}
 assert(prof.phase==tls_vk_cpu_profile::Other&&prof.stages[tls_vk_cpu_profile::Events].calls==1&&prof.blocked_us[tls_vk_cpu_profile::Events]==1000&&prof.max_wait_us==1007&&prof.timeouts==1);
 puts("PASS: 30 repeated parallel byte/offset comparisons, task failure/recovery, empty draws, worker budgets, queue accounting");
}
