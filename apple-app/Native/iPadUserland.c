#define PY_SSIZE_T_CLEAN
#include "DesktopBridge.h"
#include "DesktopPixels.h"
#include "PresentationTiming.h"
#include "FrameSync.h"
#include <TargetConditionals.h>

#if TARGET_OS_OSX || (TARGET_OS_IOS && !TARGET_OS_SIMULATOR)
#include <CoreFoundation/CoreFoundation.h>
#if TARGET_OS_OSX
#include <Python3/Python.h>
#include <dlfcn.h>
#include <libgen.h>
#include <limits.h>
#else
#include <Python/Python.h>
#endif
#include <dispatch/dispatch.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <time.h>

// 由原生 Metal 合成器提供 Python 可呼叫的圖形工作程序。
PyObject *aos_metal_graphics(int log, void *wallpaper_mailbox);
void aos_metal_graphics_report(PyObject *graphics);

void *aos_snapshot_create(void *first, void *second, void *third, unsigned width,
                          unsigned height, size_t pitch, void **pixels);
int aos_snapshot_copy(void *context, unsigned latest, unsigned slot, bool first);
int aos_snapshot_copy_shared(void *context, unsigned latest, unsigned slot, bool first,
                             void *pixels, size_t length, size_t offset, size_t pitch, PyObject *metal_import);
bool aos_snapshot_submit(void *context, unsigned latest, unsigned slot, bool first,
                         void (*complete)(void *, int), void *transfer);
void aos_snapshot_destroy(void *context);
void aos_snapshot_invalidate(void *context);
void *aos_snapshot_source(void *context);
void aos_snapshot_bind_views(void *context, void *first, void *second);
void *aos_snapshot_view(void *context, unsigned slot);
void aos_snapshot_trim(void *context, unsigned slot);
void *aos_snapshot_restore(void *context, unsigned slot);

struct AOSMetalFrames {
    pthread_mutex_t lock;
    pthread_cond_t released;
    bool waiting_for_release;
    void *slots[AOS_METAL_FRAME_SLOTS];
    bool initialized[AOS_METAL_FRAME_SLOTS];
    unsigned width, height;
    size_t row_bytes, pitch;
    unsigned latest;
    uint64_t sequence;
    uint64_t last_presented, last_vblank_ns;
    uint64_t presentations;
    AOSPresentationTiming timing;
    AOSFrameHistory published_history, presented_history;
    AOSGPUHistory gpu_history;
    uint64_t gpu_failures;
    uint64_t copied_bytes, snapshots, cpu_snapshots, async_snapshots, transfers, transfer_ns, transfer_cpu_ns;
    uint64_t shared_snapshots, shared_published;
    uint64_t slot_trims, slot_expansions, last_overlap_ns;
    uint64_t direct_panel_regions, direct_panel_bytes;
    uint64_t direct_panel_batches, direct_panel_batch_bytes;
    uint64_t fifo_sequence[AOS_METAL_FRAME_SLOTS], fifo_attempt[AOS_METAL_FRAME_SLOTS];
    uint64_t fifo_queued, fifo_presented, fifo_waits, fifo_retries;
    double fifo_displayed[AOS_METAL_FRAME_SLOTS], fifo_last_time;
    unsigned fifo_count, fifo_peak;
    void *snapshot, *surface;
    struct BootSplash *splash;
    unsigned splash_frames;
    int writing, rendering;
    bool retry_acquire, retry_release, allow_overlap;
    // 非同步完成回呼可能停用 GPU 同步，同時客體會查詢共享畫面的可用性。
    _Atomic bool use_gpu;
    dispatch_group_t pending_snapshots;
    int completion[2];
    int fifo_event[2];
    bool fifo_waiting;
    AOSMetalFrameUpdate update, expanded;
    void *update_context;
    int pacing_log;
};

static AOSMetalFrames *frame_queue(void *first, void *second,
                                   unsigned width, unsigned height, size_t pitch) {
    if (!first || first == second || !width || !height ||
        width > AOS_PANEL_MAX_EDGE || height > AOS_PANEL_MAX_EDGE ||
        (uint64_t)width * height > AOS_PANEL_MAX_PIXELS || pitch < width * sizeof(uint32_t)) return NULL;
    AOSMetalFrames *frames = calloc(1, sizeof *frames);
    if (!frames) return NULL;
    if (pthread_mutex_init(&frames->lock, NULL)) {
        free(frames);
        return NULL;
    }
    if (pthread_cond_init(&frames->released, NULL)) {
        pthread_mutex_destroy(&frames->lock);
        free(frames);
        return NULL;
    }
    frames->slots[0] = first;
    frames->slots[1] = second;
    frames->width = width;
    frames->height = height;
    frames->row_bytes = width * sizeof(uint32_t);
    frames->pitch = pitch;
    frames->writing = frames->rendering = -1;
    frames->pacing_log = -1;
    frames->pending_snapshots = dispatch_group_create();
    frames->completion[0] = frames->completion[1] = -1;
    frames->fifo_event[0] = frames->fifo_event[1] = -1;
    return frames;
}

AOSMetalFrames *aos_metal_frames_create(void *first, void *second,
                                       unsigned width, unsigned height, size_t pitch) {
    return second ? frame_queue(first, second, width, height, pitch) : NULL;
}

static bool open_event(int descriptors[2]) {
    int ends[2];
    if (pipe(ends) != 0) return false;
    if (fcntl(ends[0], F_SETFL, O_NONBLOCK) < 0 || fcntl(ends[1], F_SETFL, O_NONBLOCK) < 0) {
        close(ends[0]);
        close(ends[1]);
        return false;
    }
    descriptors[0] = ends[0];
    descriptors[1] = ends[1];
    return true;
}

