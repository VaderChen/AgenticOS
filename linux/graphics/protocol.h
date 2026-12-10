#pragma once
#include <stdint.h>
enum {
  GRAPHICS_ABI = 7,
  GFX_COMPOSE = 1,
  GFX_SCENE,
  GFX_CLOSE,
  GFX_ORB_RASTER,
  GFX_UI_TILE,
  GFX_UI_BATCH,
  GFX_UI_BATCH_EDGES,
  GFX_UI_BATCH_SHARED,
  GFX_MAX_EDGE = 4096,
  GFX_MAX_PIXELS = 4096 * 2160,
  GFX_MAX_VERTICES = 1536,
  GFX_MAX_EDGE_PATCHES = 32768
};
struct PixelFormat {
  uint32_t red, green, blue, alpha;
};
/* 光球使用邏輯座標，在最終面板的實體畫素中心取樣。 */
#define GFX_ORB_PIXEL 0xfd070c19u
enum { ORB_LEVEL_MASK = 0xff, ORB_RIBBON = 0x100 };
struct OrbSpec {
  uint32_t cx, cy, span, tick, level, left, middle, right;
};
struct FrameSpec {
  uint32_t sw, sh, dw, dh, rotation;
  struct PixelFormat format;
  uint32_t bar_height, layer_pixels, layer_rgba; /* 圖層色序、面板格式與色彩、圖層起點。 */
  uint32_t x, y, w, h;
  struct OrbSpec orb;
};
_Static_assert(sizeof(struct FrameSpec)==96, "Vulkan push constants ABI");
enum DisplayColorFilter { COLOR_FILTER_OFF, COLOR_FILTER_GRAYSCALE, COLOR_FILTER_INVERT,
                          COLOR_FILTER_GRAYSCALE_INVERT, COLOR_FILTER_COUNT };
