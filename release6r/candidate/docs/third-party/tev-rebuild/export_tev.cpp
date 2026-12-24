// Offline corresponding-source helper: reconstruct the 88 original TEV programs
// using the checked-in GX generator and its Vulkan translation, without a game image.
#include "video.h"
#include "tls_vk_tev_program_db.hpp"
#include "tls_vk_runtime_shaders.hpp"
#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iomanip>
#include <sstream>
#include <cstring>
void gx_shader_gen(const uint32_t*,const uint32_t*,uint8_t,std::string&,std::string&);
uint32_t read32(const uint8_t* p){return uint32_t(p[0])|uint32_t(p[1])<<8|uint32_t(p[2])<<16|uint32_t(p[3])<<24;}
int main(int argc,char** argv){
 try{
  if(argc!=2)throw std::runtime_error("Usage: export_tev NEW_OUTPUT_DIRECTORY");
  std::filesystem::path dest(argv[1]);
  if(!std::filesystem::create_directory(dest))throw std::runtime_error("Output must be a new directory");
  std::array<const tls_vk_tev_db::Entry*,88> reps{};
  for(const auto& e:tls_vk_tev_db::entries)if(e.program<reps.size()&&(!reps[e.program]||e.offset<reps[e.program]->offset))reps[e.program]=&e;
  for(size_t i=0;i<reps.size();++i){
   auto e=reps[i];if(!e||e->length%8||size_t(e->offset)+e->length>tls_vk_tev_db::key_blob.size())throw std::runtime_error("Invalid key");
   std::array<uint32_t,256> bp{};std::array<uint32_t,0x1058> xf{};uint8_t flags=0;
   auto p=tls_vk_tev_db::key_blob.data()+e->offset;
   for(size_t j=0;j<e->length;j+=8){auto a=read32(p+j),v=read32(p+j+4),addr=a&65535u;
    if((a>>16)=='b'&&addr<bp.size())bp[addr]=v;
    else if((a>>16)=='x'&&addr<xf.size())xf[addr]=v;
    else if((a>>16)=='v'&&!addr&&v<=255)flags=uint8_t(v);
    else throw std::runtime_error("Invalid register");
   }
   GxShaderReg regs[GX_SHADER_REGS_MAX]{}; int n=gx_shader_regs(bp.data(),xf.data(),flags,regs);
   if(n<0||size_t(n)*8!=e->length)throw std::runtime_error("Key length mismatch");
   for(int j=0;j<n;++j)if(read32(p+j*8)!=((uint32_t(regs[j].space)<<16)|regs[j].addr)||read32(p+j*8+4)!=regs[j].value)throw std::runtime_error("Key roundtrip mismatch");
   std::string vs,fs;gx_shader_gen(bp.data(),xf.data(),flags,vs,fs);auto s=tls_vk_runtime_shaders::translate(vs,fs);
   std::ostringstream stem;stem<<"tev_"<<std::setw(3)<<std::setfill('0')<<i;
   for(auto entry:{std::make_pair(".vert",s.vs),std::make_pair(".frag",s.fs)}){std::ofstream f(dest/(stem.str()+entry.first),std::ios::binary);f<<entry.second;if(!f)throw std::runtime_error("Write failed");}
  }
  std::cout<<"PASS: 88 register keys reconstructed; 176 GLSL sources exported\n";
 }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
