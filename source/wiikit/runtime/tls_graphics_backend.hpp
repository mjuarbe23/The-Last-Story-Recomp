#pragma once
// Shared WiiKit renderer lifecycle/queue boundary. No graphics API headers.
// This is the first migration boundary, not a complete AbstractGfx resource API.
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace tls_graphics {
enum class Api { OpenGL, Vulkan, Direct3D12 };
inline Api parse_api(std::string_view name) {
    if (name.empty() || name == "opengl" || name == "gl") return Api::OpenGL;
    if (name == "vulkan") return Api::Vulkan;
    if (name == "dx12" || name == "d3d12") return Api::Direct3D12;
    throw std::invalid_argument("Unknown graphics API: " + std::string(name));
}
inline const char* api_name(Api api) {
    switch (api) {
    case Api::OpenGL: return "opengl";
    case Api::Vulkan: return "vulkan";
    case Api::Direct3D12: return "dx12";
    }
    throw std::invalid_argument("Invalid graphics API enum");
}
// Only baseline scale capability is published here. Never infer enhancement
// support from API selection. Low-level resource and effect contracts follow.
struct Capabilities { int max_efb_scale; bool gl_enhancement_path; };
class Backend {
public:
    virtual ~Backend() = default;
    virtual Api api() const noexcept = 0;
    virtual Capabilities capabilities() const noexcept = 0;
    virtual void open(const char* title) = 0;
    virtual void initialize() = 0;
    virtual void poll() = 0;
    virtual void execute_records(const std::vector<uint8_t>& data) = 0;
    // Invoked in queue order. Existing readback handlers own the shared lock
    // and notification, so CPU access and GX completion semantics are retained.
    virtual void readback(uint32_t copy_address) = 0;
    virtual void present_retrace() = 0;
    virtual void finish() = 0;
};
} // namespace tls_graphics
