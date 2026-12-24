"""Actual rt_backtrace + runtime mem_init, including the uncommitted Wii RAM gap."""
from pathlib import Path
import subprocess,tempfile
rt=Path(__file__).resolve().parents[1]/'source/wiikit/runtime'
s=(rt/'core.cpp').read_text()
body=s[s.index('void rt_backtrace('):s.index('[[noreturn]] void rt_die(')]
fixture=r'''
#include "rt.h"
#include "mem.h"
#include <cassert>
#include <cstdio>
#include <string>
uint8_t* g_mem=nullptr;
uint32_t ppc_io_read(uint32_t,int){assert(false);return 0;}
void ppc_io_write(uint32_t,uint32_t,int){assert(false);}
std::string rt_name(uint32_t){return "fixture";}
'''+body+r'''
int main(){
 assert(mem_init());
 PPCContext c{};c.lr=0x80004050;
 const uint32_t a=MEM1_BASE+0x100,b=a+0x20,d=b+0x20;
 c.r[1]=a;
 st32(a,b);st32(b+4,0x80001234);st32(b,0x87F600E3);
 // Old next+4 would read exactly 87F600E7 in the NOACCESS gap.
 rt_backtrace(c,stdout,16);
 // Root saved LR zero stops, even if unrelated memory looks like a backchain.
 st32(b,d);st32(d+4,0);st32(d,0x87F600E3);rt_backtrace(c,stdout,16);
 c.r[1]=0x87F600E7;rt_backtrace(c,stdout,16);
 c.r[1]=MEM1_BASE+MEM1_SIZE-4;rt_backtrace(c,stdout,16);
 c.r[1]=MEM2_BASE+MEM2_SIZE-4;rt_backtrace(c,stdout,16);
 c.r[1]=a;st32(a,a+2);rt_backtrace(c,stdout,16);
 st32(a,a);rt_backtrace(c,stdout,16);
 st32(a,MEM2_BASE);rt_backtrace(c,stdout,16);
 c.r[1]=MEM2_BASE+0x100;st32(c.r[1],c.r[1]+0x20);st32(c.r[1]+0x24,0x80005555);st32(c.r[1]+0x20,0);
 rt_backtrace(c,stdout,16);
 assert(mem_stack_bank(0x817ffff8)==1&&mem_stack_bank(0x93fffff8)==2);
 assert(!mem_stack_bank(0x81800000)&&!mem_stack_bank(0x90000001)&&!mem_stack_bank(0xe0000000));
 puts("PASS 6O real guest RAM mapping, exact 87F600E7 crash replay, zero LR, alignment, holes, bank boundary, cycles, valid MEM1/MEM2");
}
'''
with tempfile.TemporaryDirectory() as tmp:
 p=Path(tmp);(p/'test.cpp').write_text(fixture)
 subprocess.run(['g++','-std=c++17','-O1','-ffunction-sections','-fdata-sections','-Wl,--gc-sections','-I',str(rt),str(p/'test.cpp'),str(rt/'mem.cpp'),'-o',str(p/'test')],check=True)
 subprocess.run([str(p/'test')],check=True)
