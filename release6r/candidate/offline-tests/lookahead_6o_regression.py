"""Actual renderer's exact promotion, exception/compatibility guard, worker lifetime.
No Vulkan hardware: test handles, live jobs, destruction and identity tracking."""
from pathlib import Path
import subprocess,tempfile
rt=Path(__file__).resolve().parents[1]/'source/wiikit/runtime'
s=(rt/'tls_vk_live_raster.cpp').read_text()
part=s[s.index('    void harvest_exact(){'):s.index('    const bool lookahead_enabled')]
clear=s[s.index('    void clear_lookahead()'):s.index('    bool start_lookahead(')]
guard=s[s.index('        struct JoinLookahead {Persistent* p;'):s.index('        const unsigned limit=',s.index('        struct JoinLookahead {Persistent* p;'))]
fixture=r'''
#include "tls_vk_pipeline_lookahead.hpp"
#include "tls_6e_trace.hpp"
#include <unordered_map>
#include <unordered_set>
#include <cassert>
#include <atomic>
#include <cstdio>
using H=void*;
static std::unordered_set<H> destroyed;
void destroy(H,H h,const void*){assert(destroyed.insert(h).second);}
struct Api{H dev=nullptr;template<class T>T devaddr(const char*){return &destroy;}};
struct Persistent{
 Api vk;
 tls_vk_lookahead::Batch<H,2> lookahead;
 std::unordered_map<uint64_t,H> blend_pipelines;
 std::unordered_set<uint64_t> hybrid_failed,remembered;
 unsigned hybrid_compile_errors=0,hybrid_promotions=0,exact_ready_promotions=0,exact_ready_failures=0;
 unsigned warm_created=0,warm_used=0,warm_evicted=0;
 bool hybrid_active=false,retain_exact_lookahead=true;
 static constexpr size_t MAX_BLEND_PIPELINES=2;
 void remember_exact(uint16_t id,uint32_t canonical){remembered.insert((uint64_t(id)<<32)|canonical);}
'''+part+clear+r'''
 void batch(bool fail=false){
'''+guard+r'''
 if(fail)throw std::runtime_error("test");
 }
 ~Persistent(){clear_lookahead();for(auto [k,h]:blend_pipelines)destroy(nullptr,h,nullptr);}
};
int main(){
 Persistent p;
 std::atomic<bool> go=false;
 const uint64_t a=(88ull<<32)|5,b=(89ull<<32)|9,c=(90ull<<32)|2,dup=(91ull<<32)|3;
 auto h=[](unsigned x){return reinterpret_cast<H>(uintptr_t(x));};
 assert(p.lookahead.start(a,[&]{while(!go.load())std::this_thread::yield();return h(1);}));
 p.batch();assert(p.lookahead.matches(a)); // NO end-of-batch wait or discard
 p.harvest_exact();assert(p.blend_pipelines.empty());
 go=true;
 while(!p.blend_pipelines.count(a)){p.harvest_exact();std::this_thread::yield();}
 assert(p.blend_pipelines.at(a)==h(1)&&p.remembered.count(a)&&p.exact_ready_promotions==1);
 assert(p.lookahead.start(b,[&]{return h(2);}));
 while(!p.blend_pipelines.count(b)){p.harvest_exact();std::this_thread::yield();}
 assert(p.lookahead.start(c,[&]{return h(3);}));
 while(p.lookahead.active()){p.harvest_exact();std::this_thread::yield();}
 assert(destroyed.count(h(3))&&!p.blend_pipelines.count(c)); // full map
 assert(p.lookahead.start(a,[&]{return h(4);}));
 while(p.lookahead.active()){p.harvest_exact();std::this_thread::yield();}
 assert(destroyed.count(h(4))&&p.blend_pipelines.at(a)==h(1)); // duplicate
 assert(p.lookahead.start(dup,[]()->H{throw std::runtime_error("driver");}));
 while(p.lookahead.active()){p.harvest_exact();std::this_thread::yield();}
 assert(p.hybrid_failed.count(dup)&&p.exact_ready_failures==1);
 assert(p.lookahead.start(c,[&]{return h(5);}));
 try{p.batch(true);assert(false);}catch(const std::runtime_error&){}
 assert(!p.lookahead.active()&&destroyed.count(h(5)));
 p.retain_exact_lookahead=false;assert(p.lookahead.start(c,[&]{return h(6);}));
 p.batch();assert(!p.lookahead.active()&&destroyed.count(h(6)));
 puts("PASS 6O actual exact pipeline promotion and cross-batch retention, nonblocking pending, bounded map, duplicate cleanup, failure fallback, exception and legacy joins");
}
'''
with tempfile.TemporaryDirectory() as tmp:
 p=Path(tmp);(p/'test.cpp').write_text(fixture)
 subprocess.run(['g++','-std=c++17','-O1','-pthread','-I',str(rt),str(p/'test.cpp'),'-o',str(p/'test')],check=True)
 subprocess.run([str(p/'test')],check=True)
