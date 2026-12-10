/* 驗證 Apple 宿主重用狀態列背景時，輸出與逐像素解析相同。 */
#undef NDEBUG
#include "../kernel/desktop.c"
#include <assert.h>
#include <stdio.h>

static bool hosted;
bool linux_host_fullscreen_supported(void) { return hosted; }

static void check_row(void) {
    capture_status_backdrop();
    for (int x=0;x<width;++x) {
        uint32_t a=surface_color(canvas[x<5 ? 0 : x-5]);
        uint32_t b=surface_color(canvas[x+5<width ? x+5 : width-1]);
        uint32_t expected=0;
        for (unsigned shift=0;shift<24;shift+=8)
            expected|=((((a>>shift)&255)+((b>>shift)&255))/2)<<shift;
        assert(status_backdrop[x]==expected);
    }
}

int main(void) {
    static uint32_t row[MAX_W], image[]={0x123456,0xaabbee};
    canvas=row;
    for (unsigned pass=0;pass<2;++pass) {
        hosted=pass!=0;
        const int widths[]={1,9,10,11,127,MAX_W,127};
        for (unsigned k=0;k<sizeof widths/sizeof *widths;++k) {
            width=widths[k];
            layer=NULL;
            layer_count=0;
            for (int x=0;x<width;++x) row[x]=(x*317u)&0xffffff;
            check_row();
            check_row();
            row[width-1]^=0x800011;
            check_row();
            row[width/2]=GFX_LAYER_TAG;
            check_row();
            layer=image;
            layer_count=2;
            for (unsigned order=0;order<2;++order) {
                layer_rgba=order;
                check_row();
                image[0]^=0x8c117e;
                check_row();
            }
            row[width/2]=GFX_LAYER_TAG+2;
            check_row();
        }
    }
    puts("狀態列背景的重複列、寬度、圖層內容、色序及邊界皆逐像素相符。");
    return 0;
}
