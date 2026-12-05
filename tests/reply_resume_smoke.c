/* 以正式桌面繪圖、指標事件及串列封包檢查尚未完成的回覆。 */
#include "window_occlusion_raster.c"
#include <stdio.h>

enum { SCREEN_W = 960, SCREEN_H = 600 };
static uint32_t panel[SCREEN_W*SCREEN_H];
static char sent_selection[sizeof active+sizeof resume_run];
static unsigned resume_requests;

void send_frame(char kind,const char *text) {
    if (kind == REPLY_RESUME) {
        resume_requests++;
        copy(sent_selection, sizeof sent_selection, text);
    }
}

void serial_poll(void) {}

static void tap_resume(void) {
    int x = SCREEN_W - 24 - RESUME_WIDTH/2;
    int y = SCREEN_H - 166;
    linux_pointer(x,y,false,true);
    linux_pointer(x,y,true,true);
    linux_pointer(x,y,false,true);
}

int main(int argc,char **argv) {
    assert(argc == 2 && linux_font_load(argv[1]) >= 2);
    occlusion_begin(panel,SCREEN_W,SCREEN_H);
    linux_surface_draw(SCREEN_W,SCREEN_H-LINUX_STATUS_HEIGHT);
    if (window_get(WIN_WIFI)->open) window_close(WIN_WIFI);
    const char selection[] = "conversation-one\t11111111-2222-4333-8444-555555555555";
    on_frame('H',"");
    on_frame('B',"測試");
    on_frame('@',"advanced");
    on_frame('C',"conversation-two");
    on_frame(REPLY_RESUME,selection);
    assert(!resume_available());
    on_frame('C',"conversation-one");
    on_frame(REPLY_RESUME,"conversation-one\ttoo-short");
    assert(!resume_available());
    on_frame('u',"已儲存的提問");
    occlusion_draw_scene();
    const int check_x = SCREEN_W-40, check_y = SCREEN_H-160;
    uint32_t before = linux_display_pixel(check_x,check_y);

    on_frame(REPLY_RESUME,selection);
    assert(resume_available());
    occlusion_draw_scene();
    assert(before != linux_display_pixel(check_x,check_y));
    for (unsigned i = 0; i < UI_LANGUAGE_COUNT; ++i) {
        lang = i;
        assert(text_width(tr(T_resume_reply))+16 < RESUME_WIDTH);
    }
    copy(draft,sizeof draft,"尚未送出的草稿");
    tap_resume();
    assert(busy && resume_requests == 1 && same(sent_selection,selection));
    tap_resume();
    assert(resume_requests == 1);
    on_frame('C',"conversation-one");
    on_frame('u',"已儲存的提問");
    on_frame('a',"完成的回覆");
    on_frame(REPLY_RESUME,"");
    on_frame('P',"0");
    assert(!resume_available() && count == 2 && same(draft,"尚未送出的草稿"));

    on_frame(REPLY_RESUME,selection);
    on_frame('@',"simple");
    assert(!resume_available());
    on_frame('@',"advanced");
    assert(resume_available());
    on_frame('H',"");
    assert(!resume_available());
    puts("繼續回覆按鈕、指標操作、防止重複送出、草稿及語系檢查通過。");
    return 0;
}