enum {
  GFX_LAYER_RGBA = 1, GFX_EXACT_SOURCE = 2,
  GFX_OUTPUT_PACK_SHIFT = 2, GFX_OUTPUT_PACK_MASK = 3u << GFX_OUTPUT_PACK_SHIFT,
  GFX_THEME_BACKDROP = 1u << 4, GFX_THEME_SAMPLE_STEP = 8,
  GFX_THEME_SHADOW = 1u << 5, GFX_THEME_WALLPAPER = 1u << 6,
  GFX_THEME_EFFECT_MASK = GFX_THEME_BACKDROP | GFX_THEME_SHADOW | GFX_THEME_WALLPAPER,
  GFX_THEME_SHADOW_SPREAD = 6, GFX_THEME_SHADOW_RADIUS = 32,
  GFX_THEME_WALLPAPER_STYLES = 4, GFX_THEME_WALLPAPER_WIDTH = 384, GFX_THEME_WALLPAPER_HEIGHT = 216,
  GFX_COLOR_FILTER_SHIFT = 8, GFX_WARMTH_SHIFT = 16,
  GFX_FILTER_MASK = 255u << GFX_COLOR_FILTER_SHIFT,
  GFX_WARMTH_MASK = 255u << GFX_WARMTH_SHIFT,
  GFX_OUTPUT_COLOR_MASK = GFX_FILTER_MASK | GFX_WARMTH_MASK,
  GFX_LAYER_START_SHIFT = 24, GFX_LAYER_BLOCK_SHIFT = 16,
  GFX_LAYER_BLOCK_PIXELS = 1u << GFX_LAYER_BLOCK_SHIFT,
  GFX_WARM_GREEN_REDUCTION = 46, GFX_WARM_BLUE_REDUCTION = 146,
};
static inline unsigned graphics_output_pixel_bytes(uint32_t flags) {
  unsigned bytes = (flags & GFX_OUTPUT_PACK_MASK) >> GFX_OUTPUT_PACK_SHIFT;
  return bytes >= 2 ? bytes : sizeof(uint32_t);
}
static inline uint32_t graphics_layer_start(uint32_t flags) {
  return (flags >> GFX_LAYER_START_SHIFT) << GFX_LAYER_BLOCK_SHIFT;
}
static inline int graphics_layer_range(const struct FrameSpec *frame) {
  uint32_t start = graphics_layer_start(frame->layer_rgba);
  return (!start || frame->layer_pixels) &&
         (uint64_t)start + frame->layer_pixels <= (uint64_t)frame->sw * frame->sh;
}
static inline uint32_t graphics_color_flags(enum DisplayColorFilter filter,unsigned warmth) {
  return ((uint32_t)filter << GFX_COLOR_FILTER_SHIFT) | (warmth << GFX_WARMTH_SHIFT);
}
static inline enum DisplayColorFilter graphics_color_filter(uint32_t flags) {
  return (enum DisplayColorFilter)((flags & GFX_FILTER_MASK) >> GFX_COLOR_FILTER_SHIFT);
}
static inline unsigned graphics_warmth(uint32_t flags) {
  return (flags & GFX_WARMTH_MASK) >> GFX_WARMTH_SHIFT;
}
static inline uint32_t graphics_filter_rgb(uint32_t rgb,enum DisplayColorFilter mode) {
  if (mode == COLOR_FILTER_GRAYSCALE || mode == COLOR_FILTER_GRAYSCALE_INVERT) {
    /* Rec.709 權重以整數近似，CPU 與 GLSL 使用同一個捨入方式。 */
    uint32_t y = (54*((rgb>>16)&255) + 183*((rgb>>8)&255) + 19*(rgb&255) + 128) >> 8;
    rgb = y * 0x010101u;
  }
  if (mode == COLOR_FILTER_INVERT || mode == COLOR_FILTER_GRAYSCALE_INVERT) rgb ^= 0xffffffu;
  return rgb;
}
static inline unsigned graphics_warm_channel(unsigned strength,unsigned reduction) {
  return 256u - (strength * reduction + 50u) / 100u;
}
static inline uint32_t graphics_adjust_rgb(uint32_t rgb,uint32_t flags) {
  rgb = graphics_filter_rgb(rgb,graphics_color_filter(flags));
  unsigned strength = graphics_warmth(flags);
  if (!strength) return rgb;
  unsigned g = (((rgb>>8)&255u)*graphics_warm_channel(strength,GFX_WARM_GREEN_REDUCTION)+128u)>>8u;
  unsigned b = ((rgb&255u)*graphics_warm_channel(strength,GFX_WARM_BLUE_REDUCTION)+128u)>>8u;
  return (rgb&0xff0000u) | (g<<8u) | b;
}
/* 如果工作程序無法完成任一階段，兩個階段由桌面依序上色。 */
static inline uint32_t graphics_worker_color_flags(uint32_t flags,int filters,int warmth) {
  if ((!filters && (flags & GFX_FILTER_MASK)) || (!warmth && (flags & GFX_WARMTH_MASK)))
    return flags & ~GFX_OUTPUT_COLOR_MASK;
  return flags;
}
struct Vertex {
  float x, y, z;
  uint8_t color[4];
};
/* 四個邏輯象限的 RGB 色值。座標低 16 位元為 x，高 16 位元為 y。 */
struct GraphicsEdgePatch {
  uint32_t position, rgb[4];
};
_Static_assert(sizeof(struct GraphicsEdgePatch) == 20, "Vulkan edge patch ABI");
struct GraphicsRequest {
  uint32_t op;
  /* 3D 頂點數、批次區塊數，或在公告能力後的單區塊輪廓數。 */
  uint32_t count;
  struct FrameSpec frame;
};
struct GraphicsReply {
  uint32_t abi, status;
  char device[256];
};
/* 裝置名稱以 NUL 結尾。功能標記放在名稱之後的保留空間。 */
enum {
  GFX_THEME_ART_BYTE = 236, GFX_EXTENSION_THEME_ART = 0xb2,
  GFX_THEME_WALLPAPER_BYTE = 238, GFX_EXTENSION_THEME_WALLPAPER = 0xd1,
  GFX_THEME_EFFECTS_BYTE = 240, GFX_EXTENSION_THEME_EFFECTS = 0x9d,
  GFX_LARGE_BATCH_BYTE = 242, GFX_EXTENSION_LARGE_BATCH = 0xb9,
  GFX_PACKED_OUTPUT_BYTE = 244, GFX_EXTENSION_PACKED_OUTPUT = 0xbd,
  GFX_EXACT_SOURCE_BYTE = 246, GFX_EXTENSION_EXACT_SOURCE = 0xa7,
  GFX_BATCH_SHARED_BYTE = 248, GFX_EXTENSION_BATCH_SHARED = 0x71,
  GFX_LAYER_RANGE_BYTE = 250, GFX_EXTENSION_LAYER_RANGE = 0x57,
  GFX_BATCH_EDGES_BYTE = 252, GFX_EXTENSION_BATCH_EDGES = 0x6b,
  GFX_EXTENSIONS_BYTE = 254, GFX_EXTENSION_WARMTH = 0xac,
  GFX_CAPABILITIES_BYTE = 255, GFX_CAP_UI_BATCH = 1, GFX_CAP_DEVICE_KIND = 2,
  GFX_DEVICE_KIND_SHIFT = 2, GFX_DEVICE_KIND_MASK = 7, GFX_CAP_EDGE_PATCHES = 32,
  GFX_CAP_COLOR_FILTERS = 64, GFX_CAP_VOICE_RIBBON = 128
};
enum GraphicsDeviceKind {
  GFX_DEVICE_UNKNOWN, GFX_DEVICE_INTEGRATED, GFX_DEVICE_DISCRETE, GFX_DEVICE_VIRTUAL, GFX_DEVICE_CPU,
};
enum { GFX_OK = 0, GFX_ERROR = 1, GFX_RETRY_TILES = 2 };
static inline int graphics_extent(uint32_t w, uint32_t h) {
  return w && h && w <= GFX_MAX_EDGE && h <= GFX_MAX_EDGE &&
         w * h <= GFX_MAX_PIXELS;
}

