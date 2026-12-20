#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

/* 只用於由接收端獨佔的匿名畫布。閒置時逐段收回實體頁，不改變畫布
 * 位址。呼叫端須先解除所有顯示引用，並在任何讀寫、換尺寸之前還原。 */
enum {
  IDLE_CANVAS_LIMIT = 1920 * 1200,
  IDLE_SLICE = 128 * 1024 / sizeof(uint32_t),
  IDLE_BLOCK = 16,
  IDLE_SLICE_COUNT = (IDLE_CANVAS_LIMIT + IDLE_SLICE - 1) / IDLE_SLICE,
  IDLE_SLICE_DELAY_MS = 4,
  IDLE_CANVAS_DELAY_MS = 2000,
  /* 兩半以各兩個位元表示，雙複製為 0，雙原值為 10。其餘類別共用剩下的編號。 */
  IDLE_PREVIOUS_ROW = 0, IDLE_LITERAL = 10, IDLE_SOLID, IDLE_REPEAT_COLOR,
  IDLE_SPARSE, IDLE_RGB, IDLE_OPAQUE,
  IDLE_HALF_COPY = 0, IDLE_HALF_DELTA, IDLE_HALF_RAW,
  IDLE_FLAT_SLICE = UINT16_MAX
};
struct IdleCanvas {
  uint32_t *base;
  uint64_t deadline;
  unsigned count, stride, page, next, released, spare_end;
  /* 零表示原樣保留。整段同色時只保留顏色，其他段記錄開頭略過的像素數。 */
  uint16_t skip[IDLE_SLICE_COUNT];
  /* 單色時為顏色，否則非零表示首段資料借用後方頁面的起點（相對 base）。 */
  uint32_t extra[IDLE_SLICE_COUNT];
};
_Static_assert(IDLE_SLICE < IDLE_FLAT_SLICE, "畫布偏移量需保留單色識別值");

static inline void idle_canvas_clear(struct IdleCanvas *c) {
  *c = (struct IdleCanvas){0};
}

/* 每半塊有八個像素。每個位元組各自做模 256 減法，保留透明度與色序。
 * 加偏移後能以四位元表示才壓縮，否則逐字保留，不削減色階。 */
typedef uint8_t IdleBytes __attribute__((vector_size(16)));
static inline IdleBytes idle_load(const uint32_t *p) {
  IdleBytes v;
  __builtin_memcpy(&v, p, sizeof v);
  return v;
}
static inline bool idle_any(IdleBytes v) {
  uint64_t words[2];
  __builtin_memcpy(words, &v, sizeof v);
  return (words[0] | words[1]) != 0;
}
static inline unsigned idle_half_kind(IdleBytes a, IdleBytes b) {
  if (!idle_any(a | b)) return IDLE_HALF_COPY;
  return idle_any(((a + 8) | (b + 8)) & 0xf0) ? IDLE_HALF_RAW : IDLE_HALF_DELTA;
}
/* 不同色的區塊分成兩半，各用兩個位元記錄相同、色差或原值。
 * 編碼值也代表所占的 16 位元組單位數，量完空間才開始寫回。 */
