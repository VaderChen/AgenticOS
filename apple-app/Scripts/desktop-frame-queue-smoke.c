// 直接測試桌面用的保留、發布及回收邏輯。GPU 像素由 desktop-snapshot-native-smoke.sh 另行核對。
#include "../Native/iPadUserland.c"
#include <assert.h>
#include <sched.h>
#include <math.h>

enum { WIDTH = 31, HEIGHT = 9, PITCH = 36, RUNS = 30000 };
static uint32_t slots[AOS_METAL_FRAME_SLOTS][HEIGHT][PITCH];
static unsigned notified;
static void update(void *context) { ++*(unsigned *)context; }

// 此測試不建立啟動畫面或 Metal 物件。
void boot_splash_destroy(struct BootSplash *splash) { assert(!splash); }
void aos_snapshot_destroy(void *snapshot) { assert(!snapshot); }
void aos_snapshot_invalidate(void *snapshot) { assert(!snapshot); }

static AOSMetalFrames *create(void) {
    assert(AOS_METAL_FRAME_SLOTS == 2);
    memset(slots, 0xcd, sizeof slots);
    AOSMetalFrames *q = aos_metal_frames_create(slots[0], slots[1], WIDTH, HEIGHT, PITCH * 4);
    assert(q && open_event(q->fifo_event));
    return q;
}

static void publish(AOSMetalFrames *q, uint32_t value) {
    uint32_t pixels[WIDTH * HEIGHT];
    for (unsigned i = 0; i < WIDTH * HEIGHT; i++) pixels[i] = value;
    struct FrameTransfer tx = {.frames = q, .source = (const uint8_t *)pixels};
    assert(reserve_frame(q, &tx));
    finish_frame(&tx, -1, 0);
}

static int fifo(AOSMetalFrames *q) {
    struct FrameTransfer tx = {.frames = q, .fifo = true, .shared = true};
    if (!reserve_frame(q, &tx)) return -1;
    assert(tx.first);
    finish_frame(&tx, 1, 0);
    return (int)tx.slot;
}

