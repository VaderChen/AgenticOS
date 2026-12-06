/* 操作原生螢幕設定，並提供實際桌面 socket 給 CLI 查詢。 */
#include "window_occlusion_raster.c"
#include "../linux/desktop-open.h"
#include "../linux/display-color.h"
#include "../linux/magnifier.h"
#include <poll.h>
#include <stdio.h>
#include <unistd.h>

enum { WIDTH = 960, HEIGHT = 600 };
static uint32_t panel[WIDTH*HEIGHT], pixels[WIDTH*HEIGHT];

static void render(const char *path) {
    occlusion_begin(panel,WIDTH,HEIGHT);
    occlusion_draw_scene();
    occlusion_finish(pixels);
    if (!path) return;
    FILE *out = fopen(path,"wb");
    assert(out);
    fprintf(out,"P6\n%d %d\n255\n",WIDTH,HEIGHT);
    for (size_t i = 0; i < WIDTH*HEIGHT; ++i) {
        fputc(pixels[i]>>16&255,out);
        fputc(pixels[i]>>8&255,out);
        fputc(pixels[i]&255,out);
    }
    assert(!fclose(out));
}

static void tap(int x,int y) {
    const struct Window *window = window_get(WIN_DISPLAY);
    x += window->x+2;
    y += window->y+36+LINUX_STATUS_HEIGHT;
    linux_pointer(x,y,false,true);
    linux_pointer(x,y,true,true);
    linux_pointer(x,y,false,true);
}

int main(int argc,char **argv) {
    assert(argc == 2 && linux_font_load("/fonts") >= 2);
    screen_idle_start(hal.millis());
    desktop_set_language(1);
    render(NULL);
    if (window_get(WIN_WIFI)->open) window_close(WIN_WIFI);
    linux_open_panel(WIN_DISPLAY);
    tap(345,100);
    tap(60,167);
    tap(72,213);
    char status[80];
    assert(screen_idle_line(status,sizeof status) && !strcmp(status,"v1\t10\t1\t0\tnone\n"));
    for (unsigned lang = 0; lang < UI_LANGUAGE_COUNT; ++lang) {
        desktop_set_language(lang);
        assert(text_width(tr(T_screen_idle_lock))+36 < window_get(WIN_DISPLAY)->w-48);
        render(NULL);
    }
    desktop_set_language(1);
    if (getenv("AOS_DISPLAY_COLOR_SMOKE")) {
        display_color_load();
        assert(display_color_mode() == COLOR_FILTER_OFF);
        tap(60,25);
        tap(205,100);
        tap(85,141);
        assert(display_color_mode() == COLOR_FILTER_GRAYSCALE);
        tap(85,183);
        assert(display_color_mode() == COLOR_FILTER_INVERT);
        on_key(KEY_LEFT_CTRL,true);
        on_key(KEY_RIGHT_SUPER,true);
        on_key(KEY_COPY,true);
        on_key(KEY_COPY,true);
        on_key(KEY_COPY,false);
        on_key(KEY_RIGHT_SUPER,false);
        on_key(KEY_LEFT_CTRL,false);
        assert(display_color_mode() == COLOR_FILTER_OFF);
        display_color_load();
        assert(display_color_request("status",status,sizeof status) && !strcmp(status,"v1\toff\tinvert\n"));
        assert(display_color_request("set\tunknown",status,sizeof status) && !strcmp(status,"E\tinvalid\n"));
        for (unsigned lang = 0; lang < UI_LANGUAGE_COUNT; ++lang) {
            desktop_set_language(lang);
            render(NULL);
        }
        desktop_set_language(1);
    }
    if (getenv("AOS_MAGNIFIER_SMOKE")) {
        assert(magnifier_zoom() == 1);
        tap(60,25);
        tap(485,100);
        tap(88,176);
        assert(magnifier_zoom() == 3);
        on_key(KEY_LEFT_CTRL,true);
        on_key(KEY_LEFT_SUPER,true);
        on_key(KEY_M,true);
        on_key(KEY_M,true);
        on_key(KEY_M,false);
        assert(magnifier_zoom() == 1);
        on_key(KEY_M,true);
        on_key(KEY_M,false);
        assert(magnifier_zoom() == 3);
        on_key(KEY_EQUAL,true);
        on_key(KEY_EQUAL,false);
        assert(magnifier_zoom() == 4);
        on_key(KEY_MINUS,true);
        on_key(KEY_MINUS,false);
        on_key(KEY_LEFT_SUPER,false);
        on_key(KEY_LEFT_CTRL,false);
        assert(magnifier_zoom() == 3);
        for (unsigned lang = 0; lang < UI_LANGUAGE_COUNT; ++lang) {
            desktop_set_language(lang);
            render(NULL);
        }
        desktop_set_language(1);
    }
    render(argv[1]);
    desktop_open_start();
    FILE *ready = fopen("/tmp/idle-ready","w");
    assert(ready && !fclose(ready));
    uint64_t end = hal.millis()+12000;
    while (hal.millis() < end && access("/tmp/idle-done",F_OK)) {
        struct pollfd waiters[DESKTOP_OPEN_FDS];
        desktop_open_waiters(waiters);
        poll(waiters,DESKTOP_OPEN_FDS,20);
        desktop_open_poll(waiters,hal.millis(),true);
    }
    assert(!access("/tmp/idle-done",F_OK));
    puts("Screen idle settings panel and desktop socket passed.");
}
