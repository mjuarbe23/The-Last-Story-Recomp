#pragma once
#include <cstdint>
namespace tls_vk_draw_run {
// The encoder flushes before any pipeline/descriptor/dynamic state change,
// utility pass, framebuffer operation or command-buffer end. Triangle lists
// alone are coalesced; geometry expansion and diagnostic queries stay separate.
class Run {
    uint32_t first_=0,count_=0;
public:
    template<class Emit> void flush(Emit emit){if(count_){emit(first_,count_);count_=0;}}
    template<class Emit> bool append(uint32_t first,uint32_t count,Emit emit){
        if(count_&&uint64_t(first_)+count_==first){count_+=count;return true;}
        flush(emit);first_=first;count_=count;return false;
    }
};
}
