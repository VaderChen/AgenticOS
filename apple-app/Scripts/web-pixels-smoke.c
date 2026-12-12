/* 核對 WebKit 預乘像素轉換、SIMD 尾端、列間距及邊界檢查。 */
#include "../Native/SwiftBridge.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

/* 以接收端的正式解碼器核對分段差分，含預算上限與區塊邊界。 */
static void check_sparse(void) {
    enum { width = 800, height = 600, limit = WEB_RAW_DELTA_MAX / 4 };
    static uint32_t prior[width * height], next[width * height], patch[limit];
    struct WebPixelSpan spans[WEB_RAW_MAX_SPANS];
    for (unsigned w = 1; w <= 129; ++w) {
        unsigned h = 6 + w % 123;
        memset(prior, 0, sizeof prior);
        memset(next, 0, sizeof next);
        for (unsigned y = 0; y < h; ++y)
            for (unsigned x = 0; x < w; ++x)
                next[y * width + 63 + x] = x + y + 1;
        struct WebPixelSpan outer = aos_web_changed_pixels(prior, next, width * height);
        uint32_t words, exact = (w + 2) * h;
        assert(!aos_web_sparse_pixels(prior, next, outer, exact - 1, spans, &words));
        unsigned count = aos_web_sparse_pixels(prior, next, outer, exact, spans, &words);
        assert(count == h && words == exact);
        struct WebPacket header = {WEB_FRAME | WEB_RAW_SPANS_FLAG, width, height, words * 4};
        assert(web_valid_frame(&header));
        unsigned at = 0;
        for (unsigned j = 0; j < count; ++j) {
            assert(spans[j].start == j * width + 63 && spans[j].count == w);
            patch[at++] = spans[j].start;
            patch[at++] = spans[j].count;
            memcpy(patch + at, next + spans[j].start, w * 4);
            at += w;
        }
        assert(at == words);
        assert(web_apply_raw_spans(prior, width * height, patch, words, NULL) == WEB_SPANS_CHANGED);
        assert(!memcmp(prior, next, sizeof next));
    }
    uint32_t words;
    memset(prior, 0, sizeof prior);
    memset(next, 0, sizeof next);
    for (unsigned y = 0; y <= WEB_RAW_MAX_SPANS; ++y) next[y * width] = 1;
    struct WebPixelSpan outer = aos_web_changed_pixels(prior, next, width * height);
    assert(!aos_web_sparse_pixels(prior, next, outer, limit, spans, &words));
    /* 小視窗內兩個遙遠的單像素，單段超過半張畫面。 */
    memset(next, 0, sizeof next);
    next[0] = next[2047] = 1;
    outer = aos_web_changed_pixels(prior, next, 2048);
    assert(aos_web_sparse_pixels(prior, next, outer, 1024, spans, &words) == 2 && words == 6);
    assert(!aos_web_sparse_pixels(prior, next, outer, 4096, spans, &words));
    memset(next, 1, sizeof next);
    outer = aos_web_changed_pixels(prior, next, width * height);
    assert(!aos_web_sparse_pixels(prior, next, outer, limit, spans, &words));
}

int main(void) {
    check_sparse();
    enum { stride = 268, rows = 7 };
    uint8_t src[stride * rows], dst[stride * rows], expected[stride * rows];
    for (size_t i = 0; i < sizeof src; i++)
        src[i] = (uint8_t)((i * 73 + i / 4) & 255);
    for (int bgra = 0; bgra <= 1; bgra++) {
        for (size_t width = 1; width <= 65; width++) {
            memset(dst, 0x55, sizeof dst);
            memset(expected, 0x55, sizeof expected);
            for (size_t y = 0; y < rows; y++) {
                for (size_t x = 0; x < width; x++) {
                    size_t i = y * stride + x * 4;
                    for (size_t c = 0; c < 3; c++) {
                        unsigned v = src[i + (bgra ? c : 2 - c)] + 255 - src[i + 3];
                        expected[i + c] = v > 255 ? 255 : v;
                    }
                    expected[i + 3] = 255;
                }
            }
            size_t size = (rows - 1) * stride + width * 4;
            assert(!aos_web_pixels_on_white(src, size - 1, stride, dst, size, stride, width, rows, bgra));
            assert(!aos_web_pixels_on_white(src, size, stride, dst, size - 1, stride, width, rows, bgra));
            assert(aos_web_pixels_on_white(src, size, stride, dst, size, stride, width, rows, bgra));
            assert(!memcmp(dst, expected, sizeof dst));
            uint8_t in_place[sizeof src];
            memcpy(in_place, src, sizeof src);
            assert(aos_web_pixels_on_white(in_place, size, stride, in_place, size, stride, width, rows, bgra));
            for (size_t y = 0; y < rows; ++y) {
                size_t offset = y * stride, end = offset + width * 4;
                assert(!memcmp(in_place + offset, expected + offset, width * 4));
                assert(!memcmp(in_place + end, src + end, stride - width * 4));
            }
            assert(!aos_web_matches_white(src, size - 1, stride, dst, size, stride, width, rows, bgra));
            assert(!aos_web_matches_white(src, size, stride, dst, size - 1, stride, width, rows, bgra));
            // 列尾填充位元組不參與比對，任何有效通道變化都必須被偵測。
            if (width * 4 < stride) dst[width * 4] ^= 1;
            assert(aos_web_matches_white(src, size, stride, dst, size, stride, width, rows, bgra));
            for (size_t i = 0; i < size; i++) {
                if (i % stride >= width * 4) continue;
                dst[i] ^= 1;
                assert(!aos_web_matches_white(src, size, stride, dst, size, stride, width, rows, bgra));
                dst[i] ^= 1;
            }
        }
    }
    /* 涵蓋每個 alpha 與色彩值組合，刻意使用未對齊起點。 */
    uint8_t input[1 + 256 * 4], output[1 + 256 * 4];
    for (unsigned alpha = 0; alpha < 256; ++alpha) {
        for (unsigned x = 0; x < 256; ++x) {
            uint8_t *p = input + 1 + 4 * x;
            p[0] = x;
            p[1] = 255 - x;
            p[2] = x ^ 0x55;
            p[3] = alpha;
        }
        for (int bgra = 0; bgra <= 1; ++bgra) {
            assert(aos_web_pixels_on_white(input + 1, 1024, 1024, output + 1, 1024, 1024, 256, 1, bgra));
            assert(aos_web_matches_white(input + 1, 1024, 1024, output + 1, 1024, 1024, 256, 1, bgra));
            for (unsigned x = 0; x < 256; ++x) {
                const uint8_t *p = input + 1 + 4 * x;
                const uint8_t *q = output + 1 + 4 * x;
                for (unsigned c = 0; c < 3; ++c) {
                    unsigned v = p[bgra ? c : 2 - c] + 255 - alpha;
                    assert(q[c] == (v > 255 ? 255 : v));
                }
                assert(q[3] == 255);
            }
        }
    }
    puts("AOS_WEB_PIXELS_PASS");
}
