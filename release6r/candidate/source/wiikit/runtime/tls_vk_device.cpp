#include "tls_vk_device.hpp"
#include "tls_vk_startup_recovery.hpp"
#include <algorithm>
#include <cstring>
#include <cstdio>
#include <stdexcept>
#include <vector>
namespace tls_vk_native {
namespace {
template<class F> F inst(PFN_vkGetInstanceProcAddr proc,VkInstance instance,const char* name) {
  return reinterpret_cast<F>(proc(instance,name));
}
}
Device::~Device() noexcept {destroy();}
bool Device::begin_startup_prewarm() const noexcept {
  const auto startup=tls_vk_startup_recovery::begin(pipeline_path_,pipeline_cold_||pipeline_recovered_||!pipeline_cache_);
  std::fprintf(stderr,"[TLS Vulkan 6R] startup prewarm: conservative=%u cold=%u recovered=%u interrupted=%u marker=%u cache=%u\n",
      unsigned(startup.conservative),unsigned(pipeline_cold_),unsigned(pipeline_recovered_),
      unsigned(startup.interrupted),unsigned(startup.marked),unsigned(bool(pipeline_cache_)));
  std::fflush(stderr);
  return startup.conservative;
}
bool Device::persist_pipeline_cache(size_t& bytes) const noexcept {
  bytes=0;
  if(!pipeline_cache_||!get_device_proc_||pipeline_path_.empty())return false;
  auto read=reinterpret_cast<PFN_vkGetPipelineCacheData>(get_device_proc_(device_,"vkGetPipelineCacheData"));
  if(!read)return false;
  // Only called on the owner, after a joined startup wave or final prewarm.
  auto data=tls_vk_pipeline_cache::retrieve(pipeline_identity_,[&](size_t* n,void* p){return read(device_,pipeline_cache_,n,p)==VK_SUCCESS;});
  bytes=data.size();
  return tls_vk_pipeline_cache::save_recoverable(pipeline_path_,pipeline_identity_,data);
}
void Device::checkpoint_startup_wave(size_t completed) const noexcept {
  size_t bytes=0;
  std::fprintf(stderr,"[TLS Vulkan 6R] startup wave checkpoint begin: attempted=%zu\n",completed);std::fflush(stderr);
  const bool ok=persist_pipeline_cache(bytes);
  std::fprintf(stderr,"[TLS Vulkan 6R] startup wave checkpoint end: attempted=%zu bytes=%zu saved=%u\n",completed,bytes,unsigned(ok));std::fflush(stderr);
}
bool Device::checkpoint_cold_cache(bool recovered_recipes,bool conservative) const noexcept {
  if(!pipeline_cold_&&!recovered_recipes&&!conservative)return false;
  size_t bytes=0;const bool ok=persist_pipeline_cache(bytes);
  std::fprintf(stderr,"[TLS Vulkan 6F] cold cache checkpoint bytes=%zu saved=%u\n",bytes,unsigned(ok));
  if(recovered_recipes)std::fprintf(stderr,"[TLS Vulkan 6O] recovered driver cache checkpoint bytes=%zu saved=%u\n",bytes,unsigned(ok));
  return ok;
}
void Device::finish_startup_prewarm(bool complete,bool conservative,bool saved) const noexcept {
  const bool cleared=tls_vk_startup_recovery::finish(pipeline_path_,complete,conservative,saved);
  std::fprintf(stderr,"[TLS Vulkan 6R] startup prewarm finish: complete=%u conservative=%u saved=%u marker_cleared=%u\n",
      unsigned(complete),unsigned(conservative),unsigned(saved),unsigned(cleared));std::fflush(stderr);
}
void Device::destroy() noexcept {
  if(device_!=VK_NULL_HANDLE) {
    // Native renderer must retire all pending frame submissions before device
    // teardown. A device-wide wait is permitted ONLY on teardown/recovery.
    if(wait_idle_)wait_idle_(device_);
    if(pipeline_cache_ && get_device_proc_) {
      auto read=reinterpret_cast<PFN_vkGetPipelineCacheData>(get_device_proc_(device_,"vkGetPipelineCacheData"));
      auto destroy=reinterpret_cast<PFN_vkDestroyPipelineCache>(get_device_proc_(device_,"vkDestroyPipelineCache"));
      if(read && !pipeline_path_.empty()) {
        auto data=tls_vk_pipeline_cache::retrieve(pipeline_identity_,[&](size_t* n,void* p){return read(device_,pipeline_cache_,n,p)==VK_SUCCESS;});
        if(tls_vk_pipeline_cache::save_recoverable(pipeline_path_,pipeline_identity_,data))std::fprintf(stderr,"[TLS Vulkan] pipeline cache saved: %zu bytes\n",data.size());
        else std::fprintf(stderr,"[TLS Vulkan cache] driver cache save failed: bytes=%zu (invalid, over limit or I/O error)\n",data.size());
      }
      if(destroy)destroy(device_,pipeline_cache_,nullptr);
    }
    if(destroy_device_)destroy_device_(device_,nullptr);
  }
  pipeline_cache_=VK_NULL_HANDLE;pipeline_path_.clear();pipeline_identity_={};pipeline_cold_=false;pipeline_recovered_=false;
  texture_requirements2_=false;max_anisotropy_=1.f;timestamp_bits_=0;timestamp_period_=0.f;
  device_=VK_NULL_HANDLE;physical_=VK_NULL_HANDLE;
  graphics_queue_=VK_NULL_HANDLE;present_queue_=VK_NULL_HANDLE;
  graphics_family_=UINT32_MAX;present_family_=UINT32_MAX;
  wait_idle_=nullptr;destroy_device_=nullptr;get_device_proc_=nullptr;
}
void Device::create(const WindowSurface& wsi) {
  if(device_!=VK_NULL_HANDLE)throw std::logic_error("Vulkan device already created");
  if(wsi.instance()==VK_NULL_HANDLE || wsi.surface()==VK_NULL_HANDLE || !wsi.instance_proc())
    throw std::invalid_argument("Vulkan device requires a valid SDL surface");
  const auto proc=wsi.instance_proc();const auto instance=wsi.instance();
  const auto enumerate=inst<PFN_vkEnumeratePhysicalDevices>(proc,instance,"vkEnumeratePhysicalDevices");
  const auto properties_fn=inst<PFN_vkGetPhysicalDeviceProperties>(proc,instance,"vkGetPhysicalDeviceProperties");
  const auto features_fn=inst<PFN_vkGetPhysicalDeviceFeatures>(proc,instance,"vkGetPhysicalDeviceFeatures");
  const auto families_fn=inst<PFN_vkGetPhysicalDeviceQueueFamilyProperties>(proc,instance,"vkGetPhysicalDeviceQueueFamilyProperties");
  const auto support_fn=inst<PFN_vkGetPhysicalDeviceSurfaceSupportKHR>(proc,instance,"vkGetPhysicalDeviceSurfaceSupportKHR");
  const auto extensions_fn=inst<PFN_vkEnumerateDeviceExtensionProperties>(proc,instance,"vkEnumerateDeviceExtensionProperties");
  const auto formats_fn=inst<PFN_vkGetPhysicalDeviceSurfaceFormatsKHR>(proc,instance,"vkGetPhysicalDeviceSurfaceFormatsKHR");
  const auto modes_fn=inst<PFN_vkGetPhysicalDeviceSurfacePresentModesKHR>(proc,instance,"vkGetPhysicalDeviceSurfacePresentModesKHR");
  const auto create_fn=inst<PFN_vkCreateDevice>(proc,instance,"vkCreateDevice");
  const auto get_device_proc=inst<PFN_vkGetDeviceProcAddr>(proc,instance,"vkGetDeviceProcAddr");
  if(!enumerate||!features_fn||!families_fn||!support_fn||!extensions_fn||!formats_fn||!modes_fn||!create_fn||!get_device_proc)
    throw std::runtime_error("Vulkan graphics/presentation device functions unavailable");
  uint32_t count=0;
  if(enumerate(instance,&count,nullptr)!=VK_SUCCESS || !count || count>64)
    throw std::runtime_error("No Vulkan physical devices");
  std::vector<VkPhysicalDevice> gpus(count);
  if(enumerate(instance,&count,gpus.data())!=VK_SUCCESS)
    throw std::runtime_error("Cannot enumerate Vulkan physical devices");
  for(auto gpu:gpus) {
    // The recovered GX TEV programs write both blend outputs. Require the
    // actual Vulkan features rather than silently substituting source alpha.
    VkPhysicalDeviceFeatures supported{};
    features_fn(gpu,&supported);
    if(!supported.dualSrcBlend || !supported.logicOp || !supported.geometryShader)continue;
    VkPhysicalDeviceFeatures enabled{};
    enabled.dualSrcBlend=VK_TRUE;
    enabled.logicOp=VK_TRUE;
    enabled.geometryShader=VK_TRUE;
    enabled.samplerAnisotropy=properties_fn ? supported.samplerAnisotropy : VK_FALSE;
    uint32_t ext_count=0;
    if(extensions_fn(gpu,nullptr,&ext_count,nullptr)!=VK_SUCCESS || !ext_count || ext_count>8192)
      continue;
    std::vector<VkExtensionProperties> ext(ext_count);
    if(extensions_fn(gpu,nullptr,&ext_count,ext.data())!=VK_SUCCESS)continue;
    bool swapchain_ext=false,req2_ext=false,dedicated_ext=false;
    for(const auto& e:ext){
      if(std::strcmp(e.extensionName,VK_KHR_SWAPCHAIN_EXTENSION_NAME)==0)swapchain_ext=true;
      if(std::strcmp(e.extensionName,VK_KHR_GET_MEMORY_REQUIREMENTS_2_EXTENSION_NAME)==0)req2_ext=true;
      if(std::strcmp(e.extensionName,VK_KHR_DEDICATED_ALLOCATION_EXTENSION_NAME)==0)dedicated_ext=true;
    }
    if(!swapchain_ext)continue;
    uint32_t count_formats=0,count_modes=0;
    if(formats_fn(gpu,wsi.surface(),&count_formats,nullptr)!=VK_SUCCESS || !count_formats)continue;
    if(modes_fn(gpu,wsi.surface(),&count_modes,nullptr)!=VK_SUCCESS || !count_modes)continue;
    uint32_t family_count=0;families_fn(gpu,&family_count,nullptr);
    if(!family_count||family_count>256)continue;
    std::vector<VkQueueFamilyProperties> families(family_count);
    families_fn(gpu,&family_count,families.data());
    uint32_t gfx=UINT32_MAX,present=UINT32_MAX;
    for(uint32_t i=0;i<family_count;++i) {
      if(!families[i].queueCount)continue;
      VkBool32 can_present=VK_FALSE;
      if(support_fn(gpu,i,wsi.surface(),&can_present)!=VK_SUCCESS)continue;
      const bool can_graphics=(families[i].queueFlags&VK_QUEUE_GRAPHICS_BIT)!=0;
      if(can_graphics && gfx==UINT32_MAX)gfx=i;
      if(can_present && present==UINT32_MAX)present=i;
      if(can_graphics && can_present){gfx=present=i;break;} // prefer shared queue
    }
    if(gfx==UINT32_MAX||present==UINT32_MAX)continue;
    const float priority=1.0f;
    VkDeviceQueueCreateInfo queues[2]{};
    const uint32_t needed=(gfx==present?1u:2u);
    queues[0].sType=VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    queues[0].queueFamilyIndex=gfx;queues[0].queueCount=1;queues[0].pQueuePriorities=&priority;
    if(needed==2){queues[1]=queues[0];queues[1].queueFamilyIndex=present;}
    const char* extensions[]={VK_KHR_SWAPCHAIN_EXTENSION_NAME,VK_KHR_GET_MEMORY_REQUIREMENTS_2_EXTENSION_NAME,VK_KHR_DEDICATED_ALLOCATION_EXTENSION_NAME};
    bool enable_req2=req2_ext&&dedicated_ext;
    VkDeviceCreateInfo info{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    info.queueCreateInfoCount=needed;info.pQueueCreateInfos=queues;
    info.pEnabledFeatures=&enabled;
    info.enabledExtensionCount=enable_req2?3u:1u;info.ppEnabledExtensionNames=extensions;
    VkDevice dev=VK_NULL_HANDLE;
    if(create_fn(gpu,&info,nullptr,&dev)!=VK_SUCCESS || dev==VK_NULL_HANDLE){
      if(!enable_req2)continue;
      // The allocator is optional; do not lose a previously supported GPU.
      enable_req2=false;dev=VK_NULL_HANDLE;info.enabledExtensionCount=1;
      if(create_fn(gpu,&info,nullptr,&dev)!=VK_SUCCESS || dev==VK_NULL_HANDLE)continue;
    }
    const auto get_queue=reinterpret_cast<PFN_vkGetDeviceQueue>(
        get_device_proc(dev,"vkGetDeviceQueue"));
    const auto destroy_fn=reinterpret_cast<PFN_vkDestroyDevice>(
        get_device_proc(dev,"vkDestroyDevice"));
    const auto wait_fn=reinterpret_cast<PFN_vkDeviceWaitIdle>(
        get_device_proc(dev,"vkDeviceWaitIdle"));
    if(!get_queue||!destroy_fn||!wait_fn) {
      if(destroy_fn)destroy_fn(dev,nullptr);
      throw std::runtime_error("Vulkan device function lookup incomplete");
    }
    VkQueue gq=VK_NULL_HANDLE,pq=VK_NULL_HANDLE;
    get_queue(dev,gfx,0,&gq);get_queue(dev,present,0,&pq);
    if(gq==VK_NULL_HANDLE||pq==VK_NULL_HANDLE){destroy_fn(dev,nullptr);continue;}
    if(enabled.samplerAnisotropy){VkPhysicalDeviceProperties props{};properties_fn(gpu,&props);max_anisotropy_=std::max(1.f,props.limits.maxSamplerAnisotropy);}
    texture_requirements2_=enable_req2&&get_device_proc(dev,"vkGetImageMemoryRequirements2KHR")!=nullptr;
    std::fprintf(stderr,"[TLS Vulkan 6L] texture requirements2 + dedicated query: %s\n",texture_requirements2_?"enabled":"unavailable; original dedicated path");
    physical_=gpu;device_=dev;graphics_queue_=gq;present_queue_=pq;
    graphics_family_=gfx;present_family_=present;
    if(properties_fn){VkPhysicalDeviceProperties props{};properties_fn(gpu,&props);
      timestamp_bits_=families[gfx].timestampValidBits;timestamp_period_=props.limits.timestampPeriod;}
    destroy_device_=destroy_fn;wait_idle_=wait_fn;get_device_proc_=get_device_proc;
    // Cache is optional: failure never prevents a correct pipeline from compiling.
    if(properties_fn)try {
      VkPhysicalDeviceProperties props{};properties_fn(gpu,&props);
      pipeline_identity_.vendor=props.vendorID;pipeline_identity_.device=props.deviceID;pipeline_identity_.driver=props.driverVersion;
      std::memcpy(pipeline_identity_.uuid.data(),props.pipelineCacheUUID,16);
      pipeline_path_=tls_vk_pipeline_cache::path(tls_vk_cache_io::root()/"vulkan-pipeline-cache-v1",pipeline_identity_);
      auto create=reinterpret_cast<PFN_vkCreatePipelineCache>(get_device_proc_(device_,"vkCreatePipelineCache"));
      auto destroy=reinterpret_cast<PFN_vkDestroyPipelineCache>(get_device_proc_(device_,"vkDestroyPipelineCache"));
      if(create&&destroy){
        tls_vk_pipeline_cache::LoadStatus primary{},previous{};
        auto bytes=tls_vk_pipeline_cache::recover(pipeline_path_,pipeline_identity_,primary,previous);
        pipeline_recovered_=primary!=tls_vk_pipeline_cache::LoadStatus::Ok&&previous==tls_vk_pipeline_cache::LoadStatus::Ok;
        const auto path_utf8=pipeline_path_.u8string();
        std::fprintf(stderr,"[TLS Vulkan 6F] driver cache path=%s primary=%s previous=%s bytes=%zu\n",
            reinterpret_cast<const char*>(path_utf8.c_str()),tls_vk_pipeline_cache::label(primary),
            tls_vk_pipeline_cache::label(previous),bytes.size());
        if(bytes.empty())std::fprintf(stderr,"[TLS Vulkan cache] driver cache empty, incompatible or unreadable\n");
        pipeline_cache_=tls_vk_pipeline_cache::create<VkPipelineCache>(bytes,[&](size_t n,const void* p,VkPipelineCache* out){
          VkPipelineCacheCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};info.initialDataSize=n;info.pInitialData=p;
          auto result=create(device_,&info,nullptr,out);if(result==VK_SUCCESS){pipeline_cold_=n==0;std::fprintf(stderr,"[TLS Vulkan] pipeline cache initialized: %zu bytes\n",n);return true;}std::fprintf(stderr,"[TLS Vulkan 6F] vkCreatePipelineCache rejected bytes=%zu result=%d\n",n,int(result));return false;
        });
      }
    }catch(...){/* optional cache */}
    return;
  }
  throw std::runtime_error("No Vulkan GPU with graphics, SDL-surface presentation, dual-source blending, logic operations and geometry shaders");
}
}
