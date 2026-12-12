/* 操作原生日期與時間面板，並透過正式桌面 socket 驗證 CLI。 */
#include "window_occlusion_raster.c"
#include "../linux/clock-timer.h"
#include "../linux/clipboard.h"
#include "../linux/desktop-open.h"
#include <inttypes.h>
#include <poll.h>
#include <unistd.h>

enum { WIDTH = 960, HEIGHT = 600 };
static uint32_t screen[WIDTH*HEIGHT];

static void render(void) {
  occlusion_begin(screen,WIDTH,HEIGHT);
  occlusion_draw_scene();
}
static void expect(const char *word) {
  char reply[CLOCK_TIMER_REPLY];
  assert(clock_timer_request("list",reply,sizeof reply));
  assert(strstr(reply,word));
}
static void stopwatch_expect(const char *expected) {
  char reply[STOPWATCH_REPLY];
  assert(stopwatch_request("status",reply,sizeof reply));
  assert(!strncmp(reply,expected,strlen(expected)));
}
static void tap_time(const struct Window *w, int x, int y) {
  assert(linux_surface_tap(w->x+2+x,w->y+36+y,WIDTH,HEIGHT-LINUX_STATUS_HEIGHT));
}
static void tap_time_icon(unsigned title) {
  render();
  struct ControlRect target = occlusion_hint_box(WIN_TIME,title);
  assert(target.w >= 20 && target.h >= 20);
  const struct Window *w = window_get(WIN_TIME);
  tap_time(w,target.x+target.w/2-w->x-2,target.y+target.h/2-w->y-36);
}
static void key_time(unsigned key) {
  assert(linux_surface_key(key,true));
  linux_surface_key(key,false);
}

