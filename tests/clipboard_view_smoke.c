/* 隔離桌面測試。只使用測試容器內產生的剪貼簿內容。 */
#undef NDEBUG
#include "../linux/clipboard-view.c"
#include "../linux/desktop-open.h"
#include "../linux/font.h"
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
