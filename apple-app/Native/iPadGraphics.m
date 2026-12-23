#define PY_SSIZE_T_CLEAN
#include "DesktopBridge.h"
#include "FrameSync.h"
#if TARGET_OS_OSX || (TARGET_OS_IOS && !TARGET_OS_SIMULATOR)
#if TARGET_OS_OSX
#include <Python3/Python.h>
#else
#include <Python/Python.h>
#endif
#import <Metal/Metal.h>
#include <mach/mach.h>
#include <simd/simd.h>
#include <dispatch/dispatch.h>
#include <errno.h>
#include <fcntl.h>
#include <time.h>
#include <unistd.h>
#include "../../linux/graphics/orb-raster.h"
#include "../../linux/media/protocol.h"

static id<MTLComputePipelineState> desktop_compute_pipeline(id<MTLDevice> device, NSString *name) {
    if (!device) return nil;
    static NSMapTable<id<MTLDevice>, NSMutableDictionary<NSString *, id<MTLComputePipelineState>> *> *devices;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        devices = [NSMapTable strongToStrongObjectsMapTable];
    });
    @synchronized (devices) {
        NSMutableDictionary<NSString *, id<MTLComputePipelineState>> *pipelines = [devices objectForKey:device];
        id<MTLComputePipelineState> pipeline = pipelines[name];
        if (pipeline) return pipeline;
        id<MTLFunction> function = [[device newDefaultLibrary] newFunctionWithName:name];
        if (!function) return nil;
        pipeline = [device newComputePipelineStateWithFunction:function error:NULL];
        if (!pipeline) return nil;
        if (!pipelines) {
            pipelines = [NSMutableDictionary dictionary];
            [devices setObject:pipelines forKey:device];
        }
        // Pipeline 不含畫面尺寸，可供同一裝置的 framebuffer 和後續桌面工作階段共用。
        pipelines[name] = pipeline;
        return pipeline;
    }
}

@interface AOSFrameSnapshot : NSObject {
@public
    // 快照測試也使用第三個目標，呈現器只使用兩個。
    id<MTLBuffer> slots[3];
    id<MTLTexture> views[AOS_METAL_FRAME_SLOTS];
}
@property(nonatomic, strong) id<MTLCommandQueue> queue;
@property(nonatomic, strong) id<MTLComputePipelineState> pipeline;
@property(nonatomic, strong) id<MTLBuffer> source, changes;
@property(nonatomic) NSUInteger width, height, stride, groups;
@property(nonatomic) MTLSize threads;
@end
@implementation AOSFrameSnapshot
@end

void *aos_snapshot_create(void *first, void *second, void *third, unsigned width,
                          unsigned height, size_t pitch, void **pixels) {
    @autoreleasepool {
        // 顯示佇列使用雙緩衝，底層同步遮罩也支援三個目標。
        id<MTLBuffer> buffer = (__bridge id)first;
        id<MTLDevice> device = buffer.device;
        AOSFrameSnapshot *snapshot = [AOSFrameSnapshot new];
        snapshot->slots[0] = buffer;
        snapshot->slots[1] = (__bridge id)second;
        snapshot->slots[2] = (__bridge id)third;
        snapshot.width = width;
        snapshot.height = height;
        snapshot.stride = pitch / sizeof(uint32_t);
        snapshot.queue = [device newCommandQueue];
        if (!snapshot.queue) return NULL;
        snapshot.pipeline = desktop_compute_pipeline(device, @"desktop_snapshot");
        NSUInteger lanes = snapshot.pipeline.threadExecutionWidth;
        if (!lanes) return NULL;
        // 每個 SIMD 群組處理一列，多列共用同一次執行緒群組派送。
        NSUInteger rows = MIN((NSUInteger)4, snapshot.pipeline.maxTotalThreadsPerThreadgroup / lanes);
        snapshot.threads = MTLSizeMake(lanes, rows, 1);
        snapshot.groups = (width + lanes * 4 - 1) / (lanes * 4);
        size_t size = ((size_t)width * height * sizeof(uint32_t) + 4095) & ~(size_t)4095;
        snapshot.source = [device newBufferWithLength:size options:MTLResourceStorageModeShared];
        // 每段各一位元組遮罩和取樣，連續分區存放。僅整個緩衝區為 blit 補齊至四位元組。
        NSUInteger blocks = snapshot.groups * height;
        NSUInteger bytes = (2 * blocks + 3) & ~(NSUInteger)3;
        snapshot.changes = [device newBufferWithLength:bytes options:MTLResourceStorageModeShared];
        if (!snapshot.source || !snapshot.changes) return NULL;
        *pixels = snapshot.source.contents;
        return (__bridge_retained void *)snapshot;
    }
}

// 呼叫端持有唯一的寫入保留，且上一個 GPU 命令已結束。
void aos_snapshot_invalidate(void *context) {
    if (!context) return;
    AOSFrameSnapshot *snapshot = (__bridge AOSFrameSnapshot *)context;
    NSUInteger count = snapshot.groups * snapshot.height;
    memset(snapshot.changes.contents, 0, count);
}

void aos_snapshot_bind_views(void *context, void *first, void *second) {
    AOSFrameSnapshot *snapshot = (__bridge AOSFrameSnapshot *)context;
    snapshot->views[0] = (__bridge id)first;
    snapshot->views[1] = (__bridge id)second;
}

void *aos_snapshot_view(void *context, unsigned slot) {
    AOSFrameSnapshot *snapshot = (__bridge AOSFrameSnapshot *)context;
    return (__bridge void *)snapshot->views[slot];
}

// 由佇列鎖保護。丟棄舊貼圖時一併清除同步遮罩，避免新緩衝區沿用舊像素的有效位元。
void aos_snapshot_trim(void *context, unsigned slot) {
    AOSFrameSnapshot *snapshot = (__bridge AOSFrameSnapshot *)context;
    aos_snapshot_invalidate(context);
    snapshot->views[slot] = nil;
    snapshot->slots[slot] = nil;
}

void *aos_snapshot_restore(void *context, unsigned slot) {
    @autoreleasepool {
        AOSFrameSnapshot *snapshot = (__bridge AOSFrameSnapshot *)context;
        const NSUInteger pitch = snapshot.stride * sizeof(uint32_t);
        id<MTLBuffer> buffer = [snapshot.queue.device newBufferWithLength:pitch * snapshot.height
                                                                options:MTLResourceStorageModeShared];
        if (!buffer) return NULL;
        MTLTextureDescriptor *format = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
            width:snapshot.width height:snapshot.height mipmapped:NO];
        format.storageMode = MTLStorageModeShared;
        format.usage = MTLTextureUsageShaderRead;
        id<MTLTexture> texture = [buffer newTextureWithDescriptor:format offset:0 bytesPerRow:pitch];
        if (!texture || !buffer.contents) return NULL;
        snapshot->slots[slot] = buffer;
        snapshot->views[slot] = texture;
        return buffer.contents;
    }
}

void *aos_snapshot_source(void *context) {
    AOSFrameSnapshot *snapshot = (__bridge AOSFrameSnapshot *)context;
    return (__bridge void *)snapshot.source;
}

void *aos_metal_framebuffer_target(PyObject *present, unsigned width, unsigned height, AOSMetalFrames **owner);
void aos_metal_framebuffer_written(AOSMetalFrames *frames, unsigned regions, uint64_t bytes);

void aos_snapshot_destroy(void *context) {
    if (context) CFRelease(context);
}

static id<MTLCommandBuffer> encode_snapshot(AOSFrameSnapshot *snapshot, unsigned latest, unsigned slot, bool first,
                                            id<MTLBuffer> source, size_t offset, size_t pitch) {
    id<MTLCommandBuffer> command = [snapshot.queue commandBuffer];
    // 首張與 FIFO 一定發布。兩端列距都等於可見寬度時，整張只需一次連續複製。
    if (first && snapshot.stride == snapshot.width && pitch == snapshot.width * sizeof(uint32_t)) {
        NSUInteger bytes = pitch * snapshot.height;
        if (offset > source.length || bytes > source.length - offset || bytes > snapshot->slots[slot].length)
            return nil;
        id<MTLBlitCommandEncoder> blit = [command blitCommandEncoder];
        if (!blit) return nil;
        command.label = @"AgenticOS full frame snapshot";
        [blit copyFromBuffer:source sourceOffset:offset toBuffer:snapshot->slots[slot] destinationOffset:0 size:bytes];
        // 兩半僅當前槽有效，同時清除變動和取樣有效位。對齊可能涵蓋已失效的取樣。
        NSUInteger blocks = snapshot.groups * snapshot.height;
        NSUInteger end = (blocks + 3) & ~(NSUInteger)3;
        [blit fillBuffer:snapshot.changes range:NSMakeRange(0, end) value:(uint8_t)(0x11u << slot)];
        [blit endEncoding];
        return command;
    }
    id<MTLComputeCommandEncoder> encoder = [command computeCommandEncoder];
    if (!encoder) return nil;
    command.label = @"AgenticOS fbdev snapshot";
    [encoder setComputePipelineState:snapshot.pipeline];
    [encoder setBuffer:source offset:offset atIndex:0];
    [encoder setBuffer:snapshot->slots[latest] offset:0 atIndex:1];
    [encoder setBuffer:snapshot->slots[slot] offset:0 atIndex:2];
    [encoder setBuffer:snapshot.changes offset:0 atIndex:3];
    const uint32_t layout[] = {(uint32_t)snapshot.width, (uint32_t)snapshot.stride,
                               (uint32_t)snapshot.groups, first ? 2u : (unsigned)(latest != slot),
                               (uint32_t)snapshot.height, (uint32_t)(pitch / sizeof(uint32_t)), 1u << slot};
    [encoder setBytes:layout length:sizeof layout atIndex:4];
    NSUInteger rows = snapshot.threads.height;
    [encoder dispatchThreadgroups:MTLSizeMake(snapshot.groups, (snapshot.height + rows - 1) / rows, 1)
            threadsPerThreadgroup:snapshot.threads];
    [encoder endEncoding];
    return command;
}

// 只讀取遮罩區。末端的對齊填充和取樣也可能含 0x08，不得納入判定。
static bool snapshot_changed(const uint8_t *states, NSUInteger count) {
    while (count >= 64) {
        simd_uchar16 words[4];
        memcpy(words, states, sizeof words);
        simd_uchar16 bits = (words[0] | words[1]) | (words[2] | words[3]);
        if (simd_any((bits & 8) != 0)) return true;
        states += 64;
        count -= 64;
    }
    while (count >= 8) {
        uint64_t bits;
        memcpy(&bits, states, sizeof bits);
        if (bits & UINT64_C(0x0808080808080808)) return true;
        states += 8;
        count -= 8;
    }
    while (count--) if (*states++ & 8) return true;
    return false;
}

static int snapshot_result(AOSFrameSnapshot *snapshot, id<MTLCommandBuffer> command, bool first) {
    if (command.status != MTLCommandBufferStatusCompleted) return -1;
    return first || snapshot_changed(snapshot.changes.contents, snapshot.groups * snapshot.height);
}

// Linux 可在翻頁呼叫返回後立刻覆寫 fbdev，須先完成這次 GPU 快照。
int aos_snapshot_copy(void *context, unsigned latest, unsigned slot, bool first) {
    @autoreleasepool {
        AOSFrameSnapshot *snapshot = (__bridge AOSFrameSnapshot *)context;
        id<MTLCommandBuffer> command = encode_snapshot(snapshot, latest, slot, first, snapshot.source, 0,
                                                        snapshot.width * sizeof(uint32_t));
        if (!command) return -1;
        [command commit];
        [command waitUntilCompleted];
        return snapshot_result(snapshot, command, first);
    }
}

static const char *const frame_buffer_capsule = "AgenticOS.VenusFrameBuffer";

static void release_frame_buffer(PyObject *capsule) {
    CFRelease(PyCapsule_GetPointer(capsule, frame_buffer_capsule));
}

// 每個 Venus 映射保留最近使用的一段 Metal 緩衝區，解除映射前由 Backing 釋放。
static id<MTLBuffer> import_frame_buffer(id<MTLDevice> device, void *pixels, size_t length, PyObject *cache) {
    PyObject *capsule = cache ? PyDict_GetItemString(cache, "buffer") : NULL;
    if (capsule) {
        id<MTLBuffer> buffer = (__bridge id)PyCapsule_GetPointer(capsule, frame_buffer_capsule);
        if (!buffer) return nil;
        if (buffer.device == device && buffer.contents == pixels && buffer.length == length) return buffer;
    }
    id<MTLBuffer> buffer = [device newBufferWithBytesNoCopy:pixels length:length
                                      options:MTLResourceStorageModeShared deallocator:nil];
    if (!buffer || !cache) return buffer;
    capsule = PyCapsule_New((__bridge void *)buffer, frame_buffer_capsule, release_frame_buffer);
    if (!capsule) return nil;
    CFRetain((__bridge CFTypeRef)buffer);
    int result = PyDict_SetItemString(cache, "buffer", capsule);
    Py_DECREF(capsule);
    return result == 0 ? buffer : nil;
}