static inline unsigned idle_classify(const uint32_t *at, unsigned stride, unsigned *used) {
  const uint32_t *above = at - stride;
  IdleBytes a = idle_load(at) - idle_load(above);
  IdleBytes c = idle_load(at + 8) - idle_load(above + 8);
  /* 任一高位同時出現在兩半，可確定兩邊都有無法壓縮的通道。 */
  if (!idle_any((a + 8) & (c + 8) & 0xf0)) {
    IdleBytes b = idle_load(at + 4) - idle_load(above + 4);
    IdleBytes d = idle_load(at + 12) - idle_load(above + 12);
    if (!idle_any(a | b | c | d)) return IDLE_PREVIOUS_ROW;
    unsigned left = idle_half_kind(a, b), right = idle_half_kind(c, d);
    if (left != IDLE_HALF_RAW || right != IDLE_HALF_RAW) {
      *used += 4 * (left + right);
      return left | (right << 2);
    }
  }
  *used += IDLE_BLOCK;
  return IDLE_LITERAL;
}
static inline uint32_t *idle_write_half(uint32_t *dst, const uint32_t *at, unsigned stride,
                                        unsigned kind) {
  if (kind == IDLE_HALF_DELTA) {
    IdleBytes lo = idle_load(at) - idle_load(at - stride) + 8;
    IdleBytes hi = idle_load(at + 4) - idle_load(at + 4 - stride) + 8;
    IdleBytes packed = lo | (hi << 4);
    dst -= 4;
    __builtin_memcpy(dst, &packed, sizeof packed);
  } else if (kind == IDLE_HALF_RAW) {
    dst -= 8;
    __builtin_memmove(dst, at, 8 * sizeof *dst);
  }
  return dst;
}
static inline const uint32_t *idle_read_half(uint32_t *at, const uint32_t *src, unsigned stride,
                                             unsigned kind) {
  if (kind == IDLE_HALF_COPY) {
    __builtin_memcpy(at, at - stride, 8 * sizeof *at);
  } else if (kind == IDLE_HALF_DELTA) {
    IdleBytes packed = idle_load(src);
    IdleBytes lo = idle_load(at - stride) + (packed & 15) - 8;
    IdleBytes hi = idle_load(at + 4 - stride) + (packed >> 4) - 8;
    __builtin_memcpy(at, &lo, sizeof lo);
    __builtin_memcpy(at + 4, &hi, sizeof hi);
    src += 4;
  } else {
    __builtin_memmove(at, src, 8 * sizeof *at);
    src += 8;
  }
  return src;
}
_Static_assert(IDLE_BLOCK == 16 && IDLE_HALF_RAW == 2, "每半塊使用零、四或八個字");

/* 字形邊緣和細線常只改變幾個像素。每個位元代表一個完整的 32 位元像素，
 * 不區分 RGB、RGBA 或透明度。畫布的第一列不使用此編碼。 */
typedef uint32_t IdlePixels __attribute__((vector_size(16)));
static inline unsigned idle_changes(const uint32_t *at, unsigned stride) {
  const IdlePixels bits = {1, 2, 4, 8};
  IdlePixels mask = {0};
  for (unsigned i = 0; i < IDLE_BLOCK; i += 4) {
    IdlePixels a = (IdlePixels)idle_load(at + i);
    IdlePixels b = (IdlePixels)idle_load(at + i - stride);
    mask |= (IdlePixels)(a != b) & (bits << i);
  }
  return mask[0] | mask[1] | mask[2] | mask[3];
}

static inline uint32_t *idle_write_changes(uint32_t *dst, const uint32_t *at, unsigned mask) {
  /* 原地編碼時輸出可能覆蓋本塊，先從最高位往左搬。 */
  for (unsigned remaining = mask; remaining;) {
    unsigned bit = 31u - (unsigned)__builtin_clz(remaining);
    *--dst = at[bit];
    remaining ^= 1u << bit;
  }
  *--dst = mask;
  return dst;
}

static inline const uint32_t *idle_read_changes(uint32_t *at, const uint32_t *src, unsigned stride) {
  /* 先在暫存區疊上差異，再寫回整塊，避免蓋掉尚未展開的資料。 */
  uint32_t block[IDLE_BLOCK];
  __builtin_memcpy(block, at - stride, sizeof block);
  for (unsigned mask = *src++; mask; mask &= mask - 1)
    block[__builtin_ctz(mask)] = *src++;
  __builtin_memcpy(at, block, sizeof block);
  return src;
}

