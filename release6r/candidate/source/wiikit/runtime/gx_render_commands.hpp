// The Last Story native Wii GX shared command/state layer (independent implementation).
// No GL, Vulkan, guest memory, or OS dependencies. Single renderer-thread owner.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>
#include <memory>
namespace tls_graphics::shadow { struct Plan; }

namespace tls_gx_shared {
// Stage 8 carries all eight texture bindings, selected TEV texture mask,
// and the Wii BP settings necessary for later per-draw pipeline translation.
struct DrawRange {
    uint32_t first_vertex=0, vertex_count=0;
    uint64_t logical_draw=0; // original native VC_DRAW, across capacity splits
    uint8_t primitive=0, vertex_flags=0, used_maps=0, selected_slot=0, selected_texcoord=0;
    // 0 = untextured; 1 = decoded RGBA; 2 = EFB only (not available yet);
    // 3 = active regular map not present in decoded texture cache.
    uint8_t sample_source=0;
    uint8_t reserved[3]{};
    bool thp_protected=false; // captured in GX FIFO order, not submission order
    uint32_t texture_id=0; // selected decoded game texture, 0 when unresolved
    uint64_t texture_revision=0; // reject stale/inconsistent uploads
    std::array<uint64_t,8> textures{}; // top bit indicates EFB source
    uint32_t bp_depth=0, bp_blend=0, bp_format=0, bp_alpha=0;
    uint32_t bp_gen=0, bp_scissor_tl=0, bp_scissor_br=0, bp_scissor_offset=0;
    uint32_t bp_linepoint=0, line_tex_mask=0, point_tex_mask=0;
    // Actual per-draw TEV program (not one guessed texture stage).
    std::array<uint32_t,16> tev_color{};
    std::array<uint32_t,16> tev_alpha{};
    std::array<uint32_t,8> tev_order{};
    // Full GPU TEV requires these fields: per-stage indirect register and the
    // indirect texture reference, plus all eight TEV samplers (not one slot).
    std::array<uint32_t,16> tev_indirect{};
    uint32_t tev_indirect_ref=0;
    uint8_t tev_required_maps=0;
    std::array<uint8_t,8> tev_map_source{};
    std::array<uint32_t,8> tev_map_texture_id{};
    std::array<uint64_t,8> tev_map_texture_revision{};
    std::array<uint32_t,8> tev_konstsel{};
    std::array<uint32_t,8> tev_registers{}; // last raw BP writes (diagnostic only)
    // GX BP 0xE0-0xE7 write to TWO distinct banks depending on bit 23.
    // A raw-register snapshot alone loses the bank not written most recently.
    std::array<std::array<int32_t,4>,4> tev_color_regs{};
    std::array<std::array<int32_t,4>,4> tev_konst_regs{};
    std::array<uint32_t,8> tev_swap{};
    uint8_t tev_stage_count=0;
    uint8_t tev_indirect_count=0;
    uint16_t reserved_tev=0;
    uint32_t bp_copy_generation=0;
    std::array<uint32_t,8> efb_binding_generation{};
};
// An actual GX BP register 0x52 EFB copy or clear.  The draw/event order
// is preserved so Vulkan doesn't sample a copy of the *future* framebuffer.
struct EfbEvent {
    uint32_t first_vertex=0;
    uint64_t logical_draw=0; // original native VC_DRAW before this copy
    uint32_t destination=0;
    uint32_t serial=0;
    uint32_t copy_word=0;
    uint32_t color_rgba=0;
    uint32_t clear_depth24=0;
    uint16_t x=0,y=0,w=0,h=0;
    uint16_t out_w=0,out_h=0;
    uint8_t to_xfb=0,intensity_format=0,clear_after=0,half_scale=0;
    uint8_t color_write=0,alpha_write=0,depth_write=0,format=0;
    uint8_t source_pixel_format=0; // BP 0x43: original EFB format (depth/RGBA6/RGB8)
    bool thp_protected=false; // native capture: mark before consuming XFB guard
    std::shared_ptr<const tls_graphics::shadow::Plan> shadow_plan; // development capture only
};
struct Texture {
    uint32_t id=0;
    uint16_t width=0,height=0;
    uint8_t levels=1;
    uint64_t revision=0,last_used=0;
    std::vector<uint8_t> rgba; // packed decoded RGBA8 levels, largest to smallest
};
class Stream {
    std::array<uint32_t,256> bp_{};
    std::array<std::array<int32_t,4>,4> tev_color_regs_{};
    std::array<std::array<int32_t,4>,4> tev_konst_regs_{};
    std::array<uint64_t,8> texture_bindings_{};
    std::array<uint32_t,8> efb_binding_generations_{};
    std::unordered_map<uint32_t,uint32_t> efb_copy_generations_;
    uint32_t copy_serial_=0;
    std::unordered_map<uint32_t,Texture> textures_;
    // A GX texture address can be re-uploaded inside the same frame. A draw
    // must sample the version that was current when it was recorded, not the
    // final contents of that address at vkQueueSubmit. Retain displaced
    // decoded RGBA snapshots until the frame has been rendered.
    // Revisions are monotonically unique across this Stream.
    std::unordered_map<uint64_t,Texture> frame_versions_;
    uint64_t clock_=0,revision_=0;
    size_t bytes_=0, frame_version_bytes_=0;
    bool retain_producer_ids_=false;
    // Native mode keeps each producer ID until its explicit FIFO retirement.
    // The producer's lower soft budget normally prevents reaching this hard
    // guard; never silently evict IDs that might still be bound.
    static constexpr size_t NATIVE_CACHE_BYTES=1024ull*1024*1024;
    static constexpr size_t MAX_FRAME_VERSION_BYTES=64u*1024u*1024u;
    void keep_frame_version(Texture&& t);
    void make_room(size_t incoming,uint32_t except);
public:
    static constexpr size_t MAX_CACHE_BYTES=64u*1024u*1024u;
    explicit Stream(bool retain_producer_ids=false) noexcept : retain_producer_ids_(retain_producer_ids) {}
    bool needs_revision_flush(uint32_t id) const noexcept {
        const auto it=textures_.find(id);
        return retain_producer_ids_ && it!=textures_.end() &&
            it->second.rgba.size()>MAX_FRAME_VERSION_BYTES-frame_version_bytes_;
    }
    void bp(uint32_t word) noexcept;
    void bind(uint8_t map,uint64_t reference) noexcept;
    EfbEvent copy_event(uint32_t at_vertex) noexcept;
    uint32_t last_copy_serial() const noexcept {return copy_serial_;}
    // Explicit byte length from a bounded VC_TEXUP record. No guest pointers retained.
    bool upload(uint8_t map,uint32_t id,uint16_t w,uint16_t h,
                const uint8_t* base,size_t bytes,uint8_t levels=1);
    DrawRange range(uint8_t prim,uint8_t flags,uint32_t first,uint32_t count,uint32_t active_maps);
    const Texture* find(uint32_t id) const noexcept;
    const Texture* find_version(uint32_t id,uint64_t revision) const noexcept;
    void release_frame_versions() noexcept;
    // Native bridge calls only after submitting all earlier draw snapshots.
    void retire(uint32_t id);
    size_t retained_frame_bytes() const noexcept {return frame_version_bytes_;}
    size_t cache_bytes() const noexcept {return bytes_;}
    size_t cache_count() const noexcept {return textures_.size();}
    const std::array<uint64_t,8>& texture_bindings() const noexcept {return texture_bindings_;}
    const std::array<uint32_t,256>& bp_snapshot() const noexcept {return bp_;}
};
} // namespace tls_gx_shared
