#include "tls_graphics_utility_shaders.hpp"
#include <cassert>
#include <cstdio>
int main(){using namespace tls_graphics::utility;auto vs=vk_vertex();assert(vs.find("gl_VertexID")==std::string::npos&&vs.find("gl_VertexIndex")!=std::string::npos);
 for(Pass p:{Pass::FXAA,Pass::CAS,Pass::EASU,Pass::RCAS}){auto s=vk_fragment(p);assert(s.find("uniform sampler2D")!=std::string::npos);assert(s.find("layout(location=0) uniform")==std::string::npos);assert(s.find("layout(location=1) uniform")==std::string::npos);assert(s.find("void main()")!=std::string::npos);assert((s.find("layout(push_constant)")!=std::string::npos)==(p!=Pass::FXAA));}
 puts("PASS shared utility shader source and Vulkan interface generation (not SPIR-V compilation)");}
