#include "DesktopBridge.h"
#include "../../linux/webview/protocol.h"
#include "../../linux/webview/theme-style.h"
#include "../../linux/media/protocol.h"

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
