#include "DesktopBridge.h"
#include "PresentationTiming.h"
#include "../../linux/webview/protocol.h"
#include "../../linux/webview/theme-style.h"
#include "../../linux/media/protocol.h"

// 宿主與客體可分開更新。此位元表示 WKWebView 能接收的尺寸，舊客體會忽略它。
enum {
    AOS_WEB_NATIVE_SIZE_SUPPORT = 1 << 12,
    AOS_WEB_MAX_PIXELS = 1920 * 1200
};

static inline bool aos_web_size(uint32_t width, uint32_t height) {
    return width && height && width <= WEB_MAX_EDGE && height <= WEB_MAX_EDGE &&
           (uint64_t)width * height <= AOS_WEB_MAX_PIXELS;
}

#if !TARGET_OS_SIMULATOR && defined(__aarch64__)
#include <arm_neon.h>

/* WebKit 已預乘 alpha。以白色為底時，各色加上 255−alpha 即為不透明的桌面像素。 */
static inline uint8x16x4_t aos_web_white16(const uint8_t *source, bool blueFirst) {
    // 每組四個像素，直接交換紅藍，並把各像素的 alpha 複製至四個通道。
    // alpha + (255 − alpha) 恰好為 255，無須另寫不透明度。
    const uint8x16_t swapRB = {2,1,0,3, 6,5,4,7, 10,9,8,11, 14,13,12,15};
    const uint8x16_t alpha = {3,3,3,3, 7,7,7,7, 11,11,11,11, 15,15,15,15};
    uint8x16x4_t pixels = vld1q_u8_x4(source);
    for (unsigned i = 0; i < 4; ++i) {
        const uint8x16_t pixel = pixels.val[i];
        const uint8x16_t white = vmvnq_u8(vqtbl1q_u8(pixel, alpha));
        pixels.val[i] = vqaddq_u8(blueFirst ? pixel : vqtbl1q_u8(pixel, swapRB), white);
    }
    return pixels;
}

static inline bool aos_web_process_pixels(const uint8_t *source, size_t sourceBytes, size_t sourceStride,
                                         uint8_t *target, const uint8_t *previous, size_t targetBytes, size_t targetStride,
                                         size_t width, size_t height, bool blueFirst) {
    if (!source || (!target && !previous) || !width || !height || width > SIZE_MAX / 4) return false;
    const size_t rowBytes = width * 4;
    if (sourceStride < rowBytes || sourceBytes < rowBytes ||
        height - 1 > (sourceBytes - rowBytes) / sourceStride ||
        targetStride < rowBytes || targetBytes < rowBytes ||
        height - 1 > (targetBytes - rowBytes) / targetStride) return false;

    for (size_t y = 0; y < height; ++y) {
        const uint8_t *row = source + y * sourceStride;
        uint8_t *out = target ? target + y * targetStride : NULL;
        const uint8_t *prior = previous ? previous + y * targetStride : NULL;
        size_t x = 0;
        for (; x + 16 <= width; x += 16) {
            const uint8x16x4_t pixels = aos_web_white16(row + x * 4, blueFirst);
            if (prior) {
                const uint8x16x4_t before = vld1q_u8_x4(prior + x * 4);
                uint8x16_t diff = veorq_u8(pixels.val[0], before.val[0]);
                for (unsigned i = 1; i < 4; ++i)
                    diff = vorrq_u8(diff, veorq_u8(pixels.val[i], before.val[i]));
                if (vmaxvq_u8(diff)) return false;
            } else {
                vst1q_u8_x4(out + x * 4, pixels);
            }
        }
        for (; x < width; ++x) {
            const uint8_t *pixel = row + x * 4;
            uint8_t tail[4];
            // 原地交換紅藍時，先讀完四個通道再寫回，避免覆蓋來源。
            uint8_t *dest = tail;
            const unsigned white = 255 - pixel[3];
            for (unsigned channel = 0; channel < 3; ++channel) {
                const unsigned value = pixel[blueFirst ? channel : 2 - channel] + white;
                dest[channel] = value > 255 ? 255 : (uint8_t)value;
            }
            dest[3] = 255;
            if (prior) {
                if (memcmp(tail, prior + x * 4, 4)) return false;
            } else {
                memcpy(out + x * 4, tail, 4);
            }
        }
    }
    return true;
}

