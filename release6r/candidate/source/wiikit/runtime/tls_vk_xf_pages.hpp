#pragma once
#include <array>
#include <bitset>
#include <cstdint>
#include <cstring>
#include <memory>
#include <unordered_map>
#include <algorithm>
namespace tls_vk_xf_pages {
constexpr size_t WORDS=0x1058, PAGE=64, COUNT=(WORDS+PAGE-1)/PAGE;
using Block=std::array<uint32_t,PAGE>;
struct Snapshot {
 std::array<std::shared_ptr<const Block>,COUNT> pages;
 static constexpr size_t words(size_t i){return std::min(PAGE,WORDS-i*PAGE);}
 const uint32_t* camera_regs() const noexcept{return pages[0x1000/PAGE]->data();}
 size_t copy_delta(void* dst,const Snapshot* previous=nullptr,bool compare_equal=false) const noexcept {
   size_t bytes=0;for(size_t i=0;i<COUNT;++i)if(!previous||pages[i]!=previous->pages[i]){
     const size_t n=words(i)*4;
     // Different page objects can carry identical values after A->B->A.
     // Compare immutable host snapshots, never mapped GPU memory.
     if(compare_equal&&previous&&!std::memcmp(pages[i]->data(),previous->pages[i]->data(),n))continue;
     std::memcpy(static_cast<uint8_t*>(dst)+i*PAGE*4,pages[i]->data(),n);bytes+=n;
   }return bytes;
 }
 void copy(void* dst) const noexcept {copy_delta(dst);}
 bool matches(const uint32_t* raw) const noexcept {for(size_t i=0;i<COUNT;++i)if(std::memcmp(pages[i]->data(),raw+i*PAGE,words(i)*4))return false;return true;}
};
class Tracker {
 std::bitset<COUNT> dirty;
 std::shared_ptr<const Snapshot> last;
 std::unordered_multimap<uint64_t,std::shared_ptr<const Snapshot>> batch;
public:
 uint64_t page_copies=0, copied_bytes=0;
 Tracker(){dirty.set();}
 void reset(){last.reset();batch.clear();dirty.set();page_copies=copied_bytes=0;}
 void reset_batch(){batch.clear();}
 void mark(size_t addr,size_t count){if(!count)return;for(size_t i=addr/PAGE;i<=(addr+count-1)/PAGE;++i)dirty.set(i);}
 std::shared_ptr<const Snapshot> find(uint64_t sig,const uint32_t* raw)const{auto range=batch.equal_range(sig);for(auto i=range.first;i!=range.second;++i)if(i->second->matches(raw))return i->second;return {};}
 // Keep the immediately preceding immutable image across batches. Only pages
 // touched by changed GX writes are compared/copied. Interning is collision-safe.
 std::shared_ptr<const Snapshot> capture(uint64_t sig,const uint32_t* raw){
   if(auto found=find(sig,raw)){last=found;dirty.reset();return found;}
   auto next=std::make_shared<Snapshot>();if(last)next->pages=last->pages;
   for(size_t i=0;i<COUNT;++i)if(!last||dirty.test(i)){
     size_t n=Snapshot::words(i)*4;
     if(last&&!std::memcmp(last->pages[i]->data(),raw+i*PAGE,n))continue;
     auto block=std::make_shared<Block>();std::memcpy(block->data(),raw+i*PAGE,n);next->pages[i]=block;++page_copies;copied_bytes+=n;
   }
   last=next;dirty.reset();batch.emplace(sig,next);return next;
 }
};
}
