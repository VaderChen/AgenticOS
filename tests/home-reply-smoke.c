/* 使用正式桌面、字型、觸控事件與排版，於獨立畫布驗證長回覆。 */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include "../linux/apps/app-review.h"
#define send_frame record_frame
#include "../kernel/desktop.c"
#undef send_frame
#ifndef AOS_HOME_WIDTH
#define AOS_HOME_WIDTH 960
#define AOS_HOME_HEIGHT 572
#endif
enum { W=AOS_HOME_WIDTH,H=AOS_HOME_HEIGHT };
static uint32_t buffer[W*(H+LINUX_STATUS_HEIGHT)];
static Display panel={.pixels=buffer,.width=W,.height=H+LINUX_STATUS_HEIGHT,.stride=W,.rgb=true};
static char outgoing_kind, outgoing_answer[24];
void record_frame(char kind, const char *value) {
    outgoing_kind = kind;
    copy(outgoing_answer, sizeof outgoing_answer, value);
}
static void snapshot(const char *path) {
    FILE *out=fopen(path,"wb");
    assert(out);
    draw();
    draw_status_bar();
    fprintf(out,"P6\n%d %d\n255\n",W,H+LINUX_STATUS_HEIGHT);
    for (unsigned y=0;y<panel.height;y++)
        for (unsigned x=0;x<panel.width;x++) {
            unsigned v=color(linux_display_pixel(x,y));
            unsigned char rgb[]={v>>16,v>>8,v};
            assert(fwrite(rgb,1,3,out)==3);
        }
    assert(fclose(out)==0);
}
static struct ControlRect find_hint(enum WinId owner,unsigned title) {
    for (size_t i=0; i<control_hint_count; ++i)
        if (control_hints[i].owner==owner && control_hints[i].title==title)
            return control_hints[i].target;
    fprintf(stderr,"找不到提示「%s」，視窗為 %s\n",tr(title),owner==WIN_NONE ? "桌面" : window_title(owner));
    assert(!"缺少快捷操作提示");
    return (struct ControlRect){0};
}
static void hover_at(struct ControlRect target,bool down,bool mouse) {
    linux_pointer(target.x+target.w/2,target.y+target.h/2+LINUX_STATUS_HEIGHT,down,mouse);
}
static void check_visible_window_hints(enum WinId id) {
    const struct Window *tool=window_get(id);
    for (size_t i=0; i<control_hint_count; ++i) {
        if (control_hints[i].owner!=id || !control_hints[i].title) continue;
        struct ControlRect box=control_hints[i].target;
        assert(box.x>=tool->x && box.y>=tool->y && box.x+box.w<=tool->x+tool->w && box.y+box.h<=tool->y+tool->h);
        hover_at(box,false,true);
        struct ControlHint hit=hovered_control();
        if (hit.owner!=id || hit.title!=control_hints[i].title)
            fprintf(stderr,"%d × %d，工具視窗 %s（%d × %d），無法命中提示 %s，位置 %d,%d\n",
                    width,height+LINUX_STATUS_HEIGHT,window_title(id),tool->w,tool->h,
                    tr(control_hints[i].title),box.x,box.y);
        assert(hit.owner==id && hit.title==control_hints[i].title && *tr(hit.title));
    }
}
static void check_window_hints(void) {
    struct DockWorkspace area=shell_dock_workspace(W,H);
    for (enum WinId id=0; id<WIN_COUNT; ++id) {
        window_open(id);
        draw();
        const struct Window *tool=window_get(id);
        assert(tool->x>=area.x && tool->y>=area.y && tool->x+tool->w<=area.x+area.w && tool->y+tool->h<=area.y+area.h);
        check_visible_window_hints(id);
        if (id==WIN_USAGE || id==WIN_HARDWARE || id==WIN_MONITOR)
            find_hint(id,T_hardware_refresh);
        struct ControlRect maximize=find_hint(id,T_window_maximize);
        struct ControlRect minimize=find_hint(id,T_window_minimize);
        struct ControlRect close=find_hint(id,T_window_close);
        if (window_can_pin(id)) find_hint(id,T_window_pin);
        hover_at(maximize,false,true);
        assert(hovered_control().title==T_window_maximize);
        hover_at(maximize,true,true);
        hover_at(maximize,false,true);
        assert(tool->placement==WINDOW_MAXIMIZED);
        draw();
        check_visible_window_hints(id);
        struct ControlRect restore=find_hint(id,T_window_restore);
        hover_at(restore,true,true);
        hover_at(restore,false,true);
        assert(tool->placement==WINDOW_FLOATING);
        hover_at(minimize,true,true);
        hover_at(minimize,false,true);
        assert(tool->minimized);
        window_open(id);
        draw();
        int below=close.y+close.h+LINUX_STATUS_HEIGHT;
        linux_pointer(close.x+12,below,false,true);
        assert(!hovered_control().title);
        linux_pointer(close.x+12,below,true,true);
        linux_pointer(close.x+12,below,false,true);
        assert(tool->open);
        /* 上緣與右緣同時落在縮放拖曳範圍內時，關閉圖示優先。 */
        linux_pointer(close.x+close.w-1,close.y+LINUX_STATUS_HEIGHT,false,true);
        assert(hovered_control().title==T_window_close);
        linux_pointer(close.x+close.w-1,close.y+LINUX_STATUS_HEIGHT,true,true);
        linux_pointer(close.x+close.w-1,close.y+LINUX_STATUS_HEIGHT,false,true);
        assert(!window_get(id)->open);
    }
    printf("已繪製並驗證 %u 種原生視窗的標題操作及提示，畫面為 %d × %d\n",(unsigned)WIN_COUNT,W,H+LINUX_STATUS_HEIGHT);
}
static void check_window_sizes(void) {
    const int sizes[][2]={{960,600},{1280,720},{1280,800},{1920,1200}};
    for (unsigned size=0; size<sizeof sizes/sizeof *sizes; ++size) {
        panel.width=panel.stride=width=sizes[size][0];
        panel.height=sizes[size][1];
        height=(int)panel.height-LINUX_STATUS_HEIGHT;
        uint32_t *pixels=calloc((size_t)panel.width*panel.height,sizeof *pixels);
        assert(pixels);
        panel.pixels=pixels;
        canvas=desktop_pixels=pixels+width*LINUX_STATUS_HEIGHT;
        windows_size(width,height);
        for (unsigned locale=0; locale<UI_LANGUAGE_COUNT; ++locale) {
            desktop_set_language(locale);
            for (enum WinId id=0; id<WIN_COUNT; ++id) {
                window_open(id);
                draw();
                check_visible_window_hints(id);
                struct Window tool=*window_get(id);
                if (tool.w!=tool.min_w || tool.h!=tool.min_h) {
                    int x=tool.x+tool.w-1, y=tool.y+tool.h-1+LINUX_STATUS_HEIGHT;
                    linux_pointer(x,y,false,true);
                    linux_pointer(x,y,true,true);
                    linux_pointer(x-tool.w+tool.min_w,y-tool.h+tool.min_h,true,true);
                    linux_pointer(x-tool.w+tool.min_w,y-tool.h+tool.min_h,false,true);
                    assert(window_get(id)->w==tool.min_w && window_get(id)->h==tool.min_h);
                    draw();
                    check_visible_window_hints(id);
                }
                struct ControlRect close=find_hint(id,T_window_close);
                hover_at(close,true,true);
                hover_at(close,false,true);
                assert(!window_get(id)->open);
            }
        }
        printf("四語系與最小尺寸的 %u 種原生視窗提示通過，畫面為 %d × %d\n",
               (unsigned)WIN_COUNT,sizes[size][0],sizes[size][1]);
        free(pixels);
    }
    panel.width=panel.stride=width=W;
    panel.height=H+LINUX_STATUS_HEIGHT;
    height=H;
    panel.pixels=buffer;
    canvas=desktop_pixels=buffer+W*LINUX_STATUS_HEIGHT;
    windows_size(W,H);
    desktop_set_language(1);
}
static void check_status_hints(void) {
    const unsigned titles[] = {
        T_monitor,T_plans,T_sys_language,T_show_keyboard,T_voice_settings,T_account_title,T_usage_title,
        T_bt_title,T_net_title,T_volume,T_display_panel,T_battery,T_notifications,
    };
    enum { INDICATORS=sizeof titles/sizeof *titles, PITCH=40, CLOCK=64 };
    for (unsigned locale=0; locale<UI_LANGUAGE_COUNT; ++locale) {
        desktop_set_language(locale);
        for (unsigned i=0; i<INDICATORS; ++i) {
            linux_pointer(W-CLOCK-PITCH*(INDICATORS-i)+PITCH/2,12,false,true);
            assert(hovered_control().title==titles[i] && *tr(titles[i]));
        }
        linux_pointer(18,12,false,true);
        draw();
        assert(visible_hint.title==T_hint_system_menu && *tr(visible_hint.title));
        linux_pointer(W-CLOCK/2,12,false,true);
        draw();
        assert(visible_hint.title==T_date_time);
    }
    desktop_set_language(1);
    int x=W-CLOCK-PITCH*(INDICATORS-3)+PITCH/2;
    for (unsigned i=0; i<2; ++i) {
        linux_pointer(x,12,true,true);
        linux_pointer(x,12,false,true);
        draw();
        assert(visible_hint.title==(i ? T_show_keyboard : T_hint_hide_keyboard));
        assert(keyboard_visible()==!i && window_focus()!=WIN_INPUT && !linux_context_menu_active());
    }
    linux_pointer(x,12,false,false);
    draw();
    assert(!visible_hint.title);
}
static void unexpected_picker_choice(const char *path,void *context) {
    (void)path;
    (void)context;
    assert(!"關閉視窗時不應選取檔案");
}
static void check_modal_and_restoration_hints(void) {
    window_open(WIN_TEXT_EDITOR);
    assert(window_place(WIN_TEXT_EDITOR,WINDOW_MAXIMIZED));
    draw();
    struct ControlRect old_minimize=find_hint(WIN_TEXT_EDITOR,T_window_minimize);
    file_picker_open(WIN_TEXT_EDITOR,"/","*",unexpected_picker_choice,NULL);
    assert(window_focus()==WIN_FILE_PICKER && file_picker_belongs_to(WIN_TEXT_EDITOR));
    draw();
    struct ControlRect hidden=find_hint(WIN_FILE_PICKER,T_picker_hidden);
    assert(hidden.w==40 && hidden.h==36);
    hover_at(hidden,false,true);
    assert(hovered_control().title==T_picker_hidden);
    hover_at(old_minimize,false,true);
    assert(hovered_control().owner!=WIN_TEXT_EDITOR);
    struct ControlRect close=find_hint(WIN_TEXT_EDITOR,T_window_close);
    hover_at(close,false,true);
    assert(hovered_control().title==T_window_close && hovered_control().owner==WIN_TEXT_EDITOR);
    hover_at(close,true,true);
    hover_at(close,false,true);
    assert(!window_get(WIN_TEXT_EDITOR)->open && !window_get(WIN_FILE_PICKER)->open);

    window_open(WIN_TIME);
    windows_title_action(WIN_TIME,WINDOW_ACTION_MINIMIZE);
    window_open(WIN_FILES);
    assert(window_place(WIN_FILES,WINDOW_MAXIMIZED));
    draw();
    struct DockWorkspace area=shell_dock_workspace(W,H);
    linux_pointer(area.x+20,area.y+area.h-20+LINUX_STATUS_HEIGHT,false,true);
    assert(hovered_control().title==T_window_restore && hovered_control().owner==WIN_TIME);
    hover_at(hovered_control().target,true,true);
    linux_pointer(pointer_x,pointer_y,false,true);
    assert(window_focus()==WIN_TIME && !window_get(WIN_TIME)->minimized);
    window_close(WIN_TIME);
    window_close(WIN_FILES);

    text_editor_show();
    text_editor_insert("尚未儲存的測試文字");
    draw();
    struct ControlRect open=find_hint(WIN_TEXT_EDITOR,T_open);
    struct ControlRect editor_close=find_hint(WIN_TEXT_EDITOR,T_window_close);
    hover_at(editor_close,true,true);
    hover_at(editor_close,false,true);
    assert(window_get(WIN_TEXT_EDITOR)->open);
    draw();
    hover_at(open,false,true);
    assert(!hovered_control().title);
    hover_at(editor_close,false,true);
    assert(hovered_control().title==T_window_close);
    text_editor_key(KEY_RIGHT,true,false,false);
    text_editor_key(KEY_ENTER,true,false,false);
    assert(!window_get(WIN_TEXT_EDITOR)->open);
}
static void check_hint_capacity(void) {
    window_open(WIN_CALCULATOR);
    draw();
    struct ControlRect close=find_hint(WIN_CALCULATOR,T_window_close);
    collecting_hints=true;
    for (unsigned i=0; i<320; ++i)
        control_hint((struct ControlRect){2,2,8,8},T_open);
    control_hint_owner(WIN_CALCULATOR);
    control_hint(close,T_window_close);
    collecting_hints=false;
    assert(control_hint_count>320);
    hover_at(close,false,true);
    assert(hovered_control().title==T_window_close && hovered_control().owner==WIN_CALCULATOR);
    window_close(WIN_CALCULATOR);
}
static struct ControlRect keyboard_tool(unsigned title) {
    int y=(H-KEYBOARD_HEIGHT-KEYBOARD_BAR_HEIGHT)/2+12;
    for (int x=0;x<W;x++) {
        struct ControlRect box;
        if (linux_overlay_control_hint(x,y,W,H,&box)==title) return box;
    }
    assert(!"鍵盤工具缺少可點選的按鈕");
    return (struct ControlRect){0};
}
static void check_overlay_hints(void) {
    window_open(WIN_CALCULATOR);
    calculator_key(KEY_ESCAPE,true,false);
    const unsigned pad[]={KEY_KP_0,KEY_KP_1,KEY_KP_2,KEY_KP_3,KEY_KP_4,
                          KEY_KP_5,KEY_KP_6,KEY_KP_7,KEY_KP_8,KEY_KP_9,KEY_KP_DECIMAL,
                          KEY_KP_PLUS,KEY_KP_MINUS,KEY_KP_MULTIPLY,KEY_KP_DIVIDE};
    for (unsigned i=0;i<sizeof pad/sizeof *pad;i++) {
        on_key(pad[i],true);
        on_key(pad[i],false);
    }
    assert(!strcmp(calculator_copy_text(),"0123456789.+-*/"));
    on_key(KEY_NUM_LOCK,true);
    on_key(KEY_NUM_LOCK,false);
    on_key(KEY_KP_7,true);
    on_key(KEY_KP_7,false);
    on_key(KEY_NUM_LOCK,true);
    on_key(KEY_NUM_LOCK,false);
    on_key(KEY_KP_1,true);
    on_key(KEY_KP_1,false);
    assert(!strcmp(calculator_copy_text(),"10123456789.+-*/"));
    calculator_key(KEY_ESCAPE,true,false);
    calculator_character('2');
    clipboard_copy("3");
    keyboard_toggle();
    const unsigned titles[]={T_clipboard_copy,T_clipboard_paste,T_clipboard_history};
    for (unsigned locale=0; locale<UI_LANGUAGE_COUNT; ++locale) {
        desktop_set_language(locale);
        for (unsigned i=0; i<sizeof titles/sizeof *titles; ++i) {
            hover_at(keyboard_tool(titles[i]),false,true);
            draw();
            assert(visible_hint.title==titles[i] && visible_hint.owner==WIN_NONE && *tr(titles[i]));
        }
    }
    desktop_set_language(1);
    struct ControlRect copy=keyboard_tool(T_clipboard_copy), paste=keyboard_tool(T_clipboard_paste);
    struct ControlRect history=keyboard_tool(T_clipboard_history);
    hover_at(paste,false,true);
    const char *preview=getenv("AOS_KEYBOARD_TOOLBAR_SCREENSHOT");
    if (preview) snapshot(preview);
    hover_at(paste,true,false);
    hover_at(paste,false,false);
    assert(!strcmp(calculator_copy_text(),"23"));
    hover_at(copy,true,true);
    hover_at(copy,false,true);
    char text[CLIPBOARD_CAPACITY];
    assert(clipboard_paste(text) && !strcmp(text,"23"));
    hover_at(history,true,true);
    hover_at(history,false,true);
    assert(window_focus()==WIN_CLIPBOARD_HISTORY);
    window_close(WIN_CLIPBOARD_HISTORY);
    if (keyboard_visible()) keyboard_toggle();
    window_close(WIN_CALCULATOR);
    clipboard_clear();

    notification_timer_banner("檢查通知快捷按鈕");
    struct ControlRect dismiss={W-50,12,38,36};
    hover_at(dismiss,false,true);
    draw();
    assert(visible_hint.title==T_notification_hide_banner);
    linux_pointer(W-110,30+LINUX_STATUS_HEIGHT,false,true);
    draw();
    assert(!visible_hint.title);
    outgoing_kind=0;
    hover_at(dismiss,true,true);
    hover_at(dismiss,false,true);
    draw();
    assert(!notification_banner_contains(W-30,30,W) && visible_hint.title!=T_notification_hide_banner &&
           !window_get(WIN_TIME)->open && outgoing_kind!=CONVERSATION_EXPORT_FRAME);
}
static void check_window_switcher_hint(void) {
    window_open(WIN_CALCULATOR);
    for (unsigned fullscreen=0; fullscreen<2; ++fullscreen) {
        if (fullscreen) assert(window_fullscreen_set(WIN_CALCULATOR,true));
        windows_switcher_open(false,false);
        assert(windows_switcher_active());
        draw();
        struct ControlRect close;
        assert(windows_switcher_close_hit(W/2+210,H/2-30,&close));
        int bar=fullscreen ? 0 : LINUX_STATUS_HEIGHT;
        for (unsigned locale=0; locale<UI_LANGUAGE_COUNT; ++locale) {
            desktop_set_language(locale);
            linux_pointer(close.x+14,close.y+14+bar,false,true);
            draw();
            assert(visible_hint.title==T_window_switcher_close && *tr(visible_hint.title));
        }
        linux_pointer(close.x+14,close.y+14+bar,true,true);
        linux_pointer(close.x+14,close.y+14+bar,false,true);
        assert(!windows_switcher_active() && window_focus()==WIN_CALCULATOR);
    }
    window_close(WIN_CALCULATOR);
    desktop_set_language(1);
    draw();
}
static void check_screenshot_overlay_hints(void) {
    window_open(WIN_FILES);
    assert(window_place(WIN_FILES,WINDOW_MAXIMIZED));
    draw();
    struct ControlRect covered=find_hint(WIN_FILES,T_window_restore);
    assert(covered.w>0);
    window_open(WIN_SCREENSHOT);
    const struct Window *shot=window_get(WIN_SCREENSHOT);
    screenshot_tap(161,183,shot->w-4,shot->h-40);
    /* 選取延遲後，用畫面擷取按鈕啟動倒數。 */
    screenshot_tap(75,26,shot->w-4,shot->h-40);
    struct ControlRect cancel;
    assert(screenshot_overlay_hit(covered.x+covered.w/2,covered.y+covered.h/2,W,&cancel));
    hover_at(covered,false,true);
    draw();
    assert(!visible_hint.title);
    hover_at(covered,true,true);
    hover_at(covered,false,true);
    assert(window_get(WIN_FILES)->placement==WINDOW_MAXIMIZED && !shot->open);
    hover_at(cancel,false,true);
    draw();
    assert(visible_hint.title==T_cancel_action && visible_hint.owner==WIN_NONE);
    hover_at(cancel,true,true);
    hover_at(cancel,false,true);
    assert(window_focus()==WIN_SCREENSHOT && !screenshot_overlay_hit(W-50,30,W,NULL));

    assert(screenshot_key(KEY_4,true,true,true,false,false));
    assert(screenshot_key(KEY_4,false,true,true,false,false));
    assert(screenshot_selecting() && screenshot_overlay_hit(W/2,30,W,&cancel));
    hover_at(cancel,false,true);
    draw();
    assert(visible_hint.title==T_cancel_action);
    hover_at(cancel,true,false);
    hover_at(cancel,false,false);
    assert(!screenshot_selecting() && !screenshot_pending());
    window_close(WIN_FILES);
}
static void check_toolbar_hints(void) {
    const unsigned titles[] = {T_conversation,T_tool_log_title};
    const enum WinId tools[] = {WIN_NONE,WIN_TOOL_LOG};
    draw();
    for (size_t i=0; i<control_hint_count; ++i)
        assert(control_hints[i].owner!=WIN_NONE ||
               (control_hints[i].title!=T_apps && control_hints[i].title!=T_console));
    for (unsigned i=0; i<sizeof titles/sizeof *titles; ++i) {
        struct ControlRect target=find_hint(WIN_NONE,titles[i]);
        assert(target.w==CONTROL_QUICK_WIDTH && target.h==CONTROL_QUICK_HEIGHT);
        hover_at(target,false,true);
        draw();
        assert(visible_hint.title==titles[i] && visible_hint.owner==WIN_NONE);
        hover_at(target,true,true);
        draw();
        assert(!visible_hint.title && window_focus()==tools[i]);
        hover_at(target,false,true);
        if (tools[i]!=WIN_NONE) window_close(tools[i]);
        draw();
    }
    struct ControlRect history=find_hint(WIN_NONE,T_tool_log_title);
    hover_at(history,false,true);
    const char *preview=getenv("AOS_TOOLBAR_SCREENSHOT");
    if (preview) snapshot(preview);
    hover_at(history,false,false);
    draw();
    assert(!visible_hint.title);

    window_open(WIN_TEXT_EDITOR);
    draw();
    struct ControlRect edit=find_hint(WIN_TEXT_EDITOR,T_open);
    hover_at(edit,false,true);
    draw();
    assert(visible_hint.owner==WIN_TEXT_EDITOR && visible_hint.title==T_open);
    window_open(WIN_FILES);
    assert(window_place(WIN_FILES,WINDOW_MAXIMIZED));
    draw();
    assert(visible_hint.owner!=WIN_TEXT_EDITOR);
    struct ControlRect close=find_hint(WIN_FILES,T_window_close);
    hover_at(close,false,true);
    draw();
    assert(visible_hint.owner==WIN_FILES && visible_hint.title==T_window_close);
    window_close(WIN_FILES);
    window_close(WIN_TEXT_EDITOR);
    draw();
    assert(visible_hint.title!=T_window_close);
}
static void check_secondary_shortcuts(void) {
    window_open(WIN_CONSOLE);
    draw();
    struct ControlRect run=find_hint(WIN_CONSOLE,T_execute);
    assert(run.w==40 && run.h==36);
    strcpy(console_input(),"help");
    linux_pointer(run.x-10,run.y+18+LINUX_STATUS_HEIGHT,true,true);
    linux_pointer(run.x-10,run.y+18+LINUX_STATUS_HEIGHT,false,true);
    assert(!strcmp(console_input(),"help"));
    hover_at(run,true,true);
    hover_at(run,false,true);
    assert(!*console_input());
    window_close(WIN_CONSOLE);

    window_open(WIN_PLANS);
    draw();
    struct ControlRect add_plan=find_hint(WIN_PLANS,T_plan_add);
    assert(add_plan.w==40 && add_plan.h==36);
    hover_at(add_plan,true,false);
    hover_at(add_plan,false,false);
    draw();
    find_hint(WIN_PLANS,T_back);
    window_close(WIN_PLANS);

    window_open(WIN_MONITOR);
    draw();
    struct ControlRect add_source=find_hint(WIN_MONITOR,T_monitor_add);
    assert(add_source.w==40 && add_source.h==36);
    hover_at(add_source,true,true);
    hover_at(add_source,false,true);
    draw();
    struct ControlRect monitor_back=find_hint(WIN_MONITOR,T_back);
    assert(monitor_back.w==40 && monitor_back.h==36);
    const struct Window *monitor=window_get(WIN_MONITOR);
    int monitor_x=monitor->x+2, monitor_y=monitor->y+36+LINUX_STATUS_HEIGHT;
    linux_pointer(monitor_x+50,monitor_y+16,true,true);
    linux_pointer(monitor_x+50,monitor_y+16,false,true);
    assert(monitor_editing());
    hover_at(monitor_back,true,true);
    hover_at(monitor_back,false,true);
    draw();
    find_hint(WIN_MONITOR,T_monitor_add);
    window_close(WIN_MONITOR);

    window_open(WIN_APPS);
    draw();
    struct ControlRect import=find_hint(WIN_APPS,T_import_app);
    assert(import.w==40 && import.h==36);
    hover_at(import,false,true);
    draw();
    assert(visible_hint.owner==WIN_APPS && visible_hint.title==T_import_app);
    hover_at(import,true,true);
    hover_at(import,false,true);
    assert(window_focus()==WIN_FILE_PICKER && file_picker_belongs_to(WIN_APPS));
    window_close(WIN_FILE_PICKER);
    window_close(WIN_APPS);

    window_open(WIN_VIDEO);
    draw();
    struct ControlRect video_setup=find_hint(WIN_VIDEO,T_video_setup);
    hover_at(video_setup,true,false);
    hover_at(video_setup,false,false);
    draw();
    check_visible_window_hints(WIN_VIDEO);
    struct ControlRect browse=find_hint(WIN_VIDEO,T_picker_browse);
    assert(browse.w==40 && browse.h==36);
    struct ControlRect probe=find_hint(WIN_VIDEO,T_video_probe);
    assert(probe.w==40 && probe.h==36 && probe.y>browse.y);
    hover_at(probe,false,true);
    draw();
    assert(visible_hint.title==T_video_probe && visible_hint.owner==WIN_VIDEO);
    hover_at(browse,true,true);
    hover_at(browse,false,true);
    assert(window_focus()==WIN_FILE_PICKER);
    window_close(WIN_FILE_PICKER);
    int gap_x=probe.x+probe.w+8, probe_y=probe.y+probe.h/2+LINUX_STATUS_HEIGHT;
    linux_pointer(gap_x,probe_y,true,true);
    linux_pointer(gap_x,probe_y,false,true);
    assert(video_view_fd()<0 && !video_view_reap_pending());
    hover_at(probe,true,true);
    hover_at(probe,false,true);
    assert(video_view_fd()>=0);
    uint64_t deadline=hal.millis()+6000;
    while ((video_view_fd()>=0 || video_view_reap_pending()) && hal.millis()<deadline) {
        struct pollfd output={video_view_fd(),POLLIN,0};
        poll(&output,1,20);
        video_view_poll();
    }
    assert(video_view_fd()<0 && !video_view_reap_pending());
    window_close(WIN_VIDEO);

    window_open(WIN_SCREENSHOT);
    draw();
    struct ControlRect destination=find_hint(WIN_SCREENSHOT,T_screenshot_destination);
    struct ControlRect copy_image=find_hint(WIN_SCREENSHOT,T_screenshot_copy_image);
    assert(destination.w==40 && copy_image.w==40 && destination.x+destination.w<copy_image.x);
    hover_at(copy_image,false,true);
    draw();
    assert(visible_hint.title==T_screenshot_copy_image);
    hover_at(destination,true,false);
    hover_at(destination,false,false);
    assert(window_focus()==WIN_FILE_PICKER && file_picker_belongs_to(WIN_SCREENSHOT));
    window_close(WIN_FILE_PICKER);
    window_close(WIN_SCREENSHOT);

    clipboard_history_enable(true);
    clipboard_copy("檢查複製圖示");
    window_open(WIN_CLIPBOARD_HISTORY);
    draw();
    check_visible_window_hints(WIN_CLIPBOARD_HISTORY);
    size_t before_clear=clipboard_history_count();
    strcpy(clipboard_view_editor(),"no matching clipboard row");
    draw();
    struct ControlRect clear_query=find_hint(WIN_CLIPBOARD_HISTORY,T_hint_clear_search);
    hover_at(clear_query,true,true);
    hover_at(clear_query,false,true);
    assert(!*clipboard_view_editor() && clipboard_history_count()==before_clear);
    draw();
    struct ControlRect restore=find_hint(WIN_CLIPBOARD_HISTORY,T_clipboard_copy);
    find_hint(WIN_CLIPBOARD_HISTORY,T_hint_remove_item);
    hover_at(restore,true,true);
    hover_at(restore,false,true);
    assert(!window_get(WIN_CLIPBOARD_HISTORY)->open);
    clipboard_history_enable(false);
    clipboard_clear();

    window_open(WIN_OTA);
    draw();
    struct ControlRect retry=find_hint(WIN_OTA,T_ota_retry);
    assert(retry.w==40 && retry.h==36);
    window_close(WIN_OTA);

    window_open(WIN_HARDWARE);
    draw();
    struct ControlRect report=find_hint(WIN_HARDWARE,T_hardware_export_all);
    struct ControlRect refresh=find_hint(WIN_HARDWARE,T_hardware_refresh);
    assert(report.w==refresh.w && report.x+report.w<refresh.x);
    window_close(WIN_HARDWARE);

    linux_open_panel(WIN_WIFI);
    draw();
    struct ControlRect wifi=find_hint(WIN_WIFI,T_net_wifi_setup);
    assert(wifi.w==40);
    hover_at(wifi,true,true);
    hover_at(wifi,false,true);
    draw();
    struct ControlRect overview=find_hint(WIN_WIFI,T_net_status);
    assert(overview.x==wifi.x && overview.y==wifi.y && overview.w==wifi.w);
    hover_at(overview,true,true);
    hover_at(overview,false,true);
    draw();
    find_hint(WIN_WIFI,T_wifi_saved);
    struct ControlRect diagnostics=find_hint(WIN_WIFI,T_net_diagnostics);
    assert(diagnostics.w==40 && diagnostics.h==36);
    hover_at(diagnostics,true,false);
    hover_at(diagnostics,false,false);
    assert(linux_network_name_editor());
    draw();
    struct ControlRect network_back=find_hint(WIN_WIFI,T_back);
    hover_at(network_back,true,false);
    hover_at(network_back,false,false);
    draw();
    find_hint(WIN_WIFI,T_net_diagnostics);
    window_close(WIN_WIFI);

    window_open(WIN_INSTALL);
    draw();
    struct ControlRect language=find_hint(WIN_INSTALL,T_sys_language);
    assert(language.w==40 && language.h==36);
    hover_at(language,true,true);
    hover_at(language,false,true);
    assert(window_focus()==WIN_LANGUAGE);
    window_close(WIN_LANGUAGE);
    window_close(WIN_INSTALL);

    window_open(WIN_PROVIDER);
    draw();
    const struct Window *provider=window_get(WIN_PROVIDER);
    struct ControlRect first_provider={provider->x+34,provider->y+36+89,40,32};
    hover_at(first_provider,true,true);
    hover_at(first_provider,false,true);
    draw();
    struct ControlRect back=find_hint(WIN_PROVIDER,T_provider_back);
    assert(back.w==40 && back.h==36);
    hover_at(back,true,true);
    hover_at(back,false,true);
    draw();
    assert(window_get(WIN_PROVIDER)->open);
    window_close(WIN_PROVIDER);

    const char checksum[]="0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
    char summary[104];
    snprintf(summary,sizeof summary,"fixture\t1\t1\t%s",checksum);
    char body[]="fixture.aosapp\nFixture\n測試套件\nテスト\n테스트\n{}";
    assert(app_review_offer(summary,body));
    draw();
    struct ControlRect hash=find_hint(WIN_APP_REVIEW,T_files_checksum_copy);
    assert(hash.w==40 && hash.h==36);
    hover_at(hash,true,true);
    hover_at(hash,false,true);
    char pasted[CLIPBOARD_CAPACITY];
    assert(clipboard_paste(pasted) && !strcmp(pasted,checksum));
    clipboard_clear();
    window_close(WIN_APP_REVIEW);

    linux_open_panel(WIN_DISPLAY);
    draw();
    const unsigned display_tools[]={T_screen_off,T_display_color_filters,T_screen_idle_settings,T_display_magnifier};
    for (unsigned i=0; i<sizeof display_tools/sizeof *display_tools; ++i) {
        struct ControlRect action=find_hint(WIN_DISPLAY,display_tools[i]);
        assert(action.w==44 && action.h==44);
        hover_at(action,false,true);
        assert(hovered_control().title==display_tools[i]);
    }
    window_close(WIN_DISPLAY);

    window_open(WIN_POWER);
    draw();
    struct ControlRect health=find_hint(WIN_POWER,T_battery_health);
    assert(health.w==40 && health.h==36);
    hover_at(health,false,true);
    assert(hovered_control().title==T_battery_health);
    hover_at(health,true,false);
    hover_at(health,false,false);
    assert(window_focus()==WIN_MONITOR);
    window_close(WIN_MONITOR);
    on_key(KEY_ENTER,true);
    on_key(KEY_ENTER,false);
    assert(window_focus()==WIN_MONITOR);
    window_close(WIN_MONITOR);
    window_close(WIN_POWER);

    window_open(WIN_DEVELOPMENT);
    draw();
    struct ControlRect compilers=find_hint(WIN_DEVELOPMENT,T_dev_toolchain);
    struct ControlRect samples=find_hint(WIN_DEVELOPMENT,T_dev_samples);
    assert(compilers.w==40 && samples.w==40 && compilers.x+compilers.w<samples.x);
    unsigned enabled=linux_display_pixel(compilers.x+8,compilers.y+5+LINUX_STATUS_HEIGHT);
    unsigned disabled=linux_display_pixel(samples.x+8,samples.y+5+LINUX_STATUS_HEIGHT);
    assert(enabled!=disabled);
    hover_at(samples,true,false);
    hover_at(samples,false,false);
    draw();
    assert(linux_display_pixel(samples.x+8,samples.y+5+LINUX_STATUS_HEIGHT)==enabled);
    assert(linux_display_pixel(compilers.x+8,compilers.y+5+LINUX_STATUS_HEIGHT)==disabled);
    hover_at(compilers,true,true);
    hover_at(compilers,false,true);
    draw();
    assert(linux_display_pixel(compilers.x+8,compilers.y+5+LINUX_STATUS_HEIGHT)==enabled);
    window_close(WIN_DEVELOPMENT);
}
int main(int argc,char **argv) {
    assert(argc==4);
    assert(linux_font_load(argv[1])>=2);
    display=&panel; canvas=desktop_pixels=buffer+W*LINUX_STATUS_HEIGHT; width=W; height=H; lang=1;
    windows_size(width,height);
    set_status("ready");
    linux_surface_draw(W,H);
    window_close(WIN_WIFI);
    if (getenv("AOS_DESKTOP_TOOLBAR_SMOKE")) {
        on_frame('@',"advanced");
        check_toolbar_hints();
        puts("桌面工具列的圖示、提示、滑鼠操作與視窗遮擋通過。");
        return 0;
    }
    assert(home_ribbon() && home_animating());
    assert(home_button_x(HOME_MIC)>width/2 && home_button_x(HOME_SETTINGS)>home_button_x(HOME_MIC));
    assert(home_glow_y()+home_glow_span()*VOICE_RIBBON_HEIGHT/240<home_ribbon_bottom());
    orb_seed=1234;
    orb_sample=1030;
    on_frame(';',"1800000");
    on_frame('(',"幫我整理出門清單");
    on_frame('_',"鑰匙、手機、錢包。\n出門前確認門窗已關好。");
    on_frame(HOME_PLAYBACK,"playing");
    assert(home_can_play());
    home_draw();
    home_icon(HOME_SETTINGS);
    if (getenv("AOS_HOME_APPEARANCE_SCREENSHOT")) snapshot(getenv("AOS_HOME_APPEARANCE_SCREENSHOT"));
    online=true;
    on_mouse(home_button_x(HOME_SPEAKER)+20-mx,home_icon_y(HOME_SPEAKER)+20-my,true);
    assert(outgoing_kind==HOME_PLAYBACK && !strcmp(outgoing_answer,"stop"));
    on_mouse(0,0,false);
    on_frame(HOME_PLAYBACK,"idle");
    on_mouse(0,0,true);
    assert(outgoing_kind==HOME_PLAYBACK && !strcmp(outgoing_answer,"replay"));
    on_mouse(0,0,false);
    on_key(KEY_LEFT_ALT,true);
    on_key(KEY_F10,true);
    on_key(KEY_F10,false);
    on_key(KEY_LEFT_ALT,false);
    assert(mode_menu && mode_choice==MODE_COUNT);
    on_key(KEY_DOWN,true);
    on_key(KEY_ENTER,true);
    assert(home_appearance==HOME_LARGE_TEXT && !mode_menu && !home_animating() && home_reading());
    assert(outgoing_kind==HOME_APPEARANCE && !strcmp(outgoing_answer,"large-text"));
    on_frame(HOME_APPEARANCE,"classic-orb");
    assert(home_classic() && !mode_menu && home_animating() && home_reading());
    on_mouse(home_button_x(HOME_SETTINGS)+21-mx,home_button_y()+21-my,true);
    assert(mode_menu);
    on_mouse(0,0,false);
    on_mouse(home_menu_x()+20-mx,home_menu_row(MODE_COUNT)+12-my,true);
    assert(home_ribbon() && !mode_menu && home_reading());
    assert(outgoing_kind==HOME_APPEARANCE && !strcmp(outgoing_answer,"light-ribbon"));
    on_mouse(0,0,false);
    on_mouse(home_button_x(HOME_SETTINGS)+21-mx,home_button_y()+21-my,true);
    assert(mode_menu);
    on_mouse(0,0,false);
    on_mouse(home_menu_x()+20-mx,home_menu_row(HOME_DESKTOP)+12-my,true);
    assert(outgoing_kind=='@' && !strcmp(outgoing_answer,"desktop"));
    on_mouse(0,0,false);
    on_frame('@',"desktop");
    assert(desktop_mode()==HOME_DESKTOP && !home_visible());
    on_frame('@',"simple");
    assert(desktop_simple() && home_reading());
    if (getenv("AOS_HOME_MODES_SMOKE")) {
        puts("語音對話的外觀選單與桌面模式切換通過，臨時對話保留。");
        return 0;
    }
    on_frame(';',"1800000");
    on_frame('(',"請告訴我，這台平板如何在沒有網路時朗讀繁體中文？");
    on_frame('_',"## 離線語音如何運作\n\n系統使用台灣華語朗讀。你可以在右上角的語音設定中調整語速。\n\n");
    char paragraph[300];
    size_t bytes=0;
    for(int i=1;i<=240;i++){
        snprintf(paragraph,sizeof paragraph,"%d. 觸控測試：在文字區向上滑可以繼續閱讀，往下滑能回到前文。\n",i);
        on_frame(')',paragraph); bytes+=strlen(paragraph);
    }
    const char *ending="最後一行：台灣華語播報測試完成。";
    on_frame(')',ending);
    assert(bytes>16384 && response.last!=response.first && strstr(response.last->text,ending));
    home_draw(); snapshot(argv[2]);
    int lo=home_read_top()+14,hi=home_icon_y(HOME_SPEAKER)-4;
    assert(hi-lo>=100 && response_scroll_max>1000);
    on_mouse(W/2-mx,hi-15-my,true);
    on_mouse(0,-180,true);
    on_mouse(0,0,false);
    home_draw();
    assert(response_scroll==180);
    linux_window_scroll(W/2,hi-15,1);
    assert(response_scroll==216);
    for(int i=0;i<1000 && response_scroll<response_scroll_max;i++) on_key(KEY_PAGEDOWN,true);
    home_draw();
    int old=response_scroll;
    assert(old>1000 && old==response_scroll_max);
    on_key(KEY_PAGEDOWN,true); home_draw(); assert(response_scroll==old);
    snapshot(argv[3]);
    online=true;
    on_frame(ANSWER_CONTROL,"41");
    on_mouse(home_button_x(HOME_MIC)+20-mx,home_button_y()+20-my,true);
    assert(outgoing_kind==ANSWER_CONTROL && !strcmp(outgoing_answer,"41"));
    on_mouse(0,0,false);
    on_mouse(home_clear_x()+20-mx,home_clear_y()+22-my,true);
    assert(!home_reading() && clearing_temporary);
    assert(outgoing_kind==';' && !*outgoing_answer);
    on_mouse(0,0,false);
    on_frame(';',"1000"); on_frame('_',"已清除的舊回答");
    assert(!home_reading());
    on_frame(';',""); assert(!clearing_temporary);assert(!response.first && !response.last && !*heard);
    on_frame('C',"test");
    on_frame('a',"之前的回答");
    on_frame('D',"尚未完成的回答");
    assert(count==2 && stream && history[1].reply.first);
    on_frame(0x1d,"");
    assert(count==2 && stream && !history[1].reply.first);
    on_frame('D',"修正後的回答");
    on_frame('E',"");
    on_frame(0x1d,"");
    assert(strstr(history[0].reply.first->text,"之前的回答"));
    assert(strstr(history[1].reply.first->text,"修正後的回答"));
    on_frame('@',"advanced");
    copy(draft,sizeof draft,"應保留的草稿");
    on_frame(ANSWER_CONTROL,"42");
    on_mouse(width-28-mx,height-26-my,true);
    assert(outgoing_kind==ANSWER_CONTROL && !strcmp(outgoing_answer,"42"));
    on_mouse(0,0,false);
    outgoing_kind=0;
    on_key(KEY_ESCAPE,true);
    assert(outgoing_kind==ANSWER_CONTROL && !strcmp(outgoing_answer,"42"));
    on_frame(ANSWER_CONTROL,"");
    on_frame('S',"reply_stopped");
    on_frame('P',"0");
    outgoing_kind=0;
    on_key(KEY_ESCAPE,true);
    assert(outgoing_kind==0 && status_id==T_reply_stopped && !busy && !strcmp(draft,"應保留的草稿"));
    check_toolbar_hints();
    check_secondary_shortcuts();
    check_window_hints();
    check_status_hints();
    check_modal_and_restoration_hints();
    check_overlay_hints();
    check_window_switcher_hint();
    check_screenshot_overlay_hints();
    check_hint_capacity();
    check_window_sizes();
    puts("流光字幕預設、三種外觀切換、保留回答及停止朗讀與重播訊號通過");
    puts("繁中回覆超過 16 KiB，可觸控和滾輪捲動、翻頁到底、保留結尾與到期清除");
    puts("簡易模式與桌面模式可送出當前回覆的停止訊號，桌面保留草稿");
    puts("快捷圖示、視窗標題提示、滑鼠離開與視窗遮擋通過");
    puts("狀態列四語提示、檔案選擇器、最小化還原及大量控制項提示通過");
    puts("開發工具分頁、螢幕鍵盤剪貼簿快捷列與通知橫幅的提示和操作通過");
    return 0;
}
