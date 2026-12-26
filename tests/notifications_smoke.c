/* 以正式狀態列、視窗與訊框驗證通知中心的滑鼠及鍵盤操作。 */
#define _GNU_SOURCE
#undef NDEBUG
#include "../linux/shell/notification-view.c"
#include "../linux/shell/desktop-open.h"
#include "../linux/ui/font.h"
#include "../linux/input/keyboard.h"
#include <assert.h>
#include <fcntl.h>
#include <pwd.h>
#include <sys/wait.h>
#include <unistd.h>

enum { WIDTH = 960, HEIGHT = 600, BODY = HEIGHT-LINUX_STATUS_HEIGHT };
static uint32_t canvas[WIDTH*HEIGHT], pixels[WIDTH*HEIGHT];
static char sent[64];
static char opened_notice[64];
void occlusion_begin(uint32_t *, int, int);
void occlusion_draw_scene(void);
void occlusion_finish(uint32_t *);
struct ControlRect occlusion_hint_box(enum WinId,unsigned);

void send_frame(char type, const char *text) {
  if (type == NOTIFICATIONS_FRAME) {
    snprintf(sent,sizeof sent,"%s",text);
    if (!strncmp(text,"open\t",5)) snprintf(opened_notice,sizeof opened_notice,"%s",text);
  }
}
void serial_poll(void) {}

static void draw(const char *path) {
  occlusion_begin(canvas,WIDTH,HEIGHT);
  occlusion_draw_scene();
  occlusion_finish(pixels);
  if (!path) return;
  FILE *file = fopen(path,"wb");
  assert(file);
  fprintf(file,"P6\n%d %d\n255\n",WIDTH,HEIGHT);
  for (size_t i = 0; i < WIDTH*HEIGHT; ++i) {
    fputc(pixels[i]>>16&255,file);
    fputc(pixels[i]>>8&255,file);
    fputc(pixels[i]&255,file);
  }
  assert(!fclose(file));
}

static void tap(int x, int y) {
  const struct Window *p = window_get(WIN_NOTIFICATIONS);
  assert(linux_surface_tap(p->x+2+x,p->y+36+y,WIDTH,BODY));
}

static void key(unsigned code) {
  on_key(code,true);
  on_key(code,false);
}

static void check_mode_cli(bool unlocked, const char *mode, long long end) {
  const struct passwd *user = getpwnam("agenticos");
  assert(user && user->pw_uid);
  int output[2];
  assert(!pipe2(output,O_CLOEXEC));
  pid_t child = fork();
  assert(child >= 0);
  if (!child) {
    assert(!setgid(user->pw_gid) && !setuid(user->pw_uid));
    assert(dup2(output[1],STDOUT_FILENO) == STDOUT_FILENO);
    execl("/opt/agenticos/agenticos","agenticos","--notification-mode","--json",(char *)NULL);
    _exit(127);
  }
  close(output[1]);
  uint64_t deadline = hal.millis()+4000;
  int status;
  for (;;) {
    struct pollfd events[DESKTOP_OPEN_FDS];
    desktop_open_waiters(events);
    assert(poll(events,DESKTOP_OPEN_FDS,10) >= 0 || errno == EINTR);
    desktop_open_poll(events,hal.millis(),unlocked);
    pid_t completed = waitpid(child,&status,WNOHANG);
    if (completed == child) break;
    assert(completed == 0 && hal.millis() < deadline);
  }
  assert(WIFEXITED(status) && WEXITSTATUS(status) == (unlocked ? 0 : 1));
  char result[128] = "", wanted[128], stamp[32] = "null";
  ssize_t size = read(output[0],result,sizeof result-1);
  close(output[0]);
  if (!unlocked) { assert(size == 0); return; }
  if (end) snprintf(stamp,sizeof stamp,"%lld",end);
  snprintf(wanted,sizeof wanted,"{\"enabled\":%s,\"mode\":\"%s\",\"until_unix_seconds\":%s}\n",
           !strcmp(mode,"off") ? "false" : "true",mode,stamp);
  assert(size > 0 && !strcmp(result,wanted));
}

