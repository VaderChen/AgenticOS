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
    uint inputWords, pass;
};

static uint3 channels(uint value) {
    return uint3(value >> 16u, value >> 8u, value) & 255u;
}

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

static uint3 animatedColor(float2 logical, float2 footprint, constant Frame &f, bool antialias = false) {
    float scale = 240.0f / float(f.orb_span);
    float2 point = (logical - float2(f.orb_cx, f.orb_cy)) * scale;
    float loud = float(f.orb_level & 255u);
    float time = float(f.orb_tick) * (6.28318530718f / 14080.0f);
    float3 a = orbColor(f.orb_left), b = orbColor(f.orb_middle), c = orbColor(f.orb_right);
    float3 color;
    if (f.orb_level & 256u) {
        const float2 ribbonScale = float2(1.0f, 92.0f / 64.0f);
        float2 sample = point * ribbonScale;
        if (antialias) {
            float2 offset = footprint * scale * ribbonScale * float2(0.125f, 0.25f);
            color = (voiceRibbon(sample - offset, loud, time, a, b, c) +
                     voiceRibbon(sample + offset, loud, time, a, b, c)) * 0.5f;
        } else {
            color = voiceRibbon(sample, loud, time, a, b, c);
        }
    } else {
        color = orbSurface(point, footprint * scale, orbMist(point, loud, time, a, b, c), loud, time, a, b, c);
    }
    return uint3(clamp(color * 255.0f + 0.5f, 0.0f, 255.0f));
}

kernel void compose_agenticos(device uint *shared [[buffer(0)]], constant GraphicsConstants &args [[buffer(1)]],
                              device uint *fine [[buffer(2)]],
                              uint2 local [[thread_position_in_grid]]) {
    constant Frame &f = args.frame;
    device uint *out = shared + args.inputWords;
    bool quarter = f.rotation == 90u || f.rotation == 270u;
    float2 extent = quarter ? float2(f.dh, f.dw) : float2(f.dw, f.dh);
    float2 footprint = float2(f.sw, f.sh) / extent;
    if (args.pass == 3u) {
        if (any(local >= uint2(f.w, f.h))) return;
        float2 logical = orient(float2(local + uint2(f.x, f.y)) + 0.5f, f) * footprint;
        fine[local.y * f.w + local.x] = panel(animatedColor(logical, footprint, f, true), f);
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
        rgb = animatedColor(logical, footprint, f, true);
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
