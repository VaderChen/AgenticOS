#include <metal_stdlib>
using namespace metal;

// FrameSpec、Region 與 OrbRaster 的共用傳輸格式。
struct Frame {
    uint sw, sh, dw, dh, rotation;
    uint red, green, blue, alpha;
    uint bar_height, layer_pixels, layer_rgba;
    uint x, y, w, h;
    uint orb_cx, orb_cy, orb_span, orb_tick, orb_level, orb_left, orb_middle, orb_right;
};

struct GraphicsConstants {
    Frame frame;
    uint4 tile, grid, core;
    uint inputWords, pass, outputWord, outputStride;
};

static uint3 channels(uint value) {
    return uint3(value >> 16u, value >> 8u, value) & 255u;
}
#define uvec3 uint3
#define vec2 float2
#include "../../linux/graphics/shaders/theme-effects.glsl"
#include "../../linux/graphics/shaders/theme-wallpaper.inc"
#undef vec2
#undef uvec3

#define vec2 float2
#define vec3 float3
#include "../../linux/graphics/shaders/voice-orb.glsl"
#undef vec2
#undef vec3

static uint channel(uint value, uint field) {
    uint bits = field & 15u;
    return bits ? (value >> (8u - bits)) << (field >> 4u) : 0u;
}

static uint panel(uint3 rgb, constant Frame &f) {
    uint mode = (f.layer_rgba >> 8u) & 255u;
    if (mode == 1u || mode == 3u) rgb = uint3((54u * rgb.r + 183u * rgb.g + 19u * rgb.b + 128u) >> 8u);
    if (mode == 2u || mode == 3u) rgb = 255u - rgb;
    uint warmth = (f.layer_rgba >> 16u) & 255u;
    rgb.gb = (rgb.gb * (256u - (warmth * uint2(46u, 146u) + 50u) / 100u) + 128u) >> 8u;
    return channel(rgb.r, f.red) | channel(rgb.g, f.green) | channel(rgb.b, f.blue) | channel(255u, f.alpha);
}

static uint sourceAt(device const uint *pixels, uint2 at, constant GraphicsConstants &args) {
    if (!args.tile.z) return pixels[at.y * args.frame.sw + at.x];
    uint2 local = clamp(at, args.tile.xy, args.tile.xy + args.tile.zw - 1u) - args.tile.xy;
    return pixels[local.y * args.tile.z + local.x];
}

static uint videoPixel(uint value, device const uint *video, device const uint *effects,
                       uint videoCount, uint effectCount) {
    uint index = value - 0xfe000000u;
    if (index < videoCount) return video[index];
    index = value - 0xfc000000u;
    return index < effectCount ? effects[index] : value;
}

static uint3 videoColor(uint value, device const uint *video, device const uint *effects,
                        uint videoCount, uint effectCount) {
    return channels(videoPixel(value, video, effects, videoCount, effectCount));
}

static uint3 surface(device const uint *pixels, uint2 at, constant GraphicsConstants &args,
                     device const uint *video, device const uint *effects) {
    uint value = sourceAt(pixels, at, args);
    constant Frame &f = args.frame;
    if (args.grid.y & 0x80000000u) return videoColor(value, video, effects, f.layer_pixels, args.grid.x);
    if ((value >> 24u) == 254u) {
        uint index = (value & 0xffffffu) - ((f.layer_rgba >> 24u) << 16u);
        if (index < f.layer_pixels) {
            uint3 rgb = channels(pixels[args.inputWords - f.layer_pixels + index]);
            return (f.layer_rgba & 1u) ? rgb.bgr : rgb;
        }
    }
    return channels(value);
}

