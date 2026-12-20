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

// 每秒最多保留 256 筆，繪圖回呼只記錄時間，分位數在查詢端計算。
enum { AOS_RECENT_CAPACITY = 256 };
typedef struct {
    uint64_t stamps[AOS_RECENT_CAPACITY], count;
} AOSFrameHistory;

static inline void aos_frame_mark(AOSFrameHistory *history, uint64_t stamp) {
    if (!stamp || (history->count && stamp <= history->stamps[(history->count - 1) % AOS_RECENT_CAPACITY])) return;
    history->stamps[history->count++ % AOS_RECENT_CAPACITY] = stamp;
}

// 反向略過未來時間，以二分搜尋定位視窗起點。索引是寫入序號，取值時才環繞。
typedef struct { uint64_t begin, end; } AOSRecentRange;

static inline AOSRecentRange aos_recent_range(const AOSFrameHistory *history, uint64_t now) {
    uint64_t end = history->count;
    uint64_t first = end > AOS_RECENT_CAPACITY ? end - AOS_RECENT_CAPACITY : 0;
    while (end > first && history->stamps[(end - 1) % AOS_RECENT_CAPACITY] > now) --end;
    if (first == end || now - history->stamps[(end - 1) % AOS_RECENT_CAPACITY] >= 1000000000ULL)
        return (AOSRecentRange){end, end};
    if (now - history->stamps[first % AOS_RECENT_CAPACITY] < 1000000000ULL)
        return (AOSRecentRange){first, end};
    uint64_t limit = end;
    while (first < limit) {
        uint64_t mid = first + (limit - first) / 2;
        if (now - history->stamps[mid % AOS_RECENT_CAPACITY] >= 1000000000ULL) first = mid + 1;
        else limit = mid;
    }
    return (AOSRecentRange){first, end};
}

// P95 是由大到小第 floor(n / 20) + 1 筆，只需維護最大 13 筆。
// 上屏間隔和 GPU 執行時間使用相同算法，單位分別為奈秒與微秒。
typedef struct {
    unsigned count;
    uint64_t tail[1 + AOS_RECENT_CAPACITY / 20];
} AOSRecentDurations;

static inline void aos_duration_add(AOSRecentDurations *values, uint64_t duration) {
    unsigned index = AOS_RECENT_CAPACITY / 20;
    if (values->count < index) index = values->count;
    ++values->count;
    if (duration <= values->tail[index]) return;
    while (index && duration > values->tail[index - 1]) {
        values->tail[index] = values->tail[index - 1];
        --index;
    }
    values->tail[index] = duration;
}

static inline uint64_t aos_duration_p95(const AOSRecentDurations *values) {
    return values->tail[values->count / 20];
}

static inline AOSRecentDurations aos_frame_intervals(const AOSFrameHistory *history, AOSRecentRange range) {
    AOSRecentDurations values = {0};
    for (uint64_t i = range.begin + 1; i < range.end; ++i) {
        aos_duration_add(&values, history->stamps[i % AOS_RECENT_CAPACITY] -
                                  history->stamps[(i - 1) % AOS_RECENT_CAPACITY]);
    }
    return values;
}

static inline double aos_recent_p95_ms(const AOSRecentDurations *intervals) {
    uint64_t ns = aos_duration_p95(intervals);
    return ns > 100000000 ? -1 : (ns + 99999) / 100000 / 10.0;
}

// 桌面輸出與 WebView 快照各持一份歷史。完成通知只記一筆，在查詢時才求分位數。
typedef struct {
    AOSFrameHistory completed;
    uint32_t microseconds[AOS_RECENT_CAPACITY];
} AOSGPUHistory;

typedef struct {
    uint32_t count, p95_us, max_us;
} AOSGPUTiming;

static inline uint32_t aos_gpu_elapsed_us(double start, double end) {
    double us = (end - start) * 1e6;
    if (!(start > 0 && us > 0 && us <= UINT32_MAX)) return 0;
    return us < 1 ? 1 : (uint32_t)(us + 0.5);
}

static inline void aos_gpu_mark(AOSGPUHistory *history, uint64_t stamp, uint32_t us) {
    if (!us) return;
    uint64_t index = history->completed.count;
    aos_frame_mark(&history->completed, stamp);
    if (history->completed.count != index)
        history->microseconds[index % AOS_RECENT_CAPACITY] = us;
}

static inline AOSGPUTiming aos_gpu_recent(const AOSGPUHistory *history, uint64_t now) {
    AOSRecentRange range = aos_recent_range(&history->completed, now);
    AOSRecentDurations values = {0};
    for (uint64_t i = range.begin; i < range.end; ++i)
        aos_duration_add(&values, history->microseconds[i % AOS_RECENT_CAPACITY]);
    return (AOSGPUTiming){values.count, (uint32_t)aos_duration_p95(&values), (uint32_t)values.tail[0]};
}
