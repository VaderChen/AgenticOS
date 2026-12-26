#define _GNU_SOURCE
#include <stdlib.h>
#include <time.h>
/* 使用原生桌面、實際子程序與使用者帳號驗證世界時鐘。 */
#include "window_occlusion_raster.c"
#include "../linux/clock/clock-timer.h"
#include "../linux/clock/clock-world.h"
#include "../linux/shell/desktop-open.h"
#include <poll.h>
#include <sys/wait.h>
#include <unistd.h>

enum { WIDTH = 960, HEIGHT = 600 };
static uint32_t pixels[WIDTH*HEIGHT];

static void render_clock(void) {
  occlusion_begin(pixels,WIDTH,HEIGHT);
  occlusion_draw_scene();
}
static void pump_clock(void) {
  clock_timer_poll(true);
  struct pollfd waiters[DESKTOP_OPEN_FDS+1];
  desktop_open_waiters(waiters);
  waiters[DESKTOP_OPEN_FDS] = (struct pollfd){clock_world_fd(),POLLIN,0};
  assert(poll(waiters,DESKTOP_OPEN_FDS+1,10) >= 0);
  desktop_open_poll(waiters,hal.millis(),true);
  clock_world_poll(waiters[DESKTOP_OPEN_FDS].revents);
}
static struct ControlRect wait_hint(unsigned title) {
  for (unsigned i = 0; i < 400; ++i) {
    pump_clock();
    render_clock();
    struct ControlRect box = occlusion_hint_box(WIN_TIME,title);
    if (box.w) return box;
  }
  assert(!"世界時鐘操作逾時");
  return (struct ControlRect){0};
}
static void hit(int x,int y) {
  assert(linux_surface_tap(x,y,WIDTH,HEIGHT-LINUX_STATUS_HEIGHT));
}
static void tap_hint(unsigned title) {
  struct ControlRect box = wait_hint(title);
  hit(box.x+box.w/2,box.y+box.h/2);
}
static void key(unsigned code) {
  assert(linux_surface_key(code,true));
  linux_surface_key(code,false);
}
static bool saved(const char *zone) {
  FILE *file = fopen("/home/agenticos/.local/state/agenticos/world-clocks.json","r");
  if (!file) return false;
  char data[2048] = "";
  assert(fgets(data,sizeof data,file));
  assert(!fclose(file));
  return strstr(data,zone) != NULL;
}
static void capture_clock(const char *path) {
  FILE *image = fopen(path,"wb");
  assert(image && fprintf(image,"P6\n%d %d\n255\n",WIDTH,HEIGHT) > 0);
  for (size_t i = 0; i < WIDTH*HEIGHT; ++i) {
    unsigned char rgb[] = {pixels[i]>>16,pixels[i]>>8,pixels[i]};
    assert(fwrite(rgb,1,sizeof rgb,image) == sizeof rgb);
  }
  assert(!fclose(image));
}
int main(int argc,char **argv) {
  assert(argc == 2 && linux_font_load(argv[1]) >= 2);
  clock_timer_init();
  desktop_set_language(1);
  render_clock();
  if (window_get(WIN_WIFI)->open) window_close(WIN_WIFI);
  desktop_open_start();
  pid_t cli = fork();
  assert(cli >= 0);
  if (!cli) {
    assert(!setgid(1000) && !setuid(1000));
    execl("/opt/agenticos/agenticos","agenticos","--world-clock","open",NULL);
    _exit(127);
  }
  int status = 0;
  pid_t completed = 0;
  for (unsigned i = 0; i < 400 && !completed; ++i) {
    pump_clock();
    completed = waitpid(cli,&status,WNOHANG);
  }
  assert(completed == cli && WIFEXITED(status) && WEXITSTATUS(status) == 0);
  assert(window_focus() == WIN_TIME);
  wait_hint(T_world_clock_remove);
  if (getenv("AOS_CLOCK_MEETING")) {
    assert(!setenv("TZ","UTC",1));
    tzset();
    tap_hint(T_world_clock_edit);
    strcpy(clock_timer_editor(),"2026-03-07 08:00");
    key(KEY_ENTER);
    wait_hint(T_world_clock_compare);
    tap_hint(T_world_clock_longer);
    key(KEY_KP_PLUS);
    tap_hint(T_world_clock_meeting);
    for(int i=0;i<400 && clock_world_pending();i++) pump_clock();
    wait_hint(T_world_clock_compare);
    key(KEY_F2);
    assert(clock_timer_editor() && !strcmp(clock_timer_editor(),"2026-03-09 13:00"));
    key(KEY_ESCAPE);
    tap_hint(T_world_clock_next_meeting);
    wait_hint(T_world_clock_next_meeting);
    key(KEY_F2);
    assert(clock_timer_editor() && !strcmp(clock_timer_editor(),"2026-03-09 14:00"));
    key(KEY_ESCAPE);
    tap_hint(T_world_clock_duration_reset);
    wait_hint(T_world_clock_meeting);
    key(KEY_F3);
    wait_hint(T_world_clock_next_meeting);
    key(KEY_F3);
    wait_hint(T_world_clock_next_meeting);
    key(KEY_F2);
    assert(clock_timer_editor() && !strcmp(clock_timer_editor(),"2026-03-09 14:30"));
    key(KEY_ESCAPE);
    tap_hint(T_world_clock_shorter);
    key(KEY_MINUS);
    render_clock();
    assert(!occlusion_hint_box(WIN_TIME,T_world_clock_shorter).w);
    for(int i=0;i<38;i++) key(KEY_EQUAL);
    render_clock();
    assert(!occlusion_hint_box(WIN_TIME,T_world_clock_longer).w);
    // 紐約和倫敦沒有九小時的交集，失敗後應能直接縮短時間再查。
    key(KEY_F3);
    wait_hint(T_world_clock_meeting);
    tap_hint(T_world_clock_duration_reset);
    key(KEY_F2);
    strcpy(clock_timer_editor(),"2026-03-09 17:30");
    key(KEY_ENTER);
    wait_hint(T_world_clock_meeting);
    key(KEY_KP_PLUS);
    key(KEY_F3);
    wait_hint(T_world_clock_next_meeting);
    key(KEY_F2);
    assert(clock_timer_editor() && !strcmp(clock_timer_editor(),"2026-03-10 13:00"));
    key(KEY_ESCAPE);
    tap_hint(T_world_clock_live);
    wait_hint(T_world_clock_remove);
    puts("跨夏令時間、會議長度上下限、無交集後重查、連續時段及隔日預覽通過");
    return 0;
  }
  tap_hint(T_world_clock_add);
  assert(clock_timer_editor());
  strcpy(clock_timer_editor(),"not-an-iana-zone");
  key(KEY_ENTER);
  // 啟動第一個查詢後立即輸入另一個城市，確認舊回覆不會覆蓋新結果。
  clock_timer_poll(true);
  assert(clock_world_pending());
  const struct Window *w = window_get(WIN_TIME);
  hit(w->x+102,w->y+36+113);
  assert(clock_timer_editor());
  strcpy(clock_timer_editor(),"東京");
  key(KEY_ENTER);
  wait_hint(T_world_clock_select);
  key(KEY_ENTER);
  wait_hint(T_world_clock_remove);
  assert(saved("Asia/Tokyo"));
  assert(!setenv("TZ","EST5EDT,M3.2.0/2,M11.1.0/2",1));
  tzset();
  for (int later=0;later<2;++later) {
    tap_hint(T_world_clock_edit);
    assert(clock_timer_editor());
    strcpy(clock_timer_editor(),"2026-03-08 02:30");
    key(KEY_ENTER);
    assert(clock_timer_editor());
    strcpy(clock_timer_editor(),"2026-11-01 01:30");
    tap_hint(later ? T_world_clock_second : T_world_clock_first);
    wait_hint(T_world_clock_compare);
    key(KEY_RIGHT);
    wait_hint(T_world_clock_compare);
    key(KEY_F2);
    assert(clock_timer_editor());
    assert(!strcmp(clock_timer_editor(),later ? "2026-11-01 02:00" : "2026-11-01 01:00"));
    key(KEY_ESCAPE);
    tap_hint(T_world_clock_live);
    wait_hint(T_world_clock_remove);
  }
  assert(!unsetenv("TZ"));
  tzset();
  tap_hint(T_world_clock_edit);
  assert(clock_timer_editor());
  strcpy(clock_timer_editor(),"2026-02-29 09:15");
  key(KEY_ENTER);
  assert(clock_timer_editor());
  strcpy(clock_timer_editor(),"2028-02-29 09:17");
  tap_hint(T_done);
  wait_hint(T_world_clock_compare);
  assert(!clock_timer_editor());
  key(KEY_F2);
  assert(clock_timer_editor() && !strcmp(clock_timer_editor(),"2028-02-29 09:17"));
  key(KEY_ESCAPE);
  assert(!clock_timer_editor());
  key(KEY_RIGHT);
  wait_hint(T_world_clock_compare);
  tap_hint(T_world_clock_compare);
  assert(clock_timer_editor() && !strcmp(clock_timer_editor(),"2028-02-29 09:47"));
  key(KEY_ESCAPE);
  key(KEY_ESCAPE);
  wait_hint(T_world_clock_remove);
  tap_hint(T_world_clock_later);
  pump_clock();
  assert(clock_world_pending());
  key(KEY_RIGHT);
  wait_hint(T_world_clock_compare);
  assert(!clock_world_pending() && occlusion_hint_box(WIN_TIME,T_world_clock_live).w);
  assert(!occlusion_hint_box(WIN_TIME,T_world_clock_remove).w);
  key(KEY_PAGEDOWN);
  key(KEY_DELETE);
  assert(!clock_world_pending() && saved("Asia/Tokyo"));
  key(KEY_ESCAPE);
  wait_hint(T_world_clock_remove);
  tap_hint(T_world_clock_earlier);
  tap_hint(T_world_clock_live);
  wait_hint(T_world_clock_remove);
  for (unsigned language = 0; language < UI_LANGUAGE_COUNT; ++language) {
    desktop_set_language(language);
    pump_clock();
    wait_hint(T_world_clock_remove);
  }
  desktop_set_language(1);
  pump_clock();
  wait_hint(T_world_clock_remove);
  if (getenv("AOS_WORLD_CLOCK_CAPTURE")) capture_clock("/tmp/world-clock.ppm");
  key(KEY_PAGEDOWN);
  key(KEY_PAGEDOWN);
  key(KEY_DELETE);
  wait_hint(T_world_clock_remove);
  assert(!saved("Asia/Tokyo") && saved("Asia/Taipei"));
  key(KEY_F7);
  wait_hint(T_alarm_add);
  key(KEY_F12);
  wait_hint(T_world_clock_remove);
  key(KEY_ESCAPE);
  assert(!window_get(WIN_TIME)->open);
  pump_clock();
  assert(!clock_world_pending());
  puts("世界時鐘通過原生開啟、指定時間、夏令時間選擇、非同步搜尋、清單新增與移除、四語切換及閒置工作驗證。");
}
