#pragma once
#include "pixels.h"
#include "protocol.h"

struct GraphicsVideoBlendSpan {
  uint32_t *input;
  struct GraphicsVideoEffect *previous, *next;
  uint32_t words, outputs, added;
};

#ifndef GRAPHICS_VIDEO_BLEND_LINKAGE
#define GRAPHICS_VIDEO_BLEND_LINKAGE static inline
#endif

/* 呼叫端已預留整列的輸入及一項新效果。每個像素只讀一次。 */
static inline __attribute__((always_inline)) void graphics_video_blend_mask_row(
    struct GraphicsVideoBlendSpan *span, uint32_t *row, const uint8_t *alpha,
    uint32_t *edges, unsigned count, uint32_t color, unsigned layer_pixels) {
  const unsigned original_outputs = span->outputs;
  unsigned words = span->words, outputs = original_outputs;
  uint32_t *input = span->input;
  struct GraphicsVideoEffect *effect = span->previous;
  const uint32_t mask = 0x00ff00ff;
  uint32_t red_blue = color & mask, green = (color >> 8) & 255;
  for (unsigned x = 0; x < count; ++x) {
    unsigned a = alpha[x];
    if (!a) continue;
    if (edges) edges[x] = 0;
    if (a == 255) {
      row[x] = color;
      continue;
    }
    uint32_t base = row[x], index = base - GFX_VIDEO_EFFECT_TAG;
    if (base - GFX_LAYER_TAG >= layer_pixels && index >= original_outputs) {
      uint32_t inverse = 255 - a;
      uint32_t rb = (base & mask) * inverse + red_blue * a;
      uint32_t g = ((base >> 8) & 255) * inverse + green * a;
      row[x] = graphics_blend_channels(rb) | (graphics_blend_channels(g) << 8);
      continue;
    }
    /* 引用前一項輸出時，獨立排入新項目，使 GPU 先完成被引用的結果。 */
    if (!effect || (index < original_outputs && index >= effect->output)) {
      effect = span->next;
      *effect = (struct GraphicsVideoEffect){.kind=GFX_VIDEO_BLEND, .input=words, .output=outputs};
      span->added = 1;
    }
    ++effect->w;
    *input++ = base;
    *input++ = (a << 24) | color;
    words += 2;
    row[x] = GFX_VIDEO_EFFECT_TAG + outputs++;
  }
  span->words = words;
  span->outputs = outputs;
}

GRAPHICS_VIDEO_BLEND_LINKAGE void graphics_video_blend_row(
    struct GraphicsVideoBlendSpan *span, uint32_t *row, const uint8_t *alpha,
    uint32_t *edges, unsigned count, uint32_t color, unsigned layer_pixels) {
  graphics_video_blend_mask_row(span, row, alpha, edges, count, color, layer_pixels);
}

/* 矩形各列互不重疊，沿用逐列混色的指令順序及輸出索引。 */
GRAPHICS_VIDEO_BLEND_LINKAGE void graphics_video_blend_bitmap(
    struct GraphicsVideoBlendSpan *span, uint32_t *pixels, const uint8_t *alpha,
    unsigned height, unsigned width, uint32_t color, unsigned layer_pixels, uint64_t strides) {
  unsigned pitch = (uint32_t)strides, stride = strides >> 32;
  struct GraphicsVideoBlendSpan current = *span;
  for (unsigned y = 0; y < height; ++y) {
    unsigned words = current.words;
    graphics_video_blend_mask_row(&current, pixels + (size_t)y * stride, alpha + (size_t)y * pitch,
                                  NULL, width, color, layer_pixels);
    current.input += current.words - words;
    if (current.added) current.previous = current.next;
  }
  span->added = current.added;
  span->words = current.words;
  span->outputs = current.outputs;
}

#undef GRAPHICS_VIDEO_BLEND_LINKAGE
