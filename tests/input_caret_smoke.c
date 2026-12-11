/* 使用桌面的實際文字排版與畫素繪製，藉由固定時鐘核對插入游標。 */
#undef NDEBUG
#include "../kernel/desktop.c"
#include <assert.h>
#include <stdio.h>
#include <string.h>

enum { W = 200, H = 360, CELL = 8 };
static uint32_t pixels[W * H];
static uint64_t milliseconds;
static bool keyboard;
static uint64_t clock_ms(void) { return milliseconds; }
const Hardware hal = {.millis = clock_ms};
const uint8_t font_width[65536], font_bitmap[32];

bool keyboard_covers(int x,int y,int w,int h) { return keyboard && x>=0 && x<w && y>h/4 && y<h; }
bool keyboard_visible(void) { return keyboard; }
int linux_font_advance(unsigned cp) { return cp >= 128 ? CELL * 2 : CELL; }
int linux_font_draw(int x, int y, unsigned cp, uint32_t tint, int scale) {
    rect(x, y, (linux_font_advance(cp) - 1) * scale, 12 * scale, tint);
    return true;
}

static void frame(uint64_t now) {
    milliseconds = now;
    dirty = true;
    input_caret_tick(now);
    input_caret_frame();
    rect(0, 0, W, H, PAPER);
    dirty = false;
}
static uint32_t pixel(int x, int y) { return pixels[y * W + x]; }

static void check_local_damage(void) {
    enum { STRIDE = W + 9, ROWS = H + LINUX_STATUS_HEIGHT };
    static uint32_t padded[STRIDE * ROWS], before[W * ROWS], after[W * ROWS];
    Display panel = {.pixels = padded, .width = W, .height = ROWS, .stride = STRIDE, .rgb = true};
    display = &panel;
    desktop_pixels = padded + LINUX_STATUS_HEIGHT * STRIDE;
    frame(4000);
    input_caret_reset();
    input_draw_line(15, 20, 190, "test", NULL, true);
    input_caret_finish();
    for (unsigned y = 0; y < H; ++y) {
        uint32_t *row = desktop_pixels + y * STRIDE;
        memcpy(row, pixels + y * W, W * sizeof *row);
        row[W] = 0x345678;
        memcpy(before + (y + LINUX_STATUS_HEIGHT) * W, row, W * sizeof *row);
    }
    assert(input_caret_tick(4500) && !dirty);
    unsigned changed = 0;
    for (unsigned y = 0; y < H; ++y) {
        const uint32_t *row = desktop_pixels + y * STRIDE;
        unsigned offset = (y + LINUX_STATUS_HEIGHT) * W;
        assert(row[W] == 0x345678);
        for (unsigned x = 0; x < W; ++x) changed += row[x] != before[offset + x];
        memcpy(after + offset, row, W * sizeof *row);
    }
    assert(changed == CARET_PIXELS);
    /* 沿用滑鼠移動使用的區域限定，結果須與完整比對一致。 */
    struct Region area = caret_rect;
    area.y += LINUX_STATUS_HEIGHT;
    struct DamageRegions source = {.count = 1, .areas = {area}};
    for (unsigned rotation = 0; rotation < 360; rotation += 90) {
        struct FrameSpec f = {.sw = W, .sh = ROWS, .bar_height = LINUX_STATUS_HEIGHT,
                              .dw = 2 * (rotation % 180 ? ROWS : W),
                              .dh = 2 * (rotation % 180 ? W : ROWS), .rotation = rotation};
        struct DamageHistory full = {0}, limited = {0};
        struct DamageRegions expected, actual;
        graphics_damage_regions(&full, &f, before, NULL, &expected);
        graphics_damage_from(&limited, &f, before, NULL, &actual, &source, 0);
        struct Region a = graphics_damage_regions(&full, &f, after, NULL, &expected);
        struct Region b = graphics_damage_from(&limited, &f, after, NULL, &actual, &source, 0);
        assert(!memcmp(&a, &b, sizeof a) && expected.count == 1 && actual.count == 1);
        assert(!memcmp(expected.areas, actual.areas, sizeof a));
        assert(!memcmp(limited.screen, after, sizeof after));
        free(full.screen);
        free(limited.screen);
    }
}

