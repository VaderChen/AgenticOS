#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#if defined(__aarch64__) && defined(__ARM_NEON)
#include <arm_neon.h>
#elif defined(__x86_64__)
#include <cpuid.h>
#include <stdatomic.h>
#include <tmmintrin.h>
#endif

static inline uint32_t graphics_blend_channels(uint32_t products) {
    /* 每個 16 位元色頻分開四捨五入除以 255。最大中間值為 65407。 */
    const uint32_t mask = 0x00ff00ffu;
    products += 0x00800080u;
    return ((products + ((products >> 8) & mask)) >> 8) & mask;
}

typedef uint8_t GlyphCoverage4 __attribute__((vector_size(4)));
typedef uint8_t GlyphColor8 __attribute__((vector_size(8)));
typedef uint16_t GlyphChannel8 __attribute__((vector_size(16)));

static inline GlyphColor8 graphics_blend_glyph_half(GlyphColor8 previous, GlyphChannel8 tint,
                                                  GlyphColor8 alpha, bool bar) {
  GlyphChannel8 coverage = __builtin_convertvector(alpha, GlyphChannel8);
  GlyphChannel8 old = __builtin_convertvector(previous, GlyphChannel8);
  if (!bar)
    old &= (GlyphChannel8){255,255,255,0,255,255,255,0};
  /* 各色頻獨立四捨五入除以 255。完全透明的樣本保留原有像素與其標記。 */
  GlyphChannel8 weighted = old * (255 - coverage) + tint * coverage + 128;
  GlyphChannel8 mixed = (weighted + (weighted >> 8)) >> 8;
  GlyphColor8 active = __builtin_convertvector(coverage != 0, GlyphColor8);
  return (previous & ~active) | (__builtin_convertvector(mixed, GlyphColor8) & active);
}

static inline void graphics_blend_glyph_four(uint32_t *pixels, uint32_t packed, uint32_t shifted,
                                             uint32_t solid, bool bar) {
  if (!(packed | shifted)) return;
  if (packed == UINT32_MAX || shifted == UINT32_MAX) {
    const uint32_t colors[4] = {solid,solid,solid,solid};
    __builtin_memcpy(pixels, colors, sizeof colors);
    return;
  }
  GlyphChannel8 tint = {
    solid&255,(solid>>8)&255,(solid>>16)&255,solid>>24,
    solid&255,(solid>>8)&255,(solid>>16)&255,solid>>24,
  };
  GlyphColor8 first, second;
  __builtin_memcpy(&first,pixels,sizeof first);
  __builtin_memcpy(&second,pixels+2,sizeof second);
  if (shifted) {
    /* 粗體先畫左側字形的延伸像素，保留兩遍混色各自的捨入。 */
    GlyphCoverage4 prior;
    __builtin_memcpy(&prior, &shifted, sizeof prior);
    GlyphColor8 a = __builtin_shufflevector(prior,prior,0,0,0,0,1,1,1,1);
    GlyphColor8 b = __builtin_shufflevector(prior,prior,2,2,2,2,3,3,3,3);
    first = graphics_blend_glyph_half(first,tint,a,bar);
    second = graphics_blend_glyph_half(second,tint,b,bar);
  }
  GlyphCoverage4 samples;
  __builtin_memcpy(&samples, &packed, sizeof samples);
  GlyphColor8 a = __builtin_shufflevector(samples,samples,0,0,0,0,1,1,1,1);
  GlyphColor8 b = __builtin_shufflevector(samples,samples,2,2,2,2,3,3,3,3);
  first = graphics_blend_glyph_half(first,tint,a,bar);
  second = graphics_blend_glyph_half(second,tint,b,bar);
  __builtin_memcpy(pixels,&first,sizeof first);
  __builtin_memcpy(pixels+2,&second,sizeof second);
}

static inline void graphics_pack_panel_24_tail(uint8_t *restrict dest,
                                                const uint32_t *restrict source, size_t count) {
  /* x64 與 ARM64 都以低位元組在前。四個像素連成三個字。 */
  const uint32_t mask = 0xffffff;
  while (count >= 4) {
    uint32_t first = source[0] & mask, second = source[1] & mask;
    uint32_t third = source[2] & mask, fourth = source[3];
    uint32_t words[] = {first | (second << 24),
                        (second >> 8) | (third << 16),
                        (third >> 16) | (fourth << 8)};
    __builtin_memcpy(dest, words, sizeof words);
    source += 4;
    dest += sizeof words;
    count -= 4;
  }
  for (size_t i = 0; i < count; ++i)
    __builtin_memcpy(dest + i * 3, source + i, 3);
}

