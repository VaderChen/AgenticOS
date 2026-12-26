/* 從實體按鍵入口驗證桌面組字及螢幕鍵盤共用的候選狀態。 */
// 在終端輸入邊界記錄文字及原始按鍵，避免啟動或登入外部服務。
#define terminal_agent_text ime_test_text
#define terminal_agent_key ime_test_key
#define terminal_agent_cursor ime_test_cursor
#include "window_occlusion_raster.c"
#undef terminal_agent_text
#undef terminal_agent_key
#undef terminal_agent_cursor
#include <stdio.h>
#include "../linux/input/keyboard.h"
static char written[128];
static unsigned raw_enters;
static int terminal_row;
void ime_test_text(const char *text,bool paste) {
    assert(!paste);
    append(written,sizeof written,text);
}
void ime_test_key(unsigned key,bool shift,bool control,bool alt) {
    assert(!shift && !control && !alt && key==KEY_ENTER);
    ++raw_enters;
}
bool ime_test_cursor(int *x,int *y,int *cell) {
    *x=20;
    *y=terminal_row;
    *cell=20;
    return true;
}
static void stroke(unsigned key) {
    on_key(key,true);
    on_key(key,false);
}
static void enter_keys(const char *keys) {
    const char layout[]="  1234567890-=  qwertyuiop[]  asdfghjkl;'   zxcvbnm,./";
    for (; *keys; keys++) {
        const char *p=strchr(layout,*keys);
        assert(p);
        stroke(*keys==' ' ? KEY_SPACE : (unsigned)(p-layout));
    }
}
static void begin_method(unsigned method) {
    reset_ime(method);
    draft[0]=0;
    assert(desktop_clipboard_editor()==draft);
}
int main(int argc,char **argv) {
    if (argc>1) assert(linux_font_load(argv[1])>=2);
    static uint32_t pixels[1024*640];
    windows_size(1024,640-LINUX_STATUS_HEIGHT);
    occlusion_begin(pixels,1024,640);
    home_mode=HOME_AGENT;
    draft_focused=true;
    begin_method(IME_ABC);
    strcpy(draft,"給我🖥資訊");
    stroke(KEY_LEFT);
    stroke(KEY_LEFT);
    stroke(KEY_BACKSPACE);
    enter_keys("gpu");
    desktop_clipboard_paste("的");
    assert(!strcmp(draft,"給我gpu的資訊"));
    stroke(KEY_HOME);
    stroke(KEY_RIGHT);
    stroke(KEY_DELETE);
    stroke(KEY_END);
    enter_keys("a");
    assert(!strcmp(draft,"給gpu的資訊a"));
    begin_method(IME_ABC);
    enter_keys("abc");
    assert(!strcmp(draft,"abc") && !*composing);
    begin_method(IME_SMART_ZHUYIN);
    enter_keys("su3cl3");
    on_key(KEY_LEFT_SHIFT,true);
    enter_keys("1a/");
    on_key(KEY_LEFT_SHIFT,false);
    on_key(KEY_RIGHT_CTRL,true);
    enter_keys(",.[]");
    on_key(KEY_RIGHT_CTRL,false);
    assert(!strcmp(draft,"你好！A？，。「」") && !*composing);
    begin_method(IME_SMART_ZHUYIN);
    enter_keys("su3cl3");
    assert(!strcmp(smart_zhuyin_preview,"你好"));
    stroke(KEY_DOWN);
    assert(choice_count>1 && !smart_choice && !strcmp(smart_zhuyin_preview,"你好"));
    stroke(KEY_DOWN);
    assert(choice_count>1 && smart_choice==1 && !*draft);
    assert(strncmp(smart_zhuyin_preview,"你",3)==0 && strcmp(smart_zhuyin_preview,"你好"));
    char selected[192]="",label[192]="";
    desktop_input_preview(label,sizeof label);
    assert(!strcmp(label,smart_zhuyin_preview));
    strcpy(selected,smart_zhuyin_preview);
    stroke(KEY_UP);
    assert(!strcmp(smart_zhuyin_preview,"你好"));
    stroke(KEY_UP);
    assert(smart_choice==choice_count-1);
    stroke(KEY_DOWN);
    stroke(KEY_DOWN);
    stroke(KEY_ENTER);
    assert(!choice_count && *composing && smart_edit.locked[smart_start()] && !*draft);
    stroke(KEY_ENTER);
    assert(!strcmp(draft,selected) && !desktop_input_composing());
    begin_method(IME_SMART_ZHUYIN);
    enter_keys("su3");
    stroke(KEY_DOWN);
    stroke(KEY_ESCAPE);
    assert(!choice_count && !strcmp(smart_zhuyin_preview,"你"));
    stroke(KEY_ESCAPE);
    assert(!*composing && !*draft);
    enter_keys("su3");
    stroke(KEY_DOWN);
    stroke(KEY_BACKSPACE);
    assert(!choice_count && !strcmp(composing,"su"));
    stroke(KEY_3);
    stroke(KEY_DOWN);
    stroke(KEY_1);
    assert(!choice_count && !*draft && *composing);
    stroke(KEY_ENTER);
    assert(!strcmp(draft,"你"));
    begin_method(IME_SMART_ZHUYIN);
    enter_keys("up6c;6");
    assert(!strcmp(smart_zhuyin_preview,"銀行"));
    stroke(KEY_DOWN);
    stroke(KEY_DOWN);
    assert(!strncmp(smart_zhuyin_preview,"銀",3));
    stroke(KEY_UP);
    stroke(KEY_SPACE);
    assert(!strcmp(draft,"銀行"));
    begin_method(IME_SMART_ZHUYIN);
    enter_keys("su3");
    stroke(KEY_DOWN);
    stroke(KEY_DOWN);
    strcpy(selected,smart_zhuyin_preview);
    enter_keys("cl3");
    assert(!*draft && !strcmp(composing,"su3cl3"));
    stroke(KEY_ENTER);
    strcat(selected,"好");
    assert(!strcmp(draft,selected));
    // 左右移動只影響組字。換掉第一字、插入新音節及刪除後仍保留尾字。
    begin_method(IME_SMART_ZHUYIN);
    strcpy(draft,"已送出的文字");
    enter_keys("su3cl3");
    stroke(KEY_LEFT);
    assert(smart_edit.cursor==3);
    label[0]=0;
    desktop_input_preview(label,sizeof label);
    assert(!strcmp(label,"你│好"));
    stroke(KEY_DOWN);
    assert(choices[0]==0x4f60);
    stroke(KEY_DOWN);
    strcpy(selected,smart_zhuyin_preview);
    assert(strcmp(selected,"你好") && strstr(selected,"好"));
    stroke(KEY_RIGHT);
    assert(!choice_count && smart_edit.cursor==6 && !strcmp(smart_zhuyin_preview,selected));
    stroke(KEY_RIGHT);
    assert(smart_edit.cursor==6);
    stroke(KEY_LEFT);
    enter_keys("su");
    assert(strstr(smart_zhuyin_preview,"ㄋㄧ好"));
    stroke(KEY_3);
    assert(strstr(smart_zhuyin_preview,"你好"));
    stroke(KEY_LEFT);
    stroke(KEY_DELETE);
    assert(!strcmp(smart_zhuyin_preview,selected));
    stroke(KEY_HOME);
    stroke(KEY_LEFT);
    stroke(KEY_BACKSPACE);
    assert(!smart_edit.cursor && !strcmp(draft,"已送出的文字"));
    stroke(KEY_DOWN);
    assert(choices[0]==smart_edit.locked[0]);
    stroke(KEY_END);
    stroke(KEY_DELETE);
    assert(!choice_count && !strcmp(smart_zhuyin_preview,selected));
    stroke(KEY_ENTER);
    assert(!strncmp(draft,"已送出的文字",strlen("已送出的文字")) && !strcmp(draft+strlen("已送出的文字"),selected));

    begin_method(IME_SMART_ZHUYIN);
    for(int i=0;i<15;i++) enter_keys("su3");
    enter_keys("su");
    stroke(KEY_LEFT);
    assert(length(composing)==IME_CODE_MAX && smart_edit.cursor==45);
    stroke(KEY_DELETE);
    stroke(KEY_END);
    stroke(KEY_ENTER);

    begin_method(IME_SMART_ZHUYIN);
    enter_keys("su3cl3");
    stroke(KEY_LEFT);
    stroke(KEY_BACKSPACE);
    assert(!strcmp(smart_zhuyin_preview,"ㄋㄧ好"));
    stroke(KEY_3);
    assert(!strcmp(smart_zhuyin_preview,"你好"));
    stroke(KEY_HOME);
    stroke(KEY_DELETE);
    assert(!strcmp(smart_zhuyin_preview,"好"));
    enter_keys("su3");
    stroke(KEY_ENTER);
    assert(!strcmp(draft,"你好"));
    begin_method(IME_SMART_ZHUYIN);
    enter_keys("g4");
    assert(desktop_more_candidates());
    assert(keyboard_tap(948,12,1024,KEYBOARD_HEIGHT,NULL,NULL));
    assert(choice_count>5 && !choice_page);
    stroke(KEY_TAB);
    assert(choice_page==7 && desktop_candidate_index()==0);
    desktop_keyboard_candidate(0,selected,sizeof selected);
    unsigned count=desktop_keyboard_candidates();
    assert(keyboard_tap(490-37*(int)count+36,12,1024,KEYBOARD_HEIGHT,NULL,NULL));
    assert(smart_edit.locked[smart_start()] && !*draft);
    stroke(KEY_ENTER);
    assert(!strcmp(draft,selected));
    // 320 像素窄鍵盤，翻頁停在邊界，取消分兩階段。
    begin_method(IME_SMART_ZHUYIN);
    enter_keys("g4");
    assert(keyboard_tap(254,12,320,KEYBOARD_HEIGHT,NULL,NULL));
    assert(choice_count>5 && !choice_page);
    assert(keyboard_tap(27,12,320,KEYBOARD_HEIGHT,NULL,NULL));
    assert(!choice_page && desktop_candidate_index()==0);
    assert(keyboard_tap(254,12,320,KEYBOARD_HEIGHT,NULL,NULL));
    assert(choice_page==7);
    assert(keyboard_tap(27,12,320,KEYBOARD_HEIGHT,NULL,NULL));
    assert(!choice_page);
    assert(keyboard_tap(290,12,320,KEYBOARD_HEIGHT,NULL,NULL));
    assert(!choice_count && !strcmp(composing,"g4"));
    assert(keyboard_tap(290,12,320,KEYBOARD_HEIGHT,NULL,NULL));
    assert(!*composing && !*draft);
    begin_method(IME_SMART_ZHUYIN);
    enter_keys("g4");
    stroke(KEY_UP);
    assert(choice_count>7 && !smart_choice);
    stroke(KEY_UP);
    assert(smart_choice==choice_count-1);
    stroke(KEY_PAGEDOWN);
    assert(smart_choice==choice_count-1);
    stroke(KEY_DOWN);
    assert(!smart_choice);
    stroke(KEY_PAGEDOWN);
    assert(choice_page==7);
    on_key(KEY_LEFT_SHIFT,true);
    stroke(KEY_TAB);
    on_key(KEY_LEFT_SHIFT,false);
    assert(!choice_page && ime==IME_SMART_ZHUYIN);
    stroke(KEY_0);
    stroke(KEY_8);
    assert(choice_count>7 && !smart_choice && !*draft);
    desktop_keyboard_candidate(6,selected,sizeof selected);
    stroke(KEY_7);
    assert(!choice_count && !*draft && !strcmp(smart_zhuyin_preview,selected));
    stroke(KEY_DOWN);
    stroke(KEY_DOWN);
    stroke(KEY_ESCAPE);
    assert(!choice_count && !strcmp(smart_zhuyin_preview,selected));
    stroke(KEY_ENTER);
    assert(!strcmp(draft,selected));

    begin_method(IME_SMART_ZHUYIN);
    enter_keys("g4");
    stroke(KEY_DOWN);
    caret_drawn=true;
    caret_last_x=width-8;
    caret_last_y=height-32;
    struct SmartPanel panel=smart_panel();
    struct ControlRect b=panel.box;
    assert(panel.rows==7 && b.x+b.w<=width && b.y+b.h<caret_last_y);
    caret_last_x=0;
    caret_last_y=5;
    panel=smart_panel();
    b=panel.box;
    assert(b.x==COMPOSITION_GAP && b.y>caret_last_y && b.y+b.h<height);
    assert(!smart_panel_hit(b.x-1,b.y+6,true));
    assert(smart_panel_hit(b.x+b.w-15,b.y+b.h-15,true) && choice_page==7);
    assert(smart_panel_hit(b.x+14,b.y+smart_panel().box.h-15,true) && !choice_page);
    stroke(KEY_DOWN);
    desktop_keyboard_candidate(1,selected,sizeof selected);
    if (argc>1) {
        draw_smart_panel();
        if (argc>2) {
            FILE *file=fopen(argv[2],"wb");
            assert(file);
            fprintf(file,"P6\n%d %d\n255\n",b.w+12,b.h+12);
            for (int y=b.y-6;y<b.y+b.h+6;y++) for (int x=b.x-6;x<b.x+b.w+6;x++) {
                uint32_t pixel=canvas[y*width+x];
                fputc(pixel>>16,file);
                fputc(pixel>>8,file);
                fputc(pixel,file);
            }
            assert(!fclose(file));
        }
    }
    assert(smart_panel_hit(b.x+45,b.y+5+panel.step+3,true));
    assert(!smart_panel().rows && !*draft && smart_edit.locked[smart_start()]);
    stroke(KEY_ENTER);
    assert(!strcmp(draft,selected));
    caret_drawn=false;
    for(unsigned m=IME_CANGJIE;m<=IME_ZHUYIN;m++) {
        begin_method(m);
        enter_keys(m==IME_CANGJIE?"za":"g4");
        assert(choice_count>5);
        stroke(KEY_DOWN);
        assert(desktop_candidate_index()==1 && !choice_page && smart_panel().rows);
        desktop_keyboard_candidate(1,selected,sizeof selected);
        stroke(KEY_ENTER);
        assert(!strcmp(draft,selected));
        begin_method(m);
        enter_keys(m==IME_CANGJIE?"za":"g4");
        stroke(KEY_DOWN);
        stroke(KEY_UP);
        assert(choice_page==0);
        stroke(KEY_TAB);
        desktop_keyboard_candidate(0,selected,sizeof selected);
        stroke(KEY_1);
        assert(!strcmp(draft,selected));
    }
    begin_method(IME_ZHUYIN);
    enter_keys("g");
    stroke(KEY_DOWN);
    desktop_keyboard_candidate(0,selected,sizeof selected);
    stroke(KEY_1);
    assert(*selected && !strcmp(draft,selected));
    begin_method(IME_JAPANESE);
    enter_keys("ka");
    stroke(KEY_TAB);
    stroke(KEY_ENTER);
    assert(!strcmp(draft,"カ"));
    begin_method(IME_JAPANESE);
    enter_keys("ka");
    assert(!strcmp(desktop_kana_target(),"ア"));
    assert(keyboard_tap(254,12,320,KEYBOARD_HEIGHT,NULL,NULL));
    assert(!strcmp(desktop_kana_target(),"あ"));
    assert(keyboard_tap(111,12,320,KEYBOARD_HEIGHT,NULL,NULL));
    assert(!strcmp(draft,"カ") && !*composing);
    begin_method(IME_KOREAN);
    enter_keys("han");
    stroke(KEY_ENTER);
    assert(!strcmp(draft,"한"));
    for(unsigned m=IME_CANGJIE;m<=IME_KOREAN;m++) {
        begin_method(m);
        strcpy(draft,"abc");
        enter_keys(m==IME_CANGJIE ? "za" : m==IME_ZHUYIN ? "su" : m==IME_JAPANESE ? "kana" : "hangu");
        stroke(KEY_LEFT);
        label[0]=0;
        desktop_input_preview(label,sizeof label);
        assert(strstr(label,"│") && !strcmp(draft,"abc"));
        struct ControlRect bounds={20,30,580,250};
        struct ControlRect popup=composition_window(70,90,20,bounds,false);
        assert(popup.x==70+COMPOSITION_GAP && popup.y+popup.h/2==100);
        popup=composition_window(590,275,20,bounds,false);
        assert(popup.x+popup.w==590-COMPOSITION_GAP && popup.y+popup.h<=280);
        stroke(KEY_DELETE);
        assert(!strcmp(composing,m==IME_CANGJIE ? "z" : m==IME_ZHUYIN ? "s" : m==IME_JAPANESE ? "ka" : "han"));
        stroke(KEY_HOME);
        stroke(KEY_LEFT);
        assert(!smart_edit.cursor && !strcmp(draft,"abc"));
        stroke(KEY_END);
        assert(smart_edit.cursor==length(composing));
    }
    for(unsigned m=1;m<=IME_SMART_ZHUYIN;m++) {
        begin_method(m);
        enter_keys("a");
        stroke(KEY_BACKSPACE);
        assert(!*draft && !*composing);
        enter_keys("a");
        stroke(KEY_ESCAPE);
        assert(!*draft && !*composing);
        enter_keys("a");
        reset_ime(IME_ABC);
        assert(!*composing && !desktop_keyboard_candidates());
    }
    strcpy(agent_provider,"codex");
    assert(agent_focused());
    reset_ime(IME_SMART_ZHUYIN);
    enter_keys("su3cl3");
    stroke(KEY_LEFT);
    stroke(KEY_DOWN);
    assert(choices[0]==0x4f60 && !*written && !raw_enters);
    stroke(KEY_2);
    strcpy(selected,smart_zhuyin_preview);
    stroke(KEY_RIGHT);
    stroke(KEY_LEFT);
    assert(!strcmp(selected,smart_zhuyin_preview) && !*written && !raw_enters);
    stroke(KEY_ENTER);
    assert(!strcmp(written,selected) && !raw_enters);
    written[0]=0;
    enter_keys("g4");
    stroke(KEY_DOWN);
    struct DockWorkspace area=desktop_chat_workspace(width,height);
    struct SmartPanel agent_panel=smart_panel();
    assert(agent_panel.rows==7 && agent_panel.box.x==area.x+20+COMPOSITION_GAP);
    assert(agent_panel.box.y>=area.y+AGENT_BAR+4+COMPOSITION_HEIGHT);
    terminal_row=area.h-AGENT_BAR-30;
    agent_panel=smart_panel();
    b=agent_panel.box;
    assert(b.y+b.h<=area.y+AGENT_BAR+terminal_row-10);
    pointer_x=b.x+20;
    pointer_y=b.y+12+LINUX_STATUS_HEIGHT;
    linux_pointer_wheel(-1);
    assert(choice_page==7);
    linux_pointer_wheel(1);
    assert(!choice_page);
    stroke(KEY_DOWN);
    strcpy(selected,smart_zhuyin_preview);
    stroke(KEY_ENTER);
    assert(!choice_count && !*written && !raw_enters);
    stroke(KEY_ENTER);
    assert(!strcmp(written,selected) && !raw_enters);
    stroke(KEY_ENTER);
    assert(raw_enters==1);
    *agent_provider=0;
    text_editor_show();
    assert(window_focus()==WIN_TEXT_EDITOR && text_editor_editing());
    reset_ime(IME_SMART_ZHUYIN);
    enter_keys("su3cl3");
    stroke(KEY_DOWN);
    stroke(KEY_DOWN);
    assert(desktop_input_composing() && smart_choice==1);
    stroke(KEY_UP);
    stroke(KEY_LEFT);
    assert(smart_edit.cursor==3 && !choice_count);
    stroke(KEY_RIGHT);
    stroke(KEY_DOWN);
    stroke(KEY_DOWN);
    stroke(KEY_UP);
    stroke(KEY_ENTER);
    assert(desktop_input_composing() && !choice_count);
    stroke(KEY_ENTER);
    char position[TEXT_EDITOR_POSITION_REPLY];
    assert(text_editor_position_reply(position,sizeof position,3));
    assert(strstr(position,"\t1\t6\t0\t0\t"));
    reset_ime(IME_JAPANESE);
    enter_keys("ka");
    stroke(KEY_TAB);
    assert(desktop_input_composing() && use_katakana);
    stroke(KEY_ENTER);
    assert(text_editor_position_reply(position,sizeof position,3));
    assert(strstr(position,"\t1\t9\t0\t0\t"));
    stroke(KEY_ENTER);
    assert(text_editor_position_reply(position,sizeof position,3));
    assert(strstr(position,"\t2\t10\t0\t0\t"));
    puts("六種輸入法、上下選字、循環、翻頁、觸控候選、退格、取消及文字編輯器通過");
}
