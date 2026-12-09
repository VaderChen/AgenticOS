#include <Python/Python.h>
#import <Metal/Metal.h>
#include <time.h>
#include <unistd.h>
#include "../../linux/graphics/orb-raster.h"

@interface AOSFrameSnapshot : NSObject
@property(nonatomic, strong) id<MTLCommandQueue> queue;
@property(nonatomic, strong) id<MTLComputePipelineState> pipeline;
@property(nonatomic, strong) id<MTLBuffer> source, changes;
@property(nonatomic, copy) NSArray<id<MTLBuffer>> *slots;
@property(nonatomic) NSUInteger width, height, stride, groups;
@property(nonatomic) MTLSize threads;
@end
@implementation AOSFrameSnapshot
@end

void *aos_snapshot_create(void *first, void *second, void *third, unsigned width,
                          unsigned height, size_t pitch, void **pixels) {
    @autoreleasepool {
        NSArray *slots = @[(__bridge id)first, (__bridge id)second, (__bridge id)third];
        id<MTLBuffer> buffer = slots[0];
        id<MTLDevice> device = buffer.device;
        AOSFrameSnapshot *snapshot = [AOSFrameSnapshot new];
        snapshot.slots = slots;
        snapshot.width = width;
        snapshot.height = height;
        snapshot.stride = pitch / sizeof(uint32_t);
        snapshot.queue = [device newCommandQueue];
        id<MTLFunction> kernel = [[device newDefaultLibrary] newFunctionWithName:@"desktop_snapshot"];
        if (!kernel || !snapshot.queue) return NULL;
        snapshot.pipeline = [device newComputePipelineStateWithFunction:kernel error:NULL];
        NSUInteger lanes = snapshot.pipeline.threadExecutionWidth;
        if (!lanes) return NULL;
        // 每個 SIMD 群組處理一列，多列共用同一次執行緒群組派送。
        NSUInteger rows = MIN((NSUInteger)4, snapshot.pipeline.maxTotalThreadsPerThreadgroup / lanes);
        snapshot.threads = MTLSizeMake(lanes, rows, 1);
        snapshot.groups = (width + lanes * 8 - 1) / (lanes * 8);
        size_t size = ((size_t)width * height * sizeof(uint32_t) + 4095) & ~(size_t)4095;
        snapshot.source = [device newBufferWithLength:size options:MTLResourceStorageModeShared];
        snapshot.changes = [device newBufferWithLength:snapshot.groups * height options:MTLResourceStorageModeShared];
        if (!snapshot.source || !snapshot.changes) return NULL;
        *pixels = snapshot.source.contents;
        return (__bridge_retained void *)snapshot;
    }
}

void aos_snapshot_destroy(void *context) {
    if (context) CFRelease(context);
}

static id<MTLCommandBuffer> encode_snapshot(AOSFrameSnapshot *snapshot, unsigned latest, unsigned slot, bool first,
                                            id<MTLBuffer> source, size_t offset, size_t pitch) {
    id<MTLCommandBuffer> command = [snapshot.queue commandBuffer];
    id<MTLComputeCommandEncoder> encoder = [command computeCommandEncoder];
    if (!encoder) return nil;
    command.label = @"AgenticOS fbdev snapshot";
    [encoder setComputePipelineState:snapshot.pipeline];
    [encoder setBuffer:source offset:offset atIndex:0];
    [encoder setBuffer:snapshot.slots[latest] offset:0 atIndex:1];
    [encoder setBuffer:snapshot.slots[slot] offset:0 atIndex:2];
    [encoder setBuffer:snapshot.changes offset:0 atIndex:3];
    const uint32_t layout[] = {(uint32_t)snapshot.width, (uint32_t)snapshot.stride,
                               (uint32_t)snapshot.groups, first ? 2u : (unsigned)(latest != slot),
                               (uint32_t)snapshot.height, (uint32_t)(pitch / sizeof(uint32_t))};
    [encoder setBytes:layout length:sizeof layout atIndex:4];
    NSUInteger rows = snapshot.threads.height;
    [encoder dispatchThreadgroups:MTLSizeMake(snapshot.groups, (snapshot.height + rows - 1) / rows, 1)
            threadsPerThreadgroup:snapshot.threads];
    [encoder endEncoding];
    return command;
}

