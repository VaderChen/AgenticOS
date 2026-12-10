/* 同一組輪廓切換面板比例後，檢查邏輯像素、圖層重算與四象限資料。 */
#undef NDEBUG
#include "../kernel/desktop.c"
#include <assert.h>
#include <stdio.h>

enum { SW=32, SH=64, STRIDE=36 };
static struct FrameSpec frame = {.sw=SW,.sh=SH};
static bool apple_host;
bool linux_host_fullscreen_supported(void) { return apple_host; }
bool linux_surface_uses_edge_patches(void) {
    unsigned sx,sy;
    return graphics_edge_scale(&frame,&sx,&sy);
}
void windows_size(int w,int h) { assert(w==SW && h==SH-LINUX_STATUS_HEIGHT); }

static void paint(uint32_t *pixels,bool bar) {
    static uint32_t background[] = {0x456789,0x070809};
    canvas = pixels;
    drawing_bar = bar;
    layer = background;
    layer_count = 2;
    layer_rgba = 0;
    layer_blended = false;
    for (unsigned i=0; i<SH*STRIDE; ++i)
        pixels[i] = i%4 ? GFX_LAYER_TAG+(i%2) : 0x8a4398ef;
    canvas_viewport(-2,1,1,1,21,12);
    const uint64_t masks[] = {0,UINT64_MAX,0x0000ffff0000ffffULL,0x55185a33b57e4668ULL};
    for (unsigned pass=0; pass<2; ++pass)
        for (int y=-2; y<15; ++y)
            for (int x=-3; x<35; ++x)
                linux_coverage(x,y,pass ? 0x629aed : THEME_BRUSH_BASE,masks[((unsigned)(x+y)+pass)%4]);
}

static void check_bitmap(uint32_t *pixels,bool bar) {
    static uint32_t reference[SH*STRIDE];
    uint8_t alpha[19*12];
    for (size_t i=0; i<sizeof alpha; ++i)
        alpha[i]=i%3==0 ? 0 : i%3==1 ? 255 : (uint8_t)(i*51);
    static const int positions[][2]={{-5,-3},{3,4},{SW-9,SH-5},{SW+1,1}};
    for (unsigned c=0; c<2; ++c) {
        canvas_viewport(-2,1,1,1,c ? 21 : 0,c ? 10 : 0);
        drawing_bar=bar;
        layer_count=0;
        for (unsigned i=0; i<sizeof positions/sizeof *positions; ++i)
            for (int bold=0; bold<=1; ++bold) {
                for (unsigned n=0; n<SH*STRIDE; ++n) pixels[n]=reference[n]=0x8a2300ef+n;
                int x=positions[i][0], y=positions[i][1];
                canvas=reference;
                for (int row=0; row<12; ++row) {
                    if (bold) linux_blend_bold_row(x,y+row,THEME_BRUSH_BASE,alpha+19*row,15);
                    else linux_blend_row(x,y+row,THEME_BRUSH_BASE,alpha+19*row,15);
                }
                canvas=pixels;
                if (bold) assert(linux_try_blend_bitmap(x+1,y,THEME_BRUSH_BASE,alpha,15,12,19));
                assert(linux_try_blend_bitmap(x,y,THEME_BRUSH_BASE,alpha,15,12,19));
                assert(!memcmp(reference,pixels,sizeof reference));
            }
    }
    canvas_viewport(0,0,0,0,0,0);
    if (!bar) {
        layer_count=1;
        pixels[0]=GFX_LAYER_TAG;
        assert(!linux_try_blend_bitmap(0,0,0,alpha,15,12,19));
        pixels[0]=0x123456;
        assert(linux_try_blend_bitmap(0,0,0,alpha,15,12,19));
        layer_count=0;
    }
    if (!average_coverage) {
        linux_coverage(0,0,0x123456,UINT64_C(0xaaf06c9388552db9));
        assert(edge_count && !linux_try_blend_bitmap(0,0,0,alpha,15,12,19));
    }
}

int main(void) {
    static uint32_t pixels[SH*STRIDE],reference[SH*STRIDE];
    static struct EdgePixel reference_edges[SW*SH];
    static Display panel = {.width=SW,.height=SH,.stride=STRIDE,.pixels=pixels};
    display = &panel;
    const struct { unsigned w,h,rotation; bool quadrants; } modes[] = {
        {SW,SH,0,false},{2*SW,2*SH,0,true},{3*SW,3*SH,0,false},
        {2*SH,4*SW,90,true},{57,36,270,false},{4*SW,4*SH,180,true}
    };
    for (unsigned m=0; m<sizeof modes/sizeof *modes; ++m) {
        frame.dw=modes[m].w; frame.dh=modes[m].h; frame.rotation=modes[m].rotation;
        for (unsigned f=0; f<4; ++f) {
            panel.rgb=f&1;
            apple_host=false; bind_linux_display(); paint(pixels,f&2);
            assert(!linux_coverage_uses_average() && edge_count);
            uint8_t opaque=255;
            assert(!linux_try_blend_bitmap(0,0,0,&opaque,1,1,1));
            unsigned count=edge_count;
            assert(count<=SW*SH);
            memcpy(reference_edges,edges,count*sizeof *edges);
            bool blended=layer_blended;
            memcpy(reference,pixels,sizeof pixels);
            apple_host=true; bind_linux_display(); paint(pixels,f&2);
            assert(linux_coverage_uses_average()!=modes[m].quadrants);
            if (modes[m].quadrants)
                assert(edge_count==count && !memcmp(reference_edges,edges,count*sizeof *edges));
            else assert(!edge_count);
            assert(blended==layer_blended && !memcmp(reference,pixels,sizeof pixels));
            begin_edges();
            check_bitmap(pixels,f&2);
        }
    }
    free(tile_index); free(edges); free(edge_tiles);
    puts("面板比例切換、四象限、裁切、色序、狀態列與保留圖層逐像素比對通過。");
}