static void check_fifo(void) {
    AOSMetalFrames *q = create();
    aos_metal_frames_set_update(q, update, &notified);
    uint64_t seq = 0;
    bool ordered = false;
    assert(aos_metal_frame_acquire(q, 0, &seq) == -1);
    publish(q, 1);
    int old = aos_metal_frame_acquire(q, 0, &seq);
    assert(old >= 0 && seq == 1);
    assert(aos_metal_frame_prepare(q, old, &seq, &ordered) == old && seq == 1 && !ordered);
    assert(aos_metal_frame_prepare(q, 1 - old, &seq, &ordered) == -1);
    // 第一個 FIFO 畫格已排隊，另一槽仍由等待 drawable 的即時呈現器持有。
    int first = fifo(q);
    assert(first >= 0 && first != old && fifo(q) == -1);
    char event;
    assert(read(q->fifo_event[0], &event, 1) == -1 && errno == EAGAIN);
    assert(aos_metal_frame_prepare(q, old, &seq, &ordered) == first && seq == 2 && ordered);
    assert(read(q->fifo_event[0], &event, 1) == 1);
    int second = fifo(q);
    assert(second == old);
    ordered = false;
    assert(aos_metal_frame_prepare(q, first, &seq, &ordered) == first && seq == 2 && ordered);
    assert(fifo(q) == -1);
    aos_metal_frame_submit_fifo(q, first, 10);
    aos_metal_frame_release(q, first);
    assert(aos_metal_frame_acquire(q, seq, &seq) == second && seq == 3);
    aos_metal_frame_submit_fifo(q, second, 11);
    aos_metal_frame_release(q, second);
    // 提交後尚未上屏，不可覆寫。第二張回呼先到時也要等第一張。
    assert(fifo(q) == -1 && !aos_metal_frame_available(q, 0));
    aos_metal_frame_presented(q, second, 3, 11, true, 2.0);
    assert(q->fifo_count == 2 && fifo(q) == -1);
    aos_metal_frame_presented(q, first, 2, 10, true, 1.0);
    assert(!q->fifo_count && read(q->fifo_event[0], &event, 1) == 1);

    int retry = fifo(q);
    assert(retry >= 0 && aos_metal_frame_acquire(q, seq, &seq) == retry && seq == 4);
    aos_metal_frame_submit_fifo(q, retry, 12);
    aos_metal_frame_release(q, retry);
    aos_metal_frame_presented(q, retry, seq, 12, true, 0);
    assert(q->fifo_count == 1 && aos_metal_frame_acquire(q, seq, &seq) == retry);
    aos_metal_frame_submit_fifo(q, retry, 13);
    aos_metal_frame_presented(q, retry, seq, 12, true, 3.0);
    assert(q->fifo_count == 1);
    aos_metal_frame_presented(q, retry, seq, 13, true, 3.0);
    // 某些裝置先收到上屏通知，GPU 完成回呼仍未釋放目標。
    assert(fifo(q) != retry && q->fifo_count == 1);
    assert(fifo(q) == -1);
    aos_metal_frame_release(q, retry);
    assert(read(q->fifo_event[0], &event, 1) == 1);
    int last = aos_metal_frame_acquire(q, seq, &seq);
    assert(last >= 0 && seq == 5);
    aos_metal_frame_submit_fifo(q, last, 14);
    aos_metal_frame_release(q, last);
    aos_metal_frame_presented(q, last, seq, 14, true, 4.0);
    AOSFrameStats stats = aos_metal_frame_stats(q);
    assert(stats.fifo_peak == 2 && !stats.fifo_depth && stats.fifo_presented == 4);
    assert(stats.fifo_waits == 5 && stats.metal_snapshots == 4 && stats.cpu_snapshots == 1);
    assert(!stats.direct_panel_bytes && !stats.direct_panel_regions);
    aos_metal_framebuffer_written(q, 3, 8192);
    aos_metal_framebuffer_written(q, 1, 4);
    PyObject *metrics = frame_statistics(q);
    assert(metrics && PyDict_Size(metrics) == 23);
    assert(PyLong_AsLong(PyDict_GetItemString(metrics, "direct_panel_regions")) == 4);
    assert(PyLong_AsLong(PyDict_GetItemString(metrics, "direct_panel_bytes")) == 8196);
    assert(PyLong_AsLong(PyDict_GetItemString(metrics, "direct_panel_batches")) == 1);
    assert(PyLong_AsLong(PyDict_GetItemString(metrics, "direct_panel_batch_bytes")) == 8192);
    assert(PyLong_AsLong(PyDict_GetItemString(metrics, "gpu_samples_1s")) == 0);
    assert(PyLong_AsLong(PyDict_GetItemString(metrics, "framebuffer_slots")) == 2);
    assert(PyLong_AsLong(PyDict_GetItemString(metrics, "framebuffer_row_bytes")) == PITCH * 4);
    assert(PyLong_AsLong(PyDict_GetItemString(metrics, "framebuffer_bytes")) == sizeof slots);
    assert(PyLong_AsLong(PyDict_GetItemString(metrics, "metal_snapshots")) == 4);
    assert(PyLong_AsLong(PyDict_GetItemString(metrics, "cpu_snapshots")) == 1);
    assert(PyLong_AsLong(PyDict_GetItemString(metrics, "fifo_waits")) == 5);
    assert(!PyErr_Occurred());
    Py_DECREF(metrics);
    aos_metal_frames_destroy(q);
}

