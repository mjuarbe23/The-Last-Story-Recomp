"""Compile exact Device startup methods against a typed mock cache dispatch.
This tests the integration, not a real Vulkan/Windows device.
"""
from pathlib import Path
import subprocess,tempfile
r=Path(__file__).resolve().parents[1]/'source/wiikit/runtime'
s=(r/'tls_vk_device.cpp').read_text()
methods=s[s.index('bool Device::begin_startup_prewarm()'):s.index('void Device::destroy()')]
fixture=r'''
#include "tls_vk_startup_recovery.hpp"
#include "tls_vk_pipeline_disk_cache.hpp"
#include <cassert>
#include <cstdio>
#include <cstring>
using namespace tls_vk_pipeline_cache;
using PFN_vkGetPipelineCacheData=int(*)(int,int,size_t*,void*);
constexpr int VK_SUCCESS=0;
static Identity id{123,456,99,{1,4,8}};
static Bytes driver(48,0);static bool fail_read=false;static int reads=0;
static int read_data(int dev,int cache,size_t* n,void* p){
 assert(dev==1&&cache==2);++reads;
 if(fail_read)return -1;
 if(p){assert(*n>=driver.size());std::memcpy(p,driver.data(),driver.size());}
 *n=driver.size();return VK_SUCCESS;
}
static PFN_vkGetPipelineCacheData dispatch(int dev,const char* name){assert(dev==1&&std::string(name)=="vkGetPipelineCacheData");return read_data;}
struct Device{
 bool pipeline_cold_=false,pipeline_recovered_=false;int pipeline_cache_=2,device_=1;
 decltype(&dispatch) get_device_proc_=dispatch;
 Identity pipeline_identity_=id;
 fs::path pipeline_path_;
 bool begin_startup_prewarm() const noexcept;
 bool persist_pipeline_cache(size_t&) const noexcept;
 void checkpoint_startup_wave(size_t) const noexcept;
 bool checkpoint_cold_cache(bool,bool) const noexcept;
 void finish_startup_prewarm(bool,bool,bool) const noexcept;
};
'''+methods+r'''
int main(){
 auto put=[](size_t i,uint32_t n){for(unsigned k=0;k<4;++k)driver[i+k]=uint8_t(n>>(8*k));};
 put(0,32);put(4,1);put(8,id.vendor);put(12,id.device);std::memcpy(driver.data()+16,id.uuid.data(),16);
 Device d;d.pipeline_cold_=true;d.pipeline_path_=path(fs::current_path()/"cache",id);
 assert(d.begin_startup_prewarm());
 d.checkpoint_startup_wave(256);assert(reads==2&&load(d.pipeline_path_,id)==driver);
 auto old=driver;driver.back()=5;
 d.checkpoint_startup_wave(512);assert(reads==4&&load(d.pipeline_path_,id)==driver&&load(previous_path(d.pipeline_path_),id)==old);
 fail_read=true;assert(!d.checkpoint_cold_cache(false,true));d.finish_startup_prewarm(true,true,false);
 assert(fs::exists(tls_vk_startup_recovery::marker(d.pipeline_path_))&&load(d.pipeline_path_,id)==driver);
 d.pipeline_cold_=false;assert(d.begin_startup_prewarm());fail_read=false;
 auto saved=d.checkpoint_cold_cache(true,true);assert(saved);d.finish_startup_prewarm(true,true,saved);
 assert(!fs::exists(tls_vk_startup_recovery::marker(d.pipeline_path_)));
 assert(!d.begin_startup_prewarm());auto before=reads;assert(!d.checkpoint_cold_cache(false,false)&&reads==before);
 d.finish_startup_prewarm(true,false,false);
 d.pipeline_recovered_=true;assert(d.begin_startup_prewarm());
 d.pipeline_cache_=0;before=reads;assert(d.begin_startup_prewarm());
 assert(!d.checkpoint_cold_cache(false,true)&&reads==before);
 puts("PASS exact Device methods: serial recovery decision, cache dispatch, partial/previous checkpoint, failed read retains marker, warm no-save, backup and absent cache");
}
'''
with tempfile.TemporaryDirectory() as tmp:
 p=Path(tmp);(p/'test.cpp').write_text(fixture)
 subprocess.run(['g++','-std=c++20','-O1','-pthread','-I',str(r),str(p/'test.cpp'),'-o',str(p/'test')],check=True)
 subprocess.run([str(p/'test')],cwd=p,check=True)
# Owner ordering and no added gameplay calls.
live=(r/'tls_vk_live_raster.cpp').read_text()
opening=live[live.index('const bool conservative=d.begin_startup_prewarm();'):live.index('if(window)SDL_SetWindowTitle(window,base.c_str());')]
for a,b in zip(['begin_startup_prewarm','prewarm_pipelines','checkpoint_startup_wave','prewarm_hybrid','checkpoint_cold_cache','checkpoint_recovered_recipes'],['prewarm_pipelines','checkpoint_startup_wave','prewarm_hybrid','checkpoint_cold_cache','checkpoint_recovered_recipes','finish_startup_prewarm']):
 assert opening.index(a)<opening.index(b)
assert live.count('checkpoint_startup_wave(')==1
assert 'pipeline_recovered_=primary!=tls_vk_pipeline_cache::LoadStatus::Ok&&previous==tls_vk_pipeline_cache::LoadStatus::Ok' in s
assert 'finish_startup_prewarm' not in s[s.index('void Device::destroy()'):s.index('void Device::create(')]
print('PASS static integration: begin, joined wave callback, final save, recipe transaction, completion marker; no teardown clear or gameplay checkpoint')
