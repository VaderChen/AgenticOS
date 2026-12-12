#pragma once
#include <stdint.h>

// 計入靜止及暫停時間。只採用同一條 Metal 畫格佇列上遞增的實際呈現時間。
typedef struct {
    uint64_t first_ns, last_ns, longest_ns, samples;
    uint64_t intervals[1001]; // 每格 0.1 毫秒，最後一格代表超過 100 毫秒。
} AOSPresentationTiming;

static inline void aos_presentation_sample(AOSPresentationTiming *timing, uint64_t stamp) {
    if (stamp <= timing->last_ns) return;
    if (timing->samples == 0) {
        timing->first_ns = stamp;
    } else {
        uint64_t delta = stamp - timing->last_ns;
        if (delta > timing->longest_ns) timing->longest_ns = delta;
        uint64_t index = (delta - 1) / 100000;
        timing->intervals[index < 1000 ? index : 1000]++;
    }
    timing->last_ns = stamp;
    timing->samples++;
}

static inline double aos_presentation_fps(const AOSPresentationTiming *timing) {
    if (timing->samples < 2) return 0;
    return (timing->samples - 1) * 1e9 / (timing->last_ns - timing->first_ns);
}

// 回傳 P95 所在區間的上界。-1 表示超過 100 毫秒，0 表示樣本不足。
static inline double aos_presentation_p95_ms(const AOSPresentationTiming *timing) {
    if (timing->samples < 2) return 0;
    uint64_t count = timing->samples - 1;
    uint64_t rank = count - count / 20;
    for (unsigned i = 0; i < 1000; ++i) {
        if (rank <= timing->intervals[i]) return (i + 1) / 10.0;
        rank -= timing->intervals[i];
    }
    return -1;
}
