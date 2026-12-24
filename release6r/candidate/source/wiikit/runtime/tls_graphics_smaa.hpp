#pragma once
#include <string>
#include "tls_smaa_vendor.hpp"
namespace tls_graphics::utility {
// The exact reference SMAA algorithm is loaded from the upstream SMAA.hlsl
// (SMAA_GLSL_4 + SMAA_PRESET_HIGH), not a custom imitation.
inline std::string tls_smaa_source(const char* wrapper) {
    // All three passes sample a full-resolution texture at binding 0.
    // The source texture for each pass has the same pixel dimensions.
    std::string text =
        "#version 450 core\n"
        "#define SMAA_GLSL_4\n"
        "#define SMAA_PRESET_HIGH\n"
        "#define SMAA_RT_METRICS vec4(1.0 / vec2(textureSize(u_tex0, 0)), vec2(textureSize(u_tex0, 0)))\n"
        "#define SMAA_INCLUDE_VS 1\n"
        "#define SMAA_INCLUDE_PS 1\n"
        "layout(binding=0) uniform sampler2D u_tex0;\n";
    text += tls_smaa_vendor::shader;
    text += wrapper;
    return text;
}

inline constexpr const char* TLS_SMAA_EDGE_WRAP = R"TLSWRAP(
layout(location=0) out vec4 o_color;
void main() {
    vec2 uv = gl_FragCoord.xy / vec2(textureSize(u_tex0, 0));
    vec4 offsets[3];
    SMAAEdgeDetectionVS(uv, offsets);
    vec2 edges = SMAAColorEdgeDetectionPS(uv, offsets, u_tex0);
    o_color = vec4(edges, 0.0, 1.0);
}
)TLSWRAP";
inline constexpr const char* TLS_SMAA_WEIGHT_WRAP = R"TLSWRAP(
layout(binding=1) uniform sampler2D u_area;
layout(binding=2) uniform sampler2D u_search;
layout(location=0) out vec4 o_color;
void main() {
    vec2 uv = gl_FragCoord.xy / vec2(textureSize(u_tex0, 0));
    vec2 pixel_coord;
    vec4 offsets[3];
    SMAABlendingWeightCalculationVS(uv, pixel_coord, offsets);
    o_color = SMAABlendingWeightCalculationPS(uv, pixel_coord, offsets,
             u_tex0, u_area, u_search, vec4(0.0));
}
)TLSWRAP";
inline constexpr const char* TLS_SMAA_BLEND_WRAP = R"TLSWRAP(
layout(binding=1) uniform sampler2D u_blend;
layout(location=0) out vec4 o_color;
void main() {
    vec2 uv = gl_FragCoord.xy / vec2(textureSize(u_tex0, 0));
    vec4 offsets;
    SMAANeighborhoodBlendingVS(uv, offsets);
    o_color = SMAANeighborhoodBlendingPS(uv, offsets, u_tex0, u_blend);
}
)TLSWRAP";

}
