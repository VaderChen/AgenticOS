/* 透過正式桌面繪圖、實體按鍵與指標事件核對訊息分支。 */
#include "window_occlusion_raster.c"
#include <stdio.h>

enum { WIDTH = 960, HEIGHT = 600 };
static uint32_t panel[WIDTH*HEIGHT], pixels[WIDTH*HEIGHT];
static char selection[128], trace_request[128];
static unsigned requests, submitted, traces;

void send_frame(char kind,const char *text) {
    if (kind == CONVERSATION_EDIT_FRAME) {
        ++requests;
        copy(selection,sizeof selection,text);
    }
    if (kind == 'Q') ++submitted;
    if (kind == TOOL_LOG_FRAME) {
        ++traces;
        copy(trace_request,sizeof trace_request,text);
    }
}
void serial_poll(void) {}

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
static void tap(struct ControlRect box) {
    assert(box.w > 0 && box.h > 0);
    struct DockWorkspace area = shell_dock_workspace(WIDTH,HEIGHT-LINUX_STATUS_HEIGHT);
    int x = area.x+box.x+box.w/2, y = area.y+box.y+box.h/2+LINUX_STATUS_HEIGHT;
    linux_pointer(x,y,false,true);
    linux_pointer(x,y,true,true);
    linux_pointer(x,y,false,true);
}
static void shortcut(unsigned key) {
    on_key(KEY_LEFT_ALT,true);
    on_key(KEY_LEFT_SHIFT,true);
    on_key(key,true);
    on_key(key,false);
    on_key(KEY_LEFT_SHIFT,false);
    on_key(KEY_LEFT_ALT,false);
}
static bool ends_with(const char *text,const char *suffix) {
    size_t length = strlen(text), ending = strlen(suffix);
    return length >= ending && same(text+length-ending,suffix);
}

int main(int argc,char **argv) {
    assert((argc == 2 || argc == 3) && linux_font_load(argv[1]) >= 2);
    render(NULL);
    if (window_get(WIN_WIFI)->open) window_close(WIN_WIFI);
    on_frame('H',"");
    on_frame('B',"測試");
    on_frame('G',"zh-TW");
    on_frame('@',"advanced");
    on_frame('C',"source");
    on_frame('u',"原先的需求");
    on_frame('a',"可保留這一段，接著探索另一個做法。");
    on_frame('u',"稍後新增的要求");
    on_frame(CONVERSATION_EDIT_FRAME,"branch-page\tstale\t6\t0\t4\t7\t8");
    assert(!chat_branch_available());
    on_frame(CONVERSATION_EDIT_FRAME,"branch-page\tsource\t6\t0\t4\t7\t8");
    render(NULL);
    assert(chat_branch_available() && chat_branch.hit[1].w > 0);
    assert(chat_branch.hit[1].x > SIDE);
    copy(draft,sizeof draft,"未送出的草稿");
    on_frame(CONVERSATION_EDIT_FRAME,"trace-page\tsource\t5\t110");
    render(NULL);
    assert(!chat_branch.trace_hit[1].w);
    on_frame(CONVERSATION_EDIT_FRAME,"trace-page\tsource\t6\t110");
    for (unsigned locale = 0; locale < UI_LANGUAGE_COUNT; ++locale) {
        desktop_set_language(locale);
        render(NULL);
        assert(chat_branch.trace_hit[1].w && !chat_branch.trace_hit[2].w);
    }
    desktop_set_language(1);
    render(NULL);
    tap(chat_branch.trace_hit[1]);
    assert(traces == 1 && window_focus() == WIN_TOOL_LOG && !strncmp(trace_request,"m\t",2));
    assert(ends_with(trace_request,"\tsource\t7\ta\t") && same(draft,"未送出的草稿"));
    window_close(WIN_TOOL_LOG);
    shortcut(KEY_T);
    assert(traces == 1);
    on_frame(CONVERSATION_EDIT_FRAME,"trace-page\tsource\t6\t111");
    shortcut(KEY_T);
    assert(traces == 2 && ends_with(trace_request,"\tsource\t8\ta\t"));
    window_close(WIN_TOOL_LOG);
    render(NULL);
    struct ControlRect selected = chat_branch.hit[1];
    tap(selected);
    assert(requests == 1 && chat_branch.pending && ends_with(selection,"\tsource\tbranch\t6:7"));
    tap(selected);
    submit();
    assert(requests == 1 && !submitted);
    on_frame(CONVERSATION_EDIT_FRAME,"done\t999\tok");
    assert(chat_branch.pending);

    on_frame('C',"branch");
    on_frame('u',"原先的需求");
    on_frame('a',"可保留這一段，接著探索另一個做法。");
    on_frame(CONVERSATION_EDIT_FRAME,"branch-page\tbranch\t7\t1\t1\t2");
    assert(chat_branch.pending);
    on_frame(CONVERSATION_EDIT_FRAME,"done\t1\tok");
    assert(chat_branch_available() && chat_branch.origin && same(draft,"未送出的草稿"));
    on_frame(CONVERSATION_EDIT_FRAME,"ready");
    on_frame('T',"");
    on_frame('I',"branch\t分支 · 產品規劃");
    on_frame('I',"source\t產品規劃");
    for (unsigned locale = 0; locale < UI_LANGUAGE_COUNT; ++locale) {
        desktop_set_language(locale);
        render(NULL);
        assert(chat_branch.hit[1].x+chat_branch.hit[1].w < WIDTH-24);
        assert(chat_origin_button(SIDE+26,height-180).w < WIDTH/2);
    }
    desktop_set_language(1);
    render(argc == 3 ? argv[2] : NULL);
    tap(chat_origin_button(SIDE+26,height-180));
    assert(requests == 2 && ends_with(selection,"\tbranch\torigin\t7"));
    on_frame(CONVERSATION_EDIT_FRAME,"done\t2\tmissing");
    assert(chat_branch_available() && status_id == T_chat_branch_missing);
    shortcut(KEY_B);
    assert(requests == 3 && ends_with(selection,"\tbranch\tbranch\t7:2"));
    on_frame(CONVERSATION_EDIT_FRAME,"done\t3\tstale");
    assert(status_id == T_chat_branch_stale);
    on_frame('D',"尚未保存的回覆");
    assert(!chat_branch_available());
    shortcut(KEY_B);
    assert(requests == 3);
    on_frame('@',"simple");
    assert(!chat_branch_available());
    puts("訊息分支、單輪工具紀錄、按鍵、草稿與過期回覆驗證通過。");
}
