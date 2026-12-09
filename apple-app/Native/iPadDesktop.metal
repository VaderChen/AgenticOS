#include <metal_stdlib>
using namespace metal;

struct DesktopVertex {
    float4 position [[position]];
    float2 uv;
};

vertex DesktopVertex desktop_vertex(uint id [[vertex_id]]) {
    const float2 uv = float2(float((id << 1) & 2), float(id & 2));
    return {float4(uv.x * 2 - 1, 1 - uv.y * 2, 0, 1), uv};
}

fragment half4 desktop_fragment(DesktopVertex in [[stage_in]], texture2d<half> framebuffer [[texture(0)]]) {
    constexpr sampler filter(coord::normalized, address::clamp_to_edge, filter::linear);
    return half4(framebuffer.sample(filter, in.uv).rgb, 1);
}
