#pragma once
#include <cstddef>
// Call only AFTER the matching submission's fence is known signaled, and
// BEFORE resetting that fence for another submission. Handles alone are
// not a durable image identity across fence generations.
namespace tls_vk_wsi_retirement {
template<class Fences,class Fence>
size_t forget_completed(Fences& images,Fence completed) noexcept {
    if(!completed)return 0;
    size_t count=0;
    for(auto& owner:images)if(owner==completed){owner={};++count;}
    return count;
}
}
