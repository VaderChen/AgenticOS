/* 以正式桌面繪圖、指標事件及串列封包檢查尚未完成的回覆。 */
#include "window_occlusion_raster.c"
#include "../linux/desktop-open.h"
#include "../linux/monitor-view.h"
#include <errno.h>
#include <stdio.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

enum { SCREEN_W = 960, SCREEN_H = 600 };
static uint32_t panel[SCREEN_W*SCREEN_H];
static char sent_selection[sizeof active+sizeof resume_run];
static unsigned resume_requests;
static char instruction_frame[sizeof answer_id+DRAFT];
static unsigned instruction_requests;
static const char prior_run[]="11111111-2222-4333-8444-555555555555";
static const char next_run[]="11111111-2222-4333-8444-555555555556";
static unsigned control_requests;
static unsigned stop_requests;
static char stop_target[72];

void send_frame(char kind,const char *text) {
    if (kind == ANSWER_CONTROL && !same(text,"enable-live")) {
        ++stop_requests;
        copy(stop_target,sizeof stop_target,text);
    }
    if (kind == REPLY_RESUME) {
        resume_requests++;
        copy(sent_selection, sizeof sent_selection, text);
    }
    if (kind == REPLY_INSTRUCTION) {
        if (same(text,"enable")) return;
        instruction_requests++;
        copy(instruction_frame,sizeof instruction_frame,text);
    }
    if (kind == DESKTOP_PLAN_CONTROL_FRAME) {
        unsigned nonce;
        unsigned long long expires;
        int used=0;
        assert(sscanf(text,"%u\t%llu\t%n",&nonce,&expires,&used)==2 && used>0);
        assert(expires>=linux_retention_ms() && expires-linux_retention_ms()<=2500);
        char expected[96], answer[128];
        snprintf(expected,sizeof expected,"resume-reply\tconversation-one\t%s",prior_run);
        assert(same(text+used,expected));
        ++control_requests;
        snprintf(answer,sizeof answer,"%u\ts\tconversation-one\t%s\t%s",nonce,prior_run,next_run);
        desktop_open_plan_result(answer);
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
    struct DockWorkspace workspace = shell_dock_workspace(SCREEN_W,SCREEN_H-LINUX_STATUS_HEIGHT);
    struct ControlRect button = chat_compose_box(workspace.w,workspace.h,true);
    const int x = workspace.x+button.x+button.w/2;
    const int y = LINUX_STATUS_HEIGHT+workspace.y+button.y+button.h/2;
    linux_pointer(x,y,false,true);
    linux_pointer(x,y,true,true);
    linux_pointer(x,y,false,true);
    assert(instruction_requests == 2 && same(instruction_frame,"18\ta"));
    on_frame(ANSWER_CONTROL,"");
    on_frame('K',"");
    on_frame('P',"0");
    assert(same(draft,"a") && !*reply_instruction_pending && !reply_instruction_editable());
}

static int reply_cli(char *const args[],bool available,char out[256]) {
    int channel=-1, status;
    pid_t helper=desktop_start_helper("/opt/agenticos/agenticos",args,&channel,false);
    assert(helper>0 && channel>=0);
    uint64_t until=linux_retention_ms()+5000;
    pid_t ended=0;
    while (!ended && linux_retention_ms()<until) {
        struct pollfd fds[DESKTOP_OPEN_FDS];
        desktop_open_waiters(fds);
        assert(poll(fds,DESKTOP_OPEN_FDS,10)>=0 || errno==EINTR);
        desktop_open_poll(fds,linux_retention_ms(),available);
        ended=waitpid(helper,&status,WNOHANG);
        if (ended<0 && errno==EINTR) ended=0;
    }
    assert(ended==helper && WIFEXITED(status));
    size_t used=0;
    while (used<255) {
        ssize_t count=read(channel,out+used,255-used);
        if (count<0 && errno==EINTR) continue;
        assert(count>=0);
        if (!count) break;
        used+=(size_t)count;
    }
    out[used]=0;
    close(channel);
    return WEXITSTATUS(status);
}

static int resume_cli(bool available,bool current,char out[256]) {
    char *implicit[]={"agenticos","--reply-resume","--json",NULL};
    char *explicit[]={"agenticos","--reply-resume","conversation-one",(char *)prior_run,"--json",NULL};
    return reply_cli(current ? implicit : explicit,available,out);
}

static void verify_reply_control(const char *selection) {
    char result[256];
    desktop_open_start();
    on_frame('C',"conversation-one");
    on_frame('P',"0");
    assert(resume_cli(true,true,result)!=0 && !control_requests);
    on_frame(REPLY_RESUME,selection);
    assert(resume_cli(false,true,result)!=0 && !control_requests);
    on_frame('P',"1");
    assert(desktop_reply_busy());
    assert(resume_cli(true,false,result)!=0 && !control_requests);
    on_frame('P',"0");
    assert(resume_cli(true,true,result)==0 && control_requests==1 && strstr(result,next_run));
    assert(resume_cli(true,false,result)==0 && control_requests==2 && strstr(result,prior_run));
    puts("終端機接續回覆的預設目標、明確識別碼、忙碌及鎖定檢查通過。");
}

static void verify_live_reply(void) {
    char result[256], frame[72], expected[56];
    char *status[]={"agenticos","--reply-live","--json",NULL};
    char *show[]={"agenticos","--reply-question","--show","--json",NULL};
    char *stop[]={"agenticos","--reply-stop",(char *)next_run,"--json",NULL};
    char *expired[]={"agenticos","--reply-stop",(char *)prior_run,NULL};
    assert(reply_cli(status,true,result)==0 && strstr(result,"\"idle\""));
    assert(reply_cli(show,true,result)!=0 && !window_get(WIN_REPLY_QUESTION)->open);
    on_frame(ANSWER_CONTROL,"20");
    assert(reply_cli(status,true,result)!=0);
    snprintf(frame,sizeof frame,"21\t%s\tconversation-one",next_run);
    on_frame(ANSWER_CONTROL,frame);
    on_frame(TOOL_ACTIVITY_FRAME,"v1\tstart\ncli\tdisk\n");
    assert(reply_cli(status,true,result)==0 && strstr(result,next_run) && strstr(result,"\"disk\""));
    on_frame(TOOL_ACTIVITY_FRAME,"v1\tupdate\ncli\tmemory\n");
    assert(reply_cli(status,true,result)==0 && strstr(result,"\"memory\"") && !strstr(result,"\"disk\""));
    on_frame(REPLY_QUESTION_FRAME,"show\t55\t測試內容不能出現在等待狀態\t第一項");
    assert(desktop_reply_live_status(result,sizeof result,false) > 0 && !strstr(result,"waiting"));
    assert(reply_cli(status,true,result)==0 && strstr(result,"\"state\":\"running\"") &&
           strstr(result,"\"waiting_for\"") && strstr(result,"\"state\":\"waiting\"") &&
           strstr(result,"\"type\":\"user_input\"") && !strstr(result,"測試內容"));
    tool_log_open();
    assert(tool_log_key(KEY_F7,true,false,500,350));
    occlusion_draw_scene();
    struct ControlRect question_button = occlusion_hint_box(WIN_TOOL_LOG,T_reply_question_title);
    assert(question_button.w == 36 && question_button.h == 32);
    int x = question_button.x+question_button.w/2;
    int y = question_button.y+question_button.h/2+LINUX_STATUS_HEIGHT;
    linux_pointer(x,y,true,true);
    linux_pointer(x,y,false,true);
    assert(window_focus() == WIN_REPLY_QUESTION);
    copy(reply_question_editor(),DESKTOP_EDIT_BYTES,"終端機重開前的草稿");
    window_close(WIN_REPLY_QUESTION);
    assert(reply_question_phase()==REPLY_QUESTION_WAITING && !window_get(WIN_REPLY_QUESTION)->open);
    assert(reply_cli(show,false,result)!=0 && !window_get(WIN_REPLY_QUESTION)->open);
    assert(reply_cli(show,true,result)==0 && strstr(result,"\"shown\""));
    assert(window_focus()==WIN_REPLY_QUESTION && same(reply_question_editor(),"終端機重開前的草稿"));
    char question_id[REPLY_QUESTION_ID_BYTES];
    assert(reply_question_cli_answer("55\tchoice\t0",question_id) == 's');
    assert(reply_cli(status,true,result)==0 && strstr(result,"\"state\":\"submitting\""));
    assert(reply_cli(status,false,result)!=0 && reply_cli(stop,false,result)!=0 && !stop_requests);
    assert(reply_cli(expired,true,result)!=0 && !stop_requests);
    assert(reply_cli(stop,true,result)==0 && stop_requests==1 && strstr(result,"\"stop_requested\""));
    snprintf(expected,sizeof expected,"21\t%s",next_run);
    assert(same(stop_target,expected));
    assert(reply_cli(stop,true,result)==0 && stop_requests==1);
    assert(reply_cli(status,true,result)==0 && strstr(result,"\"stopping\"") && !strstr(result,"\"waiting_for\""));
    assert(tool_log_key(KEY_F7,true,false,500,350));

    snprintf(frame,sizeof frame,"22\t%s\t",prior_run);
    on_frame(ANSWER_CONTROL,frame);
    assert(reply_question_phase() == REPLY_QUESTION_NONE && !window_get(WIN_REPLY_QUESTION)->open);
    assert(reply_cli(status,true,result)==0 && strstr(result,"\"thread_id\":null") && !strstr(result,"\"memory\""));
    assert(reply_cli(stop,true,result)!=0 && stop_requests==1);
    on_frame(TOOL_ACTIVITY_FRAME,"v1\tstart\ncli\tdisk\n");
    tool_log_open();
    assert(tool_log_key(KEY_F7,true,false,500,350));
    tool_log_tap(465,25,500,350);
    assert(stop_requests==2 && same(stop_target,"22") && desktop_reply_is_stopping());
    on_frame(ANSWER_CONTROL,"");
    assert(reply_cli(status,true,result)==0 && strstr(result,"\"idle\""));
    assert(reply_cli(show,true,result)!=0);
    puts("即時回覆查詢、並行工具更新、鎖定、過期識別碼、終端機及桌面停止通過。");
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
    if (getenv("AOS_REPLY_CONTROL_IPC")) {
        verify_reply_control(selection);
        verify_live_reply();
    }
    puts("接續回覆與補充指示的指標、鍵盤、回合核對、草稿與語系檢查通過。");
    return 0;
}
