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

// 只在查詢時整理最近一秒，正常繪圖每幀只需記下時間戳。
typedef struct {
    uint64_t stamps[256], count;
} AOSFrameHistory;

static inline void aos_frame_mark(AOSFrameHistory *history, uint64_t stamp) {
    if (!stamp || (history->count && stamp <= history->stamps[(history->count - 1) % 256])) return;
    history->stamps[history->count++ % 256] = stamp;
}

static inline AOSPresentationTiming aos_frame_recent(const AOSFrameHistory *history, uint64_t now) {
    AOSPresentationTiming recent = {0};
    uint64_t start = history->count > 256 ? history->count - 256 : 0;
    for (uint64_t i = start; i < history->count; ++i) {
        uint64_t stamp = history->stamps[i % 256];
        if (stamp <= now && now - stamp < 1000000000ULL) aos_presentation_sample(&recent, stamp);
    }
    return recent;
}