static inline bool aos_web_pixels_on_white(const uint8_t *source, size_t sourceBytes, size_t sourceStride,
                                          uint8_t *target, size_t targetBytes, size_t targetStride,
                                          size_t width, size_t height, bool blueFirst) {
    return aos_web_process_pixels(source, sourceBytes, sourceStride, target, NULL, targetBytes,
                                  targetStride, width, height, blueFirst);
}

/* 靜止頁面只比對轉換後的像素，不改寫輸出，也不需要保留另一張 WebKit 來源圖。 */
static inline bool aos_web_matches_white(const uint8_t *source, size_t sourceBytes, size_t sourceStride,
                                         const uint8_t *previous, size_t previousBytes, size_t previousStride,
                                         size_t width, size_t height, bool blueFirst) {
    return aos_web_process_pixels(source, sourceBytes, sourceStride, NULL, previous, previousBytes,
                                  previousStride, width, height, blueFirst);
}

/* vImage 的緊密來源可跨列處理。直接在暫存器比較白底顏色，
   完全相同時省去寫回整張畫面和建立差異遮罩。 */
static inline bool aos_web_matches_idle_white(const uint8_t *source, uint32_t count,
                                              bool blueFirst, const uint32_t *packed) {
    uint32_t i = 0;
    for (; i + 16 <= count; i += 16) {
        const uint32_t entry = packed[i / 16];
        const uint8x16x4_t pixels = aos_web_white16(source + i * 4, blueFirst);
        uint8x16x4_t before;
        if (entry >= 0xff000000u) {
            const uint8x16_t color = vreinterpretq_u8_u32(vdupq_n_u32(entry));
            for (unsigned j = 0; j < 4; ++j) before.val[j] = color;
        } else {
            before = vld1q_u8_x4((const uint8_t *)(packed + entry * 4));
        }
        uint8x16_t diff = veorq_u8(pixels.val[0], before.val[0]);
        for (unsigned j = 1; j < 4; ++j)
            diff = vorrq_u8(diff, veorq_u8(pixels.val[j], before.val[j]));
        if (vmaxvq_u8(diff)) return false;
    }
    if (i == count) return true;
    // 尾組固定保存原色，不讀取補齊的像素。
    size_t bytes = (count - i) * 4;
    const uint8_t *tail = (const uint8_t *)(packed + packed[i / 16] * 4);
    return aos_web_matches_white(source + i * 4, bytes, bytes, tail, bytes, bytes, count - i, 1, blueFirst);
}
#endif

/* 靜止基準以 16 個像素為一組。索引項為不透明單色，或指向完整原色的
   uint4 偏移量。索引表及最後一組皆補齊到 uint4，與 Metal 共用。 */
static inline bool aos_web_solid16(const uint32_t *block) {
    if (block[0] < 0xff000000u) return false;
#if !TARGET_OS_SIMULATOR && defined(__aarch64__)
    const uint32x4x4_t pixels = vld1q_u32_x4(block);
    const uint32x4_t color = vdupq_n_u32(block[0]);
    uint32x4_t diff = veorq_u32(pixels.val[0], color);
    for (unsigned i = 1; i < 4; ++i)
        diff = vorrq_u32(diff, veorq_u32(pixels.val[i], color));
    return vmaxvq_u32(diff) == 0;
#else
    for (unsigned i = 1; i < 16; ++i) if (block[i] != block[0]) return false;
    return true;
#endif
}

/* 位置表只在建立本張基準時使用。不同位置即使落在同一格，也須比對全部 64 位元組。
   表內記錄區塊序號加一，零代表尚未使用。共用的是原色偏移量，沒有間接引用鏈。 */
