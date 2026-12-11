#pragma once
#include "pixels.h"

struct ImageSamples { unsigned index, remainder, step, fraction, extent; };

static inline struct ImageSamples image_samples(unsigned offset, unsigned source, unsigned extent) {
  uint64_t first = (uint64_t)offset * source;
  return (struct ImageSamples){first / extent, first % extent, source / extent,
                               source % extent, extent};
}

static inline unsigned next_image_sample(struct ImageSamples *samples) {
  unsigned index = samples->index;
  unsigned remainder = samples->remainder + samples->fraction;
  bool carry = remainder >= samples->extent;
  samples->index += samples->step + carry;
  samples->remainder = carry ? remainder - samples->extent : remainder;
  return index;
}

struct GraphicsImageScale {
  struct ImageSamples rows;
  unsigned width, height, stride, source_width, source_height;
};

#ifndef GRAPHICS_IMAGE_SCALE_LINKAGE
#define GRAPHICS_IMAGE_SCALE_LINKAGE static inline
#endif

/* 座標表沿用整數取樣。放大時若垂直取樣仍指向上一列，即沿用已寫好的像素。 */
GRAPHICS_IMAGE_SCALE_LINKAGE void graphics_scale_bitmap(
    uint32_t *restrict pixels, const uint32_t *restrict columns,
    const struct GraphicsImageScale *restrict scale, const uint32_t *restrict source) {
  struct ImageSamples rows = scale->rows;
  unsigned previous = UINT32_MAX, width = scale->width, stride = scale->stride;
  for (unsigned y = 0; y < scale->height; ++y) {
    unsigned index = next_image_sample(&rows);
    uint32_t *out = pixels + (size_t)y*stride;
    size_t offset = (size_t)index * scale->source_width;
    if (y && index == previous) {
      const uint32_t *row = out - stride;
      __builtin_memcpy(out, row, (size_t)width * sizeof *out);
    } else if (source) {
      const uint32_t *row = source + offset;
      for (unsigned x = 0; x < width; ++x) out[x] = row[columns[x]] & 0xffffffu;
    } else {
      uint32_t tag = GFX_LAYER_TAG + (uint32_t)offset;
      for (unsigned x = 0; x < width; ++x) out[x] = tag + columns[x];
    }
    previous = index;
  }
}

/* 單列可直接取樣。多列由呼叫端保留向量路徑，Apple 原生輔助函式可整塊完成。 */
GRAPHICS_IMAGE_SCALE_LINKAGE bool graphics_try_scale_bitmap(
    uint32_t *restrict pixels, const uint32_t *restrict columns,
    const struct GraphicsImageScale *restrict scale, const uint32_t *restrict source) {
  if (scale->height != 1) return false;
  graphics_scale_bitmap(pixels, columns, scale, source);
  return true;
}

#undef GRAPHICS_IMAGE_SCALE_LINKAGE