static uint3 desktop(device const uint *pixels, uint2 at, constant GraphicsConstants &args,
                     device const uint *video, device const uint *effects) {
    constant Frame &f = args.frame;
    if (at.y >= f.bar_height) return surface(pixels, at, args, video, effects);
    uint value = sourceAt(pixels, at, args);
    if ((value >> 24u) == 255u) return channels(value);
    uint y = min(f.sh - 1u, f.bar_height + at.y / 4u);
    uint3 left = surface(pixels, uint2(at.x > 5u ? at.x - 5u : 0u, y), args, video, effects);
    uint3 right = surface(pixels, uint2(min(f.sw - 1u, at.x + 5u), y), args, video, effects);
    return min(uint3(255u), channels(value) + ((left + right) / 2u * (255u - (value >> 24u)) + 127u) / 255u);
}

static uint2 desktopExtent(constant Frame &f) {
    return f.rotation == 90u || f.rotation == 270u ? uint2(f.dh, f.dw) : uint2(f.dw, f.dh);
}

// 原尺寸使用像素索引，反向的第一個像素位於尺寸減一。
static uint2 orientPixel(uint2 p, constant Frame &f) {
    switch (f.rotation) {
    case 90u: return uint2(p.y, f.dw - 1u - p.x);
    case 180u: return uint2(f.dw, f.dh) - 1u - p;
    case 270u: return uint2(f.dh - 1u - p.y, p.x);
    default: return p;
    }
}

static float2 orient(float2 center, constant Frame &f) {
    switch (f.rotation) {
    case 90u: return float2(center.y, float(f.dw) - center.x);
    case 180u: return float2(f.dw, f.dh) - center;
    case 270u: return float2(float(f.dh) - center.y, center.x);
    default: return center;
    }
}

static uint3 animatedColor(float2 logical, float2 footprint, constant Frame &f) {
    float scale = 240.0f / float(f.orb_span);
    float2 point = (logical - float2(f.orb_cx, f.orb_cy)) * scale;
    float loud = float(f.orb_level & 255u);
    float time = float(f.orb_tick) * (6.28318530718f / 14080.0f);
    float3 a = orbColor(f.orb_left), b = orbColor(f.orb_middle), c = orbColor(f.orb_right);
    float3 color;
    if (f.orb_level & 256u) {
        const float2 ribbonScale = float2(1.0f, 92.0f / 64.0f);
        float2 sample = point * ribbonScale;
        color = voiceRibbon(sample, loud, time, a, b, c);
    } else {
        color = orbSurface(point, footprint * scale, orbMist(point, loud, time, a, b, c), loud, time, a, b, c);
    }
    return uint3(clamp(color * 255.0f + 0.5f, 0.0f, 255.0f));
}

static int glassCoordinate(int pixel, int span, bool refract) {
    return refract ? clamp(pixel + clamp(10 - pixel, 0, 10) / 3 -
                          clamp(pixel - span + 11, 0, 10) / 3, 0, span - 1) : pixel;
}

static uint3 glassMix(uint3 first, uint3 second, uint weight) {
    ushort w = ushort(weight);
    ushort3 sum = ushort3(first) * (ushort(255) - w) + ushort3(second) * w + ushort(127);
    return uint3((sum + (sum >> 8u) + ushort(1)) >> 8u);
}

