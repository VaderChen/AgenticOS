#include <metal_stdlib>
using namespace metal;

struct DesktopVertex {
    float4 position [[position]];
    float2 uv;
};

vertex DesktopVertex desktop_vertex(uint id [[vertex_id]]) {
    // 單一三角形覆蓋整個視埠，避免兩個三角形共用斜邊的額外片段。
    const float2 uv = 2.0f * float2(float(id & 1), float(id >> 1));
    const float2 position = float2(uv.x * 2 - 1, 1 - uv.y * 2);
    return {float4(position, 0, 1), uv};
}

fragment half4 desktop_fragment(DesktopVertex in [[stage_in]], texture2d<half> framebuffer [[texture(0)]],
                                sampler filter [[sampler(0)]]) {
    return half4(framebuffer.sample(filter, in.uv).rgb, 1);
}

// 大幅縮小時把輸出像素分成四區，線性取樣可涵蓋最多 4 × 4 個來源像素。
// 取樣距離由視埠決定，不需要額外的中繼貼圖或逐幀上傳縮放參數。
fragment half4 desktop_downsample(DesktopVertex in [[stage_in]], texture2d<half> framebuffer [[texture(0)]],
                                  sampler filter [[sampler(0)]]) {
    const float2 step = float2(dfdx(in.uv.x), dfdy(in.uv.y)) * 0.25f;
    const float2 other = float2(step.x, -step.y);
    const half3 a = framebuffer.sample(filter, in.uv - step).rgb + framebuffer.sample(filter, in.uv + step).rgb;
    const half3 b = framebuffer.sample(filter, in.uv - other).rgb + framebuffer.sample(filter, in.uv + other).rgb;
    return half4((a + b) * 0.25h, 1);
}

// 影片桌布已縮放為緊密排列的 BGRA，每個執行緒跨步比對一組像素。
// 同一 SIMD 群組發現任一差異即可停止，CPU 只讀取一個旗標。
kernel void wallpaper_changed(device const uint *current [[buffer(0)]],
                              device const uint *previous [[buffer(1)]],
                              device atomic_uint *changed [[buffer(2)]],
                              constant uint &count [[buffer(3)]],
                              uint index [[thread_position_in_grid]],
                              uint stride [[threads_per_grid]],
                              uint lane [[thread_index_in_simdgroup]]) {
    for (uint start = 0; start < count; start += stride) {
        const uint i = start + index;
        if (simd_any(i < count && current[i] != previous[i])) {
            if (lane == 0) atomic_store_explicit(changed, 1u, memory_order_relaxed);
            return;
        }
    }
}

struct SnapshotLayout {
    uint width, stride, groups, mode, height, sourceStride, slotBit;
};

// 以一次無號乘法混合四個位元組，只保留最高八位。取樣相同仍需核對實際像素。
inline uchar2 snapshot_samples(uint2 pixels) {
    return uchar2((pixels * 0x01030507u) >> 24);
}