static void check_schedule_cli(bool unlocked,const char *action,const char *wanted) {
  const struct passwd *user = getpwnam("agenticos");
  assert(user && user->pw_uid);
  int output[2];
  assert(!pipe2(output,O_CLOEXEC));
  pid_t child = fork();
  assert(child >= 0);
  if (!child) {
    assert(!setgid(user->pw_gid) && !setuid(user->pw_uid));
    assert(dup2(output[1],STDOUT_FILENO) == STDOUT_FILENO);
    char *const set[] = {"agenticos","--notification-schedule","set","22:00","07:00","weekdays","--json",NULL};
    char *other[] = {"agenticos","--notification-schedule","--json",NULL,NULL};
    if (action && !strcmp(action,"clear")) { other[2] = "clear"; other[3] = "--json"; }
    execv("/opt/agenticos/agenticos",action && !strcmp(action,"set") ? set : other);
    _exit(127);
  }
  close(output[1]);
  uint64_t deadline = hal.millis()+4000;
  int status;
  bool changed = false;
  for (;;) {
    struct pollfd events[DESKTOP_OPEN_FDS];
    desktop_open_waiters(events);
    assert(poll(events,DESKTOP_OPEN_FDS,10) >= 0 || errno == EINTR);
    desktop_open_poll(events,hal.millis(),unlocked);
    if (schedule_pending) {
      unsigned ticket, start, end, days;
      assert(unlocked && action && !changed);
      assert(sscanf(sent,"schedule\t%u\t%u\t%u\t%u",&ticket,&start,&end,&days) == 4);
      assert(ticket == schedule_pending);
      bool setting = !strcmp(action,"set");
      assert(start == (setting ? 1320u : 0u) && end == (setting ? 420u : 0u) && days == (setting ? 31u : 0u));
      char frame[64];
      snprintf(frame,sizeof frame,"schedule\t%u\t%u\t%u\t0",start,end,days);
      on_frame(NOTIFICATIONS_FRAME,frame);
      snprintf(frame,sizeof frame,"schedule-result\t%u\t1",ticket);
      on_frame(NOTIFICATIONS_FRAME,frame);
      changed = true;
    }
    pid_t completed = waitpid(child,&status,WNOHANG);
    if (completed == child) break;
    assert(completed == 0 && hal.millis() < deadline);
  }
  assert(WIFEXITED(status) && WEXITSTATUS(status) == (unlocked ? 0 : 1));
  char result[192] = "";
  ssize_t size = read(output[0],result,sizeof result-1);
  close(output[0]);
  if (!unlocked) { assert(size == 0 && !changed); return; }
  assert(size > 0 && strstr(result,wanted) && changed == (action != NULL));
}

static void check_schedule_calendar(void) {
  struct QuietSchedule rule = {1320,420,31,0};
  struct tm local = {.tm_year=126,.tm_mon=11,.tm_mday=11,.tm_wday=5,.tm_hour=21,.tm_min=59};
  assert(!schedule_local(&rule,local));
  local.tm_hour=22; local.tm_min=0;
  assert(schedule_local(&rule,local) == 20261211);
  local.tm_mday=12; local.tm_wday=6; local.tm_hour=6; local.tm_min=59;
  assert(schedule_local(&rule,local) == 20261211);
  rule.skip=20261211;
  assert(!schedule_local(&rule,local));
  rule.skip=0; local.tm_hour=7; local.tm_min=0;
  assert(!schedule_local(&rule,local));
  local.tm_hour=22;
  assert(!schedule_local(&rule,local));
  local=(struct tm){.tm_year=124,.tm_mon=2,.tm_mday=1,.tm_wday=5,.tm_hour=1};
  assert(schedule_local(&rule,local) == 20240229);
  rule=(struct QuietSchedule){480,540,127,0};
  local.tm_hour=8;
  assert(schedule_local(&rule,local) == 20240301);
  local.tm_hour=9;
  assert(!schedule_local(&rule,local));
}

