#pragma once
#include <stdbool.h>
#include <stdint.h>

#define GFX_LAYER_TAG UINT32_C(0xfe000000)
#define GFX_LAYER_INDEX_COUNT UINT32_C(0x01000000)

/* 只需判斷像素是否相等，編譯器可用向量指令同時比對多個色值。 */
static inline bool same_pixels(const uint32_t *a, const uint32_t *b, unsigned count) {
  uint32_t different = 0;
  for (unsigned i = 0; i < count; i++)
    different |= a[i] ^ b[i];
  return different == 0;
}

/* 圖層標記與索引形成一段連續的像素值，其他標記不會落入此範圍。 */
static inline bool layer_refs_in_four(const uint32_t *pixels, uint32_t layer_pixels) {
  typedef uint32_t PixelGroup __attribute__((vector_size(16)));
  PixelGroup values;
  __builtin_memcpy(&values, pixels, sizeof values);
  PixelGroup matches = (values - GFX_LAYER_TAG) < layer_pixels;
  return (matches[0] | matches[1] | matches[2] | matches[3]) != 0;
}
static inline unsigned layer_prefix(const uint32_t *row, unsigned width, uint32_t layer_pixels) {
  unsigned x = 0;
  while (width - x >= 4 && !layer_refs_in_four(row + x, layer_pixels)) x += 4;
  while (x < width && row[x] - GFX_LAYER_TAG >= layer_pixels) x++;
  return x;
}
static inline unsigned layer_end(const uint32_t *row, unsigned left, unsigned width,
                                 uint32_t layer_pixels) {
  while (width - left >= 4 && !layer_refs_in_four(row + width - 4, layer_pixels)) width -= 4;
  while (width > left && row[width - 1] - GFX_LAYER_TAG >= layer_pixels) width--;
  return width;
}

/* 首尾相符仍可能有遮擋或重排，因此也要核對區間裡的每一個索引。 */
static inline bool sequential_layer_refs(const uint32_t *row, unsigned count) {
  uint32_t first = row[0];
  if (row[count - 1] - first != count - 1) return false;
  uint32_t difference = 0;
  for (unsigned i = 1; i < count; ++i) difference |= row[i] ^ (first + i);
  return difference == 0;
}
