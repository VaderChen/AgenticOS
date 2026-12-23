#!/bin/sh
# 用正式配置與提交函式檢查非純色畫面、取樣碰撞、CPU 接手及雙槽與三槽輪替。
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/agenticos-snapshot.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
xcrun -sdk macosx metal -c Native/iPadDesktop.metal -o "$work/desktop.air"
xcrun -sdk macosx metallib "$work/desktop.air" -o "$work/default.metallib"
cat >"$work/main.m" <<'OBJC'
#import <Metal/Metal.h>
#include <assert.h>
#include <sys/mman.h>
#include <unistd.h>
#include <Python3/Python.h>
#include "FrameSync.h"
#include <stdio.h>
#include <string.h>

void *aos_snapshot_create(void *, void *, void *, unsigned, unsigned, size_t, void **);
void aos_snapshot_invalidate(void *);
int aos_snapshot_copy(void *, unsigned, unsigned, bool);
void aos_snapshot_destroy(void *);
int aos_snapshot_copy_shared(void *, unsigned, unsigned, bool, void *, size_t, size_t, size_t, PyObject *);

bool aos_snapshot_submit(void *, unsigned, unsigned, bool, void (*)(void *, int), void *);
void check_idle_frames(id<MTLDevice> device);

struct Pending {
    dispatch_semaphore_t done;
    int result;
};
static void completed(void *transfer, int changed) {
    struct Pending *pending = transfer;
    pending->result = changed;
    dispatch_semaphore_signal(pending->done);
}