/* 先收齊來源才寫回，允許來源與目的重疊。每組各四個像素。 */
static inline unsigned idle_rgb_kind(const uint32_t *p) {
  IdlePixels a = (IdlePixels)idle_load(p), b = (IdlePixels)idle_load(p+4);
  IdlePixels c = (IdlePixels)idle_load(p+8), d = (IdlePixels)idle_load(p+12);
  if (!idle_any((IdleBytes)((a | b | c | d) >> 24))) return IDLE_RGB;
  if (!idle_any((IdleBytes)(~(a & b & c & d) >> 24))) return IDLE_OPAQUE;
  return IDLE_LITERAL;
}
static inline void idle_write_rgb(uint32_t *dst, const uint32_t *p) {
  IdlePixels a = (IdlePixels)idle_load(p), b = (IdlePixels)idle_load(p+4);
  IdlePixels c = (IdlePixels)idle_load(p+8), d = (IdlePixels)idle_load(p+12);
  IdlePixels x = (a & 0xffffffu) | (b << 24);
  IdlePixels y = ((b >> 8) & 0xffffu) | (c << 16);
  IdlePixels z = ((c >> 16) & 0xffu) | (d << 8);
  __builtin_memcpy(dst, &x, 16);
  __builtin_memcpy(dst+4, &y, 16);
  __builtin_memcpy(dst+8, &z, 16);
}
static inline void idle_read_rgb(uint32_t *p, const uint32_t *src, unsigned kind) {
  IdlePixels x = (IdlePixels)idle_load(src), y = (IdlePixels)idle_load(src+4), z = (IdlePixels)idle_load(src+8);
  uint32_t alpha = kind == IDLE_RGB ? 0 : 0xff000000u;
  IdlePixels a = (x & 0xffffffu) | alpha;
  IdlePixels b = (((x >> 24) | (y << 8)) & 0xffffffu) | alpha;
  IdlePixels c = (((y >> 16) | (z << 16)) & 0xffffffu) | alpha;
  IdlePixels d = (z >> 8) | alpha;
  __builtin_memcpy(p, &a, 16);
  __builtin_memcpy(p+4, &b, 16);
  __builtin_memcpy(p+8, &c, 16);
  __builtin_memcpy(p+12, &d, 16);
}

/* 每頁至少 1024 個像素，共 64 個類別。前後兩組各 16 筆合為一個向量。 */
_Static_assert(IDLE_OPAQUE <= 15, "類別碼需能放進四位元");
static inline void idle_write_kinds(uint32_t *p,const uint8_t *kinds,unsigned blocks) {
  for (unsigned i=0; i<blocks; i+=32) {
    IdleBytes a,b;
    __builtin_memcpy(&a, kinds+i, 16);
    __builtin_memcpy(&b, kinds+i+16, 16);
    a |= b << 4;
    __builtin_memcpy(p+i/8, &a, 16);
  }
}
static inline void idle_read_kinds(uint8_t *kinds,const uint32_t *p,unsigned blocks) {
  for (unsigned i=0; i<blocks; i+=32) {
    IdleBytes pair=idle_load(p+i/8), a=pair & 15, b=pair >> 4;
    __builtin_memcpy(kinds+i, &a, 16);
    __builtin_memcpy(kinds+i+16, &b, 16);
  }
}

static inline void idle_unpack(uint32_t *p, unsigned n, unsigned stride, unsigned skip) {
  uint8_t kinds[IDLE_SLICE / IDLE_BLOCK];
  unsigned blocks = n / IDLE_BLOCK;
  idle_read_kinds(kinds, p + skip, blocks);
  const uint32_t *src = p + skip + blocks / 8;
  uint32_t color = 0;
  for (unsigned i = 0; i < blocks; ++i) {
    if (kinds[i] == IDLE_SOLID || kinds[i] == IDLE_REPEAT_COLOR) {
      if (kinds[i] == IDLE_SOLID) color = *src++;
      unsigned end = i + 1;
      while (end < blocks && kinds[end] == IDLE_REPEAT_COLOR) ++end;
      unsigned pixels = (end - i) * IDLE_BLOCK;
      for (unsigned j = 0; j < pixels; ++j) p[j] = color;
      p += pixels;
      i = end - 1;
      continue;
    } else if (kinds[i] == IDLE_PREVIOUS_ROW) {
      __builtin_memcpy(p, p - stride, IDLE_BLOCK * sizeof *p);
    } else if (kinds[i] >= IDLE_RGB) {
      idle_read_rgb(p, src, kinds[i]);
      src += 12;
    } else if (kinds[i] == IDLE_SPARSE) {
      src = idle_read_changes(p, src, stride);
    } else if (kinds[i] < IDLE_LITERAL) {
      src = idle_read_half(p, src, stride, kinds[i] & 3);
      src = idle_read_half(p + 8, src, stride, (kinds[i] >> 2) & 3);
    } else {
      /* 未壓縮區塊在移動時可能與本身重疊。 */
      __builtin_memmove(p, src, IDLE_BLOCK * sizeof *p);
      src += IDLE_BLOCK;
    }
    p += IDLE_BLOCK;
  }
}