int aos_snapshot_copy_shared(void *context, unsigned latest, unsigned slot, bool first,
                             void *pixels, size_t length, size_t offset, size_t pitch, PyObject *cache) {
    @autoreleasepool {
        AOSFrameSnapshot *snapshot = (__bridge AOSFrameSnapshot *)context;
        // 同一份由 Venus 匯出的宿主記憶體由 MoltenVK 寫入，再由 Metal 讀取。
        id<MTLDevice> device = snapshot.queue.device;
        if (length > device.maxBufferLength) return -1;
        id<MTLBuffer> source = import_frame_buffer(device, pixels, length, cache);
        if (!source) return -1;
        id<MTLCommandBuffer> command = encode_snapshot(snapshot, latest, slot, first, source, offset, pitch);
        if (!command) return -1;
        command.label = @"AgenticOS Venus fbdev snapshot";
        [command commit];
        [command waitUntilCompleted];
        return snapshot_result(snapshot, command, first);
    }
}

bool aos_snapshot_submit(void *context, unsigned latest, unsigned slot, bool first,
                         void (*complete)(void *, int), void *transfer) {
    @autoreleasepool {
        AOSFrameSnapshot *snapshot = (__bridge AOSFrameSnapshot *)context;
        id<MTLCommandBuffer> command = encode_snapshot(snapshot, latest, slot, first, snapshot.source, 0,
                                                        snapshot.width * sizeof(uint32_t));
        if (!command) return false;
        [command addCompletedHandler:^(id<MTLCommandBuffer> result) {
            complete(transfer, snapshot_result(snapshot, result, first));
        }];
        [command commit];
        return true;
    }
}

struct GraphicsConstants {
    struct FrameSpec frame;
    struct Region tile;
    struct OrbRaster raster;
    uint32_t inputWords, pass, outputWord, outputStride;
};
_Static_assert(sizeof(struct GraphicsConstants) == 160, "Metal graphics constants ABI");

@class AOSCompositionResult;

@interface AOSWallpaperMailbox : NSObject
@property(nonatomic, strong) id<MTLBuffer> pending;
@property(nonatomic) uint32_t generation, ticket, acceptedTicket;
@property(nonatomic) bool active;
@end
@implementation AOSWallpaperMailbox
@end

void *aos_wallpaper_mailbox_create(void) {
    return (__bridge_retained void *)[AOSWallpaperMailbox new];
}

void aos_wallpaper_mailbox_destroy(void *handle) {
    if (handle) CFRelease(handle);
}

uint32_t aos_wallpaper_begin(void *handle) {
    AOSWallpaperMailbox *box = (__bridge AOSWallpaperMailbox *)handle;
    @synchronized (box) {
        if (++box.generation == 0) ++box.generation;
        box.active = true;
        box.acceptedTicket = 0;
        box.pending = nil;
        return box.generation;
    }
}

uint32_t aos_wallpaper_offer(void *handle, uint32_t stream, void *buffer) {
    AOSWallpaperMailbox *box = (__bridge AOSWallpaperMailbox *)handle;
    @synchronized (box) {
        if (!box.active || stream != box.generation || box.pending || !buffer) return 0;
        if (++box.ticket == 0) ++box.ticket;
        box.acceptedTicket = 0;
        box.pending = (__bridge id<MTLBuffer>)buffer;
        return box.ticket;
    }
}

bool aos_wallpaper_accepted(void *handle, uint32_t stream, uint32_t ticket) {
    AOSWallpaperMailbox *box = (__bridge AOSWallpaperMailbox *)handle;
    @synchronized (box) {
        return ticket && box.active && stream == box.generation && ticket == box.acceptedTicket;
    }
}

void aos_wallpaper_end(void *handle, uint32_t stream) {
    AOSWallpaperMailbox *box = (__bridge AOSWallpaperMailbox *)handle;
    @synchronized (box) {
        if (stream == box.generation) {
            box.active = false;
            box.pending = nil;
        }
    }
}

@interface AOSGraphics : NSObject {
@public
    // 位元 i 表示第 i 道特效讀取尚未同步的輸出，派送前需等候寫入。
    uint64_t effectBarriers[(GFX_VIDEO_EFFECT_MAX + 63) / 64];
}
@property(nonatomic) uint64_t effectSyncs, effectSyncsSkipped;
@property(nonatomic, strong) id<MTLDevice> device;
@property(nonatomic, strong) id<MTLCommandQueue> queue;
@property(nonatomic, strong) id<MTLComputePipelineState> pipeline, glassPipeline, regionPipeline, pixelRegionPipeline;
@property(nonatomic, strong) id<MTLComputePipelineState> videoGlass, videoBlend, panelScale, nativeUI, nativeWallpaper;
@property(nonatomic, strong) id<MTLBuffer> wallpaperPixels, effectInputs, effectPixels;
@property(nonatomic, strong) AOSWallpaperMailbox *wallpaperMailbox;
@property(nonatomic) bool wallpaperBorrowed;
@property(nonatomic, copy) NSData *effectPlan;
@property(nonatomic) unsigned wallpaperWidth, wallpaperHeight, effectOutputs;
@property(nonatomic) bool effectsDirty;
@property(nonatomic) uint64_t wallpaperUploads, wallpaperUploadPixels, wallpaperEffects, wallpaperCompositions, panelCompositions, scaledPanels;
@property(nonatomic) uint64_t wallpaperGlass, nativeWallpapers;
@property(nonatomic) uint64_t rotatedNative, rotatedScaled;
@property(nonatomic) uint64_t uiPanels, uiPanelBytes;
@property(nonatomic) uint64_t wallpaperSharedFrames;
@property(nonatomic, strong) id<MTLRenderPipelineState> scenePipeline;
@property(nonatomic, strong) id<MTLDepthStencilState> depthState;
@property(nonatomic, strong) id<MTLTexture> sceneColor, sceneDepth;
@property(nonatomic, strong) id<MTLBuffer> sceneVertices;
@property(nonatomic) uint64_t directScenes, directSceneBytes;
@property(nonatomic) int log;
@property(nonatomic) uint64_t frames, animationFrames, ribbonCompositions, scenes, transferBuffers, transferBindings, temporaryBindings;
@property(nonatomic) uint64_t transferDiscards, transferDiscardBytes, transferRebinds;
@property(nonatomic) uint64_t nativeBackdrops, themeBackdrops, themeShadows, themeWallpapers, themeGlass;
@property(nonatomic) uint64_t batches, batchRegions, sharedBatches, batchDispatches, linearBatches, groupsSaved;
@property(nonatomic) uint64_t asynchronousFrames;
@property(nonatomic) bool allowAsync;
@property(nonatomic, strong) AOSCompositionResult *availableResult;
@property(nonatomic) NSUInteger ribbonGroupRows;
@property(nonatomic) double gpuSeconds;
@property(nonatomic) uint64_t cpuBlits, cpuBlitNS;
@property(nonatomic) struct OrbMask maskScratch;
@property(nonatomic, strong) id<MTLBuffer> ribbonPixels;
@property(nonatomic) struct FrameSpec ribbonFrame;
@property(nonatomic) bool ribbonReady;
@property(nonatomic) uint64_t ribbonFrames;
@property(nonatomic) uint64_t sceneDeadline, ribbonDeadline, maskDeadline;
@property(nonatomic) uint64_t sceneTrims, ribbonTrims, maskTrims;
@end

static uint64_t scratch_deadline(void) {
    return clock_gettime_nsec_np(CLOCK_UPTIME_RAW) + 2 * NSEC_PER_SEC;
}

@implementation AOSGraphics
- (void)trimScratchAt:(uint64_t)now {
    // 場景與光帶都在同步 GPU 命令完成後才交還客體。桌布及特效仍可能是下一幀的輸入。
    if (_sceneDeadline && now >= _sceneDeadline) {
        if (_sceneColor || _sceneDepth || _sceneVertices) ++_sceneTrims;
        _sceneColor = _sceneDepth = nil;
        _sceneVertices = nil;
        _sceneDeadline = 0;
    }
    if (_ribbonDeadline && now >= _ribbonDeadline) {
        if (_ribbonPixels) ++_ribbonTrims;
        _ribbonReady = false;
        _ribbonPixels = nil;
        _ribbonDeadline = 0;
    }
    if (_maskDeadline && now >= _maskDeadline) {
        if (_maskScratch.rows || _maskScratch.runs) ++_maskTrims;
        free(_maskScratch.rows);
        free(_maskScratch.runs);
        _maskScratch = (struct OrbMask){0};
        _maskDeadline = 0;
    }
}
- (void)beginFrame {
    // 到下一幀才使光帶失效，避免客體延遲讀取時取不到精細畫素。
    _ribbonReady = false;
    if (_sceneDeadline || _ribbonDeadline || _maskDeadline)
        [self trimScratchAt:clock_gettime_nsec_np(CLOCK_UPTIME_RAW)];
}
- (void)dealloc {
    free(_maskScratch.rows);
    free(_maskScratch.runs);
}
@end

@interface AOSCompositionResult : NSObject
@property(nonatomic, weak) AOSGraphics *graphics;
@property(nonatomic) int reader, writer;
@property(nonatomic) bool ribbon;
@end

@implementation AOSCompositionResult
- (void)dealloc {
    close(_reader);
    close(_writer);
}
@end

static const char composition_result_type[] = "AgenticOS.CompositionResult";

struct CompositionStatus {
    double gpuSeconds;
    uint32_t code;
};

static void release_composition_result(PyObject *capsule) {
    void *handle = PyCapsule_GetPointer(capsule, composition_result_type);
    if (handle) CFRelease(handle);
}

static PyObject *collect_composition(PyObject *capsule, PyObject *unused) {
    (void)unused;
    AOSCompositionResult *result = (__bridge AOSCompositionResult *)PyCapsule_GetPointer(capsule, composition_result_type);
    if (!result) return NULL;
    struct CompositionStatus status;
    ssize_t count;
    do { count = read(result.reader, &status, sizeof status); } while (count < 0 && errno == EINTR);
    if (count < 0 && errno == EAGAIN) Py_RETURN_NONE;
    if (count != sizeof status) return PyLong_FromUnsignedLong(GFX_ERROR);
    AOSGraphics *graphics = result.graphics;
    if (!graphics.availableResult) graphics.availableResult = result;
    if (status.code == GFX_OK) {
        graphics.frames++;
        graphics.animationFrames++;
        graphics.ribbonCompositions += result.ribbon;
        graphics.gpuSeconds += status.gpuSeconds;
    }
    return PyLong_FromUnsignedLong(status.code);
}

static PyMethodDef collect_method = {"collect_composition", collect_composition, METH_NOARGS, NULL};

static PyObject *submit_composition(AOSGraphics *graphics, id<MTLCommandBuffer> command, bool ribbon) {
    AOSCompositionResult *result = graphics.availableResult;
    graphics.availableResult = nil;
    if (!result) {
        int ends[2];
        if (pipe(ends) != 0) return NULL;
        result = [AOSCompositionResult new];
        if (!result) {
            close(ends[0]);
            close(ends[1]);
            return NULL;
        }
        result.reader = ends[0];
        result.writer = ends[1];
        if (fcntl(result.reader, F_SETFL, O_NONBLOCK) < 0) return NULL;
    }
    result.graphics = graphics;
    result.ribbon = ribbon;
    void *handle = (__bridge_retained void *)result;
    PyObject *capsule = PyCapsule_New(handle, composition_result_type, release_composition_result);
    if (!capsule) {
        CFRelease(handle);
        return NULL;
    }
    PyObject *collect = PyCFunction_NewEx(&collect_method, capsule, NULL);
    Py_DECREF(capsule);
    if (!collect) return NULL;
    PyObject *pending = Py_BuildValue("(iN)", result.reader, collect);
    if (!pending) return NULL;
    // Metal 的回呼只送出完成狀態。統計及 Linux 回覆由原來的客體執行緒處理。
    [command addCompletedHandler:^(id<MTLCommandBuffer> done) {
        struct CompositionStatus status = {.code = GFX_ERROR};
        if (done.status == MTLCommandBufferStatusCompleted) {
            status.gpuSeconds = done.GPUEndTime - done.GPUStartTime;
            status.code = GFX_OK;
        }
        while (write(result.writer, &status, sizeof status) < 0 && errno == EINTR) {}
    }];
    [command commit];
    graphics.asynchronousFrames++;
    return pending;
}

static bool channel_valid(uint32_t field) {
    return (field & 15) <= 8 && (field >> 4) < 32 && (field >> 4) + (field & 15) <= 32;
}

static bool finish(AOSGraphics *graphics, id<MTLCommandBuffer> command) {
    [command commit];
    [command waitUntilCompleted];
    if (command.status != MTLCommandBufferStatusCompleted) return false;
    graphics.frames++;
    graphics.gpuSeconds += command.GPUEndTime - command.GPUStartTime;
    return true;
}

