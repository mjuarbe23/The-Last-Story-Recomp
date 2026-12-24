"""Actual NativePresenter work and empty-DrawDone bodies; mocked scheduler.
The real scheduler's queue/fence behavior is independently checked in
gx_stream_scheduler_mock.cpp. This verifies routing and forced drains.
"""
from pathlib import Path
import subprocess,tempfile
rt=Path(__file__).resolve().parents[1]/'source/wiikit/runtime'
s=(rt/'tls_vk_native_presenter.cpp').read_text()
body=s[s.index('void NativePresenter::work('):s.index('void NativePresenter::capture_address(')]
fixture=r'''
#include <cassert>
#include <functional>
#include <stdexcept>
#include <cstdio>
struct FrameScheduler{
 struct WorkBegin{int dummy=0;};
 bool drain=false,wait=false,active=false;unsigned begins=0,submits=0,gx=0,shared=0;
 WorkBegin begin_work(int,bool d){assert(!active);active=true;drain=d;++begins;return{};}
 void submit_work(int,bool w){assert(active);active=false;wait=w;++submits;}
 void wait_for_gx_completion(){assert(!active);++gx;}
 void wait_for_shared_resources(){assert(!active);++shared;}
};
struct NativePresenter{
 bool ready_=true,ordered_drawdone_=true;FrameScheduler frames_;int device_=0;unsigned retired=0;
 void retire(){++retired;ready_=false;frames_.active=false;}
 void work(const std::function<void(const FrameScheduler::WorkBegin&)>&,bool,bool,bool);
 void wait_for_work();
};
'''+body+r'''
int main(){
 NativePresenter p;auto record=[&](const FrameScheduler::WorkBegin&){assert(p.frames_.active);};
 p.work(record,true,false,true);assert(!p.frames_.drain&&p.frames_.wait&&p.frames_.submits==1&&!p.frames_.active);
 p.work(record,true,true,true);assert(p.frames_.drain&&p.frames_.wait); // memory pressure
 p.work(record,true,false,false);assert(p.frames_.drain&&p.frames_.wait); // legacy/debug
 p.work(record,false,false,false);assert(!p.frames_.drain&&!p.frames_.wait); // routine streaming
 try{p.work(record,false,false,true);assert(false);}catch(const std::logic_error&){}
 assert(p.frames_.submits==4);
 p.wait_for_work();assert(p.frames_.gx==1&&p.frames_.shared==0);
 p.ordered_drawdone_=false;p.wait_for_work();assert(p.frames_.gx==1&&p.frames_.shared==1);
 try{p.work([](const FrameScheduler::WorkBegin&){throw std::runtime_error("record failed");},true,false,true);assert(false);}catch(const std::runtime_error&){}
 assert(p.retired==1&&!p.ready_&&!p.frames_.active);
 puts("PASS 6N actual presenter: ordered completion still waits own fence, memory pressure/legacy retains drain, ordinary async unchanged, empty DrawDone routes GX-only, error retires");
}
'''
with tempfile.TemporaryDirectory() as tmp:
 p=Path(tmp);(p/'test.cpp').write_text(fixture)
 subprocess.run(['g++','-std=c++17','-O1','-fsanitize=address,undefined','-no-pie',str(p/'test.cpp'),'-o',str(p/'test')],check=True)
 subprocess.run([str(p/'test')],check=True)
