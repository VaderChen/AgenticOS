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

/* 輸出可以用實體 vblank 作為格點原點，保留毫秒以下的相位。 */
static inline uint64_t display_next_vblank(uint64_t now,unsigned millihertz,uint64_t origin_ns) {
    const uint64_t cycle = 1000000000000ull;
    uint64_t nanos = now * 1000000;
    if (!origin_ns || (origin_ns > nanos && origin_ns-nanos > 2000000) ||
        (origin_ns <= nanos && nanos-origin_ns > 3000000000ull))
        return display_next_frame(now,millihertz);
    uint64_t offset = nanos >= origin_ns ? nanos-origin_ns : 0;
    uint64_t step = (offset * millihertz / cycle + 1) * cycle;
    uint64_t next_ns = origin_ns > nanos ? origin_ns : origin_ns+(step+millihertz-1)/millihertz;
    return (next_ns + 999999)/1000000;
}
