/* 確認邊角裁切、狀態列透明度，以及疊上游標後能取回原始圖層索引。 */
#undef NDEBUG
#include "../kernel/desktop.c"
#include <assert.h>
#include <string.h>

int main(void) {
    enum { W = 84, H = 65, STRIDE = W+9 };
    uint32_t pixels[STRIDE*H], original[STRIDE*H];
    uint32_t saved[CURSOR_HEIGHT][CURSOR_WIDTH];
    Display panel = {.pixels=pixels,.width=W,.height=H,.stride=STRIDE};
    display=&panel; width=W; height=H-LINUX_STATUS_HEIGHT;
    for (unsigned i=0;i<STRIDE*H;i++)
        original[i]=(i%3==0 ? GFX_ORB_PIXEL : i%3==1 ? 0xfe000000u|i : i*592733);
    for (unsigned rgb=0;rgb<2;rgb++) {
        panel.rgb=rgb;
        for (int y=0;y<H;y+=4) for (int x=0;x<W;x+=5) {
            memcpy(pixels,original,sizeof pixels);
            pointer_x=x; pointer_y=y;
            cursor_overlay(saved,false);
            for (int py=0;py<H;py++) for (int px=0;px<STRIDE;px++) {
                int dx=px-x,dy=py-y;
                uint32_t expected=original[py*STRIDE+px];
                if (px<W && dy>=0 && dy<CURSOR_HEIGHT && dx>=0 && dx<=dy/2)
                    expected=(py<LINUX_STATUS_HEIGHT ? 0xff000000u : 0) |
                             color(!dx || dx==dy/2 ? PAPER : INK);
                assert(pixels[py*STRIDE+px]==expected);
            }
            cursor_overlay(saved,true);
            assert(!memcmp(pixels,original,sizeof pixels));
        }
    }
}
