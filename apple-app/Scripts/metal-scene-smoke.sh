#!/bin/sh
# 用正式場景路徑逐像素核對深度遮擋、附件重用、記憶體回收和尺寸切換。
set -eu
app=${1:-}
if [ -n "$app" ]; then app=$(cd "$app" && pwd); fi
cd "$(dirname "$0")/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/agenticos-scene.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
if [ -n "$app" ]; then
    cp "$app/Contents/Resources/default.metallib" "$work/default.metallib"
else
    xcrun -sdk macosx metal -c Native/iPadGraphics.metal -o "$work/scene.air"
    xcrun -sdk macosx metallib "$work/scene.air" -o "$work/default.metallib"
fi
cat >"$work/main.m" <<'OBJC'
#import "iPadGraphics.m"
#include <assert.h>

// 不等待計時器，將各類暫存的期限分開移到下一幀之前。
static void check_scratch(AOSGraphics *g) {
    g.pipeline = desktop_compute_pipeline(g.device, @"compose_agenticos");
    assert(g.pipeline);
    g.ribbonGroupRows = MIN((NSUInteger)16, g.pipeline.maxTotalThreadsPerThreadgroup / 8);
    struct GraphicsRequest scene = {.op=GFX_SCENE, .count=3, .frame={.dw=1921,.dh=1080}};
    struct GraphicsRequest ribbon = {.op=GFX_ORB_RASTER,
        .frame={.sw=640,.sh=360,.dw=640,.dh=360,.w=640,.h=360,.format={264,136,8,0},
                .orb={.cx=320,.cy=180,.span=310,.level=ORB_RIBBON|89,.tick=63,
                      .left=0xf08010,.middle=0x20acce,.right=0x6633ff}}};
    struct GraphicsRequest ui = {.op=GFX_COMPOSE,
        .frame={.sw=16,.sh=16,.dw=16,.dh=16,.w=16,.h=16,.format={264,136,8,0}}};
    struct Vertex v[]={{-1,-1,.5,{51,0,0,255}},{3,-1,.5,{51,0,0,255}},{-1,3,.5,{51,0,0,255}}};
    size_t bytes = 1921*1080*4 + sizeof v;
    id<MTLBuffer> storage = [g.device newBufferWithLength:bytes options:MTLResourceStorageModeShared];
    assert(storage);
    // 桌布是下一幀的資料來源，不應被當作暫存回收。
    id<MTLBuffer> wallpaper = [g.device newBufferWithLength:4096 options:MTLResourceStorageModeShared];
    assert(wallpaper);
    g.wallpaperPixels = wallpaper;
    [g trimScratchAt:UINT64_MAX];
    uint64_t scenes = g.sceneTrims, ribbons = g.ribbonTrims, masks = g.maskTrims;
    NSData *reference = nil;
    for (unsigned i=0; i<2; ++i) @autoreleasepool {
        memcpy(storage.contents,v,sizeof v);
        assert(render(g,&scene,storage,bytes,nil,NULL) && g.sceneDepth && g.sceneDeadline);
        uint32_t *out = (uint32_t *)((uint8_t *)storage.contents + sizeof v);
        for (unsigned p=0; p<1921*1080; ++p) assert(out[p] == 0xff000033);
        for (unsigned p=0; p<640*360; ++p) ((uint32_t *)storage.contents)[p] = GFX_ORB_PIXEL;
        assert(render(g,&ribbon,storage,bytes,nil,NULL) && g.ribbonReady && g.ribbonDeadline);
        assert(g.ribbonPixels && g.sceneDepth);
        NSData *pixels = [NSData dataWithBytes:g.ribbonPixels.contents length:640*360*4];
        if (reference) assert([pixels isEqualToData:reference]);
        else reference = pixels;
        [g trimScratchAt:MIN(g.sceneDeadline,g.ribbonDeadline)-1];
        assert(g.sceneDepth && g.ribbonReady && g.ribbonPixels);
        // 一般介面更新必須能回收已到期的場景，光帶緩衝區仍可重用。
        g.sceneDeadline = 1;
        g.ribbonDeadline = UINT64_MAX;
        assert(render(g,&ui,storage,bytes,nil,NULL));
        assert(!g.sceneDepth && !g.sceneColor && !g.sceneVertices && !g.sceneDeadline);
        assert(!g.ribbonReady && g.ribbonPixels && g.wallpaperPixels == wallpaper);
        unsigned map[640];
        for (unsigned p=0; p<640; ++p) map[p]=p;
        struct OrbMask mask = {0};
        assert(graphics_orb_mask(&mask,&ribbon.frame,storage.contents,map,map) && mask.count);
        g.maskScratch = mask;
        g.maskDeadline = 1;
        g.ribbonDeadline = 1;
        assert(render(g,&ui,storage,bytes,nil,NULL));
        assert(!g.ribbonPixels && !g.ribbonDeadline && !g.maskDeadline);
        assert(!g.maskScratch.rows && !g.maskScratch.runs && !g.maskScratch.capacity && !g.maskScratch.height);
        [g trimScratchAt:UINT64_MAX];
        assert(g.sceneTrims == scenes+i+1 && g.ribbonTrims == ribbons+i+1 && g.maskTrims == masks+i+1);
        assert(g.wallpaperPixels == wallpaper);
    }
    puts("場景、光帶與遮罩獨立回收，桌布保留，重建後逐像素一致。");
}

