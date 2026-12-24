#include "tls_vk_depth_coverage.hpp"
#include "tls_vk_pipeline_lookahead.hpp"
#include "tls_vk_frame_intervals.hpp"
#include <cassert>
#include <random>
#include <atomic>
#include <cstdio>
using namespace tls_vk_depth_coverage;
int main(){
 Coverage c; Box all{0,0,32,32};c.remember(all);c.write({0,0,8,32});auto m=c.missing(all);assert(m.x==0&&m.r==8&&m.area()==256);c.remember(m);assert(c.missing(all).empty());
 std::mt19937 rng(42);bool valid[32][32]{};c.clear();uint64_t saved=0;
 for(int n=0;n<100000;++n){int x=rng()%32,y=rng()%32;Box r{x,y,x+1+int(rng()%(32-x)),y+1+int(rng()%(32-y))};
 if(rng()%2){c.write(r);for(int j=r.y;j<r.b;++j)for(int i=r.x;i<r.r;++i)valid[j][i]=false;}
 else{auto q=c.missing(r);for(int j=r.y;j<r.b;++j)for(int i=r.x;i<r.r;++i)if(!valid[j][i])assert(i>=q.x&&i<q.r&&j>=q.y&&j<q.b);assert(q.empty()||contains(r,q));saved+=r.area()-q.area();if(!q.empty()){c.remember(q);for(int j=q.y;j<q.b;++j)for(int i=q.x;i<q.r;++i)valid[j][i]=true;}}
 for(size_t k=0;k<c.count;++k)for(int j=c.valid[k].y;j<c.valid[k].b;++j)for(int i=c.valid[k].x;i<c.valid[k].r;++i)assert(valid[j][i]);}
 printf("PASS 100000 randomized exact depth coverage operations; saved pixels=%llu\n",(unsigned long long)saved);
 tls_vk_lookahead::Pending<int> p;assert(p.start(1,[]{return 17;}));assert(p.take(2)==0);assert(p.take(1)==17);assert(p.start(2,[]()->int{throw std::runtime_error("test");}));assert(!p.take(2));assert(p.failed==1);int released=0;assert(p.start(3,[]{return 23;}));p.clear([&](int h){released=h;});assert(released==23&&p.used==1&&p.discarded==1);
 for(int i=0;i<1000;++i){assert(p.start(i, [i]{return i+1;}));assert(p.take(i)==i+1);}
 puts("PASS exact-key lookahead, failure fallback, unused handle retirement, 1000 repeated worker jobs");
 tls_vk_frame_intervals::Stats f;for(auto us:{16667,16668,33334,33335,250000,250001})f.add(us);assert(f.samples==6&&f.bins[0]==1&&f.bins[1]==1&&f.bins[2]==1&&f.bins[3]==1&&f.bins[7]==1&&f.bins[8]==1&&f.max==250001);puts("PASS frame interval bins");
 struct PS{uint32_t x,y;};struct Draw{PS ps;};std::vector<Draw> d{{{1,2}},{{1,2}},{{3,4}},{{1,2}}};std::vector<uint32_t>a,b;std::array<uint8_t,128> u{},v{};tls_vk_prepare::PsBank<PS> banks[2];
 auto old=tls_vk_prepare::ps(d,a,u.data(),16,true);auto now=tls_vk_prepare::ps_mirrored(d,b,v.data(),16,banks[0]);assert(old==now&&a==b&&u==v&&banks[0].written==24);tls_vk_prepare::ps_mirrored(d,b,v.data(),16,banks[0]);assert(banks[0].skipped==24&&banks[0].written==24);d[2].ps.x=99;tls_vk_prepare::ps(d,a,u.data(),16,true);tls_vk_prepare::ps_mirrored(d,b,v.data(),16,banks[0]);assert(u==v&&a==b&&banks[0].written==32);std::array<uint8_t,128> v2{};tls_vk_prepare::ps_mirrored(d,b,v2.data(),16,banks[1]);assert(u==v2&&banks[1].written==24);puts("PASS pixel uniform exact-byte reuse and independent banks");
}
