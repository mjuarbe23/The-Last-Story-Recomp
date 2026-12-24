"""Real asynchronous CSV writer; child process deliberately _Exit()s."""
from pathlib import Path
import subprocess,tempfile,csv,os
rt=Path(__file__).resolve().parents[1]/'source/wiikit/runtime'
fixture=r'''
#include "tls_6e_trace.hpp"
#include <cassert>
#include <thread>
#include <cstdlib>
int main(int argc,char**){
 using namespace tls_6e_trace;
 assert(start(default_detail));
 for(unsigned i=0;i<1000;++i)mark("ordinary",i);
 // A producer has reserved a slot but not published. Writer must not
 // advance past it, nor prematurely read its payload.
 size_t hole=cursor.fetch_add(1);
 mark("later",777);
 for(unsigned i=0;i<100;++i)mark("xfb_unique_present",i);
 std::this_thread::sleep_for(std::chrono::milliseconds(1300));
 auto& e=records[hole];e.event="late_publish";e.start=now();e.a=555;e.ready.store(true,std::memory_order_release);
 std::this_thread::sleep_for(std::chrono::milliseconds(1300));
 if(argc>1)std::_Exit(1); // bypass every destructor and normal flush
 mark("normal_final",999);
 dump();dump();
}
'''
with tempfile.TemporaryDirectory() as tmp:
 p=Path(tmp);(p/'test.cpp').write_text(fixture)
 subprocess.run(['g++','-std=c++17','-O1','-pthread','-I',str(rt),str(p/'test.cpp'),'-o',str(p/'test')],check=True)
 for crash in (True,False):
  d=p/('crash' if crash else 'normal');d.mkdir()
  r=subprocess.run([str(p/'test')]+(['crash'] if crash else []),cwd=d,env={**os.environ,"TLS_VK_6P_FULL_TRACE":"1"})
  assert r.returncode==(1 if crash else 0)
  files=list(d.glob('TLS_6P_trace_*.csv'));assert len(files)==1
  with files[0].open() as f:rows=list(csv.DictReader(f))
  assert len(rows)==1000+2+100+(0 if crash else 1)
  assert [int(x['a']) for x in rows if x['event']=='ordinary']==list(range(1000))
  assert [int(x['a']) for x in rows if x['event']=='xfb_unique_present']==list(range(100))
  assert sum(x['event']=='late_publish' for x in rows)==1
  assert sum(x['event']=='later' for x in rows)==1
  print('PASS', 'forced _Exit crash preserved flushed rows' if crash else 'normal flush/no duplicates',len(rows))
