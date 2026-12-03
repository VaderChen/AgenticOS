/* 以真實桌面圖元畫出平均色相同、四象限不同的輪廓。 */
#undef NDEBUG
#include <assert.h>
#include <stdlib.h>
static int fail_snapshot;
static void *qa_malloc(size_t n) { return fail_snapshot==1 ? NULL : malloc(n); }
static void *qa_calloc(size_t n,size_t z) { return fail_snapshot==2 ? NULL : calloc(n,z); }
#define malloc qa_malloc
#define calloc qa_calloc
#include "../kernel/desktop.c"
#undef malloc
#undef calloc

static struct Region last_cursor;
static uint32_t saved[CURSOR_HEIGHT][CURSOR_WIDTH];
void edge_scene_init(Display *view) {
    display=view; width=view->width; height=view->height-LINUX_STATUS_HEIGHT;
    desktop_pixels=canvas=view->pixels+LINUX_STATUS_HEIGHT*view->stride;
    tile_columns=(width+7)/8; tile_slots=tile_columns*((view->height+7)/8);
    tile_index=calloc(tile_slots,sizeof *tile_index); assert(tile_index);
}
void edge_scene_frame(int shape,bool draw_scene,bool cursor,int fail,bool reverse) {
    struct Region pointer=cursor?(struct Region){8,30,CURSOR_WIDTH,CURSOR_HEIGHT}:(struct Region){0};
    const uint32_t *baseline=linux_surface_edge_baseline();
    struct EdgeSnapshot snapshot={0};
    if (draw_scene) {
        fail_snapshot=fail;
        if(baseline)snapshot=save_edges(last_cursor);
        fail_snapshot=0;
        begin_edges();
        memset(display->pixels,0,(size_t)display->stride*display->height*4);
        /* 游標各點的像素原本就與游標相同，只有第 (9,34) 點有細部輪廓。 */
        for(int dy=0;dy<CURSOR_HEIGHT;dy++)for(int dx=0;dx<=dy/2;dx++)
            display->pixels[(30+dy)*display->stride+8+dx]=!dx || dx==dy/2 ? PAPER : INK;
        bool reversed=fail==2 || reverse;
        if (reversed) linux_coverage(20,9,0x374859,0xffff);
        if(shape) {
            if (shape>=3) {
                /* 每象限一點或僅指定象限兩點，平均藍色皆相同。 */
                uint64_t samples=UINT64_C(0x0000001100000011);
                if (shape>3) {
                    unsigned q=(unsigned)(shape-4);
                    assert(q<4);
                    samples|=UINT64_C(2)<<((q/2)*32+(q%2)*4);
                }
                display->pixels[34*display->stride+9]=INK-1;
                linux_coverage(9,34-LINUX_STATUS_HEIGHT,INK+15,samples);
            } else {
                display->pixels[34*display->stride+9]=INK-0x010101;
                linux_coverage(9,34-LINUX_STATUS_HEIGHT,INK+0x010101,
                               shape==1?UINT64_C(0xffffffff):UINT64_C(0xffffffff00000000));
            }
            assert(display->pixels[34*display->stride+9]==INK);
        }
        if (!reversed) linux_coverage(20,9,0x374859,0xffff);
    } else if(baseline)cursor_edge_changes(last_cursor,pointer,baseline);
    pointer_x=8;pointer_y=30;pointer_visible=cursor;
    if(cursor)cursor_overlay(saved,false);
    if(draw_scene && baseline){fail_snapshot=fail;compare_edges(snapshot,baseline);fail_snapshot=0;}
    if(draw_scene)linux_surface_frame(false);
    else {
        struct DamageRegions source={.count=2,.areas={last_cursor,pointer}};
        linux_surface_changed(&source);
    }
    if(cursor)cursor_overlay(saved,true);
    last_cursor=pointer;
}