AOSMetalFrames *aos_metal_frames_create_display(void *pixels, void *buffer, void *texture,
                                               unsigned width, unsigned height, size_t pitch) {
    if (!buffer || !texture) return NULL;
    AOSMetalFrames *frames = frame_queue(pixels, NULL, width, height, pitch);
    if (!frames) return NULL;
    frames->snapshot = aos_snapshot_create(buffer, NULL, NULL, width, height, pitch, &frames->surface);
    if (!frames->snapshot) {
        aos_metal_frames_destroy(frames);
        return NULL;
    }
    aos_snapshot_bind_views(frames->snapshot, texture, NULL);
    const char *cpu = getenv("AGENTICOS_CPU_FRAME_SYNC");
    frames->use_gpu = !(cpu && !strcmp(cpu, "1"));
    const char *sync = getenv("AGENTICOS_SYNC_FRAME_SNAPSHOT");
    if (frames->use_gpu) {
        open_event(frames->fifo_event);
        if (frames->pending_snapshots && !(sync && !strcmp(sync, "1")))
            frames->allow_overlap = open_event(frames->completion);
    }
    return frames;
}

void *aos_metal_frame_texture(AOSMetalFrames *frames, int slot) {
    if ((unsigned)slot >= AOS_METAL_FRAME_SLOTS || !frames->snapshot) return NULL;
    // 呼叫端從 prepare 到 completed 之間持有這個槽。另一槽可同時由寫入端重建。
    return aos_snapshot_view(frames->snapshot, (unsigned)slot);
}

static bool trim_frames(AOSMetalFrames *frames, uint64_t quiet_ns) {
    pthread_mutex_lock(&frames->lock);
    const unsigned spare = (frames->latest + 1) % AOS_METAL_FRAME_SLOTS;
    if (!frames->snapshot || !frames->slots[spare]) {
        pthread_mutex_unlock(&frames->lock);
        return true;
    }
    // 讀取中的舊畫格、非同步快照及尚未確認上屏的 FIFO 都必須先完成。
    const bool idle = frames->writing < 0 && frames->rendering < 0 && !frames->fifo_count &&
        (!quiet_ns || clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - frames->last_overlap_ns >= quiet_ns);
    if (idle) {
        aos_snapshot_trim(frames->snapshot, spare);
        frames->slots[spare] = NULL;
        frames->initialized[spare] = false;
        frames->slot_trims++;
    }
    pthread_mutex_unlock(&frames->lock);
    return idle;
}

bool aos_metal_frames_trim(AOSMetalFrames *frames) {
    return trim_frames(frames, 0);
}

bool aos_metal_frames_trim_idle(AOSMetalFrames *frames) {
    return trim_frames(frames, 3 * NSEC_PER_SEC);
}

void aos_metal_frames_set_update(AOSMetalFrames *frames, AOSMetalFrameUpdate update,
                                 AOSMetalFrameUpdate expanded, void *context) {
    frames->update = update;
    frames->expanded = expanded;
    frames->update_context = context;
}

void aos_metal_frames_destroy(AOSMetalFrames *frames) {
    if (frames->completion[0] >= 0) {
        close(frames->completion[0]);
        close(frames->completion[1]);
    }
    if (frames->fifo_event[0] >= 0) {
        close(frames->fifo_event[0]);
        close(frames->fifo_event[1]);
    }
    if (frames->pending_snapshots) dispatch_release(frames->pending_snapshots);
    boot_splash_destroy(frames->splash);
    aos_snapshot_destroy(frames->snapshot);
    pthread_cond_destroy(&frames->released);
    pthread_mutex_destroy(&frames->lock);
    free(frames);
}

/* FIFO 保留最早提交的畫格，直到 CAMetalDrawable 回報實際呈現。由呼叫端持有 lock。 */
static unsigned fifo_head(const AOSMetalFrames *frames, bool unsent) {
    unsigned head = AOS_METAL_FRAME_SLOTS;
    for (unsigned slot = 0; slot < AOS_METAL_FRAME_SLOTS; ++slot) {
        if (frames->fifo_sequence[slot] && (!unsent || !frames->fifo_attempt[slot]) &&
            (head == AOS_METAL_FRAME_SLOTS || frames->fifo_sequence[slot] < frames->fifo_sequence[head]))
            head = slot;
    }
    return head;
}

static void wake_fifo(AOSMetalFrames *frames) {
    if (!frames->fifo_waiting) return;
    frames->fifo_waiting = false;
    const char ready = 1;
    while (write(frames->fifo_event[1], &ready, sizeof ready) < 0 && errno == EINTR) {}
}

bool aos_metal_frame_available(AOSMetalFrames *frames, uint64_t after) {
    pthread_mutex_lock(&frames->lock);
    const unsigned head = fifo_head(frames, true);
    const uint64_t serial = head < AOS_METAL_FRAME_SLOTS ? frames->fifo_sequence[head] : frames->fifo_count ? 0 : frames->sequence;
    bool available = serial > after;
    pthread_mutex_unlock(&frames->lock);
    return available;
}

static bool copy_frame(AOSMetalFrames *frames, void *destination, size_t capacity, bool rgb) {
    size_t row = rgb ? (size_t)frames->width * 3 : frames->row_bytes;
    if (!destination || capacity < row * frames->height) return false;
    pthread_mutex_lock(&frames->lock);
    // 只複製已發布的完整畫格。呈現器可以同時讀取，寫入端須等到複製結束。
    bool available = frames->sequence && frames->writing != (int)frames->latest;
    if (available) {
        const uint8_t *source = frames->slots[frames->latest];
        uint8_t *target = destination;
        for (unsigned y = 0; y < frames->height; ++y) {
            if (rgb) aos_pack_rgb(target + y * row, source + y * frames->pitch, frames->width);
            else memcpy(target + y * row, source + y * frames->pitch, row);
        }
    }
    pthread_mutex_unlock(&frames->lock);
    return available;
}

bool aos_metal_copy_pixels(AOSMetalFrames *frames, void *destination, size_t capacity) {
    return copy_frame(frames, destination, capacity, false);
}

bool aos_metal_copy_rgb(AOSMetalFrames *frames, void *destination, size_t capacity) {
    return copy_frame(frames, destination, capacity, true);
}

