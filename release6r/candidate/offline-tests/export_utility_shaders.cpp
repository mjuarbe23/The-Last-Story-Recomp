#include "tls_graphics_utility_shaders.hpp"
#include <fstream>
#include <filesystem>
using namespace tls_graphics::utility;
int main(int argc,char** argv){if(argc!=2)return 1;std::filesystem::path p(argv[1]);auto write=[&](const char* name,std::string text){std::ofstream f(p/name,std::ios::binary);f<<text;return bool(f);};return !(write("utility.vert",vk_vertex())&&write("utility_fxaa.frag",vk_fragment(Pass::FXAA))&&write("utility_cas.frag",vk_fragment(Pass::CAS))&&write("utility_easu.frag",vk_fragment(Pass::EASU))&&write("utility_rcas.frag",vk_fragment(Pass::RCAS))&&write("utility_smaa_edge.frag",vk_fragment(Pass::SMAA_EDGE))&&write("utility_smaa_weight.frag",vk_fragment(Pass::SMAA_WEIGHT))&&write("utility_smaa_blend.frag",vk_fragment(Pass::SMAA_BLEND)));}
