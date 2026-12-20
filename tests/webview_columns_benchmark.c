/* 重播同一組色段更新。量測包含展開、分區、桌面差異比對及歷史畫格同步。 */
#define main receive_main
#include "webview_receive_smoke.c"
#undef main
#include <time.h>

enum { W=1280,H=720,N=W*H,FRAMES=96 };
static uint32_t current[N],canvas[N],code[2][4*H*4+2];
static double clock_us(void) {
    struct timespec t;
    assert(!clock_gettime(CLOCK_PROCESS_CPUTIME_ID,&t));
    return t.tv_sec*1000000.0+t.tv_nsec*.001;
}

static void measure(unsigned columns, unsigned bar, bool scaled) {
    const unsigned positions[]={35,396,775,1225};
    unsigned sw=scaled?943:W;
    struct FrameSpec spec={.sw=sw,.sh=H,.dw=sw,.dh=H,.layer_pixels=N};
    struct DamageHistory history={0};
    struct DamageRegions out={0},empty={0};
    struct LayerPatch patches[GFX_LAYER_PATCH_LIMIT];
    unsigned words=0;
    for (unsigned k=0;k<2;k++) {
        unsigned cursor=0;
        words=0;
        for (unsigned y=0;y<H;y++) {
            for (unsigned j=0;j<columns;j++) {
                unsigned x=positions[columns==2?3*j:j];
                unsigned at=y*W+x;
                code[k][words++]=at-cursor;
                code[k][words++]=0;
                code[k][words++]=bar;
                code[k][words++]=1+k;
                cursor=at+bar;
            }
        }
        code[k][words++]=N-cursor;
        code[k][words++]=0;
    }
    for (unsigned y=0;y<H;y++) for (unsigned x=0;x<sw;x++)
        canvas[y*sw+x]=GFX_LAYER_TAG+y*W+x*W/sw;
    assert(web_unpack_runs(current,N,code[0],words));
    wc->frame_width=W;
    wc->frame_height=H;
    wc->front=current;
    graphics_damage_refresh(&history,&spec,canvas,current,1,(struct LayerUpdate){0});
    unsigned submitted=0,projected=0,count=0;
    double start=clock_us();
    for (unsigned i=0;i<FRAMES;i++) {
        wc->damage_span_count=0;
        wc->strided_damage=false;
        bool changed=false;
        paint_runs(code[1-i%2],words,0,N,code[i%2],words,&changed);
        assert(changed);
        count=webview_frame_patches(patches,GFX_LAYER_PATCH_LIMIT);
        struct WebPixelSpan span=webview_frame_damage();
        if (!count) submitted+=span.count;
        for (unsigned j=0;j<count;j++) submitted+=patches[j].width*patches[j].rows;
        struct LayerUpdate u={.first=span.start,.end=span.start+span.count,.base_revision=i+1,
                              .patches=patches,.patch_count=count};
        graphics_damage_with_layer_update(&history,&spec,canvas,current,&out,&empty,i+2,u);
        assert(out.count);
        for (unsigned j=0;j<out.count;j++) projected+=out.areas[j].w*out.areas[j].h;
    }
    double elapsed=clock_us()-start;
    assert(!memcmp(history.layer,current,sizeof current));
    printf("%u %u %u %u %u %u %.2f\n",columns,bar,sw,count,submitted/FRAMES,projected/FRAMES,elapsed/FRAMES);
    free(history.screen);
    free(history.layer);
}
int main(void) {
    measure(1,8,false);
    measure(2,8,false);
    measure(3,16,false);
    measure(4,8,false);
    measure(2,8,true);
    measure(4,8,true);
    measure(1,1180,false);
    return 0;
}
