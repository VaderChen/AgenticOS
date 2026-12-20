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
  WEB_SECONDARY_TAP,
  /* 引擎宣告支援後才傳送。x 為客體視窗可見狀態，y 和資料長度必須為零。 */
  WEB_VISIBILITY,
  WEB_VISIBILITY_SUPPORT = 1u << 29,
  WEB_SECONDARY_TAP_SUPPORT = 1u << 27,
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
  WEB_RAW_ROWS_FLAG = 4096,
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
  WEB_RAW_ROWS_SUPPORT = 1u << 26,
  WEB_ROW_GROUPS_SUPPORT = 1u << 28,
  WEB_REDUCED_MOTION_SUPPORT = 512,
  WEB_THEME_SUPPORT = 1024,
  WEB_DMA_SUPPORT = 2048,
  WEB_NATIVE_SIZE_SUPPORT = 4096,
  WEB_KEY_CONTROL = 1u << 16,
  WEB_KEY_SHIFT = 1u << 17,
  WEB_RLE_DELTA_MAX = 128 * 1024,
  WEB_RLE_DELTA_HEADER = 2,
  WEB_RAW_DELTA_MAX = 128 * 1024,
  WEB_RAW_ROWS_MAX = 512 * 1024,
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
  if (kind == WEB_VISIBILITY) return 0;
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
  __builtin_memcpy(&color, bytes + (size_t)index * sizeof color, sizeof color);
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

/* 分區以 64 像素為單位找出。兩端都不同的區塊可直接使用，否則縮至首尾異動。 */
static inline struct WebPixelSpan web_trim_span(const void *a,const void *b,uint32_t count) {
  if (count && web_read_color(a,0)!=web_read_color(b,0) &&
      web_read_color(a,count-1)!=web_read_color(b,count-1)) return (struct WebPixelSpan){0,count};
  return web_changed_pixels(a,b,count);
}

/* 外圍範圍過大時找出內部未變更的區塊。每個區段只帶起點、長度和像素。 */
static inline uint32_t web_split_pixels(const void *previous, const void *next,
                                        struct WebPixelSpan outer, uint32_t max_words,
                                        struct WebPixelSpan spans[WEB_RAW_MAX_SPANS], uint32_t *words) {
  const uint8_t *a = previous, *b = next;
  const uint32_t block = 64;
  const uint32_t large = 8 * block;
  uint32_t end = outer.start + outer.count, count = 0, used = 0;
  uint32_t probe = outer.start;
  for (uint32_t at = outer.start; at < end;) {
    uint32_t pixels = end - at < block ? end - at : block;
    size_t offset = (size_t)at * sizeof(uint32_t);
    if (web_read_color(a,at)==web_read_color(b,at) &&
        web_pixels_match(a + offset, b + offset, pixels)) {
      /* 長區塊比對失敗時，等找到下一個異動再恢復探測，避免重掃同一片像素。 */
      if (at >= probe && end - at >= large) {
        probe = at + large;
        offset += block * sizeof(uint32_t);
#ifdef __APPLE__
        /* 原生 Apple 發送端使用系統的長區塊比較，遇到不同位元組即可返回。 */
        if (!memcmp(a + offset, b + offset, (large - block) * sizeof(uint32_t))) pixels = large;
#else
        if (web_pixels_match(a + offset, b + offset, large - block)) pixels = large;
#endif
      }
    } else {
      probe = at;
      if (!count || spans[count - 1].start + spans[count - 1].count != at) {
        if (count == WEB_RAW_MAX_SPANS) return 0;
        spans[count++] = (struct WebPixelSpan){at, 0};
        used += 2;
      }
      used += pixels;
      /* 每段的首尾區塊各至少有一個像素變動。扣掉能裁掉的最大值後，
         若仍超出預算，密集畫格就不必繼續掃描。 */
      if (used > max_words && used - max_words > 2 * (block - 1) * count) return 0;
      spans[count - 1].count += pixels;
    }
    at += pixels;
  }
  if (count < 2) return 0;
  used = 0;
  for (uint32_t i = 0; i < count; ++i) {
    size_t offset = (size_t)spans[i].start * sizeof(uint32_t);
    struct WebPixelSpan exact = web_trim_span(a + offset, b + offset, spans[i].count);
    used += 2 + exact.count;
    if (used > max_words) return 0;
    spans[i].start += exact.start;
    spans[i].count = exact.count;
  }
  *words = used;
  return count;
}