static void check(id<MTLDevice> device, unsigned width, unsigned padding, unsigned count) {
    const unsigned height = 13, stride = width + padding;
    id<MTLBuffer> slots[3];
    for (unsigned i = 0; i < count; i++) {
        slots[i] = [device newBufferWithLength:height * stride * 4 options:MTLResourceStorageModeShared];
        assert(slots[i]);
        memset(slots[i].contents, 0xa5, slots[i].length);
    }
    void *source = NULL;
    void *ctx = aos_snapshot_create((__bridge void *)slots[0], (__bridge void *)slots[1],
        count == 3 ? (__bridge void *)slots[2] : NULL, width, height, stride * 4, &source);
    assert(ctx && source);
    uint32_t *pixels = source;
    unsigned latest = 0;
    for (unsigned frame = 0; frame < 96; frame++) {
        const unsigned slot = frame % 9 == 0 ? latest : (latest + 1) % count;
        const unsigned phase = frame % 8;
        if (phase == 0 || phase == 1 || phase == 2) {
            for (unsigned i = 0; i < width * height; i++)
                pixels[i] = 0xff000000 | ((i * 2654435761u + frame * 37u) & 0xffffff);
        } else if (phase == 3) {
            for (unsigned i = 0; i < width * height; i++) pixels[i] ^= 0x007f8000;
        }
        // 每隔一輪交錯排列兩個取樣相同的顏色，再交換位置。所有像素都必須更新。
        if ((phase == 2 || phase == 3) && (frame / 8) % 2) {
            for (unsigned i = 0; i < width * height; i++)
                pixels[i] = (i + phase) % 2 ? 0xff000003u : 0xff000100u;
        }
        if (phase == 5) {
            // 使用正式 CPU 同步路徑後再交回 GPU，輪流測試整列和兩端像素更新。
            aos_snapshot_invalidate(ctx);
            const bool sparse = (frame / 8) % 2;
            for (unsigned y = 0; y < height; y++) {
                if (sparse) {
                    pixels[y * width] ^= 0x33;
                    pixels[y * width + (width < 256 ? width - 1 : 255)] ^= 0x77;
                } else {
                    for (unsigned x = 0; x < width; x++) pixels[y * width + x] ^= 0x33;
                }
            }
            size_t written = aos_sync_frame_pixels(slots[latest].contents, stride * 4,
                (const uint8_t *)pixels, width * 4, height, true);
            if (sparse) assert(written <= height * 128);
            else assert(written == height * width * 4);
        } else if (phase == 6) {
            pixels[height * width - 1] ^= 1;
        }
        bool changed = phase <= 3 || phase == 6;
        // 包含像素未變的 FIFO 畫格，下一張仍須逐段確認同步狀態。
        bool publish = frame == 0 || phase == 1 || phase == 4;
        int result;
        if (frame % 3 == 1) {
            struct Pending pending = {.done = dispatch_semaphore_create(0), .result = -1};
            assert(aos_snapshot_submit(ctx, latest, slot, publish, completed, &pending));
            assert(!dispatch_semaphore_wait(pending.done, dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC)));
            result = pending.result;
        } else {
            result = aos_snapshot_copy(ctx, latest, slot, publish);
        }
        assert(result == (int)(publish || changed));
        uint32_t *dst = slots[slot].contents;
        for (unsigned y = 0; y < height; y++) {
            assert(!memcmp(dst + y * stride, pixels + y * width, width * 4));
            for (unsigned x = width; x < stride; x++) assert(dst[y * stride + x] == 0xa5a5a5a5);
        }
        if (result) latest = slot;
    }
    // 連續原位更新包含混合值 0x00、0x33，四位取樣雖然相同仍須更新。
    // 最後讓 FIFO 使取樣失效，檢查原位重讀和跨槽恢復兩種路徑。
    const uint32_t colors[] = { 1, 2, 3, 0, 17, 0, 17, 17 };
    for (unsigned i = 0; i < sizeof colors / sizeof *colors; ++i) {
        for (unsigned j = 0; j < width * height; ++j) pixels[j] = colors[i];
        const bool fifo = i == 0 || i == 6;
        assert(aos_snapshot_copy(ctx, latest, latest, fifo) == (i != 7));
        uint32_t *dst = slots[latest].contents;
        for (unsigned y = 0; y < height; ++y) {
            assert(!memcmp(dst + y * stride, pixels + y * width, width * 4));
            for (unsigned x = width; x < stride; ++x) assert(dst[y * stride + x] == 0xa5a5a5a5);
        }
    }
    assert(aos_snapshot_copy(ctx, latest, (latest + 1) % count, false) == 0);
    // 讓每個區段輪流成為唯一的變動來源，涵蓋 CPU 向量讀回的邊界及尾端。
    // 兩次原位重讀都應判定重複，即使取樣位元恰好包含 0x08。
    for (unsigned y = 0; y < height; y++) {
        for (unsigned x = 0; x < width; x += 128) {
            pixels[y * width + x] ^= 8;
            assert(aos_snapshot_copy(ctx, latest, latest, false) == 1);
            assert(aos_snapshot_copy(ctx, latest, latest, false) == 0);
            assert(aos_snapshot_copy(ctx, latest, latest, false) == 0);
            assert(((uint32_t *)slots[latest].contents)[y * stride + x] == pixels[y * width + x]);
        }
    }
    // Venus 以頁面對齊的共享緩衝區傳入非零偏移。來源和目標列距可各自有填充。
    const size_t page = getpagesize(), offset = 256;
    const size_t length = (offset + (width + 7) * height * 4 + page - 1) / page * page;
    void *mapped = mmap(NULL, length, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
    assert(mapped != MAP_FAILED);
    uint32_t *shared = (uint32_t *)((uint8_t *)mapped + offset);
    for (unsigned frame = 0; frame < 12; ++frame) {
        unsigned slot = (latest + 1) % count, pitch = width + (frame >= 6 ? 7 : 0);
        bool fifo = frame % 3 == 0;
        if (fifo) {
            memset(mapped, 0x3c, length);
            for (unsigned y = 0; y < height; ++y)
                for (unsigned x = 0; x < width; ++x) shared[y*pitch+x] = 0xff000000u | (frame << 20) | (y*width+x);
        } else if (frame % 3 == 2) {
            shared[(height-1)*pitch+width-1] ^= 7;
        }
        int result = aos_snapshot_copy_shared(ctx, latest, slot, fifo, mapped, length, offset, pitch * 4, NULL);
        assert(result == (frame % 3 != 1));
        uint32_t *dst = slots[slot].contents;
        for (unsigned y = 0; y < height; ++y) {
            assert(!memcmp(dst + y*stride, shared + y*pitch, width * 4));
            for (unsigned x = width; x < stride; ++x) assert(dst[y*stride+x] == 0xa5a5a5a5);
        }
        if (result) latest = slot;
    }
    assert(munmap(mapped, length) == 0);
    aos_snapshot_destroy(ctx);
}

