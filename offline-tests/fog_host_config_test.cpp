#include "tls_vk_tev_capture.hpp"
#include <cassert>
#include <iostream>
using namespace tls_vk_tev;
static std::vector<uint32_t> stub(const std::string&,const char*,uint16_t){
    return {0x07230203,0x00010000,0,1,0}; // structurally valid stub, never sent to GPU
}
static void decode(const tls_vk_tev_db::Entry& e,std::array<uint32_t,256>& bp,XFState& xf,uint8_t& flags){
    auto p=tls_vk_tev_db::key_blob.data()+e.offset;
    auto u32=[](const uint8_t* b){return uint32_t(b[0])|(uint32_t(b[1])<<8)|(uint32_t(b[2])<<16)|(uint32_t(b[3])<<24);};
    for(size_t i=0;i<e.length;i+=8){auto a=u32(p+i),v=u32(p+i+4);if(a>>16=='b')bp.at(a&65535)=v;else if(a>>16=='x')xf.at(a&65535)=v;else flags=uint8_t(v);}
}
int main(){
    std::array<uint32_t,256> bp{};XFState xf{};
    const auto& config=host_shader_config();
    std::string vs,fs;
    unsigned tested=0;
    for(unsigned mode=0;mode<8;++mode){
        bp[0xf1]=mode<<21;auto key=make_key(bp.data(),xf.data(),0);assert(key.valid);
        HostShaderConfig original{},high{1,false,""},ultra{2,false,""},salted{0,true,"test"};
        assert(original.use_original_pack(bp.data()));
        assert(high.use_original_pack(bp.data())==(mode==0));
        assert(ultra.use_original_pack(bp.data())==(mode==0));
        assert(!salted.use_original_pack(bp.data()));
        assert(salted.runtime_key(key,bp.data())!=original.runtime_key(key,bp.data()));
        if(mode){assert(high.runtime_key(key,bp.data())!=original.runtime_key(key,bp.data()));assert(high.runtime_key(key,bp.data())!=ultra.runtime_key(key,bp.data()));}
        else assert(high.runtime_key(key,bp.data())==original.runtime_key(key,bp.data()));
        gx_shader_gen(bp.data(),xf.data(),0,vs,fs);
        assert((fs.find("vec3 tls_fog_rgb")!=std::string::npos)==(mode!=0&&config.fog!=0));
        if(config.fog==2&&mode)assert(fs.find("noise")!=std::string::npos);
        auto translated=tls_vk_runtime_shaders::translate(vs,fs);
        assert(!translated.vs.empty()&&!translated.fs.empty());
        ++tested;
    }
    unsigned original_count=0,variant_count=0;DrawCapture capture;
    for(auto e:tls_vk_tev_db::entries){
        std::array<uint32_t,256> b{};XFState x{};uint8_t f=0;decode(e,b,x,f);
        auto key=make_key(b.data(),x.data(),f);assert(lookup_program(key)==e.program);
        uint16_t expected=e.program;
        if(!config.use_original_pack(b.data())){
            gx_shader_gen(b.data(),x.data(),f,vs,fs);
            expected=tls_vk_runtime_shaders::cache().resolve(config.runtime_key(key,b.data()),vs,fs,stub);
            assert(expected>=tls_vk_runtime_shaders::FIRST);++variant_count;
        }else ++original_count;
        capture.reset_frame();tls_gx_shared::DrawRange d{};d.vertex_flags=f;d.vertex_count=3;DrawState out{};
        assert(capture.capture(b.data(),x,1,d,out));assert(out.shader_id==expected);
    }
    assert(original_count+variant_count==tls_vk_tev_db::entries.size());
    assert(config.fog==0||variant_count>0);
    std::cout<<"PASS actual DrawCapture route: "<<original_count<<" original-pack keys, "<<variant_count<<" enhanced variant keys (compiler stub only)\n";
    std::cout<<"PASS: "<<tested<<" GX fog modes with host quality="<<config.fog<<"; pack selection, config key isolation, GLSL transformation\n";
}
