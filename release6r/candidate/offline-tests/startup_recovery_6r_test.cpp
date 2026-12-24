#include "tls_vk_startup_recovery.hpp"
#include "tls_vk_pipeline_disk_cache.hpp"
#include "tls_vk_startup_workers.hpp"
#include <array>
#include <cassert>
#include <cstdlib>
#include <cstdio>
using namespace tls_vk_pipeline_cache;
namespace recovery=tls_vk_startup_recovery;
namespace startup=tls_vk_startup;
static Identity id{0x1002,0x744c,77,{1,2,3}};
static Bytes blob(unsigned version){
    Bytes b(64,0);auto put=[&](size_t i,uint32_t n){for(unsigned k=0;k<4;++k)b[i+k]=uint8_t(n>>(8*k));};
    put(0,32);put(4,1);put(8,id.vendor);put(12,id.device);std::memcpy(b.data()+16,id.uuid.data(),16);b.back()=uint8_t(version);return b;
}
int main(int argc,char** argv){
    assert(argc==3);const auto mode=std::string(argv[1]);const auto dir=fs::path(argv[2]);const auto file=path(dir,id);
    if(mode=="crash"){
        auto a=recovery::begin(file,true);assert(a.conservative&&a.marked&&!a.interrupted);
        assert(save_recoverable(file,id,blob(1)));
        assert(save_recoverable(file,id,blob(2)));
        assert(fs::exists(recovery::marker(file)));
        std::_Exit(19); // no destructors or final checkpoint
    }
    assert(mode=="resume");
    assert(load(file,id)==blob(2)&&load(previous_path(file),id)==blob(1));
    auto a=recovery::begin(file,false);assert(a.conservative&&a.marked&&a.interrupted);
    assert(!recovery::finish(file,false,true,true)&&fs::exists(recovery::marker(file)));
    assert(!save_recoverable(file,id,Bytes{})&&load(file,id)==blob(2));
    assert(!recovery::finish(file,true,true,false)&&fs::exists(recovery::marker(file)));
    assert(save_recoverable(file,id,blob(3))&&recovery::finish(file,true,true,true));
    assert(!fs::exists(recovery::marker(file))&&load(file,id)==blob(3));
    a=recovery::begin(file,false);assert(!a.conservative&&!a.interrupted&&a.marked);
    assert(recovery::finish(file,true,false,false));
    auto other=id;other.driver++;auto file2=path(dir,other);
    a=recovery::begin(file2,true);assert(a.conservative&&!a.interrupted&&a.marked);
    assert(!fs::exists(recovery::marker(file)));
    // Primary unavailable but validated backup is usable; recovery stays serial.
    {std::ofstream bad(file,std::ios::binary|std::ios::trunc);bad<<"bad";}
    LoadStatus p{},q{};assert(recover(file,id,p,q)==blob(2)&&p!=LoadStatus::Ok&&q==LoadStatus::Ok);
    a=recovery::begin(file,true);assert(a.conservative&&a.marked);
    assert(save_recoverable(file,id,blob(4))&&recovery::finish(file,true,true,true));
    auto blocked=dir/"blocked";{std::ofstream f(blocked);f<<"not a directory";}
    a=recovery::begin(blocked/"cache.bin",false);assert(a.conservative&&!a.marked);
    a=recovery::begin({},false);assert(a.conservative&&!a.marked);
    puts("PASS: interrupted process, partial/previous cache, failed checkpoint, marker retry, warm completion, driver separation, unavailable path");
    std::vector<size_t> weights={100,100,56,1,255,500,20,20,250,6,1};
    const auto owner=std::this_thread::get_id();
    for(bool conservative:{true,false}){
        std::vector<int> calls(weights.size());std::atomic<int> active{0},peak{0};
        size_t progress=0;std::vector<size_t> checkpoints;
        startup::run_waves(weights.size(),startup::budget(16,conservative),conservative,
            [&](size_t i){return weights[i];},[&](size_t i){
                auto n=++active;auto prev=peak.load();while(n>prev&&!peak.compare_exchange_weak(prev,n)){}
                ++calls[i];std::this_thread::sleep_for(std::chrono::microseconds(100));--active;
            },[&](size_t n){assert(std::this_thread::get_id()==owner&&n>=progress);progress=n;},
            [&](size_t n){assert(std::this_thread::get_id()==owner&&active==0&&n==progress);checkpoints.push_back(n);for(size_t i=0;i<n;++i)assert(calls[i]==1);});
        assert(progress==weights.size());for(auto c:calls)assert(c==1);
        if(conservative){const std::vector<size_t> expected{3,5,6,8,10};assert(peak==1&&checkpoints==expected);}
        else assert(peak<=2&&checkpoints.empty());
    }
    assert(startup::budget(8,true)==1&&startup::budget(4,false)==1&&startup::budget(8,false)==2);
    startup::run_waves(0,2,true,[](size_t){return 0;},[](size_t){assert(false);},[](size_t n){assert(n==0);},[](size_t){assert(false);});
    puts("PASS: weighted waves, oversized source group intact, one cold worker, joined checkpoints on owner, warm worker budget unchanged, no skipped/duplicate jobs");
}