int main(void) {
    Display panel = {.pixels = pixels, .width = W, .height = H, .stride = W};
    display = &panel;
    canvas = desktop_pixels = pixels;
    width = W;
    height = H;

    frame(100);
    input_draw_line(12, 20, 180, "", "Input", true);
    input_caret_finish();
    assert(pixel(12, 19) == ACCENT && pixel(14, 19) == PAPER);
    assert(pixel(16, 21) == DIM && input_caret_wait(500, 500) == 100);
    assert(!input_caret_tick(599));
    assert(input_caret_tick(600) && !dirty && pixel(12, 19) == PAPER);
    milliseconds = 650;
    input_caret_reset();
    frame(650);
    input_draw_line(12, 20, 180, "中a", NULL, true);
    input_caret_finish();
    assert(pixel(12 + 3 * CELL, 19) == ACCENT);

    frame(700);
    input_draw_line(12, 20, 39, "前中a", NULL, true);
    input_caret_finish();
    assert(pixel(12 + 3 * CELL, 19) == ACCENT);
    frame(750);
    input_draw_line(12, 20, 39, "前中a", NULL, false);
    input_caret_finish();
    assert(pixel(12 + 3 * CELL, 19) == PAPER && input_caret_wait(1000, 500) == 500);

    frame(1300);
    desktop_wrap_input(12, 20, 60, "one\ntwo\nthree\nfour", 20, 63, true);
    input_caret_finish();
    assert(pixel(12 + 4 * CELL, 41) == ACCENT);
    frame(1350);
    desktop_wrap_input(12, 20, 60, "one\ntwo\n", 20, 63, true);
    input_caret_finish();
    assert(pixel(12, 41) == ACCENT);

    keyboard = true;
    frame(1400);
    linux_viewport(4, 70, 4, 70, 100, 180);
    input_draw_line(12, 35, 88, "***", NULL, true);
    linux_viewport(0, 0, 0, 0, 0, 0);
    assert(pixel(16 + 3 * CELL, 104) == PAPER);
    assert(input_caret_preview(12, H - KEYBOARD_HEIGHT - KEYBOARD_BAR_HEIGHT + 8, W - 16));
    input_caret_finish();
    assert(!memcmp(caret_preview, "***", 4));
    assert(pixel(12 + 3 * CELL, H - KEYBOARD_HEIGHT - KEYBOARD_BAR_HEIGHT + 6) == ACCENT);
    assert(!input_caret_preview(12, 110, 160));

    frame(1450);
    input_draw_line(12, 20, 180, "a", NULL, true);
    input_caret_finish();
    assert(pixel(12 + CELL, 19) == ACCENT && !input_caret_preview(12, 110, 160));

    keyboard = false;
    frame(1475);
    input_draw_line(12, 20, 180, "", NULL, true);
    rect(0, 24, W, 36, TINT);
    input_caret_finish();
    assert(pixel(12, 19) == ACCENT && pixel(12, 28) == TINT);
    assert(input_caret_tick(1975) && !dirty && pixel(12, 19) == PAPER && pixel(12, 28) == TINT);
    assert(input_caret_tick(2475) && !dirty && pixel(12, 19) == ACCENT && pixel(12, 28) == TINT);

    frame(2525);
    input_draw_line(12, 20, 180, "", NULL, true);
    rect(0, 0, W, 50, TINT);
    input_caret_finish();
    assert(!input_caret_tick(2999) && input_caret_wait(2999, 1000) == 1000);

    frame(3000);
    pixels[19 * W + 12] = GFX_ORB_PIXEL;
    input_draw_line(12, 20, 180, "", NULL, true);
    input_caret_finish();
    assert(pixel(12, 19) == ACCENT && !caret_rect.w);
    assert(!input_caret_tick(3500) && dirty);

    frame(3600);
    input_caret_finish();
    frame(3700);
    linux_viewport(0, 0, 13, 24, W - 13, H - 24);
    input_draw_line(12, 20, 180, "", NULL, true);
    linux_viewport(0, 0, 0, 0, 0, 0);
    input_caret_finish();
    assert(pixel(13, 24) == ACCENT && pixel(13, 38) == ACCENT);
    assert(pixel(12, 24) == PAPER && pixel(13, 23) == PAPER && pixel(13, 39) == PAPER);
    assert(input_caret_tick(4200) && !dirty && pixel(13, 24) == PAPER);

    frame(4210);
    input_draw_line(12, 50, 180, "中a", NULL, true);
    input_caret_finish();
    assert(pixel(12 + 3 * CELL, 49) == ACCENT);
    assert(input_caret_wait(4250, 500) == 460);
    frame(4650);
    input_draw_line(12, 50, 180, "中a", NULL, true);
    input_caret_finish();
    assert(!input_caret_tick(4709) && input_caret_tick(4710));
    assert(!dirty && pixel(12 + 3 * CELL, 49) == PAPER);

    check_local_damage();
    puts("游標的閃爍、裁切、遮擋、焦點切換、鍵盤預覽及四種方向的局部更新測試通過。");
}
