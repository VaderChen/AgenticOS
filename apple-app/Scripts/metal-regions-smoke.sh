#!/bin/sh
# 使用同一份分享緩衝區布局，比對 Metal 合併派送與逐區派送。
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/agenticos-regions.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
xcrun -sdk macosx metal -c Native/iPadGraphics.metal -o "$work/regions.air"
xcrun -sdk macosx metallib "$work/regions.air" -o "$work/default.metallib"
cat >"$work/main.m" <<'OBJC'
#import "iPadGraphics.m"
#include <assert.h>
static void check(AOSGraphics *g, id<MTLComputePipelineState> packed, unsigned rotation,
                  unsigned scale, unsigned count, bool shared, unsigned strips) {
    struct GraphicsRequest req = {.op=shared ? GFX_UI_BATCH_SHARED : GFX_UI_BATCH, .count=count,
        .frame={.sw=scale ? 227 : 320,.sh=scale ? 161 : 240,.dw=320,.dh=240,.rotation=rotation,
                .format={264,136,8,392},.bar_height=30,
                .layer_rgba=graphics_color_flags((rotation/90)%4,scale ? 35 : 0)}};
    struct Region areas[]={{0,0,31,29},{31,0,53,29},{88,121,1,1},{230,197,90,43}};
    // 依測資指定預期路徑，避免把實作的判斷式當作測試答案。
    bool useLinear = strips == 2 || strips == 3 || strips == 4 ||
                     strips == 6 || (strips == 8 && count == 4);
    if (strips == 7 || strips == 8) {
        // 四區共 8191 或 8192 像素。172 個方形群組降為 128 個，節省超過四分之一。
        req.frame.dw=640;
        req.frame.sw=scale ? 480 : 640;
        for(unsigned i=0;i<3;i++) areas[i]=(struct Region){64,60+6*i,455,6};
        areas[3]=(struct Region){64,78,strips == 7 ? 1u : 2u,1};
    } else if (strips == 5 || strips == 6) {
        // 每一列只有一個像素高，分別測試 1023 和 1024 像素。
        req.frame.dw=640;
        req.frame.sw=scale ? 480 : 640;
        unsigned total=strips == 5 ? 1023 : 1024, width=total/count;
        for(unsigned i=0;i<count;i++)
            areas[i]=(struct Region){64,60+i,i+1==count ? total-i*width : width,1};
    } else if (strips == 4) {
        req.frame.dw=3840;
        req.frame.dh=2160;
        req.frame.sw=scale ? 2560 : 3840;
        req.frame.sh=scale ? 1440 : 2160;
        // 相鄰區域落在同一工作群組，最後一個群組也未滿 64 個像素。
        struct Region mixed[]={{128,90,3073,2},{128,92,3073,2},{3400,120,1,1903},{3839,2159,1,1}};
        memcpy(areas,mixed,sizeof mixed);
    } else if (strips == 3) {
        req.frame.dw=1280;
        req.frame.dh=720;
        req.frame.sw=scale ? 960 : 1280;
        req.frame.sh=scale ? 540 : 720;
        // 窄條混合更新超過 1024 像素，線性派送可省下一半以上的群組。
        struct Region mixed[]={{2,90,1025,1},{2,91,1025,1},{1100,31,1,603},{1279,719,1,1}};
        memcpy(areas,mixed,sizeof mixed);
    } else if (strips == 2) {
        req.frame.dw=3840;
        req.frame.dh=2160;
        req.frame.sw=scale ? 2560 : 3840;
        req.frame.sh=scale ? 1440 : 2160;
        struct Region wide[]={{0,120,3840,3},{0,123,3840,3},{0,1079,3840,3},{0,2020,3840,3}};
        // 旋轉後橫跨狀態列的長條需要額外取樣邊界，超出單批上限時應退回分區。
        if (rotation==90 && !scale && count==4 && !shared) {
            struct BatchLayout oversized;
            assert(!graphics_batch_layout(&req.frame,wide,count,GFX_LARGE_BATCH_MAX_BYTES,&oversized));
        }
        req.frame.bar_height=0;
        memcpy(areas,wide,sizeof wide);
    } else if (strips) {
        struct Region thin[]={{1,4,257,1},{1,5,257,1},{300,13,1,211},{319,239,1,1}};
        memcpy(areas,thin,sizeof thin);
    }
    if (scale==2) {
        // 原尺寸旋轉、無濾鏡，讓一般與線性派送都實際經過整數取樣。
        req.frame.sw=rotation==180 ? req.frame.dw : req.frame.dh;
        req.frame.sh=rotation==180 ? req.frame.dh : req.frame.dw;
        // 共用來源需要相鄰取樣區的外框重疊，精確分區則不保留外框。
        req.frame.layer_rgba=shared ? 0 : GFX_EXACT_SOURCE;
    }
    struct BatchLayout layout;
    size_t limit=GFX_LARGE_BATCH_MAX_BYTES;
    if (shared) {
        // 相鄰區域的取樣範圍重疊，兩者能共用同一份來源。
        assert(graphics_batch_shared_layout(&req.frame,areas,count,limit,&layout));
    } else assert(graphics_batch_layout(&req.frame,areas,count,limit,&layout));
    size_t size=layout.input_bytes+layout.output_bytes;
    id<MTLBuffer> a=[g.device newBufferWithLength:size+256 options:MTLResourceStorageModeShared];
    id<MTLBuffer> b=[g.device newBufferWithLength:size+256 options:MTLResourceStorageModeShared];
    assert(a && b);
    memset(a.contents,0x5a,size+256);
    uint32_t *pixels=a.contents;
    for(size_t i=64;i<layout.input_bytes/4;i++) pixels[i]=(uint32_t)i*0x9e3779b9u;
    memcpy(a.contents,areas,count*sizeof(*areas));
    memcpy(b.contents,a.contents,size+256);
    uint64_t start=g.batchDispatches, linear=g.linearBatches, saved=g.groupsSaved;
    id<MTLComputePipelineState> pixelsPipeline=g.pixelRegionPipeline;
    g.regionPipeline=nil;
    assert(render_batch(g,&req,a,size)==GFX_OK);
    assert(g.batchDispatches==start+count);
    g.regionPipeline=packed;
    assert(render_batch(g,&req,b,size-1)==GFX_RETRY_TILES);
    assert(render_batch(g,&req,b,size)==GFX_OK);
    assert(g.batchDispatches==start+count+1);
    assert(g.linearBatches==linear+useLinear);
    if (useLinear) {
        unsigned groups=0, total=0;
        for(unsigned i=0;i<count;++i) {
            groups+=((areas[i].w+7)/8)*((areas[i].h+7)/8);
            total+=areas[i].w*areas[i].h;
        }
        assert(g.groupsSaved==saved+groups-(total+63)/64);
        if (!rotation && !scale && !shared && count==4)
            printf("細長區域 %u 像素，群組 %u → %u\n",total,groups,(total+63)/64);
    } else assert(g.groupsSaved==saved);
    assert(!memcmp(a.contents,b.contents,size+256));
    for(unsigned i=0;i<count;i++) {
        uint32_t *out=(uint32_t *)((uint8_t *)b.contents+layout.input_bytes+layout.tiles[i].output_offset);
        for(unsigned j=0;j<areas[i].w*areas[i].h;j++) assert((out[j]>>24)==255);
    }
    if (useLinear) {
        g.pixelRegionPipeline=nil;
        memset((uint8_t *)b.contents+layout.input_bytes,0x5a,layout.output_bytes);
        assert(render_batch(g,&req,b,size)==GFX_OK);
        assert(g.batchDispatches==start+count+2 && g.linearBatches==linear+1);
        assert(!memcmp(a.contents,b.contents,size+256));
        g.pixelRegionPipeline=pixelsPipeline;
    }
    if (rotation || scale || shared || count!=4 || (strips && !useLinear)) return;
    double gpu[2]={0}, elapsed[2]={0};
    for(unsigned i=0;i<202;i++) @autoreleasepool {
        unsigned mode=(i^(i>>1))&1;
        g.regionPipeline=(strips || mode) ? packed : nil;
        g.pixelRegionPipeline=mode ? pixelsPipeline : nil;
        double before=g.gpuSeconds;
        uint64_t begin=clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
        assert(render_batch(g,&req,b,size)==GFX_OK);
        if(i>=2){
            elapsed[mode]+=(clock_gettime_nsec_np(CLOCK_UPTIME_RAW)-begin)/1e3;
            gpu[mode]+=(g.gpuSeconds-before)*1e6;
        }
    }
    g.pixelRegionPipeline=pixelsPipeline;
    printf("%s 平均耗時（微秒）%.2f / %.2f，GPU %.2f / %.2f\n",
           strips ? "細長區域 方形 / 線性" : "一般區域 逐區 / 合併",
           elapsed[0]/100,elapsed[1]/100,gpu[0]/100,gpu[1]/100);
}
static void copy_rows(const struct Region *areas, unsigned count, const struct BatchLayout *layout,
                      const uint8_t *storage, uint32_t *dst, unsigned stride) {
    for(unsigned i=0;i<count;i++) {
        const uint8_t *src=storage+layout->input_bytes+layout->tiles[i].output_offset;
        for(unsigned y=0;y<areas[i].h;y++)
            memcpy(dst+(areas[i].y+y)*stride+areas[i].x,src+y*areas[i].w*4,areas[i].w*4);
    }
}

