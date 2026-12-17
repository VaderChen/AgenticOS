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
  WEB_POINTER_HOVER,
  WEB_REDUCED_MOTION,
  WEB_THEME,
  WEB_FRAME_FD,
  WEB_DMA_MODE,
  WEB_SLIDE_ACTION,
  WEB_SLIDE_RANGE,
  WEB_DROP_TEXT,
  WEB_DROP_TEXT_SUPPORT = 1u << 25,
  WEB_DROP_TEXT_LIMIT = 16 * 1024,
  WEB_SLIDE_INK_SUPPORT = 131072,
  WEB_SLIDE_HIGHLIGHT_SUPPORT = 524288,
  WEB_SLIDE_REVERSE_SUPPORT = 16777216,
  WEB_SLIDE_BOOKMARK_SUPPORT = 8388608,
  WEB_SLIDE_REDO_SUPPORT = 4194304,
  WEB_SLIDE_SHUFFLE_SUPPORT = 2097152,
  WEB_SLIDE_HISTORY_SUPPORT = 1048576,
  WEB_SLIDE_COLOR_SUPPORT = 262144,
  WEB_SLIDE_POINTER_SUPPORT = 65536,
  WEB_SLIDE_RANGE_SUPPORT = 32768,
  WEB_SLIDE_SUPPORT = 8192,
  WEB_SLIDE_JUMP_SUPPORT = 16384,
  WEB_SLIDE_PAGE_MAX = 999999,
  WEB_EDITOR_FILE_LIMIT = 512 * 1024,
  WEB_EDITOR_REPLY_LIMIT = 4 * 1030 * 1024,
  WEB_GAME_LIMIT = 512,
  WEB_GAME_MAX_INDEX = 19 * 19 - 1,
  WEB_RLE_FLAG = 256,
  WEB_RLE_DELTA_FLAG = 512,
  WEB_RAW_DELTA_FLAG = 1024,
  WEB_RAW_SPANS_FLAG = 2048,
  WEB_RLE_SUPPORT = 1,
  /* READY 與 FEATURES 的能力位元。FEATURES.y 為 1 表示目前只需預熱。 */
  WEB_DIRECT_LOAD = 2,
  WEB_RLE_DELTA_SUPPORT = 4,
  WEB_RAW_DELTA_SUPPORT = 8,
  WEB_KEY_CONTROL_SUPPORT = 16,
  WEB_EDITOR_SUPPORT = 32,
  WEB_EDITOR_OPEN_SUPPORT = 64,
  WEB_POINTER_HOVER_SUPPORT = 128,
  WEB_RAW_SPANS_SUPPORT = 256,
  WEB_REDUCED_MOTION_SUPPORT = 512,
  WEB_THEME_SUPPORT = 1024,
  WEB_DMA_SUPPORT = 2048,
  WEB_NATIVE_SIZE_SUPPORT = 4096,
  WEB_KEY_CONTROL = 1u << 16,
  WEB_KEY_SHIFT = 1u << 17,
  WEB_RLE_DELTA_MAX = 128 * 1024,
  WEB_RLE_DELTA_HEADER = 2,
  WEB_RAW_DELTA_MAX = 128 * 1024,
  WEB_RAW_MAX_SPANS = 128,
  WEB_MAX_EDGE = 2048,
  WEB_MAX_DOCUMENT = 64 * 1024 * 1024,
  WEB_MAX_SCRIPT = WEB_MAX_DOCUMENT,
  WEB_LEGACY_PIXELS = 1024 * 768,
  WEB_MAX_PIXELS = 1920 * 1200
};
/* 只傳固定動作的編號，服務端不執行外部提供的程式碼。 */
static inline const char *web_slide_action(unsigned index) {
  static const char *const actions[] = {"start", "current", "next", "previous", "first", "last", "pause", "resume", "black", "reveal", "loop", "once", "manual", "3s", "5s", "10s", "15s", "30s", "60s", "end", "white", "laser", "pointer", "pen", "undoink", "clearink", "pen-red", "pen-blue", "pen-green", "pen-yellow", "pen-white", "pen-black", "highlighter", "back", "forward", "shuffle", "ordered", "redoink", "bookmark", "unbookmark", "nextmark", "prevmark", "reverse"};
  return index < sizeof actions/sizeof *actions ? actions[index] : NULL;
}
static inline unsigned web_command_limit(uint32_t kind) {
  if (kind == WEB_DROP_TEXT) return WEB_DROP_TEXT_LIMIT;
  if (kind == WEB_SCRIPT) return WEB_MAX_SCRIPT;
  if (kind == WEB_EDITOR_REPLY) return WEB_EDITOR_REPLY_LIMIT;
  return kind == WEB_LOAD ? WEB_MAX_DOCUMENT : 16000;
}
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
/* 只比較是否相等。WPE 的畫格位址可能未對齊到 16 個位元組。 */
static inline int web_pixels_match(const uint8_t *a, const uint8_t *b, uint32_t count) {
  typedef uint32_t Group __attribute__((vector_size(16)));
  Group different = {0};
  uint32_t at = 0;
  for (; at + 4 <= count; at += 4) {
    Group previous, next;
    __builtin_memcpy(&previous, a + (size_t)at * sizeof(uint32_t), sizeof previous);
    __builtin_memcpy(&next, b + (size_t)at * sizeof(uint32_t), sizeof next);
    different |= previous ^ next;
  }
  if ((different[0] | different[1] | different[2] | different[3]) != 0) return 0;
  return at == count || !memcmp(a + (size_t)at * sizeof(uint32_t), b + (size_t)at * sizeof(uint32_t),
                                (size_t)(count - at) * sizeof(uint32_t));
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
         web_pixels_match(a + (size_t)start * pixel, b + (size_t)start * pixel, block))
    start += block;
  while (start < end && web_read_color(a, start) == web_read_color(b, start))
    start++;
  while (end - start >= block &&
         web_pixels_match(a + (size_t)(end - block) * pixel, b + (size_t)(end - block) * pixel, block))
    end -= block;
  while (end > start && web_read_color(a, end - 1) == web_read_color(b, end - 1))
    end--;
  return (struct WebPixelSpan){start, end - start};
}

