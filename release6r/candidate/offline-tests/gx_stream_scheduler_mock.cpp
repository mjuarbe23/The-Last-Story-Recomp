// Actual FrameScheduler with a deliberately stalled mock graphics queue.
// Build with the release SDK/SDL headers and tls_vk_frame_scheduler.cpp.
#include <filesystem>
#include <vector>
#include <array>
#include <unordered_map>
#include <cassert>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <atomic>
#include "tls_vk_prepare_worker.hpp"
#define private public
#include "tls_vk_frame_scheduler.hpp"
#undef private
using namespace tls_vk_native;
// These are test handles, not actual devices.
Device::~Device() noexcept{} Swapchain::~Swapchain() noexcept{}
template<class T>T h(uintptr_t n){return reinterpret_cast<T>(n);}
static uintptr_t id=100;
static std::unordered_map<VkFence,bool> signaled;
static std::unordered_map<VkCommandBuffer,VkFence> owner;
static std::unordered_map<VkCommandBuffer,VkQueryPool> query;
static std::unordered_map<VkQueryPool,VkFence> query_fence;
static std::vector<VkFence> pending,waited;
static unsigned barriers=0,queries=0,resets=0;static bool fail_submit=false;
static std::atomic<bool> hold_submit{false},entered_submit{false};
static void complete(VkFence f){for(auto it=pending.begin();it!=pending.end();){signaled[*it]=true;auto x=*it;it=pending.erase(it);if(x==f)return;}assert(false);}
static VKAPI_ATTR VkResult VKAPI_CALL make_pool(VkDevice,const VkCommandPoolCreateInfo*,const VkAllocationCallbacks*,VkCommandPool* out){*out=h<VkCommandPool>(++id);return VK_SUCCESS;}
static VKAPI_ATTR VkResult VKAPI_CALL make_cmd(VkDevice,const VkCommandBufferAllocateInfo* a,VkCommandBuffer* out){for(unsigned i=0;i<a->commandBufferCount;++i)out[i]=h<VkCommandBuffer>(++id);return VK_SUCCESS;}
static VKAPI_ATTR VkResult VKAPI_CALL make_fence(VkDevice,const VkFenceCreateInfo* a,const VkAllocationCallbacks*,VkFence* out){*out=h<VkFence>(++id);signaled[*out]=bool(a->flags&VK_FENCE_CREATE_SIGNALED_BIT);return VK_SUCCESS;}
static VKAPI_ATTR VkResult VKAPI_CALL make_sem(VkDevice,const VkSemaphoreCreateInfo*,const VkAllocationCallbacks*,VkSemaphore* out){*out=h<VkSemaphore>(++id);return VK_SUCCESS;}
static VKAPI_ATTR VkResult VKAPI_CALL make_query(VkDevice,const VkQueryPoolCreateInfo* a,const VkAllocationCallbacks*,VkQueryPool* out){assert(a->queryType==VK_QUERY_TYPE_TIMESTAMP&&a->queryCount==2);*out=h<VkQueryPool>(++id);return VK_SUCCESS;}
static VKAPI_ATTR VkResult VKAPI_CALL wait(VkDevice,uint32_t n,const VkFence* f,VkBool32 all,uint64_t){assert(n==1&&all);waited.push_back(*f);if(!signaled[*f])complete(*f);return VK_SUCCESS;}
static VKAPI_ATTR VkResult VKAPI_CALL status(VkDevice,VkFence f){return signaled[f]?VK_SUCCESS:VK_NOT_READY;}
static VKAPI_ATTR VkResult VKAPI_CALL reset_fence(VkDevice,uint32_t n,const VkFence* f){assert(n==1&&signaled[*f]);signaled[*f]=false;return VK_SUCCESS;}
static VKAPI_ATTR VkResult VKAPI_CALL reset_cmd(VkCommandBuffer c,VkCommandBufferResetFlags){assert(!owner.count(c)||signaled[owner[c]]);++resets;return VK_SUCCESS;}
static VKAPI_ATTR VkResult VKAPI_CALL begin_cmd(VkCommandBuffer,const VkCommandBufferBeginInfo*){return VK_SUCCESS;}
static VKAPI_ATTR VkResult VKAPI_CALL end_cmd(VkCommandBuffer){return VK_SUCCESS;}
static VKAPI_ATTR void VKAPI_CALL reset_query(VkCommandBuffer c,VkQueryPool p,uint32_t first,uint32_t count){assert(first==0&&count==2);assert(!query_fence.count(p)||signaled[query_fence[p]]);query[c]=p;}
static VKAPI_ATTR void VKAPI_CALL stamp(VkCommandBuffer c,VkPipelineStageFlagBits stage,VkQueryPool p,uint32_t index){assert(query[c]==p);assert(stage==(index?VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT:VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT));}
static VKAPI_ATTR VkResult VKAPI_CALL read_query(VkDevice,VkQueryPool p,uint32_t start,uint32_t count,size_t size,void* out,VkDeviceSize stride,VkQueryResultFlags flags){assert(signaled[query_fence[p]]&&start==0&&count==2&&size==16&&stride==8&&flags==VK_QUERY_RESULT_64_BIT);auto v=static_cast<uint64_t*>(out);v[0]=0xfffffff0;v[1]=0x10; ++queries;return VK_SUCCESS;}
static VKAPI_ATTR void VKAPI_CALL barrier(VkCommandBuffer,VkPipelineStageFlags src,VkPipelineStageFlags dst,VkDependencyFlags,uint32_t n,const VkMemoryBarrier* m,uint32_t bn,const VkBufferMemoryBarrier*,uint32_t in,const VkImageMemoryBarrier*){assert(src==VK_PIPELINE_STAGE_ALL_COMMANDS_BIT&&dst==src&&n==1&&!bn&&!in);assert(m->srcAccessMask==(VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT)&&m->dstAccessMask==m->srcAccessMask);++barriers;}
static VKAPI_ATTR VkResult VKAPI_CALL submit(VkQueue,uint32_t n,const VkSubmitInfo* s,VkFence f){if(hold_submit.load()){entered_submit.store(true);while(hold_submit.load())std::this_thread::yield();}assert(n==1&&s->commandBufferCount==1&&!signaled[f]);if(fail_submit)return VK_ERROR_DEVICE_LOST;auto c=*s->pCommandBuffers;owner[c]=f;if(query.count(c))query_fence[query[c]]=f;pending.push_back(f);return VK_SUCCESS;}
static uint32_t acquired_image=0;
static VKAPI_ATTR VkResult VKAPI_CALL acquire(VkDevice,VkSwapchainKHR,uint64_t,VkSemaphore,VkFence,uint32_t* out){*out=acquired_image;return VK_SUCCESS;}
static VKAPI_ATTR VkResult VKAPI_CALL present(VkQueue,const VkPresentInfoKHR*){return VK_SUCCESS;}
static VKAPI_ATTR VkResult VKAPI_CALL idle(VkDevice){while(!pending.empty())complete(pending.front());return VK_SUCCESS;}
static VKAPI_ATTR void VKAPI_CALL destroy_pool(VkDevice,VkCommandPool,const VkAllocationCallbacks*){}
static VKAPI_ATTR void VKAPI_CALL destroy_fence(VkDevice,VkFence,const VkAllocationCallbacks*){}
static VKAPI_ATTR void VKAPI_CALL destroy_sem(VkDevice,VkSemaphore,const VkAllocationCallbacks*){}
static VKAPI_ATTR void VKAPI_CALL destroy_query(VkDevice,VkQueryPool,const VkAllocationCallbacks*){}
static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL dispatch(VkDevice,const char* n){
#define M(v,f) if(!strcmp(n,#v))return reinterpret_cast<PFN_vkVoidFunction>(f)
M(vkCreateCommandPool,make_pool);M(vkAllocateCommandBuffers,make_cmd);M(vkCreateFence,make_fence);M(vkCreateSemaphore,make_sem);M(vkCreateQueryPool,make_query);M(vkWaitForFences,wait);M(vkGetFenceStatus,status);M(vkResetFences,reset_fence);M(vkResetCommandBuffer,reset_cmd);M(vkBeginCommandBuffer,begin_cmd);M(vkEndCommandBuffer,end_cmd);M(vkCmdResetQueryPool,reset_query);M(vkCmdWriteTimestamp,stamp);M(vkGetQueryPoolResults,read_query);M(vkCmdPipelineBarrier,barrier);M(vkQueueSubmit,submit);M(vkAcquireNextImageKHR,acquire);M(vkQueuePresentKHR,present);M(vkDeviceWaitIdle,idle);M(vkDestroyCommandPool,destroy_pool);M(vkDestroyFence,destroy_fence);M(vkDestroySemaphore,destroy_sem);M(vkDestroyQueryPool,destroy_query);
#undef M
return nullptr;}
int main(){
 Device d;d.device_=h<VkDevice>(1);d.graphics_queue_=d.present_queue_=h<VkQueue>(2);d.graphics_family_=0;d.get_device_proc_=dispatch;d.timestamp_bits_=32;d.timestamp_period_=1000;
 Swapchain s;s.handle_=h<VkSwapchainKHR>(3);s.images_={h<VkImage>(4),h<VkImage>(5)};
 // Replay the exact 6L 3-image/2-slot sequence. At the fifth
 // acquire the old implementation waited on slot 1's unrelated image 0.
 {FrameScheduler replay;s.images_.push_back(h<VkImage>(6));replay.create(d,s);
  for(unsigned image:{0u,1u,2u,0u,1u,2u,0u,1u,2u}){
   acquired_image=image;waited.clear();auto f=replay.begin(d,s);
   assert(f.image==image);assert(waited.size()==1);replay.submit_present(d,s);
  }
  assert(replay.wsi_retired_associations_==7&&replay.wsi_image_waits_==0);
  replay.destroy();assert(pending.empty());
  // Still wait on an actually in-flight prior same-image submission.
  replay.create(d,s);acquired_image=0;replay.begin(d,s);replay.submit_present(d,s);
  waited.clear();replay.begin(d,s);assert(waited.size()==2&&replay.wsi_image_waits_==1);
  replay.submit_present(d,s);replay.destroy();assert(pending.empty());acquired_image=0;
  s.images_.pop_back();barriers=queries=resets=0;waited.clear();
  puts("PASS: traced stale-fence replay eliminates unrelated waits; true in-flight same-image wait retained");
 }
 FrameScheduler fs;fs.create(d,s);fs.serial_mode_=false;fs.async_submit_=false;
 auto a=fs.begin_work(d);assert(a.serial==1&&a.completed==0&&a.slot==0);fs.submit_work(d,false);assert(waited.empty());
 auto wsi=fs.begin(d,s);assert(wsi.status==FrameScheduler::Status::Ready&&wsi.command!=a.command);fs.submit_present(d,s);auto wsi_fence=fs.slots_[0].fence;waited.clear();
 auto b=fs.begin_work(d);assert(b.serial==2&&b.completed==0&&b.slot==1&&b.command!=a.command&&b.command!=wsi.command);assert(waited.empty());fs.submit_work(d,false);assert(!signaled[wsi_fence]);
 auto c=fs.begin_work(d);assert(c.serial==3&&c.completed==1&&c.slot==0&&c.command==a.command);assert(waited.size()==1&&waited[0]!=wsi_fence);assert(!signaled[wsi_fence]);fs.submit_work(d,false);
 // Deliberate readback/guest synchronization drains prior GX work.
 auto e=fs.begin_work(d,true);assert(e.serial==4&&e.completed==3);fs.submit_work(d,true);assert(fs.completed_serial_==4&&pending.empty());
 assert(fs.overlapped_==2&&fs.gpu_samples_==4&&fs.gpu_us_==128&&queries==4&&barriers==4);
 fs.serial_mode_=true;auto f=fs.begin_work(d);fs.submit_work(d,false);auto g=fs.begin_work(d);assert(g.completed==f.serial);fs.submit_work(d,true);
 fs.destroy();assert(pending.empty());
 // 6H: readback records after earlier same-queue work without a preliminary
 // two-slot drain, but waits its own completion before the host reads bytes.
 fs.create(d,s);fs.serial_mode_=false;fs.async_submit_=false;waited.clear();
 auto before=fs.begin_work(d);fs.submit_work(d,false);assert(waited.empty());
 auto read=fs.begin_work(d,false);assert(read.serial==before.serial+1&&waited.empty());
 fs.submit_work(d,true);assert(pending.empty()&&waited.size()==1&&fs.completed_serial_==read.serial);
 fs.destroy();assert(pending.empty());
 // 6N: wait for newest outstanding GX command, but not a later
 // independent presentation; prior GX work covered by ordered queue fence.
 fs.create(d,s);fs.serial_mode_=false;fs.async_submit_=false;
 auto d1=fs.begin_work(d);fs.submit_work(d,false);
 auto d2=fs.begin_work(d);fs.submit_work(d,false);
 acquired_image=0;fs.begin(d,s);fs.submit_present(d,s);
 auto presentation=fs.slots_[0].fence;waited.clear();
 fs.wait_for_gx_completion();
 assert(waited.size()==1&&waited[0]==fs.work_[d2.slot].fence&&fs.completed_serial_==d2.serial);
 assert(!signaled[presentation]&&pending.size()==1&&pending[0]==presentation);
 waited.clear();fs.wait_for_gx_completion();assert(waited.empty());
 fs.destroy();assert(pending.empty());
 puts("PASS 6N DrawDone newest GX fence, no wait for later presentation, all older GX commands complete");
 // Actual async path: reserve next fence-owned upload slot before recording;
 // the queue worker is joined at ordered submit/present or slot reuse.
 fs.create(d,s);fs.serial_mode_=false;fs.async_submit_=true;
 assert(fs.reserve_upload_slot()==0);auto aa=fs.begin_work(d);fs.submit_work(d,false);assert(fs.pending_submit_&&fs.async_submits_==1);
 assert(fs.reserve_upload_slot()==1);auto bb=fs.begin_work(d);assert(bb.slot==1&&bb.serial==aa.serial+1);fs.submit_work(d,false);
 assert(fs.pending_submit_&&fs.async_submits_==2);fs.finish_submit();assert(pending.size()==2);
 assert(fs.reserve_upload_slot()==0);assert(fs.completed_serial_==aa.serial);auto cc=fs.begin_work(d);assert(cc.slot==0);fs.submit_work(d,true);assert(fs.completed_serial_==cc.serial);
 fs.destroy();assert(pending.empty());
 // Deliberately hold the new host submission before it accesses any mock
 // queue data. An older completed fence can be collected without joining it.
 fs.create(d,s);fs.serial_mode_=false;fs.async_submit_=false;
 auto old=fs.begin_work(d);fs.submit_work(d,false);auto newer=fs.begin_work(d);
 fs.async_submit_=true;entered_submit=false;hold_submit=true;fs.submit_work(d,false);
 while(!entered_submit.load())std::this_thread::yield();
 complete(fs.work_[old.slot].fence);waited.clear();
 assert(fs.reserve_upload_slot()==old.slot&&fs.pending_submit_&&fs.completed_serial_==old.serial);
 assert(waited.empty()&&fs.early_completed_==1&&fs.work_[newer.slot].serial==newer.serial);
 hold_submit=false;fs.finish_submit();fs.destroy();assert(pending.empty());
 puts("PASS independent old fence collection with blocked later host submission");
 fs.create(d,s);fs.serial_mode_=false;fs.async_submit_=true;auto ff=fs.begin_work(d);fail_submit=true;fs.submit_work(d,false);
 try{fs.finish_submit();assert(false);}catch(const std::runtime_error&){}assert(fs.work_[ff.slot].serial==0&&!fs.pending_submit_);fail_submit=false;fs.destroy();assert(pending.empty());
 std::puts("PASS: async queue failure reported without waiting on an unsignaled fence");std::puts("PASS: independent GX/WSI ownership, 2 in-flight GX slots, no unrelated fence waits, wrap-safe timestamps, explicit drains, serial control and teardown");
}
