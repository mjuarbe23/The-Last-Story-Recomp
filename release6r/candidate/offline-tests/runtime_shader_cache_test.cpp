#include "tls_vk_tev_capture.hpp"
#include "tls_vk_runtime_shaders.hpp"
#include <cassert>
#include <fstream>
#include <iostream>
#include <sstream>
using namespace tls_vk_tev;
using namespace tls_vk_runtime_shaders;
static std::string read(const std::string& p){std::ifstream in(p,std::ios::binary);assert(in);return {std::istreambuf_iterator<char>(in),{}};}
static unsigned calls=0;
static std::vector<uint32_t> stub(const std::string& source,const char* stage,uint16_t id){assert(!source.empty()&&id>=88);assert(std::string(stage)=="vert"||std::string(stage)=="frag");++calls;return {0x07230203,0x10000,0,1,0,0x10000};} // structural stub only; not GPU code
static std::vector<uint32_t> fail(const std::string&,const char*,uint16_t){throw std::runtime_error("compiler failure");}
int main(int argc,char** argv){assert(argc==2);std::string prefix=argv[1];
  for(int i=0;i<88;++i){char n[8];std::snprintf(n,sizeof(n),"%03d",i);auto p=prefix+"/program_"+n;auto s=translate(read(p+".opengl.vert"),read(p+".opengl.frag"));assert(!s.dual);assert(s.vs==read(p+".vulkan.vert"));assert(s.fs==read(p+".vulkan.frag"));}
  std::array<uint32_t,256> bp{};XFState xf{};uint8_t flags=0;std::ifstream in("offline-tests/new_game_second_registers.txt");assert(in);std::string token;while(in>>token){auto at=token.find('=');auto value=std::stoul(token.substr(at+1),nullptr,16);if(token[0]=='v')flags=value;else {auto a=std::stoul(token.substr(1,at-1),nullptr,16);if(token[0]=='b')bp.at(a)=value;else xf.at(a)=value;}}
  auto k=make_key(bp.data(),xf.data(),flags);assert(k.hash==17301109856637490622ull&&k.size==264);assert(lookup_program(k)==UINT16_MAX);ExactSourceCache old;assert(old.resolve_miss(k,bp.data(),xf.data(),flags)==UINT16_MAX);
  std::string vs,fs;gx_shader_gen(bp.data(),xf.data(),flags,vs,fs);auto s=translate(vs,fs);assert(!s.dual);std::ofstream("offline-tests/new_game_second.vert",std::ios::binary)<<s.vs;std::ofstream("offline-tests/new_game_second.frag",std::ios::binary)<<s.fs;
  Cache c;std::string key(reinterpret_cast<const char*>(k.bytes.data()),k.size);try{c.resolve(key,vs,fs,fail);assert(false);}catch(const std::runtime_error&){}assert(c.size()==0);
  auto id=c.resolve(key,vs,fs,stub);assert(id==88&&c.find(id)&&calls==2);assert(c.resolve(key,vs,fs,stub)==id&&calls==2);assert(c.resolve("equivalent",vs,fs,stub)==id&&calls==2);
  bp[0x42]|=0x100;gx_shader_gen(bp.data(),xf.data(),flags,vs,fs);auto dual=translate(vs,fs);assert(dual.dual&&dual.fs.find("index = 1")!=std::string::npos);auto second=c.resolve("dual",vs,fs,stub);assert(second==89&&c.find(second)->dual&&calls==4);
  assert(!valid_binary({0x07230203,0x10000,0,1,0,0}));assert(!valid_binary({0x07230203,0x10000,0,1,0,0x20000}));
  std::cout<<"PASS: all 176 archived source transformations exact; captured new key genuinely new; cache miss, repeat, alias, failure, dual-output selection tested with compiler stub\n";
}
