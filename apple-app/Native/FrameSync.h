#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#if defined(__ARM_NEON) && defined(__aarch64__)
#include <arm_neon.h>
#endif

enum { AOS_SYNC_BLOCK = 1024 };

// 首像素不同即可走更新路徑。其餘情況逐位元比較完整區塊，
// 用 OR 合併差異，避免同一位置的兩處差異互相抵消。短尾列仍用 memcmp。
static inline bool aos_block_equal(const uint8_t *a, const uint8_t *b) {
#if defined(__ARM_NEON) && defined(__aarch64__)
    if (memcmp(a, b, 4)) return false;
    for (size_t offset = 0; offset < AOS_SYNC_BLOCK; offset += 512) {
        uint8x16_t any = vdupq_n_u8(0);
#if defined(__clang__)
#pragma clang loop unroll(full)
#endif
        for (size_t i = 0; i < 512; i += 16) {
            any = vorrq_u8(any, veorq_u8(vld1q_u8(a + offset + i), vld1q_u8(b + offset + i)));
        }
        if (vmaxvq_u8(any)) return false;
    }
    return true;
#else
    return !memcmp(a, b, AOS_SYNC_BLOCK);
#endif
}

// 取樣區的兩端須同時有差異，避免單個變動像素觸發大量寫入。
static inline bool aos_dense_sample(const uint8_t *dst, const uint8_t *src) {
    return memcmp(dst, src, 4) && memcmp(dst + 12, src + 12, 4);
}

// 取樣只決定是否整段複製，不能用來略過未比對的像素。
static inline bool aos_dense_span(const uint8_t *dst, const uint8_t *src, size_t bytes) {
    if (bytes < 192) return false;
    // 另查相鄰的區段，避免等距條紋同時落在所有等分取樣點。
    return aos_dense_sample(dst, src) &&
           aos_dense_sample(dst + bytes - 16, src + bytes - 16) &&
           aos_dense_sample(dst + bytes / 2, src + bytes / 2) &&
           aos_dense_sample(dst + 64, src + 64) &&
           aos_dense_sample(dst + bytes - 80, src + bytes - 80);
}

// 以 64 位元組為單位比對，發現差異直接寫回剛載入的來源向量。
static inline size_t aos_sync_segment(uint8_t *dst, const uint8_t *src) {
#if defined(__ARM_NEON) && defined(__aarch64__)
    uint8x16x4_t before = vld1q_u8_x4(dst);
    uint8x16x4_t after = vld1q_u8_x4(src);
    uint8x16_t diff = veorq_u8(before.val[0], after.val[0]);
    for (unsigned i = 1; i < 4; ++i)
        diff = vorrq_u8(diff, veorq_u8(before.val[i], after.val[i]));
    if (!vmaxvq_u8(diff)) return 0;
    vst1q_u8_x4(dst, after);
#else
    if (!memcmp(dst, src, 64)) return 0;
    memcpy(dst, src, 64);
#endif
    return 64;
}

// 來源和目標可能未對齊，短尾段不得讀寫到下一列。
static inline size_t aos_sync_pixel_row(uint8_t *dst, const uint8_t *src, size_t bytes) {
    const size_t block = AOS_SYNC_BLOCK;
    size_t copied = 0;
    while (bytes) {
        size_t span = bytes < block ? bytes : block;
        bool equal = span == block ? aos_block_equal(dst, src) : !memcmp(dst, src, span);
        if (!equal) {
            if (!copied && aos_dense_span(dst, src, bytes)) {
                memcpy(dst, src, bytes);
                return bytes;
            }
            if (span == block && aos_dense_span(dst, src, block)) {
                memcpy(dst, src, block);
                copied += block;
            } else {
                size_t i = 0;
                for (; span - i >= 64; i += 64)
                    copied += aos_sync_segment(dst + i, src + i);
                if (i < span && memcmp(dst + i, src + i, span - i)) {
                    memcpy(dst + i, src + i, span - i);
                    copied += span - i;
                }
            }
        }
        dst += span;
        src += span;
        bytes -= span;
    }
    return copied;
}

// 客體像素緊密排列，Metal 的列尾可能有對齊填充。
static inline size_t aos_sync_frame_pixels(uint8_t *target, size_t pitch, const uint8_t *source,
                                           size_t row_bytes, unsigned height, bool initialized) {
    if (!initialized && pitch == row_bytes) {
        memcpy(target, source, row_bytes * height);
        return row_bytes * height;
    }
    size_t copied = 0;
    for (unsigned row = 0; row < height; ++row) {
        uint8_t *dst = target + row * pitch;
        const uint8_t *src = source + row * row_bytes;
        if (!initialized) {
            memcpy(dst, src, row_bytes);
            copied += row_bytes;
            continue;
        }
        copied += aos_sync_pixel_row(dst, src, row_bytes);
    }
    return copied;
}
