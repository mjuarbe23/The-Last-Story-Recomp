// A GPU-independent route from WiiKit's decoded GX stream to Vulkan.
// Not yet wired into video_run(): SDL3 Vulkan WSI and native presentation
// must be implemented before this replaces the OpenGL-owned dispatch loop.
#include "tls_vk_gx_record_player.hpp"
#include "tls_vk_live_bridge.hpp"
#include <stdexcept>
namespace tls_vk_record_player {
namespace {
struct VulkanSink {
  Hooks hooks;
  void bp(uint32_t word) { tls_vk_live::bp(word); }
  void xf(uint16_t a,uint16_t n,const uint8_t* data) { tls_vk_live::xf(a,n,data); }
  void draw(uint8_t prim,uint8_t flags,const uint8_t* data,uint32_t pieces,uint32_t used) {
    tls_vk_live::draw(prim,flags,data,pieces,used);
  }
  void texup(uint8_t map,uint32_t id,uint16_t w,uint16_t h,uint8_t levels,
             const uint8_t* base,size_t bytes) {
    tls_vk_live::texup(map,id,w,h,levels,base,bytes);
  }
  void texbind(uint8_t map,uint32_t id) { tls_vk_live::texbind(map,id); }
  void texretire(uint32_t id) { tls_vk_live::texretire(id); }
  void texefb(uint8_t map,uint32_t address) { tls_vk_live::texefb(map,address); }
  void frame() { tls_vk_live::frame(); }
  void thp_frame() { if(hooks.on_thp_frame)hooks.on_thp_frame(); }
  void draw_done() { if(hooks.on_draw_done)hooks.on_draw_done(); }
};
}
tls_gx_record::Stats Player::replay(const std::vector<uint8_t>& bytes,Hooks hooks) {
  if(!hooks.on_draw_done || !hooks.on_thp_frame)
    throw std::logic_error("native GX player requires WiiKit completion/THP hooks");
  VulkanSink sink{hooks};
  return decoder_.replay(bytes,sink);
}
} // namespace tls_vk_record_player
