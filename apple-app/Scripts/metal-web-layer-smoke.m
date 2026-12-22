// 僅建立合成畫面，未存取使用者視窗。CPU 端沿用桌面實際使用的共用頁寫入函式。
#import "iPadGraphics.m"
#include "../../linux/graphics/layer-upload.h"
#include <assert.h>

static void checkOrientation(AOSGraphics *g, unsigned width, unsigned height, unsigned dw, unsigned dh,
                             bool partial, bool rgba, unsigned filter, bool benchmark, unsigned turn) {
    if (turn==90 || turn==270) { unsigned tmp=dw; dw=dh; dh=tmp; }
    struct GraphicsRequest req = {.op=partial ? GFX_UI_TILE : GFX_COMPOSE,
        .frame={.sw=width,.sh=height,.dw=dw,.dh=dh,.rotation=turn,.format={264,136,8,392},.bar_height=21,
                .layer_pixels=width*height,.layer_rgba=rgba | graphics_color_flags(filter,filter ? 51 : 0),
                .x=partial ? 7 : 0,.y=partial ? 3 : 0,.w=partial ? dw-12 : dw,.h=partial ? dh-3 : dh}};
    struct FrameSpec *f=&req.frame;
    if (filter==2) f->format=(struct PixelFormat){181,86,5,0};
    if (!filter && rgba) f->format.alpha=0;
    if (partial && rgba) f->layer_rgba |= GFX_EXACT_SOURCE;
    if (partial && !filter && width==dw) {
        f->y=41;
        f->h=dh-f->y-7;
    }
    struct Region tile=partial ? graphics_source_tile(f) : (struct Region){0,0,width,height};
    size_t src=tile.w*tile.h, dst=f->w*f->h, count=width*height;
    uint32_t *pixels=malloc(count*4), *layer=malloc(count*4), *expected=malloc(dst*4);
    assert(pixels && layer && expected);
    for (unsigned i=0;i<count;++i) {
        unsigned x=i%width,y=i/width;
        layer[i]=i*UINT32_C(0x2745af61);
        pixels[i]=y<f->bar_height ? (i*41227u & 0x7f7f7fu) | 0x80300000u :
                  x<6 || x>=width-7 || y==32 ? i*2411u & 0xffffffu : GFX_LAYER_TAG+i;
    }
    pixels[width*34+35]=0x765432; // 遮住一個像素，該列須走混合索引。
    struct DamageHistory history={0};
    graphics_damage(&history,f,pixels,layer);
    const struct LayerRow *rows=graphics_layer_rows(&history,f);
    assert(compact_layer_upload(f,rows));
    id<MTLComputePipelineState> scaled=g.panelScale;
    id<MTLComputePipelineState> native=g.nativeUI;
    id<MTLBuffer> storage=[g.device newBufferWithLength:(src+count+dst+64)*4 options:MTLResourceStorageModeShared];
    uint32_t *p=storage.contents;
    assert(p);
    double gpu[4]={0},total[4]={0};
    unsigned rounds=benchmark ? 42 : 1;
    for (unsigned round=0;round<rounds;++round) for (unsigned j=0;j<4;++j) @autoreleasepool {
        unsigned mode=round%2 ? 3-j : j;
        bool compact=mode==1 || mode==2;
        size_t input=src+(compact ? 0 : count);
        size_t bytes=(input+dst)*4;
        memset(p+input+dst,0x53,256);
        g.panelScale=mode>=2 ? scaled : nil;
        g.nativeUI=mode>=2 ? native : nil;
        f->layer_pixels=(unsigned)count;
        double prior=g.gpuSeconds;
        uint64_t start=clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
        if (compact) {
            copy_layer_tile(f,&tile,pixels,layer,rows,p);
            f->layer_pixels=0;
        } else {
            for (unsigned y=0;y<tile.h;++y)
                memcpy(p+y*tile.w,pixels+(tile.y+y)*width+tile.x,tile.w*4);
            memcpy(p+src,layer,count*4);
        }
        assert(render(g,&req,storage,bytes,nil,NULL));
        if (round>=2) {
            total[mode]+=(clock_gettime_nsec_np(CLOCK_UPTIME_RAW)-start)/1e3;
            gpu[mode]+=(g.gpuSeconds-prior)*1e6;
        }
        if (!round && !mode) memcpy(expected,p+input,dst*4);
        if (!round || round==rounds-1) {
            for (size_t i=0;i<dst;++i) if (p[input+i]!=expected[i]) {
                fprintf(stderr,"%ux%u -> %ux%u mode=%u i=%zu, %08x / %08x\n",
                        width,height,dw,dh,mode,i,expected[i],p[input+i]);
                abort();
            }
            for(unsigned k=0;k<64;++k) assert(p[input+dst+k]==0x53535353);
        }
    }
    if (benchmark) {
        if (turn) printf("旋轉 %u° ",turn);
        printf("%ux%u -> %ux%u 來源 %zu / %zu B",width,height,dw,dh,(src+count)*4,src*4);
        for(unsigned k=0;k<4;++k) printf("  %.1f (GPU %.1f)",total[k]/(rounds-2),gpu[k]/(rounds-2));
        puts(" µs");
    }
    g.panelScale=scaled;
    g.nativeUI=native;
    free(pixels); free(layer); free(expected); free(history.screen); free(history.layer);
}

