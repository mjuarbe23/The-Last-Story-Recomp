#pragma once
// A bounded, owner-thread range allocator for OPTIMAL-TILING RGBA8 sampled
// images only. No buffers/linear images share these pages (no granularity
// aliasing). A range can be returned only after destroying its retired image.
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstddef>
#include <limits>
#include <stdexcept>
#include <vector>

namespace tls_vk_texture_pool_6l {
using Size=uint64_t;
inline constexpr Size none=UINT64_MAX;
inline constexpr Size MiB=1024ull*1024ull;
struct Range {Size offset,size;};
class Ranges {
    static constexpr size_t max_live=1024;
    std::vector<Range> free_;
    Size capacity_=0,used_=0;
    size_t live_=0;
public:
    Ranges()=default;
    explicit Ranges(Size capacity):capacity_(capacity){
        if(!capacity)throw std::invalid_argument("zero texture page");
        free_.reserve(max_live+1); free_.push_back({0,capacity});
    }
    Ranges(Ranges&&)=default;Ranges& operator=(Ranges&&)=default;
    Ranges(const Ranges&)=delete;Ranges& operator=(const Ranges&)=delete;
    Size capacity()const noexcept{return capacity_;}
    Size used()const noexcept{return used_;}
    bool empty()const noexcept{return live_==0;}
    Size allocate(Size size,Size alignment) noexcept {
        if(!size||!alignment||(alignment&(alignment-1))||live_>=max_live||size>capacity_-used_)return none;
        for(size_t i=0;i<free_.size();++i){
            const auto f=free_[i];
            if(f.offset>none-(alignment-1))continue;
            const Size pos=(f.offset+alignment-1)&~(alignment-1);
            if(pos<f.offset||pos-f.offset>f.size||size>f.size-(pos-f.offset))continue;
            const Size before=pos-f.offset,after=f.size-before-size;
            if(before&&after){free_[i].size=before;free_.insert(free_.begin()+i+1,{pos+size,after});}
            else if(before)free_[i].size=before;
            else if(after)free_[i]={pos+size,after};
            else free_.erase(free_.begin()+i);
            ++live_;used_+=size;return pos;
        }
        return none;
    }
    // Valid releases cannot allocate host memory: allocation is limited to
    // 1024 concurrent ranges and the vector reserved max_live+1 intervals.
    bool release(Size offset,Size size) noexcept {
        if(!live_||!size||offset>capacity_||size>capacity_-offset||size>used_)return false;
        auto it=std::lower_bound(free_.begin(),free_.end(),offset,[](Range r,Size p){return r.offset<p;});
        const auto prev=it==free_.begin()?free_.end():it-1;
        if((prev!=free_.end()&&prev->offset+prev->size>offset)||(it!=free_.end()&&offset+size>it->offset))return false;
        const bool left=prev!=free_.end()&&prev->offset+prev->size==offset;
        const bool right=it!=free_.end()&&offset+size==it->offset;
        if(left){prev->size+=size;if(right){prev->size+=it->size;free_.erase(it);}}
        else if(right){it->offset=offset;it->size+=size;}
        else free_.insert(it,{offset,size});
        --live_;used_-=size;return true;
    }
};
struct Shape {uint32_t w,h,levels,count;};
constexpr std::array<Shape,13> observed_burst{{
    {256,256,3,26},{128,128,1,11},{512,512,3,8},{128,256,3,5},
    {256,128,3,4},{128,128,3,3},{128,64,1,1},{64,32,1,1},
    {16,16,1,1},{1024,1024,1,1},{256,1,1,1},{512,256,3,1},{512,512,1,1}
}};
// Exact descriptor shape, not guessed by address or texel byte count.
inline bool matches(uint32_t w,uint32_t h,uint32_t m,const Shape& s) noexcept {
    return w==s.w&&h==s.h&&m==s.levels;
}
}
