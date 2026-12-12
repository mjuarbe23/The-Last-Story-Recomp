#pragma once
#include "video.h"
#include "tls_gx_record_dispatch.hpp"
#include <vector>
namespace tls_vk_record_player {
// Render thread only. This consumes the same decoded WiiKit GX records that
// video.cpp::exec currently feeds to OpenGL. on_draw_done must signal the
// existing GX completion path; on_thp_frame retains the game's THP hooks.
struct Hooks { void (*on_draw_done)()=nullptr; void (*on_thp_frame)()=nullptr; };
class Player {
  tls_gx_record::Decoder decoder_;
 public:
  tls_gx_record::Stats replay(const std::vector<uint8_t>& bytes, Hooks hooks);
};
}