static void check(AOSGraphics *g, unsigned width, unsigned height, unsigned dw, unsigned dh,
                  bool partial, bool rgba, unsigned filter, bool benchmark) {
    checkOrientation(g,width,height,dw,dh,partial,rgba,filter,benchmark,0);
}

// 僅上傳一段圖層，檢查區段兩端、相鄰越界引用與非整組寬高的輸出。
static void checkLayerRange(AOSGraphics *g, bool rgba, unsigned filter) {
    struct GraphicsRequest req = {.op=GFX_UI_TILE,
        .frame={.sw=384,.sh=243,.dw=384,.dh=243,.format={264,136,8,392},.bar_height=21,
                .layer_pixels=7,.layer_rgba=rgba | GFX_EXACT_SOURCE | (1u << GFX_LAYER_START_SHIFT) |
                    graphics_color_flags(filter,filter ? 51 : 0),
                .x=17,.y=181,.w=351,.h=43}};
    struct FrameSpec *f=&req.frame;
    struct Region tile=graphics_source_tile(f);
    size_t src=tile.w*tile.h, input=src+f->layer_pixels, dst=f->w*f->h;
    size_t size=(input+dst)*sizeof(uint32_t);
    id<MTLBuffer> storage=[g.device newBufferWithLength:size+256 options:MTLResourceStorageModeShared];
    uint32_t *p=storage.contents, *expected=malloc(dst*sizeof(uint32_t));
    assert(p && expected);
    for (size_t i=0;i<src;++i) p[i]=GFX_LAYER_TAG+graphics_layer_start(f->layer_rgba)+(i%9)-1;
    for (unsigned i=0;i<f->layer_pixels;++i) p[src+i]=0xff1200abu+i*1025;
    id<MTLComputePipelineState> native=g.nativeUI;
    g.nativeUI=nil;
    assert(render(g,&req,storage,size,nil,NULL));
    memcpy(expected,p+input,dst*sizeof(uint32_t));
    memset(p+input,0x53,dst*sizeof(uint32_t)+256);
    g.nativeUI=native;
    assert(render(g,&req,storage,size,nil,NULL));
    assert(!memcmp(expected,p+input,dst*sizeof(uint32_t)));
    for (unsigned i=0;i<64;++i) assert(p[input+dst+i]==0x53535353);
    free(expected);
}