// 最多一位呈現器讀取。等候 drawable 期間可以直接換槽，兩個動作共用同一把鎖，
// 讓非 FIFO 的寫入端始終有一個可用目標。原來的槽若是 FIFO 就必須先上屏。
static int acquire_locked(AOSMetalFrames *frames, int held, uint64_t after, uint64_t *sequence) {
    const unsigned head = fifo_head(frames, true);
    const bool fifo = head < AOS_METAL_FRAME_SLOTS;
    if (!fifo && (frames->fifo_count || frames->sequence <= after)) return -1;
    if (frames->rendering != held) {
        // 換視窗時，舊呈現器可能尚有 GPU 工作。等真正釋放才通知新呈現器。
        if (held < 0) frames->retry_release = true;
        return -1;
    }
    const int candidate = (int)(fifo ? head : frames->latest);
    if (held == candidate || (held >= 0 && frames->fifo_sequence[held])) return -1;
    if (frames->writing == candidate) {
        frames->retry_acquire = true;
        return -1;
    }
    frames->rendering = candidate;
    *sequence = fifo ? frames->fifo_sequence[head] : frames->sequence;
    if (held >= 0) wake_fifo(frames);
    return candidate;
}

int aos_metal_frame_acquire(AOSMetalFrames *frames, uint64_t after, uint64_t *sequence) {
    pthread_mutex_lock(&frames->lock);
    int slot = acquire_locked(frames, -1, after, sequence);
    pthread_mutex_unlock(&frames->lock);
    return slot;
}

int aos_metal_frame_prepare(AOSMetalFrames *frames, int held, uint64_t *sequence, bool *fifo) {
    if ((unsigned)held >= AOS_METAL_FRAME_SLOTS) return -1;
    pthread_mutex_lock(&frames->lock);
    int slot = -1;
    if (frames->rendering == held) {
        slot = acquire_locked(frames, held, *sequence, sequence);
        if (slot < 0) slot = held;
        *fifo = frames->fifo_sequence[slot] == *sequence;
    }
    pthread_mutex_unlock(&frames->lock);
    return slot;
}

static void release_frame(AOSMetalFrames *frames, int slot, bool failed, uint32_t gpu_us) {
    pthread_mutex_lock(&frames->lock);
    bool retry = false;
    if (slot >= 0 && frames->rendering == slot) {
        // 與槽位釋放共用鎖。只有實際提交的指令才計時，取消或重複釋放不計入。
        if (failed) ++frames->gpu_failures;
        if (gpu_us) aos_gpu_mark(&frames->gpu_history, clock_gettime_nsec_np(CLOCK_UPTIME_RAW), gpu_us);
        frames->rendering = -1;
        if (frames->waiting_for_release) pthread_cond_signal(&frames->released);
        retry = frames->retry_release;
        frames->retry_release = false;
        if (!frames->fifo_sequence[slot]) wake_fifo(frames);
    }
    pthread_mutex_unlock(&frames->lock);
    if (retry && frames->update) frames->update(frames->update_context);
}

void aos_metal_frame_release(AOSMetalFrames *frames, int slot) {
    release_frame(frames, slot, false, 0);
}

void aos_metal_frame_completed(AOSMetalFrames *frames, int slot, bool success, double start, double end) {
    release_frame(frames, slot, !success, success ? aos_gpu_elapsed_us(start, end) : 0);
}

void aos_metal_frame_submit_fifo(AOSMetalFrames *frames, int slot, uint64_t attempt) {
    pthread_mutex_lock(&frames->lock);
    frames->fifo_attempt[slot] = attempt;
    pthread_mutex_unlock(&frames->lock);
}

AOSFrameStats aos_metal_frame_stats(AOSMetalFrames *frames) {
    pthread_mutex_lock(&frames->lock);
    uint64_t now = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    AOSFrameHistory published = frames->published_history, presented = frames->presented_history;
    AOSGPUHistory gpu = frames->gpu_history;
    AOSFrameStats stats = {.gpu_failures = frames->gpu_failures, .published = frames->sequence, .presented = frames->presentations,
        .framebuffer_trims = frames->slot_trims, .framebuffer_expansions = frames->slot_expansions,
        .framebuffer_active_bytes = frames->pitch * frames->height * (frames->slots[0] && frames->slots[1] ? 2u : 1u),
        .metal_snapshots = frames->snapshots + frames->shared_snapshots,
        .direct_panel_regions = frames->direct_panel_regions, .direct_panel_bytes = frames->direct_panel_bytes,
        .direct_panel_batches = frames->direct_panel_batches, .direct_panel_batch_bytes = frames->direct_panel_batch_bytes,
        .cpu_snapshots = frames->cpu_snapshots, .fifo_depth = frames->fifo_count,
        .fifo_peak = frames->fifo_peak, .fifo_presented = frames->fifo_presented,
        .fifo_waits = frames->fifo_waits};
    pthread_mutex_unlock(&frames->lock);
    AOSRecentRange sent = aos_recent_range(&published, now);
    AOSRecentRange shown = aos_recent_range(&presented, now);
    AOSGPUTiming completed = aos_gpu_recent(&gpu, now);
    stats.published_1s = sent.end - sent.begin;
    stats.presented_1s = shown.end - shown.begin;
    AOSRecentDurations intervals = aos_frame_intervals(&presented, shown);
    stats.p95_ms = aos_recent_p95_ms(&intervals);
    stats.longest_ms = intervals.tail[0] / 1e6;
    stats.gpu_samples_1s = completed.count;
    stats.gpu_p95_us = completed.p95_us;
    stats.gpu_max_us = completed.max_us;
    return stats;
}

static void record_presentation(AOSMetalFrames *frames, uint64_t sequence, double time) {
    if (sequence > frames->last_presented) {
        frames->last_presented = sequence;
        if (time < (double)UINT64_MAX / 1000000000.0) {
            uint64_t stamp = (uint64_t)(time * 1000000000.0 + 0.5);
            aos_presentation_sample(&frames->timing, stamp);
            aos_frame_mark(&frames->presented_history, stamp);
            frames->last_vblank_ns = frames->timing.last_ns;
        }
        frames->presentations++;
        if (frames->pacing_log >= 0)
            dprintf(frames->pacing_log, AOS_DISPLAY_LOG "_drawable_presented sequence=%llu at_s=%.6f\n", (unsigned long long)sequence, time);
    }
}

