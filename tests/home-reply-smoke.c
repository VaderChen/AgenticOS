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
    puts("流光字幕預設、三種外觀切換、保留回答及停止朗讀與重播訊號通過");
    puts("繁中回覆超過 16 KiB，可觸控和滾輪捲動、翻頁到底、保留結尾與到期清除");
    puts("簡易模式與桌面模式可送出當前回覆的停止訊號，桌面保留草稿");
    return 0;
}
