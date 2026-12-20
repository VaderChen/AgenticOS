#!/bin/sh
# 以完整同步作為參照，驗證輸出相依、跨遮罩邊界、縮容及清空。
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/agenticos-effects.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
xcrun -sdk macosx metal -c Native/iPadGraphics.metal -o "$work/effects.air"
xcrun -sdk macosx metallib "$work/effects.air" -o "$work/default.metallib"
cat >"$work/main.m" <<'OBJC'
#import "iPadGraphics.m"
#include <assert.h>

static NSData *draw(AOSGraphics *g, unsigned fill) {
    size_t size = 4*g.effectOutputs;
    id<MTLBuffer> result = [g.device newBufferWithLength:size options:MTLResourceStorageModeShared];
    id<MTLCommandBuffer> command = [g.queue commandBuffer];
    id<MTLBlitCommandEncoder> clear = [command blitCommandEncoder];
    [clear fillBuffer:g.effectPixels range:NSMakeRange(0,size) value:fill];
    [clear endEncoding];
    assert(encode_video_effects(g,command));
    id<MTLBlitCommandEncoder> copy = [command blitCommandEncoder];
    [copy copyFromBuffer:g.effectPixels sourceOffset:0 toBuffer:result destinationOffset:0 size:size];
    [copy endEncoding];
    [command commit];
    [command waitUntilCompleted];
    assert(command.status == MTLCommandBufferStatusCompleted);
    return [NSData dataWithBytes:result.contents length:size];
}

static void compare(AOSGraphics *g, id<MTLBuffer> storage, unsigned mode) {
    const unsigned count=GFX_VIDEO_EFFECT_MAX;
    struct GraphicsVideoEffect *ops = storage.contents;
    uint32_t *input = (uint32_t *)(ops+count);
    unsigned words=0, outputs=0, barriers=0;
    for (unsigned i=0; i<count; ++i) {
        const bool glass = i%3==1;
        const unsigned w=17+i%17, h=13+i%7;
        ops[i]=(struct GraphicsVideoEffect){.kind=glass ? GFX_VIDEO_GLASS : GFX_VIDEO_BLEND,
            .input=words,.output=outputs,.w=w,.h=h,.color=0x4268ff,.opacity=72,.refract=i%2};
        unsigned span=glass ? ((w+7)/8+3)*((h+7)/8+3) : w*2;
        for (unsigned j=0; j<span; j++) {
            // 混色色碼也可能恰好符合效果標記，不能誤判為讀取相依。
            input[words+j]=!glass && (j&1) ? GFX_VIDEO_EFFECT_TAG : 0xfe000000u+(j%16);
        }
        if (i && (mode==1 || (mode==2 && i%4==0))) {
            input[words]=GFX_VIDEO_EFFECT_TAG+outputs-1;
            ++barriers;
        } else if (mode==2 && i>4) {
            input[words]=GFX_VIDEO_EFFECT_TAG;
        }
        words+=span;
        outputs+=glass ? w*h : w;
    }
    struct GraphicsRequest request={.count=count,.frame={.sw=words,.sh=outputs}};
    assert(video_effects(g,&request,storage,storage.length));
    uint64_t before=g.effectSyncs;
    NSData *pixels=draw(g,0x11);
    assert(g.effectSyncs-before==barriers);
    for (unsigned i=1; i<count; ++i) g->effectBarriers[i/64] |= UINT64_C(1)<<(i%64);
    assert([pixels isEqualToData:draw(g,0xee)]);
    printf("模式 %u，%u 道效果，%u 次同步，%u 個像素相同\n",mode,count,barriers,outputs);
}