static int snapshot_result(AOSFrameSnapshot *snapshot, id<MTLCommandBuffer> command) {
    if (command.status != MTLCommandBufferStatusCompleted) return -1;
    return memchr(snapshot.changes.contents, 1, snapshot.groups * snapshot.height) != NULL;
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
        return snapshot_result(snapshot, command);
    }
}

int aos_snapshot_copy_shared(void *context, unsigned latest, unsigned slot, bool first,
                             void *pixels, size_t length, size_t offset, size_t pitch) {
    @autoreleasepool {
        AOSFrameSnapshot *snapshot = (__bridge AOSFrameSnapshot *)context;
        // 同一份由 Venus 匯出的宿主記憶體由 MoltenVK 寫入，再由 Metal 讀取。
        id<MTLDevice> device = snapshot.queue.device;
        if (length > device.maxBufferLength) return -1;
        id<MTLBuffer> source = [device newBufferWithBytesNoCopy:pixels length:length
                            options:MTLResourceStorageModeShared deallocator:nil];
        if (!source) return -1;
        id<MTLCommandBuffer> command = encode_snapshot(snapshot, latest, slot, first, source, offset, pitch);
        if (!command) return -1;
        command.label = @"AgenticOS Venus fbdev snapshot";
        [command commit];
        [command waitUntilCompleted];
        return snapshot_result(snapshot, command);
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
            complete(transfer, snapshot_result(snapshot, result));
        }];
        [command commit];
        return true;
    }
}

struct GraphicsConstants {
    struct FrameSpec frame;
    struct Region tile;
    struct OrbRaster raster;
    uint32_t inputWords, pass;
};

@interface AOSGraphics : NSObject
@property(nonatomic, strong) id<MTLDevice> device;
@property(nonatomic, strong) id<MTLCommandQueue> queue;
@property(nonatomic, strong) id<MTLComputePipelineState> pipeline;
@property(nonatomic, strong) id<MTLRenderPipelineState> scenePipeline;
@property(nonatomic, strong) id<MTLDepthStencilState> depthState;
@property(nonatomic) int log;
@property(nonatomic) uint64_t frames, animationFrames, scenes;
@property(nonatomic) double gpuSeconds;
@property(nonatomic) uint64_t cpuBlits, cpuBlitNS;
@property(nonatomic) struct OrbMask maskScratch;
@property(nonatomic, strong) id<MTLBuffer> ribbonPixels;
@property(nonatomic) struct FrameSpec ribbonFrame;
@property(nonatomic) bool ribbonReady;
@property(nonatomic) uint64_t ribbonFrames;
@end

@implementation AOSGraphics
- (void)dealloc {
    free(_maskScratch.rows);
    free(_maskScratch.runs);
}
@end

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
        input + stride * height > size) return false;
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
    MTLTextureDescriptor *descriptor = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
                                                                                         width:width height:height mipmapped:NO];
    descriptor.storageMode = MTLStorageModePrivate;
    descriptor.usage = MTLTextureUsageRenderTarget;
    id<MTLTexture> color = [graphics.device newTextureWithDescriptor:descriptor];
    descriptor.pixelFormat = MTLPixelFormatDepth32Float;
    id<MTLTexture> depth = [graphics.device newTextureWithDescriptor:descriptor];
    if (!color || !depth) return false;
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
    if (!encoder) return false;
    [encoder setRenderPipelineState:graphics.scenePipeline];
    [encoder setDepthStencilState:graphics.depthState];
    [encoder setVertexBuffer:storage offset:0 atIndex:0];
    [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:count];
    [encoder endEncoding];
    id<MTLBlitCommandEncoder> copy = [command blitCommandEncoder];
    if (!copy) return false;
    [copy copyFromTexture:color sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0)
                sourceSize:MTLSizeMake(width, height, 1) toBuffer:storage destinationOffset:input
    destinationBytesPerRow:stride destinationBytesPerImage:stride * height];
    [copy endEncoding];
    if (!finish(graphics, command)) return false;
    graphics.scenes++;
    return true;
}

