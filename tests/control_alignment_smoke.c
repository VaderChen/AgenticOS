#include "../kernel/desktop.c"
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>

/* 使用桌面的實際字型與畫素合成，比較字形外接框和控制項的中心。 */
int main(int argc, char **argv) {
    assert(argc == 2 && linux_font_load(argv[1]) >= 2);
    enum { W = 200, H = 64 };
    static uint32_t pixels[W * H];
    Display screen = {.pixels = pixels, .stride = W};
    display = &screen;
    canvas = pixels;
    width = W; height = H;
    const char *labels[] = {"Details", "詳細內容", "lo", "p2p0"};
    for (unsigned i = 0; i < sizeof labels / sizeof *labels; ++i) {
        memset(pixels, 0, sizeof pixels);
        lang = i == 0 ? 0 : 1;
        int h = i < 2 ? 34 : 44;
        int w = i < 2 ? 122 : 160;
        row_label(10, 4, w, h, labels[i], 0xffffff, i < 2 ? 1 : 2, i < 2);
        int x0 = W, x1 = -1, y0 = H, y1 = -1;
        for (int y = 0; y < H; ++y) for (int x = 0; x < W; ++x) {
            if ((pixels[y * W + x] & 255) < 48) continue;
            if (x < x0) x0 = x;
            if (x > x1) x1 = x;
            if (y < y0) y0 = y;
            if (y > y1) y1 = y;
        }
        assert(x0 <= x1 && y0 <= y1);
        int dx = x0 + x1 - (20 + w - 1);
        int dy = y0 + y1 - (8 + h - 1);
        assert(abs(dy) <= 3 && (i >= 2 || abs(dx) <= 3));
        printf("%s：垂直偏差 %.1f px", labels[i], dy / 2.0);
        if (i < 2) printf("，水平偏差 %.1f px", dx / 2.0);
        puts("");
    }
}
