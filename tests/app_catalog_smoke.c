/* 在原生畫布驗證分類、清單捲動及應用程式操作。 */
#undef NDEBUG
#define send_frame capture_app_frame
#include "../kernel/apps.c"
#undef send_frame
#include "../linux/ui/font.h"
#include "../linux/input/keyboard.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { W = 960, H = 600 };
static uint32_t canvas[W*H], pixels[W*H];
static char sent_kind, payload[256];
void occlusion_begin(uint32_t *pixels,int w,int h);
void occlusion_finish(uint32_t *pixels);
void occlusion_draw_scene(void);
struct ControlRect occlusion_hint_box(enum WinId owner,unsigned title);

void capture_app_frame(char kind,const char *text) {
    sent_kind = kind;
    snprintf(payload,sizeof payload,"%s",text);
}

static void render(const char *path) {
    occlusion_begin(canvas,W,H);
    linux_surface_draw(W,H-LINUX_STATUS_HEIGHT);
    occlusion_finish(pixels);
    if (!path) return;
    FILE *file = fopen(path,"wb");
    assert(file);
    fprintf(file,"P6\n%d %d\n255\n",W,H);
    for (size_t i = 0; i < W*H; ++i) {
        fputc((pixels[i]>>16)&255,file);
        fputc((pixels[i]>>8)&255,file);
        fputc(pixels[i]&255,file);
    }
    assert(!fclose(file));
}

static void tap(int x,int y) {
    const struct Window *window = window_get(WIN_APPS);
    assert(linux_surface_tap(window->x+2+x-SIDE,window->y+36+y-65,W,H-LINUX_STATUS_HEIGHT));
}

static void deliver(int serial,int category,int top,int start,int total) {
    char message[6144];
    int allocated = snprintf(message,sizeof message,"C\t%d\t%d\t%d\t%d\t%d\n",serial,category,top,start,total);
    for (int i = start; i < total && i-start < CATALOG_WINDOW; ++i) {
        int written = snprintf(message+allocated,sizeof message-(size_t)allocated,
                               "media.clip-%02d\t1\t影片 %02d\n",i,i);
        assert(written > 0 && (size_t)(allocated+written) < sizeof message);
        allocated += written;
    }
    on_frame('f',message);
}