static bool render_scene(AOSGraphics *graphics, const struct GraphicsRequest *request,
                         id<MTLBuffer> storage, size_t size) {
    uint32_t width = request->frame.dw, height = request->frame.dh, count = request->count;
    size_t input = count * sizeof(struct Vertex), stride = width * sizeof(uint32_t);
    if (!graphics_extent(width, height) || !count || count > GFX_MAX_VERTICES || count % 3 ||
        input + stride * height > size || size > storage.length) return false;
    if (!graphics.scenePipeline) {
        id<MTLLibrary> library = [graphics.device newDefaultLibrary];
        MTLRenderPipelineDescriptor *pipeline = [MTLRenderPipelineDescriptor new];
        pipeline.vertexFunction = [library newFunctionWithName:@"agenticos_scene_vertex"];
        pipeline.fragmentFunction = [library newFunctionWithName:@"agenticos_scene_fragment"];
        pipeline.colorAttachments[0].pixelFormat = MTLPixelFormatRGBA8Unorm;
        pipeline.depthAttachmentPixelFormat = MTLPixelFormatDepth32Float;
        graphics.scenePipeline = [graphics.device newRenderPipelineStateWithDescriptor:pipeline error:NULL];
        MTLDepthStencilDescriptor *depth = [MTLDepthStencilDescriptor new];
        depth.depthCompareFunction = MTLCompareFunctionLess;
        depth.depthWriteEnabled = YES;
        graphics.depthState = [graphics.device newDepthStencilStateWithDescriptor:depth];
    }
    if (!graphics.scenePipeline || !graphics.depthState) return false;
    graphics.sceneDeadline = scratch_deadline();
    // 讓 GPU 直接寫入頂點資料之後的輸出區。紋理視圖只在本次提交存活，
    // 不跨幀持有客體映射。頂點另行傳給編碼器，避免同一資源同時讀寫。
    id<MTLTexture> color = nil;
    bool inlineVertices = input <= 4096;
    if (storage.storageMode == MTLStorageModeShared &&
        [graphics.device supportsFamily:MTLGPUFamilyApple1]) {
        NSUInteger align = [graphics.device minimumLinearTextureAlignmentForPixelFormat:MTLPixelFormatRGBA8Unorm];
        if (align && input % align == 0 && stride % align == 0) {
            MTLTextureDescriptor *view = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
                                                                                           width:width height:height mipmapped:NO];
            view.storageMode = MTLStorageModeShared;
            view.usage = MTLTextureUsageRenderTarget;
            color = [storage newTextureWithDescriptor:view offset:input bytesPerRow:stride];
        }
    }
    // 超過內嵌資料上限時才配置頂點暫存。同步提交完成後即可安全沿用。
    if (color && !inlineVertices) {
        if (!graphics.sceneVertices)
            graphics.sceneVertices = [graphics.device newBufferWithLength:GFX_MAX_VERTICES * sizeof(struct Vertex)
                                                                  options:MTLResourceStorageModeShared];
        if (graphics.sceneVertices) memcpy(graphics.sceneVertices.contents, storage.contents, input);
        else color = nil;
    }
    bool direct = color != nil;
    if (direct || graphics.sceneColor.width != width || graphics.sceneColor.height != height)
        graphics.sceneColor = nil;
    if (!direct) {
        if (!graphics.sceneColor) {
            MTLTextureDescriptor *descriptor = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
                                                                                                 width:width height:height mipmapped:NO];
            descriptor.storageMode = MTLStorageModePrivate;
            descriptor.usage = MTLTextureUsageRenderTarget;
            graphics.sceneColor = [graphics.device newTextureWithDescriptor:descriptor];
        }
        color = graphics.sceneColor;
        if (!color) return false;
    }
    if (graphics.sceneDepth.width != width || graphics.sceneDepth.height != height) {
        graphics.sceneDepth = nil;
        MTLTextureDescriptor *descriptor = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatDepth32Float
                                                                                             width:width height:height mipmapped:NO];
        descriptor.usage = MTLTextureUsageRenderTarget;
        if ([graphics.device supportsFamily:MTLGPUFamilyApple1]) {
            descriptor.storageMode = MTLStorageModeMemoryless;
            graphics.sceneDepth = [graphics.device newTextureWithDescriptor:descriptor];
        }
        if (!graphics.sceneDepth) {
            descriptor.storageMode = MTLStorageModePrivate;
            graphics.sceneDepth = [graphics.device newTextureWithDescriptor:descriptor];
        }
        if (!graphics.sceneDepth) return false;
    }
    id<MTLTexture> depth = graphics.sceneDepth;
    if (!direct) [color setPurgeableState:MTLPurgeableStateNonVolatile];
    if (depth.storageMode == MTLStorageModePrivate) [depth setPurgeableState:MTLPurgeableStateNonVolatile];
    MTLRenderPassDescriptor *pass = [MTLRenderPassDescriptor renderPassDescriptor];
    pass.colorAttachments[0].texture = color;
    pass.colorAttachments[0].loadAction = MTLLoadActionClear;
    pass.colorAttachments[0].storeAction = MTLStoreActionStore;
    pass.colorAttachments[0].clearColor = MTLClearColorMake(0.06, 0.08, 0.12, 1);
    pass.depthAttachment.texture = depth;
    pass.depthAttachment.loadAction = MTLLoadActionClear;
    pass.depthAttachment.storeAction = MTLStoreActionDontCare;
    pass.depthAttachment.clearDepth = 1;
    id<MTLCommandBuffer> command = [graphics.queue commandBuffer];
    id<MTLRenderCommandEncoder> encoder = [command renderCommandEncoderWithDescriptor:pass];
    if (!encoder) { graphics.sceneColor = graphics.sceneDepth = nil; return false; }
    [encoder setRenderPipelineState:graphics.scenePipeline];
    [encoder setDepthStencilState:graphics.depthState];
    if (direct && inlineVertices) [encoder setVertexBytes:storage.contents length:input atIndex:0];
    else [encoder setVertexBuffer:(direct ? graphics.sceneVertices : storage) offset:0 atIndex:0];
    [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:count];
    [encoder endEncoding];
    if (!direct) {
        id<MTLBlitCommandEncoder> copy = [command blitCommandEncoder];
        if (!copy) { graphics.sceneColor = graphics.sceneDepth = nil; return false; }
        [copy copyFromTexture:color sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0)
                    sourceSize:MTLSizeMake(width, height, 1) toBuffer:storage destinationOffset:input
        destinationBytesPerRow:stride destinationBytesPerImage:stride * height];
        [copy endEncoding];
    }
    bool completed = finish(graphics, command);
    // 回讀後允許系統回收附件內容，下次送件時會重新清除。
    if (!direct) [color setPurgeableState:MTLPurgeableStateVolatile];
    if (depth.storageMode == MTLStorageModePrivate) [depth setPurgeableState:MTLPurgeableStateVolatile];
    if (!completed) return false;
    if (direct) {
        graphics.directScenes++;
        graphics.directSceneBytes += stride * height;
    }
    graphics.scenes++;
    return true;
}

static bool valid_frame(const struct FrameSpec *f) {
    return graphics_extent(f->sw, f->sh) && graphics_extent(f->dw, f->dh) &&
           graphics_layer_range(f) && f->bar_height < f->sh && f->rotation < 360 && !(f->rotation % 90) &&
           graphics_warmth(f->layer_rgba) <= 100 && graphics_color_filter(f->layer_rgba) < COLOR_FILTER_COUNT &&
           channel_valid(f->format.red) && channel_valid(f->format.green) &&
           channel_valid(f->format.blue) && channel_valid(f->format.alpha);
}

static MTLSize compositionGroup(AOSGraphics *graphics, const struct FrameSpec *frame) {
    if (!frame->orb.span || !(frame->orb.level & ORB_RIBBON)) return MTLSizeMake(8, 8, 1);
    // 同欄像素重用相位與顏色。九十度旋轉時，沿實體橫向延伸才是同一個邏輯欄。
    NSUInteger rows = graphics.ribbonGroupRows;
    return frame->rotation == 90 || frame->rotation == 270 ? MTLSizeMake(rows, 8, 1) : MTLSizeMake(8, rows, 1);
}

struct DesktopRegion {
    struct GraphicsConstants args;
    uint32_t first, columns, inputWord, count;
};
_Static_assert(sizeof(struct DesktopRegion) == 176, "Metal region constants ABI");

static uint32_t render_regions(AOSGraphics *graphics, const struct GraphicsRequest *request,
                               id<MTLBuffer> storage, size_t size, id<MTLBuffer> panel,
                               uint64_t *written) {
    [graphics beginFrame];
    const struct FrameSpec *frame = &request->frame;
    unsigned count = request->count;
    bool direct = request->op == GFX_UI_PANEL_BATCH;
    bool shared = request->op == GFX_UI_BATCH_SHARED;
    if (!storage || size > storage.length || count < 2 || count > GFX_DAMAGE_MAX_REGIONS ||
        size < count * sizeof(struct Region) || !valid_frame(frame) || frame->layer_pixels ||
        graphics_output_pixel_bytes(frame->layer_rgba) != sizeof(uint32_t)) return GFX_RETRY_TILES;

    struct Region areas[GFX_DAMAGE_MAX_REGIONS];
    memcpy(areas, storage.contents, count * sizeof(*areas));
    struct BatchLayout layout;
    size_t limit = MIN(size, GFX_LARGE_BATCH_MAX_BYTES);
    if (direct) {
        if (!panel || panel == storage || panel.device != graphics.device || !written ||
            panel.length < (size_t)frame->dw * frame->dh * sizeof(uint32_t) ||
            !graphics_panel_batch_layout(frame, areas, count, limit, &layout)) return GFX_RETRY_TILES;
        shared = layout.source_copies != (1u << count) - 1;
    } else {
        bool fits = shared ? graphics_batch_shared_layout(frame, areas, count, limit, &layout)
                           : graphics_batch_layout(frame, areas, count, limit, &layout);
        if (!fits) return GFX_RETRY_TILES;
    }

    id<MTLCommandBuffer> command = [graphics.queue commandBuffer];
    id<MTLComputeCommandEncoder> encoder = [command computeCommandEncoder];
    if (!encoder) return GFX_RETRY_TILES;
    command.label = @"AgenticOS desktop regions";
    // 光帶需要群組共享記憶體，主題特效也沿用各自原有的繪圖流程。
    bool packed = !frame->orb.span && !(frame->layer_rgba & GFX_THEME_EFFECT_MASK)
                  && graphics.regionPipeline.maxTotalThreadsPerThreadgroup >= 64;
    struct DesktopRegion regions[GFX_DAMAGE_MAX_REGIONS];
    // 窄條更新以 8×8 群組繪製時常有一半以上的執行緒閒置，這類批次提早改用線性派送。
    uint32_t groups = 0, pixels = 0;
    for (unsigned i = 0; i < count; ++i) {
        groups += ((areas[i].w + 7) / 8) * ((areas[i].h + 7) / 8);
        pixels += areas[i].w * areas[i].h;
    }
    uint32_t linearGroups = (pixels + 63) / 64;
    bool linear = packed && ((pixels >= 8192 && linearGroups * 4 <= groups * 3) ||
                   (pixels >= 1024 && linearGroups * 2 <= groups)) &&
                  graphics.pixelRegionPipeline.maxTotalThreadsPerThreadgroup >= 64;
    uint32_t first = 0;
    [encoder setComputePipelineState:linear ? graphics.pixelRegionPipeline :
                                     packed ? graphics.regionPipeline : graphics.pipeline];
    [encoder setBuffer:storage offset:0 atIndex:0];
    [encoder setBuffer:direct ? panel : storage offset:0 atIndex:2];
    if (!packed) {
        [encoder setBuffer:storage offset:0 atIndex:3];
        [encoder setBuffer:storage offset:0 atIndex:4];
    }
    for (unsigned i = 0; i < count; i++) {
        const struct Region area = areas[i];
        const struct BatchTile *tile = &layout.tiles[i];
        struct GraphicsConstants args = {.frame = *frame, .tile = tile->source,
            .outputStride = direct ? frame->dw : 0,
            .outputWord = direct ? area.y * frame->dw + area.x :
                          (uint32_t)((layout.input_bytes + tile->output_offset) / sizeof(uint32_t))};
        args.frame.x = area.x;
        args.frame.y = area.y;
        args.frame.w = area.w;
        args.frame.h = area.h;
        // 各區塊保有自己的輸出範圍。重疊的來源可由 Linux ABI 共用。
        if (packed) {
            uint32_t columns = (area.w + 7) / 8;
            regions[i] = (struct DesktopRegion){args, first, columns,
                (uint32_t)(tile->input_offset / sizeof(uint32_t)), count};
            first += linear ? area.w * area.h : columns * ((area.h + 7) / 8);
            continue;
        }
        [encoder setBufferOffset:tile->input_offset atIndex:0];
        [encoder setBytes:&args length:sizeof args atIndex:1];
        [encoder dispatchThreads:MTLSizeMake(area.w, area.h, 1) threadsPerThreadgroup:compositionGroup(graphics, frame)];
    }
    if (packed) {
        [encoder setBytes:regions length:sizeof(*regions) * count atIndex:1];
        if (linear)
            [encoder dispatchThreads:MTLSizeMake(pixels, 1, 1) threadsPerThreadgroup:MTLSizeMake(64, 1, 1)];
        else
            [encoder dispatchThreadgroups:MTLSizeMake(groups, 1, 1) threadsPerThreadgroup:MTLSizeMake(8, 8, 1)];
    }
    [encoder endEncoding];
    if (!finish(graphics, command)) return GFX_RETRY_TILES;
    if (direct) {
        *written = (uint64_t)pixels * sizeof(uint32_t);
        graphics.uiPanels += count;
        graphics.uiPanelBytes += *written;
    }
    graphics.batches++;
    graphics.batchRegions += count;
    graphics.batchDispatches += packed ? 1 : count;
    graphics.sharedBatches += shared;
    if (linear) {
        graphics.linearBatches++;
        graphics.groupsSaved += groups - linearGroups;
    }
    if (frame->orb.span) {
        graphics.animationFrames++;
        if (frame->orb.level & ORB_RIBBON) graphics.ribbonCompositions++;
    }
    return GFX_OK;
}