static inline void idle_canvas_restore(struct IdleCanvas *c) {
  c->deadline = 0;
  if (!c->base) return;
  for (unsigned start = c->count - c->next; c->released && start < c->count; start += IDLE_SLICE) {
    unsigned skip = c->skip[start / IDLE_SLICE];
    if (skip) {
      unsigned n = c->count - start;
      if (n > IDLE_SLICE) n = IDLE_SLICE;
      uint32_t extra = c->extra[start / IDLE_SLICE];
      if (skip == IDLE_FLAT_SLICE) {
        /* 私有匿名頁經 MADV_DONTNEED 後讀回就是零。 */
        if (extra) for (unsigned i = 0; i < n; ++i) c->base[start+i] = extra;
      } else {
        /* 依畫布順序還原。借出的空間位於更後段，解開該段前必已取回。 */
        if (extra) __builtin_memcpy(c->base + start + skip, c->base + extra,
                                    (c->page - skip % c->page) * sizeof *c->base);
        idle_unpack(c->base + start, n, c->stride, skip);
      }
    }
  }
  idle_canvas_clear(c);
}

static inline unsigned idle_pack(uint32_t *p, unsigned n, unsigned stride, unsigned page, unsigned prefix,
                                 uint16_t *offset, uint32_t *extra, unsigned *spare_end) {
  /* 每個區塊只存一個類別。先量空間，無法退還四分之一時不動原圖。 */
  uint8_t kinds[IDLE_SLICE / IDLE_BLOCK];
  uint16_t changes[IDLE_SLICE / IDLE_BLOCK];
  unsigned blocks = n / IDLE_BLOCK, used = blocks / 8, saved = 0;
  uint32_t color = 0;
  bool uniform = true;
  for (unsigned i = 0; i < blocks; ++i) {
    changes[i] = 0;
    const uint32_t *at = p + i * IDLE_BLOCK;
    /* 連續底色只寫一次。文字或圖片區塊不會改變最近的單色值。 */
    IdlePixels fill = {*at, *at, *at, *at};
    IdleBytes solid = (IdleBytes)fill;
    if (!idle_any((idle_load(at) ^ solid) | (idle_load(at + 4) ^ solid) |
                  (idle_load(at + 8) ^ solid) | (idle_load(at + 12) ^ solid))) {
      if (color == *at) kinds[i] = IDLE_REPEAT_COLOR;
      else {
        if (i) uniform = false;
        color = *at;
        kinds[i] = IDLE_SOLID;
        ++used;
      }
      continue;
    }
    uniform = false;
    unsigned words = 0;
    if (prefix + i * IDLE_BLOCK >= stride) kinds[i] = idle_classify(at, stride, &words);
    else { kinds[i] = IDLE_LITERAL; words = IDLE_BLOCK; }
    if (words == IDLE_BLOCK) {
      kinds[i] = idle_rgb_kind(at);
      if (kinds[i] != IDLE_LITERAL) words = 12;
    }
    if (words >= 8 && prefix + i * IDLE_BLOCK >= stride) {
      /* 變動位置佔一個字，另外至少省下兩個字才值得逐點複製。 */
      unsigned mask = idle_changes(at, stride);
      unsigned sparse = 1 + (unsigned)__builtin_popcount(mask);
      if (sparse + 2 <= words) {
        changes[i] = (uint16_t)mask;
        saved += words - sparse;
        words = sparse;
      }
    }
    used += words;
    if (used > n * 3 / 4) return 0;
  }
  if (uniform) {
    if (madvise(p, n * sizeof *p, MADV_DONTNEED)) return 0;
    *extra = color;
    *offset = IDLE_FLAT_SLICE;
    return n * sizeof *p;
  }
  unsigned skip = n - used;
  /* 後方仍駐留的頁面若有足夠空間，可再退還本段一頁。只記最大一處空隙，
   * 不搜尋整張畫布，且每次只移動不到一頁。所有偏移量均以像素計。 */
  unsigned spare = *spare_end % page;
  unsigned drop = (skip + spare) / page * page;
  if (drop < n / 4) return 0;
  /* 只有多歸還完整頁面時才逐點搬移；否則保留整塊或半塊的向量編碼。 */
  if (saved <= skip + spare - drop) {
    skip -= saved;
    saved = 0;
  }

  /* 每塊最多佔原來的空間。由尾端往前寫，資料總是在尚未讀取的像素之後。
     還原時先取出類別表，再從前往後展開，不需另一張畫布。 */
  uint32_t *dst = p + n;
  for (unsigned i = blocks; i--;) {
    const uint32_t *at = p + i * IDLE_BLOCK;
    if (saved && changes[i]) {
      kinds[i] = IDLE_SPARSE;
      dst = idle_write_changes(dst, at, changes[i]);
    } else if (kinds[i] >= IDLE_RGB) {
      dst -= 12;
      idle_write_rgb(dst, at);
    } else if (kinds[i] == IDLE_LITERAL) {
      dst -= IDLE_BLOCK;
      __builtin_memmove(dst, at, IDLE_BLOCK * sizeof *p);
    } else if (kinds[i] > IDLE_PREVIOUS_ROW && kinds[i] < IDLE_LITERAL) {
      dst = idle_write_half(dst, at + 8, stride, (kinds[i] >> 2) & 3);
      dst = idle_write_half(dst, at, stride, kinds[i] & 3);
    } else if (kinds[i] == IDLE_SOLID) {
      *--dst = *at;
    }
  }
  idle_write_kinds(p + skip, kinds, blocks);
  unsigned spill = drop > skip ? drop - skip : 0;
  if (spill) __builtin_memcpy(p - prefix + *spare_end - spill, p + skip, spill * sizeof *p);
  if (madvise(p, drop * sizeof *p, MADV_DONTNEED)) {
    /* 回收失敗，本段原編碼仍完整，借用的空間也不必扣除。 */
    idle_unpack(p, n, stride, skip);
    return 0;
  }
  if (spill) *spare_end -= spill;
  else if (skip - drop > spare) *spare_end = prefix + skip;
  *extra = spill ? *spare_end : 0;
  *offset = (uint16_t)skip;
  return drop * sizeof *p;
}