/* 每位元代表一個變動像素。每列可能與相鄰列共用一個遮罩字，只保留指定範圍。
   回傳相對於 start 的位置，與 web_changed_pixels 一致。 */
static inline struct WebPixelSpan web_mask_range(const uint32_t *mask, unsigned start, unsigned width) {
  if (!width) return (struct WebPixelSpan){0,0};
  unsigned end = start + width - 1, first = start / 32, last = end / 32;
  uint32_t left = mask[first] & (UINT32_MAX << (start % 32));
  uint32_t right = mask[last] & (UINT32_MAX >> (31 - end % 32));
  if (first == last) {
    left &= right;
    right = left;
  }
  while (!left && first < last) {
    ++first;
    left = first == last ? right : mask[first];
  }
  if (!left) return (struct WebPixelSpan){width,0};
  while (!right && last > first) {
    --last;
    right = first == last ? left : mask[last];
  }
  unsigned x = first * 32 + __builtin_ctz(left);
  return (struct WebPixelSpan){x - start, (last + 1) * 32 - __builtin_clz(right) - x};
}

/* 從外框首像素開始檢查每一列。每段只含相鄰且左右邊界完全相同的變更列，
   不跨過空白列。來源可未對齊，失敗時不會改寫兩端的基底。 */
static inline unsigned web_find_rows_masked(const void *previous, const void *next,
                                     const uint32_t *mask,
                                     struct WebPixelSpan outer, unsigned stride,
                                     unsigned max_width, unsigned max_words, struct WebPixelSpan *parts,
                                     uint16_t *rows, unsigned *words) {
  const uint8_t *a = previous, *b = next;
  unsigned count = 0, used = 0;
  for (unsigned at = 0; at < outer.count;) {
    unsigned width = stride - (outer.start + at) % stride;
    if (width > outer.count - at) width = outer.count - at;
    size_t offset = (size_t)at * sizeof(uint32_t);
    struct WebPixelSpan line = mask ? web_mask_range(mask, outer.start + at, width) :
                                      web_changed_pixels(a + offset, b + offset, width);
    line.start += outer.start + at;
    at += width;
    if (!line.count) continue;
    if (line.count > max_width || line.count > max_words - used) return 0;
    used += line.count;
    if (count) {
      unsigned i = count - 1;
      if (parts[i].count == line.count && parts[i].start + rows[i] * stride == line.start) {
        ++rows[i];
        continue;
      }
    }
    if (count == WEB_RAW_MAX_SPANS || max_words - used < 3) return 0;
    used += 3;
    parts[count] = line;
    rows[count++] = 1;
  }
  *words = used;
  return count;
}

static inline unsigned web_find_rows(const void *previous, const void *next,
                                     struct WebPixelSpan outer, unsigned stride,
                                     unsigned max_width, unsigned max_words, struct WebPixelSpan *parts,
                                     uint16_t *rows, unsigned *words) {
  return web_find_rows_masked(previous,next,NULL,outer,stride,max_width,max_words,parts,rows,words);
}

static inline struct WebPixelSpan web_row_union(struct WebPixelSpan top, struct WebPixelSpan below,
                                                 unsigned shift) {
  below.start -= shift;
  unsigned left = top.start < below.start ? top.start : below.start;
  unsigned right = top.start + top.count;
  if (below.start + below.count > right) right = below.start + below.count;
  return (struct WebPixelSpan){left, right - left};
}

/* 快用完分區時才合併已完成的帶。逐對檢查相鄰帶，每欄的聯集必須仍互不相交，
   且像素面積最多增加一倍。只操作描述子，不重讀畫格或 Metal 遮罩。 */
static inline unsigned web_compact_row_groups(struct WebPixelSpan *parts, uint16_t *rows,
                                               unsigned count, unsigned stride,
                                               unsigned max_words, unsigned *used) {
  unsigned read = 0, write = 0;
  while (read < count) {
    unsigned y = parts[read].start / stride, mid = read + 1;
    while (mid < count && parts[mid].start / stride == y) ++mid;
    unsigned n = mid - read, end = mid;
    while (end < count && parts[end].start / stride == y + rows[read]) ++end;
    if (end - mid == n) {
      unsigned height = rows[read] + rows[mid], before = 0, after = 0, edge = 0;
      unsigned shift = rows[read] * stride;
      for (unsigned i = 0; i < n; ++i) {
        struct WebPixelSpan a = parts[read+i], b = parts[mid+i];
        struct WebPixelSpan merged = web_row_union(a,b,shift);
        if (merged.start < edge) { after = 0; break; }
        edge = merged.start + merged.count;
        before += rows[read] * a.count + rows[mid] * b.count;
        after += height * merged.count;
      }
      if (after && after <= 2*before && after <= max_words - *used + before + 3*n) {
        *used = *used - before - 3*n + after;
        for (unsigned i = 0; i < n; ++i) {
          parts[write] = web_row_union(parts[read+i],parts[mid+i],shift);
          rows[write++] = height;
        }
        read = end;
        continue;
      }
    }
    if (write != read) {
      memmove(parts+write, parts+read, n * sizeof *parts);
      memmove(rows+write, rows+read, n * sizeof *rows);
    }
    write += n;
    read = mid;
  }
  return write;
}