void aos_metal_frame_presented(AOSMetalFrames *frames, int slot, uint64_t sequence,
                              uint64_t attempt, bool fifo, double time) {
    pthread_mutex_lock(&frames->lock);
    bool redraw = false;
    if (!fifo) {
        if (time > 0) record_presentation(frames, sequence, time);
    } else if (frames->fifo_sequence[slot] == sequence && frames->fifo_attempt[slot] == attempt) {
        if (time <= 0) {
            frames->fifo_attempt[slot] = 0;
            frames->fifo_retries++;
        } else {
            frames->fifo_displayed[slot] = time;
            unsigned head;
            while ((head = fifo_head(frames, false)) < AOS_METAL_FRAME_SLOTS && frames->fifo_displayed[head] > 0) {
                const double shown = frames->fifo_displayed[head];
                frames->fifo_attempt[head] = 0;
                frames->fifo_displayed[head] = 0;
                // 回呼可交錯抵達。只有時間戳晚於上一張的畫格才移出佇列。
                if (shown <= frames->fifo_last_time) {
                    frames->fifo_retries++;
                    break;
                }
                record_presentation(frames, frames->fifo_sequence[head], shown);
                frames->fifo_last_time = shown;
                frames->fifo_sequence[head] = 0;
                frames->fifo_presented++;
                frames->fifo_count--;
                wake_fifo(frames);
            }
            redraw = fifo_head(frames, true) < AOS_METAL_FRAME_SLOTS;
        }
    }
    pthread_mutex_unlock(&frames->lock);
    if (redraw && frames->update) frames->update(frames->update_context);
}

struct FrameTransfer {
    AOSMetalFrames *frames;
    const uint8_t *source;
    uint64_t start;
    unsigned latest, slot;
    bool first, profile, gpu, asynchronous, shared, fifo;
};

// 記憶體不足而無法擴充時，普通翻頁沒有 FIFO 的重試機制。等呈現器放手後
// 可以原位更新最後一張，避免桌面停在舊畫面。只有配置失敗才等，且限制等待上限。
static bool wait_for_current_frame(AOSMetalFrames *frames, unsigned latest) {
    if (frames->waiting_for_release) return false;
    frames->waiting_for_release = true;
    uint64_t now = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    const uint64_t deadline = now + 100 * NSEC_PER_MSEC;
    while (frames->rendering == (int)latest && now < deadline) {
        const struct timespec timeout = {.tv_nsec = (long)(deadline - now)};
        if (pthread_cond_timedwait_relative_np(&frames->released, &frames->lock, &timeout)) break;
        now = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    }
    frames->waiting_for_release = false;
    return frames->latest == latest && frames->rendering < 0;
}

static bool reserve_frame(AOSMetalFrames *frames, struct FrameTransfer *transfer) {
    bool expanded = false;
    pthread_mutex_lock(&frames->lock);
    const unsigned latest = frames->latest;
    unsigned slot = latest;
    if (transfer->fifo) {
        for (slot = 0; slot < AOS_METAL_FRAME_SLOTS &&
             (frames->rendering == (int)slot || frames->fifo_sequence[slot]); ++slot) {}
    } else if (frames->rendering == (int)latest) {
        slot = (latest + 1) % AOS_METAL_FRAME_SLOTS;
    }
    // 復原後仍能直接使用目前畫格。只在讀寫重疊、或 FIFO 需要另一槽時才配置。
    if (slot < AOS_METAL_FRAME_SLOTS && !frames->slots[slot] && frames->writing < 0 &&
        (transfer->fifo || !frames->fifo_count)) {
        if (transfer->fifo && frames->rendering != (int)latest && !frames->fifo_sequence[latest]) {
            slot = latest;
        } else {
            frames->slots[slot] = aos_snapshot_restore(frames->snapshot, slot);
            if (frames->slots[slot]) {
                frames->slot_expansions++;
                expanded = true;
            } else if (!transfer->shared && !transfer->fifo && wait_for_current_frame(frames, latest)) {
                slot = latest;
            } else {
                slot = AOS_METAL_FRAME_SLOTS;
            }
        }
    }
    if (slot == AOS_METAL_FRAME_SLOTS || frames->writing >= 0 ||
        (!transfer->fifo && frames->fifo_count > 0)) {
        if (transfer->fifo) {
            char notifications[32];
            while (read(frames->fifo_event[0], notifications, sizeof notifications) > 0) {}
            frames->fifo_waiting = true;
            frames->fifo_waits++;
        }
        pthread_mutex_unlock(&frames->lock);
        return false;
    }
    frames->writing = (int)slot;
    if (slot != latest || frames->fifo_count)
        frames->last_overlap_ns = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    transfer->latest = latest;
    transfer->slot = slot;
    transfer->first = transfer->fifo || !frames->sequence;
    transfer->gpu = frames->use_gpu && transfer->source == frames->surface;
    pthread_mutex_unlock(&frames->lock);
    if (expanded && frames->expanded) frames->expanded(frames->update_context);
    return true;
}

