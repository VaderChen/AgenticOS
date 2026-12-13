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
static void check_filter(void) {
  const int w=480,h=370;
  clipboard_view_filter(true);
  assert(!clipboard_history_enabled() && !view.pinned_only);
  sample();
  clipboard_view_draw(w,h);
  assert(view.count==3 && !view.pinned_only);
  strcpy(view.query,"筆記");
  assert(clipboard_view_key(KEY_F7,true,false,h));
  assert(view.count==2 && view.pinned_only && !strcmp(view.query,"筆記"));
  clipboard_view_draw(w,h);
  assert(!can_clear_unpinned());
  struct ControlRect clear=history_action(w,CLEAR_HISTORY);
  clipboard_view_tap(clear.x+4,clear.y+4,w,h);
  assert(clipboard_history_count()==3);
  strcpy(view.query,"C");
  update_results();
  assert(!view.count);
  struct ControlRect all=control_segment(scope_bar(w),0,2);
  clipboard_view_tap(all.x+2,all.y+2,w,h);
  assert(!view.pinned_only && view.count==1 && view.matches[0].index==2);
  view.query[0]=0;
  struct ControlRect pins=control_segment(scope_bar(w),1,2);
  clipboard_view_tap(pins.x+2,pins.y+2,w,h);
  assert(view.count==2 && view.pinned_only);
  clipboard_view_key(KEY_DOWN,true,false,h);
  clipboard_view_key(KEY_F6,true,false,h);
  assert(view.count==1 && view.selected==0 && clipboard_history_count()==3);
  clipboard_view_key(KEY_F6,true,false,h);
  assert(view.count==0 && !clipboard_history_pinned_count());
  clipboard_view_draw(w,h);
  clipboard_view_key(KEY_DELETE,true,false,h);
  assert(clipboard_history_count()==3);
  clipboard_view_key(KEY_F7,true,false,h);
  assert(view.count==3);
  clipboard_view_close();
  assert(!view.pinned_only && !view.query[0]);
  clipboard_history_enable(false);
}
int main(int argc,char **argv) {
  static uint32_t frame[1024*768];
  assert(linux_font_load("/fonts")>=2);
  windows_size(1024,768-LINUX_STATUS_HEIGHT);
  occlusion_begin(frame,1024,768);
  if (argc==1) {
    check_filter();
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
    desktop_open_poll(fds,hal.millis(),strcmp(argv[1],"locked")!=0);
  }
}
