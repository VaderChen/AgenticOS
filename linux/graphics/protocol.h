#pragma once
#include <stdint.h>
enum {
  GRAPHICS_ABI = 7,
  GFX_COMPOSE = 1,
  GFX_SCENE,
  GFX_CLOSE,
  GFX_ORB_RASTER,
  GFX_UI_TILE,
  GFX_MAX_EDGE = 4096,
  GFX_MAX_PIXELS = 4096 * 2160,
  GFX_MAX_VERTICES = 1536
};
struct PixelFormat {
  uint32_t red, green, blue, alpha;
};
/* 光球使用邏輯座標，在最終面板的實體畫素中心取樣。 */
#define GFX_ORB_PIXEL 0xfd070c19u
struct OrbSpec {
  uint32_t cx, cy, span, tick, level, left, middle, right;
};
struct FrameSpec {
  uint32_t sw, sh, dw, dh, rotation;
  struct PixelFormat format;
  uint32_t bar_height, layer_pixels, layer_rgba;
  uint32_t x, y, w, h;
  struct OrbSpec orb;
};
_Static_assert(sizeof(struct FrameSpec)==96, "Vulkan push constants ABI");
struct Vertex {
  float x, y, z;
  uint8_t color[4];
};
struct GraphicsRequest {
  uint32_t op, count;
  struct FrameSpec frame;
};
struct GraphicsReply {
  uint32_t abi, status;
  char device[256];
};
static inline int graphics_extent(uint32_t w, uint32_t h) {
  return w && h && w <= GFX_MAX_EDGE && h <= GFX_MAX_EDGE &&
         w * h <= GFX_MAX_PIXELS;
}

static inline int graphics_region(const struct FrameSpec *f) {
  return f->w && f->h && f->x < f->dw && f->y < f->dh &&
         f->w <= f->dw-f->x && f->h <= f->dh-f->y;
}