#if defined(__x86_64__)
static inline bool graphics_panel_has_ssse3(void) {
  enum { UNKNOWN, UNAVAILABLE, AVAILABLE };
  static atomic_uchar support;
  unsigned state = atomic_load_explicit(&support,memory_order_relaxed);
  if (state == UNKNOWN) {
    unsigned eax, ebx, ecx, edx;
    state = __get_cpuid(1,&eax,&ebx,&ecx,&edx) && (ecx & bit_SSSE3) ? AVAILABLE : UNAVAILABLE;
    atomic_store_explicit(&support,state,memory_order_relaxed);
  }
  return state == AVAILABLE;
}

#endif

/* 面板寫入保留低三個位元組，共享及擷取影像則依 RGB 順序送出。 */
static inline void graphics_pack_24_end(uint8_t *dest,const uint32_t *source,size_t count,bool swap_rb) {
  if (!swap_rb) {
    graphics_pack_panel_24_tail(dest,source,count);
    return;
  }
  for (size_t i=0;i<count;i++) {
    dest[3*i]=(uint8_t)(source[i]>>16);
    dest[3*i+1]=(uint8_t)(source[i]>>8);
    dest[3*i+2]=(uint8_t)source[i];
  }
}

#if defined(__x86_64__)
static __attribute__((target("ssse3"))) void graphics_pack_panel_24_ssse3(
    uint8_t *restrict dest, const uint32_t *restrict source, size_t count,bool swap_rb) {
  const __m128i rgb = swap_rb ? _mm_setr_epi8(2,1,0,6,5,4,10,9,8,14,13,12,-1,-1,-1,-1)
                                : _mm_setr_epi8(0,1,2,4,5,6,8,9,10,12,13,14,-1,-1,-1,-1);
  while (count >= 16) {
    __m128i a = _mm_shuffle_epi8(_mm_loadu_si128((const __m128i *)(source+0)), rgb);
    __m128i b = _mm_shuffle_epi8(_mm_loadu_si128((const __m128i *)(source+4)), rgb);
    __m128i c = _mm_shuffle_epi8(_mm_loadu_si128((const __m128i *)(source+8)), rgb);
    __m128i d = _mm_shuffle_epi8(_mm_loadu_si128((const __m128i *)(source+12)), rgb);
    /* 將四段 12 位元組緊密接成三段 16 位元組，避免寫到區塊外。 */
    _mm_storeu_si128((__m128i *)(dest+0), _mm_or_si128(a, _mm_slli_si128(b,12)));
    _mm_storeu_si128((__m128i *)(dest+16), _mm_or_si128(_mm_srli_si128(b,4), _mm_slli_si128(c,8)));
    _mm_storeu_si128((__m128i *)(dest+32), _mm_or_si128(_mm_srli_si128(c,8), _mm_slli_si128(d,4)));
    source += 16;
    dest += 48;
    count -= 16;
  }
  graphics_pack_24_end(dest,source,count,swap_rb);
}
#endif

static inline void graphics_pack_24(uint8_t *restrict dest,const uint32_t *restrict source,
                                    size_t count,bool swap_rb) {
#if defined(__aarch64__) && defined(__ARM_NEON)
  while (count >= 16) {
    uint8x16x4_t input = vld4q_u8((const uint8_t *)source);
    uint8x16x3_t colors = {{input.val[swap_rb ? 2:0],input.val[1],input.val[swap_rb ? 0:2]}};
    vst3q_u8(dest,colors);
    source += 16;
    dest += 48;
    count -= 16;
  }
#elif defined(__x86_64__)
  if (count >= 16 && graphics_panel_has_ssse3()) {
    graphics_pack_panel_24_ssse3(dest,source,count,swap_rb);
    return;
  }
#endif
  graphics_pack_24_end(dest,source,count,swap_rb);
}

