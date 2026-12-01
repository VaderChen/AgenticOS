#pragma once
#include "damage.h"
#include <stddef.h>

/* 柔和的霧帶每四個實體畫素取樣，中央球面與光環仍逐畫素繪製。 */
enum { ORB_GRID_STEP = 4 };
struct OrbRaster {
  struct Region grid, core; /* grid 的原點為實體座標，寬高為取樣點數。 */
};
struct OrbRun { uint16_t x, end; };
struct OrbRow { unsigned first, count; };
struct OrbMask {
  struct OrbRow *rows;
  struct OrbRun *runs;
  unsigned height, count, capacity;
};

bool graphics_orb_layout(const struct FrameSpec *, struct OrbRaster *);
size_t graphics_orb_samples(const struct OrbRaster *);
bool graphics_orb_mask(struct OrbMask *, const struct FrameSpec *, const uint32_t *src,
                       const unsigned *map_x, const unsigned *map_y);
void graphics_orb_blit(const struct OrbMask *, const struct FrameSpec *, const struct OrbRaster *,
                       const uint32_t *samples, uint8_t *panel, size_t stride);
