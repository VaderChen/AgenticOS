#pragma once
#include "damage.h"
#include "pixels.h"
#include <string.h>

/* 以實際取樣範圍與已裁掉前段的傳輸量計算。至少省下四分之一輸入，
 * 且跳讀不超過取樣範圍的十六分之一，才在寫入共享頁時轉色。 */
static inline bool compact_layer_region(const struct FrameSpec *f, const struct LayerRow *rows,
                                        struct Region area, unsigned layer_start) {
  size_t pixels = (size_t)area.w * area.h;
  if (!rows || layer_start >= f->layer_pixels || (size_t)(f->layer_pixels - layer_start) * 3 < pixels ||
      graphics_layer_start(f->layer_rgba) || (f->layer_rgba & GFX_THEME_EFFECT_MASK)) return false;
  size_t scattered = 0;
  unsigned top = area.y > f->bar_height ? area.y : f->bar_height;
  for (unsigned y = top; y < area.y + area.h; ++y) {
    const struct LayerRow *r = rows + y;
    if (r->sequential || r->first_index >= f->layer_pixels) continue;
    unsigned left = r->left > area.x ? r->left : area.x;
    unsigned right = r->right < area.x + area.w ? r->right : area.x + area.w;
    if (left < right) {
      scattered += right - left;
      if (scattered > pixels / 16) return false;
    }
  }
  return true;
}

static inline bool compact_layer_upload(const struct FrameSpec *f, const struct LayerRow *rows) {
  return compact_layer_region(f, rows, (struct Region){0, 0, f->sw, f->sh}, 0);
}

static void copy_layer_border(const uint32_t *row, unsigned width, unsigned left,
                              unsigned right, uint32_t *dest) {
  if (left) memcpy(dest, row, left * sizeof *dest);
  if (right < width) memcpy(dest + right, row + right, (width - right) * sizeof *dest);
}

static void copy_layer_span(const struct FrameSpec *f, const uint32_t *row, unsigned width,
                            unsigned left, unsigned right, const uint32_t *colors, uint32_t *dest) {
  copy_layer_border(row, width, left, right, dest);
  if (f->layer_rgba & GFX_LAYER_RGBA) {
    for (unsigned x = left; x < right; ++x) dest[x] = __builtin_bswap32(colors[x - left]) >> 8;
  } else {
    for (unsigned x = left; x < right; ++x) dest[x] = colors[x - left] & 0xffffffu;
  }
}

static void copy_ordered_layer_span(const struct FrameSpec *f, const uint32_t *row, unsigned width,
                                    unsigned left, unsigned right, const uint32_t *layer, uint32_t *dest) {
  copy_layer_border(row, width, left, right, dest);
  if (f->layer_rgba & GFX_LAYER_RGBA) {
    for (unsigned x = left; x < right; ++x)
      dest[x] = __builtin_bswap32(layer[row[x] - GFX_LAYER_TAG]) >> 8;
  } else {
    for (unsigned x = left; x < right; ++x)
      dest[x] = layer[row[x] - GFX_LAYER_TAG] & 0xffffffu;
  }
}

/* 重用變更比對已驗證的常見列，並裁掉目前圖層範圍外的索引。 */
static bool copy_known_layer_row(const struct FrameSpec *f, const struct Region *tile,
                                 const struct LayerRow *known, const uint32_t *row,
                                 const uint32_t *layer, uint32_t *dest) {
  unsigned end = tile->x + tile->w;
  if (tile->x < known->right && end > known->left && known->first_index < f->layer_pixels) {
    if (!known->ordered) return false;
    unsigned left = tile->x > known->left ? tile->x : known->left;
    unsigned right = end < known->right ? end : known->right;
    if (known->sequential) {
      unsigned valid = known->left + f->layer_pixels - known->first_index;
      if (right > valid) right = valid;
      if (left < right) {
        unsigned index = known->first_index + left - known->left;
        copy_layer_span(f, row, tile->w, left - tile->x, right - tile->x, layer + index, dest);
        return true;
      }
    } else {
      left -= tile->x;
      right -= tile->x;
      if (left < right && row[right - 1] - GFX_LAYER_TAG >= f->layer_pixels)
        right = layer_lower_bound(row, left, right, f->layer_pixels);
      if (left < right) {
        copy_ordered_layer_span(f, row, tile->w, left, right, layer, dest);
        return true;
      }
    }
  }
  memcpy(dest, row, tile->w * sizeof *dest);
  return true;
}

static void copy_mixed_pixels(const struct FrameSpec *f, const uint32_t *row,
                              unsigned left, unsigned right, const uint32_t *layer, uint32_t *dest) {
  /* 避免為不足一個快取列的邊界額外呼叫 memcpy。交錯索引分組讀取。 */
  const uint32_t limit = f->layer_pixels;
  const bool rgba = (f->layer_rgba & GFX_LAYER_RGBA) != 0;
#ifdef __clang__
#pragma clang loop unroll_count(4)
#endif
  for (unsigned x = left; x < right; ++x) {
    uint32_t pixel = row[x], index = pixel - GFX_LAYER_TAG;
    if (index < limit) {
      uint32_t color = layer[index];
      pixel = rgba ? __builtin_bswap32(color) >> 8 : color & 0xffffffu;
    }
    dest[x] = pixel;
  }
}

