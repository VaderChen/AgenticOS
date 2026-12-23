#pragma once
#include "damage.h"
#include <string.h>

/* 只保存桌布上方的矩形。沿用合成器的區域合併，限制每幀的複製次數。 */
static inline void graphics_overlay_add(struct DamageRegions *regions, int width, int height,
                                        int x, int y, int w, int h) {
  if (w <= 0 || h <= 0) return;
  /* 包含主題陰影向下的偏移與焦點外框。先裁切才轉成無號座標。 */
  enum { PAD = GFX_THEME_SHADOW_SPREAD+2 };
  int left = x-PAD, top = y-PAD, right = x+w+PAD, bottom = y+h+PAD;
  if (left < 0) left = 0;
  if (top < 0) top = 0;
  if (right > width) right = width;
  if (bottom > height) bottom = height;
  if (right > left && bottom > top)
    graphics_add_region(regions,(struct Region){left,top,right-left,bottom-top});
}

static inline size_t graphics_overlay_pixels(const struct DamageRegions *regions) {
  size_t count = 0;
  for (unsigned i=0;i<regions->count;++i)
    count += (size_t)regions->areas[i].w*regions->areas[i].h;
  return count;
}

/* 逐列原樣保留圖層索引、效果標記與顏色，不經由圖像縮放或混色。 */
static inline void graphics_overlay_copy(const struct DamageRegions *regions, uint32_t *canvas,
                                         unsigned stride, uint32_t *packed, bool restore) {
  for (unsigned i=0;i<regions->count;++i) {
    struct Region r = regions->areas[i];
    uint32_t *start = canvas+(size_t)r.y*stride+r.x;
    for (unsigned y=0;y<r.h;++y) {
      uint32_t *row = start+(size_t)y*stride;
      if (restore) memcpy(row,packed,r.w*sizeof *row);
      else memcpy(packed,row,r.w*sizeof *row);
      packed += r.w;
    }
  }
}
