// 用實際 Metal 緩衝區核對回收前後的每一個像素與配置量。由 desktop-snapshot-native-smoke.sh 執行。
#import <Metal/Metal.h>
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

void *aos_snapshot_create(void *, void *, void *, unsigned, unsigned, size_t, void **);
void aos_snapshot_destroy(void *);
void aos_snapshot_bind_views(void *, void *, void *);
void *aos_snapshot_view(void *, unsigned);
void aos_snapshot_trim(void *, unsigned);
void *aos_snapshot_restore(void *, unsigned);
int aos_snapshot_copy(void *, unsigned, unsigned, bool);
void check_display_queue(void *, void *, void *, unsigned, unsigned, size_t);

static void check_size(id<MTLDevice> device, unsigned width, unsigned height) {
    const size_t alignment = [device minimumLinearTextureAlignmentForPixelFormat:MTLPixelFormatBGRA8Unorm];
    const size_t pitch = (width * 4 + alignment - 1) / alignment * alignment;
    const size_t bytes = pitch * height, visible = (size_t)width * height * 4;
    void *ctx = NULL, *pixels = NULL;
    @autoreleasepool {
        id<MTLBuffer> buffers[2];
        id<MTLTexture> views[2];
        MTLTextureDescriptor *desc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
            width:width height:height mipmapped:NO];
        desc.storageMode = MTLStorageModeShared;
        desc.usage = MTLTextureUsageShaderRead;
        for (unsigned i = 0; i < 2; i++) {
            buffers[i] = [device newBufferWithLength:bytes options:MTLResourceStorageModeShared];
            views[i] = [buffers[i] newTextureWithDescriptor:desc offset:0 bytesPerRow:pitch];
            assert(views[i]);
        }
        check_display_queue(buffers[0].contents, (__bridge void *)buffers[0], (__bridge void *)views[0],
                            width, height, pitch);
        ctx = aos_snapshot_create((__bridge void *)buffers[0], (__bridge void *)buffers[1], NULL,
                                  width, height, pitch, &pixels);
        assert(ctx && pixels);
        aos_snapshot_bind_views(ctx, (__bridge void *)views[0], (__bridge void *)views[1]);
    }
    uint32_t *source = pixels, *readback = malloc(visible);
    assert(readback);
    for (size_t i = 0; i < visible / 4; ++i) source[i] = 0xff000000u | ((i * 2654435761u) & 0xffffffu);
    assert(aos_snapshot_copy(ctx, 0, 0, true) == 1);
    assert(aos_snapshot_copy(ctx, 0, 1, false) == 0);
    size_t minimum = SIZE_MAX;
    uint64_t longest = 0;
    for (unsigned i = 0; i < 8; i++) {
        unsigned latest = i % 2, spare = 1 - latest;
        size_t before = device.currentAllocatedSize;
        aos_snapshot_trim(ctx, spare);
        assert(!aos_snapshot_view(ctx, spare) && aos_snapshot_view(ctx, latest));
        size_t after = device.currentAllocatedSize;
        assert(before >= after && before - after >= bytes);
        if (before - after < minimum) minimum = before - after;
        // 仍能原位更新。這會重建保留槽的同步遮罩，另一槽的有效位必須保持清除。
        source[0] ^= 0x400;
        assert(aos_snapshot_copy(ctx, latest, latest, false) == 1);
        assert(aos_snapshot_copy(ctx, latest, latest, false) == 0);
        uint64_t start = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
        void *target = aos_snapshot_restore(ctx, spare);
        uint64_t duration = clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - start;
        if (duration > longest) longest = duration;
        assert(target);
        memset(target, 0xcd, bytes);
        // 不改畫格時仍須補齊全部內容，但不能把補齊誤報成畫面變更。
        if (i % 2 == 0) assert(aos_snapshot_copy(ctx, latest, spare, false) == 0);
        source[visible / 4 - 1] ^= 0x80;
        assert(aos_snapshot_copy(ctx, latest, spare, false) == 1);
        @autoreleasepool {
            id<MTLTexture> view = (__bridge id)aos_snapshot_view(ctx, spare);
            assert(view && view.width == width && view.height == height);
            [view getBytes:readback bytesPerRow:width * 4 fromRegion:MTLRegionMake2D(0, 0, width, height) mipmapLevel:0];
            assert(!memcmp(source, readback, visible));
        }
    }
    printf("%u × %u　8 次重建後像素一致，最少回收 %zu 位元組，重建最長 %.3f ms\n",
           width, height, minimum, longest / 1e6);
    free(readback);
    aos_snapshot_destroy(ctx);
}

void check_idle_frames(id<MTLDevice> device) {
    check_size(device, 1366, 768);
    check_size(device, 1920, 1080);
    check_size(device, 3840, 2160);
}
