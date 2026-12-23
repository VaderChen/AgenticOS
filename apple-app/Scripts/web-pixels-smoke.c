/* 核對 WebKit 預乘像素轉換、SIMD 尾端、列間距及邊界檢查。 */
#include "../Native/SwiftBridge.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

/* 以接收端的正式解碼器核對分段差分，含預算上限與區塊邊界。 */
static void check_sparse(void) {
    enum { width = 800, height = 600, limit = WEB_RAW_DELTA_MAX / 4 };
    static uint32_t prior[width * height], next[width * height], patch[limit];
    static uint32_t mask[width * height / 32];
    struct WebPixelSpan spans[WEB_RAW_MAX_SPANS];
    assert(aos_web_mask_span(mask, width * height).count == 0);
    for (unsigned w = 1; w <= 129; ++w) {
        unsigned h = 6 + w % 123;
        memset(prior, 0, sizeof prior);
        memset(next, 0, sizeof next);
        memset(mask, 0, sizeof mask);
        for (unsigned y = 0; y < h; ++y)
            for (unsigned x = 0; x < w; ++x) {
                unsigned i = y * width + 63 + x;
                next[i] = x + y + 1;
                mask[i / 32] |= 1u << (i % 32);
            }
        struct WebPixelSpan outer = aos_web_changed_pixels(prior, next, width * height);
        struct WebPixelSpan extent = aos_web_mask_span(mask, width * height);
        assert(outer.start == extent.start && outer.count == extent.count);
        uint32_t words, exact = (w + 2) * h;
        assert(!aos_web_sparse_pixels(prior, next, outer, exact - 1, spans, &words));
        unsigned count = aos_web_sparse_pixels(prior, next, outer, exact, spans, &words);
        assert(count == h && words == exact);
        struct WebPixelSpan gpu[WEB_RAW_MAX_SPANS];
        assert(!aos_web_mask_spans(mask, extent, exact - 1, gpu, &words));
        assert(aos_web_mask_spans(mask, extent, exact, gpu, &words) == count);
        assert(words == exact && !memcmp(gpu, spans, count * sizeof(*spans)));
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
    memset(mask, 0, sizeof mask);
    for (unsigned y = 0; y <= WEB_RAW_MAX_SPANS; ++y) {
        next[y * width] = 1;
        mask[y * width / 32] = 1;
    }
    struct WebPixelSpan outer = aos_web_changed_pixels(prior, next, width * height);
    assert(!aos_web_sparse_pixels(prior, next, outer, limit, spans, &words));
    assert(!aos_web_mask_spans(mask, outer, limit, spans, &words));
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

/* 同一份輸入分別使用原始像素和 Metal 遮罩，核對規劃及接收端輸出。 */
static void check_rows(void) {
    enum { capacity = 2048 * 307 };
    static uint32_t prior[capacity], next[capacity], mask[capacity / 32], patch[WEB_RAW_ROWS_MAX / 4];
    struct WebPixelSpan cpu[WEB_RAW_MAX_SPANS], gpu[WEB_RAW_MAX_SPANS], extent;
    uint16_t lines[WEB_RAW_MAX_SPANS], heights[WEB_RAW_MAX_SPANS];
    unsigned words, size, changed;
    for (unsigned start = 32; start < 64; ++start) {
        for (unsigned width = 0; width <= 130; ++width) {
            memset(mask, 0, 8 * sizeof(*mask));
            memset(next, 0, 256 * sizeof(*next));
            unsigned end = start + width;
            mask[(start - 1) / 32] |= 1u << ((start - 1) % 32);
            mask[end / 32] |= 1u << (end % 32);
            for (unsigned i = 0; i <= width; ++i) {
                struct WebPixelSpan a = web_changed_pixels(prior, next + start, width);
                struct WebPixelSpan b = web_mask_range(mask, start, width);
                assert(a.start == b.start && a.count == b.count);
                if (i == width) break;
                unsigned p = i % 2 ? start + i / 2 : end - 1 - i / 2;
                mask[p / 32] |= 1u << (p % 32);
                next[p] = 1;
            }
        }
    }
    extent = (struct WebPixelSpan){1, UINT32_MAX};
    assert(!web_plan_rows(NULL,NULL,mask,extent,32,32,1,cpu,lines,&words) && !words);
    extent = (struct WebPixelSpan){0, 1};
    assert(!web_plan_rows(NULL,NULL,NULL,extent,32,32,1,cpu,lines,&words) && !words);
    assert(!web_plan_rows(NULL,NULL,mask,extent,0,32,1,cpu,lines,&words) && !words);
    const unsigned widths[] = {31,32,33,63,64,65,127,128,129,480,512,1511,1920,2048};
    for (unsigned k = 0; k < sizeof widths / sizeof *widths; ++k) {
        unsigned w = widths[k], h = k % 2 ? 173 : 307, n = w * h;
        for (unsigned test = 0; test < 9; ++test) {
            memset(mask, 0, ((n + 31) / 32) * sizeof(*mask));
            for (unsigned i = 0; i < n; ++i) {
                unsigned x = i % w, y = i / w;
                int mark = test == 0 ? x == w / 2 :
                           test == 1 ? x < 2 || x >= w - 2 :
                           test == 2 ? (x == 1 && y > 42) || (x == w - 2 && y < 81) :
                           test == 3 ? (i * 2654435761u) % 997 == 1 :
                           test == 4 ? 1 :
                           test == 5 ? (x >= 7 && x < 14) || (x >= 257 && x < 263 && y >= 16 && y < h-16) :
                           test == 6 ? x % 64 == ((y/16) & 1) :
                           test == 7 ? x % 64 == 17*((y/16) & 1) :
                                       x < 102 || (x >= 138 && x < 240);
                next[i] = mark ? i + 1 : 0;
                if (mark) mask[i / 32] |= 1u << (i % 32);
            }
            for (int groups = 0; groups < 2; ++groups) {
                memset(prior, 0, n * sizeof(*prior));
                extent = web_changed_pixels(prior,next,n);
                unsigned a = web_plan_rows(prior,next,NULL,extent,w,h,groups,cpu,lines,&words);
                unsigned b = web_plan_rows(NULL,NULL,mask,extent,w,h,groups,gpu,heights,&size);
                assert(a == b && words == size);
                if (!test || (test == 1 && groups && w >= 128)) assert(a);
                if (test == 4) assert(!a);
                if (groups && test == 5 && w >= 480) assert(a == 4 && words == 7*h+6*(h-32)+12);
                if (groups && test == 6 && w >= 512) assert(a && words <= 2*h*((w+63)/64)+3*a);
                if (test == 7 && w >= 1024) assert(!a);
                if (test == 8 && w >= 512) assert(a == 1 && words == 240*h+3);
                if (!a) continue;
                assert(!memcmp(cpu,gpu,a * sizeof(*cpu)) && !memcmp(lines,heights,a * sizeof(*lines)));
                assert(words <= WEB_RAW_ROWS_MAX / 4 && words <= n / 2 && words <= (extent.count + 1) / 2);
                web_pack_rows(patch,NULL,next,w,gpu,heights,b);
                assert(web_apply_rows(prior,w,h,patch,words,groups,&extent,cpu,lines,&changed) == WEB_SPANS_CHANGED);
                assert(!memcmp(prior,next,n * sizeof(*next)));
            }
        }
    }
}

// 掃描範圍涵蓋向量首尾、不對齊位址和非完整的最後一個字。
static void check_mask_edges(void) {
    uint32_t mask[101] = {0};
    assert(aos_web_mask_span(NULL, 0).count == 0);
    for (uint32_t offset = 0; offset < 4; ++offset) {
        uint32_t *p = mask + offset;
        for (uint32_t n = 1; n <= 96 * 32; ++n) {
            struct WebPixelSpan empty = aos_web_mask_span(p, n);
            assert(empty.start == n && empty.count == 0);
            for (uint32_t j = 0; j < 12; ++j) {
                uint32_t a = (n * 137 + j * 511) % n;
                uint32_t b = a + (n + j * 31) % (n - a);
                p[a / 32] |= 1u << (a % 32);
                p[b / 32] |= 1u << (b % 32);
                struct WebPixelSpan active = aos_web_mask_span(p, n);
                assert(active.start == a && active.count == b + 1 - a);
                p[a / 32] = 0;
                p[b / 32] = 0;
            }
        }
    }
    puts("WebView 遮罩 147456 組首尾與位移核對通過");
}

static void check_reused_blocks(void) {
    uint32_t pixels[5*16+1], packed[80], mask[3], hits = 123;
    for (unsigned i = 0; i < 16; ++i) pixels[i] = 0xff182030u + i;
    for (unsigned i = 1; i < 5; ++i) memcpy(pixels + i*16, pixels, 64);
    // 刻意讓兩種內容落入同一格。A、A、B、B、A，最後一個 A 須另存。
    for (unsigned i = 2; i < 4; ++i) {
        pixels[i*16] += 2;
        pixels[i*16+1]--;
    }
    pixels[80] = pixels[0];
    assert(aos_web_idle_slot(pixels) == aos_web_idle_slot(pixels + 32));
    uint32_t words = aos_web_pack_idle(pixels, 81, NULL, 80, &hits);
    assert(words == 8 + 4*16 && hits == 2);
    assert(!aos_web_pack_idle(pixels, 81, packed, words-1, &hits) && hits == 0);
    assert(aos_web_pack_idle(pixels, 81, packed, words, &hits) == words && hits == 2);
    assert(packed[0] == packed[1] && packed[2] == packed[3] && packed[0] != packed[2]);
    assert(packed[4] != packed[2] && packed[5] != packed[4]);
    for (unsigned i = 0; i <= 81; ++i) {
        if (i < 81) pixels[i] ^= 1;
        aos_web_idle_mask(packed, pixels, 81, mask);
        for (unsigned j = 0; j < 3; ++j)
            assert(mask[j] == (i < 81 && i / 32 == j ? 1u << (i % 32) : 0u));
        if (i < 81) pixels[i] ^= 1;
    }
    puts("重複區塊、同位置不同內容、容量邊界、尾端及單像素差異通過");
}

static void check_idle(void) {
    uint32_t source[520], next[520], packed[600], mask[18];
    for (uint32_t i = 0; i < 520; ++i) {
        // 包含純白、黑、透明、有細節和看起來像索引的資料。
        const uint32_t colors[] = {0xffffffffu, 0xff000000u, 0x00000004u, 0xff050607u, 0};
        source[i] = colors[(i / 16) % 5];
        if (i % 80 == 63) source[i] ^= 1;
    }
    for (uint32_t count = 1; count <= 520; ++count) {
        uint32_t words = aos_web_pack_idle(source, count, NULL, 600, NULL);
        assert(words && words % 4 == 0 && words < 600);
        assert(!aos_web_pack_idle(source, count, packed, words - 1, NULL));
        packed[words] = 0xabcdefu;
        assert(aos_web_pack_idle(source, count, packed, words, NULL) == words && packed[words] == 0xabcdefu);
        memcpy(next, source, count * 4);
        for (uint32_t i = 0; i <= count; ++i) {
            if (i < count) next[i] ^= 1u << (i % 32);
            memset(mask, 0xff, sizeof mask);
            aos_web_idle_mask(packed, next, count, mask);
            assert(mask[(count + 31) / 32] == UINT32_MAX);
            for (uint32_t j = 0; j < (count + 31) / 32; ++j)
                assert(mask[j] == (i < count && j == i / 32 ? 1u << (i % 32) : 0u));
            if (i < count) next[i] = source[i];
        }
    }
    // 用舊的白底轉換取得參考結果。連續像素跨列，最後一組為任意長度。
    for (int blue = 0; blue <= 1; ++blue) {
        uint8_t input[520 * 4 + 1];
        for (unsigned i = 0; i < 520; ++i) {
            uint8_t *p = input + 1 + i * 4;
            p[0] = 26;
            p[1] = 48;
            p[2] = 19;
            p[3] = i % 41 ? 255 : 63;
        }
        for (uint32_t count = 1; count <= 520; ++count) {
            unsigned bytes = count * 4;
            assert(aos_web_pixels_on_white(input + 1, bytes, bytes, (uint8_t *)source, bytes, bytes, count, 1, blue));
            assert(aos_web_pack_idle(source, count, packed, 600, NULL));
            assert(aos_web_matches_idle_white(input + 1, count, blue, packed));
            for (uint32_t i = 0; i < count; ++i) {
                input[1 + i * 4] ^= 1;
                assert(!aos_web_matches_idle_white(input + 1, count, blue, packed));
                input[1 + i * 4] ^= 1;
            }
        }
    }
    puts("靜止畫面 RGBA 與 BGRA 白底比對、透明度、錯位來源及逐像素變更通過");
    assert(!aos_web_pack_idle(source, 0, NULL, 0, NULL));
    assert(!aos_web_pack_idle(source, AOS_WEB_MAX_PIXELS + 1, NULL, UINT32_MAX, NULL));
    puts("WebView 靜止基準 520 種長度、逐位元變動、索引界線及不完整尾組通過");
}

int main(void) {
    check_reused_blocks();
    check_idle();
    check_mask_edges();
    check_rows();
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