/* 一次只處理一段。傳回 true 表示還有後續工作。已檢查過的密集畫面
   留到重新顯示或收到畫格時才重設，避免背景輪詢重做。 */
static inline bool idle_canvas_step(struct IdleCanvas *c, uint32_t *pixels,
                                    unsigned width, unsigned height) {
  if (!c->base) {
    if (!pixels || width < IDLE_BLOCK || !height || width > IDLE_CANVAS_LIMIT / height)
      return false;
    long bytes = sysconf(_SC_PAGESIZE);
    if (bytes < 4096 || bytes > 65536 || (bytes & (bytes - 1))) return false;
    unsigned page = (unsigned)bytes / sizeof *pixels;
    unsigned head = ((uintptr_t)0 - (uintptr_t)pixels) % (unsigned)bytes / sizeof *pixels;
    unsigned count = width * height;
    if (head >= count) return false;
    c->base = pixels + head;
    c->page = page;
    c->stride = width;
    c->count = (count - head) / page * page;
  }
  if (c->next >= c->count) return false;
  /* 從尾段往前收納，跨段的上一列仍是原圖。提早喚醒時從已收納區的
     起點往後還原，每個區塊都能直接引用上一列，無須另存列緩衝。 */
  unsigned end = c->count - c->next, index = (end - 1) / IDLE_SLICE;
  unsigned start = index * IDLE_SLICE, n = end - start;
  c->released += idle_pack(c->base + start, n, c->stride, c->page, start,
                           &c->skip[index], &c->extra[index], &c->spare_end);
  c->next += n;
  return c->next < c->count;
}

static inline unsigned idle_canvas_wait(struct IdleCanvas *c, uint32_t *pixels,
                                        unsigned width, unsigned height, uint64_t now,
                                        unsigned wait, void (*detach)(const uint32_t *)) {
  if ((c->base && c->next == c->count) || width < IDLE_BLOCK ||
      (size_t)width * height * sizeof *pixels <= 64 * 1024) return wait;
  if (!c->deadline) c->deadline = now + IDLE_CANVAS_DELAY_MS;
  if (now < c->deadline) {
    uint64_t left = c->deadline - now;
    return left < wait ? (unsigned)left : wait;
  }
  /* 有更近的輸入或繪圖時限時先讓出桌面。其餘背景視窗也能沿用此時限。 */
  if (wait <= IDLE_SLICE_DELAY_MS) return wait;
  if (!c->base) detach(pixels);
  bool more = idle_canvas_step(c, pixels, width, height);
  c->deadline = now + IDLE_SLICE_DELAY_MS;
  return more ? IDLE_SLICE_DELAY_MS : wait;
}