/* 同一列的變更可能相距很遠。將畫面按列分帶，逐格檢查變更的左右界，
   保留小間隙以減少描述子。只有相鄰且整帶輪廓一致時才延長前一組矩形。
   previous、next 皆指向完整畫格，來源可以未對齊。 */
static inline unsigned web_scan_row_groups(const void *previous, const void *next,
                                          const uint32_t *mask,
                                          unsigned y, unsigned bottom, unsigned stride, unsigned x0, unsigned x1,
                                          unsigned max_words, struct WebPixelSpan *parts,
                                          uint16_t *rows, unsigned *words) {
  enum { TILE = 64, BAND = 16, GAP = 8 };
  const uint8_t *a = previous, *b = next;
  unsigned columns = x1 - x0;
  /* 畫面大幅變動時儘早回到完整畫格。只用取樣決定是否放棄壓縮，
     不據此略過任何需傳送的像素。 */
  if (columns >= 64 && (bottom-y)*columns > max_words*2) {
    unsigned hits = 0;
    for (unsigned j = 1; j <= 3; ++j) {
      unsigned row = y + (bottom-y)*j/4;
      for (unsigned i = 1; i <= 7; ++i) {
        /* 每列錯開四點，避免規律的細格線剛好命中整組取樣。 */
        unsigned x = x0 + columns*i/8 + j*4 - 8;
        size_t pos = ((size_t)row * stride + x) * sizeof(uint32_t);
        hits += mask ? web_mask_range(mask, (unsigned)(pos / 4), 4).count != 0 :
                       !web_pixels_match(a + pos,b + pos,4);
      }
    }
    if (hits >= 14) return 0;
  }
  unsigned count = 0, used = 0, group = 0;
  while (y < bottom) {
    struct WebPixelSpan band[(WEB_MAX_EDGE + TILE - 1) / TILE];
    unsigned n = 0, height = bottom - y < BAND ? bottom - y : BAND;
    for (unsigned x = x0; x < x1; x += TILE) {
      unsigned width = x1 - x < TILE ? x1 - x : TILE;
      unsigned left = width, right = 0;
      for (unsigned r = 0; r < height; ++r) {
        size_t pos = ((size_t)(y + r) * stride + x) * sizeof(uint32_t);
        if (mask) {
          struct WebPixelSpan span = web_mask_range(mask, (unsigned)(pos / 4), width);
          if (span.count) {
            if (span.start < left) left = span.start;
            if (span.start + span.count > right) right = span.start + span.count;
            if (!left && right == width) break;
          }
          continue;
        }
        /* 同一帶先前已涵蓋的欄位一定會整段傳送，只需檢查它的兩端。 */
        if (!right) {
          if (web_pixels_match(a + pos,b + pos,width)) continue;
        } else if (web_pixels_match(a + pos,b + pos,left) &&
                   web_pixels_match(a + pos + right*4,b + pos + right*4,width-right)) {
          continue;
        }
        unsigned l = 0, h = width;
        while (l < left && web_read_color(a + pos,l) == web_read_color(b + pos,l)) ++l;
        while (h > right && web_read_color(a + pos,h-1) == web_read_color(b + pos,h-1)) --h;
        left = l;
        right = h;
        if (!left && right == width) break;
      }
      if (!right) continue;
      unsigned start = y * stride + x + left;
      if (n && start <= band[n-1].start + band[n-1].count + GAP)
        band[n-1].count = y * stride + x + right - band[n-1].start;
      else
        band[n++] = (struct WebPixelSpan){start,right-left};
    }
    int extend = n && n == count - group;
    for (unsigned i = 0; i < n; ++i) {
      unsigned j = group + i;
      used += height * band[i].count;
      if (extend && (parts[j].count != band[i].count ||
                     parts[j].start + rows[j] * stride != band[i].start))
        extend = 0;
    }
    if (!extend) used += n * 3;
    if (used > max_words) return 0;
    if (extend) {
      for (unsigned i = group; i < count; ++i) rows[i] += height;
    } else {
      if (count + n > WEB_RAW_MAX_SPANS) {
        count = web_compact_row_groups(parts,rows,count,stride,max_words,&used);
        if (count + n > WEB_RAW_MAX_SPANS) return 0;
      }
      group = count;
      for (unsigned i = 0; i < n; ++i) {
        parts[count] = band[i];
        rows[count++] = height;
      }
    }
    y += height;
  }
  *words = used;
  return count;
}

