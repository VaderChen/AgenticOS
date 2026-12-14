/* 透過正式桌面繪圖、實體按鍵與指標事件核對訊息分支。 */
#define _GNU_SOURCE
#include "window_occlusion_raster.c"
#include "../linux/app-document.h"
#include "../linux/desktop-open.h"
#include "../linux/quick-launch.h"
#include <stdio.h>
#include <unistd.h>
#include <poll.h>

enum { WIDTH = 960, HEIGHT = 600 };
static uint32_t panel[WIDTH*HEIGHT], pixels[WIDTH*HEIGHT];
static char selection[128], trace_request[128], export_request[128], submitted_text[128];
static char memory_panel_request[1024];
static char launcher_request[256];
static char branch_control_request[256];
static unsigned requests, submitted, traces, exports, mail_settings_requests, memory_requests, usage_serial, launcher_requests;

void send_frame(char kind,const char *text) {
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
    struct ControlRect ratio = chat_toolbar(area.w-24).box[CHAT_SIZE];
    assert(ratio.w && same(chat_image_ratio(),"1:1"));
    tap(ratio);
    assert(same(chat_image_ratio(),"4:3"));
    chat_cycle_strength();
    tap(ratio);
    assert(same(chat_image_ratio(),"3:2") && chat_image_strength(NULL)==80);
    assert(strstr(draft,"--size 624x416 --strength 80% 換成藍色"));
    for (int n=3;n<IMAGE_AUTO_INDEX;n++) {
        tap(ratio);
        assert(same(chat_image_ratio(),image_sizes[n].ratio));
    }
    tap(ratio);
    assert(same(chat_image_ratio(),tr(T_display_text_auto)));
    assert(strstr(draft,"--size auto --strength 80% 換成藍色"));
    tap(ratio);
    assert(same(chat_image_ratio(),"1:1"));
    copy(draft,sizeof draft,"/edit-image --seed=42 --size=auto --strength 45% sky");
    chat_cycle_size();
    assert(same(draft,"/edit-image --seed=42 --size 512x512 --strength 45% sky"));
    copy(draft,sizeof draft,"圖生圖：@2 --seed @1 --size auto --strength 45% sky");
    assert(chat_image_strength(NULL)==45 && same(chat_image_ratio(),tr(T_display_text_auto)));
    chat_cycle_size();
    chat_cycle_strength();
    assert(same(draft,"圖生圖：@2 --seed @1 --size 512x512 --strength 65% sky"));
    chat_image_chosen("/tmp/new.png",active);
    assert(same(draft,"圖生圖： \"/tmp/new.png\" --seed @1 --size 512x512 --strength 65% sky"));
    copy(draft,sizeof draft,"/image --seed=@2 --size=720x1280 sky");
    chat_cycle_size();
    assert(same(draft,"/image --seed=@2 --size 512x512 sky"));
    copy(draft,sizeof draft,"/image --seed=42 --size=720x1280 sky");
    chat_cycle_size();
    assert(same(draft,"/image --seed=42 --size 512x512 sky"));
    tap(chat_toolbar(area.w-24).box[CHAT_PICK_IMAGE]);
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
    assert(occlusion_hint_box(WIN_NONE,T_chat_pending_title).w == CONTROL_QUICK_WIDTH);
    tap(thread_pending_box(agent_sidebar_width(WIDTH)));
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

static void context_compaction_smoke(void) {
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
    puts("壓縮與清除上下文的選單、錯誤狀態及草稿保存通過。");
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

int main(int argc,char **argv) {
    assert(argc >= 2 && argc <= 4 && linux_font_load(argv[1]) >= 2);
    render(NULL);
    if (window_get(WIN_WIFI)->open) window_close(WIN_WIFI);
    on_frame('H',"");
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
        context_compaction_smoke();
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
    struct DockWorkspace area = shell_dock_workspace(WIDTH,HEIGHT-LINUX_STATUS_HEIGHT);
    struct ControlRect selected = chat_branch_button(area.w-24);
    struct ControlRect export = chat_right_tool(area.w-24,0);
    struct ControlRect hint = occlusion_hint_box(WIN_NONE,T_chat_branch_action);
    assert(hint.x == area.x+selected.x && hint.y == area.y+selected.y && hint.w == selected.w);
    unsigned branch_hints = 0;
    for (size_t i = 0; i < control_hint_count; ++i)
        if (control_hints[i].title == T_chat_branch_action) ++branch_hints;
    struct ControlRect copy_tool = chat_copy_button(area.w-24);
    assert(branch_hints == 1 && copy_tool.x == selected.x+selected.w+CONTROL_QUICK_GAP);
    assert(export.x == copy_tool.x+copy_tool.w+CONTROL_QUICK_GAP && export.y == selected.y);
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
        on_frame(CONVERSATION_EDIT_FRAME,image_part);
        assert(chat_branch.images[1].parts == (unsigned)part+1);
    }
    assert(chat_branch.images[1].pixels[25599] == 0xff0000);
    assert(same(chat_branch.images[1].path,"/tmp/test.png"));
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
    assert(strength.w>0 && strength.x+strength.w<=image_tools.box[CHAT_PICK_IMAGE].x);
    assert(image_tools.strength==65);
    for (int width=520; width<=1200; ++width) {
        struct ChatToolbar layout=chat_toolbar(width-24);
        struct ControlRect b=layout.box[CHAT_STRENGTH];
        if (!b.w) continue;
        struct ControlRect size=layout.box[CHAT_SIZE];
        assert(layout.left>=agent_sidebar_width(width)+24 && layout.left==(size.w ? size.x : b.x));
        if (size.w) assert(size.x+size.w+CONTROL_QUICK_GAP==b.x);
        assert(b.x+b.w+CONTROL_QUICK_GAP==layout.box[CHAT_PICK_IMAGE].x);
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
    tap(chat_branch.outputs[1].hit);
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
    struct ControlRect clip = chat_copy_button(area.w-24);
    assert(occlusion_hint_box(WIN_NONE,T_chat_copy_reply).x == area.x+clip.x);
    tap(clip);
    char contents[CLIPBOARD_CAPACITY];
    assert(clipboard_paste(contents) && same(contents,markdown));
    assert(status_id == T_chat_copy_done && same(draft,"保留這份草稿"));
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
}