static bool render(AOSGraphics *graphics, const struct GraphicsRequest *request,
                   void *memory, size_t size, size_t allocation) {
    graphics.ribbonReady = false;
    if (size > allocation) return false;
    id<MTLBuffer> storage = [graphics.device newBufferWithBytesNoCopy:memory length:allocation
                                                              options:MTLResourceStorageModeShared deallocator:nil];
    if (!storage) return false;
    if (request->op == GFX_SCENE) return render_scene(graphics, request, storage, size);
    const struct FrameSpec *f = &request->frame;
    bool raster = request->op == GFX_ORB_RASTER;
    bool tile = request->op == GFX_UI_TILE;
    if ((request->op != GFX_COMPOSE && !raster && !tile) || request->count ||
        !graphics_extent(f->sw, f->sh) || !graphics_extent(f->dw, f->dh) || !graphics_region(f) ||
        !graphics_layer_range(f) || f->bar_height >= f->sh || (f->rotation % 90) || f->rotation >= 360 ||
        (graphics_layer_start(f->layer_rgba) && !tile) || graphics_warmth(f->layer_rgba) > 100 ||
        graphics_color_filter(f->layer_rgba) >= COLOR_FILTER_COUNT ||
        !channel_valid(f->format.red) || !channel_valid(f->format.green) ||
        !channel_valid(f->format.blue) || !channel_valid(f->format.alpha)) return false;

    struct GraphicsConstants args = {.frame = *f};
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
    args.inputWords = (uint32_t)(source + f->layer_pixels);
    if ((args.inputWords + pixels) * sizeof(uint32_t) > size) return false;

    bool fineRibbon = raster && (f->orb.level & ORB_RIBBON);
    if (fineRibbon) {
        size_t bytes = (size_t)f->w * f->h * sizeof(uint32_t);
        if (!graphics.ribbonPixels || graphics.ribbonPixels.length < bytes) {
            graphics.ribbonPixels = [graphics.device newBufferWithLength:bytes options:MTLResourceStorageModeShared];
        }
        fineRibbon = graphics.ribbonPixels != nil;
    }
    id<MTLCommandBuffer> command = [graphics.queue commandBuffer];
    id<MTLComputeCommandEncoder> encoder = [command computeCommandEncoder];
    if (!encoder) return false;
    [encoder setComputePipelineState:graphics.pipeline];
    [encoder setBuffer:storage offset:0 atIndex:0];
    [encoder setBuffer:fineRibbon ? graphics.ribbonPixels : storage offset:0 atIndex:2];
    MTLSize group = MTLSizeMake(8, 8, 1);
    args.pass = raster ? 1 : 0;
    [encoder setBytes:&args length:sizeof args atIndex:1];
    [encoder dispatchThreads:MTLSizeMake(raster ? args.raster.grid.w : f->w,
                                         raster ? args.raster.grid.h : f->h, 1) threadsPerThreadgroup:group];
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
        [encoder dispatchThreads:MTLSizeMake(f->w, f->h, 1) threadsPerThreadgroup:group];
    }
    [encoder endEncoding];
    if (!finish(graphics, command)) return false;
    if (fineRibbon) {
        graphics.ribbonFrame = *f;
        graphics.ribbonReady = true;
    }
    if (raster || f->orb.span) graphics.animationFrames++;
    return true;
}