static inline unsigned web_find_row_groups_masked(const void *previous, const void *next,
                                          const uint32_t *mask,
                                          struct WebPixelSpan outer, unsigned stride,
                                          unsigned max_words, struct WebPixelSpan *parts,
                                          uint16_t *rows, unsigned *words) {
  if (!outer.count || !stride || stride > WEB_MAX_EDGE) return 0;
  return web_scan_row_groups(previous,next,mask,outer.start / stride,
                             (outer.start + outer.count - 1) / stride + 1,
                             stride,0,stride,max_words,parts,rows,words);
}

static inline unsigned web_find_row_groups(const void *previous, const void *next,
                                          struct WebPixelSpan outer, unsigned stride,
                                          unsigned max_words, struct WebPixelSpan *parts,
                                          uint16_t *rows, unsigned *words) {
  return web_find_row_groups_masked(previous,next,NULL,outer,stride,max_words,parts,rows,words);
}

/* 兩種來源沿用同一份分區與預算判斷。mask 存在時不重讀兩張畫格。
   僅在分帶至少再省下一半時，才取代已找到的寬矩形。 */
static inline unsigned web_plan_rows(const void *previous, const void *next, const uint32_t *mask,
                                     struct WebPixelSpan outer, unsigned stride, unsigned height,
                                     int groups, struct WebPixelSpan *parts, uint16_t *rows, unsigned *words) {
  *words = 0;
  if (!web_size(stride,height) || !outer.count || outer.start >= stride * height ||
      outer.count > stride * height - outer.start || (!mask && (!previous || !next))) return 0;
  unsigned limit = (outer.count + 1) / 2;
  if (limit > stride * height / 2) limit = stride * height / 2;
  if (limit > WEB_RAW_ROWS_MAX / 4) limit = WEB_RAW_ROWS_MAX / 4;
  const uint8_t *a = previous, *b = next;
  size_t offset = (size_t)outer.start * 4;
  unsigned count = web_find_rows_masked(mask ? NULL : a + offset, mask ? NULL : b + offset, mask,
                                        outer,stride,stride * 3 / 4,limit,parts,rows,words);
  if (!groups) return count;
  if (!count) return web_find_row_groups_masked(previous,next,mask,outer,stride,limit,parts,rows,words);
  if (*words < 16384) return count;
  /* 多個高度不同的欄位會先產生上、中、下數個矩形。只重查寬且中間留白的區域，
     既有窄區不必再掃描。候選結果要省下一半以上，失敗時原分區保持不變。 */
  for (unsigned i = 0; i < count && count < WEB_RAW_MAX_SPANS; ++i) {
    unsigned width = parts[i].count, area = width * rows[i];
    if (width < 128 || area < 4096) continue;
    unsigned mid = parts[i].start + (rows[i]/2)*stride + width/2 - 8;
    if (mask ? web_mask_range(mask,mid,16).count : !web_pixels_match(a+mid*4,b+mid*4,16)) continue;
    unsigned y = parts[i].start / stride, left = parts[i].start % stride, smaller = 0;
    struct WebPixelSpan split[WEB_RAW_MAX_SPANS];
    uint16_t lines[WEB_RAW_MAX_SPANS];
    unsigned n = web_scan_row_groups(previous,next,mask,y,y+rows[i],stride,left,left+width,
                                     (area+3)/2,split,lines,&smaller);
    if (!n || count+n-1 > WEB_RAW_MAX_SPANS) continue;
    unsigned tail = count-i-1;
    memmove(parts+i+n,parts+i+1,tail * sizeof *parts);
    memmove(rows+i+n,rows+i+1,tail * sizeof *rows);
    memcpy(parts+i,split,n * sizeof *parts);
    memcpy(rows+i,lines,n * sizeof *rows);
    *words = *words - area - 3 + smaller;
    count += n-1;
    i += n-1;
  }
  return count;
}