int main(void) {
    assert(linux_font_load("/fonts") >= 2);
    desktop_set_language(1);
    render(NULL);
    window_close(WIN_WIFI);
    linux_open_panel(WIN_APPS);
    assert(sent_kind == 'F' && strstr(payload,"\t7\t0\t"));
    assert(categories[0].title == T_app_category_installed);
    assert(categories[CATEGORY_COUNT-1].title == T_app_category_all);
    int initial = catalog.serial;
    render(NULL);
    tap(SIDE+40,CATALOG_TOP+(CATEGORY_COUNT-1)*CATEGORY_ROW+10);
    assert(catalog.pending && strstr(payload,"\t0\t0\t"));
    deliver(initial,7,0,0,80);
    assert(!catalog.modern && catalog.pending && !n_packages);
    tap(SIDE+40,CATALOG_TOP+10);
    assert(catalog.category == 0 && catalog.pending && strstr(payload,"\t7\t0\t"));
    deliver(catalog.serial,7,0,0,80);
    render(NULL);
    assert(!catalog.show_system_tools);
    struct ControlRect tools = system_tools_box(window_get(WIN_APPS)->h-38+65);
    assert(tools.y >= CATALOG_TOP+CATEGORY_COUNT*CATEGORY_ROW);
    render(getenv("AOS_INSTALLED_SCREENSHOT"));
    int prior = catalog.serial;
    tap(tools.x+tools.w-20,tools.y+tools.h/2);
    assert(catalog.show_system_tools && catalog.pending && !n_packages && strstr(payload,"\t\tsystem"));
    deliver(prior,7,0,0,80);
    assert(catalog.pending && !n_packages);
    deliver(catalog.serial,7,0,0,100);
    tap(tools.x+10,tools.y+tools.h/2);
    assert(!catalog.show_system_tools && !strstr(payload,"system") && catalog.top == 0);
    deliver(catalog.serial,7,0,0,80);
    int old = catalog.serial;
    tap(SIDE+40,CATALOG_TOP+4*CATEGORY_ROW+10);
    assert(catalog.category == 4 && catalog.pending && !n_packages);
    deliver(old,7,0,0,80);
    assert(catalog.pending && !n_packages);
    deliver(catalog.serial,4,0,0,80);
    const struct Window *window = window_get(WIN_APPS);
    linux_window_scroll(window->x+catalog_list_x()-SIDE+70,window->y+CATALOG_TOP-65+90,8);
    assert(catalog.top == 8 && !catalog.pending);
    app_key(KEY_END);
    assert(catalog.top == 80-catalog.visible && catalog.pending && sent_kind == 'F');
    int start = catalog.top-12;
    deliver(catalog.serial,4,catalog.top,start,80);
    assert(catalog_window_ready() && !catalog.pending);
    app_key(KEY_ENTER);
    assert(sent_kind == 'L' && !strcmp(payload,packages[catalog.top-start].id));
    deliver(catalog.serial,4,catalog.top,start,80);
    assert(!catalog.accepting);
    app_catalog();
    deliver(catalog.serial,4,catalog.top,start,80);
    tap(SIDE+40,CATALOG_TOP+5*CATEGORY_ROW+10);
    assert(catalog.category == 5 && catalog.top == 0 && catalog.pending);
    char games[256];
    snprintf(games,sizeof games,"C\t%d\t5\t0\t0\t3\ngames.go\t0\t圍棋\ngames.gomoku\t1\t五子棋\ngames.minesweeper\t0\t踩地雷\n",catalog.serial);
    on_frame('f',games);
    app_key(KEY_ENTER);
    assert(sent_kind == 'I' && !strcmp(payload,"games.go"));
    render(getenv("AOS_APP_CATALOG_SCREENSHOT"));
    int right = window->w-4+SIDE-24-22;
    int y = CATALOG_TOP+CATALOG_ROW;
    struct ControlRect open = package_launch_button(right,y,true);
    struct ControlRect remove = package_uninstall_button(right,y);
    for (unsigned locale = 0; locale < UI_LANGUAGE_COUNT; ++locale) {
        desktop_set_language(locale);
        for (int h = 355; h <= 650; h += 5) {
            struct ControlRect box = system_tools_box(h);
            assert(box.y >= CATALOG_TOP+CATEGORY_COUNT*category_row_height(h)+8);
            assert(text_width(tr(T_app_show_system_tools))+CONTROL_SWITCH_WIDTH+28 <= box.w);
        }
        for (int category = 0; category < CATEGORY_COUNT; ++category)
            assert(text_width(tr(categories[category].title)) <= CATEGORY_WIDTH-20);
        occlusion_draw_scene();
        struct ControlRect hint = occlusion_hint_box(WIN_APPS,T_open);
        assert(hint.w == open.w && hint.h == open.h && hint.x == window->x+2+open.x-SIDE);
    }
    desktop_set_language(1);
    sent_kind = 0;
    tap(open.x-3,open.y+open.h/2);
    tap(open.x+open.w/2,open.y-2);
    assert(!sent_kind);
    tap(remove.x+remove.w/2,remove.y+remove.h/2);
    assert(sent_kind == 'Z' && !strcmp(payload,"games.gomoku"));
    tap(open.x+open.w/2,open.y+open.h/2);
    assert(sent_kind == 'L' && !strcmp(payload,"games.gomoku"));
    int saved_top = catalog.top, saved_selected = selected, saved_serial = catalog.serial;
    on_frame('o',"五子棋");
    assert(!app_opened());
    on_frame(APP_DOCK_FRAME,"view\tc\tgames.gomoku");
    assert(!app_opened() && catalog.category == 5 && catalog.top == saved_top);
    assert(selected == saved_selected && catalog.serial == saved_serial && catalog_window_ready());
    on_frame(APP_DOCK_FRAME,"view\ts\tmedia.player");
    assert(!app_opened() && selected == saved_selected && catalog.serial == saved_serial);
    app_catalog();
    app_key(KEY_RIGHT);
    assert(catalog.category == 6 && catalog.pending);
    deliver(catalog.serial,6,0,0,0);
    assert(catalog_window_ready() && !catalog.total && !catalog.pending);
    tap(SIDE+40,CATALOG_TOP+(CATEGORY_COUNT-1)*CATEGORY_ROW+10);
    assert(catalog.category == CATEGORY_COUNT-1 && catalog.pending && strstr(payload,"\t0\t0\t"));
    deliver(catalog.serial,0,0,0,80);
    tap(SIDE+40,CATALOG_TOP+10);
    assert(catalog.category == 0 && catalog.pending && strstr(payload,"\t7\t0\t"));
    deliver(catalog.serial,7,0,0,0);
    assert(catalog_window_ready() && !catalog.total && !catalog.pending);
    app_key(KEY_LEFT);
    assert(catalog.category == CATEGORY_COUNT-1 && catalog.pending && strstr(payload,"\t0\t0\t"));
    int previous = catalog.serial;
    on_key(KEY_LEFT_CTRL,true);
    on_key(KEY_F,true);
    on_key(KEY_F,false);
    on_key(KEY_LEFT_CTRL,false);
    assert(desktop_clipboard_editor() == app_search_editor() && app_search_editor());
    assert(!keyboard_visible());
    on_key(KEY_G,true);
    on_key(KEY_G,false);
    assert(!strcmp(app_search_editor(),"g"));
    on_key(KEY_BACKSPACE,true);
    on_key(KEY_BACKSPACE,false);
    desktop_clipboard_paste("五子\ngomoku");
    deliver(previous,0,0,0,80);
    assert(!n_packages);
    app_scroll_tick(1000);
    assert(search.due == 1140 && !catalog.accepting);
    app_scroll_tick(1139);
    assert(catalog.serial == previous);
    app_scroll_tick(1140);
    assert(catalog.pending && strstr(payload,"\t0\t0\t") && strstr(payload,"\t五子 gomoku"));
    snprintf(games,sizeof games,"C\t%d\t0\t0\t0\t1\ngames.gomoku\t1\t五子棋\n",catalog.serial);
    on_frame('f',games);
    assert(catalog.total == 1 && n_packages == 1);
    on_key(KEY_ENTER,true);
    on_key(KEY_ENTER,false);
    assert(!app_search_editor() && sent_kind == 'F');
    render(NULL);
    struct ControlRect clear = search_clear_box(window->w-4+SIDE-24);
    tap(clear.x+clear.w/2,clear.y+clear.h/2);
    assert(!*search.query && catalog.pending && !strstr(payload,"gomoku"));
    puts("應用程式分類、搜尋、捲動、延遲回覆、鍵盤、安裝與開啟均通過。");
}