static uint32_t render_batch(AOSGraphics *graphics, const struct GraphicsRequest *request,
                             id<MTLBuffer> storage, size_t size) {
    return render_regions(graphics, request, storage, size, nil, NULL);
}

static inline simd_uint3 backdrop_channels(uint32_t rgb) {
    return (simd_uint3){rgb >> 16, rgb >> 8, rgb} & 255u;
}

static inline simd_uint3 backdrop_column(const uint32_t *p, unsigned stride) {
    return backdrop_channels(p[0]) + backdrop_channels(p[stride]) + backdrop_channels(p[2 * stride]);
}

// 每列保留前兩欄的垂直加總，相鄰輸出共用六個色彩樣本。
static void backdrop_filter(const uint32_t *restrict source, uint32_t *restrict output,
                            unsigned width, unsigned height, uint32_t tint, unsigned opacity) {
    unsigned stride = width + 2;
    simd_uint3 bias = backdrop_channels(tint) * opacity + 127u;
    for (unsigned y = 0; y < height; ++y, source += stride) {
        simd_uint3 first = backdrop_column(source, stride);
        simd_uint3 second = backdrop_column(source + 1, stride);
        for (unsigned x = 0; x < width; ++x) {
            simd_uint3 third = backdrop_column(source + x + 2, stride);
            simd_uint3 rgb = ((first + second + third) / 9u * (255u - opacity) + bias) / 255u;
            *output++ = (rgb.r << 16) | (rgb.g << 8) | rgb.b;
            first = second;
            second = third;
        }
    }
}

static bool supports_wallpaper(AOSGraphics *graphics) {
    return graphics.videoGlass && graphics.videoBlend;
}

static void release_wallpaper(AOSGraphics *graphics) {
    graphics.wallpaperPixels = nil;
    graphics.wallpaperBorrowed = false;
    graphics.wallpaperWidth = graphics.wallpaperHeight = 0;
    graphics.effectInputs = graphics.effectPixels = nil;
    graphics.effectPlan = nil;
    graphics.effectOutputs = 0;
    graphics.effectsDirty = false;
}

static bool upload_wallpaper(AOSGraphics *graphics,const struct GraphicsRequest *request,
                             id<MTLBuffer> storage,size_t size) {
    const struct FrameSpec *f = &request->frame;
    if (!supports_wallpaper(graphics) || request->count || !f->sw || !f->sh ||
        f->sw > MEDIA_WIDTH || f->sh > MEDIA_HEIGHT) return false;
    unsigned count = f->sw*f->sh;
    size_t bytes = (size_t)f->w*sizeof(uint32_t);
    if (!f->w || f->x >= count || f->w > count-f->x || bytes > size || !storage.contents) return false;
    id<MTLBuffer> previous = graphics.wallpaperPixels;
    bool compatible = previous && graphics.wallpaperWidth == f->sw && graphics.wallpaperHeight == f->sh &&
                      previous.storageMode == MTLStorageModeShared;
    if (!compatible || graphics.wallpaperBorrowed) {
        if (!compatible && f->w != count) return false;
        id<MTLBuffer> pixels = [graphics.device newBufferWithLength:(size_t)count*sizeof(uint32_t)
                                                            options:MTLResourceStorageModeShared];
        if (!pixels) return false;
        // 播放器仍用原畫格比對或重播。部分更新只複製未覆蓋的區段。
        if (f->w != count) {
            const uint32_t *src = previous.contents;
            uint32_t *dst = pixels.contents;
            unsigned end = f->x + f->w;
            memcpy(dst, src, f->x*sizeof(*dst));
            memcpy(dst+end, src+end, (count-end)*sizeof(*dst));
        }
        if (!compatible) release_wallpaper(graphics);
        graphics.wallpaperPixels = pixels;
        graphics.wallpaperBorrowed = false;
        graphics.wallpaperWidth = f->sw;
        graphics.wallpaperHeight = f->sh;
    }
    memcpy((uint32_t *)graphics.wallpaperPixels.contents+f->x,storage.contents,bytes);
    graphics.effectsDirty = graphics.effectPlan.length != 0;
    ++graphics.wallpaperUploads;
    graphics.wallpaperUploadPixels += f->w;
    return true;
}

// 與後續磨砂和合成共用同一條 Metal 佇列，不必讓 CPU 讀回桌布。
static bool share_theme(AOSGraphics *graphics, const struct GraphicsRequest *request) {
    const struct FrameSpec *f = &request->frame;
    if (request->count || !supports_wallpaper(graphics) || !graphics_theme_effect_frame(f)) return false;
    id<MTLBuffer> pixels = graphics.wallpaperPixels;
    bool compatible = pixels && pixels.storageMode == MTLStorageModePrivate &&
                      graphics.wallpaperWidth == f->w && graphics.wallpaperHeight == f->h;
    if (!compatible || graphics.wallpaperBorrowed) {
        pixels = [graphics.device newBufferWithLength:(size_t)f->w*f->h*sizeof(uint32_t)
                                            options:MTLResourceStorageModePrivate];
        if (!pixels) return false;
    }
    id<MTLCommandBuffer> command = [graphics.queue commandBuffer];
    id<MTLComputeCommandEncoder> encoder = [command computeCommandEncoder];
    if (!encoder) return false;
    struct GraphicsConstants args = {.frame = *f};
    [encoder setComputePipelineState:graphics.pipeline];
    [encoder setBytes:&args length:sizeof args atIndex:1];
    for (unsigned i = 0; i <= 4; ++i)
        if (i != 1) [encoder setBuffer:pixels offset:0 atIndex:i];
    [encoder dispatchThreads:MTLSizeMake(f->w,f->h,1) threadsPerThreadgroup:compositionGroup(graphics,f)];
    [encoder endEncoding];
    [command commit];
    if (!compatible) release_wallpaper(graphics);
    graphics.wallpaperPixels = pixels;
    graphics.wallpaperBorrowed = false;
    graphics.wallpaperWidth = f->w;
    graphics.wallpaperHeight = f->h;
    graphics.effectsDirty = graphics.effectPlan.length != 0;
    ++graphics.themeWallpapers;
    ++graphics.wallpaperSharedFrames;
    return true;
}

static bool share_wallpaper(AOSGraphics *graphics, const struct GraphicsRequest *request) {
    const struct FrameSpec *f = &request->frame;
    if (f->layer_rgba == GFX_THEME_WALLPAPER) return share_theme(graphics,request);
    AOSWallpaperMailbox *box = graphics.wallpaperMailbox;
    if (!box || !supports_wallpaper(graphics) || request->count || !f->x || !f->sw || !f->sh ||
        f->sw > MEDIA_WIDTH || f->sh > MEDIA_HEIGHT) return false;
    @synchronized (box) {
        if (!box.active || box.ticket != f->x || !box.pending) return false;
        id<MTLBuffer> pixels = box.pending;
        box.pending = nil;
        if (pixels.device != graphics.device || pixels.length < (size_t)f->sw*f->sh*sizeof(uint32_t)) return false;
        if (graphics.wallpaperWidth != f->sw || graphics.wallpaperHeight != f->sh) release_wallpaper(graphics);
        graphics.wallpaperPixels = pixels;
        graphics.wallpaperBorrowed = true;
        graphics.wallpaperWidth = f->sw;
        graphics.wallpaperHeight = f->sh;
        graphics.effectsDirty = graphics.effectPlan.length != 0;
        ++graphics.wallpaperSharedFrames;
        // 含桌布的合成命令同步完成。替換後才允許播放器回收前一格。
        box.acceptedTicket = f->x;
    }
    return true;
}

// 協定已驗證各項輸出連續且不重疊。每次同步會涵蓋先前全部輸出，
// 因此只須找出引用最近一次同步以後的索引。混色的第二個字是色彩和透明度。
static void plan_effect_barriers(AOSGraphics *graphics, const struct GraphicsVideoEffect *plan,
                                 unsigned count, const uint32_t *input, unsigned words) {
    memset(graphics->effectBarriers, 0, sizeof graphics->effectBarriers);
    unsigned ready = 0;
    for (unsigned i = 1; i < count; ++i) {
        const unsigned end = i + 1 < count ? plan[i+1].input : words;
        const unsigned step = plan[i].kind == GFX_VIDEO_BLEND ? 2 : 1;
        for (unsigned j = plan[i].input; j < end; j += step) {
            unsigned index = input[j] - GFX_VIDEO_EFFECT_TAG;
            if (index >= ready && index < plan[i].output) {
                graphics->effectBarriers[i / 64] |= UINT64_C(1) << (i % 64);
                ready = plan[i].output;
                break;
            }
        }
    }
}

// 小幅調整時沿用現有空間。超過四倍且能回收至少 1 MiB 才縮小。
// 若縮小配置失敗，原緩衝區仍可容納本次工作。
static id<MTLBuffer> effect_buffer(id<MTLDevice> device, id<MTLBuffer> current,
                                   size_t bytes, MTLResourceOptions options) {
    if (!bytes) return nil;
    NSUInteger capacity = current.length;
    if (capacity >= bytes && (capacity <= 4*bytes || capacity-bytes < 1024*1024)) return current;
    id<MTLBuffer> next = [device newBufferWithLength:bytes options:options];
    return next ?: (capacity >= bytes ? current : nil);
}

static bool video_effects(AOSGraphics *graphics,const struct GraphicsRequest *request,
                          id<MTLBuffer> storage,size_t size) {
    const unsigned count = request->count, words = request->frame.sw, outputs = request->frame.sh;
    if (!graphics.wallpaperPixels || count > GFX_VIDEO_EFFECT_MAX || words > GFX_VIDEO_EFFECT_WORDS ||
        outputs > GFX_VIDEO_EFFECT_WORDS || !storage.contents) return false;
    size_t header = count*sizeof(struct GraphicsVideoEffect), bytes = (size_t)words*sizeof(uint32_t);
    if (header+bytes > size) return false;
    const struct GraphicsVideoEffect *plan = storage.contents;
    if (!graphics_video_effects_valid(plan,count,words,outputs)) return false;
    id<MTLBuffer> pixels = effect_buffer(graphics.device, graphics.effectPixels,
                                         (size_t)outputs*sizeof(uint32_t), MTLResourceStorageModePrivate);
    id<MTLBuffer> inputs = effect_buffer(graphics.device, graphics.effectInputs, bytes, MTLResourceStorageModeShared);
    if (count && (!pixels || !inputs)) return false;
    NSData *instructions = count ? [NSData dataWithBytes:plan length:header] : nil;
    if (count && !instructions) return false;
    if (bytes) memcpy(inputs.contents, (const uint8_t *)plan+header, bytes);
    plan_effect_barriers(graphics, instructions.bytes, count, inputs.contents, words);
    graphics.effectPixels = pixels;
    graphics.effectInputs = inputs;
    graphics.effectPlan = instructions;
    graphics.effectOutputs = outputs;
    graphics.effectsDirty = count != 0;
    return true;
}