static void finish_frame(const struct FrameTransfer *transfer, int changed, uint64_t cpu_start) {
    AOSMetalFrames *frames = transfer->frames;
    const unsigned slot = transfer->slot, latest = transfer->latest;
    const uint8_t *source = transfer->source;
    size_t copied = 0;
    const bool cpu = !transfer->shared && changed < 0;
    // CPU 同步與失敗的共享快照都可能改寫部分像素，下一次輪替須重新同步。
    if (changed < 0 && frames->use_gpu) aos_snapshot_invalidate(frames->snapshot);
    if (transfer->gpu && changed < 0) {
        frames->use_gpu = false;
        frames->initialized[slot] = false;
    }
    if (transfer->shared) {
        if (changed >= 0) frames->initialized[slot] = true;
    } else if (changed < 0) {
        // 輪替時先與目前畫面比對，即使候選緩衝區已含正確像素，仍須發布變更。
        changed = 1;
        if (slot != latest) {
            const uint8_t *current = frames->slots[latest];
            unsigned row = 0;
            while (row < frames->height &&
                   !memcmp(current + row * frames->pitch, source + row * frames->row_bytes, frames->row_bytes))
                ++row;
            changed = row != frames->height;
        }
        if (changed) {
            copied = aos_sync_frame_pixels(frames->slots[slot], frames->pitch, source, frames->row_bytes,
                                           frames->height, frames->initialized[slot]);
            if (slot == latest && !copied) changed = 0;
            frames->initialized[slot] = true;
        }
    } else {
        frames->initialized[slot] = true;
    }
    pthread_mutex_lock(&frames->lock);
    if (cpu) {
        frames->cpu_snapshots++;
    } else if (changed >= 0 && transfer->gpu && !transfer->shared) {
        frames->snapshots++;
        frames->async_snapshots += transfer->asynchronous;
    }
    if (transfer->shared && changed >= 0) {
        frames->shared_snapshots++;
        frames->shared_published += changed != 0;
    }
    if (transfer->profile) {
        frames->transfers++;
        frames->transfer_cpu_ns += clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID) - cpu_start;
        frames->transfer_ns += clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - transfer->start;
    }
    if (changed > 0) {
        frames->copied_bytes += copied;
        frames->latest = slot;
        frames->sequence++;
        aos_frame_mark(&frames->published_history, clock_gettime_nsec_np(CLOCK_UPTIME_RAW));
        if (transfer->fifo) {
            frames->fifo_sequence[slot] = frames->sequence;
            frames->fifo_count++;
            frames->fifo_queued++;
            if (frames->fifo_count > frames->fifo_peak) frames->fifo_peak = frames->fifo_count;
        }
    }
    bool notify = changed > 0 || frames->retry_acquire;
    frames->retry_acquire = false;
    frames->writing = -1;
    if (frames->fifo_count < AOS_METAL_FRAME_SLOTS) wake_fifo(frames);
    pthread_mutex_unlock(&frames->lock);
    if (notify && frames->update) frames->update(frames->update_context);
}

static void snapshot_completed(void *opaque, int changed) {
    struct FrameTransfer *transfer = opaque;
    AOSMetalFrames *frames = transfer->frames;
    uint64_t cpu_start = transfer->profile ? clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID) : 0;
    finish_frame(transfer, changed, cpu_start);
    // 每次至多有一次翻頁在等待，重複使用同一組通知描述符。
    const char completed = 1;
    while (write(frames->completion[1], &completed, sizeof completed) < 0 && errno == EINTR) {}
    dispatch_group_leave(frames->pending_snapshots);
    free(transfer);
}

static bool begin_snapshot(struct FrameTransfer transfer, uint64_t cpu_start) {
    struct FrameTransfer *pending = malloc(sizeof *pending);
    if (!pending) return false;
    AOSMetalFrames *frames = transfer.frames;
    transfer.asynchronous = true;
    *pending = transfer;
    dispatch_group_enter(frames->pending_snapshots);
    if (!aos_snapshot_submit(frames->snapshot, transfer.latest, transfer.slot, transfer.first,
                             snapshot_completed, pending)) {
        dispatch_group_leave(frames->pending_snapshots);
        free(pending);
        return false;
    }
    if (transfer.profile) {
        uint64_t used = clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID) - cpu_start;
        pthread_mutex_lock(&frames->lock);
        frames->transfer_cpu_ns += used;
        pthread_mutex_unlock(&frames->lock);
    }
    return true;
}

// /proc/agenticos-framebuffer 一次開檔只讀一份數字。列距與解析度在佇列存續期間固定。
static PyObject *frame_statistics(AOSMetalFrames *frames) {
    AOSFrameStats s = aos_metal_frame_stats(frames);
    return Py_BuildValue("{s:K,s:K,s:K,s:K,s:d,s:d,s:I,s:K,s:K,s:K,s:K,s:K,s:K,s:K,s:I,s:I,s:K,s:K,s:I,s:I,s:I,s:K,s:K,s:K,s:K,s:K}",
        "published", (unsigned long long)s.published, "presented", (unsigned long long)s.presented,
        "published_1s", (unsigned long long)s.published_1s, "presented_1s", (unsigned long long)s.presented_1s,
        "p95_ms", s.p95_ms, "longest_ms", s.longest_ms,
        "framebuffer_slots", (unsigned)AOS_METAL_FRAME_SLOTS,
        "framebuffer_row_bytes", (unsigned long long)frames->pitch,
        "framebuffer_bytes", (unsigned long long)frames->pitch * frames->height * AOS_METAL_FRAME_SLOTS,
        "framebuffer_active_bytes", (unsigned long long)s.framebuffer_active_bytes,
        "framebuffer_trims", (unsigned long long)s.framebuffer_trims,
        "framebuffer_expansions", (unsigned long long)s.framebuffer_expansions,
        "metal_snapshots", (unsigned long long)s.metal_snapshots,
        "cpu_snapshots", (unsigned long long)s.cpu_snapshots,
        "fifo_depth", s.fifo_depth, "fifo_peak", s.fifo_peak,
        "fifo_presented", (unsigned long long)s.fifo_presented, "fifo_waits", (unsigned long long)s.fifo_waits,
        "gpu_samples_1s", s.gpu_samples_1s, "gpu_p95_us", s.gpu_p95_us, "gpu_max_us", s.gpu_max_us,
        "gpu_failures", (unsigned long long)s.gpu_failures,
        "direct_panel_regions", (unsigned long long)s.direct_panel_regions,
        "direct_panel_bytes", (unsigned long long)s.direct_panel_bytes,
        "direct_panel_batches", (unsigned long long)s.direct_panel_batches,
        "direct_panel_batch_bytes", (unsigned long long)s.direct_panel_batch_bytes);
}

