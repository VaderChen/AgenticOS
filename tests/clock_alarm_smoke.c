/* 測試版 clock-alarm.c 以 alarm_smoke_time 和 alarm_smoke_clock_gettime 模擬系統時間。 */
#define _GNU_SOURCE
#include "window_occlusion_raster.c"
#include "../linux/clock/clock-alarm.h"
#include "../linux/clock/clock-timer.h"
#include "../linux/shell/desktop-open.h"
#include "../linux/shell/notification-view.h"
#include <inttypes.h>
#include <poll.h>
#include <time.h>
#include <unistd.h>

enum { WIDTH = 960, HEIGHT = 600 };
static uint32_t pixels[WIDTH*HEIGHT];
static time_t wall;

time_t alarm_smoke_time(time_t *result) {
  if (result) *result = wall;
  return wall;
}
int alarm_smoke_clock_gettime(clockid_t clock,struct timespec *time) {
  if (clock != CLOCK_REALTIME) return clock_gettime(clock,time);
  *time = (struct timespec){.tv_sec=wall};
  return 0;
}

static time_t utc(int month,int day,int hour,int minute) {
  struct tm date = {.tm_year=126,.tm_mon=month-1,.tm_mday=day,.tm_hour=hour,.tm_min=minute};
  return timegm(&date);
}
static const char *request_alarm(const char *request) {
  static char output[CLOCK_ALARM_REPLY];
  assert(clock_alarm_request(request,output,sizeof output));
  return output;
}
static void expect(const char *received,const char *part) { assert(strstr(received,part)); }
static void has_schedule(unsigned id,unsigned minute,unsigned days,time_t next,time_t snooze,
                         bool ringing,const char *title) {
  char row[180];
  snprintf(row,sizeof row,"%u\t%u\t%u\t%jd\t%jd\t%d\t%s\n",id,minute,days,
           (intmax_t)next,(intmax_t)snooze,ringing,title);
  expect(request_alarm("list"),row);
}
static void render(void) {
  occlusion_begin(pixels,WIDTH,HEIGHT);
  occlusion_draw_scene();
}
static void tap_local(int x,int y) {
  const struct Window *win = window_get(WIN_TIME);
  assert(linux_surface_tap(win->x+2+x,win->y+36+y,WIDTH,HEIGHT-LINUX_STATUS_HEIGHT));
}
static void tap_hint(unsigned title) {
  render();
  struct ControlRect hit = occlusion_hint_box(WIN_TIME,title);
  assert(hit.w > 0 && hit.h >= 28);
  assert(linux_surface_tap(hit.x+hit.w/2,hit.y+hit.h/2,WIDTH,HEIGHT-LINUX_STATUS_HEIGHT));
}

static void verify_ui(void) {
  desktop_set_language(1);
  render();
  if (window_get(WIN_WIFI)->open) window_close(WIN_WIFI);
  linux_status_tap(WIDTH-32,WIDTH);
  assert(window_focus() == WIN_TIME);
  on_key(KEY_F7,true);
  on_key(KEY_F7,false);
  tap_hint(T_alarm_add);
  tap_hint(T_clock_weekends);
  tap_hint(T_monitor_save);
  has_schedule(1,601,65,utc(12,12,10,1),0,false,"");
  tap_hint(T_alarm_skip);
  expect(request_alarm("skip\t1"),"E\tstate");
  tap_hint(T_alarm_unskip);
  has_schedule(1,601,65,utc(12,12,10,1),0,false,"");
  on_key(KEY_S,true);
  on_key(KEY_S,false);
  expect(request_alarm("skip\t1"),"E\tstate");
  on_key(KEY_LEFT_SHIFT,true);
  on_key(KEY_S,true);
  on_key(KEY_S,false);
  on_key(KEY_LEFT_SHIFT,false);
  has_schedule(1,601,65,utc(12,12,10,1),0,false,"");
  tap_local(70,130);
  tap_hint(T_clock_workdays);
  tap_hint(T_monitor_save);
  has_schedule(1,601,62,utc(12,8,10,1),0,false,"");
  tap_local(70,130);
  tap_hint(T_alarm_daily);
  tap_hint(T_monitor_save);
  has_schedule(1,601,127,utc(12,8,10,1),0,false,"");
  tap_local(70,130);
  tap_hint(T_alarm_once);
  tap_hint(T_alarm_tue);
  tap_hint(T_alarm_title_hint);
  assert(clock_timer_editor() && !keyboard_visible());
  clipboard_copy("早會");
  on_key(KEY_LEFT_CTRL,true);
  on_key(KEY_PASTE,true);
  on_key(KEY_PASTE,false);
  on_key(KEY_LEFT_CTRL,false);
  assert(!strcmp(clock_timer_editor(),"早會"));
  tap_hint(T_monitor_save);
  for (unsigned language = 0;language < UI_LANGUAGE_COUNT;++language) {
    desktop_set_language(language);
    render();
  }
  has_schedule(1,601,4,utc(12,8,10,1),0,false,"早會");
  window_close(WIN_TIME);
  assert(clock_timer_wait(30000,false) == 30000);
  wall += 55;
  assert(clock_timer_wait(30000,false) == 5000);
  wall += 5;
  clock_timer_poll(false);
  assert(clock_alarm_ringing() && clock_timer_finished());
  has_schedule(1,601,4,utc(12,15,10,1),0,true,"早會");
  assert(notification_banner_tap(WIDTH-140,36,WIDTH) && window_focus() == WIN_TIME);
  tap_hint(T_alarm_snooze);
  has_schedule(1,601,4,utc(12,15,10,1),wall+9*60,false,"早會");
  wall += 9*60;
  clock_timer_poll(false);
  tap_hint(T_alarm_snooze_5);
  has_schedule(1,601,4,utc(12,15,10,1),wall+5*60,false,"早會");
  wall += 5*60;
  clock_timer_poll(false);
  tap_hint(T_alarm_snooze_30);
  has_schedule(1,601,4,utc(12,15,10,1),wall+30*60,false,"早會");
  tap_hint(T_alarm_cancel_snooze);
  expect(request_alarm("cancel-snooze\t1"),"E\tstate");
  has_schedule(1,601,4,utc(12,15,10,1),0,false,"早會");
  wall -= 15*60;
  clock_timer_poll(false);
  assert(!clock_alarm_ringing());
}