static PyObject *compose(PyObject *capsule, PyObject *arguments) {
    AOSGraphics *graphics = (__bridge AOSGraphics *)PyCapsule_GetPointer(capsule, "AgenticOS.MetalComposition");
    if (!graphics) return NULL;
    const char *packet;
    Py_ssize_t length;
    unsigned long long address, size, allocation;
    if (!PyArg_ParseTuple(arguments, "y#KKK", &packet, &length, &address, &size, &allocation)) return NULL;
    if (length != sizeof(struct GraphicsRequest) || !address) Py_RETURN_FALSE;
    struct GraphicsRequest request;
    memcpy(&request, packet, sizeof request);
    bool success;
    @autoreleasepool {
        success = render(graphics, &request, (void *)(uintptr_t)address, (size_t)size, (size_t)allocation);
    }
    if (!success) dprintf(graphics.log, "ipad_metal_composition_error op=%u count=%u\n", request.op, request.count);
    return PyBool_FromLong(success);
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

static PyObject *compare_damage(PyObject *unused, PyObject *arguments) {
    unsigned long long resolver, engine, historyAddress, frameAddress, screenAddress, regionsAddress,
                       sourceAddress, revision;
    if (!PyArg_ParseTuple(arguments, "KKKKKKKK", &resolver, &engine, &historyAddress, &frameAddress,
                          &screenAddress, &regionsAddress, &sourceAddress, &revision)) return NULL;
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
        frame.bar_height >= frame.sh || frame.layer_pixels || history.layer || history.count ||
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

    uint32_t *guestHistory = history.screen;
    history.screen = previous;
    // 無外部圖層時，圖層像素與 LayerUpdate 均不會被讀取。
    struct Region area = graphics_damage_with_layer_update(&history, &frame, screen, NULL,
        regionsView ? &regions : NULL, sourceView ? &source : NULL, revision, (struct LayerUpdate){0});
    history.screen = guestHistory;
    memcpy(historyView, &history, sizeof history);
    if (regionsView) memcpy(regionsView, &regions, sizeof regions);
    uint64_t result[2];
    _Static_assert(sizeof result == sizeof area, "Linux AArch64 Region return ABI");
    memcpy(result, &area, sizeof result);
    return Py_BuildValue("(KK)", (unsigned long long)result[0], (unsigned long long)result[1]);
}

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

PyObject *aos_ipad_graphics(int log) {
    const char *software = getenv("AGENTICOS_SOFTWARE_GRAPHICS");
    if (software && !strcmp(software, "1")) Py_RETURN_NONE;
    @autoreleasepool {
        AOSGraphics *graphics = [AOSGraphics new];
        graphics.log = log;
        graphics.device = MTLCreateSystemDefaultDevice();
        id<MTLFunction> shader = [[graphics.device newDefaultLibrary] newFunctionWithName:@"compose_agenticos"];
        if (!shader) Py_RETURN_NONE;
        graphics.pipeline = [graphics.device newComputePipelineStateWithFunction:shader error:NULL];
        graphics.queue = [graphics.device newCommandQueue];
        if (!graphics.pipeline || !graphics.queue) Py_RETURN_NONE;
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
        PyObject *callbacks = callable && blitter && damage && mask ? PyTuple_Pack(4, callable, blitter, damage, mask) : NULL;
        Py_XDECREF(callable);
        Py_XDECREF(blitter);
        Py_XDECREF(damage);
        Py_XDECREF(mask);
        Py_DECREF(capsule);
        return callbacks;
    }
}

void aos_ipad_graphics_report(PyObject *callbacks) {
    if (!PyTuple_Check(callbacks) || !PyTuple_Size(callbacks)) return;
    PyObject *composeCallback = PyTuple_GET_ITEM(callbacks, 0);
    PyObject *capsule = PyCFunction_GetSelf(composeCallback);
    AOSGraphics *graphics = capsule
        ? (__bridge AOSGraphics *)PyCapsule_GetPointer(capsule, "AgenticOS.MetalComposition") : nil;
    if (!graphics) return;
    dprintf(graphics.log, "ipad_metal_composition frames=%llu animation_frames=%llu scenes=%llu gpu_ms=%.3f\n",
            (unsigned long long)graphics.frames, (unsigned long long)graphics.animationFrames,
            (unsigned long long)graphics.scenes, graphics.gpuSeconds * 1000);
    dprintf(graphics.log, "ipad_native_orb_blit frames=%llu ribbon_frames=%llu cpu_ms=%.3f\n",
            (unsigned long long)graphics.cpuBlits, (unsigned long long)graphics.ribbonFrames,
            graphics.cpuBlitNS / 1000000.0);
}