static void check_gpu_timing(void) {
    AOSMetalFrames *q = create();
    uint64_t seq = 0;
    for (unsigned i = 1; i <= 24; ++i) {
        publish(q, i);
        int slot = aos_metal_frame_acquire(q, seq, &seq);
        assert(slot >= 0);
        double start = i == 21 ? 0 : 1;
        double end = i == 22 ? -1 : i == 23 ? NAN : 1 + i / 1000000.0;
        aos_metal_frame_completed(q, slot, i != 24, start, end);
        aos_metal_frame_completed(q, slot, false, 1, 2);
    }
    AOSFrameStats s = aos_metal_frame_stats(q);
    assert(s.gpu_failures == 1 && s.gpu_samples_1s == 20);
    assert(s.gpu_p95_us == 19 && s.gpu_max_us == 20);
    PyObject *metrics = frame_statistics(q);
    assert(PyLong_AsLong(PyDict_GetItemString(metrics, "gpu_failures")) == 1);
    assert(PyLong_AsLong(PyDict_GetItemString(metrics, "gpu_p95_us")) == 19);
    assert(PyLong_AsLong(PyDict_GetItemString(metrics, "gpu_max_us")) == 20);
    Py_DECREF(metrics);
    for (unsigned i = 0; i < s.gpu_samples_1s; ++i) q->gpu_history.completed.stamps[i] = 1;
    s = aos_metal_frame_stats(q);
    assert(!s.gpu_samples_1s && !s.gpu_p95_us && !s.gpu_max_us && s.gpu_failures == 1);
    aos_metal_frames_destroy(q);
}

static void check_handoff(void) {
    AOSMetalFrames *q = create();
    aos_metal_frames_set_update(q, update, &notified);
    publish(q, 10);
    uint64_t seq = 0;
    int held = aos_metal_frame_acquire(q, 0, &seq);
    assert(held >= 0);
    publish(q, 11);
    unsigned before = notified;
    assert(aos_metal_frame_acquire(q, 0, &seq) == -1);
    assert(aos_metal_frame_acquire(q, 0, &seq) == -1);
    aos_metal_frame_release(q, held);
    assert(notified == before + 1);
    assert(aos_metal_frame_acquire(q, seq, &seq) == 1 - held && seq == 2);
    aos_metal_frame_release(q, 1 - held);
    // 同畫面重送時恰好遇到寫入，完成通知仍須喚醒等待中的讀取端。
    struct FrameTransfer tx = {.frames = q};
    assert(reserve_frame(q, &tx));
    assert(aos_metal_frame_acquire(q, 0, &seq) == -1);
    finish_frame(&tx, 0, 0);
    assert(notified == before + 2);
    held = aos_metal_frame_acquire(q, 0, &seq);
    assert(held >= 0 && seq == 2);
    aos_metal_frame_release(q, held);
    aos_metal_frames_destroy(q);
}

static void *writer(void *context) {
    for (unsigned i = 2; i <= RUNS; ++i) {
        publish(context, i);
        if (i % 17 == 0) sched_yield();
    }
    return NULL;
}

static void check_race(void) {
    AOSMetalFrames *q = create();
    publish(q, 1);
    pthread_t thread;
    assert(!pthread_create(&thread, NULL, writer, q));
    uint64_t seen = 0;
    const uint64_t start = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    while (seen < RUNS) {
        assert(clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - start < 20ULL * 1000000000);
        uint64_t seq = 0;
        int slot = aos_metal_frame_acquire(q, seen, &seq);
        if (slot < 0) { sched_yield(); continue; }
        assert(seq > seen);
        sched_yield();
        bool ordered = true;
        slot = aos_metal_frame_prepare(q, slot, &seq, &ordered);
        assert(slot >= 0 && !ordered);
        for (unsigned y = 0; y < HEIGHT; ++y) {
            for (unsigned x = 0; x < WIDTH; ++x) assert(slots[slot][y][x] == seq);
            for (unsigned x = WIDTH; x < PITCH; ++x) assert(slots[slot][y][x] == 0xcdcdcdcd);
        }
        seen = seq;
        aos_metal_frame_release(q, slot);
    }
    assert(!pthread_join(thread, NULL));
    assert(aos_metal_frame_stats(q).cpu_snapshots == RUNS);
    aos_metal_frames_destroy(q);
}

int main(void) {
    Py_IsolatedFlag = 1;
    Py_Initialize();
    check_fifo();
    check_gpu_timing();
    assert(Py_FinalizeEx() == 0);
    check_handoff();
    check_race();
    puts("GPU 計時、失敗、過期、雙緩衝 30000 次發布、畫格交接、最後一幀、FIFO 滿載、亂序回呼、重送與喚醒通過");
}