static void composeGlass(device const uint *input, device uint *output,
                         device const uint *video, device const uint *effects,
                         constant GraphicsConstants &args, uint2 pixel, uint2 group, uint lane,
                         threadgroup uint3 *grid) {
    constant Frame &f = args.frame;
    const uint step = 8u;
    bool refract = f.orb_tick != 0u;
    uint2 extent = uint2(f.w, f.h);
    uint2 base = group * step;
    // 只有邊緣工作組需要折射座標。中央的 8×8 像素共用四個濾波格點。
    bool edge = refract && (any(base < 10u) || any(base + step - 1u + 10u >= extent));
    uint2 first = group, shape = uint2(2u);
    if (edge) {
        uint2 last = min(base + step - 1u, extent - 1u);
        first = uint2(glassCoordinate(base.x, f.w, true), glassCoordinate(base.y, f.h, true)) / step;
        last = uint2(glassCoordinate(last.x, f.w, true), glassCoordinate(last.y, f.h, true)) / step;
        shape = last - first + 2u;
    }
    if (lane < shape.x * shape.y) {
        uint2 point = edge ? first + uint2(lane % shape.x, lane / shape.x)
                           : group + uint2(lane & 1u, lane >> 1u);
        uint3 sum = uint3(0u);
        for (uint y = 0; y < 3u; ++y)
            for (uint x = 0; x < 3u; ++x) {
                uint value = input[(point.y + y) * f.sw + point.x + x];
                sum += videoColor(value, video, effects, args.grid.x, args.grid.y);
            }
        grid[lane] = themeBackdropTint(sum, channels(f.orb_left), f.orb_level);
    }

    threadgroup_barrier(mem_flags::mem_threadgroup);
    if (any(pixel >= extent)) return;
    uint2 sample = uint2(glassCoordinate(int(pixel.x), int(f.w), edge),
                         glassCoordinate(int(pixel.y), int(f.h), edge));
    uint2 weight = (sample % step) * 32u;
    uint2 origin = sample / step - first;
    uint index = origin.y * shape.x + origin.x;
    uint3 top = glassMix(grid[index], grid[index + 1u], weight.x);
    index += shape.x;
    uint3 bottom = glassMix(grid[index], grid[index + 1u], weight.x);
    uint3 rgb = glassMix(top, bottom, weight.y);
    if (refract) {
        uint seed = (pixel.x + f.orb_cx) * 0x85ebca6bu ^ (pixel.y + f.orb_cy) * 0xc2b2ae35u;
        uint grain = (seed ^ (seed >> 16u)) & 3u;
        if (grain != 1u) rgb = glassMix(rgb, uint3(grain ? 255u : 0u), 3u);
    }
    output[pixel.y * f.w + pixel.x] = (rgb.r << 16u) | (rgb.g << 8u) | rgb.b;
}

kernel void compose_agenticos_glass(device uint *shared [[buffer(0)]],
                                   constant GraphicsConstants &args [[buffer(1)]],
                                   uint2 pixel [[thread_position_in_grid]],
                                   uint2 group [[threadgroup_position_in_grid]],
                                   uint lane [[thread_index_in_threadgroup]]) {
    threadgroup uint3 grid[9];
    composeGlass(shared, shared + args.inputWords, shared, shared, args, pixel, group, lane, grid);
}

kernel void compose_agenticos_video_glass(device const uint *input [[buffer(0)]],
                                         constant GraphicsConstants &args [[buffer(1)]],
                                         device const uint *video [[buffer(2)]],
                                         device uint *effects [[buffer(3)]],
                                         uint2 pixel [[thread_position_in_grid]],
                                         uint2 group [[threadgroup_position_in_grid]],
                                         uint lane [[thread_index_in_threadgroup]]) {
    threadgroup uint3 grid[9];
    composeGlass(input + args.grid.z, effects + args.grid.w, video, effects, args, pixel, group, lane, grid);
}

kernel void compose_agenticos_video_blend(device const uint *input [[buffer(0)]],
                                         constant GraphicsConstants &args [[buffer(1)]],
                                         device const uint *video [[buffer(2)]],
                                         device uint *effects [[buffer(3)]],
                                         uint index [[thread_position_in_grid]]) {
    if (index >= args.frame.w) return;
    uint source = args.grid.z + index * 2u;
    uint3 base = videoColor(input[source], video, effects, args.grid.x, args.grid.y);
    uint tint = input[source + 1u];
    uint3 rgb = glassMix(base, channels(tint), tint >> 24u);
    effects[args.grid.w + index] = (rgb.r << 16u) | (rgb.g << 8u) | rgb.b;
}

// 透光狀態列須取樣背景，色彩濾鏡及不同面板色序須經過轉換。
static bool nativeRGB(constant Frame &f, uint y) {
    return y >= f.bar_height && !(f.layer_rgba & 0x00ffff00u) &&
           f.red == 264u && f.green == 136u && f.blue == 8u && (f.alpha == 392u || !f.alpha);
}

