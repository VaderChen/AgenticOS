// 使用正式 Metal 合成路徑，分別測試兩區、四區及圖層與桌面交錯更新。
#import "iPadGraphics.m"
#include <assert.h>

enum { W = 1440, H = 900, N = 4, Frames = 120, Warmup = 6 };

int main(int argc, char **argv) { @autoreleasepool {
    AOSGraphics *g = [AOSGraphics new];
    g.device = MTLCreateSystemDefaultDevice();
    g.queue = [g.device newCommandQueue];
    g.pipeline = desktop_compute_pipeline(g.device, @"compose_agenticos");
    g.regionPipeline = desktop_compute_pipeline(g.device, @"compose_agenticos_regions");
    g.pixelRegionPipeline = desktop_compute_pipeline(g.device, @"compose_agenticos_region_pixels");
    id<MTLBuffer> buf = [g.device newBufferWithLength:(2*W*H+N)*4 options:MTLResourceStorageModeShared];
    uint32_t *p = calloc(W*H,4), *panel = calloc(W*H,4), *words = buf.contents;
    assert(g.pipeline && words && p && panel);
    for (unsigned scene=0; scene<4; ++scene) {
        struct FrameSpec f = {.sw=W,.sh=H,.dw=W,.dh=H,.bar_height=30,.format={264,136,8,392},.layer_pixels=N};
        memset(p,0,W*H*4);
        memset(panel,0,W*H*4);
        // 最後一組在中央模擬圖層與原生視窗邊緣同步更新。
        unsigned count = scene==0 || scene==3 ? 2 : 4;
        unsigned left = scene==3 ? 648 : 20, stride = scene==3 ? 128 : 400;
        uint32_t layer[N] = {0};
        for (unsigned i=0; i<count; ++i) {
            if (scene>=2 && (i&1)) continue;
            for (unsigned y=100; y<800; ++y)
                for (unsigned x=0; x<16; ++x) p[y*W+left+stride*i+x] = 0xfe000000u+i;
        }
        struct DamageHistory history = {0};
        graphics_damage(&history,&f,p,layer);
        double total = 0, scan = 0;
        unsigned pixels = 0;
        for (unsigned k=0; k<Frames+Warmup; ++k) @autoreleasepool {
            for (unsigned i=0; i<count; ++i) {
                uint32_t color = (k+1)*(i+1)*179;
                if (scene>=2 && (i&1)) {
                    for (unsigned y=100; y<800; ++y)
                        for (unsigned x=0; x<16; ++x) p[y*W+left+stride*i+x] = color;
                } else layer[i] = color;
            }
            uint64_t start = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
            struct DamageRegions parts;
            graphics_damage_regions(&history,&f,p,layer,&parts);
            uint64_t scanned = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
            if (k>=Warmup) scan += (scanned-start)/1e3;
            // 比照 graphics_frame_batch，容量足夠時先解析圖層索引並一次提交。
            struct BatchLayout layout;
            if (!getenv("AOS_TEST_TILES_ONLY") && graphics_batch_layout(&f, parts.areas, parts.count, GFX_LARGE_BATCH_MAX_BYTES, &layout)) {
                memcpy(words,parts.areas,parts.count*sizeof(struct Region));
                for (unsigned i=0; i<parts.count; ++i) {
                    struct Region src = layout.tiles[i].source;
                    uint32_t *dst = words+layout.tiles[i].input_offset/4;
                    for (unsigned y=0; y<src.h; ++y)
                        for (unsigned x=0; x<src.w; ++x) {
                            uint32_t v = p[(src.y+y)*W+src.x+x];
                            *dst++ = (v>>24)==254 ? layer[v&0xffffff] : v;
                        }
                }
                struct GraphicsRequest batch = {.op=GFX_UI_BATCH,.frame=f,.count=parts.count};
                batch.frame.layer_pixels = 0;
                uint32_t status = render_batch(g,&batch,buf,layout.input_bytes+layout.output_bytes);
                assert(status==GFX_OK);
                for (unsigned i=0; i<parts.count; ++i) {
                    struct Region a = parts.areas[i];
                    uint32_t *output = words+(layout.input_bytes+layout.tiles[i].output_offset)/4;
                    for (unsigned y=0; y<a.h; ++y)
                        memcpy(panel+(a.y+y)*W+a.x,output+y*a.w,a.w*4);
                    if (k>=Warmup) pixels += a.w*a.h;
                }
            } else for (unsigned i=0; i<parts.count; ++i) {
                struct Region a = parts.areas[i];
                struct GraphicsRequest req = {.op=GFX_UI_TILE,.frame=f};
                req.frame.x=a.x; req.frame.y=a.y; req.frame.w=a.w; req.frame.h=a.h;
                struct Region src = graphics_source_tile(&req.frame);
                for (unsigned y=0; y<src.h; ++y)
                    memcpy(words+y*src.w,p+(src.y+y)*W+src.x,src.w*4);
                memcpy(words+src.w*src.h,layer,sizeof layer);
                bool ok = render(g,&req,buf,buf.length,nil,NULL);
                assert(ok);
                for (unsigned y=0; y<a.h; ++y)
                    memcpy(panel+(a.y+y)*W+a.x,words+src.w*src.h+N+y*a.w,a.w*4);
                if (k>=Warmup) pixels += a.w*a.h;
            }
            if (k>=Warmup) total += (clock_gettime_nsec_np(CLOCK_UPTIME_RAW)-start)/1e3;
            for (unsigned j=0; j<W*H; ++j) {
                uint32_t v = p[j];
                if ((v>>24)==254) v = layer[v&0xffffff];
                assert((panel[j]&0xffffff)==v);
            }
        }
        printf("%s,%u,%u,%.1f\n",argc>1?argv[1]:"current",scene,pixels/Frames,total/Frames);
        if (getenv("AOS_TEST_SCAN_TIMES"))
            fprintf(stderr,"%s,%u,%.1f\n",argc>1?argv[1]:"current",scene,scan/Frames);
        free(history.layer);
        free(history.screen);
    }
    free(p);
    free(panel);
}}
