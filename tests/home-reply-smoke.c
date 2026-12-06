/* 使用正式桌面、字型、觸控事件與排版，於獨立畫布驗證長回覆。 */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>
#include <string.h>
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
    assert(!"缺少快捷操作提示");
    return (struct ControlRect){0};
}
static void hover_at(struct ControlRect target,bool down,bool mouse) {
    linux_pointer(target.x+target.w/2,target.y+target.h/2+LINUX_STATUS_HEIGHT,down,mouse);
}
static void check_visible_window_hints(enum WinId id) {
    const struct Window *tool=window_get(id);
    for (size_t i=0; i<control_hint_count; ++i) {
        if (control_hints[i].owner!=id) continue;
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
                find_hint(id,T_window_close);
                window_close(id);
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
static void check_toolbar_hints(void) {
    const unsigned titles[] = {T_conversation,T_apps,T_console,T_tool_log_title};
    const enum WinId tools[] = {WIN_NONE,WIN_APPS,WIN_CONSOLE,WIN_TOOL_LOG};
    draw();
    for (unsigned i=0; i<sizeof titles/sizeof *titles; ++i) {
        struct ControlRect target=find_hint(WIN_NONE,titles[i]);
        assert(target.w==40 && target.h==38);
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
int main(int argc,char **argv) {
    assert(argc==4);
    assert(linux_font_load(argv[1])>=2);
    display=&panel; canvas=desktop_pixels=buffer+W*LINUX_STATUS_HEIGHT; width=W; height=H; lang=1;
    windows_size(width,height);
    set_status("ready");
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
    assert(mode_menu && mode_choice==2);
    on_key(KEY_DOWN,true);
    on_key(KEY_ENTER,true);
    assert(home_appearance==HOME_LARGE_TEXT && !mode_menu && !home_animating() && home_reading());
    assert(outgoing_kind==HOME_APPEARANCE && !strcmp(outgoing_answer,"large-text"));
    on_frame(HOME_APPEARANCE,"classic-orb");
    assert(home_classic() && !mode_menu && home_animating() && home_reading());
    on_mouse(home_button_x(HOME_SETTINGS)+21-mx,home_button_y()+21-my,true);
    assert(mode_menu);
    on_mouse(0,0,false);
    on_mouse(home_menu_x()+20-mx,home_menu_row(2)+12-my,true);
    assert(home_ribbon() && !mode_menu && home_reading());
    assert(outgoing_kind==HOME_APPEARANCE && !strcmp(outgoing_answer,"light-ribbon"));
    on_mouse(0,0,false);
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
    check_window_hints();
    check_status_hints();
    check_modal_and_restoration_hints();
    check_hint_capacity();
    check_window_sizes();
    puts("流光字幕預設、三種外觀切換、保留回答及停止朗讀與重播訊號通過");
    puts("繁中回覆超過 16 KiB，可觸控和滾輪捲動、翻頁到底、保留結尾與到期清除");
    puts("簡易模式與桌面模式可送出當前回覆的停止訊號，桌面保留草稿");
    puts("快捷圖示、視窗標題提示、滑鼠離開與視窗遮擋通過");
    puts("狀態列四語提示、檔案選擇器、最小化還原及大量控制項提示通過");
    return 0;
}