// 一般視窗獨立合成，免去每個像素判斷桌布索引與輸出位置的成本。
kernel void compose_agenticos_native(device uint *shared [[buffer(0)]],
                                     constant GraphicsConstants &args [[buffer(1)]],
                                     device uint *target [[buffer(2)]],
                                     uint2 local [[thread_position_in_grid]]) {
    constant Frame &f = args.frame;
    uint2 position = local + uint2(f.x, f.y);
    uint2 at = orientPixel(position, f);
    device uint *out = args.outputStride ? target + position.y * args.outputStride + position.x :
                                          shared + args.inputWords + local.y * f.w + local.x;
    if (!f.layer_pixels && nativeRGB(f, at.y)) {
        *out = (sourceAt(shared, at, args) & 0xffffffu) | (f.alpha ? 0xff000000u : 0u);
        return;
    }
    *out = panel(desktop(shared, at, args, shared, shared), f);
}

// 原尺寸桌布直接用整數座標。一般輸出緊接輸入區，直寫面板則保留完整列寬與更新原點。
kernel void compose_agenticos_wallpaper_native(device uint *shared [[buffer(0)]],
                                               constant GraphicsConstants &args [[buffer(1)]],
                                               device uint *target [[buffer(2)]],
                                               device const uint *video [[buffer(3)]],
                                               device const uint *effects [[buffer(4)]],
                                               uint2 local [[thread_position_in_grid]]) {
    constant Frame &f = args.frame;
    uint2 position = local + uint2(f.x, f.y);
    uint2 at = orientPixel(position, f);
    device uint *out = args.outputStride ? target + position.y * args.outputStride + position.x :
                                          shared + args.inputWords + local.y * f.w + local.x;
    if (nativeRGB(f, at.y)) {
        uint value = videoPixel(sourceAt(shared, at, args), video, effects, f.layer_pixels, args.grid.x);
        *out = (value & 0xffffffu) | (f.alpha ? 0xff000000u : 0u);
        return;
    }
    *out = panel(desktop(shared, at, args, video, effects), f);
}