// 直寫只給輸入空間。讀回則將完整的緊密輸出複製到另一份面板，比較未更新區與尾端。
static void checkPanel(AOSGraphics *g, struct FrameSpec f, bool benchmark) {
    struct Region t=graphics_source_tile(&f);
    size_t n=(size_t)t.w*t.h+f.layer_pixels, bytes=n*4, output=(size_t)f.w*f.h*4;
    size_t length=(size_t)f.dw*f.dh*4+256;
    id<MTLBuffer> input=[g.device newBufferWithLength:bytes options:MTLResourceStorageModeShared];
    id<MTLBuffer> storage=[g.device newBufferWithLength:bytes+output options:MTLResourceStorageModeShared];
    id<MTLBuffer> panel=[g.device newBufferWithLength:length options:MTLResourceStorageModeShared];
    uint32_t *p=input.contents, *reference=malloc(length);
    assert(p && storage.contents && panel.contents && reference);
    for (size_t i=0;i<n;++i) {
        p[i]=(uint32_t)(i*0x14927e31u);
        if (f.layer_pixels && i%3 && i<t.w*t.h)
            p[i]=GFX_LAYER_TAG+graphics_layer_start(f.layer_rgba)+(i%(f.layer_pixels+2))-1;
        if (f.orb.span && i%5==1) p[i]=GFX_ORB_PIXEL;
    }
    memcpy(storage.contents,p,bytes);
    memset(reference,0x53,length);
    memset(panel.contents,0x53,length);
    struct GraphicsRequest req={.op=GFX_UI_PANEL,.frame=f};
    uint64_t prior=g.uiPanelBytes;
    assert(!render(g,&req,input,bytes,nil,NULL));
    assert(!render(g,&req,input,bytes-1,panel,NULL));
    req.frame.format.alpha=392;
    assert(!render(g,&req,input,bytes,panel,NULL));
    req.frame=f;
    assert(!memcmp(reference,panel.contents,length));
    // 旋轉的讀回固定走通用核心，避免兩側共用相同的座標錯誤。
    id<MTLComputePipelineState> native=g.nativeUI, scaled=g.panelScale;
    double wall[2]={0}, gpu[2]={0};
    unsigned rounds=benchmark ? 42 : 1;
    for (unsigned r=0;r<rounds;++r) for (unsigned j=0;j<2;++j) @autoreleasepool {
        unsigned direct=j^(r&1);
        req.op=direct ? GFX_UI_PANEL : GFX_UI_TILE;
        if (f.rotation) {
            g.nativeUI=direct ? native : nil;
            g.panelScale=direct ? scaled : nil;
        }
        double before=g.gpuSeconds;
        uint64_t start=clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
        if (direct) {
            assert(render(g,&req,input,bytes,panel,NULL));
        } else {
            assert(render(g,&req,storage,bytes+output,nil,NULL));
            const uint32_t *pixels=(const uint32_t *)storage.contents+n;
            if (f.w==f.dw) memcpy(reference+f.y*f.dw,pixels,output);
            else for (unsigned y=0;y<f.h;++y)
                memcpy(reference+(f.y+y)*f.dw+f.x,pixels+y*f.w,f.w*4);
        }
        if (r>=2) {
            wall[direct]+=(clock_gettime_nsec_np(CLOCK_UPTIME_RAW)-start)/1e3;
            gpu[direct]+=(g.gpuSeconds-before)*1e6;
        }
    }
    g.nativeUI=native;
    g.panelScale=scaled;
    assert(g.uiPanelBytes-prior==output*rounds);
    assert(!memcmp(input.contents,storage.contents,bytes));
    const uint32_t *actual=panel.contents;
    for (size_t i=0;i<length/4;++i) if (reference[i]!=actual[i]) {
        fprintf(stderr,"面板 %ux%u 旋轉 %u 圖層 %u 旗標 %x 光帶 %u 座標 (%zu,%zu) 讀回 %08x 直寫 %08x\n",
                f.dw,f.dh,f.rotation,f.layer_pixels,f.layer_rgba,f.orb.span,i%f.dw,i/f.dw,reference[i],actual[i]);
        abort();
    }
    if (benchmark)
        printf("面板 %ux%u → %ux%u 更新 %ux%u 省去 %zu B 讀回 %.1f (GPU %.1f) 直寫 %.1f (GPU %.1f) µs\n",
               f.sw,f.sh,f.dw,f.dh,f.w,f.h,output,wall[0]/40,gpu[0]/40,wall[1]/40,gpu[1]/40);
    free(reference);
}

static void testRotations(AOSGraphics *g) {
    // 來源與面板長寬刻意不同，橫跨狀態列、局部原點、補齊群組和 90% 邊界。
    for (unsigned turn=90;turn<360;turn+=90) {
        for (unsigned mode=0;mode<4;mode++) for (unsigned layer=0;layer<3;layer++) @autoreleasepool {
            struct FrameSpec f={.sw=430,.sh=270,.dw=turn==180 ? 430 : 270,.dh=turn==180 ? 270 : 430,
                .rotation=turn,.format={264,136,8,0},.bar_height=29,.layer_pixels=layer ? 315 : 0,
                .layer_rgba=GFX_EXACT_SOURCE|(layer==2)|graphics_color_flags(mode,mode ? 57 : 0),
                .x=7,.y=3};
            f.w=f.dw-f.x; f.h=f.dh-f.y;
            uint64_t n=g.rotatedNative, s=g.rotatedScaled;
            checkPanel(g,f,false);
            assert(g.rotatedNative==n+1 && g.rotatedScaled==s);
            f.sw=387; f.sh=243;
            checkPanel(g,f,false);
            assert(g.rotatedNative==n+1 && g.rotatedScaled==s+1);
            f.sw++;
            checkPanel(g,f,false);
            f.sw=387; f.w=63;
            checkPanel(g,f,false);
            assert(g.rotatedNative==n+1 && g.rotatedScaled==s+1);
        }
        for (unsigned mode=0;mode<4;mode++) for (unsigned partial=0;partial<2;partial++)
            for (unsigned rgba=0;rgba<2;rgba++) @autoreleasepool {
                uint64_t n=g.rotatedNative, s=g.rotatedScaled;
                checkOrientation(g,193,113,193,113,partial,rgba,mode,false,turn);
                checkOrientation(g,153,117,170,130,partial,rgba,mode,false,turn);
                checkOrientation(g,137,111,768,540,partial,rgba,mode,false,turn);
                assert(g.rotatedNative==n+2 && g.rotatedScaled==s+4);
            }
    }
    puts("旋轉桌面 144 組直寫、144 組一般與合併上傳均與通用核心一致。");
    for (unsigned turn=90;turn<360;turn+=90) @autoreleasepool {
        checkOrientation(g,1920,1080,1920,1080,false,true,0,true,turn);
        checkOrientation(g,1280,720,1920,1080,false,false,0,true,turn);
    }
}

