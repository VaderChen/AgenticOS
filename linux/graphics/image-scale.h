#pragma once
#include "pixels.h"
#if defined(__APPLE__) && defined(__aarch64__)
#include <arm_neon.h>
#include "protocol.h"
#endif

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

#if defined(__APPLE__) && defined(__aarch64__)
/* 整列共用讀取寬度，右端基址向左移，避免讀過最後一個像素。 */
static inline bool graphics_scale_rgb_plan(const uint32_t *columns, unsigned groups,
                                           unsigned sw, unsigned span,
                                           uint32_t *bases, uint8x16_t *indices) {
  for (unsigned i=0; i<groups; ++i) {
    uint32x4_t points=vld1q_u32(columns+i*4);
    unsigned lo=vminvq_u32(points), hi=vmaxvq_u32(points);
    unsigned base=lo < sw-span ? lo : sw-span;
    if (hi-base >= span) return false;
    bases[i]=base;
    uint32x4_t offsets=vsubq_u32(points,vdupq_n_u32(base));
    uint32x4_t bytes=vmlaq_n_u32(vdupq_n_u32(0xff020100u),offsets,0x00040404u);
    indices[i]=vreinterpretq_u8_u32(bytes);
  }
  return true;
}

/* 每四點共用來源基址。預先編排位元組索引，逐列用 NEON 取樣並清除 alpha。 */
static inline bool graphics_scale_rgb_neon(uint32_t *restrict pixels, const uint32_t *restrict columns,
                                           const struct GraphicsImageScale *restrict scale,
                                           const uint32_t *restrict source) {
  const unsigned width=scale->width, stride=scale->stride, sw=scale->source_width;
  if (width < 64 || width > GFX_MAX_EDGE || scale->height < 8 || sw < 8) return false;
  unsigned first=columns[0], continuous=1;
  while (continuous < width && columns[continuous] == first + continuous) ++continuous;
  const bool contiguous=continuous == width;
  const unsigned groups=width/4;
  uint32_t bases[GFX_MAX_EDGE/4];
  uint8x16_t indices[GFX_MAX_EDGE/4];
  bool compact=false;
  if (!contiguous) {
    compact=graphics_scale_rgb_plan(columns,groups,sw,4,bases,indices);
    if (!compact && !graphics_scale_rgb_plan(columns,groups,sw,8,bases,indices)) return false;
  }
  struct ImageSamples rows=scale->rows;
  unsigned previous=UINT32_MAX;
  for (unsigned y=0; y<scale->height; ++y) {
    unsigned index=next_image_sample(&rows);
    uint32_t *out=pixels+(size_t)y*stride;
    const uint32_t *row=source+(size_t)index*sw;
    if (y && previous==index) {
      __builtin_memcpy(out,out-stride,width*sizeof *out);
    } else if (contiguous) {
      for (unsigned x=0; x<width; ++x) out[x]=row[first+x]&0xffffffu;
    } else {
      if (compact) {
        for (unsigned i=0; i<groups; ++i) {
          const uint8_t *bytes=(const uint8_t *)(row+bases[i]);
          uint8x16_t samples=vld1q_u8(bytes);
          vst1q_u32(out+i*4,vreinterpretq_u32_u8(vqtbl1q_u8(samples,indices[i])));
        }
      } else {
        for (unsigned i=0; i<groups; ++i) {
          const uint8_t *bytes=(const uint8_t *)(row+bases[i]);
          uint8x16x2_t samples=vld1q_u8_x2(bytes);
          vst1q_u32(out+i*4,vreinterpretq_u32_u8(vqtbl2q_u8(samples,indices[i])));
        }
      }
      for (unsigned x=groups*4; x<width; ++x) out[x]=row[columns[x]]&0xffffffu;
    }
    previous=index;
  }
  return true;
}
#endif

/* 座標表沿用整數取樣。放大時若垂直取樣仍指向上一列，即沿用已寫好的像素。 */
GRAPHICS_IMAGE_SCALE_LINKAGE void graphics_scale_bitmap(
    uint32_t *restrict pixels, const uint32_t *restrict columns,
    const struct GraphicsImageScale *restrict scale, const uint32_t *restrict source) {
#if defined(__APPLE__) && defined(__aarch64__)
  if (source && graphics_scale_rgb_neon(pixels,columns,scale,source)) return;
#endif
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
