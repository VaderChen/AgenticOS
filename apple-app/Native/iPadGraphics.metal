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
    uint inputWords, pass, outputWord;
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

static uint3 surface(device const uint *pixels, uint2 at, constant GraphicsConstants &args) {
    uint value = sourceAt(pixels, at, args);
    constant Frame &f = args.frame;
    if ((value >> 24u) == 254u) {
        uint index = (value & 0xffffffu) - ((f.layer_rgba >> 24u) << 16u);
        if (index < f.layer_pixels) {
            uint3 rgb = channels(pixels[args.inputWords - f.layer_pixels + index]);
            return (f.layer_rgba & 1u) ? rgb.bgr : rgb;
        }
    }
    return channels(value);
}

static uint3 desktop(device const uint *pixels, uint2 at, constant GraphicsConstants &args) {
    constant Frame &f = args.frame;
    if (at.y >= f.bar_height) return surface(pixels, at, args);
    uint y = min(f.sh - 1u, f.bar_height + at.y / 4u);
    uint3 left = surface(pixels, uint2(at.x > 5u ? at.x - 5u : 0u, y), args);
    uint3 right = surface(pixels, uint2(min(f.sw - 1u, at.x + 5u), y), args);
    uint value = sourceAt(pixels, at, args);
    return min(uint3(255u), channels(value) + ((left + right) / 2u * (255u - (value >> 24u)) + 127u) / 255u);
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

kernel void compose_agenticos(device uint *shared [[buffer(0)]], constant GraphicsConstants &args [[buffer(1)]],
                              device uint *fine [[buffer(2)]],
                              uint2 local [[thread_position_in_grid]],
                              uint2 lane [[thread_position_in_threadgroup]]) {
    constant Frame &f = args.frame;
    device uint *out = args.outputWord ? fine + args.outputWord : shared + args.inputWords;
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
    float2 extent = quarter ? float2(f.dh, f.dw) : float2(f.dw, f.dh);
    float2 footprint = float2(f.sw, f.sh) / extent;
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
            rgb = desktop(shared, at, args);
        }
        (args.pass == 3u ? fine : out)[local.y * f.w + local.x] = panel(rgb, f);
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
    float2 logical = orient(float2(local + uint2(f.x, f.y)) + 0.5f, f) * footprint;
    uint2 limit = uint2(f.sw - 1u, f.sh - 1u);
    uint2 at = min(uint2(logical), limit);
    uint3 rgb;
    if (f.orb_span && sourceAt(shared, at, args) == 0xfd070c19u) {
        rgb = animatedColor(logical, footprint, f);
    } else if (f.orb_span || all(footprint >= float2(0.999f))) {
        rgb = desktop(shared, at, args);
    } else {
        float2 exact = clamp(logical - 0.5f, float2(0.0f), float2(limit));
        uint2 top = uint2(exact), bottom = min(top + 1u, limit);
        float2 weight = fract(exact);
        float3 upper = mix(float3(desktop(shared, top, args)), float3(desktop(shared, uint2(bottom.x, top.y), args)), weight.x);
        float3 lower = mix(float3(desktop(shared, uint2(top.x, bottom.y), args)), float3(desktop(shared, bottom, args)), weight.x);
        rgb = uint3(clamp(mix(upper, lower, weight.y) + 0.5f, 0.0f, 255.0f));
    }
    out[local.y * f.w + local.x] = panel(rgb, f);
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
