#include "tls_vk_hybrid_6k.hpp"
#include <cassert>
#include <cstdio>
#include <cstring>
int main(int argc,char** argv){
 assert(argc==3);
 assert(tls_vk_hybrid::requested()==(std::strcmp(argv[1],"1")==0));
 assert(!std::strcmp(tls_vk_hybrid::reason(),argv[2]));
 std::printf("PASS hybrid requested=%u reason=%s\n",unsigned(tls_vk_hybrid::requested()),tls_vk_hybrid::reason());
}
