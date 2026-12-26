/* 操作原生螢幕設定，並提供實際桌面 socket 給 CLI 查詢。 */
#include "window_occlusion_raster.c"
#include "../linux/shell/desktop-open.h"
#include "../linux/display/display-color.h"
#include "../linux/display/display-motion.h"
#include "../linux/display/magnifier.h"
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
    assert(occlusion_hint_box(WIN_DISPLAY,T_screen_off).w);
}

static void verify_awake(const char *screenshot) {
    tap_hint(T_keep_awake);
    const struct Window *window = window_get(WIN_DISPLAY);
    int x = window->x+window->w-3, y = window->y+window->h-3;
    assert(windows_press(x,y,NULL));
    assert(window_resizing(WIN_DISPLAY));
    assert(windows_move(x-WIDTH/2,y-HEIGHT/2,true) && windows_move(x-WIDTH/2,y-HEIGHT/2,false));
    assert(window->w == window->min_w && window->h == window->min_h);
    tap(window->w-75,116);
    char status[80];
    assert(screen_awake_request("status",status,sizeof status) &&
           !strcmp(status,"v1\ttimed\t1800\t0\t1\n"));
    for (unsigned lang = 0; lang < UI_LANGUAGE_COUNT; ++lang) {
        desktop_set_language(lang);
        render(NULL);
        int option = (window->w-4-50)/2-8;
        assert(text_width(tr(T_keep_awake_off)) < option);
        assert(text_width(tr(T_keep_awake_session)) < option);
        assert(occlusion_hint_box(WIN_DISPLAY,T_back).h == 36);
    }
    desktop_set_language(1);
    render(screenshot);
    on_key(KEY_RIGHT,true); on_key(KEY_RIGHT,false);
    on_key(KEY_SPACE,true); on_key(KEY_SPACE,false);
    assert(screen_awake_request("status",status,sizeof status) &&
           !strcmp(status,"v1\ttimed\t3600\t0\t1\n"));
    tap(window->w-75,160);
    assert(screen_awake_request("status",status,sizeof status) &&
           !strcmp(status,"v1\tsession\t0\t0\t1\n"));
    uint64_t now = hal.millis();
    screen_idle_activity(now);
    screen_idle_poll(now+600001,false);
    assert(screen_idle_line(status,sizeof status) && !strcmp(status,"v1\t10\t1\t1\tnone\n"));
    tap(65,116);
    assert(screen_awake_request("status",status,sizeof status) && !strcmp(status,"v1\toff\t0\t0\t0\n"));
    assert(!screen_awake_request("for\t86401",status,sizeof status));
    assert(screen_awake_request("for\t1",status,sizeof status));
    assert(screen_idle_wait(hal.millis(),600001) <= 1000);
    sleep(1);
    now = hal.millis();
    screen_idle_poll(now,false);
    assert(screen_idle_wait(now,600001) == 600000);
    assert(screen_awake_request("status",status,sizeof status) && !strcmp(status,"v1\toff\t0\t0\t0\n"));
    assert(screen_awake_request("session",status,sizeof status));
    FILE *mark = fopen("/etc/agenticos/screen-locked","w");
    assert(mark && fputs("user=operator\n",mark) >= 0 && !fclose(mark));
    screen_guard_restore();
    assert(screen_guard_active());
    screen_idle_poll(hal.millis(),false);
    assert(screen_awake_request("status",status,sizeof status) && !strcmp(status,"v1\toff\t0\t0\t0\n"));
    assert(!unlink("/etc/agenticos/screen-locked"));
    screen_guard_restore();
    assert(!screen_guard_active());
    assert(screen_awake_request("session",status,sizeof status));
    screen_idle_start(hal.millis());
    assert(screen_awake_request("status",status,sizeof status) && !strcmp(status,"v1\toff\t0\t0\t0\n"));
    assert(screen_idle_line(status,sizeof status) && !strcmp(status,"v1\t10\t1\t0\tnone\n"));
    puts("保持螢幕開啟的四語 GUI、定時到期、恢復計時、鎖定與服務重啟測試通過。");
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

static void verify_night_light_schedule(void) {
    char status[80];
    assert(display_color_request("night\tset\t50",status,sizeof status));
    night_light_panel_open();
    tap(80,219);
    night_light_tick(22*60-1);
    assert(!night_light_enabled());
    night_light_tick(22*60);
    assert(graphics_warmth(display_output_colors())==50);
    night_light_tick(0);
    assert(night_light_enabled());
    night_light_tick(7*60);
    assert(!night_light_enabled());
    on_key(KEY_TAB,true);
    on_key(KEY_TAB,false);
    on_key(KEY_SPACE,true);
    on_key(KEY_SPACE,false);
    on_key(KEY_UP,true);
    on_key(KEY_UP,false);
    int w=window_get(WIN_DISPLAY)->w-4;
    tap(w-62,220);
    tap_hint(T_night_light_end);
    tap(w-65,170);
    tap(w-62,267);
    assert(display_color_request("night\tschedule-status",status,sizeof status) &&
           !strcmp(status,"v2\t0\t50\t1\t22:00\t07:00\n"));
    tap_hint(T_monitor_save);
    night_light_load();
    night_light_tick(21*60);
    assert(display_color_request("night\tschedule-status",status,sizeof status) &&
           !strcmp(status,"v2\t1\t50\t1\t21:00\t07:01\n"));
    night_light_tick(7*60+1);
    assert(!night_light_enabled());
    assert(display_color_request("night\tschedule\t21:00\t21:00",status,sizeof status) &&
           !strcmp(status,"E\tinvalid\n"));
    assert(display_color_request("night\tschedule\t24:00\t00:00",status,sizeof status) &&
           !strcmp(status,"E\tinvalid\n"));
    assert(display_color_request("night\tschedule\t09:14\t13:40",status,sizeof status));
    night_light_tick(9*60+13);
    assert(!night_light_enabled());
    night_light_tick(9*60+14);
    assert(night_light_enabled());
    night_light_tick(13*60+40);
    assert(!night_light_enabled());
    assert(display_color_request("night\toff",status,sizeof status) && !strcmp(status,"v1\t0\t50\n"));
    assert(display_color_request("night\tschedule-status",status,sizeof status) &&
           !strcmp(status,"v2\t0\t50\t0\t09:14\t13:40\n"));
    for (unsigned language = 0; language < UI_LANGUAGE_COUNT; ++language) {
        desktop_set_language(language);
        render(NULL);
        assert(occlusion_hint_box(WIN_DISPLAY,T_monitor_save).w==40);
    }
    desktop_set_language(1);
    puts("夜間暖色的跨午夜與白天時段、鍵鼠修改、持久設定、四語及手動覆寫通過。");
}

static void verify_text_size(const char *screenshot) {
    static const struct { unsigned width, height, rotation, percent; bool tablet; } presets[] = {
        {960,600,0,100,false}, {1280,720,0,100,false}, {1280,800,0,110,false},
        {1920,1080,0,120,false}, {2048,1080,0,125,false}, {2560,1440,0,130,false},
        {3839,2160,0,130,false}, {3840,2160,0,150,false}, {2160,4096,90,150,false},
        {1200,1920,90,100,true}, {3840,2160,0,120,true},
    };
    for (size_t i=0; i<sizeof presets/sizeof *presets; ++i) {
        struct DesktopOutput output = desktop_output(presets[i].width,presets[i].height,
                                                     presets[i].rotation,presets[i].tablet);
        display_text_load(output);
        assert(linux_font_percent() == presets[i].percent);
    }
    struct DesktopOutput qhd = desktop_output(2560,1440,0,false);
    struct DesktopOutput uhd = desktop_output(3840,2160,0,false);
    struct DesktopOutput standard = desktop_output(960,600,0,false);
    assert(qhd.logical_width == uhd.logical_width && qhd.logical_height == uhd.logical_height);
    display_text_load(standard);
    const char *sample = "系統設定與對話文字 System settings and conversation";
    int initial_width = text_width(sample), initial_height = wrap(0,0,230,sample,1,0,INK);
    tap_hint(T_display_text_size);
    render(NULL);
    struct ControlRect slider = occlusion_hint_box(WIN_DISPLAY,T_display_text_size);
    const struct Window *window = window_get(WIN_DISPLAY);
    assert(slider.w > 320);
    int y = slider.y+slider.h/2+LINUX_STATUS_HEIGHT;
    linux_pointer(slider.x+slider.w/2,y,false,true);
    linux_pointer(slider.x+slider.w/2,y,true,true);
    linux_pointer(slider.x+slider.w,y,true,true);
    assert(linux_font_percent() == 100);
    render(NULL);
    linux_pointer(slider.x+slider.w,y,false,true);
    assert(linux_font_percent() == 400);
    FILE *settings = fopen("/etc/agenticos/text-size.conf","r");
    char saved[16];
    assert(settings && fgets(saved,sizeof saved,settings));
    assert(!strcmp(saved,"v1\t400\n") && fgetc(settings) == EOF);
    assert(!fclose(settings));
    assert(text_width(sample) > 3*initial_width && wrap(0,0,230,sample,1,0,INK) > initial_height);
    assert(linux_font_pixels(RICH_BODY) == 60);
    occlusion_begin(panel,WIDTH,HEIGHT);
    input_caret_frame();
    input_draw_line(16,98,260,"400% 字級的一行文字 A readable single-line input",NULL,true);
    assert(caret_drawn && caret_rect.w == CARET_WIDTH && caret_rect.h == CARET_HEIGHT);
    assert(caret_rect.x > 16 && caret_rect.x+caret_rect.w <= 260);
    for (unsigned lang=0; lang<UI_LANGUAGE_COUNT; ++lang) {
        desktop_set_language(lang);
        render(NULL);
        assert(occlusion_hint_box(WIN_DISPLAY,T_back).w == 40);
    }
    desktop_set_language(1);
    linux_status_poll();
    render(screenshot);
    unsigned clock_ink = 0;
    for (int y=0; y<LINUX_STATUS_HEIGHT; ++y)
        for (int x=WIDTH-59; x<WIDTH-4; ++x)
            clock_ink += (pixels[y*WIDTH+x]&0xff) > 0xc0;
    assert(clock_ink > 40);
    display_text_load(uhd);
    assert(linux_font_percent() == 400);
    tap_back();
    tap_hint(T_display_text_size);
    on_key(KEY_HOME,true); on_key(KEY_HOME,false);
    assert(linux_font_percent() == 50);
    assert(linux_font_pixels(RICH_BODY) == 8 && text_width(sample) < initial_width);
    on_key(KEY_RIGHT,true); on_key(KEY_RIGHT,false);
    assert(linux_font_percent() == 55);
    on_key(KEY_END,true); on_key(KEY_END,false);
    assert(linux_font_percent() == 400);
    on_key(KEY_TAB,true); on_key(KEY_TAB,false);
    on_key(KEY_TAB,true); on_key(KEY_TAB,false);
    on_key(KEY_SPACE,true); on_key(KEY_SPACE,false);
    assert(linux_font_percent() == 150);
    display_text_load(qhd);
    assert(linux_font_percent() == 130);
    tap_back();
    tap_hint(T_display_text_size);
    render(NULL);
    slider = occlusion_hint_box(WIN_DISPLAY,T_display_text_size);
    y = slider.y+slider.h/2+LINUX_STATUS_HEIGHT;
    assert(window->open);
    linux_pointer(slider.x,y,true,false);
    linux_pointer(slider.x,y,false,false);
    assert(linux_font_percent() == 50);
    display_text_load(qhd);
    assert(linux_font_percent() == 50);
    tap(36,75);
    display_text_load(standard);
    assert(linux_font_percent() == 100 && text_width(sample) == initial_width);
    static const struct { unsigned saved, expected; } preferences[] = {
        {120,120}, {90,90}, {405,150}, {399,150}, {45,150}, {0,150},
    };
    for (size_t i=0; i<sizeof preferences/sizeof *preferences; ++i) {
        settings = fopen("/etc/agenticos/text-size.conf","w");
        assert(settings && fprintf(settings,"v1\t%u\n",preferences[i].saved) > 0);
        assert(!fclose(settings));
        display_text_load(uhd);
        assert(linux_font_percent() == preferences[i].expected);
    }
    puts("系統字級通過 50% 至 400% 操作、2K 與 4K 預設、P10 映射、四語繪製及設定重讀。");
}

int main(int argc,char **argv) {
    assert(argc == 2 && linux_font_load("/fonts") >= 2);
    screen_idle_start(hal.millis());
    desktop_set_language(1);
    render(NULL);
    if (window_get(WIN_WIFI)->open) window_close(WIN_WIFI);
    linux_open_panel(WIN_DISPLAY);
    if (getenv("AOS_DISPLAY_TEXT_SMOKE")) {
        verify_text_size(argv[1]);
        return 0;
    }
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
    bool test_night = getenv("AOS_NIGHT_LIGHT_SMOKE") != NULL;
    if (test_night) {
        verify_night_light();
        verify_night_light_schedule();
    }
    if (getenv("AOS_KEEP_AWAKE_SMOKE")) verify_awake(argv[1]);
    else render(argv[1]);
    desktop_open_start();
    FILE *ready = fopen("/tmp/idle-ready","w");
    assert(ready && !fclose(ready));
    uint64_t end = hal.millis()+12000;
    while (hal.millis() < end && access("/tmp/idle-done",F_OK)) {
        if (test_night) linux_status_poll();
        struct pollfd waiters[DESKTOP_OPEN_FDS];
        desktop_open_waiters(waiters);
        poll(waiters,DESKTOP_OPEN_FDS,20);
        if (getenv("AOS_KEEP_AWAKE_SMOKE")) screen_idle_poll(hal.millis(),false);
        desktop_open_poll(waiters,hal.millis(),!screen_guard_active());
    }
    assert(!access("/tmp/idle-done",F_OK));
    puts("Screen idle settings panel and desktop socket passed.");
}
