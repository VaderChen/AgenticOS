/* 以正式桌面繪圖、指標事件及串列封包檢查尚未完成的回覆。 */
#include "window_occlusion_raster.c"
#include <stdio.h>

enum { SCREEN_W = 960, SCREEN_H = 600 };
static uint32_t panel[SCREEN_W*SCREEN_H];
static char sent_selection[sizeof active+sizeof resume_run];
static unsigned resume_requests;
static char instruction_frame[sizeof answer_id+DRAFT];
static unsigned instruction_requests;

void send_frame(char kind,const char *text) {
    if (kind == REPLY_RESUME) {
        resume_requests++;
        copy(sent_selection, sizeof sent_selection, text);
    }
    if (kind == REPLY_INSTRUCTION) {
        if (same(text,"enable")) return;
        instruction_requests++;
        copy(instruction_frame,sizeof instruction_frame,text);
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
static void capture_reply(const char *path) {
    if (!path) return;
    occlusion_draw_scene();
    FILE *out = fopen(path,"wb");
    assert(out && fprintf(out,"P6\n%d %d\n255\n",SCREEN_W,SCREEN_H) > 0);
    for (int y = 0; y < SCREEN_H; ++y) for (int x = 0; x < SCREEN_W; ++x) {
        uint32_t pixel = linux_display_pixel((unsigned)x,(unsigned)y);
        unsigned char rgb[] = {pixel>>16,pixel>>8,pixel};
        assert(fwrite(rgb,1,sizeof rgb,out) == sizeof rgb);
    }
    assert(!fclose(out));
}

static void verify_reply_instruction(void) {
    desktop_set_language(1);
    on_frame('@',"advanced");
    on_frame('C',"conversation-one");
    copy(draft,sizeof draft,"原始提問");
    on_frame(ANSWER_CONTROL,"17");
    on_frame(REPLY_INSTRUCTION,"ready\t16\t1");
    assert(!reply_instruction_editable() && same(draft,"原始提問"));
    on_frame(REPLY_INSTRUCTION,"ready\t17\t1");
    assert(reply_instruction_editable() && !*draft);
    on_frame('u',"原始提問");
    on_frame('D',"尚未完成的回覆");
    desktop_clipboard_paste("請加入繁體中文摘要");
    assert(same(draft,"請加入繁體中文摘要"));
    for (unsigned i = 0; i < UI_LANGUAGE_COUNT; ++i) {
        assert(text_width(catalog[i][T_reply_instruction_send])+16 <= 99);
        assert(text_width(catalog[i][T_reply_instruction_wait])+16 <= 99);
    }
    capture_reply(getenv("AOS_REPLY_INSTRUCTION_SCREENSHOT"));
    on_key(KEY_ENTER,true);
    on_key(KEY_ENTER,true);
    on_key(KEY_ENTER,false);
    assert(instruction_requests == 1 && same(instruction_frame,"17\t請加入繁體中文摘要"));
    assert(!reply_instruction_editable() && same(draft,"請加入繁體中文摘要"));
    on_frame(REPLY_INSTRUCTION,"saved\t16");
    assert(same(draft,"請加入繁體中文摘要"));
    on_frame(ANSWER_CONTROL,"");
    on_frame(REPLY_INSTRUCTION,"saved\t17");
    assert(!*draft && !*reply_instruction_pending);
    on_frame('E',"");
    on_frame('C',"conversation-one");
    on_frame('u',"原始提問");
    on_frame('u',"請加入繁體中文摘要");
    on_frame(ANSWER_CONTROL,"18");
    on_frame(REPLY_INSTRUCTION,"ready\t18\t0");
    assert(reply_instruction_editable() && count == 2);
    on_key(KEY_A,true);
    on_key(KEY_A,false);
    assert(same(draft,"a"));
    const int x = SCREEN_W-24-STOP_REPLY_WIDTH-52, y = SCREEN_H-26;
    linux_pointer(x,y,false,true);
    linux_pointer(x,y,true,true);
    linux_pointer(x,y,false,true);
    assert(instruction_requests == 2 && same(instruction_frame,"18\ta"));
    on_frame(ANSWER_CONTROL,"");
    on_frame('K',"");
    on_frame('P',"0");
    assert(same(draft,"a") && !*reply_instruction_pending && !reply_instruction_editable());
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
    on_frame(REPLY_PREVIEW,"11111111-2222-4333-8444-555555555556\t0\t其他回合的文字");
    assert(!incomplete_reply.text.first);
    on_frame(REPLY_PREVIEW,"11111111-2222-4333-8444-555555555555\t1\t## 已完成的盤點\n仍在整理");
    assert(count == 1 && incomplete_reply.text.first && incomplete_reply.truncated);
    occlusion_draw_scene();
    assert(incomplete_reply.height > 22 && incomplete_reply.width > 0);
    for (unsigned i = 0; i < UI_LANGUAGE_COUNT; ++i) {
        lang = i;
        assert(text_width(tr(T_resume_reply))+16 < RESUME_WIDTH);
        occlusion_draw_scene();
        assert(incomplete_reply.language == i && *tr(T_reply_preview) && *tr(T_reply_preview_limit));
    }
    desktop_set_language(1);
    capture_reply(getenv("AOS_REPLY_PREVIEW_SCREENSHOT"));
    copy(draft,sizeof draft,"尚未送出的草稿");
    tap_resume();
    assert(busy && resume_requests == 1 && same(sent_selection,selection));
    tap_resume();
    assert(resume_requests == 1);
    on_frame('C',"conversation-one");
    assert(!incomplete_reply.text.first);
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
    verify_reply_instruction();
    puts("接續回覆與補充指示的指標、鍵盤、回合核對、草稿與語系檢查通過。");
    return 0;
}