static bool encode_video_effects(AOSGraphics *graphics,id<MTLCommandBuffer> command) {
    if (!graphics.effectsDirty) return true;
    id<MTLComputeCommandEncoder> encoder = [command computeCommandEncoder];
    if (!encoder) return false;
    [encoder setBuffer:graphics.effectInputs offset:0 atIndex:0];
    [encoder setBuffer:graphics.wallpaperPixels offset:0 atIndex:2];
    [encoder setBuffer:graphics.effectPixels offset:0 atIndex:3];
    const struct GraphicsVideoEffect *ops = graphics.effectPlan.bytes;
    unsigned count = (unsigned)(graphics.effectPlan.length/sizeof *ops);
    unsigned syncs = 0;
    for (unsigned i=0; i<count; ++i) {
        if (graphics->effectBarriers[i / 64] & (UINT64_C(1) << (i % 64))) {
            [encoder memoryBarrierWithScope:MTLBarrierScopeBuffers];
            ++syncs;
        }
        const struct GraphicsVideoEffect *op = ops+i;
        struct GraphicsConstants args = {.frame = {
            .sw = (op->w+GFX_THEME_SAMPLE_STEP-1)/GFX_THEME_SAMPLE_STEP+3, .w = op->w, .h = op->h,
            .orb = {.cx=op->x,.cy=op->y,.tick=op->refract,.level=op->opacity,.left=op->color}},
            .raster.grid = {.x=graphics.wallpaperWidth*graphics.wallpaperHeight,.y=op->output,
                            .w=op->input,.h=op->output}};
        [encoder setBytes:&args length:sizeof args atIndex:1];
        if (op->kind == GFX_VIDEO_BLEND) {
            [encoder setComputePipelineState:graphics.videoBlend];
            NSUInteger lanes = graphics.videoBlend.threadExecutionWidth;
            [encoder dispatchThreads:MTLSizeMake(op->w,1,1) threadsPerThreadgroup:MTLSizeMake(lanes,1,1)];
        } else {
            [encoder setComputePipelineState:graphics.videoGlass];
            ++graphics.wallpaperGlass;
            unsigned step = GFX_THEME_SAMPLE_STEP;
            [encoder dispatchThreadgroups:MTLSizeMake((op->w+step-1)/step,(op->h+step-1)/step,1)
                    threadsPerThreadgroup:MTLSizeMake(step,step,1)];
        }
    }
    [encoder endEncoding];
    graphics.effectSyncs += syncs;
    if (count) graphics.effectSyncsSkipped += count - 1 - syncs;
    graphics.wallpaperEffects += count;
    return true;
}

static bool render(AOSGraphics *graphics, const struct GraphicsRequest *request,
                   id<MTLBuffer> storage, size_t size, id<MTLBuffer> panel,
                   id<MTLCommandBuffer> __strong *pending) {
    [graphics beginFrame];
    if (!storage || size > storage.length) return false;
    if (request->op == GFX_SCENE) return render_scene(graphics, request, storage, size);
    const struct FrameSpec *f = &request->frame;
    bool raster = request->op == GFX_ORB_RASTER;
    bool direct = request->op == GFX_DMA_PANEL || request->op == GFX_UI_PANEL;
    bool video = request->op == GFX_DMA_PANEL || request->op == GFX_DMA_COMPOSE;
    bool tile = request->op == GFX_UI_TILE || video || direct;
    if ((request->op != GFX_COMPOSE && !raster && !tile) || request->count ||
        !valid_frame(f) || !graphics_region(f) || (graphics_layer_start(f->layer_rgba) && !tile)) return false;
    bool backdrop = (f->layer_rgba & GFX_THEME_BACKDROP) != 0;
    bool shadow = (f->layer_rgba & GFX_THEME_SHADOW) != 0;
    bool wallpaper = (f->layer_rgba & GFX_THEME_WALLPAPER) != 0;
    bool glass = (f->layer_rgba & GFX_THEME_GLASS_PIXELS) != 0;
    if ((backdrop || shadow || wallpaper || glass) &&
        (request->op != GFX_COMPOSE || !graphics_theme_effect_frame(f))) return false;
    if (glass && !graphics.glassPipeline) return false;
    if (video && (!graphics.wallpaperPixels || f->layer_pixels != graphics.wallpaperWidth*graphics.wallpaperHeight ||
                  graphics_layer_start(f->layer_rgba))) return false;

    if (direct && (!panel || panel.device != graphics.device ||
                   panel.length < (size_t)f->dw * f->dh * sizeof(uint32_t) ||
                   f->format.red != ((16u << 4) | 8u) || f->format.green != ((8u << 4) | 8u) ||
                   f->format.blue != 8u || f->format.alpha ||
                   graphics_output_pixel_bytes(f->layer_rgba) != sizeof(uint32_t))) return false;
    struct GraphicsConstants args = {.frame = *f, .outputStride = direct ? f->dw : 0};
    size_t source = (size_t)f->sw * f->sh;
    size_t pixels = (size_t)f->w * f->h;
    if (tile) {
        args.tile = graphics_source_tile(f);
        source = (size_t)args.tile.w * args.tile.h;
        if (!source) return false;
    }
    if (raster) {
        if (!graphics_orb_layout(f, &args.raster)) return false;
        pixels = graphics_orb_samples(&args.raster);
    }
    args.inputWords = (uint32_t)(source + (video ? 0 : f->layer_pixels));
    if (video) {
        args.raster.grid.x = graphics.effectOutputs;
        args.raster.grid.y = UINT32_C(0x80000000);
    }
    if ((args.inputWords + (direct ? 0 : pixels)) * sizeof(uint32_t) > size) return false;

    if (glass) {
        id<MTLCommandBuffer> command = [graphics.queue commandBuffer];
        id<MTLComputeCommandEncoder> encoder = [command computeCommandEncoder];
        if (!encoder) return false;
        _Static_assert(GFX_THEME_SAMPLE_STEP == 8, "Metal glass tile size");
        NSUInteger step = GFX_THEME_SAMPLE_STEP;
        [encoder setComputePipelineState:graphics.glassPipeline];
        [encoder setBuffer:storage offset:0 atIndex:0];
        [encoder setBytes:&args length:sizeof args atIndex:1];
        [encoder dispatchThreadgroups:MTLSizeMake((f->w + step - 1) / step, (f->h + step - 1) / step, 1)
                threadsPerThreadgroup:MTLSizeMake(step, step, 1)];
        [encoder endEncoding];
        if (!finish(graphics, command)) return false;
        graphics.themeGlass++;
        return true;
    }

    // 小格點直接在共享記憶體濾波，省下同步提交與等待 Metal 的時間。
    if (backdrop && pixels <= 2048 && storage.storageMode == MTLStorageModeShared) {
        uint32_t *words = storage.contents;
        if (words) {
            backdrop_filter(words, words + args.inputWords, f->w, f->h, f->orb.left, f->orb.level);
            graphics.nativeBackdrops++;
            return true;
        }
    }

    bool fineRibbon = raster && (f->orb.level & ORB_RIBBON);
    if (fineRibbon) {
        graphics.ribbonDeadline = scratch_deadline();
        size_t bytes = (size_t)f->w * f->h * sizeof(uint32_t);
        if (!graphics.ribbonPixels || graphics.ribbonPixels.length < bytes) {
            graphics.ribbonPixels = [graphics.device newBufferWithLength:bytes options:MTLResourceStorageModeShared];
        }
        fineRibbon = graphics.ribbonPixels != nil;
    }
    id<MTLCommandBuffer> command = [graphics.queue commandBuffer];
    if (video && !encode_video_effects(graphics, command)) return false;
    id<MTLComputeCommandEncoder> encoder = [command computeCommandEncoder];
    if (!encoder) return false;
    // 大型桌面與視窗區塊也可重用群組內的雙線性取樣。保留動畫、主題及小更新的原路徑。
    bool scaledUI = !video && !raster && !(f->layer_rgba & GFX_THEME_EFFECT_MASK) &&
                    f->w >= 64 && f->h >= 32;
    // 以桌面方向判斷取樣比例，寫入仍使用實體面板的列距。
    bool quarter = f->rotation == 90 || f->rotation == 270;
    unsigned width = quarter ? f->dh : f->dw, height = quarter ? f->dw : f->dh;
    bool scaledPanel = ((direct && video) || scaledUI) && graphics.panelScale && !f->orb.span &&
                       (uint64_t)f->sw*10 <= (uint64_t)width*9 &&
                       (uint64_t)f->sh*10 <= (uint64_t)height*9;
    id<MTLComputePipelineState> native = nil;
    if (!raster && !f->orb.span && !(f->layer_rgba & GFX_THEME_EFFECT_MASK) &&
        f->sw == width && f->sh == height)
        native = video ? graphics.nativeWallpaper : graphics.nativeUI;
    [encoder setComputePipelineState:native ? native : scaledPanel ? graphics.panelScale : graphics.pipeline];
    [encoder setBuffer:storage offset:0 atIndex:0];
    [encoder setBuffer:direct ? panel : fineRibbon ? graphics.ribbonPixels : storage offset:0 atIndex:2];
    [encoder setBuffer:video ? graphics.wallpaperPixels : storage offset:0 atIndex:3];
    [encoder setBuffer:video && graphics.effectOutputs ? graphics.effectPixels : storage offset:0 atIndex:4];
    MTLSize group = native ? MTLSizeMake(32, 4, 1) :
                    raster ? MTLSizeMake(8, 8, 1) : compositionGroup(graphics, f);
    args.pass = raster ? 1 : 0;
    [encoder setBytes:&args length:sizeof args atIndex:1];
    if (scaledPanel) {
        [encoder dispatchThreadgroups:MTLSizeMake((f->w+15)/16, (f->h+15)/16, 1)
                threadsPerThreadgroup:MTLSizeMake(16,16,1)];
    } else {
        [encoder dispatchThreads:MTLSizeMake(raster ? args.raster.grid.w : f->w,
                                             raster ? args.raster.grid.h : f->h, 1) threadsPerThreadgroup:group];
    }
    if (raster && args.raster.core.w && args.raster.core.h) {
        // 兩道運算具有同一份輸出緩衝區，等待格點寫入後再補畫核心區域。
        [encoder memoryBarrierWithScope:MTLBarrierScopeBuffers];
        args.pass = 2;
        [encoder setBytes:&args length:sizeof args atIndex:1];
        [encoder dispatchThreads:MTLSizeMake(args.raster.core.w, args.raster.core.h, 1) threadsPerThreadgroup:group];
    }
    if (fineRibbon) {
        // 保留 Linux 圖形 ABI 所需的格點，另外為 App 的遮罩合成寫入每一個面板像素。
        args.pass = 3;
        [encoder setBytes:&args length:sizeof args atIndex:1];
        [encoder dispatchThreads:MTLSizeMake(f->w, f->h, 1) threadsPerThreadgroup:compositionGroup(graphics, f)];
    }
    [encoder endEncoding];
    if (pending && !direct && !video && !raster && f->orb.span) {
        *pending = command;
        return true;
    }
    if (!finish(graphics, command)) return false;
    if (f->rotation && native) ++graphics.rotatedNative;
    if (f->rotation && scaledPanel) ++graphics.rotatedScaled;
    if (request->op == GFX_UI_PANEL) {
        ++graphics.uiPanels;
        graphics.uiPanelBytes += pixels * sizeof(uint32_t);
    }
    if (video) {
        graphics.effectsDirty = false;
        ++graphics.wallpaperCompositions;
        if (direct) ++graphics.panelCompositions;
        if (scaledPanel) ++graphics.scaledPanels;
        if (native) ++graphics.nativeWallpapers;
    }
    if (backdrop) graphics.themeBackdrops++;
    if (shadow) graphics.themeShadows++;
    if (wallpaper) graphics.themeWallpapers++;
    if (fineRibbon) {
        graphics.ribbonFrame = *f;
        graphics.ribbonReady = true;
    }
    if (raster || f->orb.span) graphics.animationFrames++;
    if (f->orb.span && (f->orb.level & ORB_RIBBON)) graphics.ribbonCompositions++;
    return true;
}

// 客體、Unicorn 和原生光球繪圖都會保留這個位址，直到最後一段映射解除。
// Metal 若仍持有命令，釋放回呼會額外保留這份記憶體。
@interface AOSTransferPages : NSObject
@property(nonatomic, readonly) vm_address_t address;
@property(nonatomic, readonly) vm_size_t length;
@property(atomic) BOOL bound;
@end

@implementation AOSTransferPages
- (instancetype)initWithLength:(vm_size_t)length {
    if (!(self = [super init])) return nil;
    if (!length || length % getpagesize() ||
        vm_allocate(mach_task_self(), &_address, length, VM_FLAGS_ANYWHERE) != KERN_SUCCESS) return nil;
    _length = length;
    return self;
}
- (void)dealloc {
    if (_length) vm_deallocate(mach_task_self(), _address, _length);
}
@end

@interface AOSMetalTransfer : NSObject
@property(nonatomic, readonly) AOSTransferPages *pages;
@property(nonatomic, readonly) id<MTLBuffer> storage;
@end

@implementation AOSMetalTransfer
- (instancetype)initWithLength:(vm_size_t)length {
    if (!(self = [super init])) return nil;
    _pages = [[AOSTransferPages alloc] initWithLength:length];
    return _pages ? self : nil;
}
- (BOOL)bind:(id<MTLDevice>)device {
    if (_storage) return _storage.device == device;
    AOSTransferPages *pages = _pages;
    if (pages.bound) return NO;
    pages.bound = YES;
    _storage = [device newBufferWithBytesNoCopy:(void *)pages.address length:pages.length
                                        options:MTLResourceStorageModeShared
                                    deallocator:^(void *memory, NSUInteger size) { pages.bound = NO; }];
    if (!_storage) pages.bound = NO;
    return _storage != nil;
}
- (BOOL)discard {
    // 僅使用本物件自行配置的整段位址。最後一個 GPU 參照尚未放手時保留原頁。
    __weak id<MTLBuffer> active = _storage;
    _storage = nil;
    if (_pages.bound) {
        _storage = active;
        return NO;
    }
    vm_address_t address = _pages.address;
    return vm_allocate(mach_task_self(), &address, _pages.length,
                       VM_FLAGS_FIXED | VM_FLAGS_OVERWRITE) == KERN_SUCCESS;
}
@end

