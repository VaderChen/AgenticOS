#pragma once
#include <stdint.h>
#include <string.h>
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
  WEB_GAME_REQUEST,
  WEB_GAME_REPLY,
  WEB_EDITOR_REQUEST,
  WEB_EDITOR_REPLY,
  WEB_EDITOR_CHECK_CLOSE,
  WEB_EDITOR_POINTER_DOWN,
  WEB_EDITOR_POINTER_MOVE,
  WEB_EDITOR_POINTER_UP,
  WEB_EDITOR_WHEEL_UP,
  WEB_EDITOR_WHEEL_DOWN,
  WEB_EDITOR_OPEN,
  WEB_EDITOR_FILE_LIMIT = 512 * 1024,
  WEB_EDITOR_REPLY_LIMIT = 4 * 1024 * 1024,
  WEB_GAME_LIMIT = 512,
  WEB_GAME_MAX_INDEX = 19 * 19 - 1,
  WEB_RLE_FLAG = 256,
  WEB_RLE_DELTA_FLAG = 512,
  WEB_RAW_DELTA_FLAG = 1024,
  WEB_RLE_SUPPORT = 1,
  /* READY 與 FEATURES 的能力位元。FEATURES.y 為 1 表示目前只需預熱。 */
  WEB_DIRECT_LOAD = 2,
  WEB_RLE_DELTA_SUPPORT = 4,
  WEB_RAW_DELTA_SUPPORT = 8,
  WEB_KEY_CONTROL_SUPPORT = 16,
  WEB_EDITOR_SUPPORT = 32,
  WEB_EDITOR_OPEN_SUPPORT = 64,
  WEB_KEY_CONTROL = 1u << 16,
  WEB_KEY_SHIFT = 1u << 17,
  WEB_RLE_DELTA_MAX = 128 * 1024,
  WEB_RLE_DELTA_HEADER = 2,
  WEB_RAW_DELTA_MAX = 128 * 1024,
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
/* 共享畫格以位元組提供，起始位址可以未對齊。 */
static inline uint32_t web_read_color(const uint8_t *bytes, uint32_t index) {
  uint32_t color;
  memcpy(&color, bytes + (size_t)index * sizeof color, sizeof color);
  return color;
}
/* 原始畫格的增量保存第一個變更位置及連續像素。首尾以固定大小比對，
   來源由 WPE 提供時不必對齊到 uint32_t。 */
struct WebPixelSpan { uint32_t start, count; };
static inline struct WebPixelSpan web_changed_pixels(const void *previous, const void *next,
                                                      uint32_t count) {
  const uint8_t *a = previous, *b = next;
  const size_t pixel = sizeof(uint32_t);
  const uint32_t block = 64;
  uint32_t start = 0, end = count;
  while (end - start >= block &&
         !memcmp(a + (size_t)start * pixel, b + (size_t)start * pixel, block * pixel))
    start += block;
  while (start < end && web_read_color(a, start) == web_read_color(b, start))
    start++;
  while (end - start >= block &&
         !memcmp(a + (size_t)(end - block) * pixel, b + (size_t)(end - block) * pixel, block * pixel))
    end -= block;
  while (end > start && web_read_color(a, end - 1) == web_read_color(b, end - 1))
    end--;
  return (struct WebPixelSpan){start, end - start};
}

struct WebRunPack { uint32_t pixel, words; };

/* 以完整色段暫停在容量邊界，擴充後從同一像素繼續。 */
static inline int web_pack_into(uint32_t *out, const void *data, uint32_t count,
                                uint32_t capacity, struct WebRunPack *pack) {
  const uint8_t *pixels = data;
  uint32_t i = pack->pixel, words = pack->words;
  while (i < count && words + 2 <= capacity) {
    uint32_t start = i++, color = web_read_color(pixels, start);
    if (i < count && web_read_color(pixels, i) == color) {
      ++i;
      /* 連續底色一次比較八個像素，尾端與短色段逐像素確認。 */
      const uint32_t same[8] = {color, color, color, color, color, color, color, color};
      while (count - i >= 8 && !memcmp(pixels + (size_t)i * sizeof color, same, sizeof same))
        i += 8;
      while (i < count && web_read_color(pixels, i) == color)
        ++i;
    }
    out[words++] = i - start;
    out[words++] = color;
  }
  *pack = (struct WebRunPack){i, words};
  return i == count;
}

