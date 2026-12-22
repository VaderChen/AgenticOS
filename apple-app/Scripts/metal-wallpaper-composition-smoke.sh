#!/bin/sh
# 交替測量原尺寸桌布合成與一般合成。標準輸出是 CSV，裝置與驗證結果寫至標準錯誤。
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/agenticos-wallpaper-compose.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
xcrun -sdk macosx metal -c Native/iPadGraphics.metal -o "$work/desktop.air"
xcrun -sdk macosx metallib "$work/desktop.air" -o "$work/default.metallib"
cat >"$work/main.m" <<'OBJC'
// 在同一個裝置上以一般合成為對照。檢查輸入、整塊輸出與面板更新範圍外的內容。
#import "iPadGraphics.m"
#include <assert.h>
#include "../../linux/graphics/pixels.h"

static void compare(AOSGraphics *g, unsigned w, unsigned h, struct Region area, unsigned rotation,
                    unsigned scale, bool direct, unsigned style, bool exact, bool effects, bool measure) {
    const unsigned ww = MIN(w, 640u), wh = MIN(h, 360u), count = ww * wh;
    struct GraphicsRequest req = {.op=direct ? GFX_DMA_PANEL : GFX_DMA_COMPOSE, .frame={
        .sw=w, .sh=h, .dw=w, .dh=h, .rotation=rotation,
        .x=area.x, .y=area.y, .w=area.w, .h=area.h,
        .bar_height=MIN(31u,h-1u), .layer_pixels=count, .format={264,136,8,0},
        .layer_rgba=graphics_color_flags(style%4,style>=4 ? 63 : 0) | (exact ? GFX_EXACT_SOURCE : 0)}};
    struct FrameSpec *f=&req.frame;
    if (scale==1) { f->dw+=13; f->dh+=5; }
    if (scale==2) { f->dw=w*3/2; f->dh=h*3/2; }
    if (rotation==90 || rotation==270) {
        unsigned tmp=f->dw; f->dw=f->dh; f->dh=tmp;
        f->x=area.y; f->y=area.x; f->w=area.h; f->h=area.w;
    }
    if (!direct && style==2) f->format=(struct PixelFormat){181,86,5,0};
    if (!direct && style==3) f->format=(struct PixelFormat){8,136,264,392};
    if (!direct && style==4) {
        f->format.alpha=392;
        f->layer_rgba=exact ? GFX_EXACT_SOURCE : 0;
    }
    struct Region tile=graphics_source_tile(f);
    size_t src=tile.w*tile.h;
    size_t dst=direct ? f->dw*f->dh : area.w*area.h;
    const size_t tail=64, bytes=(src+(direct ? 0 : dst))*4;
    g.wallpaperWidth=ww;
    g.wallpaperHeight=wh;
    g.effectOutputs=effects ? 157 : 0;
    id<MTLBuffer> storage=[g.device newBufferWithLength:bytes+tail*4 options:MTLResourceStorageModeShared];
    id<MTLBuffer> panel=direct ? [g.device newBufferWithLength:(dst+tail)*4 options:MTLResourceStorageModeShared] : nil;
    uint32_t *pixels=storage.contents,*out=direct ? panel.contents : pixels+src;
    assert(pixels && out);
    for (unsigned i=0;i<src;++i) {
        unsigned x=i%tile.w+tile.x, y=i/tile.w+tile.y;
        unsigned index=(y*wh/h)*ww + x*ww/w;
        uint32_t rgb=(i*127993u)&0xffffffu;
        if (y<f->bar_height) pixels[i]=rgb|((i%4+1)*63u<<24);
        else if (x<w/5 && y<h*3/4) pixels[i]=rgb;
        else if (effects && (x/32u)%7==0) pixels[i]=GFX_VIDEO_EFFECT_TAG+i%157;
        else pixels[i]=GFX_LAYER_TAG+index;
    }
    const uint32_t edge[]={GFX_LAYER_TAG,GFX_LAYER_TAG+count-1,GFX_LAYER_TAG+count,
        GFX_VIDEO_EFFECT_TAG,GFX_VIDEO_EFFECT_TAG+156,GFX_VIDEO_EFFECT_TAG+157,0xffffffffu,0,0x81234567u};
    if (src>=16) memcpy(pixels+src-16,edge,sizeof edge);
    NSData *input=[NSData dataWithBytes:pixels length:src*4];
    memset(pixels+src,0x53,bytes-src*4+tail*4);
    memset(out,0x53,(dst+tail)*4);
    id<MTLComputePipelineState> native=g.nativeWallpaper;
    id<MTLComputePipelineState> scaled=g.panelScale;
    g.nativeWallpaper=nil;
    g.panelScale=nil;
    uint64_t hits=g.nativeWallpapers, enlarged=g.scaledPanels;
    assert(render(g,&req,storage,bytes,panel,NULL));
    assert(g.nativeWallpapers==hits && g.scaledPanels==enlarged);
    NSData *reference=[NSData dataWithBytes:out length:dst*4];
    memset(out,0x53,dst*4);
    g.nativeWallpaper=native;
    g.panelScale=scaled;
    assert(render(g,&req,storage,bytes,panel,NULL));
    assert(g.nativeWallpapers-hits==(scale==0));
    assert(g.scaledPanels-enlarged==(direct && scale==2));
    assert(!memcmp(pixels,input.bytes,src*4));
    assert(!memcmp(out,reference.bytes,dst*4));
    for(unsigned i=0;i<tail;++i) {
        assert(out[dst+i]==0x53535353u && pixels[bytes/4+i]==0x53535353u);
    }
    if (direct) for (unsigned i=0;i<dst;++i) {
        unsigned x=i%f->dw,y=i/f->dw;
        if(x<f->x || y<f->y || x>=f->x+f->w || y>=f->y+f->h) assert(out[i]==0x53535353u);
    }
    if (!measure) return;
    for (int round=-4;round<31;round++) {
        double elapsed[2];
        for(unsigned j=0;j<2;++j) @autoreleasepool {
            unsigned path=j^(round&1);
            g.nativeWallpaper=path ? native : nil;
            double start=g.gpuSeconds;
            assert(render(g,&req,storage,bytes,panel,NULL));
            elapsed[path]=(g.gpuSeconds-start)*1e6;
        }
        if (round>=0) printf("%ux%u,%u,%u,%d,%.3f,%.3f\n",w,h,direct,style,round+1,elapsed[0],elapsed[1]);
    }
    g.nativeWallpaper=native;
}

