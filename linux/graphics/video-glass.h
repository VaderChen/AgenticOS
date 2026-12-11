#pragma once
#include <stddef.h>
#include "protocol.h"

struct GraphicsGlassInset { uint16_t outer, inner; };

struct GraphicsVideoGlass {
  int32_t x, y, w, h;
  int32_t left, top, right, bottom;
  int32_t width, height, stride, radius;
  uint32_t title, border, tag;
};

static inline unsigned graphics_glass_samples(unsigned size) {
  return (size + GFX_THEME_SAMPLE_STEP - 1) / GFX_THEME_SAMPLE_STEP + 3;
}

static inline int graphics_glass_limit(int pixel, int first, int end) {
  return pixel < first ? first : pixel > end ? end : pixel;
}

static inline int graphics_glass_edge(int line, int shape) {
  int opposite = shape - 1 - line;
  return line < opposite ? line : opposite;
}

#ifndef GRAPHICS_VIDEO_GLASS_LINKAGE
#define GRAPHICS_VIDEO_GLASS_LINKAGE static inline
#endif

/* 在寫入遮罩前先保存背景格點，讓重疊面板沿用同一張圖層的輸出索引。 */
GRAPHICS_VIDEO_GLASS_LINKAGE void graphics_prepare_video_glass(
    uint32_t *restrict canvas, uint32_t *restrict samples,
    const struct GraphicsVideoGlass *restrict panel, const struct GraphicsGlassInset *restrict insets) {
  const int step = GFX_THEME_SAMPLE_STEP;
  const int span = panel->right - panel->left, lines = panel->bottom - panel->top;
  const unsigned cols = graphics_glass_samples((unsigned)span), rows = graphics_glass_samples((unsigned)lines);
  for (unsigned j = 0; j < rows; ++j) {
    int sy = graphics_glass_limit(panel->top + ((int)j - 1) * step, 0, panel->height - 1);
    const uint32_t *row = canvas + (size_t)sy * panel->stride;
    for (unsigned i = 0; i < cols; ++i) {
      int sx = graphics_glass_limit(panel->left + ((int)i - 1) * step, 0, panel->width - 1);
      *samples++ = row[sx];
    }
  }
  const int shape = panel->h + (panel->title ? panel->radius : 0);
  const uint32_t border = panel->border;
  for (int yy = panel->top; yy < panel->bottom; ++yy) {
    int line = yy - panel->y, edge = graphics_glass_edge(line, shape);
    int inset = edge < panel->radius ? insets[edge].outer : 0;
    int start = graphics_glass_limit(panel->x + inset, panel->left, panel->right);
    int end = graphics_glass_limit(panel->x + panel->w - inset, panel->left, panel->right);
    int middle = end, edge_end = end;
    if (line != 0 && line != panel->h - 1) {
      int inner_edge = graphics_glass_edge(line - 1, shape - 2);
      int inner = 1 + (inner_edge < panel->radius - 1 ? insets[inner_edge].inner : 0);
      middle = graphics_glass_limit(panel->x + inner, start, end);
      edge_end = graphics_glass_limit(panel->x + panel->w - inner, middle, end);
    }
    uint32_t *row = canvas + (size_t)yy * panel->stride;
    for (int xx = start; xx < middle; ++xx) row[xx] = border;
    uint32_t index = panel->tag + (uint32_t)(yy - panel->top) * span + middle - panel->left;
    for (int xx = middle; xx < edge_end; ++xx) row[xx] = index++;
    for (int xx = edge_end; xx < end; ++xx) row[xx] = border;
  }
}

#undef GRAPHICS_VIDEO_GLASS_LINKAGE
