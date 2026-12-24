#include "tls_vk_cpu_profile.hpp"
#include "tls_vk_batch_limits.hpp"
#include <cassert>
#include <thread>
#include <cstdio>
using namespace tls_vk_cpu_profile;
int main(){
    Profile p;p.enabled=true;
    {Scope e(p,Events);assert(p.phase==Events);
      {Scope m(p,Modal);assert(p.phase==Modal);std::this_thread::sleep_for(std::chrono::milliseconds(3));p.submit(true,false,p.phase,0,1000);}
      assert(p.phase==Events);
      {Scope f(p,Fullscreen);assert(p.phase==Fullscreen);std::this_thread::sleep_for(std::chrono::milliseconds(2));}
      assert(p.phase==Events);
    }
    assert(p.phase==Other&&p.stages[Events].calls==1&&p.stages[Modal].calls==1&&p.stages[Fullscreen].calls==1);
    assert(p.stages[Modal].total>=1000&&p.stages[Fullscreen].total>=1000&&p.blocked_us[Modal]==1000&&p.blocked_us[Events]==0);
    assert(p.child_us[Events]>=p.stages[Modal].total+p.stages[Fullscreen].total);
    assert(tls_vk_batch::choose(8).vertices==262144&&tls_vk_batch::choose(16).vertices==524288);
    assert(tls_vk_batch::choose(16,"baseline").xf_slots==1024&&tls_vk_batch::choose(8,"expanded").xf_slots==2048);
    puts("PASS: nested exclusive event timing and wait attribution; hardware profile selection and overrides");
}
