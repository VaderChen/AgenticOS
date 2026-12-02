#pragma once
#include <stdint.h>
enum {
  WEB_LOAD = 1,
  WEB_SCRIPT,
  WEB_RESIZE,
  WEB_TAP,
  WEB_KEY_DOWN,
  WEB_KEY_UP,
  WEB_FRAME = 16,
  WEB_FRAME_DMA,
  WEB_ERROR,
  WEB_CLOSE,
  WEB_ACK,
  WEB_LANG,
  WEB_READY,
  WEB_FEATURES,
  WEB_RLE_FLAG = 256,
  WEB_RLE_SUPPORT = 1,
  /* READY 與 FEATURES 的能力位元。FEATURES.y 為 1 表示目前只需預熱。 */
  WEB_DIRECT_LOAD = 2,
  WEB_MAX_EDGE = 2048,
  WEB_MAX_DOCUMENT = 12000,
  WEB_MAX_PIXELS = 1024 * 768
};
struct WebPacket {
  uint32_t type, x, y, bytes;
};
static inline int web_size(uint32_t w, uint32_t h) {
  return w && h && w <= WEB_MAX_EDGE && h <= WEB_MAX_EDGE &&
         w * h <= WEB_MAX_PIXELS;
}
/* 每一段以兩個字儲存像素個數與顏色。只有畫格能縮小一半時才使用。 */
static inline uint32_t web_pack_runs(uint32_t *out, const uint32_t *pixels,
                                     uint32_t count) {
  uint32_t words = 0;
  for (uint32_t i = 0; i < count;) {
    if (words + 2 > count / 2)
      return 0;
    uint32_t start = i++, color = pixels[start];
    while (i < count && pixels[i] == color)
      ++i;
    out[words++] = i - start;
    out[words++] = color;
  }
  return words;
}
static inline int web_unpack_runs(uint32_t *out, uint32_t count,
                                  const uint32_t *runs, uint32_t words) {
  if (words % 2)
    return 0;
  uint32_t used = 0;
  for (uint32_t i = 0; i < words; i += 2) {
    uint32_t n = runs[i], color = runs[i + 1];
    if (!n || n > count - used)
      return 0;
    while (n--)
      out[used++] = color;
  }
  return used == count;
}
static inline int web_valid_frame(const struct WebPacket *p) {
  uint32_t type = p->type & ~WEB_RLE_FLAG;
  if ((type != WEB_FRAME && type != WEB_FRAME_DMA) || !web_size(p->x, p->y))
    return 0;
  uint32_t size = p->x * p->y * 4;
  if (p->type & WEB_RLE_FLAG)
    return p->bytes >= 8 && p->bytes % 8 == 0 && p->bytes <= size / 2;
  return p->bytes == size;
}