int main(int argc, char **argv) {
  assert(argc == 2 && linux_font_load("/fonts") >= 2);
  clock_timer_init();
  desktop_set_language(1);
  render();
  if (window_get(WIN_WIFI)->open) window_close(WIN_WIFI);
  if (!strcmp(argv[1],"first")) {
    expect("v1\n");
    linux_status_tap(WIDTH-32,WIDTH);
    assert(window_focus() == WIN_TIME);
    // 從狀態列進入時區設定，取消草稿後再前往倒數計時器。
    key_time(KEY_SPACE);
    key_time(KEY_ESCAPE);
    assert(!window_get(WIN_TIME)->open);
    linux_status_tap(WIDTH-32,WIDTH);
    tap_time_icon(T_countdown_timer);
    const unsigned add[] = {T_timer_add_hour,T_timer_add_minute,T_timer_add_second};
    const unsigned subtract[] = {T_timer_subtract_hour,T_timer_subtract_minute,T_timer_subtract_second};
    render();
    int previous_right=0;
    for (unsigned i = 0; i < sizeof add/sizeof *add; ++i) {
      struct ControlRect left=occlusion_hint_box(WIN_TIME,subtract[i]);
      struct ControlRect right=occlusion_hint_box(WIN_TIME,add[i]);
      assert(left.x>=previous_right+8 && right.x>=left.x+left.w+32 && left.y==right.y);
      previous_right=right.x+right.w;
      tap_time_icon(add[i]);
      tap_time_icon(add[i]);
      tap_time_icon(subtract[i]);
    }
    tap_time_icon(T_timer_start);
    expect("\t3961\t");
    assert(linux_surface_key(KEY_DOWN,true));
    assert(linux_surface_key(KEY_SPACE,true));
    assert(linux_surface_key(KEY_SPACE,false));
    expect("\tpaused\t");
    for (unsigned language = 0; language < UI_LANGUAGE_COUNT; ++language) {
      desktop_set_language(language);
      render();
    }
    const unsigned tabs[]={T_clock_zone,T_countdown_timer,T_stopwatch,T_alarm,T_world_clock};
    for (unsigned language=0;language<UI_LANGUAGE_COUNT;++language) {
      desktop_set_language(language);
      render();
      int right=0;
      for (size_t i=0;i<sizeof tabs/sizeof *tabs;++i) {
        struct ControlRect tab=occlusion_hint_box(WIN_TIME,tabs[i]);
        assert(tab.w>=20 && (!i || tab.x==right));
        right=tab.x+tab.w;
      }
      tap_time_icon(T_stopwatch);
      render();
      assert(occlusion_hint_box(WIN_TIME,T_stopwatch_start).w);
      tap_time_icon(T_countdown_timer);
    }
    key_time(KEY_F6);
    stopwatch_expect("v1\tidle\t0\n");
    tap_time_icon(T_stopwatch_start);
    stopwatch_expect("v1\trunning\t");
    assert(clock_timer_wait(30000,true) <= 100);
    assert(clock_timer_wait(30000,false) == 30000);
    poll(NULL,0,25);
    tap_time_icon(T_stopwatch_lap);
    key_time(KEY_F6);
    expect("\tpaused\t");
    assert(clock_timer_wait(30000,true) == 30000);
    key_time(KEY_F6);
    key_time(KEY_TAB);
    key_time(KEY_SPACE);
    stopwatch_expect("v1\tpaused\t");
    char before[STOPWATCH_REPLY], after[STOPWATCH_REPLY];
    assert(stopwatch_request("status",before,sizeof before));
    poll(NULL,0,25);
    assert(stopwatch_request("status",after,sizeof after));
    assert(!strcmp(before,after));
    uint64_t elapsed, lap;
    assert(sscanf(after,"v1\tpaused\t%" SCNu64 "\n%" SCNu64,&elapsed,&lap) == 2 &&
           lap >= 25 && elapsed >= lap);
    for (unsigned language = 0; language < UI_LANGUAGE_COUNT; ++language) {
      desktop_set_language(language);
      render();
    }
    tap_time_icon(T_stopwatch_reset);
    stopwatch_expect("v1\tidle\t0\n");
    tap_time_icon(T_stopwatch_start);
    for (unsigned lap_number = 0; lap_number < 64; ++lap_number)
      assert(stopwatch_request("lap",after,sizeof after) && !strncmp(after,"v1\trunning\t",11));
    assert(stopwatch_request("lap",after,sizeof after) && !strcmp(after,"E\tfull\n"));
    render();
    assert(!occlusion_hint_box(WIN_TIME,T_stopwatch_lap).w);
    key_time(KEY_END);
    tap_time_icon(T_stopwatch_copy);
    char table[CLIPBOARD_CAPACITY];
    assert(clipboard_paste(table));
    assert(strstr(table,"lap\tsplit_ms\ttotal_ms\n1\t")==table);
    const char *last = strrchr(table,'\n');
    assert(last && !strncmp(last,"\n64\t",4));
    const unsigned modifiers[] = {KEY_LEFT_CTRL,KEY_LEFT_SUPER};
    for (size_t i=0;i<sizeof modifiers/sizeof *modifiers;++i) {
      char copied[CLIPBOARD_CAPACITY];
      assert(clipboard_copy("test"));
      linux_surface_key(modifiers[i],true);
      key_time(KEY_COPY);
      linux_surface_key(modifiers[i],false);
      assert(clipboard_paste(copied) && !strcmp(copied,table));
    }
    key_time(KEY_HOME);
    tap_time_icon(T_stopwatch_pause);
    tap_time_icon(T_stopwatch_resume);
    stopwatch_expect("v1\trunning\t");
    tap_time_icon(T_stopwatch_pause);
    key_time(KEY_PAGEDOWN);
    tap_time_icon(T_stopwatch_reset);
    stopwatch_expect("v1\tidle\t0\n");
    linux_surface_key(KEY_ESCAPE,true);
    linux_surface_key(KEY_ESCAPE,false);
    assert(!window_get(WIN_TIME)->open);
  } else {
    expect("\tpaused\t耐心測試\n");
    expect("\tfinished\t到期測試\n");
    assert(clock_timer_finished());
    stopwatch_expect("v1\tidle\t0\n");
  }
  desktop_open_start();
  FILE *ready = fopen("/tmp/clock-timer-ready","w");
  assert(ready && !fclose(ready));
  uint64_t end = hal.millis()+16000;
  while (hal.millis() < end && access("/tmp/clock-timer-done",F_OK)) {
    struct pollfd waiters[DESKTOP_OPEN_FDS];
    desktop_open_waiters(waiters);
    poll(waiters,DESKTOP_OPEN_FDS,clock_timer_wait(20,true));
    desktop_open_poll(waiters,hal.millis(),true);
    clock_timer_poll(true);
    if (clock_timer_finished() && !window_get(WIN_TIME)->open &&
        notification_banner_tap(WIDTH-140,36,WIDTH)) {
      assert(window_focus() == WIN_TIME);
      assert(clock_timer_wait(30000,true) > 100);
      FILE *clicked = fopen("/tmp/clock-timer-banner","w");
      assert(clicked && !fclose(clicked));
    }
  }
  assert(!access("/tmp/clock-timer-done",F_OK));
  puts("日期與時間、倒數、碼表分圈、通知橫幅及原生桌面通道通過。");
}
