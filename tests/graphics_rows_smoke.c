#define _POSIX_C_SOURCE 200809L
#include "../linux/graphics/damage.h"
#undef NDEBUG
#include "graphics_start_fixture.h"
#include <stdio.h>
#include <string.h>

enum { DOUBLE_W = 307, DOUBLE_H = 261 };

static void check_desktop_scale(unsigned scale);
static void check_window_border(void);

/* 在已安裝 Vulkan 合成器的 Linux 比對局部更新與完整畫面，涵蓋狀態列、圖層與光球。 */
int main(void) {
    enum { W = 87, H = 62 };
    uint32_t source[W * H], layer[W * H];
    uint32_t reference[2 * W * 4 * H];
    graphics_test_start(DOUBLE_W, DOUBLE_H, 2 * DOUBLE_W, 2 * DOUBLE_W);
    for (unsigned i = 0; i < W * H; i++) {
        source[i] = ((i * 1042637u) ^ (i * 257)) & 0xffffff;
        layer[i] = ((i * 0x13abcdu) ^ 0x296692) & 0xffffff;
        if (i % 3) source[i] = 0xfe000000u | ((i * 7u) % (W * H));
    }
    for (unsigned i = 0; i < 4 * W; i++)
        source[i] = 0x8833120c;
    source[13 * W + 35] = 0xfe000000;
    source[W + 4] = 0xfe000154u;
    source[25 * W + 57] = 0xfeffffffu;
    source[44 * W + 52] = GFX_ORB_PIXEL;

    const unsigned starts[] = {0, 0, W / 3, W - 5};
    const unsigned ends[] = {W, 9, 2 * W / 3, W};
    const unsigned heights[] = {H, 2 * H, 3 * H, 4 * H, 2 * H + 1, H / 2};
    for (unsigned rotation = 0; rotation < 360; rotation += 90) {
        for (unsigned i = 0; i < sizeof heights / sizeof *heights; i++) {
            unsigned w = i == 4 ? W + 5 : 2 * W, h = heights[i];
            struct FrameSpec frame = {
                .sw = W, .sh = H, .dw = rotation % 180 ? h : w, .dh = rotation % 180 ? w : h,
                .rotation = rotation, .format = {264, 136, 8, 392}, .bar_height = 4,
                .layer_pixels = W * H, .layer_rgba = i % 2,
                .orb = {.cx = 44, .cy = 44, .span = 20, .tick = 411, .left = 0x661100, .middle = 0xff99, .right = 0x3333}
            };
            frame.w = frame.dw;
            frame.h = frame.dh;
            const uint32_t *full = graphics_frame(&frame, source, layer, NULL, false);
            assert(full);
            memcpy(reference, full, (size_t)frame.dw * frame.dh * sizeof *full);
            for (unsigned top = 0; top < H; top += 3) {
                for (unsigned k = 0; k < sizeof starts / sizeof *starts; k++) {
                    struct Region r = graphics_project(&frame, starts[k], top, ends[k], top + 6 < H ? top + 6 : H);
                    /* 偏移一個實體畫素，檢查取樣跨越來源列邊界時的顏色。 */
                    frame.x = r.x + (r.w > 3);
                    frame.y = r.y + (r.h > 3);
                    frame.w = r.w > 3 ? r.w - 2 : r.w;
                    frame.h = r.h > 3 ? r.h - 2 : r.h;
                    const uint32_t *part = graphics_frame(&frame, source, layer, NULL, false);
                    assert(part);
                    for (unsigned y = 0; y < frame.h; y++) {
                        const uint32_t *expected = reference + (frame.y + y) * frame.dw + frame.x;
                        if (memcmp(part + y * frame.w, expected, frame.w * sizeof *part)) {
                            fprintf(stderr, "畫素比對失敗，旋轉 %u 度，畫面 %u × %u，位置 (%u, %u)\n",
                                    rotation, frame.dw, frame.dh, frame.x, frame.y + y);
                            return 1;
                        }
                    }
                }
            }
        }
    }

    check_desktop_scale(1);
    check_desktop_scale(2);
    check_window_border();
    puts("原尺寸與兩倍縮放對通用 Vulkan 參照，四個旋轉與三種色彩格式共 336 次逐像素比對通過。");
}

