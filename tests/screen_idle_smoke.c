/* 操作原生螢幕設定，並提供實際桌面 socket 給 CLI 查詢。 */
#include "window_occlusion_raster.c"
#include "../linux/desktop-open.h"
#include "../linux/display-color.h"
#include "../linux/display-motion.h"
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
static void tap_hint(unsigned title) {
    render(NULL);
    struct ControlRect box=occlusion_hint_box(WIN_DISPLAY,title);
    assert(box.w>=40 && box.h>=36);
    const struct Window *window=window_get(WIN_DISPLAY);
    tap(box.x-window->x-2+box.w/2,box.y-window->y-36+box.h/2);
}
static void tap_back(void) {
    tap_hint(T_back);
    render(NULL);
    assert(!occlusion_hint_box(WIN_DISPLAY,T_back).w);
}

static void verify_motion(void) {
    char status[80];
    display_motion_load();
    assert(!display_motion_reduced());
    tap_back();
    tap_hint(T_display_motion);
    tap(85,163);
    assert(display_motion_reduced());
    display_motion_load();
    assert(display_motion_request("status",status,sizeof status) && !strcmp(status,"v1\t1\n"));
    assert(display_motion_request("invalid",status,sizeof status) && !strcmp(status,"E\tinvalid\n"));
    assert(display_motion_reduced());
    for (unsigned locale = 0; locale < UI_LANGUAGE_COUNT; ++locale) {
        desktop_set_language(locale);
        render(NULL);
        assert(occlusion_hint_box(WIN_DISPLAY,T_back).w == 40);
    }
    desktop_set_language(1);
    window_close(WIN_DISPLAY);
    on_frame(HOME_APPEARANCE,"classic-orb");
    assert(home_classic() && home_visible() && !home_animating());
    recording = true;
    orb_sample = 812;
    envelope = 25;
    occlusion_begin(panel,WIDTH,HEIGHT);
    home_draw_glow();
    update_gpu_glow();
    assert(gpu_orb.tick == 0 && gpu_orb.level == 0);
    struct OrbSpec before = gpu_orb;
    memcpy(pixels,panel,sizeof panel);
    orb_sample = 8751;
    envelope = 98;
    occlusion_begin(panel,WIDTH,HEIGHT);
    home_draw_glow();
    update_gpu_glow();
    assert(!memcmp(panel,pixels,sizeof panel));
    assert(!memcmp(&before,&gpu_orb,sizeof before) && recording && !home_animating());
    recording = false;
    assert(linux_open_display_motion());
    on_key(KEY_UP,true);
    on_key(KEY_UP,false);
    on_key(KEY_ENTER,true);
    on_key(KEY_ENTER,false);
    assert(!display_motion_reduced());
    window_close(WIN_DISPLAY);
    assert(home_animating());
    assert(display_motion_request("on",status,sizeof status) && !strcmp(status,"v1\t1\n"));
    puts("四語動態效果設定、持久偏好、靜止的軟體與 GPU 光球參數及恢復排程通過。");
}

static void verify_night_light(void) {
    char status[80];
    night_light_load();
    assert(!night_light_enabled());
    window_close(WIN_DISPLAY);
    linux_open_panel(WIN_DISPLAY);
    tap_hint(T_night_light);
    tap(80,77);
    assert(night_light_enabled() && graphics_warmth(display_output_colors())==50);
    const struct Window *window = window_get(WIN_DISPLAY);
    int left = window->x+2, y = window->y+36+LINUX_STATUS_HEIGHT+160;
    linux_pointer(left+60,y,false,true);
    linux_pointer(left+60,y,true,true);
    linux_pointer(left+window->w-36,y,true,true);
    assert(graphics_warmth(display_output_colors())==100);
    assert(display_color_request("night\tstatus",status,sizeof status) && !strcmp(status,"v1\t1\t50\n"));
    linux_pointer(left+window->w-36,y,false,true);
    night_light_load();
    assert(graphics_warmth(display_output_colors())==100);
    linux_pointer(left+window->w/2,y,true,false);
    linux_pointer(left+32,y,true,false);
    linux_pointer(left+32,y,false,false);
    night_light_load();
    assert(graphics_warmth(display_output_colors())==1);
    on_key(KEY_END,true);
    on_key(KEY_END,false);
    assert(graphics_warmth(display_output_colors())==100);
    on_key(KEY_HOME,true);
    on_key(KEY_HOME,false);
    assert(graphics_warmth(display_output_colors())==1);
    assert(display_color_request("night\tset\t101",status,sizeof status) && !strcmp(status,"E\tinvalid\n"));
    assert(graphics_warmth(display_output_colors())==1);
    for (unsigned locale=0;locale<UI_LANGUAGE_COUNT;++locale) {
        desktop_set_language(locale);
        render(NULL);
        assert(occlusion_hint_box(WIN_DISPLAY,T_back).w==40);
    }
    desktop_set_language(1);
    puts("夜間暖色開關、滑鼠與觸控拖曳、放開才儲存、鍵盤與四語畫面通過。");
}

int main(int argc,char **argv) {
    assert(argc == 2 && linux_font_load("/fonts") >= 2);
    screen_idle_start(hal.millis());
    desktop_set_language(1);
    render(NULL);
    if (window_get(WIN_WIFI)->open) window_close(WIN_WIFI);
    linux_open_panel(WIN_DISPLAY);
    tap_hint(T_screen_idle_settings);
    tap(60,167);
    tap(72,213);
    char status[80];
    assert(screen_idle_line(status,sizeof status) && !strcmp(status,"v1\t10\t1\t0\tnone\n"));
    for (unsigned lang = 0; lang < UI_LANGUAGE_COUNT; ++lang) {
        desktop_set_language(lang);
        assert(text_width(tr(T_screen_idle_lock))+36 < window_get(WIN_DISPLAY)->w-48);
        render(NULL);
        assert(occlusion_hint_box(WIN_DISPLAY,T_back).w==40);
    }
    desktop_set_language(1);
    if (getenv("AOS_DISPLAY_COLOR_SMOKE")) {
        display_color_load();
        assert(display_color_mode() == COLOR_FILTER_OFF);
        tap_back();
        tap_hint(T_display_color_filters);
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
            assert(occlusion_hint_box(WIN_DISPLAY,T_back).w==40);
        }
        desktop_set_language(1);
    }
    if (getenv("AOS_MAGNIFIER_SMOKE")) {
        assert(magnifier_zoom() == 1);
        tap_back();
        tap_hint(T_display_magnifier);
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
            assert(occlusion_hint_box(WIN_DISPLAY,T_back).w==40);
        }
        desktop_set_language(1);
    }
    if (getenv("AOS_DISPLAY_MOTION_SMOKE")) verify_motion();
    if (getenv("AOS_NIGHT_LIGHT_SMOKE")) verify_night_light();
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
