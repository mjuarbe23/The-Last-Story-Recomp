#include "tls_graphics_efb_geometry.hpp"
#include <cassert>
#include <cstdio>
int main(){
 using namespace tls_graphics;
 size_t n=0;
 for(int s=1;s<=6;++s){
  EfbGeometry g(s);assert(g.width()==640*s&&g.height()==528*s);
  for(int y=0;y<528;++y)for(int x=0;x<640;++x){
   auto r=g.scaled({x,y,1,1});assert(g.contains({x,y,1,1}));
   assert(r.x==x*s&&r.y==y*s&&r.w==s&&r.h==s);
   assert(g.guest_sample(x,y,g.width())==size_t(y)*s*640*s+size_t(x)*s);
   assert(g.guest_sample(x,y,g.width())<size_t(g.width())*g.height());++n;
  }
  for(int i=1;i<=640;++i){assert(g.copy_extent(i,true)==((i+1)/2)*s);assert(g.copy_extent(i,false)==i*s);}
  assert(!g.contains({0,0,641,528})&&!g.contains({640,0,1,1})&&!g.contains({0,528,1,1})&&!g.contains({-1,0,1,1})&&!g.contains({0,0,0,1}));
  auto cfg=g.config();assert(cfg.color.width==g.width()&&cfg.depth.height==g.height());
 }
 for(int s:{-1,0,7,100}){bool rejected=false;try{EfbGeometry g(s);}catch(const std::invalid_argument&){rejected=true;}assert(rejected);}
 std::printf("PASS %zu native-to-physical pixel/sample checks across scales 1..6\n",n);
}