// 同尺寸切換時，既有畫格仍可能是播放器的比較基準或短動畫快取。
static void check_wallpaper(AOSGraphics *g) {
    g.wallpaperMailbox=[AOSWallpaperMailbox new];
    void *box=(__bridge void *)g.wallpaperMailbox;
    uint32_t stream=aos_wallpaper_begin(box);
    id<MTLBuffer> original=[g.device newBufferWithLength:64 options:MTLResourceStorageModeShared];
    id<MTLBuffer> patch=[g.device newBufferWithLength:64 options:MTLResourceStorageModeShared];
    memset(original.contents,0x33,64);
    memset(patch.contents,0x66,64);
    NSData *saved=[NSData dataWithBytes:original.contents length:64];
    struct GraphicsRequest share={.frame={.sw=4,.sh=4}};
    struct GraphicsRequest update={.frame={.sw=4,.sh=4,.x=3,.w=5}};
    share.frame.x=aos_wallpaper_offer(box,stream,(__bridge void *)original);
    assert(!aos_wallpaper_accepted(box,stream,share.frame.x));
    assert(share_wallpaper(g,&share));
    assert(aos_wallpaper_accepted(box,stream,share.frame.x));
    assert(!share_wallpaper(g,&share) && g.wallpaperPixels==original);
    assert(upload_wallpaper(g,&update,patch,20));
    assert(!memcmp(original.contents,saved.bytes,64));
    id<MTLBuffer> owned=g.wallpaperPixels;
    assert(owned!=original);
    for (unsigned i=0;i<16;++i)
        assert(((uint32_t *)owned.contents)[i]==(i>=3 && i<8 ? 0x66666666u : 0x33333333u));
    update.frame.x=0;
    update.frame.w=16;
    assert(upload_wallpaper(g,&update,patch,64) && g.wallpaperPixels==owned);
    uint32_t first=share.frame.x;
    share.frame.x=aos_wallpaper_offer(box,stream,(__bridge void *)original);
    assert(!aos_wallpaper_accepted(box,stream,first));
    assert(share_wallpaper(g,&share) && upload_wallpaper(g,&update,patch,64));
    assert(!memcmp(original.contents,saved.bytes,64) && !memcmp(g.wallpaperPixels.contents,patch.contents,64));

    id<MTLBuffer> video=[g.device newBufferWithLength:64 options:MTLResourceStorageModePrivate];
    share.frame.x=aos_wallpaper_offer(box,stream,(__bridge void *)video);
    assert(share_wallpaper(g,&share) && g.wallpaperPixels==video);
    update.frame.w=1;
    assert(!upload_wallpaper(g,&update,patch,4) && g.wallpaperPixels==video);
    g.pipeline=desktop_compute_pipeline(g.device,@"compose_agenticos");
    struct GraphicsRequest theme={.frame={.sw=1,.sh=1,.w=4,.h=4,.dw=4,.dh=4,.layer_rgba=GFX_THEME_WALLPAPER}};
    assert(g.pipeline && share_wallpaper(g,&theme) && g.wallpaperPixels!=video);
    owned=g.wallpaperPixels;
    assert(share_wallpaper(g,&theme) && g.wallpaperPixels==owned);
    share.frame.x=aos_wallpaper_offer(box,stream,(__bridge void *)patch);
    share.frame.sw=5;
    assert(!share_wallpaper(g,&share) && !aos_wallpaper_accepted(box,stream,share.frame.x));
    assert(g.wallpaperPixels==owned);
    share.frame.sw=4;
    share.frame.x=aos_wallpaper_offer(box,stream,(__bridge void *)original);
    uint32_t next=aos_wallpaper_begin(box);
    assert(!share_wallpaper(g,&share) && !aos_wallpaper_offer(box,stream,(__bridge void *)original));
    aos_wallpaper_end(box,stream);
    share.frame.x=aos_wallpaper_offer(box,next,(__bridge void *)original);
    assert(share_wallpaper(g,&share) && aos_wallpaper_accepted(box,next,share.frame.x));
    assert(!aos_wallpaper_accepted(box,stream,share.frame.x));
    aos_wallpaper_end(box,next);
    assert(!aos_wallpaper_accepted(box,next,share.frame.x));
    release_wallpaper(g);
    assert(!g.wallpaperBorrowed && !g.wallpaperPixels);
    puts("共享畫格切換至部分上傳、完整上傳及主題繪製，原始像素與緩衝區隔離通過");
}

int main(void) { @autoreleasepool {
    AOSGraphics *g=[AOSGraphics new];
    g.device=MTLCreateSystemDefaultDevice();
    g.queue=[g.device newCommandQueue];
    g.videoGlass=desktop_compute_pipeline(g.device,@"compose_agenticos_video_glass");
    g.videoBlend=desktop_compute_pipeline(g.device,@"compose_agenticos_video_blend");
    check_wallpaper(g);
    g.wallpaperWidth=g.wallpaperHeight=4;
    g.wallpaperPixels=[g.device newBufferWithLength:64 options:MTLResourceStorageModeShared];
    assert(g.videoGlass && g.videoBlend && g.wallpaperPixels);
    for (unsigned i=0; i<16; i++) ((uint32_t *)g.wallpaperPixels.contents)[i]=i*0x112233u;
    unsigned n=1u<<20;
    id<MTLBuffer> storage=[g.device newBufferWithLength:8*n+sizeof(struct GraphicsVideoEffect)
                                             options:MTLResourceStorageModeShared];
    assert(storage);
    struct GraphicsVideoEffect *op=storage.contents;
    *op=(struct GraphicsVideoEffect){.kind=GFX_VIDEO_BLEND,.w=n};
    struct GraphicsRequest req={.count=1,.frame={.sw=2*n,.sh=n}};
    assert(video_effects(g,&req,storage,storage.length));
    NSUInteger peak=g.effectPixels.allocatedSize+g.effectInputs.allocatedSize;
    id<MTLBuffer> old=g.effectInputs;
    --op->w;
    assert(!video_effects(g,&req,storage,storage.length) && g.effectInputs==old && g.effectOutputs==n);
    req.frame.sw-=2; --req.frame.sh;
    assert(video_effects(g,&req,storage,storage.length) && g.effectInputs==old);
    old=nil;
    for (unsigned mode=0;mode<3;mode++) compare(g,storage,mode);
    NSUInteger small=g.effectPixels.allocatedSize+g.effectInputs.allocatedSize;
    assert(small < peak/4);
    req=(struct GraphicsRequest){0};
    assert(video_effects(g,&req,storage,0));
    assert(!g.effectPixels && !g.effectInputs && !g.effectPlan && !g.effectOutputs && !g.effectsDirty);
    printf("%s 特效緩衝區配置 %lu → %lu → 0 位元組\n",g.device.name.UTF8String,
           (unsigned long)peak,(unsigned long)small);
} }
OBJC
frameworks="$(xcode-select -p)/Library/Frameworks"
xcrun clang -INative -O2 -fobjc-arc -F"$frameworks" -I"$frameworks/Python3.framework/Headers" \
    -framework Foundation -framework Metal -Wl,-dead_strip "$work/main.m" -o "$work/check"
"$work/check"
