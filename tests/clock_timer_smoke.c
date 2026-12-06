/* 操作原生日期與時間面板，並透過正式桌面 socket 驗證 CLI。 */
#include "window_occlusion_raster.c"
#include "../linux/clock-timer.h"
#include "../linux/desktop-open.h"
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
    const struct Window *w = window_get(WIN_TIME);
    assert(linux_surface_tap(w->x+2+60,w->y+36+165,WIDTH,HEIGHT-LINUX_STATUS_HEIGHT));
    expect("\t300\t");
    assert(linux_surface_key(KEY_DOWN,true));
    assert(linux_surface_key(KEY_SPACE,true));
    assert(linux_surface_key(KEY_SPACE,false));
    expect("\tpaused\t");
    for (unsigned language = 0; language < UI_LANGUAGE_COUNT; ++language) {
      desktop_set_language(language);
      render();
    }
    linux_surface_key(KEY_ESCAPE,true);
    linux_surface_key(KEY_ESCAPE,false);
    assert(!window_get(WIN_TIME)->open);
  } else {
    expect("\tpaused\t耐心測試\n");
    expect("\tfinished\t到期測試\n");
    assert(clock_timer_finished());
  }
  desktop_open_start();
  FILE *ready = fopen("/tmp/clock-timer-ready","w");
  assert(ready && !fclose(ready));
  uint64_t end = hal.millis()+16000;
  while (hal.millis() < end && access("/tmp/clock-timer-done",F_OK)) {
    struct pollfd waiters[DESKTOP_OPEN_FDS];
    desktop_open_waiters(waiters);
    poll(waiters,DESKTOP_OPEN_FDS,clock_timer_wait(20));
    desktop_open_poll(waiters,hal.millis(),true);
    clock_timer_poll();
    if (clock_timer_finished() && !window_get(WIN_TIME)->open &&
        notification_banner_tap(WIDTH-140,36,WIDTH)) {
      assert(window_focus() == WIN_TIME);
      FILE *clicked = fopen("/tmp/clock-timer-banner","w");
      assert(clicked && !fclose(clicked));
    }
  }
  assert(!access("/tmp/clock-timer-done",F_OK));
  puts("日期與時間、計時器狀態、通知橫幅及原生桌面通道通過。");
}
