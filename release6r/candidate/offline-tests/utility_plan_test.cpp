#include "tls_graphics_utility_plan.hpp"
#include <cassert>
#include <cstdio>
using namespace tls_graphics::utility;
int main(){
 unsigned count=0;
 for(unsigned w:{1u,2u,639u,1280u,1920u,3840u})for(unsigned h:{1u,2u,479u,720u,1080u,2160u})for(int f=0;f<=4;++f)for(int mask=0;mask<16;++mask){
   Settings s{};s.fxaa=mask&1;s.cas=mask&2;s.staging=mask&4;s.smaa=mask&8;s.fsr=f;
   auto p=make_plan({w,h},s);assert(p.input.w>=1&&p.input.h>=1&&p.input.w<=w&&p.input.h<=h);
   assert(p.count==(s.smaa?3u:s.fxaa?1u:!s.staging?0u:unsigned((f?2:0)+(s.cas?1:0))));
   if(s.smaa){assert(uses_smaa(p));assert(p.input==p.output);assert(p.steps[0].pass==Pass::SMAA_EDGE&&p.steps[1].pass==Pass::SMAA_WEIGHT&&p.steps[2].pass==Pass::SMAA_BLEND);assert((sampled_targets(Pass::SMAA_EDGE,0)==std::array<unsigned,3>{0,0,0}));assert((sampled_targets(Pass::SMAA_WEIGHT,1)==std::array<unsigned,3>{1,4,5}));assert((sampled_targets(Pass::SMAA_BLEND,2)==std::array<unsigned,3>{0,2,0}));}
   else if(s.fxaa)assert(p.steps[0].pass==Pass::FXAA);
   else if(s.staging&&f){assert(p.steps[0].pass==Pass::EASU&&p.steps[1].pass==Pass::RCAS);auto u=parameters(Pass::EASU,p.input,p.output,p);assert(u.bytes==16&&u.words[0]==p.input.w&&u.words[3]==h);}
   for(unsigned i=0;i<p.count;++i)for(auto t:sampled_targets(p.steps[i].pass,i))assert(t!=i+1&&(t<=i||(s.smaa&&(t==4||t==5))));
   if(p.count)assert(p.steps[p.count-1].output==p.output);++count;
 }
 unsigned coords=0;
 for(unsigned h:{1u,2u,479u,480u,720u,1080u,2160u})for(unsigned y=0;y<=h;++y){assert(smaa_y(smaa_y(y,h),h)==int32_t(y));assert(smaa_y(y,h)==int32_t(h-y));++coords;}
 printf("PASS %u utility configurations and %u SMAA boundary coordinates\n",count,coords);
}