int main(void) {
    @autoreleasepool {
        id<MTLDevice> device = MTLCreateSystemDefaultDevice();
        assert(device);
        check_idle_frames(device);
        for (unsigned count = 2; count <= 3; count++) {
            for (unsigned padding = 0; padding <= 9; padding += 9) {
                // 單一完整區段、奇數區段數及帶填充的窄列。
                check(device, 128, padding, count);
                for (unsigned w = 255; w <= 257; w++) check(device, w, padding, count);
                check(device, 1366, padding, count);
                check(device, 3840, padding, count);
            }
        }
        puts("原生 Metal 雙槽與三槽輪替、同步與非同步 FIFO、取樣碰撞、CPU 接手、列尾填充、Venus 共享來源及單區段重讀通過");
    }
}
OBJC
cat >"$work/frame-driver.c" <<'C'
#include "iPadUserland.c"
#include <assert.h>
void boot_splash_destroy(struct BootSplash *splash) { assert(!splash); }

// 從單一畫格開始，在呈現器仍持有前一張時強制重疊讀寫，輪流回收不同的槽。
void check_display_queue(void *pixels, void *buffer, void *view, unsigned width, unsigned height, size_t pitch) {
    AOSMetalFrames *frames = aos_metal_frames_create_display(pixels, buffer, view, width, height, pitch);
    assert(frames && frames->surface && frames->use_gpu);
    uint32_t *source = frames->surface;
    size_t bytes = (size_t)width * height * 4;
    void *output = malloc(bytes);
    assert(output);
    for (size_t i = 0; i < bytes / 4; i++) source[i] = 0xff000000u | (i & 0xffffff);
    for (unsigned n = 0; n <= 8; n++) {
        uint64_t seq = 0;
        int held = n ? aos_metal_frame_acquire(frames, 0, &seq) : -1;
        if (n) assert(held >= 0 && seq == n && aos_metal_frame_texture(frames, held));
        source[n] ^= 0x10000u;
        struct FrameTransfer tx = {.frames=frames, .source=(const uint8_t *)source};
        assert(reserve_frame(frames, &tx) && tx.gpu && tx.slot == n % 2);
        // 第一張只有寫入槽，之後才會出現尚不可回收的備用槽。
        assert(aos_metal_frames_trim(frames) == (n == 0));
        assert(frames->slots[tx.slot] && frames->writing == (int)tx.slot);
        if (n % 2) {
            assert(begin_snapshot(tx, 0));
            assert(dispatch_group_wait(frames->pending_snapshots, dispatch_time(DISPATCH_TIME_NOW, 5*NSEC_PER_SEC)) == 0);
        } else {
            int changed = aos_snapshot_copy(frames->snapshot, tx.latest, tx.slot, tx.first);
            assert(changed == 1);
            finish_frame(&tx, changed, 0);
        }
        AOSFrameStats full = aos_metal_frame_stats(frames);
        assert(full.framebuffer_active_bytes == pitch * height * (n ? 2 : 1));
        assert(full.published == n+1 && full.framebuffer_expansions == n);
        if (n) {
            assert(!aos_metal_frames_trim(frames));
            aos_metal_frame_release(frames, held);
        }
        assert(aos_metal_frames_trim(frames));
        AOSFrameStats single = aos_metal_frame_stats(frames);
        assert(single.framebuffer_active_bytes == pitch*height && single.framebuffer_trims == n);
        assert(aos_metal_copy_pixels(frames, output, bytes) && !memcmp(output, source, bytes));
        assert(aos_metal_copy_rgb(frames, output, (size_t)width * height * 3));
        const uint8_t *rgb = output;
        for (size_t i = 0; i < (size_t)width * height; ++i) {
            assert(rgb[3*i] == (uint8_t)(source[i] >> 16));
            assert(rgb[3*i+1] == (uint8_t)(source[i] >> 8));
            assert(rgb[3*i+2] == (uint8_t)source[i]);
        }
    }
    aos_metal_frames_destroy(frames);
    free(output);
}
C
frameworks="$(xcode-select -p)/Library/Frameworks"
xcrun clang -INative -O2 -F"$frameworks" -I"$frameworks/Python3.framework/Headers" \
    -c "$work/frame-driver.c" -o "$work/frame-driver.o"
xcrun clang -INative -O2 -fobjc-arc -F"$frameworks" -I"$frameworks/Python3.framework/Headers" \
    -framework Foundation -framework Metal -lz -framework Python3 -Wl,-rpath,"$frameworks" -Wl,-dead_strip \
    Native/iPadGraphics.m Scripts/metal-frame-idle-smoke.m "$work/frame-driver.o" "$work/main.m" -o "$work/check"
"$work/check"