/* 外圍範圍過大時找出內部未變更的區塊。每個區段只帶起點、長度和像素。 */
static inline uint32_t web_split_pixels(const void *previous, const void *next,
                                        struct WebPixelSpan outer, uint32_t max_words,
                                        struct WebPixelSpan spans[WEB_RAW_MAX_SPANS], uint32_t *words) {
  const uint8_t *a = previous, *b = next;
  const uint32_t block = 64;
  const uint32_t large = 8 * block;
  uint32_t end = outer.start + outer.count, count = 0, used = 0;
  for (uint32_t at = outer.start; at < end;) {
    uint32_t pixels = end - at < block ? end - at : block;
    size_t offset = (size_t)at * sizeof(uint32_t);
    if (web_pixels_match(a + offset, b + offset, pixels)) {
      if (end - at >= large) {
        offset += block * sizeof(uint32_t);
#ifdef __APPLE__
        /* 原生 Apple 發送端使用系統的長區塊比較，遇到不同位元組即可返回。 */
        if (!memcmp(a + offset, b + offset, (large - block) * sizeof(uint32_t))) pixels = large;
#else
        if (web_pixels_match(a + offset, b + offset, large - block)) pixels = large;
#endif
      }
    } else {
      if (!count || spans[count - 1].start + spans[count - 1].count != at) {
        if (count == WEB_RAW_MAX_SPANS) return 0;
        spans[count++] = (struct WebPixelSpan){at, 0};
        used += 2;
      }
      used += pixels;
      if (used > max_words) return 0;
      spans[count - 1].count += pixels;
    }
    at += pixels;
  }
  *words = used;
  return count >= 2 ? count : 0;
}

enum WebSpansResult { WEB_SPANS_INVALID, WEB_SPANS_SAME, WEB_SPANS_CHANGED };

/* 先驗證所有區段的順序與範圍，避免後半段損毀時只更新部分已顯示的內容。 */
static inline enum WebSpansResult web_apply_raw_spans(uint32_t *target, uint32_t pixels,
                                                      const uint32_t *patch, uint32_t words,
                                                      struct WebPixelSpan *extent) {
  uint32_t previous_end = 0, count = 0;
  for (uint32_t at = 0; at < words;) {
    if (words - at < 3 || ++count > WEB_RAW_MAX_SPANS) return WEB_SPANS_INVALID;
    uint32_t start = patch[at], length = patch[at + 1];
    if (!length || start < previous_end || start >= pixels ||
        length > pixels - start || length > words - at - 2)
      return WEB_SPANS_INVALID;
    previous_end = start + length;
    at += 2 + length;
  }
  if (count < 2) return WEB_SPANS_INVALID;
  if (extent) *extent = (struct WebPixelSpan){patch[0], previous_end - patch[0]};
  enum WebSpansResult result = WEB_SPANS_SAME;
  for (uint32_t at = 0; at < words;) {
    uint32_t start = patch[at], length = patch[at + 1];
    size_t bytes = (size_t)length * sizeof *target;
    if (result == WEB_SPANS_CHANGED || memcmp(target + start, patch + at + 2, bytes)) {
      memcpy(target + start, patch + at + 2, bytes);
      result = WEB_SPANS_CHANGED;
    }
    at += 2 + length;
  }
  return result;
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
  const uint32_t raw_flags = WEB_RAW_DELTA_FLAG | WEB_RAW_SPANS_FLAG;
  uint32_t type = p->type & ~(WEB_RLE_FLAG | WEB_RLE_DELTA_FLAG | raw_flags);
  if ((type != WEB_FRAME && type != WEB_FRAME_DMA) || !web_size(p->x, p->y))
    return 0;
  uint32_t size = p->x * p->y * 4;
  if (p->type & raw_flags)
    return (p->type & raw_flags) != raw_flags &&
           !(p->type & (WEB_RLE_FLAG | WEB_RLE_DELTA_FLAG)) &&
           p->bytes >= (p->type & WEB_RAW_SPANS_FLAG ? 24u : 4u) && p->bytes % 4 == 0 &&
           p->bytes <= WEB_RAW_DELTA_MAX && p->bytes <= size / 2;
  if (p->type & WEB_RLE_DELTA_FLAG)
    return (p->type & WEB_RLE_FLAG) && p->bytes >= WEB_RLE_DELTA_HEADER * 4 &&
           p->bytes % 8 == 0 && p->bytes <= web_delta_limit(p->x, p->y);
  if (p->type & WEB_RLE_FLAG)
    return p->bytes >= 8 && p->bytes % 8 == 0 && p->bytes <= size / 2;
  return p->bytes == size;
}