static const char transfer_type[] = "AgenticOS.MetalTransfer";

static void release_transfer(PyObject *capsule) {
    void *handle = PyCapsule_GetPointer(capsule, transfer_type);
    if (handle) CFRelease(handle);
}

static PyObject *allocate_transfer(PyObject *capsule, PyObject *length) {
    AOSGraphics *graphics = (__bridge AOSGraphics *)PyCapsule_GetPointer(capsule, "AgenticOS.MetalComposition");
    if (!graphics) return NULL;
    size_t capacity = PyLong_AsSize_t(length);
    if (PyErr_Occurred()) return NULL;
    if (!capacity || capacity > 3u * GFX_MAX_PIXELS * sizeof(uint32_t) + (size_t)getpagesize()) Py_RETURN_NONE;
    @autoreleasepool {
        AOSMetalTransfer *transfer = [[AOSMetalTransfer alloc] initWithLength:capacity];
        if (![transfer bind:graphics.device]) Py_RETURN_NONE;
        void *handle = (__bridge_retained void *)transfer;
        PyObject *owner = PyCapsule_New(handle, transfer_type, release_transfer);
        if (!owner) {
            CFRelease(handle);
            return NULL;
        }
        graphics.transferBuffers++;
        return Py_BuildValue("(NK)", owner, (unsigned long long)transfer.pages.address);
    }
}

static PyMethodDef allocate_method = {"allocate_transfer", allocate_transfer, METH_O, NULL};

static PyObject *discard_transfer(PyObject *capsule, PyObject *owner) {
    AOSGraphics *graphics = (__bridge AOSGraphics *)PyCapsule_GetPointer(capsule, "AgenticOS.MetalComposition");
    AOSMetalTransfer *transfer = (__bridge AOSMetalTransfer *)PyCapsule_GetPointer(owner, transfer_type);
    if (!graphics || !transfer) return NULL;
    @autoreleasepool {
        if (![transfer discard]) Py_RETURN_FALSE;
        // 客體已消費最後一次提交的結果，整個桌面閒置時不必等下一幀。
        [graphics trimScratchAt:UINT64_MAX];
        graphics.transferDiscards++;
        graphics.transferDiscardBytes += transfer.pages.length;
        Py_RETURN_TRUE;
    }
}

static PyMethodDef discard_method = {"discard_transfer", discard_transfer, METH_O, NULL};

static PyObject *compose(PyObject *capsule, PyObject *arguments) {
    AOSGraphics *graphics = (__bridge AOSGraphics *)PyCapsule_GetPointer(capsule, "AgenticOS.MetalComposition");
    if (!graphics) return NULL;
    const char *packet;
    Py_ssize_t length;
    PyObject *handle, *present = NULL;
    unsigned long long size, allocation;
    if (!PyArg_ParseTuple(arguments, "y#OKK|O", &packet, &length, &handle, &size, &allocation, &present)) return NULL;
    if (length != sizeof(struct GraphicsRequest) || size > allocation) Py_RETURN_FALSE;
    struct GraphicsRequest request;
    memcpy(&request, packet, sizeof request);
    uint32_t status;
    @autoreleasepool {
        id<MTLBuffer> storage;
        if (PyCapsule_IsValid(handle, transfer_type)) {
            AOSMetalTransfer *transfer = (__bridge AOSMetalTransfer *)PyCapsule_GetPointer(handle, transfer_type);
            if (transfer.pages.length != allocation) Py_RETURN_FALSE;
            if (!transfer.storage) {
                if (![transfer bind:graphics.device]) Py_RETURN_FALSE;
                graphics.transferRebinds++;
            }
            storage = transfer.storage;
            if (storage.device != graphics.device) Py_RETURN_FALSE;
            graphics.transferBindings++;
        } else {
            void *memory = PyLong_AsVoidPtr(handle);
            if (PyErr_Occurred()) return NULL;
            if (!memory) Py_RETURN_FALSE;
            storage = [graphics.device newBufferWithBytesNoCopy:memory length:(size_t)allocation
                                                        options:MTLResourceStorageModeShared deallocator:nil];
            graphics.temporaryBindings++;
        }
        if (request.op == GFX_WALLPAPER_UPLOAD) {
            status = upload_wallpaper(graphics,&request,storage,(size_t)size) ? GFX_OK : GFX_DMA_UNSUPPORTED;
        } else if (request.op == GFX_WALLPAPER_SHARE) {
            status = share_wallpaper(graphics,&request) ? GFX_OK : GFX_DMA_UNSUPPORTED;
        } else if (request.op == GFX_VIDEO_EFFECTS) {
            status = video_effects(graphics,&request,storage,(size_t)size) ? GFX_OK : GFX_DMA_UNSUPPORTED;
        } else if (request.op == GFX_DMA_RELEASE) {
            release_wallpaper(graphics);
            status = GFX_OK;
        } else if (request.op == GFX_UI_PANEL_BATCH) {
            AOSMetalFrames *owner = NULL;
            id<MTLBuffer> panel = present ? (__bridge id<MTLBuffer>)aos_metal_framebuffer_target(
                present, request.frame.dw, request.frame.dh, &owner) : nil;
            if (PyErr_Occurred()) return NULL;
            uint64_t written = 0;
            status = render_regions(graphics, &request, storage, (size_t)size, panel, &written);
            if (owner && status == GFX_OK) aos_metal_framebuffer_written(owner, request.count, written);
        } else if (request.op == GFX_UI_BATCH || request.op == GFX_UI_BATCH_SHARED) {
            status = render_batch(graphics, &request, storage, (size_t)size);
        } else {
            id<MTLCommandBuffer> pending = nil;
            bool mayDefer = graphics.allowAsync && PyCapsule_CheckExact(handle);
            bool direct = request.op == GFX_DMA_PANEL || request.op == GFX_UI_PANEL;
            AOSMetalFrames *owner = NULL;
            id<MTLBuffer> panel = direct && present
                ? (__bridge id<MTLBuffer>)aos_metal_framebuffer_target(present, request.frame.dw, request.frame.dh, &owner) : nil;
            if (PyErr_Occurred()) return NULL;
            status = render(graphics, &request, storage, (size_t)size, panel, mayDefer ? &pending : NULL) ? GFX_OK :
                     direct || request.op == GFX_DMA_COMPOSE ? GFX_DMA_UNSUPPORTED : GFX_ERROR;
            if (owner && status == GFX_OK)
                aos_metal_framebuffer_written(owner, 1, (uint64_t)request.frame.w * request.frame.h * sizeof(uint32_t));
            if (pending) {
                bool ribbon = (request.frame.orb.level & ORB_RIBBON) != 0;
                PyObject *wait = submit_composition(graphics, pending, ribbon);
                if (wait || PyErr_Occurred()) return wait;
                if (finish(graphics, pending)) {
                    graphics.animationFrames++;
                    graphics.ribbonCompositions += ribbon;
                } else {
                    status = GFX_ERROR;
                }
            }
        }
    }
    if (status != GFX_OK)
        dprintf(graphics.log, AOS_DISPLAY_LOG "_metal_composition_status op=%u count=%u status=%u\n", request.op, request.count, status);
    return PyLong_FromUnsignedLong(status);
}

static void destroy_graphics(PyObject *capsule) {
    void *handle = PyCapsule_GetPointer(capsule, "AgenticOS.MetalComposition");
    if (handle) CFRelease(handle);
}

static PyMethodDef compose_method = {"compose", compose, METH_VARARGS, NULL};

static PyObject *blit_orb(PyObject *capsule, PyObject *arguments) {
    AOSGraphics *graphics = (__bridge AOSGraphics *)PyCapsule_GetPointer(capsule, "AgenticOS.MetalComposition");
    if (!graphics) return NULL;
    const char *frame, *raster, *rows, *runs;
    Py_ssize_t frameSize, rasterSize, rowsSize, runsSize;
    unsigned long long samples, samplesSize, panel, panelSize, stride;
    if (!PyArg_ParseTuple(arguments, "y#y#y#y#KKKKK", &frame, &frameSize, &raster, &rasterSize,
                          &rows, &rowsSize, &runs, &runsSize, &samples, &samplesSize, &panel, &panelSize, &stride)) return NULL;
    struct FrameSpec f;
    struct OrbRaster r, expected;
    if (frameSize != sizeof f || rasterSize != sizeof r || !samples || !panel || (panel | samples | stride) % 4) Py_RETURN_FALSE;
    memcpy(&f, frame, sizeof f);
    memcpy(&r, raster, sizeof r);
    uint64_t rowBytes = (uint64_t)f.dw * sizeof(uint32_t);
    if (!graphics_orb_layout(&f, &expected) || memcmp(&r, &expected, sizeof r) ||
        graphics_orb_samples(&r) * sizeof(uint32_t) > samplesSize || stride < rowBytes ||
        panelSize < rowBytes || (f.dh - 1) > (panelSize - rowBytes) / stride ||
        rowsSize != f.dh * sizeof(struct OrbRow) || runsSize % sizeof(struct OrbRun)) Py_RETURN_FALSE;
    struct OrbMask mask = {.rows = (struct OrbRow *)rows, .runs = (struct OrbRun *)runs,
                           .height = f.dh, .count = (unsigned)(runsSize / sizeof(struct OrbRun))};
    for (unsigned y = f.y; y < f.y + f.h; ++y) {
        struct OrbRow range = mask.rows[y];
        if (range.first > mask.count || range.count > mask.count - range.first) Py_RETURN_FALSE;
    }
    uint64_t start = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    struct FrameSpec ribbon = graphics.ribbonFrame;
    if (graphics.ribbonReady && !memcmp(&f, &ribbon, sizeof f)) {
        const uint32_t *pixels = graphics.ribbonPixels.contents;
        uint8_t *destination = (uint8_t *)(uintptr_t)panel;
        for (unsigned y = f.y; y < f.y + f.h; ++y) {
            struct OrbRow range = mask.rows[y];
            for (unsigned i = 0; i < range.count; ++i) {
                struct OrbRun run = mask.runs[range.first + i];
                unsigned left = run.x > f.x ? run.x : f.x;
                unsigned right = run.end < f.x + f.w ? run.end : f.x + f.w;
                if (left < right)
                    memcpy(destination + (size_t)y * stride + left * 4,
                           pixels + (size_t)(y - f.y) * f.w + left - f.x, (right - left) * 4);
            }
        }
        graphics.ribbonFrames++;
    } else {
        graphics_orb_blit(&mask, &f, &r, (const uint32_t *)(uintptr_t)samples, (uint8_t *)(uintptr_t)panel, stride);
    }
    graphics.cpuBlitNS += clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - start;
    graphics.cpuBlits++;
    Py_RETURN_TRUE;
}

static PyMethodDef blit_method = {"blit_orb", blit_orb, METH_VARARGS, NULL};

struct uc_struct;
typedef void *(*GuestRAMView)(struct uc_struct *, uint64_t, uint64_t, unsigned);
enum { GuestRead = 1, GuestReadWrite = 3 };

static bool disjoint(const void *a, size_t aLength, const void *b, size_t bLength) {
    uintptr_t first = (uintptr_t)a, second = (uintptr_t)b;
    return first <= second ? second - first >= aLength : first - second >= bLength;
}

#include "Aquarium.h"

static PyObject *aquarium_frame(PyObject *unused, PyObject *arguments) {
    unsigned scene;
    unsigned long long ms;
    int initialize;
    Py_buffer pixels, depth, rgb, fish;
    if (!PyArg_ParseTuple(arguments, "IKpw*w*y*y*", &scene, &ms, &initialize,
                          &pixels, &depth, &rgb, &fish)) return NULL;
    bool ok = render_aquarium(scene, ms, initialize, pixels.buf, pixels.len, depth.buf, depth.len,
                              rgb.buf, rgb.len, fish.buf, fish.len);
    PyBuffer_Release(&fish);
    PyBuffer_Release(&rgb);
    PyBuffer_Release(&depth);
    PyBuffer_Release(&pixels);
    return PyBool_FromLong(ok);
}
static PyMethodDef aquarium_method = {"aquarium_frame", aquarium_frame, METH_VARARGS, NULL};

// 有索引的列會被合成器直接用來定址。先檢查每列的快取範圍再借用客體記憶體。
static bool valid_damage_rows(const struct LayerRow *rows, const struct FrameSpec *frame) {
    for (unsigned y = 0; y < frame->sh; ++y) {
        const struct LayerRow row = rows[y];
        if (row.left == frame->sw && !row.right && row.first_index == UINT32_MAX && !row.end_index) continue;
        if (row.left >= row.right || row.right > frame->sw || row.first_index >= row.end_index ||
            row.end_index > frame->layer_pixels ||
            (row.sequential && row.end_index - row.first_index != row.right - row.left)) return false;
    }
    return true;
}

