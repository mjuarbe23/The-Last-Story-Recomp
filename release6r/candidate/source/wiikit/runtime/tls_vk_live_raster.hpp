#pragma once
// One-shot, in-process Vulkan offscreen replay of a bounded live GX draw.
// No loader, driver, OS, OpenGL, or save modifications. OpenGL remains visible.
#include <cstdint>
#include <cstddef>
#include <array>
#include <string>
#include <vector>
#include "gx_render_commands.hpp"
#include "tls_vk_tev_capture.hpp"
namespace tls_vk_live_raster {
void set_queue_family(uint32_t family);
struct Result {
    bool ok=false; uint32_t vertices=0; uint32_t nonzero_pixels=0;
    uint32_t gx_draw_ranges=0, real_texture_draws=0, gpu_texture_uploads=0;
    uint32_t skipped_efb_draws=0, skipped_missing_draws=0, untextured_draws=0;
    uint32_t alpha_tested_draws=0, blend_variants_created=0;
    uint32_t skipped_color_mask_draws=0, skipped_unsupported_logic_draws=0;
    uint32_t skipped_blend_pipeline_draws=0;
    uint32_t efb_color_copies=0,efb_sample_draws=0;
    uint32_t efb_unsupported_copies=0,efb_clear_events=0;
    uint32_t depth_tested_draws=0,depth_clear_events=0;
    uint32_t xfb_copies=0,xfb_invalid_copies=0,xfb_cropped_previews=0;
    uint32_t deferred_alpha_only_clears=0;
    uint32_t efb_reallocated_targets=0,efb_historic_samples=0;
    // Stage15 CPU snapshot diagnostics. NOT GPU TEV execution counters.
    uint32_t tev_profiles_captured=0,tev_profiles_unknown=0;
    uint32_t tev_missing_texture_draws=0,tev_xf_snapshots=0;
    uint32_t tev_gpu_draws=0,tev_gpu_skipped_draws=0;
    // Detailed TEV descriptor rejection counters indexed by DescFailure.
    // Index 0 is reserved for None. Separate pipeline skips are also tracked.
    std::array<uint32_t,9> tev_descriptor_rejections{};
    uint32_t tev_pipeline_rejections=0;
    uint32_t empty_scissor_draws=0,invalid_viewport_draws=0;
    uint32_t native_viewport_draws=0,nonfull_viewport_draws=0;
    uint32_t unavailable_cpu_texture_versions=0;
    uint32_t bloom_overrides=0,dof_snapshots=0,dof_overrides=0;
    uint64_t checksum=0; std::string message;
};
Result execute(void* instance, void* physical, void* device, void* queue,
               void*(*get_instance_proc)(void*,const char*),
               const std::vector<float>& xyuv,
               const std::string& output_ppm);
}

namespace tls_vk_live_raster {
// In-game experimental whole-frame raster path. The Vulkan GPU draws actual
// projected GX triangles. Return RGBA pixels for the temporary GL screen blit.
// This is not a complete independent Vulkan presentation or TEV renderer.
Result render_live_frame(void* instance, void* physical, void* device, void* queue,
               void*(*get_instance_proc)(void*,const char*),
               const std::vector<float>& xyuv,
               const std::vector<tls_gx_shared::DrawRange>& ranges,
               const tls_gx_shared::Stream& gx_state,
               const std::vector<tls_gx_shared::EfbEvent>& efb_events,
               const std::vector<GVtx>& raw_gx_vertices,
               const std::vector<tls_vk_tev::DrawState>& tev_states,
               std::vector<uint8_t>& rgba);
void shutdown_live_frame(); // Must precede vkDestroyDevice.

} // namespace tls_vk_live_raster
