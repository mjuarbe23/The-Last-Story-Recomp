#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <algorithm>
// Exact conservative rectangle coverage. Discarding fragments loses cache
// hits, never correctness. No inferred bounding-box coverage across holes.
namespace tls_vk_depth_coverage {
struct Box {int32_t x=0,y=0,r=0,b=0; bool empty()const{return x>=r||y>=b;} uint64_t area()const{return empty()?0:uint64_t(r-x)*uint64_t(b-y);}};
inline Box intersect(Box a,Box b){return {std::max(a.x,b.x),std::max(a.y,b.y),std::min(a.r,b.r),std::min(a.b,b.b)};}
inline bool contains(Box a,Box b){return a.x<=b.x&&a.y<=b.y&&a.r>=b.r&&a.b>=b.b;}
template<class F> void subtract(Box a,Box b,F emit){auto i=intersect(a,b);if(i.empty()){if(!a.empty())emit(a);return;} for(auto p:{Box{a.x,a.y,a.r,i.y},Box{a.x,i.b,a.r,a.b},Box{a.x,i.y,i.x,i.b},Box{i.r,i.y,a.r,i.b}})if(!p.empty())emit(p);}
struct Coverage {
 static constexpr size_t limit=32;std::array<Box,limit> valid{};size_t count=0;
 void clear(){count=0;}
 void write(Box b){if(b.empty()||!count)return;bool hit=false;for(size_t i=0;i<count;++i){if(!intersect(valid[i],b).empty()){hit=true;break;}}if(!hit)return;std::array<Box,limit> next{};size_t n=0;for(size_t i=0;i<count;++i)subtract(valid[i],b,[&](Box p){if(n<limit)next[n++]=p;});valid=next;count=n;}
 void remember(Box b){if(b.empty())return;for(size_t i=0;i<count;){if(contains(valid[i],b))return;if(contains(b,valid[i]))valid[i]=valid[--count];else ++i;}if(count==limit)valid[0]=valid[--count];valid[count++]=b;}
 // Return exact missing rectangle if just one, empty if fully covered. If
 // fragmentation exceeds bounded workspace or more than one hole, resolve
 // the original request. Never approximate a hole by a smaller region.
 Box missing(Box b)const{if(b.empty())return b;for(size_t i=0;i<count;++i)if(contains(valid[i],b))return {};std::array<Box,limit> a{},next{};a[0]=b;size_t n=1;for(size_t i=0;i<count&&n;++i){size_t m=0;bool overflow=false;for(size_t j=0;j<n;++j)subtract(a[j],valid[i],[&](Box p){if(m<limit)next[m++]=p;else overflow=true;});if(overflow)return b;a=next;n=m;}return n==0?Box{}:n==1?a[0]:b;}
};
}