/* 每段的起點、寬度、列數之後依序排列緊密像素。保留新畫格作為下次基準時，傳入空的 base。 */
static inline void web_pack_rows(uint32_t *out, uint32_t *base, const void *pixels,
                                 unsigned stride, const struct WebPixelSpan *parts,
                                 const uint16_t *rows, unsigned count) {
  const uint8_t *source = pixels;
  for (unsigned i = 0; i < count; ++i) {
    unsigned pos = parts[i].start, width = parts[i].count;
    *out++ = pos;
    *out++ = width;
    *out++ = rows[i];
    size_t bytes = (size_t)width * sizeof *out;
    for (unsigned y = 0; y < rows[i]; ++y, pos += stride) {
      memcpy(out, source + (size_t)pos * sizeof *out, bytes);
      if (base) memcpy(base + pos, out, bytes);
      out += width;
    }
  }
}

enum WebSpansResult { WEB_SPANS_INVALID, WEB_SPANS_SAME, WEB_SPANS_CHANGED };

/* 預設只接受依畫格位置排序的完整矩形。雙端支援分帶時，同一帶內允許
   左右並列的矩形，起始列與高度必須一致且不能相交。先驗證全部再搬移。 */
static inline enum WebSpansResult web_apply_rows(uint32_t *target, unsigned stride, unsigned height,
                                                 const uint32_t *patch, unsigned words, int groups,
                                                 struct WebPixelSpan *extent, struct WebPixelSpan *parts,
                                                 uint16_t *rows, unsigned *changed) {
  if (!web_size(stride, height) || words > WEB_RAW_ROWS_MAX / 4) return WEB_SPANS_INVALID;
  unsigned pixels = stride * height, end = 0, count = 0, prior = 0;
  for (unsigned at = 0; at < words;) {
    if (words - at < 4 || ++count > WEB_RAW_MAX_SPANS) return WEB_SPANS_INVALID;
    unsigned pos = patch[at], width = patch[at + 1], n = patch[at + 2];
    if (pos >= pixels || !width || width > stride - pos % stride ||
        !n || n > height - pos / stride || n > (words - at - 3) / width)
      return WEB_SPANS_INVALID;
    if (pos < end && (!groups || n != patch[prior+2] ||
        pos / stride != patch[prior] / stride || pos < patch[prior] + patch[prior+1]))
      return WEB_SPANS_INVALID;
    prior = at;
    end = pos + (n - 1) * stride + width;
    at += 3 + n * width;
  }
  if (!count) return WEB_SPANS_INVALID;
  unsigned begin = pixels;
  count = end = 0;
  for (unsigned at = 0; at < words;) {
    unsigned pos = patch[at], width = patch[at + 1], n = patch[at + 2];
    at += 3;
    unsigned first = n, last = 0;
    for (unsigned y = 0; y < n; ++y, at += width) {
      uint32_t *dest = target + pos + y * stride;
      size_t bytes = (size_t)width * sizeof *dest;
      if (!memcmp(dest, patch + at, bytes)) continue;
      memcpy(dest, patch + at, bytes);
      if (first == n) first = y;
      last = y + 1;
    }
    if (!last) continue;
    parts[count] = (struct WebPixelSpan){pos + first * stride, width};
    /* 去除未變的上下列後，同帶矩形的實際變更次序可能反轉。 */
    if (parts[count].start < begin) begin = parts[count].start;
    rows[count++] = last - first;
    unsigned after = pos + (last - 1) * stride + width;
    if (after > end) end = after;
  }
  *changed = count;
  *extent = count ? (struct WebPixelSpan){begin, end - begin}
                  : (struct WebPixelSpan){0, 0};
  return count ? WEB_SPANS_CHANGED : WEB_SPANS_SAME;
}

/* 先驗證所有區段的順序與範圍，避免後半段損毀時只更新部分已顯示的內容。 */
static inline enum WebSpansResult web_apply_raw_regions(uint32_t *target, uint32_t pixels,
                                                      const uint32_t *patch, uint32_t words,
                                                      struct WebPixelSpan *extent,
                                                      struct WebPixelSpan *changes, unsigned *changed) {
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
  unsigned n=0;
  uint32_t first=0,end=0;
  for (uint32_t at=0; at<words;) {
    uint32_t start=patch[at], length=patch[at+1];
    const uint32_t *source=patch+at+2;
    struct WebPixelSpan diff=web_trim_span(target+start,source,length);
    if (diff.count) {
      start+=diff.start;
      memcpy(target+start,source+diff.start,(size_t)diff.count*sizeof *target);
      if (!n) first=start;
      end=start+diff.count;
      if (changes) changes[n]=(struct WebPixelSpan){start,diff.count};
      ++n;
    }
    at+=2+length;
  }
  if (extent) *extent=(struct WebPixelSpan){first,end-first};
  if (changed) *changed=n;
  return n ? WEB_SPANS_CHANGED : WEB_SPANS_SAME;
}
static inline enum WebSpansResult web_apply_raw_spans(uint32_t *target, uint32_t pixels,
                                                      const uint32_t *patch, uint32_t words,
                                                      struct WebPixelSpan *extent) {
  return web_apply_raw_regions(target,pixels,patch,words,extent,NULL,NULL);
}

