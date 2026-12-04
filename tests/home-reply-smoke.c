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
enum { W=960,H=572 };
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
    fprintf(out,"P6\n%d %d\n255\n",W,H);
    for (int i=0;i<W*H;i++) {
        unsigned v=canvas[i];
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
    int lo=home_read_top()+12,hi=home_read_bottom()-12;
    assert(hi-lo>320);
    on_mouse(W/2-mx,hi-15-my,true);
    on_mouse(0,-180,true);
    on_mouse(0,0,false);
    home_draw();
    assert(response_scroll==180);
    for(int i=0;i<100;i++) on_key(KEY_PAGEDOWN,true);
    home_draw();
    int old=response_scroll;
    assert(old>1000);
    on_key(KEY_PAGEDOWN,true); home_draw(); assert(response_scroll==old);
    snapshot(argv[3]);
    online=true;
    on_frame(ANSWER_CONTROL,"41");
    on_mouse(home_button_x(true)+20-mx,height-HOME_PAD-20-my,true);
    assert(outgoing_kind==ANSWER_CONTROL && !strcmp(outgoing_answer,"41"));
    on_mouse(0,0,false);
    on_mouse(home_clear_x()+20-mx,home_read_top()+22-my,true);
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
    puts("繁中回覆超過 16 KiB，可觸控捲動、翻頁到底、保留結尾與到期清除");
    puts("簡易模式與桌面模式可送出當前回覆的停止訊號，桌面保留草稿");
    return 0;
}