int main(void) { @autoreleasepool {
    AOSGraphics *g=[AOSGraphics new];
    g.device=MTLCreateSystemDefaultDevice();
    g.queue=[g.device newCommandQueue];
    g.pipeline=desktop_compute_pipeline(g.device,@"compose_agenticos");
    g.panelScale=desktop_compute_pipeline(g.device,@"compose_agenticos_panel");
    assert(g.panelScale && g.panelScale.maxTotalThreadsPerThreadgroup>=256);
    g.nativeWallpaper=desktop_compute_pipeline(g.device,@"compose_agenticos_wallpaper_native");
    assert(g.queue && g.pipeline && g.nativeWallpaper && g.nativeWallpaper.maxTotalThreadsPerThreadgroup>=128);
    g.wallpaperPixels=[g.device newBufferWithLength:640*360*4 options:MTLResourceStorageModeShared];
    g.effectPixels=[g.device newBufferWithLength:157*4 options:MTLResourceStorageModeShared];
    assert(g.wallpaperPixels && g.effectPixels);
    for (unsigned i=0;i<640*360;++i) ((uint32_t *)g.wallpaperPixels.contents)[i]=i*3996509u;
    for (unsigned i=0;i<157;++i) ((uint32_t *)g.effectPixels.contents)[i]=i*191919u+0xff122343u;
    for (unsigned direct=0;direct<2;++direct)
        for (unsigned style=0;style<8;++style)
            for (unsigned exact=0;exact<2;++exact)
                for (unsigned effects=0;effects<2;++effects) @autoreleasepool {
                    struct Region areas[]={{0,0,701,413},{7,3,611,23},{600,321,101,92},{700,412,1,1},{1,0,37,316}};
                    for (unsigned i=0;i<sizeof areas/sizeof *areas;++i)
                        compare(g,701,413,areas[i],0,false,direct,style,exact,effects,false);
                    for (unsigned r=0;r<360;r+=90) {
                        compare(g,701,413,areas[1],r,1,direct,style,exact,effects,false);
                        if (!r) continue;
                        for (unsigned i=0;i<sizeof areas/sizeof *areas;++i)
                            compare(g,701,413,areas[i],r,0,direct,style,exact,effects,false);
                        compare(g,701,413,(struct Region){7,3,1044,616},r,2,direct,style,exact,effects,false);
                    }
                }
    assert(g.rotatedNative==960 && g.rotatedScaled==96);
    fprintf(stderr,"%s，原尺寸 %llu 組，縮放 %llu 組，像素及邊界一致。\n",
            g.device.name.UTF8String,(unsigned long long)g.nativeWallpapers,
            (unsigned long long)(g.wallpaperCompositions/2-g.nativeWallpapers));
    puts("尺寸,直寫,濾鏡,輪次,一般微秒,原尺寸微秒");
    const unsigned sizes[][2]={{1280,720},{1920,1080},{3840,2160}};
    for(unsigned i=0;i<3;++i) for(unsigned j=0;j<3;++j) @autoreleasepool {
        unsigned w=sizes[i][0], h=sizes[i][1];
        compare(g,w,h,(struct Region){0,0,w,h},0,false,j!=2,j==1 ? 5 : 0,true,true,true);
    }
} }
OBJC
frameworks="$(xcode-select -p)/Library/Frameworks"
xcrun clang -O2 -c ../linux/graphics/damage.c -o "$work/damage.o"
xcrun clang -INative -O2 -fobjc-arc -F"$frameworks" -I"$frameworks/Python3.framework/Headers" \
    -framework Foundation -framework Metal -Wl,-dead_strip "$work/main.m" "$work/damage.o" \
    ../linux/graphics/orb-raster.c -o "$work/check"
"$work/check"