struct WebRunPack { uint32_t pixel, words; };

enum { WEB_RUN_SCRATCH_BYTES = 120 * 1024 };
struct WebRunHint { uint32_t pixels, words; };

/* 只記住上次用量。尺寸改變時從小暫存開始，穩定時預留四分之一。 */
static inline uint32_t web_run_capacity(uint32_t count, struct WebRunHint hint) {
  const uint32_t small = WEB_RUN_SCRATCH_BYTES / sizeof(uint32_t);
  uint64_t words = hint.pixels == count ? hint.words : 0;
  words += words / 4;
  if (words < small) words = small;
  return words < count / 2 ? (uint32_t)words : count / 2;
}

/* 首次不足時依已完成的像素估算全幅需求，至少加倍。第二次不足直接用上限。 */
static inline uint32_t web_run_growth(uint32_t count, uint32_t capacity,
                                      struct WebRunPack pack) {
  if (!pack.pixel) return count / 2;
  uint64_t words = (uint64_t)pack.words * count / pack.pixel;
  words += words / 4;
  if (words < 2ull * capacity) words = 2ull * capacity;
  return words < count / 2 ? (uint32_t)words : count / 2;
}

/* 每個相鄰色差必定多用一個色段。只在即將配置大型上限緩衝區時
 * 探測，且只以實際色差數拒絕壓縮。遇到低密度區段便回到正常編碼。
 * pack.pixel 位於新色段起點，故剩餘色段數為 1 加後續的色差數。 */
static inline int web_runs_over_budget(const void *data, uint32_t count,
                                       struct WebRunPack pack) {
  const uint8_t *pixels = data;
  uint32_t remaining = count / 4 - pack.words / 2;
  uint32_t at = pack.pixel;
  enum { BLOCK = 256 };
  while (count - at > BLOCK) {
    uint32_t changes = 0;
    for (uint32_t j = 0; j < BLOCK; ++j)
      changes += web_read_color(pixels, at + j) != web_read_color(pixels, at + j + 1);
    if (changes >= remaining) return 1;
    if (changes < BLOCK / 2) return 0;
    remaining -= changes;
    at += BLOCK;
  }
  return 0;
}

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
  const uint32_t raw_flags = WEB_RAW_DELTA_FLAG | WEB_RAW_SPANS_FLAG | WEB_RAW_ROWS_FLAG;
  const uint32_t raw = p->type & raw_flags;
  uint32_t type = p->type & ~(WEB_RLE_FLAG | WEB_RLE_DELTA_FLAG | raw_flags);
  if ((type != WEB_FRAME && type != WEB_FRAME_DMA) || !web_size(p->x, p->y))
    return 0;
  uint32_t size = p->x * p->y * 4;
  if (raw)
    return !(raw & (raw - 1)) &&
           !(p->type & (WEB_RLE_FLAG | WEB_RLE_DELTA_FLAG)) &&
           p->bytes >= (raw == WEB_RAW_SPANS_FLAG ? 24u : raw == WEB_RAW_ROWS_FLAG ? 16u : 4u) && p->bytes % 4 == 0 &&
           p->bytes <= (raw == WEB_RAW_ROWS_FLAG ? WEB_RAW_ROWS_MAX : WEB_RAW_DELTA_MAX) && p->bytes <= size / 2;
  if (p->type & WEB_RLE_DELTA_FLAG)
    return (p->type & WEB_RLE_FLAG) && p->bytes >= WEB_RLE_DELTA_HEADER * 4 &&
           p->bytes % 8 == 0 && p->bytes <= web_delta_limit(p->x, p->y);
  if (p->type & WEB_RLE_FLAG)
    return p->bytes >= 8 && p->bytes % 8 == 0 && p->bytes <= size / 2;
  return p->bytes == size;
}