static int compare_time(const void *a,const void *b) {
    double x=*(const double *)a,y=*(const double *)b;
    return (x>y)-(x<y);
}

// 用讀回再逐行複製的結果比對整張面板。未更新的間隙及面板尾端必須保持原樣。
static void check_panel(AOSGraphics *g, unsigned rotation, bool scale, unsigned count, unsigned kind) {
    struct GraphicsRequest req={.op=GFX_UI_PANEL_BATCH,.count=count,
        .frame={.sw=scale ? 960 : 1280,.sh=scale ? 540 : 720,.dw=1280,.dh=720,
                .format={264,136,8,0},.rotation=rotation,.bar_height=28,
                .layer_rgba=GFX_EXACT_SOURCE | graphics_color_flags(rotation/90,scale ? 35 : 0)}};
    struct Region areas[]={{0,0,31,29},{31,0,53,29},{88,121,1,1},{1190,677,90,43}};
    if (kind==1) {
        struct Region thin[]={{1,88,1025,1},{1,89,1025,1},{1100,31,1,603},{1279,719,1,1}};
        memcpy(areas,thin,sizeof thin);
    } else if (kind==2) {
        req.frame.orb=(struct OrbSpec){.cx=155,.cy=137,.span=95,.level=ORB_RIBBON|89,
            .tick=63,.left=0xf08010,.middle=0x20acce,.right=0x6633ff};
    } else if (kind>=3) {
        for(unsigned i=0;i<4;i++) areas[i]=(struct Region){64+300*i,80+140*i,
                                                            kind==3 ? 152 : 160,kind==3 ? 96 : 128};
    }
    struct BatchLayout layout;
    assert(graphics_panel_batch_layout(&req.frame,areas,count,GFX_LARGE_BATCH_MAX_BYTES,&layout));
    size_t input=layout.input_bytes, size=input+layout.output_bytes, length=1280*720*4;
    size_t bytes=0;
    for(unsigned i=0;i<count;i++) bytes+=areas[i].w*areas[i].h*4;
    struct GraphicsRequest read=req;
    read.op=layout.source_copies==(1u<<count)-1 ? GFX_UI_BATCH : GFX_UI_BATCH_SHARED;
    id<MTLBuffer> data=[g.device newBufferWithLength:input options:MTLResourceStorageModeShared];
    id<MTLBuffer> tmp=[g.device newBufferWithLength:size options:MTLResourceStorageModeShared];
    id<MTLBuffer> panel=[g.device newBufferWithLength:length+256 options:MTLResourceStorageModeShared];
    id<MTLBuffer> shortPanel=[g.device newBufferWithLength:length-1 options:MTLResourceStorageModeShared];
    NSMutableData *expected=[NSMutableData dataWithLength:panel.length];
    assert(data && tmp && panel && shortPanel && expected);
    memset(panel.contents,0x5a,panel.length);
    memset(expected.mutableBytes,0x5a,panel.length);
    memset(data.contents,0,input);
    memcpy(data.contents,areas,count*sizeof(*areas));
    uint32_t *pixels=data.contents;
    for(size_t i=GFX_BATCH_ALIGNMENT/4;i<input/4;i++)
        pixels[i]=kind==2 && i%5==1 ? GFX_ORB_PIXEL : (uint32_t)i*0x9e3779b9u;
    memcpy(tmp.contents,data.contents,input);
    uint64_t written=0, regions=g.uiPanels, volume=g.uiPanelBytes;
    assert(render_regions(g,&req,data,input-1,panel,&written)==GFX_RETRY_TILES);
    assert(render_regions(g,&req,data,input,nil,&written)==GFX_RETRY_TILES);
    assert(render_regions(g,&req,data,input,shortPanel,&written)==GFX_RETRY_TILES);
    ((struct Region *)data.contents)[1]=areas[0];
    assert(render_regions(g,&req,data,input,panel,&written)==GFX_RETRY_TILES);
    ((struct Region *)data.contents)[1]=areas[1];
    assert(!written && regions==g.uiPanels && volume==g.uiPanelBytes);
    assert(!memcmp(panel.contents,expected.bytes,panel.length));
    if (kind==4) {
        // 輸入小於上限，附加輸出後才會超出。原尺寸來源可直接逐行建立參照。
        assert(size>GFX_LARGE_BATCH_MAX_BYTES && read.op==GFX_UI_BATCH);
        assert(render_batch(g,&read,tmp,size)==GFX_RETRY_TILES);
        for(unsigned i=0;i<count;i++) {
            uint32_t *src=pixels+layout.tiles[i].input_offset/4;
            for(unsigned y=0;y<areas[i].h;y++) for(unsigned x=0;x<areas[i].w;x++)
                ((uint32_t *)expected.mutableBytes)[(areas[i].y+y)*1280+areas[i].x+x]=
                    src[y*areas[i].w+x] & 0x00ffffffu;  // XRGB8888 不含透明度。
        }
    } else {
        assert(render_batch(g,&read,tmp,size)==GFX_OK);
        copy_rows(areas,count,&layout,tmp.contents,expected.mutableBytes,req.frame.dw);
    }
    assert(render_regions(g,&req,data,input,panel,&written)==GFX_OK);
    assert(written==bytes && g.uiPanels==regions+count && g.uiPanelBytes==volume+bytes);
    assert(!memcmp(tmp.contents,data.contents,input));
    if(memcmp(panel.contents,expected.bytes,panel.length)) {
        const uint32_t *want=expected.bytes, *got=panel.contents;
        size_t p=0;
        while(p<panel.length/4 && want[p]==got[p]) p++;
        fprintf(stderr,"旋轉 %u 縮放 %u 區域 %u 案例 %u (%zu,%zu) 預期 %08x 得到 %08x\n",
                rotation,scale,count,kind,p%1280,p/1280,want[p],got[p]);
        abort();
    }
    if (kind==4) printf("僅上傳來源 %zu B，原批次含輸出 %zu B，整張面板一致\n",input,size);
    if (kind!=3) return;
    double elapsed[2][9]={0};
    for(unsigned round=0;round<9;round++) {
        for(unsigned i=0;i<80;i++) @autoreleasepool {
            unsigned mode=(i^(i>>1)^round)&1;
            uint64_t begin=clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
            if(mode) assert(render_regions(g,&req,data,input,panel,&written)==GFX_OK);
            else {
                assert(render_batch(g,&read,tmp,size)==GFX_OK);
                copy_rows(areas,count,&layout,tmp.contents,expected.mutableBytes,req.frame.dw);
            }
            elapsed[mode][round]+=(clock_gettime_nsec_np(CLOCK_UPTIME_RAW)-begin)/40000.;
        }
        assert(!memcmp(panel.contents,expected.bytes,panel.length));
    }
    for(unsigned i=0;i<2;i++) qsort(elapsed[i],9,sizeof(double),compare_time);
    printf("四區共 %zu B，九輪平均耗時的中位數（微秒）讀回與複製 %.2f，直寫 %.2f\n",
           bytes,elapsed[0][4],elapsed[1][4]);
}
int main(void) {
    @autoreleasepool {
        AOSGraphics *g=[AOSGraphics new];
        g.device=MTLCreateSystemDefaultDevice();
        g.queue=[g.device newCommandQueue];
        g.pipeline=desktop_compute_pipeline(g.device,@"compose_agenticos");
        id<MTLComputePipelineState> packed=desktop_compute_pipeline(g.device,@"compose_agenticos_regions");
        g.pixelRegionPipeline=desktop_compute_pipeline(g.device,@"compose_agenticos_region_pixels");
        assert(g.queue && g.pipeline && packed && g.pixelRegionPipeline);
        for(unsigned rotation=0;rotation<360;rotation+=90)
            for(unsigned scale=0;scale<2;scale++)
                for(unsigned count=2;count<=4;count++) @autoreleasepool {
                    for(unsigned strips=0;strips<9;strips++) {
                        check(g,packed,rotation,scale,count,false,strips);
                        check(g,packed,rotation,scale,count,true,strips);
                    }
                }
        for(unsigned rotation=90;rotation<360;rotation+=90)
            for(unsigned count=2;count<=4;count++)
                for(unsigned shared=0;shared<=1;shared++) @autoreleasepool {
                    check(g,packed,rotation,2,count,shared,0);
                    check(g,packed,rotation,2,count,shared,1);
                    check(g,packed,rotation,2,count,shared,3);
                }
        g.regionPipeline=packed;
        g.ribbonGroupRows=MIN((NSUInteger)16,g.pipeline.maxTotalThreadsPerThreadgroup/8);
        for(unsigned rotation=0;rotation<360;rotation+=90)
            for(unsigned scale=0;scale<2;scale++)
                for(unsigned count=2;count<=4;count++)
                    for(unsigned kind=0;kind<3;kind++) @autoreleasepool {
                        check_panel(g,rotation,scale,count,kind);
                    }
        check_panel(g,0,false,4,4);
        check_panel(g,0,false,4,3);
        printf("%s，486 組讀回及 74 組面板直寫的像素與邊界核對通過\n",g.device.name.UTF8String);
    }
}
OBJC
frameworks="$(xcode-select -p)/Library/Frameworks"
xcrun clang -O2 -c ../linux/graphics/damage.c -o "$work/damage.o"
xcrun clang -INative -O2 -fobjc-arc -F"$frameworks" -I"$frameworks/Python3.framework/Headers" \
    -framework Foundation -framework Metal -Wl,-dead_strip "$work/main.m" "$work/damage.o" -o "$work/check"
"$work/check"
