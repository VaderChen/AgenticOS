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

// 共享緩衝區可能從未對齊的位置開始，逐段比較時不可超過列尾。
// 單點更新最多寫入 64 位元組。
static inline size_t aos_sync_pixel_row(uint8_t *dst, const uint8_t *src, size_t bytes) {
    const size_t block = AOS_SYNC_BLOCK, step = 64;
    size_t offset = 0;
    // 跳過相同的前段，第一個有差異的區塊不再重複比對。
    while (bytes - offset >= block && aos_block_equal(dst + offset, src + offset)) offset += block;
    if (offset == bytes || (bytes - offset < block && !memcmp(dst + offset, src + offset, bytes - offset)))
        return 0;
    // 大幅更新時直接使用連續複製。取樣只用來選擇複製方式，不用來判定相同。
    size_t remaining = bytes - offset;
    if (remaining >= 3 * step && aos_dense_sample(dst + offset, src + offset) &&
        aos_dense_sample(dst + bytes - 16, src + bytes - 16) &&
        aos_dense_sample(dst + offset + remaining / 2, src + offset + remaining / 2)) {
        memcpy(dst + offset, src + offset, remaining);
        return remaining;
    }
    size_t copied = 0;
    do {
        size_t start = offset, end = bytes - offset < block ? bytes : offset + block;
        while (end - start > step && !memcmp(dst + start, src + start, step)) start += step;
        while (end - start > step) {
            size_t tail = start + (end - start - 1) / step * step;
            if (memcmp(dst + tail, src + tail, end - tail)) break;
            end = tail;
        }
        // 兩端已確認有差異。若中央兩處或首尾各自相鄰的小段也有變動，就連續複製。
        // 其餘情形逐段核對，保留未變動的間隙，末段只寫到實際列尾。
        size_t span = end - start;
        size_t tail = start + (span - 1) / step * step;
        size_t middle = start + span / 2;
        if (span <= 2 * step || aos_dense_sample(dst + middle, src + middle) ||
            (span > 4 * step && memcmp(dst + start + step, src + start + step, step) &&
             memcmp(dst + tail - step, src + tail - step, step))) {
            memcpy(dst + start, src + start, span);
            copied += span;
        } else {
            memcpy(dst + start, src + start, step);
            memcpy(dst + tail, src + tail, end - tail);
            copied += step + (end - tail);
            for (size_t pos = start + step; pos < tail; pos += step) {
                if (!memcmp(dst + pos, src + pos, step)) continue;
                memcpy(dst + pos, src + pos, step);
                copied += step;
            }
        }
        offset += block;
        while (offset < bytes && !memcmp(dst + offset, src + offset,
                                        bytes - offset < block ? bytes - offset : block)) offset += block;
    } while (offset < bytes);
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
