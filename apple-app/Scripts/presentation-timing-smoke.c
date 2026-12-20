// 直接測試 Metal 呈現回呼採用的累計器，不需要顯示器。
#include "../Native/PresentationTiming.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

static int order(const void *a, const void *b) {
    uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
    return (x > y) - (x < y);
}

static unsigned sample_count(const AOSFrameHistory *history, uint64_t now) {
    AOSRecentRange range = aos_recent_range(history, now);
    return (unsigned)(range.end - range.begin);
}

// 全排序核對不同長度、重複值和長尾。另用累計直方圖比對環繞後的最近一秒。
static void check_quantiles(void) {
    srand(1963);
    for (int trial = 0; trial < 5; ++trial) {
        AOSRecentDurations values = {0};
        uint64_t scratch[AOS_RECENT_CAPACITY];
        assert(aos_duration_p95(&values) == 0);
        for (unsigned i = 0; i < AOS_RECENT_CAPACITY; ++i) {
            scratch[i] = trial == 0 ? i : trial == 1 ? 256 - i : trial == 2 ? rand() % 3 : rand();
            aos_duration_add(&values, scratch[i]);
            qsort(scratch, i + 1, sizeof *scratch, order);
            assert(values.tail[0] == scratch[i]);
            assert(aos_duration_p95(&values) == scratch[i - (i + 1) / 20]);
        }
    }
    AOSFrameHistory history = {0};
    uint64_t t = 1;
    for (int n = 0; n < 1800; ++n) {
        t += n < 600 ? 500 : n < 1200 ? rand() % 20000000 + 1 : rand() % 200000000 + 1;
        aos_frame_mark(&history, t);
        uint64_t now = t - (n % 2);
        AOSPresentationTiming reference = {0};
        for (uint64_t i = history.count > 256 ? history.count - 256 : 0; i < history.count; ++i) {
            uint64_t stamp = history.stamps[i % 256];
            if (stamp <= now && now - stamp < 1000000000) aos_presentation_sample(&reference, stamp);
        }
        AOSRecentRange range = aos_recent_range(&history, now);
        AOSRecentDurations current = aos_frame_intervals(&history, range);
        assert(range.end - range.begin == reference.samples);
        assert(current.tail[0] == reference.longest_ns);
        assert(aos_recent_p95_ms(&current) == aos_presentation_p95_ms(&reference));
    }
}

static void check_gpu_history(void) {
    assert(aos_gpu_elapsed_us(0, 1) == 0 && aos_gpu_elapsed_us(-1, 1) == 0);
    assert(aos_gpu_elapsed_us(1, NAN) == 0 && aos_gpu_elapsed_us(1, INFINITY) == 0);
    assert(aos_gpu_elapsed_us(2, 1) == 0 && aos_gpu_elapsed_us(1, 1) == 0);
    assert(aos_gpu_elapsed_us(1, 1.0000001) == 1 && aos_gpu_elapsed_us(1, 1.0000016) == 2);
    assert(aos_gpu_elapsed_us(1, 5000) == 0);
    AOSGPUHistory web = {0}, display = {0};
    aos_gpu_mark(&display, 1000, 91);
    for (uint32_t i = 1; i <= 600; ++i) {
        aos_gpu_mark(&web, i + 1000, i);
        aos_gpu_mark(&web, i + 1000, 999);
        aos_gpu_mark(&web, i + 999, 777);
        aos_gpu_mark(&web, i + 1001, 0);
    }
    AOSGPUTiming full = aos_gpu_recent(&web, 1600);
    assert(full.count == 256 && full.max_us == 600 && full.p95_us == 588);
    AOSGPUTiming tail = aos_gpu_recent(&web, 1000001580);
    assert(tail.count == 20 && tail.p95_us == 599 && tail.max_us == 600);
    AOSGPUTiming early = aos_gpu_recent(&web, 1544);
    assert(early.count == 200 && early.p95_us == 534 && early.max_us == 544);
    AOSGPUTiming empty = aos_gpu_recent(&web, 1000001600);
    assert(!empty.count && !empty.max_us && !empty.p95_us);
    assert(aos_gpu_recent(&display, 1600).p95_us == 91);
    puts("GPU 雙佇列獨立計時、取整、樣本環繞、無效時間與過期通過");
}

int main(void) {
    check_gpu_history();
    AOSFrameHistory history = {0};
    check_quantiles();
    assert(!sample_count(&history, 0));
    for (uint64_t i = 1; i <= 480; ++i) {
        aos_frame_mark(&history, i * 5000000);
        aos_frame_mark(&history, i * 5000000 - 1);
        aos_frame_mark(&history, i * 5000000);
    }
    assert(history.count == 480);
    AOSRecentRange range = aos_recent_range(&history, 2400000000ULL);
    AOSRecentDurations recent = aos_frame_intervals(&history, range);
    assert(range.end - range.begin == 200 && recent.tail[0] == 5000000);
    assert(aos_recent_p95_ms(&recent) == 5.0);
    assert(sample_count(&history, 3399999999ULL) == 1);
    assert(!sample_count(&history, 3400000000ULL));
    AOSPresentationTiming timing = {0};
    aos_presentation_sample(&timing, 0);
    assert(!timing.samples && !aos_presentation_fps(&timing));
    const uint64_t start = 5000000000ULL;
    aos_presentation_sample(&timing, start);
    assert(!aos_presentation_p95_ms(&timing));
    for (unsigned i = 1; i <= 60; ++i) {
        uint64_t ns = start + i * 1000000000ULL / 60;
        aos_presentation_sample(&timing, ns);
        aos_presentation_sample(&timing, ns);
        aos_presentation_sample(&timing, ns - 1);
    }
    assert(timing.samples == 61 && timing.longest_ns == 16666667);
    assert(fabs(aos_presentation_fps(&timing) - 60) < 1e-8);
    assert(aos_presentation_p95_ms(&timing) == 16.7);
    aos_presentation_sample(&timing, start + 2000000000ULL);
    assert(timing.longest_ns == 1000000000ULL && aos_presentation_p95_ms(&timing) == 16.7);
    assert(aos_presentation_fps(&timing) == 30.5);
    AOSPresentationTiming slow = {0};
    aos_presentation_sample(&slow, start);
    for (int i = 0; i < 19; ++i) aos_presentation_sample(&slow, slow.last_ns + 100000000);
    aos_presentation_sample(&slow, slow.last_ns + 100000001);
    assert(aos_presentation_p95_ms(&slow) == 100);
    aos_presentation_sample(&slow, slow.last_ns + 100000001);
    assert(aos_presentation_p95_ms(&slow) == -1);
    puts("實際呈現時間、重複與倒序回呼、長停頓及 P95 邊界檢查通過");
}