/* 分離混合列迴圈，避免增加一般連續列的暫存器壓力。 */
enum { LAYER_RUN = 64 };
static __attribute__((noinline)) void copy_layer_runs(const struct FrameSpec *f, const uint32_t *row,
                                                      unsigned left, unsigned right, const uint32_t *layer,
                                                      uint32_t *dest) {
  /* 遮擋可能只切開一小段圖層。逐塊驗證連續引用或純桌面。 */
  unsigned mixed = 0;
  while (right - left >= LAYER_RUN) {
    unsigned index = row[left] - GFX_LAYER_TAG;
    if (index < f->layer_pixels && LAYER_RUN <= f->layer_pixels - index &&
        sequential_layer_refs(row + left, LAYER_RUN)) {
      copy_layer_span(f, row + left, LAYER_RUN, 0, LAYER_RUN, layer + index, dest + left);
    } else if (index >= f->layer_pixels &&
               layer_prefix(row + left, LAYER_RUN, f->layer_pixels) == LAYER_RUN) {
      __builtin_memcpy(dest + left, row + left, LAYER_RUN * sizeof *dest);
    } else {
      /* 連續兩塊都很零碎時，剩餘部分直接沿用逐像素解析。 */
      if (++mixed == 2) break;
      copy_mixed_pixels(f, row, left, left + LAYER_RUN, layer, dest);
      left += LAYER_RUN;
      continue;
    }
    mixed = 0;
    left += LAYER_RUN;
  }
  copy_mixed_pixels(f, row, left, right, layer, dest);
}

/* 已知混合列的左右外側沒有圖層引用。裁切後若只剩其中一段，
 * 仍可重新驗證連續性，完整混合列則直接分塊解析。 */
static __attribute__((noinline)) void copy_layer_row(
    const struct FrameSpec *f, const uint32_t *row, const struct Region *tile,
    const struct LayerRow *known, const uint32_t *layer, uint32_t *dest) {
  unsigned width = tile->w, left = 0, right = width;
  if (width >= 16) {
    if (known) {
      if (known->left > tile->x) left = known->left - tile->x;
      if (known->right < tile->x + width) right = known->right - tile->x;
    }
    if (row[left] - GFX_LAYER_TAG >= f->layer_pixels)
      left += layer_prefix(row + left, right - left, f->layer_pixels);
    if (left == right) {
      memcpy(dest, row, width * sizeof *dest);
      return;
    }
    if (row[right - 1] - GFX_LAYER_TAG >= f->layer_pixels)
      right = layer_end(row, left, right, f->layer_pixels);
    uint32_t index = row[left] - GFX_LAYER_TAG;
    unsigned span = right - left;
    bool mixed = known && tile->x + left == known->left && tile->x + right == known->right;
    if (!mixed && span >= 16 && span <= f->layer_pixels - index && sequential_layer_refs(row + left, span)) {
      copy_layer_span(f, row, width, left, right, layer + index, dest);
      return;
    }
    /* 兩端已確認不含圖層。混合索引只需逐像素解析中間的範圍。 */
    if (left < 16) left = 0;
    if (width - right < 16) right = width;
    copy_layer_border(row, width, left, right, dest);
  }
  /* 抽樣只用來選擇解析方式，不能據此認定整段連續。 */
  if (right - left >= LAYER_RUN && (row[left + 1] - row[left] == 1 || row[right - 1] - row[right - 2] == 1)) {
    copy_layer_runs(f, row, left, right, layer, dest);
    return;
  }
  copy_mixed_pixels(f, row, left, right, layer, dest);
}
/* 狀態列保留帶透明度的原始值。其他列只解析有效圖層引用，並保留原生光球標記。 */
static void copy_layer_tile(const struct FrameSpec *f, const struct Region *tile,
                            const uint32_t *source, const uint32_t *layer,
                            const struct LayerRow *rows, uint32_t *dest) {
  unsigned y = tile->y, end = y + tile->h;
  if (tile->w == f->sw && (!f->layer_pixels || y < f->bar_height)) {
    /* 整寬且無須解析的連續列一次複製，包含跨越狀態列的區塊。 */
    unsigned stop = f->layer_pixels && f->bar_height < end ? f->bar_height : end;
    size_t count = (size_t)(stop - y) * tile->w;
    memcpy(dest, source + (size_t)y * f->sw, count * sizeof *dest);
    dest += count;
    y = stop;
  }
  for (; y < end; ++y) {
    const uint32_t *row = source + (size_t)y * f->sw + tile->x;
    if (!f->layer_pixels || y < f->bar_height) {
      memcpy(dest, row, tile->w * sizeof *dest);
    } else if (!rows || !copy_known_layer_row(f, tile, &rows[y], row, layer, dest)) {
      copy_layer_row(f, row, tile, rows ? rows + y : NULL, layer, dest);
    }
    dest += tile->w;
  }
}
