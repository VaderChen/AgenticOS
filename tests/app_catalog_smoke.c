/* 在原生畫布驗證分類、清單捲動及應用程式操作。 */
#undef NDEBUG
#define send_frame capture_app_frame
#include "../kernel/apps.c"
#undef send_frame
#include "../linux/font.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { W = 960, H = 600 };
static uint32_t canvas[W*H], pixels[W*H];
static char sent_kind, payload[256];
void occlusion_begin(uint32_t *pixels,int w,int h);
void occlusion_finish(uint32_t *pixels);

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
    assert(sent_kind == 'F' && strstr(payload,"C\t"));
    deliver(catalog.serial,0,0,0,80);
    render(NULL);
    int old = catalog.serial;
    tap(SIDE+40,CATALOG_TOP+4*CATEGORY_ROW+10);
    assert(catalog.category == 4 && catalog.pending && !n_packages);
    deliver(old,0,0,0,80);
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
    app_key(KEY_RIGHT);
    assert(catalog.category == 6 && catalog.pending);
    deliver(catalog.serial,6,0,0,0);
    assert(catalog_window_ready() && !catalog.total && !catalog.pending);
    puts("應用程式分類、捲動、延遲回覆、鍵盤、安裝與開啟均通過。");
}
