#pragma once
#include "tls_vk_native_presenter.hpp"
#include "tls_vk_live_raster.hpp"
#include <memory>
namespace tls_vk_native {
// Isolated source integration. The caller owns SDL init/events and WiiKit
// record dispatch. No OpenGL context, no diagnostic device or CPU pixels.
class NativeGxRenderer final {
 public:
  NativeGxRenderer();
  ~NativeGxRenderer() noexcept;
  NativeGxRenderer(const NativeGxRenderer&)=delete;
  NativeGxRenderer& operator=(const NativeGxRenderer&)=delete;
  void open(const char*,int,int,bool,bool,bool,int scale=1);
  void close() noexcept;
  void present(uint32_t address,uint32_t lines);
  void ssao_key(bool shift,bool diagnostic);
  const char* ssao_status() const noexcept;
  void wait(){presenter_.wait_for_work();}
  void read_efb(std::vector<uint32_t>&,std::vector<uint32_t>&);
  void read_copy(uint32_t,int,int,std::vector<uint8_t>&);
  SDL_Window* window() const noexcept {return presenter_.surface().window();}
  GVtx* begin_vertex_stream();
  tls_vk_live_raster::Result frame(const std::vector<float>&,
    const std::vector<tls_gx_shared::DrawRange>&,const tls_gx_shared::Stream&,
    const std::vector<tls_gx_shared::EfbEvent>&,const std::vector<GVtx>&,
    const std::vector<tls_vk_tev::DrawState>&,bool wait,const std::vector<uint32_t>& indices,size_t direct_vertices=0);
 private:
  NativePresenter presenter_;
  struct Impl;
  std::unique_ptr<Impl> impl_;
};
}