/* 每一段以兩個字儲存像素個數與顏色。只有畫格能縮小一半時才使用。 */
static inline uint32_t web_pack_runs(uint32_t *out, const void *data,
                                     uint32_t count) {
  struct WebRunPack pack = {0};
  return web_pack_into(out, data, count, count / 2, &pack) ? pack.words : 0;
}
/* 一次消耗完整的色段，used 是同一畫格已解出的像素數。 */
static inline int web_append_runs(uint32_t *out, uint32_t count, uint32_t *used,
                                  const uint32_t *runs, uint32_t words) {
  if (words % 2 || *used > count)
    return 0;
  uint32_t pos = *used;
  for (uint32_t i = 0; i < words; i += 2) {
    uint32_t n = runs[i], color = runs[i + 1];
    if (!n || n > count - pos)
      return 0;
    while (n--)
      out[pos++] = color;
  }
  *used = pos;
  return 1;
}
static inline int web_unpack_runs(uint32_t *out, uint32_t count,
                                  const uint32_t *runs, uint32_t words) {
  uint32_t used = 0;
  return web_append_runs(out, count, &used, runs, words) && used == count;
}
/* 增量前兩個字記錄保留的首尾字數，後續沿用完整色段的格式。 */
struct WebRunDelta { uint32_t prefix, suffix; };

static inline uint32_t web_delta_limit(uint32_t w, uint32_t h) {
  uint32_t pixels = w * h;
  return pixels < WEB_RLE_DELTA_MAX ? pixels : WEB_RLE_DELTA_MAX;
}

static inline struct WebRunDelta web_match_runs(const uint32_t *previous,
                                                uint32_t old_words,
                                                const uint32_t *next,
                                                uint32_t words) {
  if (words == old_words && !memcmp(previous, next, words * sizeof *next))
    return (struct WebRunDelta){words, 0};
  struct WebRunDelta part = {0, 0};
  uint32_t shared = old_words < words ? old_words : words;
  while (part.prefix < shared &&
         !memcmp(previous + part.prefix, next + part.prefix, 2 * sizeof *next))
    part.prefix += 2;
  while (part.suffix < shared - part.prefix &&
         !memcmp(previous + old_words - part.suffix - 2,
                 next + words - part.suffix - 2, 2 * sizeof *next))
    part.suffix += 2;
  return part;
}

/* 驗證參照範圍與重建後大小。只接受比重建畫格小的增量。 */
static inline uint32_t web_delta_words(struct WebRunDelta part, uint32_t old_words,
                                       uint32_t replacement, uint32_t limit) {
  if ((part.prefix | part.suffix | replacement) & 1 || part.prefix > old_words ||
      part.suffix > old_words - part.prefix)
    return 0;
  uint32_t retained = part.prefix + part.suffix;
  if (retained <= WEB_RLE_DELTA_HEADER || retained > limit ||
      replacement > limit - retained)
    return 0;
  return retained + replacement;
}

/* 呼叫端須先驗證大小，並將 target 擴充至可容納完整色段。 */
static inline void web_restore_delta(uint32_t *target, const uint32_t *previous,
                                     uint32_t old_words, struct WebRunDelta part,
                                     uint32_t replacement) {
  memmove(target + part.prefix, target + WEB_RLE_DELTA_HEADER,
          replacement * sizeof *target);
  memcpy(target, previous, part.prefix * sizeof *target);
  memcpy(target + part.prefix + replacement, previous + old_words - part.suffix,
         part.suffix * sizeof *target);
}

static inline int web_valid_frame(const struct WebPacket *p) {
  uint32_t type = p->type & ~(WEB_RLE_FLAG | WEB_RLE_DELTA_FLAG | WEB_RAW_DELTA_FLAG);
  if ((type != WEB_FRAME && type != WEB_FRAME_DMA) || !web_size(p->x, p->y))
    return 0;
  uint32_t size = p->x * p->y * 4;
  if (p->type & WEB_RAW_DELTA_FLAG)
    return !(p->type & (WEB_RLE_FLAG | WEB_RLE_DELTA_FLAG)) &&
           p->bytes >= 4 && p->bytes % 4 == 0 &&
           p->bytes <= WEB_RAW_DELTA_MAX && p->bytes <= size / 2;
  if (p->type & WEB_RLE_DELTA_FLAG)
    return (p->type & WEB_RLE_FLAG) && p->bytes >= WEB_RLE_DELTA_HEADER * 4 &&
           p->bytes % 8 == 0 && p->bytes <= web_delta_limit(p->x, p->y);
  if (p->type & WEB_RLE_FLAG)
    return p->bytes >= 8 && p->bytes % 8 == 0 && p->bytes <= size / 2;
  return p->bytes == size;
}