static void testPanels(AOSGraphics *g) {
    uint64_t start=g.uiPanels;
    for (unsigned turn=0;turn<360;turn+=90) for (unsigned mode=0;mode<4;mode++)
        for (unsigned scale=0;scale<3;scale++) for (unsigned layer=0;layer<3;layer++) @autoreleasepool {
            struct FrameSpec f={.sw=384,.sh=243,.dw=scale==0 ? 384 : scale==1 ? 723 : 257,
                .dh=scale==0 ? 243 : scale==1 ? 419 : 161,.rotation=turn,.format={264,136,8,0},.bar_height=27,
                .layer_pixels=layer ? 159 : 0,.layer_rgba=GFX_EXACT_SOURCE|(layer==2)|
                    (layer ? 1u<<GFX_LAYER_START_SHIFT : 0)|graphics_color_flags(mode,mode ? 54 : 0),
                .x=3,.y=5};
            f.w=f.dw-13; f.h=f.dh-5;
            checkPanel(g,f,false);
            f.orb=(struct OrbSpec){.cx=155,.cy=137,.span=95,.level=ORB_RIBBON|89,
                .tick=63,.left=0xf08010,.middle=0x20acce,.right=0x6633ff};
            checkPanel(g,f,false);
        }
    assert(g.uiPanels-start==288);
    puts("288 組面板直寫與讀回、區域邊界、圖層及拒絕條件通過。");
    struct FrameSpec f={.sw=1920,.sh=1080,.dw=1920,.dh=1080,.w=1920,.h=1080,.bar_height=30,
                        .format={264,136,8,0},.layer_rgba=GFX_EXACT_SOURCE};
    checkPanel(g,f,true);
    f.x=135; f.y=72; f.w=960; f.h=680;
    checkPanel(g,f,true);
    f.x=f.y=0; f.w=f.dw; f.h=f.dh; f.sw=1280; f.sh=720;
    f.layer_rgba|=graphics_color_flags(COLOR_FILTER_GRAYSCALE,62);
    checkPanel(g,f,true);
}

int main(void) { @autoreleasepool {
    AOSGraphics *g=[AOSGraphics new];
    g.device=MTLCreateSystemDefaultDevice();
    g.queue=[g.device newCommandQueue];
    g.pipeline=desktop_compute_pipeline(g.device,@"compose_agenticos");
    g.panelScale=desktop_compute_pipeline(g.device,@"compose_agenticos_panel");
    g.nativeUI=desktop_compute_pipeline(g.device,@"compose_agenticos_native");
    assert(g.nativeUI && g.nativeUI.maxTotalThreadsPerThreadgroup>=128);
    assert(g.queue && g.pipeline && g.panelScale && g.panelScale.maxTotalThreadsPerThreadgroup>=256);
    g.ribbonGroupRows=MIN((NSUInteger)16,g.pipeline.maxTotalThreadsPerThreadgroup/8);
    testPanels(g);
    for(unsigned filter=0;filter<4;filter++) for(unsigned partial=0;partial<2;partial++)
        for(unsigned rgba=0;rgba<2;rgba++) @autoreleasepool {
            check(g,153,117,170,130,partial,rgba,filter,false);
            check(g,191,161,385,325,partial,rgba,filter,false);
            check(g,137,111,768,540,partial,rgba,filter,false);
            check(g,193,113,193,113,partial,rgba,filter,false);
            check(g,320,197,320,197,partial,rgba,filter,false);
        }
    for(unsigned filter=0;filter<4;filter++) for(unsigned rgba=0;rgba<2;rgba++) @autoreleasepool {
        checkLayerRange(g,rgba,filter);
    }
    printf("%s，88 組畫素與邊界通過。依序為一般、只合併上傳、合併與專用管線、只用專用管線。\n",g.device.name.UTF8String);
    check(g,1280,720,1280,720,false,false,0,true);
    check(g,1920,1080,1920,1080,false,true,0,true);
    check(g,1920,1080,1920,1080,true,false,0,true);
    check(g,2560,1440,2560,1440,false,true,1,true);
    check(g,1280,720,1920,1080,false,false,0,true);
    check(g,1280,720,2560,1440,false,true,0,true);
    check(g,1536,864,1920,1080,false,true,0,true);
    testRotations(g);
} }