#if defined(__x86_64__)
/* 三次精確的 16 位元組載入，重組為四組各 12 位元組，末列不必額外填充。 */
static __attribute__((target("ssse3"))) void graphics_expand_24_ssse3(
    uint32_t *restrict dest, const uint8_t *restrict src, unsigned count, bool swap_rb) {
  const __m128i order = swap_rb ? _mm_setr_epi8(2,1,0,-1,5,4,3,-1,8,7,6,-1,11,10,9,-1)
                                : _mm_setr_epi8(0,1,2,-1,3,4,5,-1,6,7,8,-1,9,10,11,-1);
  while (count >= 16) {
    __m128i a = _mm_loadu_si128((const __m128i *)src);
    __m128i b = _mm_loadu_si128((const __m128i *)(src+16));
    __m128i c = _mm_loadu_si128((const __m128i *)(src+32));
    _mm_storeu_si128((__m128i *)dest, _mm_shuffle_epi8(a,order));
    _mm_storeu_si128((__m128i *)(dest+4), _mm_shuffle_epi8(_mm_alignr_epi8(b,a,12),order));
    _mm_storeu_si128((__m128i *)(dest+8), _mm_shuffle_epi8(_mm_alignr_epi8(c,b,8),order));
    _mm_storeu_si128((__m128i *)(dest+12), _mm_shuffle_epi8(_mm_srli_si128(c,4),order));
    src += 48; dest += 16; count -= 16;
  }
}
#endif

/* 只讀取實際像素，允許列首未對齊及最後一列沒有填充位元組。 */
static inline void graphics_expand_panel_24(uint32_t *restrict dest, const uint8_t *restrict src,
                                             unsigned count, bool swap_rb) {
#if defined(__aarch64__) && defined(__ARM_NEON)
  while (count >= 16) {
    uint8x16x3_t rgb = vld3q_u8(src);
    uint8x16x4_t rgba = {{rgb.val[swap_rb ? 2:0],rgb.val[1],rgb.val[swap_rb ? 0:2],vdupq_n_u8(0)}};
    vst4q_u8((uint8_t *)dest,rgba);
    src += 48; dest += 16; count -= 16;
  }
#elif defined(__x86_64__)
  if (count >= 16 && graphics_panel_has_ssse3()) {
    unsigned bulk = count & ~15u;
    graphics_expand_24_ssse3(dest,src,bulk,swap_rb);
    src += (size_t)bulk*3; dest += bulk; count -= bulk;
  }
#endif
  for (unsigned x = 0; x < count; ++x, src += 3)
    dest[x] = (uint32_t)src[swap_rb ? 0:2] << 16 | (uint32_t)src[1] << 8 | src[swap_rb ? 2:0];
}

static inline void graphics_expand_panel_565(uint32_t *restrict dest, const uint8_t *restrict src,
                                              unsigned count, bool swap_rb) {
  /* 每批八點。中間值最多 16360，以 16 位元平行計算，再交錯成 32 位元色值。 */
#if defined(__x86_64__) || (defined(__aarch64__) && defined(__ARM_NEON))
  typedef uint16_t Channel __attribute__((vector_size(16)));
  while (count >= 8) {
    Channel pixel;
    __builtin_memcpy(&pixel,src,sizeof pixel);
    Channel high = ((pixel >> 11)*527 + 23) >> 6;
    Channel mid = (((pixel >> 5) & 63)*259 + 33) >> 6;
    Channel low = ((pixel & 31)*527 + 23) >> 6;
    Channel bg = (mid << 8) | (swap_rb ? high : low);
    Channel red = swap_rb ? low : high;
    Channel first = __builtin_shufflevector(bg,red,0,8,1,9,2,10,3,11);
    Channel last = __builtin_shufflevector(bg,red,4,12,5,13,6,14,7,15);
    __builtin_memcpy(dest,&first,sizeof first);
    __builtin_memcpy(dest+4,&last,sizeof last);
    src += 16; dest += 8; count -= 8;
  }
#endif
  /* 5 位及 6 位色頻在完整定義域內與四捨五入的 v*255/max 相同。 */
  for (unsigned x = 0; x < count; ++x) {
    uint16_t pixel;
    __builtin_memcpy(&pixel,src + 2*x,sizeof pixel);
    unsigned high = ((pixel >> 11)*527u + 23u) >> 6;
    unsigned mid = (((pixel >> 5) & 63u)*259u + 33u) >> 6;
    unsigned low = ((pixel & 31u)*527u + 23u) >> 6;
    dest[x] = ((swap_rb ? low : high) << 16) | (mid << 8) | (swap_rb ? high : low);
  }
}

