/* 透過正式桌面繪圖、實體按鍵與指標事件核對訊息分支。 */
#define _GNU_SOURCE
#include "window_occlusion_raster.c"
#include "../linux/apps/app-document.h"
#include "../linux/shell/desktop-open.h"
#include "../linux/shell/quick-launch.h"
#include <stdio.h>
#include <unistd.h>
#include <poll.h>
#include <errno.h>
#include <signal.h>
#include "../linux/webview/client.h"
#include "../linux/monitor/gpu-clients.h"
#include <sys/stat.h>
#include <sys/socket.h>
#include "../linux/sharing/screen-share.h"

enum { WIDTH = 960, HEIGHT = 600 };
static uint32_t panel[WIDTH*HEIGHT], pixels[WIDTH*HEIGHT];
static char selection[128], trace_request[128], export_request[128], submitted_text[DRAFT];
static char memory_panel_request[1024];
static char launcher_request[256];
static char branch_control_request[256];
static unsigned requests, submitted, traces, exports, mail_settings_requests, memory_requests, usage_serial, launcher_requests;

static bool wire_test;
static void wire_write(char kind,const char *text) {
    size_t n=strlen(text);
    assert(n<65535);
    unsigned char h[]={0xa5,0x5a,(unsigned char)kind,n&255,n>>8};
    assert(fwrite(h,1,sizeof h,stdout)==sizeof h && fwrite(text,1,n,stdout)==n);
    assert(!fflush(stdout));
}
void send_frame(char kind,const char *text) {
    if (wire_test && (kind=='Q' || kind==ANSWER_CONTROL || kind==REPLY_INSTRUCTION))
        wire_write(kind,text);
    if (kind == DESKTOP_PLAN_CONTROL_FRAME) copy(branch_control_request,sizeof branch_control_request,text);
    if (kind == MEMORY_PANEL_FRAME) copy(memory_panel_request,sizeof memory_panel_request,text);
    if (kind == APP_LAUNCHER_FRAME) {
        ++launcher_requests;
        copy(launcher_request,sizeof launcher_request,text);
    }
    if (kind == 'g') assert(sscanf(text,"v1\t%u\t",&usage_serial) == 1);
    if (kind == CONVERSATION_EDIT_FRAME) {
        ++requests;
        copy(selection,sizeof selection,text);
    }
    if (kind == 'Q') {
        ++submitted;
        copy(submitted_text,sizeof submitted_text,text);
    }
    if (kind == GLOBAL_MEMORY_FRAME) {
        ++memory_requests;
        copy(submitted_text,sizeof submitted_text,text);
    }
    if (kind == CONVERSATION_EXPORT_FRAME) {
        ++exports;
        copy(export_request,sizeof export_request,text);
    }
    if (kind == APP_DOCUMENT_FRAME && same(text,"mail-settings")) ++mail_settings_requests;
    if (kind == TOOL_LOG_FRAME && !same(text,"z\tprobe")) {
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
    struct DockWorkspace area = desktop_chat_workspace(WIDTH,HEIGHT-LINUX_STATUS_HEIGHT);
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
static void press(unsigned key) {
    on_key(key,true);
    on_key(key,false);
}
static bool ends_with(const char *text,const char *suffix) {
    size_t length = strlen(text), ending = strlen(suffix);
    return length >= ending && same(text+length-ending,suffix);
}
static void wait_image_picker(void) {
    uint64_t deadline=hal.millis()+8000;
    while ((file_picker_fd() >= 0 || file_picker_reap_pending()) && hal.millis()<deadline) {
        struct pollfd fd={file_picker_fd(),POLLIN,0};
        poll(&fd,1,10);
        file_picker_poll();
    }
    assert(file_picker_fd()<0 && !file_picker_reap_pending());
    render(NULL);
}
static void next_size(struct ControlRect ratio) {
    tap(ratio);
    assert(linux_context_menu_active());
    press(KEY_DOWN);
    press(KEY_ENTER);
    assert(!linux_context_menu_active());
}
static void image_picker_smoke(void) {
    on_frame('C',"picture");
    on_frame(CONVERSATION_EDIT_FRAME,"branch-page\tpicture\t9\t0");
    render(NULL);
    struct DockWorkspace area=desktop_chat_workspace(WIDTH,HEIGHT-LINUX_STATUS_HEIGHT);
    tap(chat_starter_box(chat_welcome_box(area.w,area.h),3));
    assert(window_focus()==WIN_FILE_PICKER && file_picker_belongs_to(WIN_NONE));
    wait_image_picker();
    press(KEY_ESCAPE);
    assert(!*draft && !window_get(WIN_FILE_PICKER)->open && !submitted);
    copy(draft,sizeof draft,"換成藍色");
    shortcut(KEY_I);
    assert(window_focus()==WIN_FILE_PICKER);
    wait_image_picker();
    press(KEY_END);
    press(KEY_ENTER);
    wait_image_picker();
    assert(window_focus()==WIN_NONE && draft_focused && !submitted);
    assert(same(draft,"圖生圖： \"/tmp/我的 \"\"照片\"\".PnG\" 換成藍色"));
    render(NULL);
    struct ControlRect ratio = chat_choice_box(area.w,area.h);
    assert(ratio.w && same(chat_image_ratio(),"1:1"));
    next_size(ratio);
    assert(same(chat_image_ratio(),"4:3"));
    chat_cycle_strength();
    next_size(ratio);
    assert(same(chat_image_ratio(),"3:2") && chat_image_strength(NULL)==80);
    assert(strstr(draft,"--size 624x416 --strength 80% 換成藍色"));
    for (int n=3;n<IMAGE_AUTO_INDEX;n++) {
        next_size(ratio);
        assert(same(chat_image_ratio(),image_sizes[n].ratio));
    }
    next_size(ratio);
    assert(same(chat_image_ratio(),tr(T_display_text_auto)));
    assert(strstr(draft,"--size auto --strength 80% 換成藍色"));
    next_size(ratio);
    assert(same(chat_image_ratio(),"1:1"));
    copy(draft,sizeof draft,"/edit-image --seed=42 --size=auto --strength 45% sky");
    chat_select_size(0);
    assert(same(draft,"/edit-image --seed=42 --size 512x512 --strength 45% sky"));
    copy(draft,sizeof draft,"圖生圖：@2 --seed @1 --size auto --strength 45% sky");
    assert(chat_image_strength(NULL)==45 && same(chat_image_ratio(),tr(T_display_text_auto)));
    chat_select_size(0);
    chat_cycle_strength();
    assert(same(draft,"圖生圖：@2 --seed @1 --size 512x512 --strength 65% sky"));
    chat_image_chosen("/tmp/new.png",active);
    assert(same(draft,"圖生圖： \"/tmp/new.png\" --seed @1 --size 512x512 --strength 65% sky"));
    copy(draft,sizeof draft,"/image --seed=@2 --size=720x1280 sky");
    chat_select_size(0);
    assert(same(draft,"/image --seed=@2 --size 512x512 sky"));
    copy(draft,sizeof draft,"/image --seed=42 --size=720x1280 sky");
    chat_select_size(0);
    assert(same(draft,"/image --seed=42 --size 512x512 sky"));
    tap(chat_attach_box(area.w,area.h));
    assert(window_focus()==WIN_FILE_PICKER);
    wait_image_picker();
    on_frame('C',"other");
    copy(draft,sizeof draft,"新對話草稿");
    press(KEY_END);
    press(KEY_ENTER);
    wait_image_picker();
    assert(same(draft,"新對話草稿") && !submitted);
    puts("選圖取消、快捷鍵、混合大小寫副檔名、引號、保留草稿、隔離過期選圖通過。");
}
static void message_context(unsigned row) {
    const struct DockWorkspace area = desktop_chat_workspace(WIDTH,HEIGHT-LINUX_STATUS_HEIGHT);
    struct ControlRect card = chat_branch.message_region[row];
    assert(card.w && card.h);
    linux_pointer(area.x+card.x+card.w/2,LINUX_STATUS_HEIGHT+area.y+card.y+card.h/2,false,true);
    linux_pointer_context();
    assert(linux_context_menu_active());
}

static void historical_branch_smoke(const char *screenshot) {
    on_frame('C',"source");
    on_frame('u',"原始需求");
    on_frame('a',"這則回覆可作為另一條路徑的起點。");
    on_frame(CONVERSATION_EDIT_FRAME,"branch-page\tsource\t9\t0\t5\t7");
    on_frame(CONVERSATION_EDIT_FRAME,"history-page\tsource\t9\t1\t1\t0");
    copy(draft,sizeof draft,"原對話尚未送出的草稿");
    for (unsigned locale = 0; locale < UI_LANGUAGE_COUNT; ++locale) {
        desktop_set_language(locale);
        render(NULL);
        message_context(0);
        render(NULL);
        press(KEY_ESCAPE);
        assert(!linux_context_menu_active());
    }
    desktop_set_language(1);
    render(NULL);
    char copied[CLIPBOARD_CAPACITY];
    tap(chat_branch.copy_region[0]);
    assert(clipboard_paste(copied) && same(copied,"原始需求"));
    tap(chat_branch.copy_region[1]);
    assert(clipboard_paste(copied) && same(copied,"這則回覆可作為另一條路徑的起點。"));
    assert(same(draft,"原對話尚未送出的草稿") && !requests);
    message_context(1);
    render(screenshot);
    press(KEY_DOWN);
    press(KEY_ENTER);
    assert(requests == 1 && chat_branch.pending && ends_with(selection,"\tsource\tbranch\t9:7"));
    assert(same(draft,"原對話尚未送出的草稿"));
    on_frame(CONVERSATION_EDIT_FRAME,"done\t1\tstale");
    render(NULL);
    message_context(1);
    press(KEY_UP);
    press(KEY_ENTER);
    char clipboard[CLIPBOARD_CAPACITY];
    assert(clipboard_paste(clipboard) && same(clipboard,"agenticos:conversation/source#7"));
    assert(requests == 1);
    linux_open_conversation_search();
    desktop_clipboard_paste(clipboard);
    uint64_t search_time=hal.millis();
    quick_launch_tick(search_time);
    quick_launch_tick(search_time+500);
    unsigned serial;
    assert(sscanf(launcher_request,"chats\t%u\t0\t",&serial)==1 && ends_with(launcher_request,clipboard));
    char result_frame[160];
    snprintf(result_frame,sizeof result_frame,"chat-results\t%u\t0\nsource\t7\t原始對話\t定位回覆\n",serial);
    on_frame(APP_LAUNCHER_FRAME,result_frame);
    press(KEY_ENTER);
    assert(same(launcher_request,"open-chat\tsource\t7") && !submitted);
    render(NULL);
    message_context(0);
    on_frame(CONVERSATION_EDIT_FRAME,"branch-page\tsource\t10\t0\t5\t7");
    assert(!chat_branch.message_region[0].w);
    press(KEY_DOWN);
    press(KEY_ENTER);
    assert(requests == 1);
    press(KEY_ESCAPE);
    on_frame(CONVERSATION_EDIT_FRAME,"history-page\tsource\t10\t1\t1\t0");
    shortcut(KEY_ENTER);
    assert(requests == 2 && ends_with(selection,"\tsource\tbranch\t10:7"));
    on_frame(CONVERSATION_EDIT_FRAME,"done\t2\tstale");

    char drafts[] = "/tmp/aos-fork-draft.XXXXXX";
    assert(mkdtemp(drafts) && !setenv("AGENTICOS_CONVERSATION_DRAFT_DIR",drafts,1));
    render(NULL);
    message_context(0);
    render(screenshot);
    press(KEY_DOWN);
    press(KEY_DOWN);
    press(KEY_ENTER);
    assert(requests == 3 && ends_with(selection,"\tsource\tedit-branch\t10:5"));
    on_frame('C',"edit-branch");
    assert(!*draft);
    on_frame(CONVERSATION_EDIT_FRAME,"fork-draft\tsource\t過期的草稿");
    assert(!*draft && requests == 3);
    on_frame(CONVERSATION_EDIT_FRAME,"fork-draft\tedit-branch\t原始需求\n\t第二行\n");
    assert(same(draft,"原始需求\n\t第二行\n"));
    assert(requests == 4 && same(selection,"fork-draft-saved\tedit-branch"));
    on_frame(CONVERSATION_EDIT_FRAME,"done\t3\tok");
    copy(draft,sizeof draft,"修改後的需求");
    on_frame(CONVERSATION_EDIT_FRAME,"fork-draft\tedit-branch\t原始需求");
    assert(same(draft,"修改後的需求"));
    on_frame('C',"source");
    assert(same(draft,"原對話尚未送出的草稿"));
    on_frame('C',"edit-branch");
    assert(same(draft,"修改後的需求"));
    on_frame(CONVERSATION_EDIT_FRAME,"draft-deleted\tedit-branch");
    on_frame(CONVERSATION_EDIT_FRAME,"draft-deleted\tsource");
    assert(!rmdir(drafts) && !unsetenv("AGENTICOS_CONVERSATION_DRAFT_DIR"));

    desktop_open_start();
    FILE *ready = fopen("/tmp/fork-ready","w");
    assert(ready && !fclose(ready));
    uint64_t end = hal.millis()+10000;
    while (hal.millis() < end && access("/tmp/fork-done",F_OK)) {
        struct pollfd events[DESKTOP_OPEN_FDS];
        desktop_open_waiters(events);
        poll(events,DESKTOP_OPEN_FDS,15);
        desktop_open_poll(events,hal.millis(),true);
        if (*branch_control_request) {
            unsigned ticket;
            unsigned long long deadline;
            int consumed = 0;
            assert(sscanf(branch_control_request,"%u\t%llu\t%n",&ticket,&deadline,&consumed) == 2 &&
                   deadline && consumed > 0);
            const char *request = branch_control_request+consumed;
            char result[96];
            if (same(request,"fork-thread\tsource\t7\t0\t歷史分支"))
                snprintf(result,sizeof result,"%u\ts\tnew-branch\t7",ticket);
            else if (same(request,"fork-thread\tsource\tlatest\t1\t"))
                snprintf(result,sizeof result,"%u\ts\topened-branch\t11",ticket);
            else if (same(request,"thread-read-state\tsource\t3\tunread"))
                snprintf(result,sizeof result,"%u\ts\t4\t0",ticket);
            else if (same(request,"thread-read-state\tsource\t3\tread"))
                snprintf(result,sizeof result,"%u\tc\t4\t0",ticket);
            else if (same(request,"open-thread\tsource\t7"))
                snprintf(result,sizeof result,"%u\ts\tsource\t7",ticket);
            else if (same(request,"open-thread\tsource\tlatest"))
                snprintf(result,sizeof result,"%u\ts\tsource\t0",ticket);
            else if (same(request,"open-thread\tsource\t999"))
                snprintf(result,sizeof result,"%u\tm",ticket);
            else if (!strncmp(request,"start-fork-reply\t",17)) {
                const char *id = request+17;
                assert(strspn(id,"0123456789abcdef") == 22 && same(id+22,"\tsource\t5\t第二版\n\t保留縮排"));
                assert(desktop_open_reply_start_pending());
                snprintf(result,sizeof result,"%u\ts\t%.22s\t66ada373-c229-46e6-8afb-6bece757c797",ticket,id);
            } else {
                assert(same(request,"fork-thread\tsource\t999\t0\t"));
                snprintf(result,sizeof result,"%u\tm",ticket);
            }
            branch_control_request[0] = 0;
            on_frame(DESKTOP_PLAN_CONTROL_FRAME,result);
        }
    }
    assert(!access("/tmp/fork-done",F_OK));
    puts("歷史訊息選單、四語、失效選單、分支草稿與 CLI 回執通過。");
}
static void history_paging_smoke(void) {
    on_frame('C',"history");
    on_frame('u',"最新訊息");
    on_frame(CONVERSATION_EDIT_FRAME,"branch-page\thistory\t6\t0\t25");
    on_frame(CONVERSATION_EDIT_FRAME,"history-page\thistory\t5\t1\t1\t1");
    assert(!chat_paging.older && !chat_history_page);
    on_frame(CONVERSATION_EDIT_FRAME,"history-page\thistory\t6\t1\t0\t0");
    copy(draft,sizeof draft,"尚未送出的草稿");
    render(NULL);
    struct DockWorkspace area = shell_dock_workspace(WIDTH,HEIGHT-LINUX_STATUS_HEIGHT);
    struct ReplyControls buttons = chat_reply_controls(agent_sidebar_width(area.w)+26,area.w-24,
                                                        chat_status_y(area.w,area.h));
    struct ControlRect older = buttons.history[CHAT_PAGE_OLDER];
    assert(older.w && !buttons.history[CHAT_PAGE_NEWER].w && !buttons.history[CHAT_PAGE_LATEST].w);
    tap(older);
    assert(same(launcher_request,"chat-page\thistory\t6\tolder") && chat_paging.pending == 6);
    unsigned sent = launcher_requests;
    shortcut(KEY_PAGEUP);
    assert(launcher_requests == sent);
    on_frame(CONVERSATION_EDIT_FRAME,"history-rejected\thistory\t5");
    assert(chat_paging.pending == 6);
    on_frame(CONVERSATION_EDIT_FRAME,"history-rejected\thistory\t6");
    assert(!chat_paging.pending);
    tap(older);
    assert(launcher_requests == sent+1);

    on_frame('C',"history");
    on_frame('u',"較早訊息");
    on_frame(CONVERSATION_EDIT_FRAME,"branch-page\thistory\t7\t0\t1");
    on_frame(CONVERSATION_EDIT_FRAME,"history-page\thistory\t7\t0\t1\t0");
    assert(!chat_paging.pending && chat_history_page && same(draft,"尚未送出的草稿"));
    render(NULL);
    assert(occlusion_hint_box(WIN_NONE,T_chat_history_newer).w);
    shortcut(KEY_PAGEDOWN);
    assert(same(launcher_request,"chat-page\thistory\t7\tnewer"));

    on_frame('C',"history");
    char frame[256] = "branch-page\thistory\t8\t0";
    for (int i=2; i<=25; ++i) {
        on_frame('u',"較新頁面由第一則訊息開始閱讀");
        snprintf(frame+strlen(frame),sizeof frame-strlen(frame),"\t%d",i);
    }
    on_frame(CONVERSATION_EDIT_FRAME,frame);
    on_frame(CONVERSATION_EDIT_FRAME,"history-page\thistory\t8\t1\t1\t1");
    assert(chat_paging.top && !scroll);
    render(NULL);
    assert(!chat_paging.top && scroll > 0 && same(draft,"尚未送出的草稿"));
    shortcut(KEY_END);
    assert(same(launcher_request,"chat-page\thistory\t8\tlatest"));
    puts("對話翻頁按鈕、快捷鍵、舊回覆丟棄、捲動起點及草稿保存通過。");
}
static void pending_reply_search_smoke(void) {
    render(NULL);
    assert(!occlusion_hint_box(WIN_NONE,T_chat_pending_title).w);
    on_frame(CONVERSATION_EDIT_FRAME,"resume-search");
    render(NULL);
    assert(!occlusion_hint_box(WIN_NONE,T_chat_pending_title).w);
    tap(control_quick_button(agent_sidebar_width(WIDTH)-50-36*(threads_prev+threads_next),THREAD_LABEL_Y-8));
    assert(window_focus() != WIN_QUICK_LAUNCH);
    tap(sidebar_action(agent_sidebar_width(WIDTH),false));
    press(KEY_F3);
    assert(window_focus() == WIN_QUICK_LAUNCH && quick_launch_title() == T_chat_pending_title);
    quick_launch_tick(hal.millis()+500);
    unsigned pending, all;
    assert(sscanf(launcher_request,"pending-chats\t%u\t0\t",&pending) == 1);
    press(KEY_F3);
    quick_launch_tick(hal.millis()+500);
    assert(quick_launch_title() == T_chat_search_title &&
           sscanf(launcher_request,"chats\t%u\t0\t",&all) == 1 && all != pending);
    char frame[256];
    snprintf(frame,sizeof frame,"chat-results\t%u\t0\nold\t0\t已失效\t上一次的清單\n",pending);
    on_frame(APP_LAUNCHER_FRAME,frame);
    press(KEY_ENTER);
    assert(window_focus() == WIN_QUICK_LAUNCH && !strncmp(launcher_request,"chats\t",6));
    press(KEY_F3);
    quick_launch_tick(hal.millis()+500);
    assert(sscanf(launcher_request,"pending-chats\t%u\t0\t",&pending) == 1 && pending != all);
    snprintf(frame,sizeof frame,"chat-results\t%u\t0\ninterrupted\t0\t待接續的對話\t重新核對測試結果\n",pending);
    on_frame(APP_LAUNCHER_FRAME,frame);
    render(getenv("AOS_PENDING_REPLY_SEARCH_SCREENSHOT"));
    press(KEY_ENTER);
    assert(!window_get(WIN_QUICK_LAUNCH)->open && same(launcher_request,"open-chat\tinterrupted\t0"));
    linux_open_conversation_search();
    render(NULL);
    assert(!occlusion_hint_box(WIN_QUICK_LAUNCH,T_chat_parked_filter).w);
    on_frame(CONVERSATION_EDIT_FRAME,"parked-search");
    on_frame(CONVERSATION_EDIT_FRAME,"archive-search");
    render(NULL);
    struct ControlRect parked = occlusion_hint_box(WIN_QUICK_LAUNCH,T_chat_parked_filter);
    assert(parked.w && parked.x >= occlusion_hint_box(WIN_QUICK_LAUNCH,T_chat_pending_filter).x+parked.w);
    assert(parked.x+parked.w <= occlusion_hint_box(WIN_QUICK_LAUNCH,T_chat_archived_filter).x);
    struct DockWorkspace offset=desktop_chat_workspace(WIDTH,HEIGHT-LINUX_STATUS_HEIGHT);
    parked.x-=offset.x;
    parked.y-=offset.y;
    tap(parked);
    assert(quick_launch_title()==T_chat_parked_title);
    on_key(KEY_LEFT_SHIFT,true);
    press(KEY_F3);
    on_key(KEY_LEFT_SHIFT,false);
    assert(quick_launch_title()==T_chat_search_title);
    on_key(KEY_LEFT_SHIFT,true);
    press(KEY_F3);
    on_key(KEY_LEFT_SHIFT,false);
    quick_launch_tick(hal.millis()+500);
    unsigned removed;
    assert(sscanf(launcher_request,"parked-chats\t%u\t0\t",&removed)==1);
    snprintf(frame,sizeof frame,"chat-results\t%u\t0\nsaved\t0\t已移出\t整理磁碟狀態\n",removed);
    on_frame(APP_LAUNCHER_FRAME,frame);
    render(NULL);
    press(KEY_ENTER);
    assert(!window_get(WIN_QUICK_LAUNCH)->open && same(launcher_request,"open-chat\tsaved\t0"));
    puts("已移出待接續篩選、Shift+F3 及原對話定位通過。");
    puts("待接續回覆的入口、F3 篩選、舊回覆丟棄和開啟最新對話通過。");
}
static void memory_tap(int x,int y) {
    const struct Window *window = window_get(WIN_MEMORY);
    x += window->x+2;
    y += window->y+36+LINUX_STATUS_HEIGHT;
    linux_pointer(x,y,false,true);
    linux_pointer(x,y,true,true);
    linux_pointer(x,y,false,true);
}
static void memory_panel_smoke(const char *preview) {
    struct SettingsMatch match;
    assert(shell_settings_find("全局記憶",&match,1)==1);
    assert(same(match.id,"global-memory") && shell_settings_open_page(match.id));
    on_frame(MEMORY_PANEL_FRAME,"v1");
    unsigned request;
    assert(sscanf(memory_panel_request,"v1\t%u\tlist",&request)==1);
    char frame[384];
    snprintf(frame,sizeof frame,"v1\t%u\tok\n",request+1);
    on_frame(MEMORY_PANEL_FRAME,frame);
    memory_tap(30,25);
    assert(!memory_view_editor());
    snprintf(frame,sizeof frame,"v1\t%u\tok\n",request);
    on_frame(MEMORY_PANEL_FRAME,frame);
    render(NULL);
    assert(occlusion_hint_box(WIN_MEMORY,T_memory_add).w);
    memory_tap(30,25);
    assert(memory_view_editor());
    press(KEY_U);
    press(KEY_N);
    press(KEY_I);
    press(KEY_T);
    press(KEY_S);
    assert(same(memory_view_editor(),"units"));
    press(KEY_TAB);
    const char *note = "使用公里\n使用 24 小時制";
    clipboard_copy(note);
    on_key(KEY_LEFT_CTRL,true);
    press(KEY_PASTE);
    on_key(KEY_LEFT_CTRL,false);
    assert(same(memory_view_editor(),note));
    int w = window_get(WIN_MEMORY)->w-4;
    memory_tap(w-30,25);
    assert(sscanf(memory_panel_request,"v1\t%u\t",&request)==1);
    char expected[180];
    snprintf(expected,sizeof expected,"v1\t%u\tset\tunits\t-\t%s",request,note);
    assert(same(memory_panel_request,expected));
    const char *revision = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
    snprintf(frame,sizeof frame,"v1\t%u\tok\nunits\t%s\t%zu\n%s\n",
             request,revision,strlen(note),note);
    on_frame(MEMORY_PANEL_FRAME,frame);
    render(NULL);
    memory_tap(28,70);
    assert(same(memory_view_editor(),note));
    if (preview) render(preview);
    press(KEY_ENTER);
    press(KEY_CUT);
    char edited[100];
    snprintf(edited,sizeof edited,"%s\nx",note);
    assert(same(memory_view_editor(),edited));
    const char *current = "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb";
    for (unsigned attempt=0;attempt<2;++attempt) {
        memory_tap(w-30,25);
        assert(sscanf(memory_panel_request,"v1\t%u\t",&request)==1);
        snprintf(expected,sizeof expected,"v1\t%u\tset\t%s\t%s\t%s",request,
                 attempt ? "v" : "units",attempt ? "-" : revision,edited);
        assert(same(memory_panel_request,expected));
        snprintf(frame,sizeof frame,"v1\t%u\tmemory_changed\n",request);
        on_frame(MEMORY_PANEL_FRAME,frame);
        render(NULL);
        assert(occlusion_hint_box(WIN_MEMORY,T_picker_save_title).w);
        if (!attempt) memory_tap(w-30,25);
        else {
            on_key(KEY_LEFT_CTRL,true);
            on_key(KEY_LEFT_SHIFT,true);
            press(KEY_S);
            on_key(KEY_LEFT_SHIFT,false);
            on_key(KEY_LEFT_CTRL,false);
        }
        assert(same(memory_panel_request,expected) && same(memory_view_editor(),""));
        press(KEY_PASTE);
        if (attempt) press(KEY_2);
        press(KEY_TAB);
        assert(same(memory_view_editor(),edited));
    }
    memory_tap(w-30,25);
    assert(sscanf(memory_panel_request,"v1\t%u\t",&request)==1);
    snprintf(expected,sizeof expected,"v1\t%u\tset\tv2\t-\t%s",request,edited);
    assert(same(memory_panel_request,expected));
    snprintf(frame,sizeof frame,"v1\t%u\tok\nunits\t%s\t3\nCLI\nv2\t%s\t%zu\n%s\n",
             request,current,revision,strlen(edited),edited);
    on_frame(MEMORY_PANEL_FRAME,frame);
    memory_tap(28,70);
    assert(same(memory_view_editor(),"CLI"));
    memory_tap(w-78,25);
    assert(!memory_view_editor() && same(memory_panel_request,expected));
    memory_tap(w-70,140);
    assert(sscanf(memory_panel_request,"v1\t%u\t",&request)==1);
    snprintf(expected,sizeof expected,"v1\t%u\tremove\tunits\t%s",request,current);
    assert(same(memory_panel_request,expected));
    snprintf(frame,sizeof frame,"v1\t%u\tok\n",request);
    on_frame(MEMORY_PANEL_FRAME,frame);
    on_frame(MEMORY_PANEL_FRAME,"v2");
    press(KEY_F5);
    assert(sscanf(memory_panel_request,"v2\t%u",&request)==1);
    snprintf(frame,sizeof frame,"v2\t%u\tok\t0\n",request);
    on_frame(MEMORY_PANEL_FRAME,frame);
    render(NULL);
    memory_tap(w/2,window_get(WIN_MEMORY)->h-40-50);
    assert(sscanf(memory_panel_request,"v2\t%u",&request)==1);
    snprintf(expected,sizeof expected,"v2\t%u\tplans\t1",request);
    assert(same(memory_panel_request,expected));
    snprintf(frame,sizeof frame,"v2\t%u\tok\t1\n",request);
    on_frame(MEMORY_PANEL_FRAME,frame);
    press(KEY_SPACE);
    assert(sscanf(memory_panel_request,"v2\t%u",&request)==1);
    snprintf(expected,sizeof expected,"v2\t%u\tplans\t0",request);
    assert(same(memory_panel_request,expected));
    snprintf(frame,sizeof frame,"v2\t%u\tok\t0\n",request);
    on_frame(MEMORY_PANEL_FRAME,frame);
    on_frame(MEMORY_PANEL_FRAME,"v3");
    on_frame(MEMORY_PANEL_FRAME,"v2");
    press(KEY_F5);
    assert(sscanf(memory_panel_request,"v3\t%u",&request)==1);
    snprintf(frame,sizeof frame,"v3\t%u\tok\t0\t1\n",request);
    on_frame(MEMORY_PANEL_FRAME,frame);
    render(NULL);
    memory_tap(w/2,window_get(WIN_MEMORY)->h-40-92);
    assert(sscanf(memory_panel_request,"v3\t%u",&request)==1);
    snprintf(expected,sizeof expected,"v3\t%u\tchats\t0",request);
    assert(same(memory_panel_request,expected));
    snprintf(frame,sizeof frame,"v3\t%u\tok\t0\t0\n",request);
    on_frame(MEMORY_PANEL_FRAME,frame);
    press(KEY_TAB);
    press(KEY_SPACE);
    assert(sscanf(memory_panel_request,"v3\t%u",&request)==1);
    snprintf(expected,sizeof expected,"v3\t%u\tplans\t1",request);
    assert(same(memory_panel_request,expected));
    snprintf(frame,sizeof frame,"v3\t%u\tok\t1\t0\n",request);
    on_frame(MEMORY_PANEL_FRAME,frame);
    press(KEY_TAB);
    press(KEY_SPACE);
    assert(sscanf(memory_panel_request,"v3\t%u",&request)==1);
    snprintf(expected,sizeof expected,"v3\t%u\tchats\t1",request);
    assert(same(memory_panel_request,expected));
    snprintf(frame,sizeof frame,"v3\t%u\tok\t1\t1\n",request);
    on_frame(MEMORY_PANEL_FRAME,frame);
    render(NULL);
    assert(!occlusion_hint_box(WIN_MEMORY,T_memory_backup).w);
    on_frame(MEMORY_PANEL_FRAME,"backup-v1");
    render(NULL);
    assert(occlusion_hint_box(WIN_MEMORY,T_memory_backup).w);
    on_key(KEY_LEFT_CTRL,true);
    press(KEY_E);
    on_key(KEY_LEFT_CTRL,false);
    assert(sscanf(memory_panel_request,"v3\t%u",&request)==1);
    snprintf(expected,sizeof expected,"v3\t%u\tbackup",request);
    assert(same(memory_panel_request,expected));
    snprintf(frame,sizeof frame,"%u\ts\t/home/agenticos/Documents/Memory_wrong.json",request+1);
    on_frame(MEMORY_PANEL_FRAME,frame);
    snprintf(frame,sizeof frame,"%u\te",request);
    on_frame(MEMORY_PANEL_FRAME,frame);
    render(NULL);
    assert(!occlusion_hint_box(WIN_MEMORY,T_files_search_locate).w);
    memory_tap(w-30-CONTROL_QUICK_WIDTH-CONTROL_QUICK_GAP,25);
    unsigned retry;
    assert(sscanf(memory_panel_request,"v3\t%u",&retry)==1 && retry!=request);
    snprintf(expected,sizeof expected,"v3\t%u\tbackup",retry);
    assert(same(memory_panel_request,expected));
    snprintf(frame,sizeof frame,"%u\ts\t/home/agenticos/Documents/AgenticOS Reports/Memory_test.json",retry);
    on_frame(MEMORY_PANEL_FRAME,frame);
    render(NULL);
    assert(occlusion_hint_box(WIN_MEMORY,T_files_search_locate).w);
    assert(!occlusion_hint_box(WIN_MEMORY,T_memory_search).w);
    on_frame(MEMORY_PANEL_FRAME,"filter-v1");
    render(NULL);
    assert(occlusion_hint_box(WIN_MEMORY,T_memory_search).w);
    on_key(KEY_LEFT_CTRL,true);
    press(KEY_F);
    clipboard_copy("Café");
    press(KEY_PASTE);
    on_key(KEY_LEFT_CTRL,false);
    assert(same(memory_view_editor(),"Café"));
    press(KEY_ENTER);
    assert(sscanf(memory_panel_request,"v3\t%u",&request)==1);
    snprintf(expected,sizeof expected,"v3\t%u\tfilter\tCafé\tlist",request);
    assert(same(memory_panel_request,expected));
    const char *matched = "使用公里\nCafé";
    snprintf(frame,sizeof frame,"v3\t%u\tok\t1\t1\nunits\t%s\t%zu\n%s\n",
             request,current,strlen(matched),matched);
    on_frame(MEMORY_PANEL_FRAME,frame);
    memory_tap(28,114);
    assert(same(memory_view_editor(),matched));
    memory_tap(w-124,115);
    press(KEY_CUT);
    memory_tap(w-30,25);
    assert(sscanf(memory_panel_request,"v3\t%u",&request)==1);
    snprintf(expected,sizeof expected,"v3\t%u\tfilter\tCafé\tset\tunits\t%s\tx",request,current);
    assert(same(memory_panel_request,expected));
    snprintf(frame,sizeof frame,"v3\t%u\tok\t1\t1\n",request);
    on_frame(MEMORY_PANEL_FRAME,frame);
    press(KEY_ESCAPE);
    assert(window_get(WIN_MEMORY)->open);
    assert(sscanf(memory_panel_request,"v3\t%u",&request)==1);
    snprintf(expected,sizeof expected,"v3\t%u\tlist",request);
    assert(same(memory_panel_request,expected));
    snprintf(frame,sizeof frame,"v3\t%u\tok\t1\t1\n",request);
    on_frame(MEMORY_PANEL_FRAME,frame);
    press(KEY_ESCAPE);
    assert(!window_get(WIN_MEMORY)->open);
}
static uint64_t usage_region_pixels(int offset,int height) {
    const struct Window *window = window_get(WIN_USAGE);
    int top = LINUX_STATUS_HEIGHT+window->y+36+offset;
    assert(top >= 0 && top+height <= HEIGHT);
    uint64_t hash = 0;
    for (int y = top;y < top+height;++y)
        for (int x = window->x+10;x < window->x+window->w-10;++x)
            hash = hash*31+pixels[y*WIDTH+x];
    return hash;
}

static uint64_t usage_card_pixels(void) { return usage_region_pixels(298,106); }

static void archived_conversation_smoke(void) {
    on_frame(CONVERSATION_EDIT_FRAME,"ready");
    on_frame(CONVERSATION_EDIT_FRAME,"archive-search");
    on_frame('T',"");
    on_frame('I',"source\t原始對話");
    assert(open_thread_options(0));
    press(KEY_DOWN);
    press(KEY_DOWN);
    press(KEY_ENTER);
    unsigned archive;
    assert(sscanf(selection,"%u",&archive) == 1 && ends_with(selection,"\tsource\tarchive\t"));
    char frame[256];
    snprintf(frame,sizeof frame,"done\t%u\tok",archive);
    on_frame(CONVERSATION_EDIT_FRAME,frame);
    assert(!window_get(WIN_THREAD_OPTIONS)->open);

    linux_open_conversation_search();
    press(KEY_F6);
    assert(window_focus() == WIN_QUICK_LAUNCH && quick_launch_title() == T_chat_archived_title);
    quick_launch_tick(hal.millis()+500);
    unsigned list;
    assert(sscanf(launcher_request,"archived-chats\t%u\t0\t",&list) == 1);
    snprintf(frame,sizeof frame,"chat-results\t%u\t0\nsource\t0\t原始對話\t\n",list);
    on_frame(APP_LAUNCHER_FRAME,frame);
    render(NULL);
    assert(occlusion_hint_box(WIN_QUICK_LAUNCH,T_thread_restore).w);
    press(KEY_ENTER);
    unsigned restore;
    assert(sscanf(launcher_request,"restore-chat\t%u\t",&restore) == 1 && ends_with(launcher_request,"\tsource"));
    snprintf(frame,sizeof frame,"restore-result\t%u\tok",restore+1);
    on_frame(APP_LAUNCHER_FRAME,frame);
    press(KEY_ENTER);
    assert(ends_with(launcher_request,"\tsource"));
    snprintf(frame,sizeof frame,"restore-result\t%u\tok",restore);
    on_frame(APP_LAUNCHER_FRAME,frame);
    quick_launch_tick(hal.millis()+500);
    unsigned updated;
    assert(sscanf(launcher_request,"archived-chats\t%u\t0\t",&updated) == 1 && updated != list);
    assert(window_get(WIN_QUICK_LAUNCH)->open);
    press(KEY_ESCAPE);
    puts("原生對話選單的封存、F6 搜尋、還原確認及清單刷新通過。");
}

static void context_compaction_smoke(const char *path) {
    on_frame(CONVERSATION_EDIT_FRAME,"ready");
    on_frame(CONVERSATION_EDIT_FRAME,"archive-search");
    on_frame(CONVERSATION_EDIT_FRAME,"context-compaction");
    on_frame('T',"");
    on_frame('I',"source\t原始對話");
    copy(draft,sizeof draft,"尚未送出的草稿");
    assert(open_thread_options(0));
    render(NULL);
    for (unsigned i=0;i<3;++i) press(KEY_DOWN);
    press(KEY_ENTER);
    unsigned nonce;
    assert(sscanf(selection,"%u",&nonce) == 1 && ends_with(selection,"\tsource\tcompact\t"));
    char reply[64];
    snprintf(reply,sizeof reply,"done\t%u\tcontext_compact_empty",nonce);
    on_frame(CONVERSATION_EDIT_FRAME,reply);
    assert(thread_options.notice == T_context_compact_empty && window_get(WIN_THREAD_OPTIONS)->open);
    press(KEY_ENTER);
    assert(sscanf(selection,"%u",&nonce) == 1);
    snprintf(reply,sizeof reply,"done\t%u\tok",nonce);
    on_frame(CONVERSATION_EDIT_FRAME,reply);
    on_frame('S',"context_compacting");
    on_frame(ANSWER_CONTROL,"8");
    assert(desktop_reply_busy() && status_id == T_context_compacting);
    on_frame(ANSWER_CONTROL,"");
    on_frame('S',"context_compacted");
    on_frame('P',"0");
    assert(!desktop_reply_busy() && !window_get(WIN_THREAD_OPTIONS)->open);

    assert(open_thread_options(0));
    for (unsigned i=0;i<4;++i) press(KEY_DOWN);
    press(KEY_ENTER);
    assert(sscanf(selection,"%u",&nonce) == 1 && ends_with(selection,"\tsource\treset-context\t"));
    snprintf(reply,sizeof reply,"done\t%u\tok",nonce);
    on_frame(CONVERSATION_EDIT_FRAME,reply);
    assert(!window_get(WIN_THREAD_OPTIONS)->open && same(draft,"尚未送出的草稿"));
    // 舊服務沒有清單，選單維持舊的動作與順序。新清單按識別碼核對設定。
    assert(open_thread_options(0));
    assert(thread_menu_count() == 6);
    on_frame(CONVERSATION_EDIT_FRAME,"auto-context\tsource");
    assert(thread_menu_count() == 6);
    press(KEY_ESCAPE);
    for (unsigned enabled=0;enabled<2;++enabled) {
        on_frame(CONVERSATION_EDIT_FRAME,enabled ? "auto-context\tsource" : "auto-context\tother");
        assert(open_thread_options(0));
        assert(thread_menu_count() == 7);
        assert(thread_menu_caption(5) == (enabled ? T_context_auto_disable : T_context_auto_enable));
        for (unsigned i=0;i<5;++i) press(KEY_DOWN);
        render(enabled ? NULL : path);
        press(KEY_ENTER);
        assert(sscanf(selection,"%u",&nonce) == 1 && ends_with(selection,
               enabled ? "\tsource\tauto-context\t0" : "\tsource\tauto-context\t1"));
        snprintf(reply,sizeof reply,"done\t%u\tok",nonce);
        on_frame(CONVERSATION_EDIT_FRAME,reply);
        assert(same(draft,"尚未送出的草稿"));
    }
    puts("壓縮與清除上下文、自動摘要、舊版選單、錯誤狀態及草稿保存通過。");
}

static void conversation_read_smoke(const char *screenshot) {
    on_frame(CONVERSATION_EDIT_FRAME,"ready");
    on_frame(CONVERSATION_EDIT_FRAME,"archive-search");
    on_frame(CONVERSATION_EDIT_FRAME,"context-compaction");
    on_frame('T',"");
    on_frame('I',"source\t原始對話");
    on_frame('I',"side\t等待閱讀的另一則對話");
    on_frame('C',"source");
    on_frame('u',"原始提問");
    on_frame('a',"保存的回覆");
    on_frame(CONVERSATION_EDIT_FRAME,"branch-page\tsource\t3\t0\t1\t2");
    on_frame(CONVERSATION_EDIT_FRAME,"read-state\tsource\t4\t2");
    on_frame(CONVERSATION_EDIT_FRAME,"read-state\tside\t9\t0");
    assert(chat_read.unread && chat_read.first == 2 && threads[1].read.unread && threads[1].read.first == 0);
    render(NULL);
    unsigned initial = requests;
    acknowledge_drawn_reply();
    assert(requests == initial);

    tap((struct ControlRect){46,THREAD_LIST_Y+THREAD_PITCH+2,81,32});
    assert(same(selection,"open-unread\tside\t9"));
    assert(open_thread_options(0));
    assert(linux_context_menu_active() && !window_get(WIN_THREAD_OPTIONS)->open);
    assert(thread_menu_caption(0)==T_thread_rename && thread_menu_caption(2)==T_chat_mark_read);
    render(screenshot);
    press(KEY_DOWN);
    press(KEY_DOWN);
    press(KEY_ENTER);
    unsigned nonce;
    assert(sscanf(selection,"%u",&nonce) == 1 && ends_with(selection,"\tsource\tmark-read\t4"));
    on_frame(CONVERSATION_EDIT_FRAME,"read-state\tsource\t5\t2");
    char reply[96];
    snprintf(reply,sizeof reply,"done\t%u\tchat_read_conflict",nonce);
    on_frame(CONVERSATION_EDIT_FRAME,reply);
    assert(thread_options.notice == T_chat_read_conflict && chat_read.revision == 5);
    press(KEY_ESCAPE);

    unsigned before = requests;
    on_frame(CONVERSATION_EDIT_FRAME,"read-delivered\tsource\t4\t2");
    render(NULL);
    acknowledge_drawn_reply();
    assert(requests == before);
    on_frame(CONVERSATION_EDIT_FRAME,"read-delivered\tsource\t5\t2");
    render(NULL);
    host_display_visible = false;
    acknowledge_drawn_reply();
    assert(requests == before);
    host_display_visible = true;
    acknowledge_drawn_reply();
    assert(requests == before+1 && same(selection,"seen-reply\tsource\t5\t2"));
    acknowledge_drawn_reply();
    assert(requests == before+1);
    on_frame(CONVERSATION_EDIT_FRAME,"read-state\tsource\t6\t-");
    assert(open_thread_options(0));
    press(KEY_DOWN);
    press(KEY_DOWN);
    press(KEY_ENTER);
    assert(ends_with(selection,"\tsource\tmark-unread\t6"));
    puts("未讀標記、前景收據、歷史跳轉、版本衝突與手動標記通過。");
}

// 與 Rust Session 透過 Unix socket 雙向通訊，依實際回報順序驅動桌面。
static int receive_chat_frame(FILE *input,char *buf,size_t capacity) {
    unsigned char header[5];
    size_t bytes=fread(header,1,sizeof header,input);
    if (!bytes && feof(input)) return EOF;
    assert(bytes==sizeof header && header[0]==0xa5 && header[1]==0x5a);
    unsigned n=header[3]+256u*header[4];
    assert(n<65535 && n<capacity && fread(buf,1,n,input)==n);
    buf[n]=0;
    if (header[2]=='S') fprintf(stderr,"狀態 %s\n",buf);
    on_frame((char)header[2],buf);
    return header[2];
}
static void receive_until(unsigned char kind,const char *value) {
    static char buf[65536];
    for (;;) {
        int type=receive_chat_frame(stdin,buf,sizeof buf);
        assert(type!=EOF);
        if (type==kind && same(buf,value)) return;
    }
}
static void chat_wire_roundtrip(void) {
    wire_test=true;
    wire_write('H',"");
    receive_until(CONVERSATION_EDIT_FRAME,"ready");
    wire_write('@',"advanced");
    receive_until('@',"advanced");
    assert(desktop_agent() && online && provider_ready);
    copy(draft,sizeof draft,"一般對話");
    submit();
    receive_until('&',"");
    assert(!busy && count==2 && !*draft);
    assert(dialogue_models.count==2);
    for (int i=0;i<dialogue_models.count;++i)
        if (same(dialogue_models.items[i].name,"Qwen4-35B-A3B")) chat_choose_dialogue(i);
    assert(same(dialogue_target,"Qwen4-35B-A3B"));
    chat_effort_choose(chat_effort_count()-1);
    int selected=effort_selection;
    assert(selected>0);
    wire_write('H',"");
    receive_until(CONVERSATION_EDIT_FRAME,"ready");
    assert(same(dialogue_target,"Qwen4-35B-A3B") && effort_selection==selected);
    chat_choose_mode(1);
    chat_select_size(3);
    assert(picture_models.count==1);
    chat_model_menu(320,80);
    press(KEY_DOWN);
    press(KEY_ENTER);
    assert(strstr(draft,"--model z-image-turbo"));
    append(draft,DRAFT,"--seed 12345 海邊的燈塔");
    for (int turn=0;turn<2;++turn) {
        fprintf(stderr,"送出 %s\n",draft);
        submit();
        receive_until('&',"");
        fprintf(stderr,"完成後 %s\n",draft);
        assert(!busy && count==4+turn*2 && chat_image_response(count-1));
        assert(same(draft,"/generate --model z-image-turbo --size 768x432 "));
        wire_write('H',"");
        receive_until(CONVERSATION_EDIT_FRAME,"ready");
        assert(same(chat_picture_model(),"z-image-turbo") && chat_size_index(NULL,NULL)==3);
        assert(!*chat_visible_prompt() && !chat_image_source());
        render(NULL);
        if (!turn) append(draft,DRAFT,"雨後的森林");
    }
}
static void chat_drag_test(int x,int y,int dx,int dy) {
    y+=LINUX_STATUS_HEIGHT;
    linux_pointer(x,y,false,true);
    linux_pointer(x,y,true,true);
    linux_pointer(x+dx,y+dy,true,true);
    linux_pointer(x+dx,y+dy,false,true);
    render(NULL);
}
static void chat_frame_test(const char *path) {
    int h=HEIGHT-LINUX_STATUS_HEIGHT;
    struct DockWorkspace work=shell_dock_workspace(WIDTH,h);
    render(NULL);
    struct DockWorkspace a=desktop_chat_workspace(WIDTH,h);
    chat_drag_test(a.x+100,a.y-16,30,30);
    assert(desktop_chat_workspace(WIDTH,h).x==a.x);
    chat_drag_test(a.x+a.w-20,a.y-16,0,0);
    chat_drag_test(a.x+a.w,a.y+a.h,-184,-72);
    struct DockWorkspace smaller=desktop_chat_workspace(WIDTH,h);
    assert(smaller.w==a.w-184 && smaller.h==a.h-72);
    chat_drag_test(smaller.x+100,smaller.y-16,120,42);
    a=desktop_chat_workspace(WIDTH,h);
    assert(a.x==smaller.x+120 && a.y==smaller.y+42);
    chat_drag_test(a.x+a.w-20,a.y-16,0,0);
    struct DockWorkspace full=desktop_chat_workspace(WIDTH,h);
    assert(full.w==work.w-4 && full.h==work.h-CHAT_CAPTION_HEIGHT-4);
    chat_drag_test(full.x+full.w-20,full.y-16,0,0);
    assert(desktop_chat_workspace(WIDTH,h).x==a.x && desktop_chat_workspace(WIDTH,h).w==a.w);
    window_open(WIN_CALCULATOR);
    render(NULL);
    const struct Window *tool=window_get(WIN_CALCULATOR);
    int x=tool->x+tool->w/2,y=tool->y+tool->h/2;
    assert(window_at(x,y)==WIN_CALCULATOR);
    chat_drag_test(a.x+22,a.y-16,0,0);
    assert(window_focus()==WIN_NONE && window_at(x,y)==WIN_NONE && tool->open && !tool->minimized);
    render(path);
    chat_drag_test(a.x+a.w-60,a.y-16,0,0);
    assert(window_at(x,y)==WIN_CALCULATOR);
    window_close(WIN_CALCULATOR);
    chat_drag_test(a.x+100,a.y-16,-40,-10);
    assert(desktop_chat_workspace(WIDTH,h).x==a.x);
    puts("對話固定、拖曳、縮放、最大化還原與圖層命中通過。");
}

/* 使用正式 WebView 通道，僅將背景計時推進至逾時邊界。 */
static void wait_chat_view(int position) {
    uint64_t end=hal.millis()+10000;
    do {
        transcript_poll(hal.millis(),true);
        if (dirty || !transcript.shown) render(NULL);
        assert(transcript.open && !transcript.failed);
        if (transcript.shown && transcript_position.valid && transcript_position.offset==position) return;
        usleep(10000);
    } while (hal.millis()<end);
    fprintf(stderr,"等待捲動位置 %d，目前 %d，顯示 %d\n",position,transcript_position.offset,transcript.shown);
    assert(false);
}
static void chat_idle_test(void) {
    webview_set_render_node(getenv("AGENTICOS_WEBVIEW_RENDER_NODE"));
    desktop_chat_install(&chat_web_driver);
    on_frame('C',"source");
    on_frame(CONVERSATION_EDIT_FRAME,"desktop-provider\tlocal");
    on_frame('u',"段落測試");
    char body[4096]="";
    for (int i=0;i<60;i++) append(body,sizeof body,"- 正在閱讀的段落\n");
    on_frame('a',body);
    on_frame(CONVERSATION_EDIT_FRAME,"branch-page\tsource\t1\t0\t1\t2");
    on_frame(CONVERSATION_EDIT_FRAME,"time-page\tsource\t1\t1700000000000\t1700000002000");
    assert(history[1].timestamp_ms==1700000002000ULL);
    strcpy(draft,"未送出的草稿");
    render(NULL);
    assert(transcript.open && !transcript.shown && !history[0].measured_width && !history[1].measured_width);
    wait_chat_view(-1);
    transcript_scroll(-4096);
    wait_chat_view(0);
    struct ControlRect message=transcript.rect[0];
    assert(message.w && message.h);
    chat_drag_test(chat_viewport.x+message.x+16,chat_viewport.y+message.y+message.h-23,message.w-32,0);
    for (int i=0;i<200 && !desktop_chat_selection();++i) {
        usleep(10000);
        transcript_poll(hal.millis(),true);
        if (dirty) render(NULL);
    }
    assert(desktop_chat_selection() && same(desktop_chat_selection(),"段落測試"));
    on_key(KEY_LEFT_CTRL,true); press(KEY_COPY); on_key(KEY_LEFT_CTRL,false);
    char clip[CLIPBOARD_CAPACITY];
    assert(clipboard_paste(clip) && same(clip,"段落測試"));
    puts("訊息區滑鼠拖曳選取與 Ctrl+C 複製通過。");
    transcript_scroll(180);
    wait_chat_view(180);
    struct GpuRoots roots={0};
    webview_gpu_roots(&roots);
    assert(roots.chat>0 && webview_stats().buffers);
    window_open(WIN_CALCULATOR);
    render(NULL);
    assert(transcript.shown && !transcript_deadline && webview_stats().visible==1);
    window_close(WIN_CALCULATOR);
    window_open(WIN_SETTINGS);
    assert(window_place(WIN_SETTINGS,WINDOW_MAXIMIZED));
    render(NULL);
    assert(!transcript.shown && transcript_deadline && !webview_stats().visible);
    transcript_poll(transcript_deadline-1,true);
    assert(transcript.open);
    window_close(WIN_SETTINGS);
    render(NULL);
    assert(transcript.shown && !transcript_deadline && webview_stats().visible==1);
    window_open(WIN_SETTINGS);
    assert(window_place(WIN_SETTINGS,WINDOW_MAXIMIZED));
    render(NULL);
    assert(transcript_deadline);
    uint64_t buffers=webview_stats().buffers;
    transcript_poll(transcript_deadline,true);
    render(NULL);
    assert(!transcript.open && !webview_stats().attached && !webview_stats().buffers);
    for (int i=0;i<400 && !kill(roots.chat,0);i++) {
        usleep(10000);
        transcript_poll(hal.millis(),true);
    }
    assert(kill(roots.chat,0)<0 && errno==ESRCH);
    window_close(WIN_SETTINGS);
    render(NULL);
    assert(transcript.open && !transcript.shown && !history[0].measured_width && !history[1].measured_width);
    wait_chat_view(180);
    assert(webview_stats().visible==1);
    assert(same(draft,"未送出的草稿"));
    on_frame('C',"second");
    on_frame('u',"新頁面");
    render(NULL);
    assert(!transcript.shown && !history[0].measured_width);
    transcript_poll(hal.millis(),true);
    assert(!transcript.open);
    char *data=transcript_data(true);
    assert(data && !strstr(data,"\"position\""));
    free(data);
    printf("部分遮擋和短暫切換保留畫面，逾時回收 %" PRIu64 " 位元組，復原捲動與草稿通過。\n",buffers);
}

static bool interrupted_image_write(int fd) {
    assert(write(fd,"partial",7)==7);
    return false;
}

static void remote_paste(unsigned kind,const char *data,size_t len) {
    int fd[2];
    assert(!socketpair(AF_UNIX,SOCK_STREAM,0,fd));
    struct ScreenShare share={.channel=fd[1]};
    unsigned char header[16]={'A',0,0,0,0,0,0,0,'C',kind,len,len>>8,len>>16,len>>24};
    unsigned char keys[][8]={{'K',1,29},{'K',1,47},{'K',0,47},{'K',0,29}};
    if (kind==1) header[14]=1;
    assert(write(fd[0],header,sizeof header)==sizeof header);
    assert(write(fd[0],data,1)==1);
    screen_share_poll(&share,POLLIN,true);
    assert(share.clip_read==1 && screen_share_receiving_attachment()==(kind!=0));
    assert(screen_share_attachment_percent()==(kind ? 100/len : 0));
    if (kind) {
        char before[DRAFT];
        copy(before,sizeof before,draft);
        render(NULL);
        assert(chat_mode_enabled() && desktop_chat_paste_file());
        press(KEY_ENTER);
        struct DockWorkspace area=desktop_chat_workspace(WIDTH,HEIGHT-LINUX_STATUS_HEIGHT);
        tap(chat_compose_box(area.w,area.h,false));
        assert(!busy && !submitted && !requests && same(draft,before));
    }
    if (kind==1) {
        assert(!share.clip_need && share.clip_total==len);
        header[14]=len-1;
        header[15]=(len-1)>>8;
        assert(write(fd[0],header+8,8)==8);
    }
    assert(write(fd[0],data+1,len-1)==(ssize_t)len-1);
    assert(write(fd[0],keys,sizeof keys)==sizeof keys);
    screen_share_poll(&share,POLLIN,true);
    assert(!share.clip_read && share.connected && !submitted && !screen_share_receiving_attachment());
    screen_share_close(&share);
    close(fd[0]);
}
static void wait_thumbnail(void) {
    render(NULL);
    uint64_t end=hal.millis()+10000;
    while (desktop_chat_preview_pending() && hal.millis()<end) {
        struct pollfd fd={desktop_chat_preview_fd(),POLLIN,0};
        poll(&fd,1,10);
        chat_thumb_poll(hal.millis());
        render(NULL);
    }
    assert(!desktop_chat_preview_pending());
}
int main(int argc,char **argv) {
    assert(argc >= 2 && argc <= 5 && linux_font_load(argv[1]) >= 2);
    render(NULL);
    if (window_get(WIN_WIFI)->open) window_close(WIN_WIFI);
    on_frame('H',"");
    if (getenv("AOS_DISPLAY_STATS_SMOKE")) {
        on_frame('G',"zh-TW");
        linux_open_panel(WIN_DISPLAY);
        render(argc>2 ? argv[2] : NULL);
        struct ControlRect r=occlusion_hint_box(WIN_DISPLAY,T_gpu_devices);
        assert(r.w && r.h && window_focus()==WIN_DISPLAY);
        int x=r.x+r.w/2,y=r.y+r.h/2+LINUX_STATUS_HEIGHT;
        linux_pointer(x,y,false,true);
        linux_pointer(x,y,true,true);
        linux_pointer(x,y,false,true);
        render(argc>3 ? argv[3] : NULL);
        assert(!occlusion_hint_box(WIN_DISPLAY,T_gpu_devices).w);
        press(KEY_PAGEUP);
        render(NULL);
        assert(occlusion_hint_box(WIN_DISPLAY,T_gpu_devices).w);
        press(KEY_PAGEDOWN);
        render(NULL);
        assert(!occlusion_hint_box(WIN_DISPLAY,T_gpu_devices).w);
        press(KEY_ENTER);
        render(NULL);
        assert(occlusion_hint_box(WIN_DISPLAY,T_gpu_devices).w);
        assert(occlusion_hint_box(WIN_DISPLAY,T_screen_off).w);
        puts("顯示設定的 GPU 跳轉、鍵盤翻頁和返回通過。");
        return 0;
    }
    if (getenv("AOS_CHAT_WIRE_SMOKE")) { chat_wire_roundtrip(); return 0; }
    on_frame('B',"測試");
    on_frame('G',"zh-TW");
    const enum HomeMode modes[] = {HOME_DESKTOP,HOME_CONVERSATION,HOME_AGENT};
    const char *tokens[] = {"desktop","simple","advanced"};
    const char *titles[] = {"傳統桌面","對話模式","助理模式"};
    for (unsigned i=0; i<MODE_COUNT; ++i) {
        assert(desktop_menu_mode(i) == modes[i]);
        assert(same(tr(desktop_mode_label(modes[i])),titles[i]));
        on_frame('@',tokens[i]);
        assert(desktop_mode() == modes[i]);
    }
    if (getenv("AOS_ARCHIVED_CONVERSATION_SMOKE") || getenv("AOS_CONTEXT_COMPACTION_SMOKE")) render(NULL);
    if (getenv("AOS_CHAT_IDLE_SMOKE")) { chat_idle_test(); return 0; }
    if (getenv("AOS_CHAT_FRAME_SMOKE")) { chat_frame_test(argc>2 ? argv[2] : NULL); return 0; }
    if (getenv("AOS_CHAT_MENU_SMOKE")) {
        on_frame(CONVERSATION_EDIT_FRAME,"ready");
        on_frame('T',"");
        on_frame('I',"source\t原始對話");
        on_frame('I',"side\t另一則對話");
        on_frame('C',"source");
        render(NULL);
        struct DockWorkspace area=desktop_chat_workspace(WIDTH,HEIGHT-LINUX_STATUS_HEIGHT);
        struct ControlRect more=thread_options_box(agent_sidebar_width(area.w),THREAD_LIST_Y+THREAD_PITCH);
        tap(more);
        assert(linux_context_menu_active() && !window_get(WIN_THREAD_OPTIONS)->open);
        assert(thread_menu_count()==2 && thread_menu_caption(0)==T_chat_quick_rename && thread_menu_icon(1)==IC_DELETE);
        render(argc>=3 ? argv[2] : NULL);
        press(KEY_ENTER);
        assert(thread_options_editor() && same(thread_options_editor(),"另一則對話") && same(thread_options.id,"side"));
        press(KEY_ESCAPE);
        render(NULL);
        tap(more);
        assert(linux_context_menu_active());
        press(KEY_DOWN);
        press(KEY_ENTER);
        assert(same(deleting_id,"side") && same(active,"source") && !delete_selected);
        puts("對話列選單、重新命名、取消和刪除確認目標通過。");
        return 0;
    }
    if (getenv("AOS_CHAT_COMPOSITION_SMOKE")) {
        on_frame('C',"source");
        on_frame(CONVERSATION_EDIT_FRAME,"desktop-provider\tlocal");
        on_frame(CONVERSATION_EDIT_FRAME,"desktop-harness\tstandard");
        on_frame('m',"Qwen-35B-A3B");
        struct DockWorkspace area=desktop_chat_workspace(WIDTH,HEIGHT-LINUX_STATUS_HEIGHT);
        for (int mode=0;mode<2;mode++) {
            draft_focused=true;
            reset_ime(IME_SMART_ZHUYIN);
            strcpy(draft,mode ? "/generate --size 1248x832 畫一隻" : "請介紹");
            assert(chat_image_row()==(mode!=0));
            struct ControlRect field=chat_compose_field(area.w,area.h);
            press(KEY_S);press(KEY_U);press(KEY_3);
            render(mode && argc>2 ? argv[2] : NULL);
            assert(chat_composition_visible() && same(smart_zhuyin_preview,"你"));
            assert(chat_compose_field(area.w,area.h).y==field.y);
            press(KEY_DOWN);
            render(mode && argc>3 ? argv[3] : NULL);
            struct SmartPanel panel=smart_panel();
            assert(chat_composition.x==caret_last_x+COMPOSITION_GAP);
            assert(chat_composition.y+chat_composition.h/2==caret_last_y+CARET_HEIGHT/2);
            assert(panel.rows && panel.box.y+panel.box.h<=chat_composition.y);
            struct ControlRect boxes[]={chat_composition,panel.box};
            for (int i=0;i<2;++i) {
                int pixel=(boxes[i].y+LINUX_STATUS_HEIGHT)*WIDTH+boxes[i].x+boxes[i].w/2;
                assert((pixels[pixel]&0xffffff)==COMPOSITION_EDGE);
            }
            press(KEY_ENTER);
            press(KEY_ENTER);
            render(NULL);
            assert(!chat_composition_visible() && ends_with(draft,"你") && !submitted);
        }
        assert(occlusion_hint_box(WIN_NONE,T_provider_title).w);
        tap(control_quick_button(18,area.h-56));
        assert(window_focus()==WIN_PROVIDER);
        render(argc>4 ? argv[4] : NULL);
        assert(ends_with(draft,"你"));
        puts("對話與生圖浮動組字、選字、固定高度、草稿和供應商設定按鈕通過。");
        return 0;
    }
    if (getenv("AOS_HARNESS_TITLE_SMOKE")) {
        on_frame('C',"source");
        on_frame(CONVERSATION_EDIT_FRAME,"desktop-provider\tlocal");
        on_frame('m',"Qwen-35B-A3B");
        on_frame('u',"請介紹一下你自己");
        on_frame('a',"你好！我是你的本機助理。");
        assert(same(chat_window_title(),tr(T_provider_local_llm)));
        on_frame(CONVERSATION_EDIT_FRAME,"desktop-harness\tstandard");
        assert(same(chat_window_title(),"本地對話 · 標準模式"));
        render(argc>=3 ? argv[2] : NULL);
        on_frame(CONVERSATION_EDIT_FRAME,"desktop-harness\tfree-hand");
        assert(same(chat_window_title(),"本地對話 · 自由發揮"));
        render(argc>=4 ? argv[3] : NULL);
        for (unsigned i=0;i<UI_LANGUAGE_COUNT;i++) {
            desktop_set_language(i);
            assert(strstr(chat_window_title(),provider_harness_label(i,true)));
            assert(same(desktop_provider_name(),tr(T_provider_local_llm)));
        }
        on_frame(CONVERSATION_EDIT_FRAME,"desktop-provider\topenai");
        assert(same(chat_window_title(),"OpenAI"));
        puts("對話標題跟隨模式與語言，保留其他供應商名稱。");
        return 0;
    }
    if (getenv("AOS_PROVIDER_SWITCH_SMOKE")) {
        const char *ids[]={"local","codex","claudecode","antigravity","openai","claude","custom",""};
        const char *labels[]={tr(T_provider_local_llm),"OpenAI Codex","Claude Code","Google Antigravity",
                              "OpenAI","Claude",tr(T_provider_custom),tr(T_assistant_name)};
        on_frame('C',"source");
        on_frame(CONVERSATION_EDIT_FRAME,"desktop-provider-host");
        assert(linux_host_provider_settings);
        for (unsigned i=0;i<sizeof ids/sizeof *ids;i++) {
            char frame[64];
            if (i==1) copy(draft,sizeof draft,"/generate blue cup");
            copy(dialogue_target,sizeof dialogue_target,"previous-model");
            on_frame('m',i==0 ? "Qwen4-35B-A3B" : labels[i]);
            on_frame(CONVERSATION_EDIT_FRAME,"desktop-efforts\tlow\thigh");
            snprintf(frame,sizeof frame,"desktop-provider\t%s",ids[i]);
            on_frame(CONVERSATION_EDIT_FRAME,frame);
            assert(!*dialogue_target && same(chat_agent_caption(),labels[i]));
            if (i==1) {
                assert(same(draft,"blue cup") && *parked_image_prefix);
                draft[0]=0;
            }
            assert(chat_effort_count()==3 && chat_effort_caption(2)==T_chat_effort_high);
            bool app=i>=1 && i<=3;
            assert(desktop_official_agent()==app);
            render(NULL);
            if (getenv("AOS_AGENT_PTY_TEST") && app) {
                struct pollfd fds[TERMINAL_POLL_FDS];
                size_t nfds=terminal_waiters(fds);
                assert(nfds==1 && poll(fds,nfds,5000)>0);
                terminal_poll(fds,nfds,hal.millis());
                assert(agent_focused() && !desktop_conversation_search_allowed());
                press(KEY_A);
                desktop_clipboard_paste("測試");
                press(KEY_ENTER);
                for(int j=0;j<30;j++) {
                    nfds=terminal_waiters(fds);
                    assert(nfds==1);
                    if (poll(fds,nfds,30)>0) terminal_poll(fds,nfds,hal.millis());
                    if (!access("/tmp/agent-input-ok",F_OK)) break;
                }
                assert(!unlink("/tmp/agent-input-ok"));
                assert(!*draft && !submitted);
            }
            render(i+2<(unsigned)argc ? argv[i+2] : NULL);
            copy(dialogue_target,sizeof dialogue_target,"manual-model");
            on_frame(CONVERSATION_EDIT_FRAME,frame);
            assert(same(dialogue_target,"manual-model"));
        }
        on_frame('H',"");
        assert(!linux_host_provider_settings);
        puts("供應商切換、名稱、模型及思維強度同步通過。");
        return 0;
    }
    if (getenv("AOS_CHAT_MODELS_SMOKE")) {
        on_frame('C',"source");
        on_frame('m',"Qwen3-0.6B");
        on_frame(CONVERSATION_EDIT_FRAME,"desktop-efforts\tlow\tmedium");
        on_frame(CONVERSATION_EDIT_FRAME,"desktop-models\tQwen3-0.6B,low,medium\tQwen4-35B-A3B,low,high");
        on_frame(CONVERSATION_EDIT_FRAME,"desktop-images\tz-image-turbo\tz-image-turbo\tqwen-image-edit-2511-uncensored,edit\ternie-image-turbo-unfiltered-q8");
        chat_effort_choose(2);
        copy(draft,sizeof draft,"桌面測試");
        render(NULL);
        struct DockWorkspace area=desktop_chat_workspace(WIDTH,HEIGHT-LINUX_STATUS_HEIGHT);
        int x=agent_sidebar_width(area.w)+26,end=area.w-24;
        tap(chat_model_box(x,end,area.w,chat_toolbar(end)));
        assert(linux_context_menu_active());
        press(KEY_DOWN);
        press(KEY_ENTER);
        assert(same(dialogue_target,"Qwen4-35B-A3B") && effort_selection==0);
        assert(chat_effort_count()==3 && chat_effort_caption(2)==T_chat_effort_high);
        chat_effort_choose(2);
        on_frame('H',"");
        on_frame(CONVERSATION_EDIT_FRAME,"desktop-efforts\tlow\tmedium");
        on_frame(CONVERSATION_EDIT_FRAME,"desktop-models\tQwen4-35B-A3B,low,high");
        assert(same(dialogue_target,"Qwen4-35B-A3B") && chat_effort_caption(effort_selection)==T_chat_effort_high);
        on_frame(CONVERSATION_EDIT_FRAME,"desktop-images\tz-image-turbo\tz-image-turbo\tqwen-image-edit-2511-uncensored,edit\ternie-image-turbo-unfiltered-q8");
        copy(draft,sizeof draft,"/image --seed=1 天空");
        tap(chat_model_box(x,end,area.w,chat_toolbar(end)));
        press(KEY_DOWN);
        press(KEY_DOWN);
        press(KEY_ENTER);
        assert(same(draft,"/image --seed=1 --model ernie-image-turbo-unfiltered-q8 天空"));
        copy(draft,sizeof draft,"/edit-image \"/tmp/a b.jpg\" --strength 45% --seed=1 --model=z-image-turbo --preserve both 天空");
        render(NULL);
        tap(chat_model_box(x,end,area.w,chat_toolbar(end)));
        press(KEY_DOWN);
        render(argc>=3 ? argv[2] : NULL);
        press(KEY_ENTER);
        assert(same(draft,"/edit-image \"/tmp/a b.jpg\" --seed=1 --model qwen-image-edit-2511-uncensored --preserve both 天空"));
        assert(!chat_toolbar(end).box[CHAT_STRENGTH].w && chat_keep_flags()==3);
        tap(chat_model_box(x,end,area.w,chat_toolbar(end)));
        press(KEY_UP);
        press(KEY_UP);
        press(KEY_ENTER);
        assert(same(draft,"/edit-image \"/tmp/a b.jpg\" --seed=1 --preserve both 天空"));
        assert(same(chat_picture_model(),"z-image-turbo"));
        on_frame(CONVERSATION_EDIT_FRAME,"desktop-images\tz-image-turbo\tz-image-turbo\tqwen-image-edit-2511-uncensored,edit-auto");
        assert(chat_instruction_edit() && !chat_toolbar(end).box[CHAT_STRENGTH].w);
        copy(draft,sizeof draft,"/generate 把上一張改成深藍色");
        chat_select_size(3);
        assert(same(draft,"/generate --size 768x432 把上一張改成深藍色"));
        assert(!chat_instruction_edit());
        copy(draft,sizeof draft,"桌面測試");
        action('Q',draft);
        assert(same(selection,"desktop-select\tQwen4-35B-A3B\thigh\t桌面測試") && requests==1);
        on_frame(CONVERSATION_EDIT_FRAME,"desktop-models\tQwen3-0.6B,low,medium");
        assert(!*dialogue_target && effort_selection==0 && chat_effort_caption(2)==T_chat_effort_medium);
        puts("桌面已安裝模型選單、思維強度、改圖參數和送出內容通過。");
        return 0;
    }
    if (getenv("AOS_CHAT_RECOVERY_SMOKE")) {
        on_frame('C',"source");
        on_frame('m',"測試模型");
        on_frame('S',"out_of_memory");
        assert(status_id==T_out_of_memory);
        struct DockWorkspace a=desktop_chat_workspace(WIDTH,HEIGHT-LINUX_STATUS_HEIGHT);
        int left=agent_sidebar_width(a.w)+26, right=a.w-24;
        for (int i=0;i<SIZE_GROUP;++i) {
            snprintf(draft,sizeof draft,"/edit-image \"/tmp/原 圖.png\" --size %s --seed 12 水彩",image_sizes[i+SIZE_GROUP].size);
            on_frame('S',"out_of_memory");
            assert(status_id==T_chat_image_memory && chat_standard_size()==i);
            render(argc>2 && i==5 ? argv[2] : NULL);
            int y=chat_status_y(a.w,a.h);
            struct ControlRect box=chat_recovery_box(left,right,y);
            assert(box.w && box.x+box.w==right && !chat_recovery_box(left,left+100,y).w);
            tap(box);
            assert(status_id==T_ready && chat_size_index(NULL,NULL)==i && chat_standard_size()<0);
            assert(same(chat_image_source(),"原 圖.png") && strstr(draft,"--seed 12 水彩") && !submitted);
        }
        on_frame('S',"out_of_memory");
        assert(!chat_recovery_box(left,right,0).w);
        on_frame('S',"chat_source_access");
        render(argc>3 ? argv[3] : NULL);
        tap(chat_recovery_box(left,right,chat_status_y(a.w,a.h)));
        assert(window_focus()==WIN_FILE_PICKER && !submitted);
        press(KEY_ESCAPE);
        assert(status_id==T_chat_source_access && same(chat_image_source(),"原 圖.png"));
        chat_image_chosen("/tmp/新圖.png",active);
        assert(status_id==T_ready && same(chat_image_source(),"新圖.png"));
        on_frame('S',"chat_source_invalid");
        chat_select_size(3);
        assert(status_id==T_chat_source_invalid);
        chat_remove_source();
        assert(status_id==T_ready && !chat_image_source());
        on_frame('S',"offline");
        chat_image_chosen("/tmp/保留.png",active);
        assert(status_id==T_offline && !submitted);
        on_frame('S',"chat_source_invalid");
        chat_choose_mode(0);
        assert(status_id==T_ready && !chat_image_prompt(draft));
        puts("生圖故障提示、七種比例、原圖更換與草稿保留通過。");
        return 0;
    }
    if (getenv("AOS_CHAT_OPTIONS_SMOKE")) {
        char dir[]="/tmp/options-XXXXXX";
        assert(mkdtemp(dir) && !setenv("AGENTICOS_CONVERSATION_DRAFT_DIR",dir,1));
        on_frame('C',"source");
        on_frame('m',"Qwen4-35B-A3B");
        on_frame(CONVERSATION_EDIT_FRAME,"desktop-images\tz-image-turbo\tz-image-turbo\tedit-only,edit");
        chat_choose_mode(1);
        chat_select_size(12);
        picture_rows[1]=0;
        chat_choose_picture(1);
        assert(chat_attach_image("/tmp/first.png",active));
        chat_toggle_keep(0);
        chat_toggle_keep(1);
        assert(chat_image_strength(NULL)==32);
        chat_cycle_strength();
        assert(chat_keep_flags()==3 && chat_image_strength(NULL)==45);
        strcat(draft,"--face-box 100,100,600,600 test");
        assert(chat_attach_image("/tmp/second.png",active));
        assert(!strstr(draft,"--face-box") && chat_keep_flags()==3);
        memset(&image_options,0,sizeof image_options);
        pending_keep=0;
        on_frame('C',"other");
        assert(!*draft && pending_keep==3);
        chat_choose_mode(1);
        assert(strstr(draft,"--model z-image-turbo") && chat_size_index(NULL,NULL)==12);
        assert(chat_attach_image("/tmp/new.png",active));
        assert(chat_keep_flags()==3 && chat_image_strength(NULL)==45 && !strstr(draft,"first.png") && !*chat_visible_prompt());
        chat_toggle_keep(0);
        chat_toggle_keep(1);
        pending_keep=3;
        chat_load_options();
        assert(!pending_keep);
        on_frame(CONVERSATION_EDIT_FRAME,"desktop-images\tz-image-turbo\tz-image-turbo\tedit-only,edit-auto");
        chat_remove_source();
        assert(strstr(draft,"--model z-image-turbo"));
        assert(chat_attach_image("/tmp/auto.png",active));
        assert(chat_instruction_edit() && !strstr(draft,"--strength") && !strstr(draft,"--model"));
        chat_choose_picture(1);
        assert(!chat_instruction_edit());
        chat_cycle_strength();
        assert(strstr(draft,"--strength"));
        chat_remove_source();
        assert(chat_attach_image("/tmp/reuse.png",active));
        assert(!chat_instruction_edit() && strstr(draft,"--model z-image-turbo"));
        chat_choose_picture(0);
        assert(chat_instruction_edit() && !strstr(draft,"--strength"));
        assert(conversation_image_options_save("v1 3 80 512x512 z-image-turbo"));
        chat_load_options();
        assert(!chat_saved_model(true) && chat_saved_model(false) && pending_keep==3);
        chat_branch.revision=1;
        chat_branch.images[1].parts=CHAT_IMAGE_PARTS;
        history[0].role='u';
        history[1].role='a';
        copy(history[0].text,sizeof history[0].text,"/edit-image @1 改成紅色");
        copy(history[1].text,sizeof history[1].text,"model · edit-check=color_unconfirmed · face-mask=1 · PNG");
        assert(same(chat_image_response(1),tr(T_chat_color_unconfirmed)));
        copy(history[1].text,sizeof history[1].text,"model · edit-check=localized · PNG");
        assert(same(chat_image_response(1),tr(T_chat_edited)));
        puts("生圖、改圖模型偏好分開儲存、自動指令編輯及舊設定相容通過");
        return 0;
    }
    if (getenv("AOS_CHAT_COMPOSER_SMOKE")) {
        on_frame('C',"source");
        on_frame('m',"Qwen4-35B-A3B");
        on_frame(CONVERSATION_EDIT_FRAME,"desktop-efforts\tlow\thigh");
        struct DockWorkspace a=desktop_chat_workspace(WIDTH,HEIGHT-LINUX_STATUS_HEIGHT);
        render(argc>=3 ? argv[2] : NULL);
        tap(chat_mode_box(a.w,a.h));
        press(KEY_DOWN);press(KEY_ENTER);
        chat_select_size(12);
        assert(!*chat_visible_prompt());
        press(KEY_BACKSPACE);
        assert(same(draft,"/generate --size 832x1248 "));
        linux_pointer(1,1,false,true);
        render(argc>=4 ? argv[3] : NULL);
        desktop_clipboard_paste("白色的杯子");
        assert(same(chat_visible_prompt(),"白色的杯子"));
        chat_image_chosen("/tmp/工作影像.png",active);
        assert(same(chat_image_source(),"工作影像.png"));
        assert(same(chat_visible_prompt(),"白色的杯子"));
        render(argc>=5 ? argv[4] : NULL);
        tap(chat_has_thumb() ? chat_thumb_remove(chat_thumb_box(chat_compose_field(a.w,a.h),a.h)) :
            chat_source_remove_box(chat_choice_box(a.w,a.h)));
        assert(!chat_image_source() && same(draft,"/image --size 832x1248 白色的杯子"));
        assert(!submitted);
        on_frame(CONVERSATION_EDIT_FRAME,"desktop-images\tz-image-turbo\tz-image-turbo\tedit-only,edit");
        copy(draft,sizeof draft,"/edit-image \"/tmp/test.png\" --model z-image-turbo --size 832x1248 --seed 55 --preserve both 換背景");
        on_frame(ANSWER_CONTROL,"test-run");
        on_frame(REPLY_INSTRUCTION,"ready\ttest-run\t1");
        assert(!*draft && preserve_reply_draft);
        on_frame('K',"");
        assert(same(draft,"/generate --model z-image-turbo --size 832x1248 "));
        copy(draft,sizeof draft,"/edit-image @1 --model edit-only --size auto 改色");
        on_frame('K',"");
        assert(same(draft,"/generate "));
        copy(draft,sizeof draft,"/generate --size 832x1248 測試");
        on_frame(REPLY_INSTRUCTION,"ready\ttest-run\t1");
        copy(draft,sizeof draft,"新的指示");
        on_frame('K',"");
        assert(same(draft,"新的指示"));
        puts("兩行輸入區、尺寸與模式、隱藏指令、原圖移除和描述保留通過。");
        return 0;
    }
    if (getenv("AOS_CHAT_FILES_SMOKE")) {
        char dir[]="/tmp/aos-attach.XXXXXX";
        assert(mkdtemp(dir) && !setenv("AGENTICOS_CONVERSATION_DRAFT_DIR",dir,1));
        on_frame('C',"first");
        on_frame('m',"測試模型");
        copy(draft,sizeof draft,"請幫我整理會議重點");
        render(NULL);
        struct DockWorkspace area=desktop_chat_workspace(WIDTH,HEIGHT-LINUX_STATUS_HEIGHT);
        tap(chat_attach_box(area.w,area.h));
        assert(window_focus()==WIN_FILE_PICKER);
        wait_image_picker();
        press(KEY_END);
        press(KEY_ENTER);
        wait_image_picker();
        assert(same(chat_file,"/tmp/高.txt") && same(draft,"請幫我整理會議重點"));
        assert(!submitted && !requests);
        chat_choose_mode(1);
        assert(status_id==T_chat_file_mode && !chat_image_prompt(draft));
        tap(chat_file_remove_box(chat_compose_field(area.w,area.h)));
        assert(!*chat_file && same(draft,"請幫我整理會議重點"));
        clipboard_begin_files();
        copy(clipboard_files.path,sizeof clipboard_files.path,"/tmp/工作記錄 12月.txt");
        on_key(KEY_LEFT_CTRL,true);press(KEY_PASTE);on_key(KEY_LEFT_CTRL,false);
        assert(same(chat_file,clipboard_files.path));
        render(argc>=3 ? argv[2] : NULL);
        on_frame('C',"second");
        assert(!*chat_file && !*draft);
        chat_file_chosen("/tmp/高.txt","first");
        assert(!*chat_file);
        on_frame('C',"first");
        assert(same(chat_file,clipboard_files.path) && same(draft,"請幫我整理會議重點"));
        assert(!chat_attach_file("/tmp",active) && !chat_attach_file("/tmp/missing",active));
        assert(!chat_attach_file("/tmp/empty",active) && !chat_attach_file("/tmp/huge",active));
        assert(same(chat_file,clipboard_files.path));
        memset(draft,'a',sizeof draft-1);
        draft[sizeof draft-1]=0;
        action('Q',draft);
        assert(!busy && !submitted && status_id==T_chat_file_limit);
        copy(draft,sizeof draft,"摘要");
        on_frame(CONVERSATION_EDIT_FRAME,"desktop-efforts\tlow\thigh");
        chat_effort_choose(2);
        action('Q',draft);
        assert(requests==1 && same(selection,"desktop-ask\thigh\t摘要\n\n[附件] /tmp/工作記錄 12月.txt"));
        copy(answer_id,sizeof answer_id,"attach-run");
        on_frame(REPLY_INSTRUCTION,"ready\tattach-run\t1");
        assert(!*chat_file && !*draft);
        on_frame('K',"");
        assert(!*chat_file && !*draft && !access(clipboard_files.path,F_OK));
        busy=false;
        on_frame(ANSWER_CONTROL,"");
        copy(clipboard_files.path,sizeof clipboard_files.path,"/tmp/我的 \"照片\".PnG");
        assert(desktop_chat_paste_file() && same(chat_file,clipboard_files.path) && !chat_image_prompt(draft));
        chat_choose_mode(1);
        assert(!*chat_file && same(draft,"圖生圖： \"/tmp/我的 \"\"照片\"\".PnG\" "));
        puts("對談選檔、移除、貼上、跨對話草稿隔離、附件送出及切換改圖通過。");
        return 0;
    }
    if (getenv("AOS_CHAT_THUMBNAIL_SMOKE")) {
        char dir[]="/tmp/aos-thumb.XXXXXX";
        assert(mkdtemp(dir) && !setenv("AGENTICOS_CONVERSATION_DRAFT_DIR",dir,1));
        on_frame('C',"thumbnail");
        render(NULL);
        struct DockWorkspace a=desktop_chat_workspace(WIDTH,HEIGHT-LINUX_STATUS_HEIGHT);
        const char png[]=
            "iVBORw0KGgoAAAANSUhEUgAAAHgAAAC0CAIAAADQLH9KAAABSElEQVR42u3QMQ0AIAwAsKngQwqW0DMF3KhAEjcyIKFJFTRK"
            "X1+pI68I0aJFixYtWrRo0aJFixYtWrRo0aJFixYtWrRo0aJFixYtWrRo0aJFixYtWrRo0aJFixYtWrRo0aJFixYtWrRo0aJF"
            "ixYtWrRo0aJFixYtWrRo0aJFixYtWrRo0aJFixYtWrRo0aJFixYtWrRo0aJFixYtWrRo0aJFixYtWrRo0aJFixYtWrRo0aJF"
            "ixYtWrRo0aJFixYtWrRo0aIfid6zfUW0aNGiRYsWLVq0aNGiRYsWLVq0aNGiRYsWLVq0aNGiRYsWLVq0aNGiRYsWLVq0aNGi"
            "RYsWLVq0aNGiRYsWLVq0aNGiRYsWLVq0aNGiRYsWLVq0aNGiRYsWLVq0aNGiRYsWLVq0aNGiRYsWLVq0aNGiRYsWLVq0aNGi"
            "RYsWnQf6hpo0G8nsPgAAAABJRU5ErkJggg==";
        remote_paste(1,png,sizeof png-1);
        char original[DRAFT];
        copy(original,sizeof original,chat_file);
        assert(*original && conversation_image_open("other",original)<0);
        wait_thumbnail();
        assert(chat_has_thumb() && chat_thumb.w==84 && chat_thumb.h==126);
        assert(*(uint32_t *)chat_thumb.bytes==0x166ec6);
        draft_focused=true;
        for (int mode=0;mode<2;mode++) {
            if (mode) {
                chat_choose_mode(1);
                assert(chat_image_row() && chat_image_path() && same(chat_image_path(),original));
                wait_thumbnail();
            }
            desktop_clipboard_paste(mode ? "夕陽" : "描述照片");
            render(argc>2+mode ? argv[2+mode] : NULL);
            struct ControlRect field=chat_compose_field(a.w,a.h);
            struct ControlRect pic=chat_thumb_box(field,a.h),input=chat_text_box(a.w,a.h);
            struct ControlRect close_box=chat_thumb_remove(pic);
            assert(pic.x==input.x && pic.y+pic.h+10<=input.y);
            assert(abs((pic.w-2)*3-(pic.h-2)*2)<=2);
            assert(!mode || close_box.x+close_box.w<chat_choice_box(a.w,a.h).x);
            assert(chat_thumb.w && !desktop_chat_preview_pending());
            if (mode) tap(close_box);
        }
        render(NULL);
        assert(!chat_has_thumb() && !chat_image_source() && same(chat_visible_prompt(),"描述照片夕陽"));
        assert(!access(original,R_OK) && !submitted);
        chat_choose_mode(0);
        assert(chat_attach_file(original,active));
        render(NULL);
        assert(desktop_chat_preview_pending());
        const char invalid[]="無效.png\0xyz";
        remote_paste(2,invalid,sizeof invalid-1);
        wait_thumbnail();
        assert(chat_thumb.failed && !chat_has_thumb() && ends_with(chat_file,"無效.png"));
        tap(chat_file_remove_box(chat_compose_field(a.w,a.h)));
        assert(!*chat_file);
        remote_paste(1,png,sizeof png-1);
        wait_thumbnail();
        assert(chat_has_thumb() && chat_thumb.w==84);
        tap(chat_thumb_remove(chat_thumb_box(chat_compose_field(a.w,a.h),a.h)));
        render(NULL);
        assert(!*chat_file && !chat_has_thumb() && !chat_thumb.bytes && !submitted);
        conversation_images_remove(active);
        puts("私人草稿貼圖、對話與生圖縮圖、原圖保留、換圖、錯誤回退和移除通過。");
        return 0;
    }
    if (getenv("AOS_CHAT_PASTE_SMOKE")) {
        char dir[]="/tmp/aos-paste.XXXXXX";
        assert(mkdtemp(dir) && !setenv("AGENTICOS_CONVERSATION_DRAFT_DIR",dir,1));
        on_frame('C',"paste");
        render(NULL);
        for (unsigned lost=0;lost<2;++lost) {
            int fd[2];
            assert(!socketpair(AF_UNIX,SOCK_STREAM,0,fd));
            struct ScreenShare share={.channel=fd[1]};
            unsigned char first[17]={'A',0,0,0,0,0,0,0,'C',1,2,0,0,0,1,0,'x'};
            assert(write(fd[0],first,sizeof first)==sizeof first);
            screen_share_poll(&share,POLLIN,true);
            assert(screen_share_receiving_attachment());
            assert(screen_share_attachment_percent()==50);
            render(!lost && argc>2 ? argv[2] : NULL);
            /* 第二條連線未完成便離開時，第一條的進度和送出保護都要保留。 */
            int other[2];
            assert(!socketpair(AF_UNIX,SOCK_STREAM,0,other));
            struct ScreenShare second={.channel=other[1]};
            first[10]=6;
            first[9]=2;
            assert(write(other[0],first,sizeof first)==sizeof first);
            screen_share_poll(&second,POLLIN,true);
            assert(screen_share_attachment_percent()==25);
            screen_share_close(&second);
            close(other[0]);
            assert(screen_share_receiving_attachment() && screen_share_attachment_percent()==50);
            if (lost) share.clip_deadline=1;
            screen_share_poll(&share,lost ? 0 : POLLHUP,true);
            assert(!screen_share_receiving_attachment() && share.channel<0 && !share.clip_data);
            assert(screen_share_attachment_percent()==0);
            close(fd[0]);
        }
        remote_paste(0,"中文測試",strlen("中文測試"));
        assert(same(draft,"中文測試"));
        render(NULL);
        struct DockWorkspace area=desktop_chat_workspace(WIDTH,HEIGHT-LINUX_STATUS_HEIGHT);
        struct ControlRect box=chat_text_box(area.w,area.h);
        int sx=area.x+box.x+9+advance(0x4e2d);
        int span=advance(0x6587)+advance(0x6e2c);
        chat_drag_test(sx,area.y+box.y+10,span,0);
        assert(desktop_chat_selection() && same(desktop_chat_selection(),"文測"));
        on_key(KEY_LEFT_CTRL,true); press(KEY_COPY); on_key(KEY_LEFT_CTRL,false);
        char selected[CLIPBOARD_CAPACITY];
        assert(clipboard_paste(selected) && same(selected,"文測"));
        chat_drag_test(sx+span,area.y+box.y+10,-span,0);
        desktop_clipboard_paste("間");
        assert(same(draft,"中間試"));
        copy(draft,sizeof draft,"中文測試");
        draft_tail=0;
        const char attachment[]="測試.txt\0a\0b";
        remote_paste(2,attachment,sizeof attachment-1);
        assert(ends_with(chat_file,"-測試.txt") && !strncmp(chat_file,dir,strlen(dir)));
        char bytes[4]={0};
        FILE *file=fopen(chat_file,"rb");
        assert(file && fread(bytes,1,sizeof bytes,file)==3 && !memcmp(bytes,"a\0b",3));
        fclose(file);
        chat_file[0]=0;
        copy(draft,sizeof draft,"/image --size 768x432 --seed=12 山景");
        render(NULL);
        clipboard_begin_files();
        copy(clipboard_files.path,sizeof clipboard_files.path,"/tmp/a \"b\".WeBP");
        clipboard_files.cut=true;
        on_key(KEY_LEFT_CTRL,true);
        press(KEY_PASTE);
        on_key(KEY_LEFT_CTRL,false);
        assert(same(draft,"圖生圖： \"/tmp/a \"\"b\"\".WeBP\" --size 768x432 --seed=12 山景"));
        assert(clipboard_files.cut && !submitted);
        clipboard_begin_files();
        copy(clipboard_files.path,sizeof clipboard_files.path,"/");
        clipboard_files.group.names=calloc(2,sizeof(char *));
        clipboard_files.group.names[0]=strdup("照片.JPEG");
        clipboard_files.group.names[1]=strdup("其他.jpg");
        clipboard_files.group.count=2;
        assert(desktop_chat_paste_file() && status_id==T_chat_paste_image_error && strstr(draft,"WeBP"));
        free(clipboard_files.group.names[1]);
        clipboard_files.group.count=1;
        assert(desktop_chat_paste_file() && same(draft,"圖生圖： \"/照片.JPEG\" --size 768x432 --seed=12 山景"));
        clipboard_begin_files();
        copy(clipboard_files.path,sizeof clipboard_files.path,"/tmp/a.txt");
        assert(desktop_chat_paste_file() && strstr(draft,"照片.JPEG"));
        const char png[]=
          "iVBORw0KGgoAAAANSUhEUgAAAEgAAAA4CAIAAADRrSnRAAAAXElEQVR4nO3PAQkAIBDAwC9iLrPbxhgyOViA"
          "3Zy1v2yeH4CBgSUDqwVWC6wWWC2wWmC1wGqB1QKrBVYLrBZYLbBaYLXAaoHVAqsFVgusFlgtsFpgtcBqgdUC"
          "q3UBi+N97ePdIbQAAAAASUVORK5CYII=";
        char unchanged[DRAFT],partial[512]={0};
        copy(unchanged,sizeof unchanged,draft);
        assert(!conversation_image_save(active,interrupted_image_write,partial,sizeof partial));
        assert(*partial && access(partial,F_OK)<0 && errno==ENOENT);
        remote_paste(1,png,sizeof png-5);
        assert(!clipboard_png_size() && same(draft,unchanged) && status_id==T_chat_paste_image_error);
        remote_paste(1,png,sizeof png-1);
        assert(strstr(draft,".png") && !submitted);
        char paths[2][512];
        for (int i=0;i<2;++i) {
            on_key(KEY_LEFT_CTRL,true);
            press(KEY_PASTE);
            on_key(KEY_LEFT_CTRL,false);
            assert(sscanf(draft,"圖生圖： \"%511[^\"]",paths[i])==1);
            assert(strstr(paths[i],dir)==paths[i] && strstr(draft,"--size 768x432 --seed=12 山景"));
            struct stat st;
            assert(!stat(paths[i],&st) && (st.st_mode&0777)==0600);
            FILE *fp=fopen(paths[i],"rb");
            unsigned char buf[512];
            size_t len;
            uint8_t *decoded=clipboard_read_png(&len);
            assert(fp && decoded && fread(buf,1,sizeof buf,fp)==len && !memcmp(buf,decoded,len));
            fclose(fp);
            free(decoded);
        }
        assert(!same(paths[0],paths[1]) && !submitted);
        assert(clipboard_copy("夕陽"));
        on_key(KEY_LEFT_CTRL,true);
        press(KEY_PASTE);
        on_key(KEY_LEFT_CTRL,false);
        assert(ends_with(draft,"山景夕陽"));
        on_frame(CONVERSATION_EDIT_FRAME,"draft-deleted\tother");
        assert(!access(paths[0],F_OK));
        on_frame(CONVERSATION_EDIT_FRAME,"draft-deleted\tpaste");
        assert(!*draft && access(paths[0],F_OK) && access(paths[1],F_OK));
        assert(!rmdir(dir));
        puts("圖片檔案與 PNG 貼上、選項保留、文字貼上及刪除對話清理通過。");
        return 0;
    }
    if (getenv("AOS_CHAT_MODE_SMOKE")) {
        on_frame('C',"source");
        struct DockWorkspace area=desktop_chat_workspace(WIDTH,HEIGHT-LINUX_STATUS_HEIGHT);
        for (int w=520;w<=1280;++w) {
            struct ControlRect mode=chat_mode_box(w,area.h),plus=chat_attach_box(w,area.h);
            if (mode.w) assert(plus.w && mode.x+mode.w<plus.x);
            if (plus.w) {
                struct ControlRect opt=chat_choice_box(w,area.h),send=chat_compose_box(w,area.h,false);
                assert(plus.x+plus.w<send.x);
                if (opt.w) assert(plus.x+plus.w<opt.x && opt.x+opt.w<send.x);
            }
        }
        struct ControlRect mode=chat_mode_box(area.w,area.h);
        render(NULL);
        tap(mode);
        assert(linux_context_menu_active());
        press(KEY_DOWN);
        render(argc>=3 ? argv[2] : NULL);
        press(KEY_ENTER);
        assert(chat_image_prompt(draft) && !submitted);
        action('Q',draft);
        assert(!busy && !submitted && status_id==T_chat_image_missing);
        copy(draft,sizeof draft,"/edit-image \"/tmp/a b.png\" --strength 45% --size auto --seed=42 藍天");
        tap(mode);
        press(KEY_UP);
        press(KEY_ENTER);
        assert(same(draft,"藍天"));
        copy(draft,sizeof draft,"夕陽");
        tap(mode);
        press(KEY_DOWN);
        press(KEY_ENTER);
        assert(same(draft,"/edit-image \"/tmp/a b.png\" --strength 45% --size auto --seed=42 夕陽"));
        chat_choose_mode(0);
        on_frame('C',"other");
        copy(draft,sizeof draft,"山丘");
        chat_choose_mode(1);
        assert(same(draft,"/generate 山丘"));
        tap(mode);
        press(KEY_ESCAPE);
        assert(same(draft,"/generate 山丘") && !submitted);
        puts("對談、生圖、改圖模式、取消與跨對話隔離通過。");
        return 0;
    }
    if (getenv("AOS_CHAT_CHOICE_SMOKE")) {
        on_frame('C',"source");
        copy(draft,sizeof draft,"/image sky");
        render(NULL);
        struct DockWorkspace area=desktop_chat_workspace(WIDTH,HEIGHT-LINUX_STATUS_HEIGHT);
        struct ControlRect face=chat_keep_box(area.w,area.h,0),pose=chat_keep_box(area.w,area.h,1);
        struct ControlRect plus=chat_attach_box(area.w,area.h),send=chat_compose_box(area.w,area.h,false);
        struct ControlRect input=chat_text_box(area.w,area.h);
        assert(input.y+input.h<face.y && face.y==send.y && pose.y==send.y);
        assert(plus.x+plus.w<face.x && face.x+face.w<pose.x && pose.x+pose.w<send.x);
        for (int w=400;w<area.w;w+=10) {
            struct ControlRect add=chat_attach_box(w,area.h);
            if (!add.w) continue;
            struct ControlRect first=chat_keep_box(w,area.h,0),last=chat_keep_box(w,area.h,1);
            struct ControlRect text=chat_text_box(w,area.h);
            assert(first.x>=text.x && first.x+first.w<last.x && last.x+last.w<=text.x+text.w);
            assert(text.y+text.h<first.y && text.h==input.h);
            assert(last.y+last.h<=add.y || (first.x>add.x+add.w && last.x+last.w<chat_compose_box(w,area.h,false).x));
        }
        tap(face); tap(pose);
        assert(pending_keep==3 && same(draft,"/image sky"));
        chat_image_chosen("/tmp/照片.png",active);
        assert(chat_keep_flags()==3 && same(chat_visible_prompt(),"sky"));
        copy(draft,sizeof draft,"/image sky");
        for (int i=1;i<=IMAGE_AUTO_INDEX;++i) {
            next_size(chat_choice_box(area.w,area.h));
            assert(chat_size_index(NULL,NULL)==i%IMAGE_AUTO_INDEX);
        }
        copy(draft,sizeof draft,"/edit-image \"/tmp/a b.png\" --model=test --seed=42 --size auto --strength 45% 天空");
        render(NULL);
        tap(face);
        assert(chat_keep_flags()==1);
        tap(pose);
        assert(chat_keep_flags()==3);
        render(argc>=4 ? argv[3] : NULL);
        tap(chat_choice_box(area.w,area.h));
        for (int i=0;i<4;++i) press(KEY_UP);
        render(argc>=3 ? argv[2] : NULL);
        press(KEY_ENTER);
        assert(same(draft,"/edit-image \"/tmp/a b.png\" --model=test --seed=42 --size 1280x720 --strength 45% --preserve both 天空"));
        copy(draft,sizeof draft,"/edit-image @1 --face-box=1,1,99,99 --preserve=both --seed @2 sky");
        tap(face);
        assert(same(draft,"/edit-image @1 --preserve pose --seed @2 sky"));
        tap(pose);
        assert(same(draft,"/edit-image @1 --seed @2 sky"));
        tap(chat_choice_box(area.w,area.h));
        on_frame('C',"next");
        assert(!linux_context_menu_active());
        puts("圖片尺寸分組、保留人臉及姿勢、切換對話通過。");
        return 0;
    }
    if (getenv("AOS_CHAT_EFFORT_SMOKE")) {
        on_frame('C',"source");
        on_frame('m',"測試模型");
        assert(same(linux_usage_model(),"測試模型"));
        copy(draft,sizeof draft,"/edit-image @1 --model sample --preserve both --face-box 1,1,99,99 --size 576x432 --strength 45% sky");
        assert(same(chat_image_ratio(),"4:3") && chat_image_strength(NULL)==45);
        chat_select_size(2);
        assert(same(draft,"/edit-image @1 --model sample --preserve both --face-box 1,1,99,99 --size 624x416 --strength 45% sky"));
        on_frame(CONVERSATION_EDIT_FRAME,"desktop-efforts\tlow\thigh");
        assert(chat_effort_count()==3 && chat_effort_caption(2)==T_chat_effort_high);
        on_frame('u',"原始需求");
        on_frame('a',"## 第一則\n");
        on_frame(0x1e,"**分段回覆**");
        copy(draft,sizeof draft,"保留草稿");
        render(NULL);
        char copied[CLIPBOARD_CAPACITY];
        tap(chat_branch.copy_region[0]);
        assert(clipboard_paste(copied) && same(copied,"原始需求"));
        tap(chat_branch.copy_region[1]);
        assert(clipboard_paste(copied) && same(copied,"## 第一則\n**分段回覆**"));
        assert(same(draft,"保留草稿") && !requests);
        struct DockWorkspace workspace=desktop_chat_workspace(WIDTH,HEIGHT-LINUX_STATUS_HEIGHT);
        tap(chat_choice_box(workspace.w,workspace.h));
        assert(linux_context_menu_active());
        press(KEY_DOWN);
        press(KEY_DOWN);
        render(argc>=3 ? argv[2] : NULL);
        press(KEY_ENTER);
        assert(chat_effort_selected(2) && !linux_context_menu_active());
        action('Q',draft);
        assert(same(selection,"desktop-ask\thigh\t保留草稿") && requests==1);
        on_frame(CONVERSATION_EDIT_FRAME,"desktop-efforts\ton");
        assert(chat_effort_selected(0) && chat_effort_count()==2);
        puts("桌面思維強度選單、模型切換、逐則複製與草稿保留通過。");
        return 0;
    }
    if (getenv("AOS_CHAT_IMAGE_PICKER_SMOKE")) {
        image_picker_smoke();
        return 0;
    }
    if (getenv("AOS_PENDING_REPLY_SEARCH_SMOKE")) {
        pending_reply_search_smoke();
        return 0;
    }
    if (getenv("AOS_ARCHIVED_CONVERSATION_SMOKE")) {
        archived_conversation_smoke();
        return 0;
    }
    if (getenv("AOS_CONVERSATION_READ_SMOKE")) {
        conversation_read_smoke(argc >= 3 ? argv[2] : NULL);
        return 0;
    }
    if (getenv("AOS_HISTORY_PAGING_SMOKE")) {
        history_paging_smoke();
        return 0;
    }
    if (getenv("AOS_CONTEXT_COMPACTION_SMOKE")) {
        context_compaction_smoke(argc >= 3 ? argv[2] : NULL);
        return 0;
    }
    if (getenv("AOS_MESSAGE_FORK_SMOKE")) {
        historical_branch_smoke(argc >= 3 ? argv[2] : NULL);
        return 0;
    }
    on_frame('C',"source");
    on_frame('u',"原先的需求");
    on_frame('a',"可保留這一段，接著探索另一個做法。");
    on_frame('u',"稍後新增的要求");
    on_frame(CONVERSATION_EDIT_FRAME,"branch-page\tstale\t6\t0\t4\t7\t8");
    assert(!chat_branch_available());
    on_frame(CONVERSATION_EDIT_FRAME,"branch-page\tsource\t6\t0\t4\t7\t8");
    render(NULL);
    assert(chat_branch_available());
    struct DockWorkspace area = desktop_chat_workspace(WIDTH,HEIGHT-LINUX_STATUS_HEIGHT);
    struct ControlRect selected = chat_branch_button(area.w-24);
    struct ControlRect export = chat_right_tool(area.w-24,0);
    struct ControlRect hint = occlusion_hint_box(WIN_NONE,T_chat_branch_action);
    assert(hint.x == area.x+selected.x && hint.y == area.y+selected.y && hint.w == selected.w);
    unsigned branch_hints = 0;
    for (size_t i = 0; i < control_hint_count; ++i)
        if (control_hints[i].title == T_chat_branch_action) ++branch_hints;
    assert(branch_hints == 1 && !occlusion_hint_box(WIN_NONE,T_chat_copy_reply).w);
    assert(export.x == selected.x+selected.w+CONTROL_QUICK_GAP && export.y == selected.y);
    assert(occlusion_hint_box(WIN_NONE,T_conversation_export).x == area.x+export.x);
    struct ControlRect search = sidebar_action(agent_sidebar_width(area.w),false);
    struct ControlRect create = sidebar_action(agent_sidebar_width(area.w),true);
    assert(search.x+search.w < create.x && search.y == create.y && search.h == create.h);
    tap(search);
    assert(window_focus() == WIN_QUICK_LAUNCH);
    window_close(WIN_QUICK_LAUNCH);
    tap(export);
    assert(exports == 1 && ends_with(export_request,"\tsource") && chat_export.waiting);
    tap(export);
    assert(exports == 1);
    on_frame(CONVERSATION_EXPORT_FRAME,"1\ts\t/tmp/Reports/dialogue.md");
    assert(!chat_export.waiting && same(chat_export.folder,"/tmp/Reports"));
    render(NULL);
    assert(occlusion_hint_box(WIN_NONE,T_plan_report_folder).w == CONTROL_QUICK_WIDTH);
    copy(draft,sizeof draft,"未送出的草稿");
    on_frame(CONVERSATION_EDIT_FRAME,"trace-page\tsource\t5\t110");
    render(NULL);
    assert(!chat_branch.trace[1] && chat_branch.message_region[1].w);
    on_frame(CONVERSATION_EDIT_FRAME,"trace-page\tsource\t6\t110");
    for (unsigned locale = 0; locale < UI_LANGUAGE_COUNT; ++locale) {
        desktop_set_language(locale);
        render(NULL);
        assert(chat_branch.trace[1] && !chat_branch.trace[2] && chat_branch.message_region[2].w);
        assert(!occlusion_hint_box(WIN_NONE,T_tool_log_message_action).w);
    }
    desktop_set_language(1);
    render(NULL);
    struct ControlRect traced_message = chat_branch.message_region[1];
    tap(traced_message);
    assert(!traces);
    linux_pointer(area.x+traced_message.x+traced_message.w/2,
                  LINUX_STATUS_HEIGHT+area.y+traced_message.y+traced_message.h/2,false,true);
    linux_pointer_context();
    assert(linux_context_menu_active());
    press(KEY_DOWN);
    press(KEY_ENTER);
    assert(traces == 1 && window_focus() == WIN_TOOL_LOG && !strncmp(trace_request,"m\t",2));
    assert(ends_with(trace_request,"\tsource\t7\ta\t") && same(draft,"未送出的草稿"));
    window_close(WIN_TOOL_LOG);
    shortcut(KEY_T);
    assert(traces == 1);
    on_frame(CONVERSATION_EDIT_FRAME,"trace-page\tsource\t6\t111");
    shortcut(KEY_T);
    assert(traces == 2 && ends_with(trace_request,"\tsource\t8\ta\t"));
    window_close(WIN_TOOL_LOG);
    assert(chat_image_prompt("圖生圖：換成藍色") && chat_image_prompt("/image: night"));
    assert(!chat_image_prompt("/image-info") && !chat_image_prompt("文生圖是什麼"));
    char image_part[13100];
    on_frame(CONVERSATION_EDIT_FRAME,"image-page\tsource\t6\t7\t0\tbad");
    assert(!chat_branch.images[1].parts);
    for (int part=0; part<8; ++part) {
        int n=snprintf(image_part,sizeof image_part,"image-page\tsource\t6\t7\t%d\t%s",part,part ? "" : "/tmp/test.png\t");
        for (int j=0; j<3200; ++j) memcpy(image_part+n+4*j,"/wAA",4);
        image_part[n+12800]=0;
        dirty=false;
        transcript.assets_dirty=false;
        on_frame(CONVERSATION_EDIT_FRAME,image_part);
        assert(dirty==(part==CHAT_IMAGE_PARTS-1));
        assert(transcript.assets_dirty==dirty);
        assert(chat_branch.images[1].parts == (unsigned)part+1);
    }
    assert(CHAT_IMAGE_SIDE==128 && chat_branch.images[1].pixels[128*128-1] == 0xff0000);
    assert(same(chat_image_response(1),tr(T_chat_generated)));
    copy(history[0].text,sizeof history[0].text,"/edit-image test");
    assert(same(chat_image_response(1),tr(T_chat_edited)));
    copy(history[0].text,sizeof history[0].text,"原先的需求");
    assert(same(chat_branch.images[1].path,"/tmp/test.png"));
    assert(transcript_allowed());
    transcript.epoch=chat_epoch;
    assert(!transcript_thumbnail("5 1") && !transcript_thumbnail("6 0"));
    char *thumbnail=transcript_thumbnail("6 1");
    assert(thumbnail && strlen(thumbnail)==CHAT_IMAGE_SIDE*CHAT_IMAGE_SIDE*4);
    free(thumbnail);
    assert(same(chat_prompt_text("/edit-image \"/tmp/a b.jpg\" --size 832x1248 --preserve both 換背景"),"換背景"));
    assert(same(chat_prompt_text("普通文字 --size 1"),"普通文字 --size 1"));
    assert(same(chat_prompt_text("/generate --seed"),"/generate --seed"));
    scroll=100;
    render(argc>=5 ? argv[4] : NULL);
    assert(history[1].measured_plain);
    chat_branch.revision=0;
    render(NULL);
    assert(!history[1].measured_plain);
    chat_branch.revision=6;
    scroll=0;
    render(NULL);
    assert(chat_branch.images[1].hit.w == CHAT_IMAGE_SIDE && chat_branch.images[1].hit.h > 0);
    assert(chat_branch.images[1].edit.w == CONTROL_QUICK_WIDTH);
    tap(chat_branch.images[1].edit);
    assert(same(draft,"圖生圖： \"/tmp/test.png\" 未送出的草稿"));
    chat_image_chosen("/tmp/second file.png",active);
    assert(same(draft,"圖生圖： \"/tmp/second file.png\" 未送出的草稿"));
    render(NULL);
    struct ChatToolbar image_tools = chat_toolbar(area.w-24);
    struct ControlRect strength = image_tools.box[CHAT_STRENGTH];
    assert(strength.w>0 && strength.x+strength.w<=area.w-24);
    assert(image_tools.strength==65);
    for (int width=520; width<=1200; ++width) {
        struct ChatToolbar layout=chat_toolbar(width-24);
        struct ControlRect b=layout.box[CHAT_STRENGTH];
        if (!b.w) continue;
        assert(layout.left>=agent_sidebar_width(width)+24);
        assert(b.x+b.w<=width-24);
    }
    tap(strength);
    assert(same(draft,"圖生圖： \"/tmp/second file.png\" --strength 80% 未送出的草稿"));
    chat_image_chosen("/tmp/我的 \"照片\".png",active);
    assert(chat_image_strength(NULL)==80);
    tap(strength);
    tap(strength);
    assert(same(draft,"圖生圖： \"/tmp/我的 \"\"照片\"\".png\" --strength 25% 未送出的草稿"));
    copy(draft,sizeof draft,"/edit-image --seed=0 --strength 45% watercolor");
    assert(chat_image_strength(NULL)==45);
    chat_cycle_strength();
    assert(same(draft,"/edit-image --seed=0 --strength 65% watercolor"));
    chat_image_chosen("/tmp/photo.png",active);
    assert(same(draft,"圖生圖： \"/tmp/photo.png\" --seed=0 --strength 65% watercolor"));
    copy(draft,sizeof draft,"/edit-image --strength 25% --seed 942 blue");
    chat_cycle_strength();
    assert(same(draft,"/edit-image --strength 45% --seed 942 blue"));
    copy(draft,sizeof draft,"/edit-image --seed 123");
    chat_cycle_strength();
    assert(same(draft,"/edit-image --seed 123 --strength 80% "));
    copy(draft,sizeof draft,"/edit-image --strength=72% watercolor");
    chat_cycle_strength();
    assert(same(draft,"/edit-image --strength 80% watercolor"));
    copy(draft,sizeof draft,"圖生圖：換成藍色");
    chat_cycle_strength();
    assert(same(draft,"圖生圖： --strength 80% 換成藍色"));
    copy(draft,sizeof draft,"/edit-image --strength 98% test");
    assert(!chat_image_strength(NULL));
    copy(draft,sizeof draft,"/image green");
    assert(!chat_toolbar(area.w-24).box[CHAT_STRENGTH].w);
    copy(draft,sizeof draft,"/edit-image ");
    memset(draft+12,'x',sizeof draft-13);
    draft[sizeof draft-1]=0;
    chat_cycle_strength();
    assert(status_id==T_chat_image_path_error && strlen(draft)==sizeof draft-1 && draft[12]=='x');
    copy(draft,sizeof draft,"圖生圖： \"/tmp/second file.png\" 未送出的草稿");
    char long_path[DRAFT+1];
    memset(long_path,'z',DRAFT);
    long_path[0]='/';
    long_path[DRAFT]=0;
    chat_image_chosen(long_path,active);
    assert(status_id==T_chat_image_path_error && same(draft,"圖生圖： \"/tmp/second file.png\" 未送出的草稿"));
    copy(draft,sizeof draft,"未送出的草稿");
    set_status("ready");
    for (int span=280; span<=720; ++span) {
        struct ControlRect welcome = {0,0,span,192};
        for (int i=0; i<CHAT_STARTERS; ++i) {
            struct ControlRect b=chat_starter_box(welcome,i);
            assert(b.w>0 && b.x+b.w<=span && b.y+b.h<=welcome.h);
            if (i) {
                struct ControlRect prev=chat_starter_box(welcome,i-1);
                assert(prev.y+prev.h<=b.y || prev.x+prev.w<=b.x);
            }
        }
    }
    on_frame(CONVERSATION_EDIT_FRAME,"branch-page\tsource\t6\t0\t4\t7\t8");
    assert(!chat_branch.images[1].parts);
    on_frame(CONVERSATION_EDIT_FRAME,"output-page\tsource\t5\n7\t2\t報告.md\n");
    assert(!chat_branch.outputs[1].total);
    on_frame(CONVERSATION_EDIT_FRAME,"output-page\tsource\t6\n4\t1\t不屬於回答.md\n");
    assert(!chat_branch.outputs[0].total);
    on_frame(CONVERSATION_EDIT_FRAME,"output-page\tsource\t6\n7\t2\t報告.md\n");
    render(NULL);
    assert(chat_branch.outputs[1].total == 2 && same(chat_branch.outputs[1].name,"報告.md"));
    assert(chat_branch.outputs[1].hit.w && occlusion_hint_box(WIN_NONE,T_chat_outputs).w);
    dirty=transcript.assets_dirty=false;
    on_frame(CONVERSATION_EDIT_FRAME,"output-page\tsource\t6\n7\t2\t報告.md\n");
    assert(!dirty && !transcript.assets_dirty && chat_branch.outputs[1].hit.w);
    assert(transcript_allowed());
    transcript.epoch=chat_epoch;
    transcript.shown=true;
    assert(!transcript_command("outputs 5 1") && !transcript_command("outputs 6 1 /tmp"));
    assert(!transcript_command("outputs 6 0") && !transcript_command("edit 6 1"));
    assert(transcript_command("outputs 6 1"));
    transcript.shown=false;
    assert(traces == 3 && !strncmp(trace_request,"o\t",2) && ends_with(trace_request,"\tsource\t7"));
    assert(window_focus() == WIN_TOOL_LOG && same(window_title(WIN_TOOL_LOG),tr(T_chat_outputs)));
    window_close(WIN_TOOL_LOG);
    shortcut(KEY_F);
    assert(traces == 4 && ends_with(trace_request,"\tsource\t7"));
    window_close(WIN_TOOL_LOG);
    on_frame(CONVERSATION_EDIT_FRAME,"output-page\tsource\t6\n7\t1\ti\n");
    render(NULL);
    assert(chat_branch.outputs[1].hit.w && same(chat_branch.outputs[1].name,"i"));
    tap(selected);
    assert(requests == 1 && chat_branch.pending && ends_with(selection,"\tsource\tbranch-latest\t6"));
    tap(selected);
    submit();
    assert(requests == 1 && !submitted);
    on_frame(CONVERSATION_EDIT_FRAME,"done\t999\tok");
    assert(chat_branch.pending);

    on_frame('C',"branch");
    on_frame('u',"原先的需求");
    on_frame('a',"可保留這一段，接著探索另一個做法。");
    on_frame('u',"稍後新增的要求");
    on_frame(CONVERSATION_EDIT_FRAME,"branch-page\tbranch\t7\t1\t1\t2\t3");
    assert(!chat_branch.outputs[1].total);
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
        assert(occlusion_hint_box(WIN_NONE,T_chat_branch_action).w == selected.w);
        assert(chat_origin_button(agent_sidebar_width(area.w)+26,chat_status_y(area.w,area.h)).w < WIDTH/2);
    }
    desktop_set_language(1);
    render(argc >= 3 ? argv[2] : NULL);
    tap(chat_origin_button(agent_sidebar_width(area.w)+26,chat_status_y(area.w,area.h)));
    assert(requests == 2 && ends_with(selection,"\tbranch\torigin\t7"));
    on_frame(CONVERSATION_EDIT_FRAME,"done\t2\tmissing");
    assert(chat_branch_available() && status_id == T_chat_branch_missing);
    shortcut(KEY_B);
    assert(requests == 3 && ends_with(selection,"\tbranch\tbranch-latest\t7"));
    on_frame(CONVERSATION_EDIT_FRAME,"done\t3\tstale");
    assert(status_id == T_chat_branch_stale);
    on_frame('D',"尚未保存的回覆");
    assert(!chat_branch_available());
    shortcut(KEY_B);
    assert(requests == 3);
    on_frame('@',"simple");
    assert(!chat_branch_available());
    linux_open_panel(WIN_ACCOUNT);
    assert(window_focus() == WIN_ACCOUNT);
    on_key(KEY_ENTER,true);
    on_key(KEY_ENTER,false);
    assert(mail_settings_requests == 1);
    window_close(WIN_ACCOUNT);

    on_frame('@',"advanced");
    on_frame('C',"copy");
    on_frame('a',"較早的回答");
    on_frame('u',"測試複製");
    on_frame('a',"## 回覆\n\n");
    on_frame(0x1e,"**繁體中文**\n\n```text\ncode\n```");
    const char *markdown = "## 回覆\n\n**繁體中文**\n\n```text\ncode\n```";
    copy(draft,sizeof draft,"保留這份草稿");
    render(NULL);
    assert(!occlusion_hint_box(WIN_NONE,T_chat_copy_reply).w);
    assert(chat_branch.copy_region[2].w);
    tap(chat_branch.copy_region[2]);
    char contents[CLIPBOARD_CAPACITY];
    assert(clipboard_paste(contents) && same(contents,markdown));
    assert(status_id == T_chat_message_copied && same(draft,"保留這份草稿"));
    clipboard_copy("先前的剪貼簿");
    copy(draft,sizeof draft,"/copy");
    on_key(KEY_ENTER,true);
    on_key(KEY_ENTER,false);
    assert(clipboard_paste(contents) && same(contents,markdown) && !*draft && !submitted);
    on_frame('D',"仍在串流中的回答");
    render(NULL);
    assert(!occlusion_hint_box(WIN_NONE,T_chat_copy_reply).w);
    copy(draft,sizeof draft,"/copy");
    submit();
    assert(status_id == T_chat_copy_unavailable && !*draft && !submitted);
    assert(clipboard_paste(contents) && same(contents,markdown));

    on_frame('C',"long");
    char long_reply[CLIPBOARD_CAPACITY+1];
    memset(long_reply,'r',sizeof long_reply-1);
    long_reply[sizeof long_reply-1] = 0;
    on_frame('a',long_reply);
    copy(draft,sizeof draft,"/copy");
    submit();
    assert(status_id == T_chat_copy_too_long && !submitted);
    assert(clipboard_paste(contents) && same(contents,markdown));
    on_frame('C',"empty");
    render(NULL);
    assert(!occlusion_hint_box(WIN_NONE,T_chat_copy_reply).w);
    copy(draft,sizeof draft,"/copy");
    submit();
    assert(status_id == T_chat_copy_unavailable && !submitted);

    on_frame('B',"");
    copy(draft,sizeof draft,"仍需登入的普通提問");
    submit();
    assert(status_id == T_needs_login && !submitted);
    assert(window_focus()==WIN_PROVIDER);
    window_close(WIN_PROVIDER);
    copy(draft,sizeof draft,"/remember units 慣用公里");
    submit();
    assert(status_id == T_memory_unavailable && !submitted && !memory_requests && !busy);
    on_frame(GLOBAL_MEMORY_FRAME,"v1");
    submit();
    assert(!submitted && memory_requests == 1 && busy && same(submitted_text,"/remember units 慣用公里"));
    on_frame('K',"");
    on_frame('S',"memory_saved");
    on_frame('P',"0");
    assert(status_id == T_memory_saved && !busy && !*draft);
    copy(draft,sizeof draft,"/forget units");
    submit();
    assert(!submitted && memory_requests == 2 && busy && same(submitted_text,"/forget units"));
    on_frame('P',"0");
    linux_open_panel(WIN_USAGE);
    assert(usage_serial && window_focus() == WIN_USAGE);
    render(NULL);
    uint64_t no_model = usage_region_pixels(9,54);
    on_frame('m',"gpt-6.2-sol");
    render(NULL);
    uint64_t openai_model = usage_region_pixels(9,54);
    assert(openai_model != no_model);
    on_frame('m',"inkling-2-mini");
    render(NULL);
    assert(usage_region_pixels(9,54) != openai_model);
    on_frame('m',"");
    render(NULL);
    assert(usage_region_pixels(9,54) == no_model);
    uint64_t empty_usage = usage_card_pixels();
    char usage_event[128];
    snprintf(usage_event,sizeof usage_event,"v1\t%u\t2\t2\t4548\t1\t2048\t1024",usage_serial+1);
    on_frame(PROMPT_USAGE_FRAME,usage_event);
    render(NULL);
    assert(usage_card_pixels() == empty_usage);
    snprintf(usage_event,sizeof usage_event,"v1\t%u\t2\t2\t4548\t1\t2048\t1024",usage_serial);
    on_frame(PROMPT_USAGE_FRAME,usage_event);
    render(NULL);
    assert(usage_card_pixels() != empty_usage);
    char context_event[128], recalled_event[64];
    snprintf(context_event,sizeof context_event,"1\t4\t0\tv1\t%u\t8\t4\t7800\t12288\t1",usage_serial);
    on_frame('g',context_event);
    render(NULL);
    uint64_t without_excerpts = usage_region_pixels(267,23);
    snprintf(recalled_event,sizeof recalled_event,"recall-v1\t%u\t2",usage_serial+1);
    on_frame(PROMPT_USAGE_FRAME,recalled_event);
    render(NULL);
    assert(usage_region_pixels(267,23) == without_excerpts);
    snprintf(recalled_event,sizeof recalled_event,"recall-v1\t%u\t2",usage_serial);
    on_frame(PROMPT_USAGE_FRAME,recalled_event);
    render(NULL);
    assert(usage_region_pixels(267,23) != without_excerpts);
    uint64_t before_summary = usage_region_pixels(249,41);
    snprintf(recalled_event,sizeof recalled_event,"compact-v1\t%u\t1\t2\t1",usage_serial+1);
    on_frame(PROMPT_USAGE_FRAME,recalled_event);
    render(NULL);
    assert(usage_region_pixels(249,41)==before_summary);
    snprintf(recalled_event,sizeof recalled_event,"compact-v1\t%u\t1\t2\t1",usage_serial);
    on_frame(PROMPT_USAGE_FRAME,recalled_event);
    render(NULL);
    assert(usage_region_pixels(249,41)!=before_summary);
    uint64_t latest_pixels = usage_card_pixels();
    const struct Window *usage_window = window_get(WIN_USAGE);
    int tab_x = usage_window->x+usage_window->w/2;
    int tab_y = usage_window->y+36+LINUX_STATUS_HEIGHT+314;
    linux_pointer(tab_x,tab_y,false,true);
    linux_pointer(tab_x,tab_y,true,true);
    linux_pointer(tab_x,tab_y,false,true);
    render(NULL);
    uint64_t empty_total = usage_card_pixels();
    assert(empty_total != latest_pixels);
    char total_event[128];
    snprintf(total_event,sizeof total_event,"total-v1\t%u\t4\t3\t1500\t2\t1000\t300",usage_serial);
    on_frame(PROMPT_USAGE_FRAME,total_event);
    render(NULL);
    uint64_t populated_total = usage_card_pixels();
    assert(populated_total != empty_total);
    char output_frame[128];
    snprintf(output_frame,sizeof output_frame,"total-output-v1\t%u\t4\t3\t600\t2\t400\t90",usage_serial+1);
    on_frame(PROMPT_USAGE_FRAME,output_frame);
    render(NULL);
    assert(usage_card_pixels()==populated_total);
    snprintf(output_frame,sizeof output_frame,"total-output-v1\t%u\t4\t3\t600\t2\t400\t90",usage_serial);
    on_frame(PROMPT_USAGE_FRAME,output_frame);
    render(getenv("AOS_OUTPUT_USAGE_SCREENSHOT"));
    assert(usage_card_pixels()!=populated_total);
    populated_total=usage_card_pixels();
    press(KEY_RIGHT);
    render(NULL);
    uint64_t empty_inference = usage_card_pixels();
    assert(empty_inference != populated_total);
    char inference_event[128];
    snprintf(inference_event,sizeof inference_event,"performance-v1\t%u\tQwen3-1.7B\tvulkan\t56\t180.4\t42.0",usage_serial+1);
    on_frame(PROMPT_USAGE_FRAME,inference_event);
    render(NULL);
    assert(usage_card_pixels() == empty_inference);
    snprintf(inference_event,sizeof inference_event,"performance-v1\t%u\tQwen3-1.7B\tvulkan\t56\t180.4\t42.0",usage_serial);
    on_frame(PROMPT_USAGE_FRAME,inference_event);
    render(NULL);
    assert(usage_card_pixels() != empty_inference);
    press(KEY_LEFT);
    render(NULL);
    assert(usage_card_pixels() == populated_total);
    press(KEY_LEFT);
    render(NULL);
    assert(usage_card_pixels() == latest_pixels);
    linux_usage_resync();
    press(KEY_RIGHT);
    on_frame(PROMPT_USAGE_FRAME,total_event);
    render(NULL);
    assert(usage_card_pixels() == empty_total);
    press(KEY_LEFT);
    on_frame(PROMPT_USAGE_FRAME,usage_event);
    render(NULL);
    assert(usage_card_pixels() == empty_usage);
    memory_panel_smoke(argc == 4 ? argv[3] : NULL);
    puts("訊息分支、工具紀錄、Markdown 複製、全局記憶設定與快取用量通過。");
    return 0;
}