enum { AOS_WEB_IDLE_BITS = 11, AOS_WEB_IDLE_SLOTS = 1u << AOS_WEB_IDLE_BITS };
static inline uint32_t aos_web_idle_slot(const uint32_t *p) {
    uint32_t key = 0;
    for (unsigned i = 0; i < 16; ++i) key += p[i] * (i + 1u);
    return (key * 2654435761u) >> (32 - AOS_WEB_IDLE_BITS);
}

/* 第一遍只估算長度，超過預算即可停止。第二遍寫入同一份唯讀基準。 */
static inline uint32_t aos_web_pack_idle(const uint32_t *source, uint32_t pixels,
                                         uint32_t *output, uint32_t capacity, uint32_t *reused) {
    if (reused) *reused = 0;
    if (!source || !pixels || pixels > AOS_WEB_MAX_PIXELS) return 0;
    const uint32_t blocks = (pixels + 15) / 16;
    uint32_t words = (blocks + 3) & ~3u;
    if (words > capacity) return 0;
    if (output) memset(output + blocks, 0, (words - blocks) * 4);
    uint32_t seen[AOS_WEB_IDLE_SLOTS] = {0}, matches = 0;
    for (uint32_t i = 0; i < blocks; ++i) {
        const uint32_t *part = source + i * 16;
        uint32_t n = pixels - i * 16;
        if (n >= 16) {
            if (aos_web_solid16(part)) {
                if (output) output[i] = part[0];
                continue;
            }
            const uint32_t slot = aos_web_idle_slot(part);
            const uint32_t previous = seen[slot];
            if (previous && !memcmp(part, source + (previous - 1) * 16, 64)) {
                if (output) output[i] = output[previous - 1];
                ++matches;
                continue;
            }
            seen[slot] = i + 1;
        }
        if (capacity - words < 16) return 0;
        if (output) {
            output[i] = words / 4;
            if (n < 16) memset(output + words + n, 0, (16 - n) * 4);
            memcpy(output + words, part, (n < 16 ? n : 16) * 4);
        }
        words += 16;
    }
    if (reused) *reused = matches;
    return words;
}

/* 僅讀取本機產生的索引。非 Metal 來源也能直接比對，不解開整張畫面。 */
static inline void aos_web_idle_mask(const uint32_t *packed, const uint32_t *pixels,
                                     uint32_t count, uint32_t *mask) {
    for (uint32_t i = 0; i < count; i += 16) {
        const uint32_t entry = packed[i / 16];
        const bool solid = entry >= 0xff000000u;
        const uint32_t *original = solid ? NULL : packed + entry * 4;
        uint32_t bits = 0;
        if (count - i < 16 || (solid ? (pixels[i] != entry || !aos_web_solid16(pixels + i))
                                   : memcmp(pixels + i, original, 64) != 0)) {
            for (uint32_t j = 0; j < 16 && i + j < count; ++j)
                if (pixels[i + j] != (solid ? entry : original[j])) bits |= 1u << j;
        }
        if (i & 16) mask[i / 32] |= bits << 16;
        else mask[i / 32] = bits;
    }
}

/* 先用原生 SIMD 略過相同的 128 像素區塊，再找出兩端精確的變更位置。 */
static inline struct WebPixelSpan aos_web_changed_pixels(const void *previous, const void *next,
                                                         uint32_t count) {
    const uint8_t *a = previous, *b = next;
    const uint32_t block = 128;
    uint32_t first = 0, end = count;
    while (end - first >= block &&
           web_pixels_match(a + (size_t)first * 4, b + (size_t)first * 4, block))
        first += block;
    if (first == end) return (struct WebPixelSpan){first, 0};
    while (end - first >= block &&
           web_pixels_match(a + (size_t)(end - block) * 4, b + (size_t)(end - block) * 4, block))
        end -= block;
    struct WebPixelSpan span = web_changed_pixels(a + (size_t)first * 4, b + (size_t)first * 4,
                                                  end - first);
    span.start += first;
    return span;
}