static PyObject *publish_frame(PyObject *capsule, PyObject *arguments) {
    AOSMetalFrames *frames = PyCapsule_GetPointer(capsule, "AgenticOS.Frames");
    if (!frames) return NULL;
    // fbdev 查詢最近一次上屏時間時，沿用現行畫面緩衝區的擁有權。
    if (!PyTuple_GET_SIZE(arguments)) {
        pthread_mutex_lock(&frames->lock);
        uint64_t stamp = frames->last_vblank_ns;
        pthread_mutex_unlock(&frames->lock);
        return PyLong_FromUnsignedLongLong(stamp);
    }
    if (PyTuple_GET_SIZE(arguments) == 1) {
        PyObject *payload = PyTuple_GET_ITEM(arguments, 0);
        if (payload == Py_None) return frame_statistics(frames);
        struct BootFrameRequest request;
        _Static_assert(sizeof request == 76, "fbdev boot frame");
        if (!PyBytes_Check(payload) || PyBytes_GET_SIZE(payload) != sizeof request) Py_RETURN_FALSE;
        memcpy(&request, PyBytes_AS_STRING(payload), sizeof request);
        // 僅寫入目前的共享畫面，仍由桌面透過 FBIOPAN_DISPLAY 發布。
        pthread_mutex_lock(&frames->lock);
        const struct BootPanel panel = {
            .pixels = frames->surface, .stride = frames->row_bytes,
            .width = frames->width, .height = frames->height, .bytes = 4,
            .red = {16, 8}, .green = {8, 8}, .blue = {0, 8}
        };
        bool drawn = frames->surface && frames->writing < 0 &&
                     boot_splash_render_frame(&frames->splash, &panel, &request);
        if (drawn) frames->splash_frames++;
        pthread_mutex_unlock(&frames->lock);
        return PyBool_FromLong(drawn);
    }
    unsigned long long address, length = 0, offset = 0;
    unsigned pitch = 0;
    int overlap, fifo = 0;
    PyObject *metal_import = NULL;
    if (!PyArg_ParseTuple(arguments, "Kp|KKIpO!", &address, &overlap, &length, &offset, &pitch, &fifo,
                          &PyDict_Type, &metal_import)) return NULL;
    struct FrameTransfer transfer = {.frames = frames, .source = (const uint8_t *)(uintptr_t)address,
                                     .profile = frames->pacing_log >= 0, .shared = length != 0, .fifo = fifo};
    if (transfer.fifo && (!transfer.shared || frames->fifo_event[0] < 0)) return PyLong_FromLong(-ENOTSUP);
    if (transfer.shared) {
        const size_t page = (size_t)getpagesize();
        if (!frames->use_gpu) return PyLong_FromLong(-ENOTSUP);
        if (!address || address % page || length % page || offset >= length || offset % sizeof(uint32_t) ||
            pitch < frames->row_bytes || pitch > 65536 || pitch % sizeof(uint32_t) ||
            (size_t)(frames->height - 1) * pitch + frames->row_bytes > length - offset)
            return PyLong_FromLong(-EINVAL);
    }
    if (!reserve_frame(frames, &transfer)) {
        if (transfer.fifo) return PyLong_FromLong(frames->fifo_event[0]);
        if (transfer.shared) return PyLong_FromLong(-EAGAIN);
        Py_RETURN_NONE;
    }
    transfer.start = transfer.profile ? clock_gettime_nsec_np(CLOCK_UPTIME_RAW) : 0;
    const uint64_t cpu_start = transfer.profile ? clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID) : 0;
    if (transfer.shared) {
        int changed = aos_snapshot_copy_shared(frames->snapshot, transfer.latest, transfer.slot, transfer.first,
                                               (void *)(uintptr_t)address, length, offset, pitch, metal_import);
        finish_frame(&transfer, changed, cpu_start);
        if (PyErr_Occurred()) return NULL;
        return PyLong_FromLong(changed < 0 ? -EIO : 0);
    }
    if (overlap && transfer.gpu && frames->allow_overlap && begin_snapshot(transfer, cpu_start)) {
        return PyLong_FromLong(frames->completion[0]);
    }
    int changed = transfer.gpu ? aos_snapshot_copy(frames->snapshot, transfer.latest, transfer.slot, transfer.first) : -1;
    finish_frame(&transfer, changed, cpu_start);
    Py_RETURN_NONE;
}

static PyMethodDef frame_callback = {"publish_frame", publish_frame, METH_VARARGS, NULL};

void *aos_metal_framebuffer_target(PyObject *present, unsigned width, unsigned height, AOSMetalFrames **owner) {
    if (!PyCFunction_Check(present) || PyCFunction_GetFunction(present) != publish_frame) return NULL;
    AOSMetalFrames *frames = PyCapsule_GetPointer(PyCFunction_GetSelf(present), "AgenticOS.Frames");
    if (!frames) return NULL;
    pthread_mutex_lock(&frames->lock);
    void *target = frames->use_gpu && frames->writing < 0 && width == frames->width && height == frames->height
        ? aos_snapshot_source(frames->snapshot) : NULL;
    if (target) *owner = frames;
    pthread_mutex_unlock(&frames->lock);
    return target;
}

// 只有命令完成後才累加。切換顯示模式會建立新佇列，避免把不同尺寸的計數混在一起。
void aos_metal_framebuffer_written(AOSMetalFrames *frames, unsigned regions, uint64_t bytes) {
    pthread_mutex_lock(&frames->lock);
    frames->direct_panel_regions += regions;
    frames->direct_panel_bytes += bytes;
    if (regions > 1) {
        frames->direct_panel_batches++;
        frames->direct_panel_batch_bytes += bytes;
    }
    pthread_mutex_unlock(&frames->lock);
}

struct FrameFactory {
    void *context;
    AOSMetalFrameCreate create;
    AOSMetalFrameRelease release;
    int pacing_log;
};

struct FrameOwner {
    void *object;
    AOSMetalFrameRelease release;
};

static void release_frame_owner(PyObject *capsule) {
    struct FrameOwner *owner = PyCapsule_GetContext(capsule);
    AOSMetalFrames *frames = PyCapsule_GetPointer(capsule, "AgenticOS.Frames");
    if (frames->pending_snapshots)
        dispatch_group_wait(frames->pending_snapshots, DISPATCH_TIME_FOREVER);
    pthread_mutex_lock(&frames->lock);
    frames->pacing_log = -1;
    pthread_mutex_unlock(&frames->lock);
    owner->release(owner->object);
    free(owner);
}