// 一個 SIMD 群組檢查同一列的一段像素。CPU 只讀取每段的變動旗標。
kernel void desktop_snapshot(device const uint *source [[buffer(0)]],
                             device const uint *previous [[buffer(1)]],
                             device uint *target [[buffer(2)]],
                             device uchar *synced [[buffer(3)]],
                             constant SnapshotLayout &layout [[buffer(4)]],
                             uint2 group [[threadgroup_position_in_grid]],
                             uint2 position [[thread_position_in_grid]],
                             uint lane [[thread_index_in_simdgroup]],
                             uint lanes [[threads_per_simdgroup]]) {
    if (position.y >= layout.height) return;
    const uint base = group.x * lanes * 4;
    const uint first = base + lane;
    const bool full = base + lanes * 4 <= layout.width;
    const uint block = position.y * layout.groups + group.x;
    // 每段一個位元組。兩組三槽遮罩共六位，另兩位表示本幀有變動及取樣有效。
    const uint changedBit = 0x08u;
    // 首張與 FIFO 畫格必定發布，只複製有效像素並保留列尾填充。
    if (layout.mode == 2) {
        for (uint step = 0; step < 4; ++step) {
            const uint x = first + step * lanes;
            if (full || x < layout.width)
                target[position.y * layout.stride + x] = source[position.y * layout.sourceStride + x];
        }
        if (lane == 0) synced[block] = uchar(layout.slotBit * 0x11u);
        return;
    }
    // 只有 lane 0 存取遮罩，避免不同執行緒同時讀寫同一個位元組。
    const uint valid = layout.mode == 0 ? 0u : simd_broadcast_first(lane == 0 ? uint(synced[block]) : 0u);
    const uint dst = position.y * layout.stride;
    const uint src = position.y * layout.sourceStride;
    // 一個位元組容納兩組三槽遮罩，分別追蹤前後各兩批像素。
    const uint slot = layout.slotBit * 0x11u;
    const bool restoreFirst = layout.mode != 0 && !(valid & layout.slotBit);
    const bool restoreLast = layout.mode != 0 && !(valid & (layout.slotBit << 4));
    // 每半段首像素的混合取樣不同即可證明該半段有變動。相同時仍逐像素比對。
    // 只有 lane 0 讀寫快取。遮罩最高位表示取樣有效，CPU 接手時會一起清除。
    device uchar2 *samples = (device uchar2 *)(synced + ((layout.groups * layout.height + 1u) & ~1u));
    if (full && restoreFirst && restoreLast && (valid & 0x80u)) {
        bool changedBoth = false;
        if (lane == 0) {
            const uchar2 now = snapshot_samples(uint2(source[src + base], source[src + base + 2 * lanes]));
            changedBoth = all(now != samples[block]);
            if (changedBoth) samples[block] = now;
        }
        if (simd_broadcast_first(uint(changedBoth))) {
            for (uint step = 0; step < 4; ++step) {
                const uint x = first + step * lanes;
                target[dst + x] = source[src + x];
            }
            if (lane == 0) {
                synced[block] = uchar(slot | changedBit | 0x80u);
            }
            return;
        }
    }
    bool front = false, back = false;
    uint2 heads = 0;
    // 完整區段沒有列尾遮罩，先發出四批互不相依的讀取。
    if (full) {
        const uint a = first, b = a + lanes, c = b + lanes, d = c + lanes;
        const uint4 pixels = uint4(source[src + a], source[src + b], source[src + c], source[src + d]);
        const uint4 prior = uint4(previous[dst + a], previous[dst + b], previous[dst + c], previous[dst + d]);
        heads = pixels.xz;
        const bool4 delta = pixels != prior;
        if (restoreFirst || delta.x) target[dst + a] = pixels.x;
        if (restoreFirst || delta.y) target[dst + b] = pixels.y;
        if (restoreLast || delta.z) target[dst + c] = pixels.z;
        if (restoreLast || delta.w) target[dst + d] = pixels.w;
        front = any(delta.xy);
        back = any(delta.zw);
    } else {
        for (uint step = 0; step < 2; ++step) {
            const uint x = first + step * lanes;
            if (x < layout.width) {
                const uint pixel = source[src + x];
                const bool differs = previous[dst + x] != pixel;
                if (differs || restoreFirst) target[dst + x] = pixel;
                front |= differs;
            }
            const uint z = x + 2 * lanes;
            if (z < layout.width) {
                const uint pixel = source[src + z];
                const bool differs = previous[dst + z] != pixel;
                if (differs || restoreLast) target[dst + z] = pixel;
                back |= differs;
            }
        }
    }
    const uint dirty = (simd_any(front) ? 7u : 0u) | (simd_any(back) ? 0x70u : 0u);
    if (lane == 0) {
        const uint old = layout.mode == 0 ? uint(synced[block]) : valid;
        if (dirty || restoreFirst || restoreLast) {
            if (full && (dirty || !(old & 0x80u))) {
                samples[block] = snapshot_samples(heads);
            }
            synced[block] = uchar((old & ~(dirty | changedBit)) | slot |
                                  (dirty ? changedBit : 0u) | (full ? 0x80u : 0u));
        } else if (old & changedBit) {
            // 靜止區段只在變動後的第一幀清除旗標，後續不再寫入。
            synced[block] = uchar(old & ~changedBit);
        }
    }
}
