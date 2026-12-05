#define AGENTICOS_LINUX
#undef NDEBUG
#include "../linux/installer/development.c"
#include <assert.h>
#include <time.h>
static struct Window visible={.open=true};
const struct Window *window_get(enum WinId id) { assert(id==WIN_DEVELOPMENT); return &visible; }
void window_close(enum WinId id) { assert(id==WIN_DEVELOPMENT); visible.open=false; }
void desktop_invalidate(void) {}
void files_open_directory(const char *path) { assert(*path == '/'); }
static void finish(void) {
  struct timespec wait={.tv_nsec=20000000};
  for(int i=0;task.worker>0 && i<15000;++i){development_poll(); nanosleep(&wait,NULL);}
  assert(!task.worker);
}
int main(void) {
  development_open(); finish(); assert(state==MISSING);
  development_tap(0,0,540,310); assert(!task.worker);
  development_tap(460,280,540,310); assert(task.worker>0 && state==INSTALLING);
  development_key(KEY_ESCAPE,true); assert(!visible.open);
  finish(); assert(state==READY && task.percent>=0);
  development_open(); finish(); assert(state==READY);
  puts("設定視窗略過、按下安裝、背景進度及重新開啟的狀態通過");
}
