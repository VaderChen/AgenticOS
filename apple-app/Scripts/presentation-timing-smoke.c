// 直接測試 Metal 呈現回呼採用的累計器，不需要顯示器。
#include "../Native/PresentationTiming.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>

int main(void) {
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
