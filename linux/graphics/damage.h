#pragma once
#include "protocol.h"
#include <stdbool.h>
struct DamageHistory {
  uint32_t *screen, *layer;
  unsigned width, height, count, rgba, dw, dh, rotation, bar;
  struct PixelFormat format;
  struct OrbSpec orb;
};
struct Region {
  unsigned x, y, w, h;
};
struct Region graphics_project(const struct FrameSpec *, unsigned x, unsigned y, unsigned right, unsigned bottom);
/* 已檢查的實體更新區域，在邏輯桌面上需要讀取的所有像素。 */
struct Region graphics_source_tile(const struct FrameSpec *);
struct Region graphics_damage(struct DamageHistory *, const struct FrameSpec *,
                              const uint32_t *pixels, const uint32_t *layer);
struct Region graphics_orb_damage(struct DamageHistory *, const struct FrameSpec *);
