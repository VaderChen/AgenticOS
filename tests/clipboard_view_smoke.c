/* 隔離桌面測試。只使用測試容器內產生的剪貼簿內容。 */
#undef NDEBUG
#include "../linux/input/clipboard-view.c"
#include "../linux/shell/desktop-open.h"
#include "../linux/shell/desktop-design.h"
#include "../linux/ui/font.h"
#include <assert.h>

void occlusion_begin(uint32_t *,int,int);
static void sample(void) {
  clipboard_history_enable(true);
  assert(clipboard_copy("筆記 A"));
  assert(clipboard_copy("筆記 B"));
  assert(clipboard_copy("筆記 C"));
  assert(clipboard_history_set_pinned(2,true));
  assert(clipboard_history_set_pinned(2,true));
}
static void check_join(void) {
  const int w=480,h=370;
  char buffer[CLIPBOARD_CAPACITY];
  sample();
  clipboard_view_draw(w,h);
  struct ControlRect pick=row_action(list_view_row(rows(w,h),2),2);
  clipboard_view_tap(pick.x+10,pick.y+10,w,h);
  assert(view.picked==1 && view.picks[0]==2);
  clipboard_view_key(KEY_UP,true,false,h);
  clipboard_view_key(KEY_F8,true,false,h);
  assert(view.picked==2 && view.bytes==strlen("筆記 C\n筆記 B"));
  struct ControlRect line=list_view_row(rows(w,h),1);
  assert(clipboard_view_share(line.x+42,line.y+10,w,h,buffer) && !strcmp(buffer,"筆記 C\n筆記 B"));
  assert(clipboard_paste(buffer) && !strcmp(buffer,"筆記 C"));
  assert(!clipboard_view_share(pick.x+10,pick.y+10,w,h,buffer));
  clipboard_view_key(KEY_F8,true,false,h);
  assert(view.picked==1 && view.bytes==strlen("筆記 C"));
  strcpy(view.query,"A");
  clipboard_view_draw(w,h);
  assert(view.count==1 && view.picked==1);
  clipboard_view_key(KEY_F8,true,false,h);
  assert(pick_number(0)==2);
  for (unsigned lang=0;lang<UI_LANGUAGE_COUNT;++lang) {
    desktop_set_language(lang);
    clipboard_view_draw(320,h);
    clipboard_view_draw(w,h);
  }
  struct ControlRect copy=pick_button(w,true);
  clipboard_view_tap(copy.x+5,copy.y+5,w,h);
  assert(clipboard_paste(buffer) && !strcmp(buffer,"筆記 C\n筆記 A"));
  clipboard_view_close();
  clipboard_view_key(KEY_F8,true,false,h);
  clipboard_view_key(KEY_ESCAPE,true,false,h);
  assert(!view.picked);
  clipboard_view_key(KEY_F8,true,false,h);
  assert(clipboard_copy("新內容"));
  assert(!clipboard_history_join(view.picks,view.picked,view.revision,view.separator));
  clipboard_view_key(KEY_ENTER,true,false,h);
  assert(!view.picked && clipboard_paste(buffer) && !strcmp(buffer,"新內容"));
  clipboard_history_clear();
  memset(buffer,'a',sizeof buffer-1);
  buffer[sizeof buffer-1]=0;
  assert(clipboard_copy(buffer) && clipboard_copy("字"));
  clipboard_view_key(KEY_F8,true,false,h);
  clipboard_view_key(KEY_DOWN,true,false,h);
  clipboard_view_key(KEY_F8,true,false,h);
  assert(view.bytes==CLIPBOARD_CAPACITY+3);
  assert(!clipboard_view_share(line.x+42,line.y+10,w,h,buffer));
  clipboard_view_key(KEY_ENTER,true,false,h);
  clipboard_view_draw(320,h);
  assert(view.copy_failed && view.picked==2 && clipboard_paste(buffer) && !strcmp(buffer,"字"));
  struct ControlRect cancel=pick_button(w,false);
  clipboard_view_tap(cancel.x+5,cancel.y+5,w,h);
  assert(!view.picked);
  memset(buffer,'b',sizeof buffer-5);
  buffer[sizeof buffer-5]=0;
  assert(clipboard_copy(buffer));
  clipboard_view_key(KEY_F8,true,false,h);
  clipboard_view_key(KEY_DOWN,true,false,h);
  clipboard_view_key(KEY_F8,true,false,h);
  assert(view.bytes==CLIPBOARD_CAPACITY-1);
  clipboard_view_key(KEY_F9,true,false,h);
  assert(view.bytes==CLIPBOARD_CAPACITY);
  strcpy(buffer,"保留");
  assert(!clipboard_view_share(line.x+42,line.y+10,w,h,buffer) && !strcmp(buffer,"保留"));
  clipboard_view_key(KEY_ENTER,true,false,h);
  assert(view.picked==2 && view.copy_failed);
  clipboard_view_key(KEY_F9,true,true,h);
  assert(view.bytes==CLIPBOARD_CAPACITY-1 && !view.copy_failed);
  clipboard_view_key(KEY_ENTER,true,false,h);
  assert(clipboard_paste(buffer) && strlen(buffer)==CLIPBOARD_CAPACITY-1);
  assert(!strcmp(buffer+sizeof buffer-5,"\n字"));
  clipboard_view_close();
  clipboard_history_enable(false);
  puts("依序合併、跨搜尋勾選、重排保護、取消與 16 KiB 邊界通過");
}
static void check_separators(void) {
  const int w=496,h=370;
  char buffer[CLIPBOARD_CAPACITY];
  const char *glue[]={"\n","\n\n","\t"," ",", ",""};
  assert(clipboard_view_prepare("pinned","tab") && !clipboard_history_enabled());
  assert(!clipboard_view_prepare("clear","none") && !clipboard_view_prepare("all","invalid"));
  assert(view.scope==CLIP_PINNED && view.separator==CLIP_TAB);
  clipboard_view_key(KEY_ENTER,true,false,h);
  sample();
  clipboard_view_draw(w,h);
  assert(view.count==2 && view.separator==CLIP_TAB);
  assert(clipboard_view_prepare("all","line"));
  clipboard_view_key(KEY_F8,true,false,h);
  clipboard_view_key(KEY_DOWN,true,false,h);
  clipboard_view_key(KEY_F8,true,false,h);
  clipboard_view_key(KEY_DOWN,true,false,h);
  clipboard_view_key(KEY_F8,true,false,h);
  assert(!clipboard_view_prepare("unpinned","tab") && view.scope==CLIP_ALL);
  struct ControlRect row=list_view_row(rows(w,h),1);
  struct ControlRect reverse=reverse_button(w);
  clipboard_view_tap(reverse.x+5,reverse.y+5,w,h);
  assert(pick_number(2)==1 && pick_number(1)==2 && pick_number(0)==3);
  for (unsigned i=0;i<CLIP_SEPARATOR_COUNT;++i) {
    char expected[128];
    snprintf(expected,sizeof expected,"筆記 C%s筆記 B%s筆記 A",glue[i],glue[i]);
    assert(view.separator==i && view.bytes==strlen(expected));
    assert(clipboard_view_share(row.x+43,row.y+12,w,h,buffer) && !strcmp(buffer,expected));
    assert(clipboard_paste(buffer) && !strcmp(buffer,"筆記 C"));
    int width=i%2 ? w : 320;
    clipboard_view_draw(width,h);
    struct ControlRect format=separator_button(width);
    clipboard_view_tap(format.x+5,format.y+5,width,h);
  }
  assert(view.separator==CLIP_LINE);
  assert(!clipboard_history_join(view.picks,1,view.revision,CLIP_SEPARATOR_COUNT));
  clipboard_view_key(KEY_F8,true,true,h);
  clipboard_view_key(KEY_F9,true,true,h);
  assert(view.separator==CLIP_NONE);
  clipboard_view_key(KEY_F8,true,false,h);
  assert(view.bytes==strlen("筆記 A筆記 B"));
  clipboard_view_key(KEY_ENTER,true,false,h);
  assert(clipboard_paste(buffer) && !strcmp(buffer,"筆記 A筆記 B"));
  clipboard_view_close();
  assert(view.separator==CLIP_LINE);
  clipboard_history_enable(false);
  puts("六種分隔、反轉、拖曳分享、超限後恢復及勾選保護通過");
}
static void check_pause_controls(void) {
  const int w=480,h=370;
  sample();
  clipboard_view_draw(w,h);
  strcpy(view.query,"筆記");
  clipboard_view_key(KEY_F8,true,false,h);
  clipboard_view_key(KEY_DOWN,true,false,h);
  clipboard_view_key(KEY_F8,true,false,h);
  size_t bytes=view.bytes;
  uint64_t revision=view.revision;
  assert(clipboard_view_key(KEY_F5,true,false,h));
  assert(view.pause.mode==CLIP_PAUSE_MANUAL && !view.pause.seconds);
  assert(clipboard_copy("略過的文字") && view.revision==clipboard_history_revision());
  for (unsigned lang=0;lang<UI_LANGUAGE_COUNT;++lang) {
    desktop_set_language(lang);
    for (int width=320;width<=640;width+=160) {
      struct ControlRect bar=pause_bar(width,h);
      assert(bar.w>0 && bar.y>=rows(width,h).area.y+rows(width,h).area.h);
      assert(search_box(width).w>80);
      for (unsigned i=0;i<CLIP_PAUSE_COUNT-1;++i) {
        struct ControlRect r=control_segment(bar,(int)i,CLIP_PAUSE_COUNT-1);
        clipboard_view_tap(r.x+5,r.y+5,width,h);
        clipboard_view_draw(width,h);
        assert(view.pause.mode==i+1);
        assert(view.picked==2 && view.bytes==bytes && !strcmp(view.query,"筆記"));
        char buffer[CLIPBOARD_CAPACITY];
        assert(!clipboard_view_share(r.x+5,r.y+5,width,h,buffer));
      }
    }
  }
  assert(view.pause.mode==CLIP_PAUSE_60);
  clipboard_view_key(KEY_F5,true,true,h);
  assert(view.pause.mode==CLIP_PAUSE_MANUAL);
  clipboard_view_key(KEY_F5,true,true,h);
  assert(view.pause.mode==CLIP_PAUSE_5 && view.pause.seconds>295);
  clipboard_view_key(KEY_F5,true,true,h);
  assert(view.pause.mode==CLIP_PAUSE_15 && view.pause.seconds>895);
  struct ControlRect button=history_action(w,PAUSE_HISTORY);
  clipboard_view_tap(button.x+2,button.y+3,w,h);
  assert(view.pause.mode==CLIP_RUNNING && !pause_bar(w,h).w);
  assert(view.revision==revision && view.picked==2);
  // 指令與畫面不同步時，過時的按鍵不會恢復收錄。
  assert(clipboard_history_pause(CLIP_PAUSE_MANUAL));
  clipboard_view_tap(button.x+2,button.y+3,w,h);
  assert(clipboard_history_pause_state().mode==CLIP_PAUSE_MANUAL);
  clipboard_view_close();
  clipboard_view_draw(w,h);
  assert(view.pause.mode==CLIP_PAUSE_MANUAL && clipboard_history_count()==3);
  clipboard_view_key(KEY_F5,true,false,h);
  assert(view.pause.mode==CLIP_RUNNING);
  clipboard_view_close();
  clipboard_history_enable(false);
  puts("四語介面、三種寬度、鍵盤及點按、合併勾選、跨視窗狀態與過時操作保護通過");
}
static void check_widget_pause(void) {
  on_frame('@',"desktop");
  sample();
  char response[WIDGET_REPLY_LIMIT];
  assert(desktop_widgets_request("list",response,sizeof response));
  const char *card=strstr(response,"\nclipboard\t");
  int x,y,w,h;
  assert(card && sscanf(card,"\nclipboard\t%*d\t%*d\t%*d\t%*d\t%d\t%d\t%d\t%d",&x,&y,&w,&h)==4);
  assert(w>70 && h>60);
  int px=x+w/2, py=y+40, width=windows_width(), height=windows_height();
  char buffer[CLIPBOARD_CAPACITY];
  desktop_design_draw(width,height);
  desktop_design_tap(px,py,width,height,true);
  assert(desktop_design_pointer(px,py,false,width,height));
  assert(clipboard_paste(buffer) && !strcmp(buffer,"筆記 A"));
  assert(clipboard_history_pause(CLIP_PAUSE_5));
  assert(clipboard_copy("暫停中"));
  desktop_design_draw(width,height);
  desktop_design_tap(px,py,width,height,true);
  // 手指尚未放開時，計時結束並重繪預覽。
  assert(clipboard_history_pause(CLIP_RUNNING));
  desktop_design_draw(width,height);
  assert(desktop_design_pointer(px,py,false,width,height));
  assert(clipboard_paste(buffer) && !strcmp(buffer,"暫停中"));
  assert(window_focus()==WIN_CLIPBOARD_HISTORY);
  window_close(WIN_CLIPBOARD_HISTORY);
  clipboard_history_enable(false);
  puts("小工具僅複製按下時可見的項目，暫停解除前後不會誤取內容");
}
static void check_filter(void) {
  const int w=480,h=370;
  clipboard_view_filter(CLIP_PINNED);
  assert(!clipboard_history_enabled() && view.scope==CLIP_ALL);
  sample();
  clipboard_view_draw(w,h);
  assert(view.count==3 && view.scope==CLIP_ALL);
  strcpy(view.query,"筆記");
  assert(clipboard_view_key(KEY_F7,true,false,h));
  assert(view.count==2 && view.scope==CLIP_PINNED && !strcmp(view.query,"筆記"));
  clipboard_view_draw(w,h);
  assert(!can_clear_unpinned());
  struct ControlRect clear=history_action(w,CLEAR_HISTORY);
  clipboard_view_tap(clear.x+4,clear.y+4,w,h);
  assert(clipboard_history_count()==3);
  strcpy(view.query,"C");
  update_results();
  assert(!view.count);
  struct ControlRect loose=control_segment(scope_bar(w),CLIP_UNPINNED,CLIP_SCOPE_COUNT);
  clipboard_view_tap(loose.x+2,loose.y+2,w,h);
  assert(view.scope==CLIP_UNPINNED && view.count==1 && view.matches[0].index==2);
  assert(!strcmp(view.query,"C") && !can_clear_unpinned());
  clipboard_view_draw(360,h);
  clipboard_view_tap(clear.x+4,clear.y+4,w,h);
  assert(clipboard_history_count()==3);
  assert(clipboard_view_key(KEY_F7,true,true,h));
  assert(view.scope==CLIP_PINNED && !view.count);
  struct ControlRect all=control_segment(scope_bar(w),CLIP_ALL,CLIP_SCOPE_COUNT);
  clipboard_view_tap(all.x+2,all.y+2,w,h);
  assert(view.scope==CLIP_ALL && view.count==1 && view.matches[0].index==2);
  view.query[0]=0;
  struct ControlRect pins=control_segment(scope_bar(w),CLIP_PINNED,CLIP_SCOPE_COUNT);
  clipboard_view_tap(pins.x+2,pins.y+2,w,h);
  assert(view.count==2 && view.scope==CLIP_PINNED);
  clipboard_view_key(KEY_DOWN,true,false,h);
  clipboard_view_key(KEY_F6,true,false,h);
  assert(view.count==1 && view.selected==0 && clipboard_history_count()==3);
  clipboard_view_key(KEY_F6,true,false,h);
  assert(view.count==0 && !clipboard_history_pinned_count());
  clipboard_view_draw(w,h);
  clipboard_view_key(KEY_DELETE,true,false,h);
  assert(clipboard_history_count()==3);
  clipboard_view_key(KEY_F7,true,false,h);
  assert(view.scope==CLIP_UNPINNED && view.count==3);
  clipboard_view_key(KEY_F6,true,false,h);
  assert(view.count==2 && view.matches[0].index==1 && clipboard_history_pinned_count()==1);
  clipboard_view_key(KEY_F7,true,false,h);
  assert(view.scope==CLIP_ALL && view.count==3);
  clipboard_view_close();
  assert(view.scope==CLIP_ALL && !view.query[0]);
  clipboard_history_enable(false);
}
int main(int argc,char **argv) {
  static uint32_t frame[1024*768];
  assert(linux_font_load("/fonts")>=2);
  windows_size(1024,768-LINUX_STATUS_HEIGHT);
  occlusion_begin(frame,1024,768);
  if (argc==1) {
    check_filter();
    check_join();
    check_separators();
    check_pause_controls();
    check_widget_pause();
    puts("剪貼簿篩選、關鍵字、取消釘選和空清單通過");
    return 0;
  }
  if (strcmp(argv[1],"off")) sample();
  desktop_open_start();
  struct pollfd fds[DESKTOP_OPEN_FDS];
  desktop_open_waiters(fds);
  assert(fds[0].fd>=0);
  puts("ready");
  fflush(stdout);
  for (;;) {
    desktop_open_waiters(fds);
    assert(poll(fds,DESKTOP_OPEN_FDS,30000)>0);
    enum ClipboardScope before=view.scope;
    enum ClipboardSeparator old_separator=view.separator;
    desktop_open_poll(fds,hal.millis(),strcmp(argv[1],"locked")!=0);
    if (before!=view.scope || old_separator!=view.separator) {
      const char *scope=view.scope==CLIP_PINNED?"pinned":view.scope==CLIP_UNPINNED?"unpinned":"all";
      if (old_separator!=view.separator) printf("%s %s\n",scope,clipboard_separator_id(view.separator));
      else puts(scope);
      fflush(stdout);
    }
  }
}