// 每組放大 16 × 16 個面板像素。來源步幅至多 0.9，含雙線性濾波的
// 右、下鄰點也能放進 16 × 16。先解析桌布、玻璃與狀態列，再共用結果。
kernel void compose_agenticos_panel(device const uint *shared [[buffer(0)]],
                                    constant GraphicsConstants &args [[buffer(1)]],
                                    device uint *out [[buffer(2)]],
                                    device const uint *video [[buffer(3)]],
                                    device const uint *effects [[buffer(4)]],
                                    uint2 local [[thread_position_in_grid]],
                                    uint2 lane [[thread_position_in_threadgroup]]) {
    constant Frame &f = args.frame;
    uint2 position = local + uint2(f.x, f.y);
    float2 scale = float2(f.sw, f.sh) / float2(desktopExtent(f));
    uint2 limit = uint2(f.sw, f.sh) - 1u;
    // 反向取樣時群組的起點可能落在右下角。補齊的執行緒可超出面板，先以浮點座標裁切。
    float2 base = float2(position - lane);
    float2 a = orient(base + 0.5f, f), b = orient(base + 15.5f, f);
    float2 first = min(a, b) * scale - 0.5f;
    uint2 origin = uint2(clamp(first, float2(0.0f), float2(limit)));
    threadgroup uchar4 colors[16][16];
    // 放大倍率較高時，略過這一組不會使用的來源列、欄。
    float2 last = max(a, b) * scale - 0.5f;
    uint2 extent = min(uint2(16), uint2(clamp(last, float2(0.0f), float2(limit))) - origin + 2u);
    if (all(lane < extent)) {
        uint2 sampleAt = min(origin + lane, limit);
        colors[lane.y][lane.x] = uchar4(uchar3(desktop(shared, sampleAt, args, video, effects)), 0);
    }
    threadgroup_barrier(mem_flags::mem_threadgroup);
    if (any(local >= uint2(f.w, f.h))) return;

    float2 exact;
    // 影片桌布沿用融合乘加。一般視窗切換直寫與讀回時須保留相同的取樣捨入。
    if (!f.rotation && (args.grid.y & 0x80000000u)) {
        exact = clamp((float2(position) + 0.5f) * scale - 0.5f, float2(0.0f), float2(limit));
    } else {
        // desktopPixel 會先用 logical 選取像素。此處也先捨入乘積，避免融合乘加造成一階色差。
        volatile float2 logical = orient(float2(position) + 0.5f, f) * scale;
        exact = clamp(logical - 0.5f, float2(0.0f), float2(limit));
    }
    // 座標落在整數邊界時，限制索引和權重，讓四個鄰點都在已寫入的範圍內。
    uint2 top = clamp(uint2(exact), origin, origin + extent - 2u);
    uint2 at = top - origin;
    float2 weight = saturate(exact - float2(top));
    float3 upper = mix(float3(colors[at.y][at.x].xyz), float3(colors[at.y][at.x+1u].xyz), weight.x);
    float3 lower = mix(float3(colors[at.y+1u][at.x].xyz), float3(colors[at.y+1u][at.x+1u].xyz), weight.x);
    uint3 rgb = uint3(clamp(mix(upper, lower, weight.y) + 0.5f, 0.0f, 255.0f));
    // 直接面板使用全域座標。一般合成寫入來源和圖層之後，區塊內的輸出逐列緊密排列。
    if (args.outputStride) {
        out[position.y * args.outputStride + position.x] = (f.layer_rgba & 0x00ffff00u)
            ? panel(rgb, f) : (rgb.r << 16u) | (rgb.g << 8u) | rgb.b;
    } else {
        out[args.inputWords + local.y * f.w + local.x] = panel(rgb, f);
    }
}

static uint desktopPixel(device const uint *shared, constant GraphicsConstants &args,
                         device const uint *video, device const uint *effects,
                         uint2 local, float2 footprint) {
    constant Frame &f = args.frame;
    float2 logical = orient(float2(local + uint2(f.x, f.y)) + 0.5f, f) * footprint;
    uint2 limit = uint2(f.sw - 1u, f.sh - 1u);
    uint2 at = min(uint2(logical), limit);
    uint3 rgb;
    if (f.orb_span && sourceAt(shared, at, args) == 0xfd070c19u) {
        rgb = animatedColor(logical, footprint, f);
    } else if (f.orb_span || all(footprint >= float2(0.999f))) {
        rgb = desktop(shared, at, args, video, effects);
    } else {
        float2 exact = clamp(logical - 0.5f, float2(0.0f), float2(limit));
        uint2 top = uint2(exact), bottom = min(top + 1u, limit);
        float2 weight = fract(exact);
        float3 upper = mix(float3(desktop(shared, top, args, video, effects)),
                           float3(desktop(shared, uint2(bottom.x, top.y), args, video, effects)), weight.x);
        float3 lower = mix(float3(desktop(shared, uint2(top.x, bottom.y), args, video, effects)),
                           float3(desktop(shared, bottom, args, video, effects)), weight.x);
        rgb = uint3(clamp(mix(upper, lower, weight.y) + 0.5f, 0.0f, 255.0f));
    }
    return panel(rgb, f);
}

// 將各矩形的 8×8 工作群組串成一列，不需派送包圍矩形內的空白區域。
struct DesktopRegion {
    GraphicsConstants args;
    uint first, columns, inputWord, count;
};