/* 放大窗在取樣區另一側。逐列以原生面板格式放大，同一來源列只需取樣一次。
   累加餘數等價於 floor(x*sw/dw)，也適用於投影後無法整除的寬度。 */
static inline void graphics_zoom_panel(uint8_t *restrict dest, const uint8_t *restrict src,
                                        size_t stride, unsigned bytes, unsigned sw, unsigned sh,
                                        unsigned dw, unsigned dh, uint8_t *scratch) {
  for (unsigned y = 0; y < dh;) {
    unsigned sy = y*sh/dh;
    const uint8_t *from = src + (size_t)sy*stride;
    uint8_t *row = scratch ? scratch : dest;
    unsigned phase = 0;
    for (unsigned x = 0; x < dw; ++x) {
      switch (bytes) {
        case 4: __builtin_memcpy(row,from,4); break;
        case 3: __builtin_memcpy(row,from,3); break;
        case 2: __builtin_memcpy(row,from,2); break;
        case 1: *row = *from; break;
      }
      row += bytes;
      phase += sw;
      while (phase >= dw) { phase -= dw; from += bytes; }
    }
    do {
      if (scratch) __builtin_memcpy(dest,scratch,(size_t)dw*bytes);
      if (++y == dh) return;
      dest += stride;
    } while (scratch && y*sh/dh == sy);
  }
}

static inline void graphics_store_panel_pixels(uint8_t *restrict dest,
                                               const uint32_t *restrict source,
                                               size_t count, unsigned bytes) {
  if (bytes == 4) {
    __builtin_memcpy(dest, source, count * sizeof *source);
  } else if (bytes == 2) {
    for (size_t i = 0; i < count; ++i)
      __builtin_memcpy(dest + i * 2, source + i, 2);
  } else {
    graphics_pack_24(dest,source,count,false);
  }
}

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
/* 每次掃描 64 位元組，合併四組比較後才判斷是否要細查。
   使用 memcpy 讓未對齊的起點也能安全讀取。 */
static inline bool layer_refs_in_sixteen(const uint32_t *pixels, uint32_t layer_pixels) {
  typedef uint32_t PixelGroup __attribute__((vector_size(16)));
  PixelGroup values[4], matches = {0};
  __builtin_memcpy(values, pixels, sizeof values);
  for (unsigned i = 0; i < 4; ++i)
    matches |= (values[i] - GFX_LAYER_TAG) < layer_pixels;
  return (matches[0] | matches[1] | matches[2] | matches[3]) != 0;
}
static inline unsigned layer_prefix(const uint32_t *row, unsigned width, uint32_t layer_pixels) {
  unsigned x = 0;
  while (width - x >= 16 && !layer_refs_in_sixteen(row + x, layer_pixels)) x += 16;
  while (width - x >= 4 && !layer_refs_in_four(row + x, layer_pixels)) x += 4;
  while (x < width && row[x] - GFX_LAYER_TAG >= layer_pixels) x++;
  return x;
}
static inline unsigned layer_end(const uint32_t *row, unsigned left, unsigned width,
                                 uint32_t layer_pixels) {
  while (width - left >= 16 && !layer_refs_in_sixteen(row + width - 16, layer_pixels)) width -= 16;
  while (width - left >= 4 && !layer_refs_in_four(row + width - 4, layer_pixels)) width -= 4;
  while (width > left && row[width - 1] - GFX_LAYER_TAG >= layer_pixels) width--;
  return width;
}

/* 已核對為遞增的區段可用二分搜尋裁切索引。 */
static inline unsigned layer_lower_bound(const uint32_t *row, unsigned left, unsigned right,
                                         unsigned index) {
  while (left < right) {
    unsigned middle = left + (right - left) / 2;
    if (row[middle] - GFX_LAYER_TAG < index) left = middle + 1;
    else right = middle;
  }
  return left;
}

/* 首尾相符仍可能有遮擋或重排，因此也要核對區間裡的每一個索引。 */
static inline bool sequential_layer_refs(const uint32_t *row, unsigned count) {
  uint32_t first = row[0];
  if (row[count - 1] - first != count - 1) return false;
  uint32_t difference = 0;
  for (unsigned i = 1; i < count; ++i) difference |= row[i] ^ (first + i);
  return difference == 0;
}