static void verify_scheduling(void) {
  wall = utc(12,8,12,0);
  request_alarm("set\t0\t722\t0\t單次");
  has_schedule(2,722,0,utc(12,8,12,2),0,false,"單次");
  wall += 10*60;
  clock_timer_poll(false);
  has_schedule(2,722,0,0,0,true,"單次");
  request_alarm("snooze-15\t2");
  has_schedule(2,722,0,0,wall+15*60,false,"單次");
  on_key(KEY_HOME,true);
  on_key(KEY_HOME,false);
  on_key(KEY_END,true);
  on_key(KEY_END,false);
  on_key(KEY_Z,true);
  on_key(KEY_Z,false);
  has_schedule(2,722,0,0,0,false,"單次");
  request_alarm("remove\t2");
  /* POSIX 時區規則可在沒有 tzdata 套件的測試環境驗證換日與重複小時。 */
  assert(!setenv("TZ","EST5EDT,M3.2.0/2,M11.1.0/2",1));
  tzset();
  wall = utc(3,8,5,0);
  request_alarm("set\t0\t150\t1\t夏令空檔");
  has_schedule(3,150,1,utc(3,15,6,30),0,false,"夏令空檔");
  request_alarm("remove\t3");
  wall = utc(11,1,4,0);
  request_alarm("set\t0\t90\t1\t重複小時");
  has_schedule(4,90,1,utc(11,1,5,30),0,false,"重複小時");
  request_alarm("skip\t4");
  wall = utc(11,1,4,30);
  request_alarm("unskip\t4");
  has_schedule(4,90,1,utc(11,1,5,30),0,false,"重複小時");
  wall = utc(11,1,5,30);
  clock_timer_poll(false);
  has_schedule(4,90,1,utc(11,8,6,30),0,true,"重複小時");
  request_alarm("dismiss\t4");
  wall = utc(11,1,6,30);
  clock_timer_poll(false);
  has_schedule(4,90,1,utc(11,8,6,30),0,false,"重複小時");
  request_alarm("remove\t4");
  assert(!setenv("TZ","UTC0",1));
  tzset();
  wall = utc(12,8,12,0);
}

int main(int argc,char **argv) {
  assert(argc == 2 && linux_font_load("/fonts") >= 2);
  assert(!setenv("TZ","UTC0",1));
  tzset();
  wall = utc(12,8,10,0);
  clock_timer_init();
  if (!strcmp(argv[1],"verify")) {
    assert(!strcmp(request_alarm("list"),"v1\n"));
    verify_ui();
    verify_scheduling();
  } else if (!strcmp(argv[1],"restore")) {
    has_schedule(1,601,4,utc(12,15,10,1),0,false,"早會");
    has_schedule(5,430,62,0,0,false,"平日");
    expect(request_alarm("skip\t7"),"E\tstate");
    request_alarm("unskip\t7");
    has_schedule(7,510,65,utc(12,12,8,30),0,false,"--json");
    request_alarm("skip\t7");
    wall = utc(12,12,8,30);
    clock_timer_poll(false);
    has_schedule(7,510,65,utc(12,13,8,30),0,false,"--json");
    assert(!clock_alarm_ringing());
    expect(request_alarm("unskip\t7"),"E\tstate");
    wall = utc(12,13,8,30);
    clock_timer_poll(false);
    has_schedule(7,510,65,utc(12,19,8,30),0,true,"--json");
    puts("鬧鐘重啟還原與略過一次通過。");
    return 0;
  } else assert(false);

  desktop_open_start();
  FILE *ready = fopen("/tmp/alarm-smoke-ready","w");
  assert(ready && !fclose(ready));
  uint64_t until = hal.millis()+25000;
  while (hal.millis() < until && access("/tmp/alarm-smoke-done",F_OK)) {
    if (wall == utc(12,8,12,0) && !access("/tmp/alarm-smoke-ring",F_OK)) {
      wall = utc(12,8,12,1);
      clock_timer_poll(false);
    }
    if (wall == utc(12,8,12,1) && !access("/tmp/alarm-smoke-wake",F_OK)) {
      wall = utc(12,8,12,6);
      clock_timer_poll(false);
    }
    struct pollfd fds[DESKTOP_OPEN_FDS];
    desktop_open_waiters(fds);
    poll(fds,DESKTOP_OPEN_FDS,30);
    desktop_open_poll(fds,hal.millis(),access("/tmp/alarm-smoke-locked",F_OK) != 0);
  }
  assert(!access("/tmp/alarm-smoke-done",F_OK));
  has_schedule(5,430,62,0,0,false,"平日");
  puts("原生鬧鐘、單次與每週、換時、稍後提醒、橫幅及 CLI 通過。");
  return 0;
}
