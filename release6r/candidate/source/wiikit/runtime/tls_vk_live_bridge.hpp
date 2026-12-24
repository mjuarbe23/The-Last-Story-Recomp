// TLS Vulkan experimental live GX bridge. Development only.
// Vulkan holds an offscreen-capable logical device; OpenGL remains the presenter.
// This interface runs ONLY on the video/render thread and never reads guest RAM.
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

#ifdef TLS_NATIVE_VULKAN
struct SDL_Window;
#endif
namespace tls_vk_live {
#ifdef TLS_NATIVE_VULKAN
SDL_Window* start_native(const char*,int,int,bool,bool,bool,int scale=1);
void native_flush(bool wait=false);
void native_mark_thp_frame();
void native_shadow_key(bool toggle);
void native_ssao_key(bool shift,bool diagnostic);
const char* native_ssao_status();
void native_present(uint32_t address,uint32_t lines);
void native_read_efb(std::vector<uint32_t>&,std::vector<uint32_t>&);
void native_read_copy(uint32_t,int,int,std::vector<uint8_t>&);
#endif
void start();
void finish();
void toggle_preview(); // F10 switches the visual screen source
bool preview_rgba(const uint8_t*& data,uint64_t& serial);
bool active();
void bp(uint32_t regword);
void xf(uint16_t address, uint16_t count, const uint8_t* words);
void texup(uint8_t map, uint32_t id, uint16_t w, uint16_t h, uint8_t levels,
           const uint8_t* base_level, size_t payload_bytes); // native: entire mip chain; diagnostic: base only
void texefb(uint8_t map, uint32_t address);
void texbind(uint8_t map, uint32_t id);
void texretire(uint32_t id);
void draw(uint8_t primitive, uint8_t flags, const uint8_t* pieces, uint32_t count,
          uint32_t active_texture_maps);
void frame();
}
