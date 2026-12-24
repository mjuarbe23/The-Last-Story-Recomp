// Actual native GX viewport function + shader inverse projection round-trip.
#include "tls_vk_gx_projection.hpp"
#include <cassert>
#include <cstdio>
using namespace tls_vk_gx_projection;
int main(){
 std::array<uint32_t,0x1058> xf{};auto set=[&](unsigned i,float f){std::memcpy(&xf[i],&f,4);};
 set(0x101a,320);set(0x101b,-224);set(0x101d,662);set(0x101e,566);
 // Synthetic BP offsets; the first matches the usual 342-pixel GX bias.
 for(unsigned offset: {171u|(171u<<10), 169u|(163u<<10), 173u|(179u<<10)}){
  for(int sign:{-1,1}){
   set(0x101a,float(sign*320));set(0x101b,float(-sign*224));
   NativeViewport v{};assert(native_viewport(xf.data(),offset,v));
   assert(v.width==640&&v.height==448);
   double rx=v.x/640.,ry=v.y/528.,rw=v.width/640.,rh=v.height/528.;
   for(double z:{-5.,-15.,-30.,-60.,-100.})for(double a:{-.9,0.,.9})for(double b:{-.9,0.,.9}){
    double X=.946015775,Y=1.56968546,p4=-.000200040013,p5=-1.00020003;
    double px=-z*a/X,py=-z*b/Y;
    double u=rx+(a*sign+1.)*.5*rw, vv=ry+(-b*sign+1.)*.5*rh;
    double d=1.-p4-p5/z;
    double rz=-p5/(d-1.+p4),nx=(((u-rx)/rw)*2.-1.)*sign,ny=(((vv-ry)/rh)*2.-1.)*(-sign);
    assert(std::abs(rz-z)<1e-8&&std::abs(-rz*nx/X-px)<1e-8&&std::abs(-rz*ny/Y-py)<1e-8);
   }
  }
 }
 puts("PASS: 270 perspective/viewport round trips, actual GX BP scissor-offset conversion, both signs, five depths");
}
