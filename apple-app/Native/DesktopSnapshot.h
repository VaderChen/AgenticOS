#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>

// 每列只記錄最近一次更新的版本。不同讀者可略過任意數目的中間畫格。
static inline size_t aos_snapshot_scan(const uint8_t *pixels, const uint8_t *snapshot,
                                       size_t stride, size_t height, uint8_t *changed) {
    // 靜止區塊一次比對多列，只有發現差異才逐列判定。
    size_t count = 0;
    for (size_t y = 0; y < height;) {
        size_t rows = height - y < 64 ? height - y : 64;
        if (!memcmp(pixels + y * stride, snapshot + y * stride, rows * stride)) {
            memset(changed + y, 0, rows);
            y += rows;
            continue;
        }
        size_t end = y + rows;
        for (; y < end; ++y) {
            changed[y] = memcmp(pixels + y * stride, snapshot + y * stride, stride) != 0;
            count += changed[y];
        }
    }
    return count;
}

// 同一次複製中將相鄰列合成連續區間。首次讀取及無法對應的版本一律完整同步。
static inline size_t aos_snapshot_copy(uint8_t *dst, const uint8_t *src, size_t stride,
                                       size_t height, const uint64_t *versions, uint64_t after,
                                       uint64_t latest, size_t *top, size_t *bottom) {
    *top = height;
    *bottom = 0;
    if (after == latest) return 0;
    if (!after || after > latest) {
        *top = 0;
        *bottom = height;
        memcpy(dst, src, stride * height);
        return stride * height;
    }
    size_t copied = 0;
    for (size_t y = 0; y < height;) {
        if (versions[y] <= after) { ++y; continue; }
        size_t start = y++;
        while (y < height && versions[y] > after) ++y;
        if (start < *top) *top = start;
        *bottom = y;
        size_t length = (y - start) * stride;
        memcpy(dst + start * stride, src + start * stride, length);
        copied += length;
    }
    return copied;
}
