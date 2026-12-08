/* 使用正式桌面視窗和按鍵入口檢查前景問題。 */
#include "window_occlusion_raster.c"
#include <stdio.h>

enum { W = 960, H = 600 };
#define LONG_QUESTION_ID "18446744073709551615"
static uint32_t frame[W*H];
static char transmitted[DESKTOP_EDIT_BYTES+40];
static unsigned replies;
static bool requested;

void send_frame(char kind, const char *value) {
    if (kind != REPLY_QUESTION_FRAME) return;
    if (!strcmp(value,"enable")) requested = true;
    else {
        ++replies;
        snprintf(transmitted,sizeof transmitted,"%s",value);
    }
}

void serial_poll(void) {}

static void key(unsigned code) {
    on_key(code,true);
    on_key(code,false);
}

static void tap(int x,int y) {
    y += LINUX_STATUS_HEIGHT;
    linux_pointer(x,y,false,true);
    linux_pointer(x,y,true,true);
    linux_pointer(x,y,false,true);
}

static void render(const char *path) {
    occlusion_begin(frame,W,H);
    occlusion_draw_scene();
    if (!path) return;
    FILE *out = fopen(path,"wb");
    assert(out);
    fprintf(out,"P6\n%d %d\n255\n",W,H);
    for (unsigned y = 0; y < H; ++y) for (unsigned x = 0; x < W; ++x) {
        uint32_t pixel = linux_display_pixel(x,y);
        fputc(pixel>>16&255,out);
        fputc(pixel>>8&255,out);
        fputc(pixel&255,out);
    }
    assert(!fclose(out));
}

int main(int argc,char **argv) {
    assert(argc == 2 && linux_font_load(argv[1]) >= 2);
    windows_size(W,H-LINUX_STATUS_HEIGHT);
    desktop_set_language(1);
    on_frame('@',"advanced");
    on_frame('H',"");
    assert(requested);
    on_frame(ANSWER_CONTROL,"40");
    snprintf(draft,sizeof draft,"未送出的原草稿");
    on_frame(REPLY_QUESTION_FRAME,"show\t41\t你要用哪種格式匯出報告？\tPDF\tMarkdown");
    assert(window_focus() == WIN_REPLY_QUESTION && reply_question_editor() && !keyboard_visible());
    key(KEY_ENTER);
    assert(replies == 0);
    key(KEY_DOWN);
    key(KEY_DOWN);
    assert(reply_question_phase() == REPLY_QUESTION_WAITING);
    assert(reply_question_wait_ms(hal.millis()+1250) >= 1250);
    key(KEY_ESCAPE);
    assert(replies==0 && !window_get(WIN_REPLY_QUESTION)->open);
    tool_log_open();
    key(KEY_F7);
    on_key(KEY_ENTER,true);
    assert(window_focus() == WIN_REPLY_QUESTION);
    on_key(KEY_ENTER,true);
    on_key(KEY_ENTER,false);
    assert(!replies);
    render(getenv("AOS_REPLY_QUESTION_SCREENSHOT"));
    key(KEY_ENTER);
    key(KEY_ENTER);
    assert(replies == 1 && !strcmp(transmitted,"41\tchoice\t1"));
    assert(reply_question_phase() == REPLY_QUESTION_SUBMITTING);
    on_frame(REPLY_QUESTION_FRAME,"close\t40");
    assert(window_get(WIN_REPLY_QUESTION)->open);
    on_frame(REPLY_QUESTION_FRAME,"close\t41");
    assert(!window_get(WIN_REPLY_QUESTION)->open && !strcmp(draft,"未送出的原草稿"));
    assert(reply_question_phase() == REPLY_QUESTION_NONE);

    on_frame(REPLY_QUESTION_FRAME,"show\t" LONG_QUESTION_ID "\t輸入摘要格式");
    render(NULL);
    const struct Window *p = window_get(WIN_REPLY_QUESTION);
    int x = p->x+p->w/2, y = LINUX_STATUS_HEIGHT+p->y+p->h-72;
    linux_pointer(x,y,true,true);
    linux_pointer(x,y,false,true);
    assert(!keyboard_visible());
    clipboard_copy("純文字");
    on_key(KEY_LEFT_CTRL,true);
    key(KEY_PASTE);
    on_key(KEY_LEFT_CTRL,false);
    assert(!strcmp(reply_question_editor(),"純文字"));
    key(KEY_ENTER);
    assert(replies == 2 && !strcmp(transmitted,LONG_QUESTION_ID "\ttext\t純文字"));
    on_frame(REPLY_QUESTION_FRAME,"close\t" LONG_QUESTION_ID);
    window_close(WIN_TOOL_LOG);

    on_frame(REPLY_QUESTION_FRAME,"show\t43\t選擇報告長度\t精簡\t完整");
    copy(reply_question_editor(),DESKTOP_EDIT_BYTES,"保留的回答草稿");
    key(KEY_ESCAPE);
    assert(replies == 2 && reply_question_phase() == REPLY_QUESTION_WAITING);
    assert(!window_get(WIN_REPLY_QUESTION)->open && same(reply_question_editor(),"保留的回答草稿"));
    render(NULL);
    struct DockWorkspace workspace = shell_dock_workspace(W,H-LINUX_STATUS_HEIGHT);
    struct ControlRect show = chat_question_box(workspace.w,workspace.h);
    tap(workspace.x+show.x+show.w/2,workspace.y+show.y+show.h/2);
    assert(window_focus() == WIN_REPLY_QUESTION && same(reply_question_editor(),"保留的回答草稿"));

    window_close(WIN_REPLY_QUESTION);
    assert(replies == 2 && reply_question_phase() == REPLY_QUESTION_WAITING);
    on_frame('@',"simple");
    render(NULL);
    show = home_question_box();
    tap(show.x+show.w/2,show.y+show.h/2);
    assert(window_focus() == WIN_REPLY_QUESTION && same(reply_question_editor(),"保留的回答草稿"));

    p = window_get(WIN_REPLY_QUESTION);
    tap(p->x+31,p->y+p->h-30);
    tap(p->x+31,p->y+p->h-30);
    assert(replies == 3 && same(transmitted,"43\tskip"));
    assert(window_get(WIN_REPLY_QUESTION)->open && reply_question_phase() == REPLY_QUESTION_SUBMITTING);
    on_frame(REPLY_QUESTION_FRAME,"close\t43");
    assert(!window_get(WIN_REPLY_QUESTION)->open && reply_question_phase() == REPLY_QUESTION_NONE);
    on_frame('@',"advanced");
    on_frame(REPLY_QUESTION_FRAME,"show\t44\t選擇語言\t繁體中文\tEnglish");
    render(NULL);
    p = window_get(WIN_REPLY_QUESTION);
    x = p->x+75;
    y = LINUX_STATUS_HEIGHT+p->y+36+103;
    linux_pointer(x,y,true,true);
    linux_pointer(x,y,false,true);
    x = p->x+p->w-80;
    y = LINUX_STATUS_HEIGHT+p->y+p->h-30;
    linux_pointer(x,y,true,true);
    linux_pointer(x,y,false,true);
    assert(replies == 4 && !strcmp(transmitted,"44\tchoice\t1"));
    on_frame(REPLY_QUESTION_FRAME,"close\t44");
    on_frame(REPLY_QUESTION_FRAME,"show\t45\t選擇語言");
    on_frame(ANSWER_CONTROL,"");
    assert(replies == 4 && !window_get(WIN_REPLY_QUESTION)->open);
    puts("前景問題的選項、自訂回答、收起與重開、略過及草稿保留驗證通過。");
    return 0;
}
