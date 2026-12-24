"""Compile actual 6H read_efb/read_copy bodies against a completion-checked mock.
No real Vulkan or Windows execution. Production sampling/cache helpers are used.
"""
from pathlib import Path
import subprocess,tempfile
rt=Path(__file__).resolve().parents[1]/'source/wiikit/runtime'
src=(rt/'tls_vk_live_raster.cpp').read_text()
a=src.index('void NativeGxRenderer::read_efb(');b=src.index('} // namespace tls_vk_native',a)
fixture=r'''
#include "tls_vk_readback_6h.hpp"
#include "tls_6e_trace.hpp"
#include "tls_graphics_efb_geometry.hpp"
#include <unordered_map>
#include <cassert>
#include <cmath>
#include <functional>
#include <memory>
#include <stdexcept>
namespace FrameScheduler {struct WorkBegin {uint64_t serial;void* command;};}
struct MockPresenter {
 unsigned calls=0,ordered=0;bool completed=true;
 void work(const std::function<void(const FrameScheduler::WorkBegin&)>& record,bool wait,bool drain,bool optimized){assert(wait&&!drain&&completed);completed=false;++calls;ordered+=optimized;record({calls,nullptr});completed=true;}
};
struct MockRaster {
 MockPresenter* p;tls_graphics::EfbGeometry geometry{2};
 struct Copy{bool has_pixels;uint32_t serial,w,h;};std::unordered_map<uint32_t,Copy> efb_images;
 tls_vk_readback_6h::Cache copy_read_cache;uint64_t read_cache_hits=0,read_cache_misses=0;bool readback_optimized=true;
 std::vector<uint8_t> data;unsigned direct=0,legacy=0;uint8_t pixel=17;
 void record_read(void*,uint32_t addr,bool copy,uint32_t& w,uint32_t& h){assert(!p->completed);if(copy){auto i=efb_images.find(addr);if(i==efb_images.end()||!i->second.has_pixels){w=h=0;}else{w=i->second.w;h=i->second.h;}data.assign(size_t(w)*h*4,pixel);}else{w=geometry.width();h=geometry.height();data.assign(size_t(w)*h*8,0);for(size_t i=0;i<size_t(w)*h;++i){data[4*i]=pixel;data[4*i+3]=255;float z=.5f;std::memcpy(data.data()+size_t(w)*h*4+i*4,&z,4);}}}
 template<class Consumer> void consume_read(size_t bytes,Consumer&& c){assert(p->completed&&bytes==data.size());++direct;c(bytes?data.data():nullptr);}
 std::vector<uint8_t> mapped_read(size_t bytes){assert(p->completed&&bytes==data.size());++legacy;return data;}
};
struct NativeGxRenderer {MockPresenter presenter_;struct Impl{std::unique_ptr<MockRaster> raster;};std::unique_ptr<Impl> impl_=std::make_unique<Impl>();NativeGxRenderer(){impl_->raster=std::make_unique<MockRaster>();impl_->raster->p=&presenter_;}
 void read_efb(std::vector<uint32_t>&,std::vector<uint32_t>&);void read_copy(uint32_t,int,int,std::vector<uint8_t>&);};
'''+src[a:b]+r'''
int main(){
 NativeGxRenderer n;auto& r=*n.impl_->raster;std::vector<uint8_t> a,b;
 r.efb_images[100]={true,1,8,8};n.read_copy(100,5,5,a);assert(n.presenter_.calls==1&&n.presenter_.ordered==1&&r.direct==1&&a.size()==100&&a[0]==17&&a[16]==0);
 n.read_copy(100,5,5,b);assert(n.presenter_.calls==1&&r.read_cache_hits==1&&a==b);
 n.read_copy(100,4,4,b);assert(n.presenter_.calls==2&&b.size()==64);
 r.copy_read_cache.invalidate(100);r.pixel=99;n.read_copy(100,5,5,b);assert(n.presenter_.calls==3&&b[0]==99);
 r.efb_images[100].serial=2;r.pixel=55;n.read_copy(100,5,5,b);assert(n.presenter_.calls==4&&b[0]==55);
 r.readback_optimized=false;n.read_copy(100,5,5,a);assert(n.presenter_.calls==5&&n.presenter_.ordered==4&&r.legacy==1&&a==b);
 r.readback_optimized=true;n.read_copy(101,5,5,a);assert(n.presenter_.calls==6&&a==std::vector<uint8_t>(100,0));n.read_copy(101,5,5,a);assert(n.presenter_.calls==7);
 std::vector<uint32_t> argb,z,ref,refz;n.read_efb(argb,z);r.readback_optimized=false;n.read_efb(ref,refz);assert(argb==ref&&z==refz&&argb[0]==0xff370000&&z[0]==8388607);
 puts("PASS: actual read_copy/read_efb bodies: required completion, exact bytes, cache hit skips submission, extent/revision changes miss, same-serial invalidation, missing copies and legacy control");
}
'''
with tempfile.TemporaryDirectory() as t:
 p=Path(t);(p/'test.cpp').write_text(fixture)
 subprocess.run(['g++','-std=c++20','-O1','-g','-fsanitize=address,undefined','-fno-omit-frame-pointer','-no-pie','-I',str(rt),str(p/'test.cpp'),'-o',str(p/'test')],check=True)
 subprocess.run([str(p/'test')],check=True)
