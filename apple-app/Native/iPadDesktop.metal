#include <metal_stdlib>
using namespace metal;

struct DesktopVertex {
    float4 position [[position]];
    float2 uv;
};

vertex DesktopVertex desktop_vertex(uint id [[vertex_id]], constant float2 &extent [[buffer(0)]]) {
    const float2 uv = float2(float(id & 1), float(id >> 1));
    const float2 position = float2(uv.x * 2 - 1, 1 - uv.y * 2) * extent;
    return {float4(position, 0, 1), uv};
}

fragment half4 desktop_fragment(DesktopVertex in [[stage_in]], texture2d<half> framebuffer [[texture(0)]]) {
    constexpr sampler filter(coord::normalized, address::clamp_to_edge, filter::linear);
    return half4(framebuffer.sample(filter, in.uv).rgb, 1);
}

struct SnapshotLayout {
    uint width, stride, groups, mode, height, sourceStride;
};

// 一個 SIMD 群組檢查同一列的一段像素。CPU 只讀取每段的變動旗標。
kernel void desktop_snapshot(device const uint *source [[buffer(0)]],
                             device const uint *previous [[buffer(1)]],
                             device uint *target [[buffer(2)]],
                             device uchar *changes [[buffer(3)]],
                             constant SnapshotLayout &layout [[buffer(4)]],
                             uint2 group [[threadgroup_position_in_grid]],
                             uint2 position [[thread_position_in_grid]],
                             uint lane [[thread_index_in_simdgroup]],
                             uint lanes [[threads_per_simdgroup]]) {
    if (position.y >= layout.height) return;
    const uint first = group.x * lanes * 8 + lane;
    // 首張與 FIFO 畫格必定發布，只複製有效像素並保留列尾填充。
    if (layout.mode == 2) {
        for (uint step = 0; step < 8; ++step) {
            const uint x = first + step * lanes;
            if (x < layout.width)
                target[position.y * layout.stride + x] = source[position.y * layout.sourceStride + x];
        }
        return;
    }
    bool changed = false;
    for (uint step = 0; step < 8; ++step) {
        const uint x = first + step * lanes;
        if (x < layout.width) {
            const uint index = position.y * layout.stride + x;
            const uint pixel = source[position.y * layout.sourceStride + x];
            const bool differs = previous[index] != pixel;
            if (differs || layout.mode != 0) target[index] = pixel;
            changed |= differs;
        }
    }
    bool anyChanged = simd_any(changed);
    if (lane == 0) changes[position.y * layout.groups + group.x] = uchar(anyChanged);
}
