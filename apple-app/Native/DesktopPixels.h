#ifndef AGENTICOS_DESKTOP_PIXELS_H
#define AGENTICOS_DESKTOP_PIXELS_H

#include <stddef.h>
#include <stdint.h>
#ifdef __aarch64__
#include <arm_neon.h>
#endif

// 截圖沿用原本的 noneSkipFirst 語意。直接將 BGRX 轉成緊密排列的 RGB，
// 不複製未使用的高位元組，也不將它視為透明度。
static inline void aos_pack_rgb(uint8_t *target, const uint8_t *source, size_t count) {
#ifdef __aarch64__
    while (count >= 16) {
        uint8x16x4_t channels = vld4q_u8(source);
        uint8x16x3_t rgb = {{channels.val[2], channels.val[1], channels.val[0]}};
        vst3q_u8(target, rgb);
        target += 48;
        source += 64;
        count -= 16;
    }
#endif
    for (size_t x = 0; x < count; ++x) {
        target[3*x] = source[4*x + 2];
        target[3*x + 1] = source[4*x + 1];
        target[3*x + 2] = source[4*x];
    }
}

#endif
