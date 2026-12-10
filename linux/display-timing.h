#pragma once
#include <stdint.h>

enum {
    DISPLAY_FALLBACK_MILLIHERTZ = 60000,
    DISPLAY_MIN_MILLIHERTZ = 1000,
    DISPLAY_MAX_MILLIHERTZ = 1000000,
};

/* 以單調時鐘格點安排下一幀，逾時跳過舊格點，分數更新率也不會累積誤差。 */
static inline uint64_t display_next_frame(uint64_t now, unsigned millihertz) {
    const uint64_t cycle = 1000000;
    uint64_t phase = now % cycle;
    uint64_t next = ((phase * millihertz / cycle + 1) * cycle + millihertz - 1) / millihertz;
    return now + (next - phase);
}
