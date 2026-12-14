#!/bin/sh
# 用正式場景路徑逐像素核對深度遮擋、附件重用、記憶體回收和尺寸切換。
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/agenticos-scene.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
xcrun -sdk macosx metal -c Native/iPadGraphics.metal -o "$work/scene.air"
xcrun -sdk macosx metallib "$work/scene.air" -o "$work/default.metallib"
cat >"$work/main.m" <<'OBJC'
#import "iPadGraphics.m"
#include <assert.h>

int main(void) {
    @autoreleasepool {
        AOSGraphics *g = [AOSGraphics new];
        g.device = MTLCreateSystemDefaultDevice();
        g.queue = [g.device newCommandQueue];
        assert(g.queue);
        unsigned sizes[][2] = {{64,48},{64,49},{129,49},{1920,1080},{64,48}};
        unsigned reused = 0;
        for (int i=0; i<5; i++) @autoreleasepool {
            unsigned w=sizes[i][0], h=sizes[i][1];
            struct GraphicsRequest request = {.op=GFX_SCENE, .count=6, .frame={.dw=w, .dh=h}};
            // 兩個覆蓋全畫面的三角形，先畫近處，下一幀改變深度與顏色。
            struct Vertex v[]={
                {-1,-1,.1,{0}}, {3,-1,.1,{0}}, {-1,3,.1,{0}},
                {-1,-1,.9,{0}}, {3,-1,.9,{0}}, {-1,3,.9,{0}}};
            size_t bytes=sizeof(v)+4*w*h;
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
                    assert(color.width==w && color.height==h && depth.width==w && depth.height==h);
                    if([g.device supportsFamily:MTLGPUFamilyApple1]) assert(depth.storageMode==MTLStorageModeMemoryless);
                } else {
                    assert(color==g.sceneColor && depth==g.sceneDepth);
                    if(i!=4 || frame!=1) reused++;
                }
                uint32_t *out=(uint32_t *)((char *)storage.contents+sizeof(v));
                for(unsigned k=0;k<w*h;k++) assert(out[k]==(0xff000000u|tint));
            }
        }
        assert(g.scenes==60 && reused==54);
        printf("%s 共 %llu 幀，%u 幀重用附件，逐像素檢查通過\n",g.device.name.UTF8String,g.scenes,reused);
    }
}
OBJC
frameworks="$(xcode-select -p)/Library/Frameworks"
xcrun clang -INative -O2 -fobjc-arc -F"$frameworks" -I"$frameworks/Python3.framework/Headers" \
    -framework Foundation -framework Metal -Wl,-dead_strip "$work/main.m" -o "$work/check"
"$work/check"