/* 大視窗邊框與重新取樣的外圈應與內容一起提交，且只攜帶用得到的來源。 */
static void check_window_border(void) {
    enum { W = 181, H = 117, X = 10, Y = 12, CW = 160, CH = 90 };
    static uint32_t src[W * H], layer[CW * CH], reference[4 * W * H];
    for (unsigned i = 0; i < W * H; ++i) src[i] = i * 367u & 0xffffffu;
    for (unsigned y = 0; y < CH; ++y) for (unsigned x = 0; x < CW; ++x) {
        unsigned i = y * CW + x;
        layer[i] = 0xa0000000u | (i * 3977u & 0xffffffu);
        src[(Y+y)*W+X+x] = 0xfe000000u | i;
    }
    src[(Y+4)*W+X+CW/2] = 0xfeffffffu;
    src[(Y+5)*W+X+CW/2] = 0xf44721;
    for (unsigned mode = 0; mode < 3; ++mode) {
        /* 稀疏或隨機引用仍交由 GPU 解析，可避免主機轉色。 */
        if (mode == 2) {
            for (unsigned i = 0; i < W * H; ++i)
                src[i] = i % 13 ? (i * 1117u & 0xffffffu) : 0xfe000000u | (i * 141u % (CW * CH));
        }
        struct FrameSpec f = {
            .sw = W, .sh = H, .dw = 2 * H, .dh = 2 * W, .rotation = 90,
            .format = {264, 136, 8, 392}, .bar_height = 4, .layer_pixels = CW * CH, .layer_rgba = mode % 2
        };
        f.w = f.dw;
        f.h = f.dh;
        const uint32_t *full = graphics_frame(&f, src, layer, NULL, false);
        assert(full);
        memcpy(reference, full, sizeof reference);
        struct Region r = graphics_project(&f, X - 1, Y - 1, X + CW + 1, Y + CH + 1);
        f.x = r.x; f.y = r.y; f.w = r.w; f.h = r.h;
        struct Region tile = graphics_source_tile(&f);
        const uint32_t *part = graphics_frame(&f, src, layer, NULL, false);
        assert(part);
        size_t saved = 0;
        if (graphics_supports_tiles() && mode != 2)
            saved = (W * H + CW * CH - (size_t)tile.w * tile.h) * sizeof *part;
        assert((uintptr_t)full - (uintptr_t)part == saved);
        for (unsigned y = 0; y < f.h; ++y)
            assert(!memcmp(part + (size_t)y * f.w, reference + (size_t)(f.y + y) * f.dw + f.x,
                           f.w * sizeof *part));
    }
    puts("大型視窗邊界、兩種圖層格式及稀疏引用均通過畫素與傳輸量核對。");
}

static void check_desktop_scale(unsigned scale) {
    enum { W = DOUBLE_W, H = DOUBLE_H };
    static uint32_t source[W * H], layer[W * H], reference[4 * W * H];
    /* 啟用光球會走通用合成路徑。來源沒有光球標記，可作為一般桌面的獨立參照。 */
    for (unsigned y = 0; y < H; ++y) for (unsigned x = 0; x < W; ++x) {
        unsigned i = y * W + x;
        uint32_t flat = x < W / 2 ? 0x817f00 : 0xfaeafe;
        uint32_t rgb = y % 13 ? flat : ((i * 0x34977u) & 0xffffff);
        layer[i] = (i % 2 ? 0xfe000000u : 0xfd000000u) | rgb;
        source[i] = x % 11 || y % 13 == 0 ? 0xfe000000u | i : flat;
        /* 首尾索引連續的列，中間仍可能換到另一個圖層像素或含越界索引。 */
        if (x == W/2 && y % 13 == 0) source[i] = 0xfe000000u | ((i + W + 3) % (W * H));
        if (x == W/3 && y % 7 == 0) source[i] = 0xfeffffffu;
        if (y < 4) source[i] = x % 5 ? 0x7e11233cu : 0xfe000000u | i;
    }
    const struct PixelFormat formats[] = {{264, 136, 8, 392}, {181, 86, 5, 0}, {8, 136, 264, 0}};
    for (unsigned rotation = 0; rotation < 360; rotation += 90) {
        for (unsigned k = 0; k < sizeof formats / sizeof *formats; ++k) {
            struct FrameSpec f = {.sw = W, .sh = H, .dw = scale * (rotation % 180 ? H : W),
                .dh = scale * (rotation % 180 ? W : H), .rotation = rotation, .bar_height = 4,
                .format = formats[k], .layer_pixels = W * H, .layer_rgba = k % 2,
                .orb = {.cx = W / 2, .cy = H / 2, .span = 1}};
            f.w = f.dw;
            f.h = f.dh;
            const uint32_t *full = graphics_frame(&f, source, layer, NULL, false);
            assert(full);
            memcpy(reference, full, (size_t)f.dw * f.dh * sizeof *full);
            f.orb.span = 0;
            for (unsigned n = 0; n < 14; ++n) {
                if (n >= 10) {
                    /* 涵蓋不完整的工作組、奇偶邊界，以及緊貼面板右下方的區塊。 */
                    f.w = 255 + (n - 10);
                    f.h = 256 + (n - 10);
                    f.x = n % 2 ? f.dw - f.w : (n + 1) % (f.dw - f.w + 1);
                    f.y = n % 2 ? f.dh - f.h : n % (f.dh - f.h + 1);
                } else if (n) {
                    f.x = n == 9 ? f.dw - 3 : n * 37 % (f.dw - 8);
                    f.y = n == 9 ? f.dh - 3 : n * 71 % (f.dh - 8);
                    f.w = n == 9 ? 3 : 1 + n % 7;
                    f.h = n == 9 ? 3 : 1 + n % 5;
                }
                const uint32_t *part = graphics_frame(&f, source, layer, NULL, false);
                assert(part);
                for (unsigned y = 0; y < f.h; ++y)
                    assert(!memcmp(part + (size_t)y*f.w, reference + (size_t)(f.y+y)*f.dw + f.x,
                                   f.w * sizeof *part));
            }
        }
    }
}