static PyObject *create_frame_surface(PyObject *capsule, PyObject *arguments) {
    struct FrameFactory *factory = PyCapsule_GetPointer(capsule, "AgenticOS.FrameFactory");
    unsigned width, height;
    if (!factory || !PyArg_ParseTuple(arguments, "II", &width, &height)) return NULL;
    struct FrameOwner *owner = malloc(sizeof *owner);
    if (!owner) return PyErr_NoMemory();
    owner->release = factory->release;
    AOSMetalFrames *frames = factory->create(factory->context, width, height, &owner->object);
    if (!frames) {
        free(owner);
        return PyErr_NoMemory();
    }
    frames->pacing_log = factory->pacing_log;
    PyObject *surface = PyCapsule_New(frames, "AgenticOS.Frames", NULL);
    if (!surface) {
        owner->release(owner->object);
        free(owner);
        return NULL;
    }
    PyCapsule_SetContext(surface, owner);
    PyCapsule_SetDestructor(surface, release_frame_owner);
    PyObject *present = PyCFunction_NewEx(&frame_callback, surface, NULL);
    Py_DECREF(surface);
    if (!present) return NULL;
    return Py_BuildValue("(NK)", present, (unsigned long long)(uintptr_t)frames->surface);
}

static PyMethodDef frame_factory = {"create_frame_surface", create_frame_surface, METH_VARARGS, NULL};

static pthread_mutex_t python_lock = PTHREAD_MUTEX_INITIALIZER;
static bool python_ready;

static int initialize_python(const char *home, const char *modules, const char *engine) {
    pthread_mutex_lock(&python_lock);
    if (python_ready) {
        pthread_mutex_unlock(&python_lock);
        return 0;
    }
    setenv("LIBUNICORN_PATH", engine, 1);
    PyPreConfig pre;
    PyPreConfig_InitIsolatedConfig(&pre);
    pre.utf8_mode = 1;
    PyStatus status = Py_PreInitialize(&pre);
    PyConfig config;
    PyConfig_InitIsolatedConfig(&config);
    config.write_bytecode = 0;
    config.install_signal_handlers = 0;
    config.buffered_stdio = 0;
    #if TARGET_OS_OSX
    // 標準函式庫位於實際載入的 Xcode Python 版本旁。
    Dl_info python_library;
    char library_path[PATH_MAX];
    if (!dladdr((const void *)Py_GetVersion, &python_library) ||
        strlcpy(library_path, python_library.dli_fname, sizeof library_path) >= sizeof library_path) {
        pthread_mutex_unlock(&python_lock);
        return 1;
    }
    home = dirname(library_path);
    #endif
    if (!PyStatus_Exception(status)) status = PyConfig_SetBytesString(&config, &config.home, home);
    if (!PyStatus_Exception(status)) status = Py_InitializeFromConfig(&config);
    PyConfig_Clear(&config);
    if (PyStatus_Exception(status)) {
        fprintf(stderr, "Python 啟動失敗：%s\n", status.err_msg ? status.err_msg : "未知錯誤");
        pthread_mutex_unlock(&python_lock);
        return 1;
    }
    PyObject *path = PyUnicode_DecodeFSDefault(modules);
    python_ready = path && PyList_Insert(PySys_GetObject("path"), 0, path) == 0;
    Py_XDECREF(path);
    if (!python_ready) PyErr_Print();
    PyEval_SaveThread();
    pthread_mutex_unlock(&python_lock);
    return python_ready ? 0 : 1;
}

static int call_userland(const char *name, PyObject *args, int log) {
    PyObject *module = args ? PyImport_ImportModule("linuxarm64") : NULL;
    PyObject *function = module ? PyObject_GetAttrString(module, name) : NULL;
    PyObject *result = function ? PyObject_CallObject(function, args) : NULL;
    long status = result ? PyLong_AsLong(result) : 126;
    if (PyErr_Occurred()) {
        #if PY_VERSION_HEX >= 0x030C0000
        PyObject *error = PyErr_GetRaisedException();
        PyObject *message = error ? PyObject_Str(error) : NULL;
        const char *text = message ? PyUnicode_AsUTF8(message) : NULL;
        if (text) dprintf(log, "%s\n", text);
        if (error) PyErr_DisplayException(error);
        Py_XDECREF(error);
        Py_XDECREF(message);
        PyErr_Clear();
        #else
        PyObject *type, *error, *traceback;
        PyErr_Fetch(&type, &error, &traceback);
        PyObject *message = error ? PyObject_Str(error) : NULL;
        const char *text = message ? PyUnicode_AsUTF8(message) : NULL;
        if (text) dprintf(log, "%s\n", text);
        Py_XDECREF(message);
        PyErr_Restore(type, error, traceback);
        PyErr_Print();
        #endif
        status = 126;
    }
    Py_XDECREF(result);
    Py_XDECREF(function);
    Py_XDECREF(module);
    Py_XDECREF(args);
    return (int)status;
}

int aos_ipad_unpack(const char *home, const char *modules, const char *engine, const char *archive, const char *destination) {
    if (initialize_python(home, modules, engine)) return 126;
    PyGILState_STATE state = PyGILState_Ensure();
    int status = call_userland("unpack_embedded", Py_BuildValue("(ss)", archive, destination), STDERR_FILENO);
    PyGILState_Release(state);
    return status;
}

struct GuestSurfaceHost {
    void *context;
    AOSGuestSurfaceOpen open;
};

static PyObject *open_guest_surface(PyObject *capsule, PyObject *argument) {
    struct GuestSurfaceHost *host = PyCapsule_GetPointer(capsule, "AgenticOS.GuestSurface");
    if (!host) return NULL;
    int fd;
    const char *video = NULL;
    unsigned width = 0, height = 0;
    int fill = 0, delta = 0, share = 0;
    if (PyTuple_Check(argument)) {
        if (!PyArg_ParseTuple(argument, "iyIIppp", &fd, &video, &width, &height, &fill, &delta, &share)) return NULL;
    } else if (!PyArg_Parse(argument, "i", &fd)) return NULL;
    int endpoint = fcntl(fd, F_DUPFD_CLOEXEC, 0);
    if (endpoint < 0) return PyErr_SetFromErrno(PyExc_OSError);
    host->open(host->context, endpoint, video, width, height, fill, delta, share);
    Py_RETURN_NONE;
}

static PyMethodDef surface_callback = {"open_guest_surface", open_guest_surface, METH_O, NULL};

