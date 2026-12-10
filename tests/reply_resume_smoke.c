/* 以正式桌面繪圖、指標事件及串列封包檢查尚未完成的回覆。 */
#define _GNU_SOURCE
#include "window_occlusion_raster.c"
#include "../linux/desktop-open.h"
#include "../linux/monitor-view.h"
#include <errno.h>
#include <stdio.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

enum { SCREEN_W = 960, SCREEN_H = 600 };
static uint32_t panel[SCREEN_W*SCREEN_H];
static char sent_selection[sizeof active+sizeof resume_run];
static unsigned resume_requests;
static unsigned queue_requests, queue_control_requests;
static char queue_selection[sizeof sent_selection+sizeof "restore\t"];
static unsigned trace_requests;
static char trace_thread[sizeof active];
static size_t trace_message;
static char instruction_frame[sizeof answer_id+DRAFT];
static unsigned instruction_requests;
static const char prior_run[]="11111111-2222-4333-8444-555555555555";
static const char next_run[]="11111111-2222-4333-8444-555555555556";
static unsigned control_requests;
static bool control_open;
static unsigned stop_requests;
static char stop_target[72];

void send_frame(char kind,const char *text) {
    if (kind == TOOL_LOG_FRAME && !strncmp(text,"m\t",2)) {
        unsigned nonce;
        size_t first;
        assert(sscanf(text,"m\t%u\t%zu\t%23[^\t]\t%zu",&nonce,&first,trace_thread,&trace_message) == 4 && !first);
        trace_requests++;
    }
    if (kind == ANSWER_CONTROL && !same(text,"enable-live")) {
        ++stop_requests;
        copy(stop_target,sizeof stop_target,text);
    }
    if (kind == REPLY_RESUME) {
        if (!strncmp(text,"park\t",5) || !strncmp(text,"restore\t",8)) {
            queue_requests++;
            copy(queue_selection,sizeof queue_selection,text);
        } else {
            resume_requests++;
            copy(sent_selection, sizeof sent_selection, text);
        }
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
        if (!strncmp(text+used,"park-reply\t",11) || !strncmp(text+used,"restore-reply\t",14)) {
            const char *command = queue_control_requests == 0 ? "park-reply" : "restore-reply";
            snprintf(expected,sizeof expected,"%s\tconversation-one\t%s",command,prior_run);
            assert(same(text+used,expected));
            ++queue_control_requests;
            snprintf(answer,sizeof answer,"%u\ts",nonce);
            desktop_open_plan_result(answer);
            return;
        }
        const char *thread = control_open ? "conversation-two" : "conversation-one";
        snprintf(expected,sizeof expected,"resume-reply\t%s\t%s%s",thread,prior_run,control_open ? "\topen" : "");
        assert(same(text+used,expected));
        ++control_requests;
        snprintf(answer,sizeof answer,"%u\ts\t%s\t%s\t%s",nonce,thread,prior_run,next_run);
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
static void tap_reply_control(unsigned hint) {
    occlusion_draw_scene();
    struct ControlRect touch = occlusion_hint_box(WIN_NONE,hint);
    assert(touch.w == REPLY_QUEUE_WIDTH && touch.h == 32);
    int x = touch.x+touch.w/2, y = touch.y+touch.h/2+LINUX_STATUS_HEIGHT;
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
    char *other[]={"agenticos","--reply-resume","--open","conversation-two",(char *)prior_run,"--json",NULL};
    char *missing[]={"agenticos","--reply-resume","--open","--json",NULL};
    control_open = true;
    assert(reply_cli(missing,true,result)!=0 && control_requests==2);
    assert(reply_cli(other,false,result)!=0 && control_requests==2);
    on_frame('P',"1");
    assert(reply_cli(other,true,result)!=0 && control_requests==2);
    on_frame('P',"0");
    assert(reply_cli(other,true,result)==0 && control_requests==3 && strstr(result,"conversation-two") && strstr(result,next_run));
    control_open = false;
    char *park[]={"agenticos","--reply-queue","park","conversation-one",(char *)prior_run,"--json",NULL};
    char *restore[]={"agenticos","--reply-queue","restore","conversation-one",(char *)prior_run,"--json",NULL};
    assert(reply_cli(park,false,result)!=0 && queue_control_requests==0);
    on_frame('P',"1");
    assert(reply_cli(park,true,result)!=0 && queue_control_requests==0);
    on_frame('P',"0");
    assert(reply_cli(park,true,result)==0 && queue_control_requests==1 && strstr(result,"\"parked\"") && strstr(result,prior_run));
    assert(reply_cli(restore,true,result)==0 && queue_control_requests==2 && strstr(result,"\"resumable\""));
    puts("終端機接續目前或指定的對話、忙碌及鎖定檢查通過。");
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

static const char saved_text[] = "草稿第一行\n\t下次接著輸入";

static void verify_conversation_drafts(const char *executable) {
    char path[] = "/tmp/aos-reply-draft.XXXXXX";
    on_frame('K', "");
    assert(mkdtemp(path) && !setenv("AGENTICOS_CONVERSATION_DRAFT_DIR", path, 1));
    on_frame('C', "a");
    desktop_clipboard_paste(saved_text);
    assert(same(draft, saved_text));
    conversation_draft_tick(750);
    char persisted[DRAFT];
    conversation_draft_load("a", persisted, sizeof persisted);
    assert(same(persisted, saved_text));

    char filename[sizeof path + 4];
    snprintf(filename, sizeof filename, "%s/61", path);
    struct stat st, after;
    assert(!stat(filename, &st) && (st.st_mode & 0777) == 0600);
    conversation_draft_tick(1500);
    assert(!stat(filename, &after) && st.st_ino == after.st_ino);
    on_frame('C', "b");
    on_frame('K', "navigation");
    assert(!*draft);
    desktop_clipboard_paste("另一個對話的草稿");
    on_frame('C', "a");
    on_frame('K', "navigation");
    assert(same(draft, saved_text));

    pid_t child = fork();
    assert(child >= 0);
    if (!child) {
        execl(executable, executable, "--restore-draft", (char *)NULL);
        _exit(127);
    }
    int status;
    assert(waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status));

    on_frame(ANSWER_CONTROL, "45");
    on_frame(REPLY_INSTRUCTION, "ready\t45\t1");
    assert(!*draft && access(filename, F_OK) && errno == ENOENT);
    on_frame('P', "0");
    on_frame('C', "b");
    on_frame('K', "navigation");
    assert(same(draft, "另一個對話的草稿"));
    on_frame(CONVERSATION_EDIT_FRAME, "draft-deleted\tb");
    assert(!*draft);
    on_frame('C', "a");
    assert(!*draft && !rmdir(path));
    assert(!unsetenv("AGENTICOS_CONVERSATION_DRAFT_DIR"));
    puts("未送出草稿的切換、跨程序復原、確認送出及刪除通過。");
}

int main(int argc,char **argv) {
    if (argc == 2 && same(argv[1], "--restore-draft")) {
        on_frame('C', "a");
        on_frame('K', "navigation");
        assert(same(draft, saved_text));
        return 0;
    }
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
    on_frame(CONVERSATION_EDIT_FRAME,"reply-queue");
    assert(!chat_reply_controls(210,400,420).message);
    on_frame(CONVERSATION_EDIT_FRAME,"branch-page\tconversation-one\t7\t0\t41");
    on_frame(CONVERSATION_EDIT_FRAME,"trace-page\tconversation-one\t6\t1");
    assert(!chat_reply_controls(210,400,420).message);
    on_frame(CONVERSATION_EDIT_FRAME,"trace-page\tconversation-one\t7\t1");
    struct ReplyControls compact = chat_reply_controls(210,400,420);
    assert(compact.resume.w == REPLY_QUEUE_WIDTH && compact.message == 41);
    assert(compact.trace.x+compact.trace.w < compact.queue.x && compact.queue.x+compact.queue.w < compact.resume.x);
    tap_reply_control(T_reply_tool_history);
    assert(window_get(WIN_TOOL_LOG)->open && trace_requests == 1 && trace_message == 41 &&
           same(trace_thread,"conversation-one") && same(draft,"尚未送出的草稿") && resume_available());
    window_close(WIN_TOOL_LOG);
    tap_reply_control(T_reply_queue_park);
    assert(queue_requests==1 && !busy && resume_available());
    assert(same(queue_selection,"park\tconversation-one\t11111111-2222-4333-8444-555555555555"));
    on_frame(REPLY_RESUME,"conversation-one\t11111111-2222-4333-8444-555555555555\tparked");
    assert(reply_parked && !resume_available() && incomplete_reply.text.first && count==1);
    assert(!desktop_reply_selection(sent_selection,sizeof sent_selection));
    assert(same(draft,"尚未送出的草稿"));
    tap_reply_control(T_reply_tool_history);
    assert(window_get(WIN_TOOL_LOG)->open && trace_requests == 2 && trace_message == 41 && reply_parked);
    window_close(WIN_TOOL_LOG);
    tap_reply_control(T_reply_queue_restore);
    assert(queue_requests==2 && same(queue_selection,"restore\tconversation-one\t11111111-2222-4333-8444-555555555555"));
    on_frame(REPLY_RESUME,selection);
    assert(resume_available() && !reply_parked && incomplete_reply.text.first);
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
    on_frame('P', "0");
    verify_conversation_drafts(argv[0]);
    if (getenv("AOS_REPLY_CONTROL_IPC")) {
        verify_reply_control(selection);
        verify_live_reply();
    }
    puts("接續回覆、待接續工具紀錄、移出及加回待接續、補充指示、草稿與語系檢查通過。");
    return 0;
}