static inline int graphics_region(const struct FrameSpec *f) {
  return f->w && f->h && f->x < f->dw && f->y < f->dh &&
         f->w <= f->dw-f->x && f->h <= f->dh-f->y;
}

/* 磨砂傳入帶一圈相鄰樣本的格點。left 與 level 供濾波後的色彩混合。 */
static inline int graphics_theme_effect_frame(const struct FrameSpec *f) {
  if (f->bar_height || f->layer_pixels || f->rotation || f->x || f->y ||
      f->w != f->dw || f->h != f->dh || f->orb.span) return 0;
  if (f->layer_rgba == GFX_THEME_BACKDROP)
    return f->sw == f->dw+2 && f->sh == f->dh+2 &&
           f->orb.level <= 255 && f->orb.left <= 0xffffff;
  if (f->layer_rgba == GFX_THEME_WALLPAPER)
    return f->sw == 1 && f->sh == 1 &&
           f->dw == GFX_THEME_WALLPAPER_WIDTH && f->dh == GFX_THEME_WALLPAPER_HEIGHT &&
           f->orb.level < GFX_THEME_WALLPAPER_STYLES && f->orb.tick < 24000 &&
           (f->orb.left | f->orb.middle | f->orb.right) <= 0xffffff;
  if (f->layer_rgba != GFX_THEME_SHADOW || f->orb.level > GFX_THEME_SHADOW_RADIUS) return 0;
  return f->sw == 1 && f->sh == 1 && f->dw == f->dh &&
         f->dw == f->orb.level+GFX_THEME_SHADOW_SPREAD+1;
}

static inline int graphics_edge_scale(const struct FrameSpec *f, unsigned *sx, unsigned *sy) {
  if (!f->sw || !f->sh || (f->rotation != 0 && f->rotation != 90 &&
                            f->rotation != 180 && f->rotation != 270))
    return 0;
  unsigned w = f->rotation % 180 ? f->dh : f->dw;
  unsigned h = f->rotation % 180 ? f->dw : f->dh;
  if (w % f->sw || h % f->sh) return 0;
  *sx = w / f->sw;
  *sy = h / f->sh;
  return *sx >= 2 && *sy >= 2 && !(*sx & 1) && !(*sy & 1);
}