static PyObject *compare_damage(PyObject *unused, PyObject *arguments) {
    unsigned long long resolver, engine, historyAddress, frameAddress, screenAddress, regionsAddress,
                       sourceAddress, revision, layerAddress = 0, updateAddress = 0;
    int layerRedraw = 0;
    if (!PyArg_ParseTuple(arguments, "KKKKKKKK|KKp", &resolver, &engine, &historyAddress, &frameAddress,
                          &screenAddress, &regionsAddress, &sourceAddress, &revision, &layerAddress,
                          &updateAddress, &layerRedraw)) return NULL;
    GuestRAMView resolve = (GuestRAMView)(uintptr_t)resolver;
    struct uc_struct *guest = (struct uc_struct *)(uintptr_t)engine;
    struct FrameSpec frame;
    struct DamageHistory history;
    const void *frameView = resolve(guest, frameAddress, sizeof frame, GuestRead);
    void *historyView = resolve(guest, historyAddress, sizeof history, GuestReadWrite);
    if (!frameView || !historyView) Py_RETURN_NONE;
    memcpy(&frame, frameView, sizeof frame);
    memcpy(&history, historyView, sizeof history);
    // 尺寸、格式或圖層改變時，由 Linux 執行原函式來配置及管理記憶體。
    if (!graphics_extent(frame.sw, frame.sh) || !graphics_extent(frame.dw, frame.dh) ||
        frame.bar_height >= frame.sh || !history.screen || frame.layer_pixels != history.count ||
        (history.layer != NULL) != (history.count != 0) ||
        frame.sw != history.width || frame.sh != history.height || frame.dw != history.dw ||
        frame.dh != history.dh || frame.rotation != history.rotation || frame.bar_height != history.bar ||
        memcmp(&frame.format, &history.format, sizeof frame.format)) Py_RETURN_NONE;
    size_t pixelBytes = (size_t)frame.sw * frame.sh * sizeof(uint32_t);
    size_t historyBytes = pixelBytes + frame.sh * sizeof(struct LayerRow);
    const uint32_t *screen = resolve(guest, screenAddress, pixelBytes, GuestRead);
    uint32_t *previous = resolve(guest, (uintptr_t)history.screen, historyBytes, GuestReadWrite);
    struct DamageRegions regions, source;
    void *regionsView = regionsAddress ? resolve(guest, regionsAddress, sizeof regions, GuestReadWrite) : NULL;
    const void *sourceView = sourceAddress ? resolve(guest, sourceAddress, sizeof source, GuestRead) : NULL;
    if (!screen || !previous || ((uintptr_t)screen | (uintptr_t)previous) % _Alignof(uint32_t) ||
        !disjoint(screen, pixelBytes, previous, historyBytes) ||
        !disjoint(historyView, sizeof history, previous, historyBytes) ||
        (regionsAddress && (!regionsView ||
         !disjoint(regionsView, sizeof regions, historyView, sizeof history) ||
         !disjoint(regionsView, sizeof regions, previous, historyBytes))) ||
        (sourceAddress && (!sourceView ||
         !disjoint(sourceView, sizeof source, previous, historyBytes) ||
         (regionsView && !disjoint(sourceView, sizeof source, regionsView, sizeof regions))))) Py_RETURN_NONE;
    if (sourceView) {
        memcpy(&source, sourceView, sizeof source);
        if (source.count > GFX_DAMAGE_MAX_REGIONS) Py_RETURN_NONE;
    }
    if (regionsView) memcpy(&regions, regionsView, sizeof regions);

    uint32_t *guestLayer = history.layer;
    const uint32_t *layer = NULL;
    struct LayerUpdate update = {0};
    if (frame.layer_pixels) {
        _Static_assert(sizeof update > 16, "AArch64 LayerUpdate indirect argument");
        // 重繪桌面會重建列索引，僅在已驗證該函式與向量常數時交給宿主執行。
        if (!layerAddress || !updateAddress || (!layerRedraw && (!sourceView || source.count)) || history.rgba != frame.layer_rgba ||
            frame.layer_pixels > (size_t)frame.sw * frame.sh ||
            memcmp(&frame.orb, &history.orb, sizeof frame.orb)) Py_RETURN_NONE;
        size_t layerBytes = (size_t)frame.layer_pixels * sizeof(uint32_t);
        layer = resolve(guest, layerAddress, layerBytes, GuestRead);
        uint32_t *saved = resolve(guest, (uintptr_t)guestLayer, layerBytes, GuestReadWrite);
        const uint8_t *updateView = resolve(guest, updateAddress, sizeof update, GuestRead);
        if (!layer || !saved || !updateView || updateView[offsetof(struct LayerUpdate, projected)] > 1 ||
            ((uintptr_t)layer | (uintptr_t)saved) % _Alignof(uint32_t)) Py_RETURN_NONE;
        // 前四項會寫回，其餘是輸入。只讀範圍之間可以共用記憶體。
        const struct { const void *address; size_t bytes; } buffers[] = {
            {saved, layerBytes}, {historyView, sizeof history}, {previous, historyBytes},
            {regionsView, sizeof regions}, {layer, layerBytes}, {frameView, sizeof frame},
            {screen, pixelBytes}, {sourceView, sizeof source}, {updateView, sizeof update}
        };
        for (unsigned i = 0; i < 4; ++i)
            for (unsigned j = i + 1; j < sizeof buffers / sizeof buffers[0]; ++j)
                if (buffers[i].address && buffers[j].address &&
                    !disjoint(buffers[i].address, buffers[i].bytes, buffers[j].address, buffers[j].bytes))
                    Py_RETURN_NONE;
        const struct LayerRow *rows = (const void *)((const uint8_t *)previous + pixelBytes);
        if (!valid_damage_rows(rows, &frame)) Py_RETURN_NONE;
        memcpy(&update, updateView, sizeof update);
        // 客體的分區指標不能在宿主解參照，沿用已驗證的連續區間。
        update.patches = NULL;
        update.patch_count = 0;
        history.layer = saved;
    }
    uint32_t *guestHistory = history.screen;
    history.screen = previous;
    struct Region area = graphics_damage_with_layer_update(&history, &frame, screen, layer,
        regionsView ? &regions : NULL, sourceView ? &source : NULL, revision, update);
    history.screen = guestHistory;
    history.layer = guestLayer;
    memcpy(historyView, &history, sizeof history);
    if (regionsView) memcpy(regionsView, &regions, sizeof regions);
    uint64_t result[2];
    _Static_assert(sizeof result == sizeof area, "Linux AArch64 Region return ABI");
    memcpy(result, &area, sizeof result);
    return Py_BuildValue("(KK)", (unsigned long long)result[0], (unsigned long long)result[1]);
}

extern struct LayerRow aos_graphics_layer_row(const uint32_t *, unsigned);

static PyObject *index_layer_row(PyObject *unused, PyObject *arguments) {
    unsigned long long resolver, engine, address, width;
    if (!PyArg_ParseTuple(arguments, "KKKK", &resolver, &engine, &address, &width)) return NULL;
    if (!width || width > AOS_PANEL_MAX_EDGE || address % _Alignof(uint32_t)) Py_RETURN_NONE;
    GuestRAMView resolve = (GuestRAMView)(uintptr_t)resolver;
    const uint32_t *pixels = resolve((struct uc_struct *)(uintptr_t)engine, address,
                                     width * sizeof(uint32_t), GuestRead);
    if (!pixels || (uintptr_t)pixels % _Alignof(uint32_t)) Py_RETURN_NONE;
    struct LayerRow row = aos_graphics_layer_row(pixels, (unsigned)width);
    uint64_t words[2];
    _Static_assert(sizeof row == sizeof words, "Linux AArch64 LayerRow return ABI");
    memcpy(words, &row, sizeof row);
    return Py_BuildValue("(KK)", (unsigned long long)words[0], (unsigned long long)words[1]);
}

static PyMethodDef layer_row_method = {"index_layer_row", index_layer_row, METH_VARARGS, NULL};
static PyMethodDef damage_method = {"compare_damage", compare_damage, METH_VARARGS, NULL};

static PyObject *rebuild_orb_mask(PyObject *capsule, PyObject *arguments) {
    AOSGraphics *graphics = (__bridge AOSGraphics *)PyCapsule_GetPointer(capsule, "AgenticOS.MetalComposition");
    if (!graphics) return NULL;
    unsigned long long resolver, engine, maskAddress, frameAddress, sourceAddress, mapXAddress, mapYAddress;
    if (!PyArg_ParseTuple(arguments, "KKKKKKK", &resolver, &engine, &maskAddress, &frameAddress,
                          &sourceAddress, &mapXAddress, &mapYAddress)) return NULL;
    GuestRAMView resolve = (GuestRAMView)(uintptr_t)resolver;
    struct uc_struct *guest = (struct uc_struct *)(uintptr_t)engine;
    struct FrameSpec frame;
    struct OrbMask mask;
    const void *frameView = resolve(guest, frameAddress, sizeof frame, GuestRead);
    void *maskView = resolve(guest, maskAddress, sizeof mask, GuestReadWrite);
    if (!frameView || !maskView) Py_RETURN_NONE;
    memcpy(&frame, frameView, sizeof frame);
    memcpy(&mask, maskView, sizeof mask);
    bool quarter = frame.rotation == 90 || frame.rotation == 270;
    if (!graphics_extent(frame.sw, frame.sh) || !graphics_extent(frame.dw, frame.dh) ||
        (!quarter && frame.rotation != 0 && frame.rotation != 180) ||
        !frame.orb.span || frame.orb.span > frame.sw || frame.orb.cx >= frame.sw || frame.orb.cy >= frame.sh ||
        mask.height != frame.dh || !mask.capacity || mask.capacity > 16384) Py_RETURN_NONE;

    size_t sourceBytes = (size_t)frame.sw * frame.sh * sizeof(uint32_t);
    size_t xBytes = frame.dw * sizeof(unsigned), yBytes = frame.dh * sizeof(unsigned);
    size_t rowBytes = mask.height * sizeof(struct OrbRow), runBytes = mask.capacity * sizeof(struct OrbRun);
    const uint32_t *source = resolve(guest, sourceAddress, sourceBytes, GuestRead);
    const unsigned *mapX = resolve(guest, mapXAddress, xBytes, GuestRead);
    const unsigned *mapY = resolve(guest, mapYAddress, yBytes, GuestRead);
    void *rows = resolve(guest, (uintptr_t)mask.rows, rowBytes, GuestReadWrite);
    void *runs = resolve(guest, (uintptr_t)mask.runs, runBytes, GuestReadWrite);
    if (!source || !mapX || !mapY || !rows || !runs ||
        ((uintptr_t)source | (uintptr_t)mapX | (uintptr_t)mapY) % _Alignof(uint32_t) ||
        !disjoint(rows, rowBytes, runs, runBytes) || !disjoint(rows, rowBytes, maskView, sizeof mask) ||
        !disjoint(runs, runBytes, maskView, sizeof mask)) Py_RETURN_NONE;
    const struct { const void *pointer; size_t bytes; } inputs[] = {
        {frameView, sizeof frame}, {source, sourceBytes}, {mapX, xBytes}, {mapY, yBytes},
    };
    for (unsigned i = 0; i < sizeof inputs / sizeof inputs[0]; ++i) {
        if (!disjoint(rows, rowBytes, inputs[i].pointer, inputs[i].bytes) ||
            !disjoint(runs, runBytes, inputs[i].pointer, inputs[i].bytes) ||
            !disjoint(maskView, sizeof mask, inputs[i].pointer, inputs[i].bytes)) Py_RETURN_NONE;
    }
    unsigned xExtent = quarter ? frame.sh : frame.sw, yExtent = quarter ? frame.sw : frame.sh;
    for (unsigned x = 0; x < frame.dw; ++x) if (mapX[x] >= xExtent) Py_RETURN_NONE;
    for (unsigned y = 0; y < frame.dh; ++y) if (mapY[y] >= yExtent) Py_RETURN_NONE;

    // Apple CPU 使用自己的暫存區。Linux 緩衝區需要配置或擴充時，回到原函式。
    struct OrbMask scratch = graphics.maskScratch;
    bool built = graphics_orb_mask(&scratch, &frame, source, mapX, mapY);
    graphics.maskScratch = scratch;
    graphics.maskDeadline = scratch_deadline();
    if (!built || scratch.count > mask.capacity) Py_RETURN_NONE;
    PyObject *result = Py_BuildValue("(i)", 1);
    if (!result) return NULL;
    memcpy(rows, scratch.rows, rowBytes);
    if (scratch.count) memcpy(runs, scratch.runs, scratch.count * sizeof(struct OrbRun));
    mask.count = scratch.count;
    memcpy(maskView, &mask, sizeof mask);
    return result;
}