// first 在方形派送記錄首群組，在逐像素派送記錄首像素。兩者共用取樣與顏色處理。
inline void composeRegionPixel(device uint *storage, device uint *output, constant DesktopRegion &region, uint2 local) {
    constant Frame &f = region.args.frame;
    uint stride = region.args.outputStride ? region.args.outputStride : f.w;
    uint index = region.args.outputWord + local.y * stride + local.x;
    device const uint *source = storage + region.inputWord;
    // 批次來源已展平圖層，原尺寸視窗沿用單區的整數取樣，狀態列仍須混合背景。
    uint2 extent = desktopExtent(f);
    if (all(uint2(f.sw, f.sh) == extent)) {
        uint2 at = orientPixel(local + uint2(f.x, f.y), f);
        if (nativeRGB(f, at.y)) {
            output[index] = (sourceAt(source, at, region.args) & 0xffffffu) | (f.alpha ? 0xff000000u : 0u);
            return;
        }
    }
    float2 footprint = float2(f.sw, f.sh) / float2(extent);
    output[index] = desktopPixel(source, region.args, storage, storage, local, footprint);
}

kernel void compose_agenticos_regions(device uint *storage [[buffer(0)]],
                                      constant DesktopRegion *regions [[buffer(1)]],
                                      device uint *output [[buffer(2)]],
                                      uint2 groupID [[threadgroup_position_in_grid]],
                                      uint2 lane [[thread_position_in_threadgroup]]) {
    uint group = groupID.x;
    uint i = 0;
    while (i + 1 < regions[0].count && group >= regions[i+1].first) ++i;
    constant DesktopRegion &region = regions[i];
    constant Frame &f = region.args.frame;
    uint offset = group - region.first;
    uint2 local = uint2(offset % region.columns, offset / region.columns) * 8u + lane;
    if (any(local >= uint2(f.w, f.h))) return;
    composeRegionPixel(storage, output, region, local);
}

kernel void compose_agenticos_region_pixels(device uint *storage [[buffer(0)]],
                                             constant DesktopRegion *regions [[buffer(1)]],
                                             device uint *output [[buffer(2)]],
                                             uint pixel [[thread_position_in_grid]]) {
    uint i = 0;
    while (i + 1 < regions[0].count && pixel >= regions[i+1].first) ++i;
    constant DesktopRegion &region = regions[i];
    uint offset = pixel - region.first;
    uint width = region.args.frame.w;
    composeRegionPixel(storage, output, region, uint2(offset % width, offset / width));
}

