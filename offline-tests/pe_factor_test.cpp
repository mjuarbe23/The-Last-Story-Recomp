#include "tls_vk_pe_state.hpp"
#include <cassert>
#include <cstdio>
int main(){unsigned tests=0;for(unsigned a=0;a<2;++a)for(unsigned src=0;src<8;++src)for(unsigned dst=0;dst<8;++dst)for(unsigned mask=0;mask<4;++mask)for(unsigned sub=0;sub<2;++sub){auto cm=1u|(src<<8)|(dst<<5)|(mask<<3)|(sub<<11);auto v=tls_vk_pe::decode_single_source(cm,a);const unsigned s[]={0,1,4,5,6,7,a?8u:1u,a?9u:0u},d[]={0,1,2,3,6,7,a?8u:1u,a?9u:0u};assert(v.blend==1&&v.src==(sub?1:s[src])&&v.dst==(sub?1:d[dst])&&v.op==(sub?2:0)&&v.mask==((mask&1?7:0)|((mask&2)&&a?8:0)));++tests;}for(unsigned a=0;a<2;++a)for(unsigned op=0;op<16;++op){auto v=tls_vk_pe::decode_single_source(2|(op<<12),a);assert(v.logic==1&&v.logic_op==op);++tests;}printf("PASS: %u single-source PE factor/mask/subtract/logic cases\n",tests);}
