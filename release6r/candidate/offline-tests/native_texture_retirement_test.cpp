// Linux host regression: real GX producer, decoder and CPU texture cache.
// No copyrighted game data and no Vulkan device; synthetic I4 guest RAM.
#include "gx.cpp"
#include "gx_render_commands.hpp"
#include "tls_gx_record_dispatch.hpp"
#include <cassert>
#include <sys/mman.h>
#include <stdexcept>
#include <unordered_set>
uint8_t* g_mem=nullptr;
void rt_log(const char*,...) {}
[[noreturn]] void rt_die(const char*,...) {throw std::runtime_error("producer failed");}
void write_png(const std::string&,int,int,const uint8_t*) {}
struct Sink {
 tls_gx_shared::Stream stream{true};
 std::unordered_set<uint32_t> retired;
 size_t cumulative=0, max_bytes=0, uploads=0;
 void bp(uint32_t){} void xf(uint16_t,uint16_t,const uint8_t*){}
 void draw(uint8_t,uint8_t,const uint8_t*,uint32_t,uint32_t){}
 void texup(uint8_t m,uint32_t id,uint16_t w,uint16_t h,uint8_t l,const uint8_t* p,size_t n){
    assert(!retired.count(id)); if(stream.needs_revision_flush(id))stream.release_frame_versions();
    assert(stream.upload(m,id,w,h,p,n,l));cumulative+=n;uploads++;
    max_bytes=std::max(max_bytes,stream.cache_bytes());
 }
 void texbind(uint8_t m,uint32_t id){assert(stream.find(id));stream.bind(m,id);}
 void texefb(uint8_t m,uint32_t a){stream.bind(m,(1ull<<32)|a);}
 void texretire(uint32_t id){stream.release_frame_versions();stream.retire(id);assert(retired.insert(id).second);}
 void frame(){stream.release_frame_versions();} void thp_frame(){} void draw_done(){}
};
int main(){
 constexpr size_t memsize=0x81800000ull;
 auto mem=mmap(nullptr,memsize,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS|MAP_NORESERVE,-1,0);
 assert(mem!=MAP_FAILED);g_mem=static_cast<uint8_t*>(mem);
 // Constant I4 texture pixels; unique addresses create distinct keys.
 std::memset(g_mem+0x80001000,0x77,1024*1024);
 native_texture_cache=true;video=true;Sink sink;tls_gx_record::Decoder dec;
 auto bind=[&](int m,uint32_t addr,int extent=1024){
   int off=(m&3)+(m>=4?0x20:0);bp[0x88+off]=uint32_t(extent-1)|uint32_t(extent-1)<<10;
   bp[0x94+off]=addr>>5;bind_map(m);
   dec.replay(rec,sink);rec.clear();
   assert(sink.stream.cache_bytes()==native_texture_bytes);
   assert(sink.stream.cache_count()==tcache.size());
   assert(sink.stream.cache_bytes()<=NATIVE_TEXTURE_HIGH);
   assert(sink.stream.cache_count()<=NATIVE_TEXTURE_HIGH_IDS);
   assert(sink.stream.find(uint32_t(map_bound[m])));
 };
 bind(1,0x1000);const auto pinned=uint32_t(map_bound[1]);
 bind(0,0x1020);const auto victim=uint32_t(map_bound[0]);
 for(uint32_t i=2;i<300;++i)bind(0,0x1000+i*32);
 assert(sink.cumulative>1024ull*1024*1024);assert(sink.retired.count(victim));
 assert(!sink.retired.count(pinned)&&sink.stream.find(pinned));
 bind(0,0x1020);auto reloaded=uint32_t(map_bound[0]);
 assert(reloaded!=victim&&sink.stream.find(reloaded)->rgba[0]==0x77);
 size_t before=sink.uploads;bind(0,0x1020);assert(sink.uploads==before);
 // Existing bound content can be used after the producer invalidation and update.
 g_mem[0x80001020]=0x99;++tex_gen;bind(0,0x1020);
 assert(sink.stream.find(reloaded)->rgba[0]==0x99 && sink.uploads==before+1);
 bool rejected=false;try{sink.stream.retire(pinned);}catch(const std::runtime_error&){rejected=true;}assert(rejected);
 printf("PASS: %zu MiB cumulative, peak decoded %zu MiB, %zu retired, active binding pinned, re-decode and revision verified\n",sink.cumulative/(1024*1024),sink.max_bytes/(1024*1024),sink.retired.size());
 // A tiny texture workload must also bound producer/consumer metadata.
 tcache.clear();std::fill(std::begin(map_bound),std::end(map_bound),0);native_texture_bytes=0;
 Sink tiny;tls_gx_record::Decoder tiny_decoder;
 for(uint32_t i=0;i<9000;i++){
    bp[0x88]=3|(3<<10);bp[0x94]=(0x1000+32*i)>>5;bind_map(0);
    tiny_decoder.replay(rec,tiny);rec.clear();
    assert(tcache.size()<=NATIVE_TEXTURE_HIGH_IDS && tiny.stream.cache_count()==tcache.size());
    assert(tiny.stream.cache_bytes()==native_texture_bytes);
 }
 assert(!tiny.retired.empty());
 puts("PASS: 9000 small texture keys exercise entry-count budget");
 // Switch synthetic state to GL: same original IDs remain, no retire op emitted.
 native_texture_cache=false;tcache.clear();std::fill(std::begin(map_bound),std::end(map_bound),0);rec.clear();
 bind_map(0);assert(rec[0]==VC_TEXUP);auto gl_id=map_bound[0];rec.clear();bind_map(0);assert(rec.empty()&&map_bound[0]==gl_id);
 munmap(mem,memsize);
 puts("PASS: OpenGL producer still uses original upload/hit protocol");
}
