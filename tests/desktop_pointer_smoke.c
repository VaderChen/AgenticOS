/* 確認邊角裁切、狀態列透明度，以及疊上游標後能取回原始圖層索引。 */
#undef NDEBUG
#include "../kernel/desktop.c"
#include <assert.h>
#include <string.h>

int main(void) {
    enum { W = 84, H = 65, STRIDE = W+9 };
    uint32_t pixels[STRIDE*H], original[STRIDE*H];
    uint32_t saved[CURSOR_HEIGHT][CURSOR_WIDTH];
    unsigned before=0,after=0;
    Display panel = {.pixels=pixels,.width=W,.height=H,.stride=STRIDE};
    display=&panel; width=W; height=H-LINUX_STATUS_HEIGHT;
    for (unsigned i=0;i<STRIDE*H;i++)
        original[i]=(i%3==0 ? GFX_ORB_PIXEL : i%3==1 ? 0xfe000000u|i : i*592733);
    for (pointer_shape=POINTER_ARROW; pointer_shape<POINTER_SHAPES; ++pointer_shape)
    for (unsigned rgb=0;rgb<2;rgb++) {
        panel.rgb=rgb;
        for (int y=0;y<H;y+=4) for (int x=0;x<W;x+=5) {
            memcpy(pixels,original,sizeof pixels);
            pointer_x=x; pointer_y=y;
            struct Region region=pointer_region();
            assert(region.x+region.w<=W && region.y+region.h<=H);
            if (pointer_shape==POINTER_ARROW) assert(region.w<=8);
            int left=x-cursor_hot_x(pointer_shape), top=y-cursor_hot_y(pointer_shape);
            if (left<0) left=0;
            if (top<0) top=0;
            before+=clamp(W-left,0,CURSOR_WIDTH)*clamp(H-top,0,CURSOR_HEIGHT);
            after+=region.w*region.h;
            cursor_overlay(saved,false);
            for (int py=0;py<H;py++) for (int px=0;px<STRIDE;px++) {
                int dx=px-x,dy=py-y;
                uint32_t expected=original[py*STRIDE+px];
                unsigned pixel=cursor_pixel(pointer_shape,dx+cursor_hot_x(pointer_shape),dy+cursor_hot_y(pointer_shape));
                if (pointer_shape==POINTER_ARROW)
                    assert(pixel==(dy>=0 && dy<16 && dx>=0 && dx<=dy/2 ? (!dx || dx==dy/2 ? 1u:2u) : 0u));
                assert(pointer_pixel(px,py,false)==pixel);
                if (px<W && pixel) {
                    assert((unsigned)px-region.x<region.w && (unsigned)py-region.y<region.h);
                }
                if (px<W && pixel)
                    expected=(py<LINUX_STATUS_HEIGHT ? 0xff000000u : 0) |
                             color(pixel==1 ? PAPER : INK);
                assert(pixels[py*STRIDE+px]==expected);
            }
            cursor_overlay(saved,true);
            assert(!memcmp(pixels,original,sizeof pixels));
        }
    }
    assert(after<before);
    printf("游標更新區域合計 %u → %u 像素\n",before,after);
}
