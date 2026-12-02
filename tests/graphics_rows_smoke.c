#include "../linux/graphics/client.h"
#include "../linux/graphics/damage.h"
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>

/* 在已安裝 Vulkan 合成器的 Linux 比對局部更新與完整畫面，涵蓋狀態列、圖層與光球。 */
int main(void) {
    enum { W = 87, H = 62 };
    uint32_t source[W * H], layer[] = {0x296692};
    uint32_t reference[2 * W * 4 * H];
    assert(graphics_start(W, H, 2 * W, 4 * H));
    for (unsigned i = 0; i < W * H; i++)
        source[i] = ((i * 1042637u) ^ (i * 257)) & 0xffffff;
    for (unsigned i = 0; i < 4 * W; i++)
        source[i] = 0x8833120c;
    source[13 * W + 35] = 0xfe000000;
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
                .layer_pixels = 1, .layer_rgba = 1,
                .orb = {.cx = 44, .cy = 44, .span = 20, .tick = 411, .left = 0x661100, .middle = 0xff99, .right = 0x3333}
            };
            frame.w = frame.dw;
            frame.h = frame.dh;
            const uint32_t *full = graphics_frame(&frame, source, layer, false);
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
                    const uint32_t *part = graphics_frame(&frame, source, layer, false);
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
}