kernel void compose_agenticos(device uint *shared [[buffer(0)]], constant GraphicsConstants &args [[buffer(1)]],
                              device uint *fine [[buffer(2)]],
                              device const uint *video [[buffer(3)]], device const uint *effects [[buffer(4)]],
                              uint2 local [[thread_position_in_grid]],
                              uint2 lane [[thread_position_in_threadgroup]]) {
    constant Frame &f = args.frame;
    uint stride = args.outputStride ? args.outputStride : f.w;
    device uint *out = args.outputStride ? fine + f.y * stride + f.x :
                      args.outputWord ? fine + args.outputWord : shared + args.inputWords;
    if ((f.layer_rgba & THEME_WALLPAPER_FLAG) != 0u) {
        if (any(local >= uint2(f.w,f.h))) return;
        float2 uv = float2(local)/float2(f.w-1u,f.h-1u);
        float phase = float(f.orb_tick)*(6.28318530718f/float(THEME_WALLPAPER_PERIOD));
        out[local.y*f.w+local.x] =
            themeWallpaper(uv.x,uv.y,f.orb_level,sin(phase),sin(phase+1.57079632679f),
                           f.orb_left,f.orb_middle,f.orb_right);
        return;
    }
    if ((f.layer_rgba & THEME_SHADOW_FLAG) != 0u) {
        if (any(local >= uint2(f.w,f.h))) return;
        out[local.y*f.w+local.x]=themeShadowAlpha(float2(local),f.orb_level);
        return;
    }
    if ((f.layer_rgba & THEME_BACKDROP_FLAG) != 0u) {
        if (any(local >= uint2(f.w,f.h))) return;
        uint3 sum = uint3(0u);
        for (uint dy=0u; dy<3u; ++dy)
            for (uint dx=0u; dx<3u; ++dx)
                sum += channels(sourceAt(shared,local+uint2(dx,dy),args));
        uint3 rgb=themeBackdropTint(sum,channels(f.orb_left),f.orb_level);
        out[local.y*f.w+local.x]=(rgb.r<<16u)|(rgb.g<<8u)|rgb.b;
        return;
    }
    bool quarter = f.rotation == 90u || f.rotation == 270u;
    float2 footprint = float2(f.sw, f.sh) / float2(desktopExtent(f));
    // 每組最多八個邏輯欄，同欄各列共用兩個抗鋸齒樣本的相位、色彩與光帶寬度。
    threadgroup RibbonColumn columns[8][2];
    if ((args.pass == 3u || args.pass == 0u) && f.orb_span && (f.orb_level & 256u)) {
        float2 logical = orient(float2(local + uint2(f.x, f.y)) + 0.5f, f) * footprint;
        float scale = 240.0f / float(f.orb_span);
        float2 ribbonScale = float2(1.0f, 92.0f / 64.0f);
        float2 point = (logical - float2(f.orb_cx, f.orb_cy)) * scale * ribbonScale;
        float2 offset = footprint * scale * ribbonScale * float2(0.125f, 0.25f);
        float3 a = orbColor(f.orb_left), c = orbColor(f.orb_right);
        uint column = quarter ? lane.y : lane.x;
        if ((quarter ? lane.x : lane.y) == 0u) {
            float loud = float(f.orb_level & 255u);
            float time = float(f.orb_tick) * (6.28318530718f / 14080.0f);
            float3 b = orbColor(f.orb_middle);
            columns[column][0] = ribbonColumn(point.x - offset.x, loud, time, a, b, c);
            columns[column][1] = ribbonColumn(point.x + offset.x, loud, time, a, b, c);
        }
        threadgroup_barrier(mem_flags::mem_threadgroup);
        if (any(local >= uint2(f.w, f.h))) return;
        uint2 at = min(uint2(logical), uint2(f.sw - 1u, f.sh - 1u));
        uint3 rgb;
        if (args.pass == 3u || sourceAt(shared, at, args) == 0xfd070c19u) {
            float3 color = (ribbonLight(point.y - offset.y, columns[column][0], a, c) +
                            ribbonLight(point.y + offset.y, columns[column][1], a, c)) * 0.5f;
            rgb = uint3(clamp(color * 255.0f + 0.5f, 0.0f, 255.0f));
        } else {
            rgb = desktop(shared, at, args, video, effects);
        }
        (args.pass == 3u ? fine : out)[local.y * stride + local.x] = panel(rgb, f);
        return;
    }
    if (args.pass) {
        bool detail = args.pass == 2u;
        uint4 region = detail ? args.core : args.grid;
        if (any(local >= region.zw)) return;
        uint2 at = region.xy + local * (detail ? 1u : 4u);
        uint index = local.y * region.z + local.x + (detail ? args.grid.z * args.grid.w : 0u);
        out[index] = panel(animatedColor(orient(float2(at) + 0.5f, f) * footprint, footprint, f), f);
        return;
    }
    if (any(local >= uint2(f.w, f.h))) return;
    out[local.y * stride + local.x] = desktopPixel(shared, args, video, effects, local, footprint);
}

struct SceneVertex {
    packed_float3 position;
    uchar4 color;
};

struct SceneFragment {
    float4 position [[position]];
    float4 color;
};

vertex SceneFragment agenticos_scene_vertex(device const SceneVertex *vertices [[buffer(0)]],
                                            uint index [[vertex_id]]) {
    SceneVertex value = vertices[index];
    // Vulkan 與 Metal 的 viewport Y 軸方向不同。
    return { float4(value.position.x, -value.position.y, value.position.z, 1.0f), float4(value.color) / 255.0f };
}

fragment float4 agenticos_scene_fragment(SceneFragment value [[stage_in]]) {
    return value.color;
}