int main(void) {
    @autoreleasepool {
        AOSGraphics *g = [AOSGraphics new];
        g.device = MTLCreateSystemDefaultDevice();
        g.queue = [g.device newCommandQueue];
        assert(g.queue);
        unsigned sizes[][2] = {{64,48},{64,49},{129,49},{1920,1080},{64,48}};
        unsigned reused = 0, directFrames = 0;
        uint64_t directBytes = 0;
        NSUInteger alignment = [g.device minimumLinearTextureAlignmentForPixelFormat:MTLPixelFormatRGBA8Unorm];
        for (int i=0; i<5; i++) @autoreleasepool {
            unsigned w=sizes[i][0], h=sizes[i][1];
            struct GraphicsRequest request = {.op=GFX_SCENE, .count=6, .frame={.dw=w, .dh=h}};
            // 兩個覆蓋全畫面的三角形，先畫近處，下一幀改變深度與顏色。
            struct Vertex v[]={
                {-1,-1,.1,{0}}, {3,-1,.1,{0}}, {-1,3,.1,{0}},
                {-1,-1,.9,{0}}, {3,-1,.9,{0}}, {-1,3,.9,{0}}};
            size_t bytes=sizeof(v)+4*w*h;
            bool direct = [g.device supportsFamily:MTLGPUFamilyApple1] && alignment &&
                sizeof(v)%alignment==0 && (4*w)%alignment==0;
            id<MTLBuffer> storage=[g.device newBufferWithLength:bytes options:MTLResourceStorageModeShared];
            assert(storage && !render_scene(g,&request,storage,bytes-1));
            id<MTLTexture> color=nil, depth=nil;
            for (int frame=0; frame<12; frame++) @autoreleasepool {
                uint8_t tint=20+frame;
                for(int n=0;n<6;n++) {
                    v[n].z=n<3 ? .1f+.03f*frame : .9f;
                    v[n].color[0]=n<3 ? tint : 255;
                    v[n].color[3]=255;
                }
                memcpy(storage.contents,v,sizeof(v));
                // 最後一組也驗證無晶片內深度支援時的私有附件。
                if(i==4 && frame==1) {
                    MTLTextureDescriptor *desc=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatDepth32Float
                        width:w height:h mipmapped:NO];
                    desc.storageMode=MTLStorageModePrivate;
                    desc.usage=MTLTextureUsageRenderTarget;
                    depth=[g.device newTextureWithDescriptor:desc];
                    assert(depth);
                    g.sceneDepth=depth;
                }
                if(frame==5 && i==4) [depth setPurgeableState:MTLPurgeableStateEmpty];
                if(frame==5) [color setPurgeableState:MTLPurgeableStateEmpty];
                assert(render_scene(g,&request,storage,bytes));
                if(!frame) {
                    color=g.sceneColor; depth=g.sceneDepth;
                    assert(depth.width==w && depth.height==h);
                    if(direct) assert(!color);
                    else assert(color.width==w && color.height==h);
                    if([g.device supportsFamily:MTLGPUFamilyApple1]) assert(depth.storageMode==MTLStorageModeMemoryless);
                } else {
                    assert(color==g.sceneColor && depth==g.sceneDepth);
                    if(i!=4 || frame!=1) reused++;
                }
                if(direct) { directFrames++; directBytes+=(uint64_t)4*w*h; }
                assert(!memcmp(storage.contents,v,sizeof(v)));
                assert(!g.sceneVertices);
                uint32_t *out=(uint32_t *)((char *)storage.contents+sizeof(v));
                for(unsigned k=0;k<w*h;k++) assert(out[k]==(0xff000000u|tint));
            }
        }
        assert(g.scenes==60 && reused==54);
        assert(g.directScenes==directFrames && g.directSceneBytes==directBytes);
        // 同尺寸更換傳輸區、頂點數與偏移，確認畫面、頂點及輸出後方哨兵。
        id<MTLBuffer> scratch=nil;
        for(unsigned i=0;i<6;i++) @autoreleasepool {
            unsigned counts[]={3,255,258,GFX_MAX_VERTICES,258,6};
            unsigned n=counts[i], w=128, h=72;
            size_t offset=n*sizeof(struct Vertex), bytes=offset+4*w*h;
            struct GraphicsRequest request={.op=GFX_SCENE,.count=n,.frame={.dw=w,.dh=h}};
            id<MTLBuffer> buf=[g.device newBufferWithLength:bytes+16 options:MTLResourceStorageModeShared];
            memset(buf.contents,0,bytes+16);
            struct Vertex *v=buf.contents;
            uint8_t tint=71+i;
            v[n-3]=(struct Vertex){-1,-1,.5,{tint,0,0,255}};
            v[n-2]=(struct Vertex){3,-1,.5,{tint,0,0,255}};
            v[n-1]=(struct Vertex){-1,3,.5,{tint,0,0,255}};
            NSData *before=[NSData dataWithBytes:v length:offset];
            memset((char *)buf.contents+bytes,0x5a,16);
            assert(!render_scene(g,&request,buf,bytes-1));
            assert(!render_scene(g,&request,buf,bytes+17));
            assert(render_scene(g,&request,buf,bytes));
            assert(!memcmp(v,before.bytes,offset));
            uint32_t *out=(uint32_t *)(v+n);
            for(unsigned k=0;k<w*h;k++) assert(out[k]==(0xff000000u|tint));
            for(unsigned k=0;k<4;k++) assert(out[w*h+k]==0x5a5a5a5a);
            if([g.device supportsFamily:MTLGPUFamilyApple1] && alignment && offset%alignment==0 && (4*w)%alignment==0) {
                directFrames++; directBytes+=4*w*h;
                if(offset>4096) {
                    assert(g.sceneVertices && (!scratch || scratch==g.sceneVertices));
                    scratch=g.sceneVertices;
                }
            }
        }
        assert(g.directScenes==directFrames && g.directSceneBytes==directBytes);
        printf("%s 共 %llu 幀，%u 幀重用附件，%u 幀直接輸出，省去 %llu 位元組複製，逐像素檢查通過\n",
            g.device.name.UTF8String,g.scenes,reused,directFrames,(unsigned long long)directBytes);
        check_scratch(g);
    }
}
OBJC
frameworks="$(xcode-select -p)/Library/Frameworks"
xcrun clang -O2 -c ../linux/graphics/damage.c -o "$work/damage.o"
xcrun clang -INative -O2 -fobjc-arc -F"$frameworks" -I"$frameworks/Python3.framework/Headers" \
    -framework Foundation -framework Metal -Wl,-dead_strip "$work/main.m" "$work/damage.o" \
    ../linux/graphics/orb-raster.c -o "$work/check"
"$work/check"