// iPad 的沙盒不一定能讀取 /etc/localtime，從同一個原生時區取得名稱、偏移與規則。
static PyObject *system_zone(void) {
    CFTimeZoneRef zone = CFTimeZoneCopySystem();
    if (!zone) Py_RETURN_NONE;
    char name[128] = {0};
    if (!CFStringGetCString(CFTimeZoneGetName(zone), name, sizeof name, kCFStringEncodingUTF8))
        name[0] = 0;
    int seconds = (int)CFTimeZoneGetSecondsFromGMT(zone, CFAbsoluteTimeGetCurrent());
    CFDataRef data = CFTimeZoneGetData(zone);
    CFIndex size = data ? CFDataGetLength(data) : 0;
    PyObject *result = Py_BuildValue("(siy#)", name, seconds,
        size ? (const char *)CFDataGetBytePtr(data) : "", (Py_ssize_t)size);
    CFRelease(zone);
    return result;
}

int aos_metal_run(const char *home, const char *modules, const char *engine, const char *root,
                 const char *profile, int control, int wire, int log, AOSMetalFrames *frames,
                 void *context, AOSMetalFrameCreate create, AOSMetalFrameRelease release,
                 void *surface_context, AOSGuestSurfaceOpen surface_open, void *wallpaper_mailbox) {
    if (initialize_python(home, modules, engine)) return 126;
    PyGILState_STATE state = PyGILState_Ensure();
    const char *profile_frames = getenv("AGENTICOS_PROFILE_DESKTOP");
    pthread_mutex_lock(&frames->lock);
    if (profile_frames && !strcmp(profile_frames, "1")) frames->pacing_log = log;
    pthread_mutex_unlock(&frames->lock);
    PyObject *capsule = PyCapsule_New(frames, "AgenticOS.Frames", NULL);
    PyObject *present = capsule ? PyCFunction_NewEx(&frame_callback, capsule, NULL) : NULL;
    PyObject *graphics = aos_metal_graphics(log, wallpaper_mailbox);
    struct FrameFactory factory = {context, create, release, frames->pacing_log};
    PyObject *factory_capsule = PyCapsule_New(&factory, "AgenticOS.FrameFactory", NULL);
    PyObject *new_surface = factory_capsule ? PyCFunction_NewEx(&frame_factory, factory_capsule, NULL) : NULL;
    struct GuestSurfaceHost host = {surface_context, surface_open};
    PyObject *surface_capsule = surface_open ? PyCapsule_New(&host, "AgenticOS.GuestSurface", NULL) : NULL;
    PyObject *surface = surface_capsule ? PyCFunction_NewEx(&surface_callback, surface_capsule, NULL) : NULL;
    PyObject *zone = system_zone();
    PyObject *args = zone && present && graphics && new_surface && (!surface_open || surface) ?
        Py_BuildValue("(ssiiiOOIIKOOO)", root, profile, control, wire, log, present, graphics,
                      frames->width, frames->height, (unsigned long long)(uintptr_t)frames->surface,
                      new_surface, surface ? surface : Py_None, zone) : NULL;
    Py_XDECREF(zone);
    Py_XDECREF(surface);
    Py_XDECREF(surface_capsule);
    Py_XDECREF(new_surface);
    Py_XDECREF(factory_capsule);
    Py_XDECREF(present);
    Py_XDECREF(capsule);
    int status = call_userland("run_embedded", args, log);
    if (frames->pending_snapshots) dispatch_group_wait(frames->pending_snapshots, DISPATCH_TIME_FOREVER);
    if (graphics) aos_metal_graphics_report(graphics);
    Py_XDECREF(graphics);
    pthread_mutex_lock(&frames->lock);
    AOSPresentationTiming timing = frames->timing;
    uint64_t sequence = frames->sequence, presentations = frames->presentations, copied = frames->copied_bytes;
    uint64_t fifo_presented = frames->fifo_presented, fifo_waits = frames->fifo_waits, fifo_retries = frames->fifo_retries;
    frames->pacing_log = -1;
    pthread_mutex_unlock(&frames->lock);
    if (frames->splash_frames)
        dprintf(log, AOS_DISPLAY_LOG "_boot_splash native_frames=%u\n", frames->splash_frames);
    dprintf(log, AOS_DISPLAY_LOG "_frame_snapshot gpu_calls=%llu profiled_calls=%llu transfer_ms=%.3f cpu_ms=%.3f async_calls=%llu\n",
            (unsigned long long)frames->snapshots, (unsigned long long)frames->transfers,
            frames->transfer_ns / 1000000.0, frames->transfer_cpu_ns / 1000000.0,
            (unsigned long long)frames->async_snapshots);
    if (frames->shared_snapshots)
        dprintf(log, AOS_DISPLAY_LOG "_venus_frames gpu_calls=%llu published=%llu\n",
                (unsigned long long)frames->shared_snapshots, (unsigned long long)frames->shared_published);
    if (frames->fifo_queued)
        dprintf(log, AOS_DISPLAY_LOG "_venus_fifo queued=%llu presented=%llu peak=%u waits=%llu retries=%llu\n",
                (unsigned long long)frames->fifo_queued, (unsigned long long)fifo_presented,
                frames->fifo_peak, (unsigned long long)fifo_waits, (unsigned long long)fifo_retries);
    if (timing.samples > 1)
        dprintf(log, AOS_DISPLAY_LOG "_frame_timing samples=%llu span_ms=%.3f fps=%.2f p95_upper_ms=%.1f longest_ms=%.3f\n",
                (unsigned long long)timing.samples, (timing.last_ns - timing.first_ns) / 1e6,
                aos_presentation_fps(&timing), aos_presentation_p95_ms(&timing), timing.longest_ns / 1e6);
    dprintf(log, AOS_DISPLAY_LOG "_frame_transfer frames=%llu presented=%llu bytes=%llu full_bytes=%llu\n",
            (unsigned long long)sequence, (unsigned long long)presentations, (unsigned long long)copied,
            (unsigned long long)(sequence * frames->row_bytes * frames->height));
    PyGILState_Release(state);
    return status;
}
#endif