/* 與 Linux 共用精確區段和裁切後的封包預算。 */
static inline uint32_t aos_web_sparse_pixels(const void *previous, const void *next,
                                              struct WebPixelSpan outer, uint32_t maxWords,
                                              struct WebPixelSpan spans[WEB_RAW_MAX_SPANS],
                                              uint32_t *words) {
    *words = 0;
    if (maxWords > WEB_RAW_DELTA_MAX / 4) return 0;
    // 小視窗的半幀上限可能低於 16 KiB，單段放不下時仍需嘗試分段。
    if (outer.count < 4096 && outer.count < maxWords) return 0;
    const uint32_t budget = outer.count < maxWords ? (outer.count + 1) / 2 : maxWords;
    return web_split_pixels(previous, next, outer, budget, spans, words);
}

/* 常見的靜止畫面與小區域更新。每次略過 512 個相同像素，兩端不要求對齊。 */
#if !TARGET_OS_SIMULATOR && defined(__aarch64__)
static inline bool aos_web_mask_empty16(const uint32_t *mask) {
    uint32x4_t a = vorrq_u32(vld1q_u32(mask), vld1q_u32(mask + 4));
    uint32x4_t b = vorrq_u32(vld1q_u32(mask + 8), vld1q_u32(mask + 12));
    return vmaxvq_u32(vorrq_u32(a, b)) == 0;
}
#endif

static inline uint32_t aos_web_skip_empty(const uint32_t *mask, uint32_t first, uint32_t end) {
#if !TARGET_OS_SIMULATOR && defined(__aarch64__)
    while (end - first >= 16 && aos_web_mask_empty16(mask + first)) first += 16;
#endif
    while (first < end && !mask[first]) ++first;
    return first;
}

/* Metal 每 32 個像素回傳一個位元遮罩。首尾精確到單一像素，不掃描整張原圖。 */
static inline struct WebPixelSpan aos_web_mask_span(const uint32_t *mask, uint32_t pixels) {
    if (!pixels) return (struct WebPixelSpan){0, 0};
    uint32_t end = 1 + (pixels - 1) / 32;
    // 捲動畫面常會直接改變第一和最後一組，此時兩次讀取即可定位。
    uint32_t first = mask[0] ? 0 : aos_web_skip_empty(mask, 1, end);
    if (first == end) return (struct WebPixelSpan){pixels, 0};
    if (!mask[end - 1]) {
        --end;
#if !TARGET_OS_SIMULATOR && defined(__aarch64__)
        while (end - first >= 16 && aos_web_mask_empty16(mask + end - 16)) end -= 16;
#endif
        while (!mask[end - 1]) --end;
    }
    uint32_t start = first * 32 + __builtin_ctz(mask[first]);
    uint32_t stop = end * 32 - __builtin_clz(mask[end - 1]);
    return (struct WebPixelSpan){start, stop - start};
}

/* 只合併相鄰的非空區塊。每段仍須計入起點與長度兩個欄位。 */
static inline uint32_t aos_web_mask_spans(const uint32_t *mask, struct WebPixelSpan outer,
                                          uint32_t maxWords, struct WebPixelSpan spans[WEB_RAW_MAX_SPANS],
                                          uint32_t *words) {
    *words = 0;
    if (maxWords > WEB_RAW_DELTA_MAX / 4 ||
        (outer.count < 4096 && outer.count < maxWords)) return 0;
    const uint32_t budget = outer.count < maxWords ? (outer.count + 1) / 2 : maxWords;
    uint32_t count = 0, used = 0, end = (outer.start + outer.count + 31) / 32;
    for (uint32_t i = outer.start / 32; i < end;) {
        if (!mask[i]) { i = aos_web_skip_empty(mask, i, end); continue; }
        if (count == WEB_RAW_MAX_SPANS) return 0;
        uint32_t start = i * 32 + __builtin_ctz(mask[i]);
        do { ++i; } while (i < end && mask[i]);
        uint32_t length = i * 32 - __builtin_clz(mask[i - 1]) - start;
        used += 2 + length;
        if (used > budget) return 0;
        spans[count++] = (struct WebPixelSpan){start, length};
    }
    *words = used;
    return count;
}