int main(int argc, char **argv) {
  assert(argc == 2 && linux_font_load(argv[1]) >= 2);
  check_schedule_calendar();
  for (unsigned lang = 0; lang < UI_LANGUAGE_COUNT; ++lang) {
    desktop_set_language(lang);
    struct ControlRect buttons[3];
    focus_buttons(325-4,buttons);
    for (enum FocusMode mode = FOCUS_OFF; mode <= FOCUS_HOUR; ++mode)
      assert(text_width(tr(focus_captions[mode])) <= buttons[mode].w);
    for (int d = 0; d < 7; ++d)
      assert(text_width(tr(weekdays[d])) <= schedule_control(SCHEDULE_DAY+d,321).w);
    assert(text_width(tr(T_focus_schedule_remove)) <= schedule_control(SCHEDULE_REMOVE,321).w);
    assert(text_width(tr(T_focus_schedule_save)) <= schedule_control(SCHEDULE_SAVE,321).w);
  }
  desktop_set_language(1);
  draw(NULL);
  window_close(WIN_WIFI);
  on_frame(NOTIFICATIONS_FRAME,"badge\t2");
  assert(notification_unread());
  linux_status_tap(WIDTH-64-20,WIDTH);
  assert(window_focus() == WIN_NOTIFICATIONS && waiting && !strcmp(sent,"list"));
  const struct Window *p = window_get(WIN_NOTIFICATIONS);
  on_frame(NOTIFICATIONS_FRAME,"list\n3\t0\tpaused\t2026-12-05 22:44\t產出硬體驗收報告"
           "\n2\t0\tdone\t2026-12-05 22:41\t核對儲存空間和磁碟用量"
           "\n1\t1\tready\t2026-12-05 22:37\t整理桌面測試結果");
  assert(count == 3 && !waiting && notices[0].kind == T_notification_paused);
  draw(getenv("AOS_NOTIFICATION_SCREENSHOT"));
  key(KEY_DOWN);
  key(KEY_ENTER);
  assert(selected == 1 && !strcmp(sent,"open\t2"));
  char stamp[50];
  struct ControlRect card = notice_card(list_view_row(layout(p->w-4,p->h-40),0),0,time(NULL),stamp);
  struct ControlRect dismiss = dismiss_button(card);
  struct ControlRect dismiss_hint = occlusion_hint_box(WIN_NOTIFICATIONS,T_hint_remove_item);
  assert(dismiss_hint.x == p->x+2+dismiss.x && dismiss_hint.y == p->y+36+dismiss.y);
  tap(dismiss.x+10,dismiss.y+10);
  assert(!strcmp(sent,"dismiss\t3"));
  struct ControlRect mark = notice_action(card,&notices[0],true);
  tap(mark.x+12,mark.y+12);
  assert(!strcmp(sent,"read\t3"));
  struct ControlRect filter = filter_button(p->w-4);
  tap(filter.x+12,filter.y+12);
  assert(filter_unread && filtered_count() == 2);
  tap(filter.x+12,filter.y+12);
  assert(!filter_unread && filtered_count() == 3);
  selected = 0;
  struct ControlRect all = clear_button(p->w-4);
  tap(all.x+12,all.y+12);
  assert(!strcmp(sent,"dismiss-through\t3"));
  sent[0] = 0;
  on_key(KEY_LEFT_CTRL,true);
  on_key(KEY_LEFT_SHIFT,true);
  key(KEY_A);
  on_key(KEY_LEFT_SHIFT,false);
  on_key(KEY_LEFT_CTRL,false);
  assert(!strcmp(sent,"read-through\t3"));
  on_frame(NOTIFICATIONS_FRAME,"badge\t0");
  assert(!notification_unread());

  char long_list[4096] = "list";
  size_t bytes = strlen(long_list);
  for (int i = 24; i > 0; --i) {
    int written = snprintf(long_list+bytes,sizeof long_list-bytes,
                           "\n%d\t1\tdone\t2026-12-05 22:41\t舊通知 %d",i,i);
    assert(written > 0 && (size_t)written < sizeof long_list-bytes);
    bytes += (size_t)written;
  }
  on_frame(NOTIFICATIONS_FRAME,long_list);
  assert(count == 24 && notices[selected].id == 3);
  key(KEY_END);
  assert(selected == 23 && top > 0);
  size_t prior_top = top;
  linux_window_scroll(p->x+30,p->y+105,-3);
  assert(top < prior_top && scroll_bar_visible(&scroll));
  notification_view_tick(scroll.expires);
  assert(!scroll_bar_visible(&scroll));
  key(KEY_F5);
  notification_view_tick(opened+LOAD_MS);
  assert(failed && !waiting);
  draw(NULL);
  struct ControlRect retry = occlusion_hint_box(WIN_NOTIFICATIONS,T_notification_retry);
  assert(retry.w == 40 && retry.h == 34);
  tap(retry.x+retry.w/2-p->x-2,retry.y+retry.h/2-p->y-36);
  assert(waiting && !failed && !strcmp(sent,"list"));
  key(KEY_ESCAPE);
  assert(!p->open && !strcmp(sent,"close"));
  on_frame(NOTIFICATIONS_FRAME,long_list);
  assert(!count);
  on_key(KEY_LEFT_SUPER,true);
  on_key(KEY_LEFT_SHIFT,true);
  key(KEY_N);
  on_key(KEY_LEFT_SHIFT,false);
  on_key(KEY_LEFT_SUPER,false);
  assert(window_focus() == WIN_NOTIFICATIONS && !strcmp(sent,"list"));

  on_frame(NOTIFICATIONS_FRAME,"list\n24\t0\tdone\t2026-12-05 22:41\t檢查備份結果");
  on_frame(NOTIFICATIONS_FRAME,"focus\t0");
  assert(!notification_quiet());
  desktop_open_start();
  check_mode_cli(true,"off",0);
  draw(NULL);
  size_t bell_center = (size_t)14*WIDTH + (WIDTH-64-20);
  uint32_t normal_bell = pixels[bell_center];
  key(KEY_F6);
  assert(!strcmp(sent,"focus\tmanual") && focus_requested);
  on_frame(NOTIFICATIONS_FRAME,"focus\t1");
  assert(notification_quiet() && !focus_requested);
  draw(NULL);
  assert(pixels[bell_center] != normal_bell);
  check_mode_cli(true,"manual",0);
  check_mode_cli(false,"manual",0);
  key(KEY_F7);
  assert(!strcmp(sent,"focus\thour"));
  on_frame(NOTIFICATIONS_FRAME,"focus-error");
  assert(focus_error && !focus_requested && notification_quiet());
  struct ControlRect settings = options_button(p->w-4);
  tap(settings.x+12,settings.y+12);
  assert(focus_options);
  struct ControlRect buttons[3];
  focus_buttons(p->w-4,buttons);
  tap(buttons[FOCUS_HOUR].x+12,buttons[FOCUS_HOUR].y+12);
  assert(!strcmp(sent,"focus\thour") && focus_requested);
  char frame[64];
  long long end = (long long)time(NULL)+3600;
  snprintf(frame,sizeof frame,"focus\t2\t%lld",end);
  on_frame(NOTIFICATIONS_FRAME,frame);
  assert(notification_quiet() && !focus_error);
  check_mode_cli(true,"until",end);
  on_frame(NOTIFICATIONS_FRAME,"badge\t1");
  draw(getenv("AOS_NOTIFICATION_FOCUS_SCREENSHOT"));
  key(KEY_ESCAPE);
  on_frame(NOTIFICATIONS_FRAME,"banner\n25\t0\tdone\t2026-12-05 22:41\t勿擾期間的通知");
  assert(!banner_expires && latest_banner == 25);
  focus_end = 1;
  notification_view_tick(hal.millis());
  assert(focus_mode == FOCUS_OFF && !banner_expires);
  check_mode_cli(true,"off",0);

  on_frame(NOTIFICATIONS_FRAME,"schedule\t0\t0\t0\t0");
  check_schedule_cli(true,NULL,"\"enabled\":false");
  check_schedule_cli(false,"set",NULL);
  check_schedule_cli(true,"set","\"weekdays\":[\"mon\",\"tue\",\"wed\",\"thu\",\"fri\"]");
  check_schedule_cli(true,NULL,"\"start\":\"22:00\"");
  check_schedule_cli(true,"clear","\"enabled\":false");
  window_open(WIN_NOTIFICATIONS);
  key(KEY_F8);
  assert(schedule_edit && draft.start == 1320 && draft.end == 420 && draft.days == 127);
  int width = p->w-4, height = p->h-40;
  struct ControlRect start = schedule_control(SCHEDULE_START,width);
  tap(start.x+12,start.y+12);
  assert(schedule_field == SCHEDULE_START);
  struct ControlRect picker = picker_box(PICK_TIME,width,height-8);
  struct ControlRect preset = picker_item(&schedule_picker,picker,PICK_PRESET+2);
  tap(preset.x+8,preset.y+8);
  struct ControlRect done = picker_item(&schedule_picker,picker,PICK_OK);
  tap(done.x+8,done.y+8);
  assert(schedule_field < 0 && draft.start == 1080);
  key(KEY_RIGHT); key(KEY_RIGHT); key(KEY_SPACE);
  assert(draft.days == 126);
  draw(getenv("AOS_NOTIFICATION_SCHEDULE_SCREENSHOT"));
  struct ControlRect save = schedule_control(SCHEDULE_SAVE,width);
  tap(save.x+8,save.y+8);
  assert(schedule_pending && strstr(sent,"\t1080\t420\t126"));
  snprintf(frame,sizeof frame,"schedule-result\t%u\t1",schedule_pending);
  on_frame(NOTIFICATIONS_FRAME,"schedule\t1080\t420\t126\t0");
  on_frame(NOTIFICATIONS_FRAME,frame);
  assert(!schedule_pending && !schedule_edit);

  time_t now = time(NULL);
  struct tm local;
  assert(localtime_r(&now,&local));
  unsigned minute = (unsigned)(local.tm_hour*60+local.tm_min);
  snprintf(frame,sizeof frame,"schedule\t%u\t%u\t127\t0",(minute+1438)%1440,(minute+30)%1440);
  on_frame(NOTIFICATIONS_FRAME,frame);
  assert(notification_quiet());
  check_mode_cli(true,"scheduled",0);
  key(KEY_F6);
  assert(!strncmp(sent,"focus\toff\t",10) && strlen(sent) == 18);
  unsigned skipped = scheduled_now(now);
  snprintf(frame,sizeof frame,"schedule\t%u\t%u\t127\t%u",schedule.start,schedule.end,skipped);
  on_frame(NOTIFICATIONS_FRAME,frame);
  on_frame(NOTIFICATIONS_FRAME,"focus\t0");
  assert(!notification_quiet());
  key(KEY_ESCAPE);
  on_frame(NOTIFICATIONS_FRAME,"schedule\t0\t0\t0\t0");

  const struct ControlRect box = banner_box(WIDTH);
  on_frame(NOTIFICATIONS_FRAME,"banner\n26\t0\tdone\t2026-12-05 22:41\t已完成磁碟空間檢查");
  assert(banner_expires && banner.id == 26);
  draw(getenv("AOS_NOTIFICATION_BANNER_SCREENSHOT"));
  assert(linux_surface_tap(box.x+60,box.y+18,WIDTH,BODY));
  assert(!banner_expires && !strcmp(sent,"open\t26"));
  on_frame(NOTIFICATIONS_FRAME,"banner\n26\t0\tdone\t2026-12-05 22:41\t重複通知");
  assert(!banner_expires);
  on_frame(NOTIFICATIONS_FRAME,"banner\n27\t0\tdone\t2026-12-05 22:41\t關閉橫幅");
  assert(linux_surface_tap(box.x+box.w-20,box.y+18,WIDTH,BODY));
  assert(!banner_expires && !strcmp(sent,"open\t26"));
  on_frame(NOTIFICATIONS_FRAME,"banner\n28\t0\tdone\t2026-12-05 22:41\t逾時橫幅");
  assert(banner_expires);
  notification_view_tick(banner_expires);
  assert(!banner_expires);
  notification_view_frame("banner\n29\t0\treply_completed\t2026-12-05 22:41\t目前的回覆\tthread-a","thread-a");
  assert(!banner_expires && latest_banner == 29);
  notification_view_frame("banner\n30\t0\treply_failed\t2026-12-05 22:41\t另一段對話\tthread-b","thread-a");
  assert(banner_expires && banner.kind == T_notification_reply_failed && !strcmp(banner.thread,"thread-b"));
  assert(linux_surface_tap(box.x+60,box.y+18,WIDTH,BODY));
  assert(!banner_expires && !strcmp(opened_notice,"open\t30"));
  window_open(WIN_NOTIFICATIONS);
  on_frame(NOTIFICATIONS_FRAME,"list\n31\t0\treply_recovered\t2026-12-05 22:41\t接續檔案整理\tthread-c");
  assert(count == 1 && notice_open_label(&notices[0]) == T_notification_view_reply);
  draw(getenv("AOS_REPLY_NOTIFICATION_SCREENSHOT"));
  key(KEY_ENTER);
  assert(!window_get(WIN_NOTIFICATIONS)->open && !strcmp(opened_notice,"open\t31"));
  on_frame('@',"advanced");
  window_open(WIN_CALCULATOR);
  assert(window_content_visible(WIN_CALCULATOR));
  on_frame(NOTIFICATIONS_FRAME,"reveal-reply");
  assert(!window_content_visible(WIN_CALCULATOR));
  windows_desktop_restore();
  window_close(WIN_CALCULATOR);
  on_frame(NOTIFICATIONS_FRAME,"banner\n32\t0\tdone\t2026-12-05 22:41\t鎖定時清除橫幅");
  assert(banner_expires);
  keyboard_reset();
  assert(!banner_expires);
  puts("通知中心、計畫連結、橫幅、勿擾與 CLI 權限測試通過");
}
