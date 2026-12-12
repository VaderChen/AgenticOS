#include "DesktopBridge.h"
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
static inline bool aos_web_process_pixels(const uint8_t *source, size_t sourceBytes, size_t sourceStride,
                                         uint8_t *target, const uint8_t *previous, size_t targetBytes, size_t targetStride,
                                         size_t width, size_t height, bool blueFirst) {
    if (!source || (!target && !previous) || !width || !height || width > SIZE_MAX / 4) return false;
    const size_t rowBytes = width * 4;
    if (sourceStride < rowBytes || sourceBytes < rowBytes ||
        height - 1 > (sourceBytes - rowBytes) / sourceStride ||
        targetStride < rowBytes || targetBytes < rowBytes ||
        height - 1 > (targetBytes - rowBytes) / targetStride) return false;

    // 每組四個像素，直接交換紅藍，並把各像素的 alpha 複製至四個通道。
    // alpha + (255 − alpha) 恰好為 255，無須另寫不透明度。
    const uint8x16_t swapRB = {2,1,0,3, 6,5,4,7, 10,9,8,11, 14,13,12,15};
    const uint8x16_t alpha = {3,3,3,3, 7,7,7,7, 11,11,11,11, 15,15,15,15};
    for (size_t y = 0; y < height; ++y) {
        const uint8_t *row = source + y * sourceStride;
        uint8_t *out = target ? target + y * targetStride : NULL;
        const uint8_t *prior = previous ? previous + y * targetStride : NULL;
        size_t x = 0;
        for (; x + 16 <= width; x += 16) {
            uint8x16x4_t pixels = vld1q_u8_x4(row + x * 4);
            for (unsigned i = 0; i < 4; ++i) {
                const uint8x16_t pixel = pixels.val[i];
                const uint8x16_t white = vmvnq_u8(vqtbl1q_u8(pixel, alpha));
                pixels.val[i] = vqaddq_u8(blueFirst ? pixel : vqtbl1q_u8(pixel, swapRB), white);
            }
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
#endif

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

/* 先用協定的區塊掃描跳過空白，再裁掉各段兩端不變的像素。
 * 每段至多多掃兩個 64 像素區塊，封包上限仍以裁切後的實際大小檢查。 */
static inline uint32_t aos_web_sparse_pixels(const void *previous, const void *next,
                                              struct WebPixelSpan outer, uint32_t maxWords,
                                              struct WebPixelSpan spans[WEB_RAW_MAX_SPANS],
                                              uint32_t *words) {
    const uint8_t *a = previous, *b = next;
    *words = 0;
    if (maxWords > WEB_RAW_DELTA_MAX / 4) return 0;
    // 小視窗的半幀上限可能低於 16 KiB，單段放不下時仍需嘗試分段。
    if (outer.count < 4096 && outer.count < maxWords) return 0;
    const uint32_t budget = outer.count < maxWords ? (outer.count + 1) / 2 : maxWords;
    uint32_t used = 0;
    const uint32_t count = web_split_pixels(a, b, outer, budget + 126 * WEB_RAW_MAX_SPANS, spans, &used);
    if (!count) return 0;
    for (uint32_t i = 0; i < count; ++i) {
        const size_t offset = (size_t)spans[i].start * 4;
        struct WebPixelSpan exact = web_changed_pixels(a + offset, b + offset, spans[i].count);
        spans[i].start += exact.start;
        spans[i].count = exact.count;
        *words += 2 + exact.count;
    }
    return *words <= budget ? count : 0;
}
