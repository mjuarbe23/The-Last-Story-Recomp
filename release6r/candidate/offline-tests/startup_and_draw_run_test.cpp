#include "tls_vk_startup_workers.hpp"
#include "tls_vk_draw_run.hpp"
#include "tls_vk_runtime_shaders.hpp"
#include <cassert>
#include <cstdio>
#include <array>
static int compiled=0;
static std::vector<uint32_t> compile(const std::string& source,const char* stage,uint16_t id){
    assert(id==4096);assert((source=="vs"&&std::string(stage)=="vert")||(source=="fs"&&std::string(stage)=="frag"));++compiled;return {0x07230203,0x10000,0,1,0};
}
int main(){
    auto id=std::string("vs")+'\0'+"fs";auto pair=tls_vk_runtime_shaders::repair_recipe_pair(id,4096,compile);
    assert(compiled==2&&pair.identity==id&&!pair.dual&&!pair.vs.empty()&&!pair.fs.empty());
    try{tls_vk_runtime_shaders::repair_recipe_pair("bad",4096,compile);assert(false);}catch(const std::runtime_error&){}
    assert(compiled==2);puts("PASS: exact learned source repair and malformed identity rejection (mock compiler)");
    assert(tls_vk_startup::budget(0)==1&&tls_vk_startup::budget(4)==1&&tls_vk_startup::budget(8)==2&&tls_vk_startup::budget(16)==2);
    std::array<std::atomic<int>,1024> calls{};std::atomic<int> active{0},peak{0};size_t prev=0;
    tls_vk_startup::run(calls.size(),8,[&](size_t i){int a=++active;int p=peak.load();while(a>p&&!peak.compare_exchange_weak(p,a)){};++calls[i];--active;},[&](size_t done){assert(done>=prev);prev=done;});
    assert(prev==calls.size()&&peak<=2);for(auto& c:calls)assert(c==1);
    puts("PASS: 1024 startup jobs exactly once, monotonic progress, at most two workers");
    tls_vk_draw_run::Run run;std::vector<std::pair<uint32_t,uint32_t>> out;
    auto emit=[&](uint32_t f,uint32_t n){out.emplace_back(f,n);};
    assert(!run.append(0,3,emit));assert(run.append(3,6,emit));run.flush(emit); // state/event boundary
    assert(!run.append(9,3,emit));assert(!run.append(15,6,emit)); // skipped range
    assert(run.append(21,3,emit));run.flush(emit);run.flush(emit);
    const std::vector<std::pair<uint32_t,uint32_t>> expected={{0,9},{9,3},{15,9}};assert(out==expected);
    puts("PASS: adjacent runs coalesce only across contiguous indices; explicit barriers and gaps preserve ordering");
}