static PyMethodDef orb_mask_method = {"rebuild_orb_mask", rebuild_orb_mask, METH_VARARGS, NULL};

// 光帶的桌面來源通常連續多幀相同。比對共享緩衝區的實際內容，只寫入有變動的列。
static PyObject *stage_source_rows(PyObject *self, PyObject *args) {
    Py_buffer source, target;
    Py_ssize_t width, stride, height;
    if (!PyArg_ParseTuple(args, "y*w*nnn", &source, &target, &width, &stride, &height)) return NULL;
    Py_ssize_t changed = 0, written = 0;
    bool valid = width > 0 && stride >= width && height > 0 && source.len >= width &&
                 height - 1 <= (source.len - width) / stride && height <= target.len / width &&
                 ((uintptr_t)source.buf + source.len <= (uintptr_t)target.buf ||
                  (uintptr_t)target.buf + target.len <= (uintptr_t)source.buf);
    if (valid) {
        for (Py_ssize_t y = 0; y < height; y++) {
            const uint8_t *from = (const uint8_t *)source.buf + y * stride;
            uint8_t *to = (uint8_t *)target.buf + y * width;
            size_t count = aos_sync_pixel_row(to, from, (size_t)width);
            changed += count != 0;
            written += count;
        }
    }
    PyBuffer_Release(&target);
    PyBuffer_Release(&source);
    if (!valid) Py_RETURN_NONE;
    return Py_BuildValue("(nn)", changed, written);
}

static PyMethodDef stage_method = {"stage_source_rows", stage_source_rows, METH_VARARGS, NULL};

PyObject *aos_metal_graphics(int log, void *wallpaper_mailbox) {
    const char *software = getenv("AGENTICOS_SOFTWARE_GRAPHICS");
    if (software && !strcmp(software, "1")) Py_RETURN_NONE;
    @autoreleasepool {
        AOSGraphics *graphics = [AOSGraphics new];
        graphics.log = log;
        graphics.wallpaperMailbox = (__bridge AOSWallpaperMailbox *)wallpaper_mailbox;
        const char *sync = getenv("AGENTICOS_SYNC_METAL_COMPOSITION");
        graphics.allowAsync = !(sync && !strcmp(sync, "1"));
        graphics.device = MTLCreateSystemDefaultDevice();
        graphics.pipeline = desktop_compute_pipeline(graphics.device, @"compose_agenticos");
        graphics.regionPipeline = desktop_compute_pipeline(graphics.device, @"compose_agenticos_regions");
        graphics.pixelRegionPipeline = desktop_compute_pipeline(graphics.device, @"compose_agenticos_region_pixels");
        graphics.queue = [graphics.device newCommandQueue];
        if (!graphics.pipeline || !graphics.queue) Py_RETURN_NONE;
        graphics.glassPipeline = desktop_compute_pipeline(graphics.device, @"compose_agenticos_glass");
        if (graphics.glassPipeline.maxTotalThreadsPerThreadgroup < 64) graphics.glassPipeline = nil;
        graphics.panelScale = desktop_compute_pipeline(graphics.device, @"compose_agenticos_panel");
        if (graphics.panelScale.maxTotalThreadsPerThreadgroup < 256) graphics.panelScale = nil;
        graphics.nativeUI = desktop_compute_pipeline(graphics.device, @"compose_agenticos_native");
        if (graphics.nativeUI.maxTotalThreadsPerThreadgroup < 128) graphics.nativeUI = nil;
        graphics.nativeWallpaper = desktop_compute_pipeline(graphics.device, @"compose_agenticos_wallpaper_native");
        if (graphics.nativeWallpaper.maxTotalThreadsPerThreadgroup < 128) graphics.nativeWallpaper = nil;
        graphics.videoGlass = desktop_compute_pipeline(graphics.device, @"compose_agenticos_video_glass");
        if (graphics.videoGlass.maxTotalThreadsPerThreadgroup < 64) graphics.videoGlass = nil;
        graphics.videoBlend = desktop_compute_pipeline(graphics.device, @"compose_agenticos_video_blend");
        graphics.ribbonGroupRows = MIN((NSUInteger)16, graphics.pipeline.maxTotalThreadsPerThreadgroup / 8);
        void *handle = (__bridge_retained void *)graphics;
        PyObject *capsule = PyCapsule_New(handle, "AgenticOS.MetalComposition", destroy_graphics);
        if (!capsule) {
            CFRelease(handle);
            return NULL;
        }
        PyObject *callable = PyCFunction_NewEx(&compose_method, capsule, NULL);
        PyObject *blitter = PyCFunction_NewEx(&blit_method, capsule, NULL);
        PyObject *damage = PyCFunction_NewEx(&damage_method, NULL, NULL);
        PyObject *mask = PyCFunction_NewEx(&orb_mask_method, capsule, NULL);
        PyObject *allocator = PyCFunction_NewEx(&allocate_method, capsule, NULL);
        PyObject *stage = PyCFunction_NewEx(&stage_method, NULL, NULL);
        PyObject *indexRow = PyCFunction_NewEx(&layer_row_method, NULL, NULL);
        PyObject *aquarium = PyCFunction_NewEx(&aquarium_method, NULL, NULL);
        PyObject *discard = PyCFunction_NewEx(&discard_method, capsule, NULL);
        // 由實際編入的圖形協定提供擴充碼。舊版橋接程式仍可讀取原有的前十二項。
        _Static_assert(GFX_UI_PANEL == 23, "graphics_service.py UI_PANEL");
        _Static_assert(GFX_UI_PANEL_BATCH == 24, "graphics_service.py UI_PANEL_BATCH");
        PyObject *extensions = Py_BuildValue("{i:i,i:i,i:i,i:i,i:i}",
            GFX_UI_PANEL_BATCH_BYTE, GFX_EXTENSION_UI_PANEL_BATCH,
            GFX_UI_PANEL_BYTE, GFX_EXTENSION_UI_PANEL, GFX_EXACT_SOURCE_BYTE, GFX_EXTENSION_EXACT_SOURCE,
            GFX_BATCH_SHARED_BYTE, GFX_EXTENSION_BATCH_SHARED, GFX_LAYER_RANGE_BYTE, GFX_EXTENSION_LAYER_RANGE);
        PyObject *callbacks = aquarium && callable && blitter && damage && mask && allocator && stage && indexRow && extensions && discard
            ? PyTuple_Pack(13, callable, blitter, damage, mask, allocator, stage,
                           graphics.glassPipeline ? Py_True : Py_False,
                           supports_wallpaper(graphics) ? Py_True : Py_False,
                           graphics.wallpaperMailbox && supports_wallpaper(graphics) ? Py_True : Py_False,
                           indexRow, aquarium, extensions, discard) : NULL;
        Py_XDECREF(discard);
        Py_XDECREF(extensions);
        Py_XDECREF(aquarium);
        Py_XDECREF(indexRow);
        Py_XDECREF(stage);
        Py_XDECREF(allocator);
        Py_XDECREF(callable);
        Py_XDECREF(blitter);
        Py_XDECREF(damage);
        Py_XDECREF(mask);
        Py_DECREF(capsule);
        return callbacks;
    }
}

void aos_metal_graphics_report(PyObject *callbacks) {
    if (!PyTuple_Check(callbacks) || !PyTuple_Size(callbacks)) return;
    PyObject *composeCallback = PyTuple_GET_ITEM(callbacks, 0);
    PyObject *capsule = PyCFunction_GetSelf(composeCallback);
    AOSGraphics *graphics = capsule
        ? (__bridge AOSGraphics *)PyCapsule_GetPointer(capsule, "AgenticOS.MetalComposition") : nil;
    if (!graphics) return;
    if (graphics.uiPanels)
        dprintf(graphics.log, AOS_DISPLAY_LOG "_metal_ui_panel regions=%llu bytes=%llu\n",
                (unsigned long long)graphics.uiPanels, (unsigned long long)graphics.uiPanelBytes);
    if (graphics.rotatedNative || graphics.rotatedScaled)
        dprintf(graphics.log, AOS_DISPLAY_LOG "_metal_rotated native=%llu scaled=%llu\n",
                (unsigned long long)graphics.rotatedNative, (unsigned long long)graphics.rotatedScaled);
    if (graphics.scaledPanels)
        dprintf(graphics.log, AOS_DISPLAY_LOG "_metal_wallpaper_scaled frames=%llu\n",
                (unsigned long long)graphics.scaledPanels);
    if (graphics.nativeWallpapers)
        dprintf(graphics.log, AOS_DISPLAY_LOG "_metal_wallpaper_native frames=%llu\n",
                (unsigned long long)graphics.nativeWallpapers);
    if (graphics.wallpaperSharedFrames)
        dprintf(graphics.log, AOS_DISPLAY_LOG "_metal_wallpaper_shared frames=%llu\n",
                (unsigned long long)graphics.wallpaperSharedFrames);
    if (graphics.wallpaperEffects)
        dprintf(graphics.log, AOS_DISPLAY_LOG "_metal_effect_sync barriers=%llu skipped=%llu\n",
                (unsigned long long)graphics.effectSyncs, (unsigned long long)graphics.effectSyncsSkipped);
    if (graphics.wallpaperUploads || graphics.wallpaperSharedFrames)
        dprintf(graphics.log, AOS_DISPLAY_LOG "_metal_wallpaper uploads=%llu pixels=%llu effects=%llu glass=%llu compositions=%llu direct=%llu\n",
                (unsigned long long)graphics.wallpaperUploads, (unsigned long long)graphics.wallpaperUploadPixels,
                (unsigned long long)graphics.wallpaperEffects, (unsigned long long)graphics.wallpaperGlass,
                (unsigned long long)graphics.wallpaperCompositions, (unsigned long long)graphics.panelCompositions);
    dprintf(graphics.log, AOS_DISPLAY_LOG "_metal_composition frames=%llu animation_frames=%llu scenes=%llu gpu_ms=%.3f ribbon_compositions=%llu direct_scenes=%llu direct_scene_bytes=%llu\n",
            (unsigned long long)graphics.frames, (unsigned long long)graphics.animationFrames,
            (unsigned long long)graphics.scenes, graphics.gpuSeconds * 1000,
            (unsigned long long)graphics.ribbonCompositions, (unsigned long long)graphics.directScenes,
            (unsigned long long)graphics.directSceneBytes);
    dprintf(graphics.log, AOS_DISPLAY_LOG "_metal_composition_async submissions=%llu\n", (unsigned long long)graphics.asynchronousFrames);
    if (graphics.nativeBackdrops || graphics.themeBackdrops || graphics.themeShadows || graphics.themeWallpapers)
        dprintf(graphics.log, AOS_DISPLAY_LOG "_metal_theme_backdrops=%llu shadows=%llu wallpapers=%llu native_backdrops=%llu\n",
                (unsigned long long)graphics.themeBackdrops,(unsigned long long)graphics.themeShadows,
                (unsigned long long)graphics.themeWallpapers, (unsigned long long)graphics.nativeBackdrops);
    if (graphics.themeGlass)
        dprintf(graphics.log, AOS_DISPLAY_LOG "_metal_theme_glass panels=%llu\n", (unsigned long long)graphics.themeGlass);
    dprintf(graphics.log, AOS_DISPLAY_LOG "_metal_transfer allocations=%llu shared_bindings=%llu temporary_bindings=%llu\n",
            (unsigned long long)graphics.transferBuffers, (unsigned long long)graphics.transferBindings,
            (unsigned long long)graphics.temporaryBindings);
    if (graphics.transferDiscards || graphics.transferRebinds)
        dprintf(graphics.log, AOS_DISPLAY_LOG "_metal_transfer_idle discards=%llu range_bytes=%llu rebinds=%llu\n",
                (unsigned long long)graphics.transferDiscards, (unsigned long long)graphics.transferDiscardBytes,
                (unsigned long long)graphics.transferRebinds);
    if (graphics.sceneTrims || graphics.ribbonTrims || graphics.maskTrims)
        dprintf(graphics.log, AOS_DISPLAY_LOG "_metal_scratch_idle scenes=%llu ribbons=%llu masks=%llu\n",
                (unsigned long long)graphics.sceneTrims, (unsigned long long)graphics.ribbonTrims,
                (unsigned long long)graphics.maskTrims);
    dprintf(graphics.log, AOS_DISPLAY_LOG "_metal_batch batches=%llu regions=%llu shared=%llu dispatches=%llu linear=%llu groups_saved=%llu\n",
            (unsigned long long)graphics.batches, (unsigned long long)graphics.batchRegions,
            (unsigned long long)graphics.sharedBatches, (unsigned long long)graphics.batchDispatches,
            (unsigned long long)graphics.linearBatches, (unsigned long long)graphics.groupsSaved);
    dprintf(graphics.log, AOS_DISPLAY_LOG "_native_orb_blit frames=%llu ribbon_frames=%llu cpu_ms=%.3f\n",
            (unsigned long long)graphics.cpuBlits, (unsigned long long)graphics.ribbonFrames,
            graphics.cpuBlitNS / 1000000.0);
}
#endif
