#include "tls_vk_tev_capture.hpp"
#include <cassert>
#include <fstream>
#include <iostream>
using namespace tls_vk_tev;
static void decode(const uint8_t* p,size_t n, std::array<uint32_t,256>& bp,XFState& xf,uint8_t& flags){
    for(size_t i=0;i<n;i+=8){uint32_t a=0,v=0;for(unsigned j=0;j<4;++j){a|=uint32_t(p[i+j])<<(8*j);v|=uint32_t(p[i+4+j])<<(8*j);}if((a>>16)=='b')bp.at(a&65535)=v;else if((a>>16)=='x')xf.at(a&65535)=v;else flags=v;}
}
int main(){
    std::array<uint32_t,256> bp{}; XFState xf{}; uint8_t f=0;
    std::ifstream in("offline-tests/new_game_shader_registers.txt"); assert(in);
    std::string s;while(in>>s){auto at=s.find('=');auto v=std::stoul(s.substr(at+1),nullptr,16);if(s[0]=='v')f=v;else {auto a=std::stoul(s.substr(1,at-1),nullptr,16);if(s[0]=='b')bp.at(a)=v;else xf.at(a)=v;}}
    auto key=make_key(bp.data(),xf.data(),f); assert(key.hash==3873211300045223844ull&&key.size==200);assert(lookup_program(key)==10);
    ExactSourceCache cache;assert(cache.resolve_miss(key,bp.data(),xf.data(),f)==10);
    std::string vs,fs;gx_shader_gen(bp.data(),xf.data(),f,vs,fs);
    size_t aliases=0;
    for(unsigned bit=4;bit<24;++bit){auto b=bp;b[0xFD]^=1u<<bit;auto k=make_key(b.data(),xf.data(),f);std::string v,p;gx_shader_gen(b.data(),xf.data(),f,v,p);if(lookup_program(k)==UINT16_MAX&&v==vs&&p==fs){assert(cache.resolve_miss(k,b.data(),xf.data(),f)==10);auto count=cache.cached_keys();assert(cache.resolve_miss(k,b.data(),xf.data(),f)==10);assert(cache.cached_keys()==count);++aliases;}}
    assert(aliases>0);
    auto changed=bp;changed[0x42]|=0x100;auto diff=make_key(changed.data(),xf.data(),f);assert(cache.resolve_miss(diff,changed.data(),xf.data(),f)==UINT16_MAX);
    size_t checked=0;
    for(auto e:tls_vk_tev_db::entries){std::array<uint32_t,256>b{};XFState x{};uint8_t flags=0;decode(tls_vk_tev_db::key_blob.data()+e.offset,e.length,b,x,flags);auto k=make_key(b.data(),x.data(),flags);assert(k.hash==e.hash&&lookup_program(k)==e.program);auto id=cache.resolve_miss(k,b.data(),x.data(),flags);assert(id<88);std::string v,p;gx_shader_gen(b.data(),x.data(),flags,v,p);const tls_vk_tev_db::Entry* rep=nullptr;for(const auto& r:tls_vk_tev_db::entries)if(r.program==id&&(!rep||r.offset<rep->offset))rep=&r;assert(rep);std::array<uint32_t,256> bb{};XFState xx{};uint8_t ff=0;decode(tls_vk_tev_db::key_blob.data()+rep->offset,rep->length,bb,xx,ff);std::string vv,pp;gx_shader_gen(bb.data(),xx.data(),ff,vv,pp);assert(v==vv&&p==pp);++checked;}
    // Actual DrawCapture branch used in the native build, not just helper.
    DrawCapture capture; tls_gx_shared::DrawRange d{};d.vertex_flags=f;d.vertex_count=6;DrawState ds{};
    auto equivalent=bp;equivalent[0xFD]^=0x100000;assert(lookup_program(make_key(equivalent.data(),xf.data(),f))==UINT16_MAX);assert(capture.capture(equivalent.data(),xf,1,d,ds));assert(ds.shader_id==10);
    capture.reset_frame();assert(capture.capture(changed.data(),xf,2,d,ds));assert(ds.shader_id==UINT16_MAX);
    std::cout<<"PASS: exact New Game key -> 010; "<<checked<<" database keys, "<<aliases<<" uncached equivalent key variants, repeated cache hits, native DrawCapture, genuine destination-alpha miss rejected\n";
}
