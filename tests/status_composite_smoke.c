/* 不透明狀態列不必讀回影片，半透明像素仍依預乘色彩合成。 */
#undef NDEBUG
#include "../kernel/desktop.c"
#include <assert.h>
#include <stdio.h>

bool wallpaper_video_owns_dma(void) { return false; }
bool graphics_supports_video_effects(void) { return false; }

int main(void) {
    enum { W = 83, H = 61, STRIDE = W + 9 };
    static uint32_t pixels[STRIDE * H];
    Display screen = {.width=W, .height=H, .stride=STRIDE, .pixels=pixels};
    display = &screen;
    width = W;
    for (unsigned i=0; i<STRIDE*H; ++i) pixels[i]=(i*31791u)&0xffffff;
    for (unsigned a=0; a<256; ++a) {
        struct EdgePixel edge = {.x=a%W, .y=a%LINUX_STATUS_HEIGHT};
        uint32_t rgb[4], under=status_under(edge.x,edge.y);
        for (unsigned q=0; q<4; ++q) {
            uint32_t p=edge.quad[q]=((q==a%4 ? a : 255u)<<24) | (0x241326u*(q+1));
            assert(linux_resolve_pixel(edge.x,edge.y,p)==status_over(p,under));
        }
        linux_edge_colors(&edge,rgb);
        for (unsigned q=0; q<4; ++q) assert(rgb[q]==status_over(edge.quad[q],under));
    }
    layer=&dma_layer_key;
    layer_count=1;
    pixels[STRIDE*LINUX_STATUS_HEIGHT]=GFX_LAYER_TAG;
    struct EdgePixel edge={.quad={0xffffffffu,0xff123456u,0xff010203u,0xff000000u}};
    uint32_t rgb[4];
    assert(linux_resolve_pixel(0,0,edge.quad[1])==0x123456u);
    linux_edge_colors(&edge,rgb);
    assert(!dma_needs_pixels);
    edge.quad[2]=0xfe010203u;
    linux_edge_colors(&edge,rgb);
    assert(dma_needs_pixels);
    puts("狀態列 256 階透明度、邊緣取樣與影片讀回檢查通過");
}
