#define _POSIX_C_SOURCE 200809L
#include "notification-view.h"
#include "clock-timer.h"
#include "collection.h"
#include "icons.h"
#include "power.h"
#include "shell-menu.h"
#include "strings.h"
#include "surface.h"
#include "windows.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { HISTORY_LIMIT = 64, TITLE_BYTES = 160, ROW_HEIGHT = 55, LOAD_MS = 8000, BANNER_MS = 6000 };
enum FocusMode { FOCUS_OFF, FOCUS_MANUAL, FOCUS_HOUR };
static struct Notice {
  unsigned long long id;
  unsigned kind;
  bool read;
  char time[17], title[TITLE_BYTES+1];
} notices[HISTORY_LIMIT];
static size_t count, top, selected;
static bool unread, waiting, failed;
static uint64_t opened;
static struct ScrollBarInput scroll;
static enum FocusMode focus_mode;
static time_t focus_end;
static bool focus_known, focus_error;
static uint64_t focus_requested;
static struct Notice banner;
static unsigned long long latest_banner;
static uint64_t banner_expires;

static void command(const char *action, unsigned long long id) {
  char out[48];
  snprintf(out,sizeof out,"%s\t%llu",action,id);
  send_frame(NOTIFICATIONS_FRAME,out);
}

void notification_view_open(void) {
  count = top = selected = 0;
  scroll = (struct ScrollBarInput){0};
  failed = false;
  waiting = true;
  opened = hal.millis();
  send_frame(NOTIFICATIONS_FRAME,"list");
  desktop_invalidate();
}

void notification_view_close(void) {
  waiting = false;
  scroll = (struct ScrollBarInput){0};
  send_frame(NOTIFICATIONS_FRAME,"close");
}

bool notification_unread(void) { return unread; }
bool notification_quiet(void) {
  return focus_mode == FOCUS_MANUAL || (focus_mode == FOCUS_HOUR && time(NULL) < focus_end);
}

size_t notification_focus_line(char *output,size_t capacity) {
  if (!focus_known) return 0;
  bool quiet = notification_quiet();
  int used = snprintf(output,capacity,"v1\t%d\t%lld\n",
                      quiet ? focus_mode : FOCUS_OFF,
                      quiet && focus_mode == FOCUS_HOUR ? (long long)focus_end : 0);
  return used > 0 && (size_t)used < capacity ? (size_t)used : 0;
}

void notification_banner_clear(void) {
  if (!banner_expires) return;
  banner_expires = 0;
  memset(&banner,0,sizeof banner);
  desktop_invalidate();
}

static bool banner_allowed(void) {
  return !notification_quiet() && linux_screen_awake() && !screen_guard_active() &&
         !power_waiting() && window_fullscreen_id() == WIN_NONE && !window_content_visible(WIN_NOTIFICATIONS);
}

static void clock_banner(const char *title,unsigned kind) {
  if (!banner_allowed()) return;
  banner = (struct Notice){.kind=kind};
  snprintf(banner.title,sizeof banner.title,"%s",*title ? title : tr(T_date_time));
  banner_expires = hal.millis()+BANNER_MS;
  desktop_invalidate();
}
void notification_timer_banner(const char *title) { clock_banner(title,T_timer_finished); }
void notification_alarm_banner(const char *title) { clock_banner(title,T_alarm_ringing); }

static bool decode_notice(struct Notice *notice, const char *line, size_t length) {
  char text[224], kind[8];
  if (!length || length >= sizeof text) return false;
  memcpy(text,line,length);
  text[length] = 0;
  int start = 0;
  unsigned read;
  if (sscanf(text,"%llu\t%u\t%7[^\t]\t%16[^\t]\t%n",&notice->id,&read,kind,notice->time,&start) != 4 ||
      !start || !notice->id || read > 1 || length-(size_t)start > TITLE_BYTES) return false;
  if (!strcmp(kind,"done")) notice->kind = T_notification_done;
  else if (!strcmp(kind,"ready")) notice->kind = T_notification_ready;
  else if (!strcmp(kind,"paused")) notice->kind = T_notification_paused;
  else return false;
  notice->read = read != 0;
  memcpy(notice->title,text+start,length-(size_t)start+1);
  return true;
}

static void focus_frame(const char *text) {
  enum FocusMode next;
  time_t end = 0;
  if (!strcmp(text,"0")) next = FOCUS_OFF;
  else if (!strcmp(text,"1")) next = FOCUS_MANUAL;
  else if (!strncmp(text,"2\t",2) && text[2] >= '1' && text[2] <= '9') {
    char *tail;
    errno = 0;
    long long stamp = strtoll(text+2,&tail,10);
    end = (time_t)stamp;
    if (*tail || errno == ERANGE || end != stamp) return;
    next = end > time(NULL) ? FOCUS_HOUR : FOCUS_OFF;
  } else return;
  focus_mode = next;
  focus_end = end;
  focus_known = true;
  focus_error = false;
  focus_requested = 0;
  if (notification_quiet()) notification_banner_clear();
}

void notification_view_frame(const char *text) {
  if (!strncmp(text,"badge\t",6)) {
    unsigned value;
    if (sscanf(text+6,"%u",&value) == 1) unread = value != 0;
    return;
  }
  if (!strncmp(text,"focus\t",6)) {
    focus_frame(text+6);
    return;
  }
  if (!strcmp(text,"focus-error")) {
    focus_requested = 0;
    focus_error = true;
    return;
  }
  if (!strncmp(text,"banner\n",7)) {
    struct Notice notice;
    if (!decode_notice(&notice,text+7,strlen(text+7)) || notice.read || notice.id <= latest_banner) return;
    latest_banner = notice.id;
    if (!banner_allowed()) return;
    banner = notice;
    banner_expires = hal.millis()+BANNER_MS;
    return;
  }
  if (strncmp(text,"list",4) || (text[4] && text[4] != '\n') || !window_get(WIN_NOTIFICATIONS)->open) return;
  unsigned long long keep = selected < count ? notices[selected].id : 0;
  count = 0;
  for (const char *line = text+4; *line && count < HISTORY_LIMIT;) {
    ++line;
    const char *end = strchr(line,'\n');
    if (!end) end = line+strlen(line);
    if (decode_notice(&notices[count],line,(size_t)(end-line))) ++count;
    line = end;
  }
  selected = selected < count ? selected : count ? count-1 : 0;
  for (size_t i = 0; keep && i < count; ++i) {
    if (notices[i].id == keep) { selected = i; break; }
  }
  waiting = failed = false;
}

static int list_top(void) { return focus_known ? 92 : 54; }

static struct ListView layout(int w, int h) {
  int start = list_top();
  struct ListView list = list_view((struct ControlRect){10,start,w-34,h-start-8},ROW_HEIGHT);
  size_t last = scroll_last(count,(size_t)list.rows);
  if (top > last) top = last;
  return list;
}

static struct ScrollBar bar(int w, struct ListView list) {
  return scroll_bar((struct ControlRect){w-22,list_top(),18,list.area.h},count,(size_t)list.rows,top);
}

static struct ControlRect read_button(int w) {
  return (struct ControlRect){w-52,focus_known ? 48 : 9,40,34};
}

static int empty_label_y(void) { return focus_known ? list_top()+10 : 29; }

static struct ControlRect retry_button(void) {
  return (struct ControlRect){16,empty_label_y()+33,40,34};
}

static struct ControlRect dismiss_button(struct ControlRect row) {
  return (struct ControlRect){row.x+row.w-41,row.y+10,36,34};
}

static const unsigned focus_captions[] = {T_focus_off,T_focus_manual,T_focus_hour};

static void focus_buttons(int w,struct ControlRect buttons[3]) {
  const int available = w-36, equal = available/3;
  int sizes[3], total = 0;
  bool even = true;
  for (unsigned i = 0; i < 3; ++i) {
    sizes[i] = text_width(tr(focus_captions[i]))+16;
    total += sizes[i];
    even = even && sizes[i] <= equal;
  }
  int x = 12, remaining = available;
  for (unsigned i = 0; i < 3; ++i) {
    int size = equal;
    if (i == 2) size = remaining;
    else if (!even && total <= available) size = sizes[i]+(available-total)/3;
    else if (!even) size = sizes[i]*available/total;
    buttons[i] = (struct ControlRect){x,9,size,33};
    x += size+6;
    remaining -= size;
  }
}

static void focus_draw(int w) {
  enum FocusMode current = notification_quiet() ? focus_mode : FOCUS_OFF;
  struct ControlRect buttons[3];
  focus_buttons(w,buttons);
  for (enum FocusMode mode = FOCUS_OFF; mode <= FOCUS_HOUR; ++mode) {
    struct ControlRect box = buttons[mode];
    control_face(box.x,box.y,box.w,box.h,mode == current);
    row_label(box.x,box.y,box.w,box.h,tr(focus_captions[mode]),mode == current ? PAPER : INK,1,true);
  }
  int right = count ? read_button(w).x-6 : w-12;
  if (focus_requested) linux_activity(14,55,ACCENT);
  else if (focus_error) label(13,57,tr(T_focus_save_error),DIM,1,right);
  else if (current == FOCUS_HOUR) {
    struct tm local;
    char stamp[16], title[90];
    if (localtime_r(&focus_end,&local) && strftime(stamp,sizeof stamp,"%H:%M",&local)) {
      snprintf(title,sizeof title,tr(T_focus_until),stamp);
      label(13,57,title,DIM,1,right);
    }
  }
}

static void request_focus(enum FocusMode mode) {
  static const char *const choices[] = {"focus\toff","focus\tmanual","focus\thour"};
  if (waiting || !focus_known || focus_requested) return;
  focus_requested = hal.millis()+LOAD_MS;
  focus_error = false;
  send_frame(NOTIFICATIONS_FRAME,choices[mode]);
  desktop_invalidate();
}

void notification_view_draw(int w, int h) {
  if (waiting) {
    window_draw_loading(WIN_NOTIFICATIONS,tr(T_notification_loading),opened,w);
    return;
  }
  if (focus_known) focus_draw(w);
  if (failed || !count) {
    label(16,empty_label_y(),tr(failed ? T_notification_unavailable : T_notification_empty),DIM,1,w-12);
    if (failed) control_icon_action(retry_button(),IC_RELOAD,T_notification_retry,false);
    return;
  }
  struct ControlRect all = read_button(w);
  control_icon_action(all,IC_CHECK,T_notification_read_all,false);
  struct ListView list = layout(w,h);
  for (int i = 0; i < list.rows && top+(size_t)i < count; ++i) {
    size_t n = top+(size_t)i;
    const struct Notice *notice = &notices[n];
    struct ControlRect row = list_view_row(list,i), dismiss = dismiss_button(row);
    list_view_row_draw(row,selected == n,(i&1) == 0);
    if (!notice->read) rounded(row.x+6,row.y+11,6,6,3,ACCENT);
    label(row.x+19,row.y+4,tr(notice->kind),notice->read ? DIM : ACCENT,1,dismiss.x-6);
    const char *stamp = notice->time;
    int stamp_x = dismiss.x-9-text_width(stamp);
    int label_end = row.x+27+text_width(tr(notice->kind));
    if (stamp_x <= label_end && strlen(stamp) == 16) {
      stamp += 11;
      stamp_x = dismiss.x-9-text_width(stamp);
    }
    if (stamp_x > label_end) label(stamp_x,row.y+4,stamp,DIM,1,dismiss.x-6);
    label(row.x+19,row.y+27,notice->title,INK,1,dismiss.x-7);
    linux_icon(IC_CLOSE,dismiss.x+8,dismiss.y+7,20,DIM,0);
    control_hint(dismiss,T_hint_remove_item);
  }
  scroll_bar_draw(bar(w,list),&scroll);
}

void notification_view_tap(int x, int y, int w, int h) {
  if (!waiting && focus_known) {
    struct ControlRect buttons[3];
    focus_buttons(w,buttons);
    for (enum FocusMode mode = FOCUS_OFF; mode <= FOCUS_HOUR; ++mode)
      if (control_contains(buttons[mode],x,y)) {
        request_focus(mode);
        return;
      }
  }
  if (failed && control_contains(retry_button(),x,y)) {
    notification_view_open();
    return;
  }
  if (!count) return;
  if (control_contains(read_button(w),x,y)) {
    command("read-through",notices[0].id);
    return;
  }
  struct ListView list = layout(w,h);
  if (scroll_bar_press(bar(w,list),&scroll,x,y,hal.millis(),&top)) { desktop_invalidate(); return; }
  int row = list_view_hit(list,x,y);
  if (row < 0 || top+(size_t)row >= count) return;
  selected = top+(size_t)row;
  bool dismiss = control_contains(dismiss_button(list_view_row(list,row)),x,y);
  command(dismiss ? "dismiss" : "open",notices[selected].id);
  desktop_invalidate();
}

static struct ControlRect banner_box(int w) {
  int width = w > 392 ? 368 : w-24;
  return (struct ControlRect){w-width-12,12,width,66};
}
static struct ControlRect banner_dismiss_button(struct ControlRect box) {
  return (struct ControlRect){box.x+box.w-38,box.y,38,36};
}
bool notification_banner_contains(int x,int y,int w) {
  return banner_expires && banner_allowed() && hal.millis() < banner_expires &&
         control_contains(banner_box(w),x,y);
}
bool notification_banner_dismiss_hit(int x,int y,int w,struct ControlRect *target) {
  *target = banner_dismiss_button(banner_box(w));
  return notification_banner_contains(x,y,w) && control_contains(*target,x,y);
}

void notification_banner_draw(int w) {
  if (!banner_expires || !banner_allowed() || hal.millis() >= banner_expires) return;
  struct ControlRect box = banner_box(w);
  int right = box.x+box.w;
  linux_protect_retained_regions();
  control_card(box.x,box.y,box.w,box.h);
  linux_icon(banner.id || banner.kind == T_alarm_ringing ? IC_BELL : IC_TIME,box.x+13,box.y+11,22,ACCENT,0);
  label(box.x+46,box.y+10,tr(banner.kind),INK,1,right-45);
  label(box.x+46,box.y+35,banner.title,DIM,1,right-45);
  struct ControlRect dismiss = banner_dismiss_button(box);
  linux_icon(IC_CLOSE,dismiss.x+10,dismiss.y+9,18,DIM,0);
}

bool notification_banner_tap(int x,int y,int w) {
  if (!notification_banner_contains(x,y,w)) return false;
  if (!control_contains(banner_dismiss_button(banner_box(w)),x,y)) {
    if (banner.id) command("open",banner.id);
    else {
      if (banner.kind == T_alarm_ringing) clock_timer_select_alarm();
      else clock_timer_select_countdown();
      linux_open_panel(WIN_TIME);
    }
  }
  notification_banner_clear();
  return true;
}

bool notification_view_key(unsigned key, bool down, bool read_all, int h) {
  struct ListView list = layout(0,h);
  int rows = list.rows > 0 ? list.rows : 1;
  int delta;
  switch (key) {
  case KEY_A:
    if (!read_all) return false;
    if (down && count) command("read-through",notices[0].id);
    return true;
  case KEY_ESCAPE:
    if (down) window_close(WIN_NOTIFICATIONS);
    return true;
  case KEY_F5:
    if (down) notification_view_open();
    return true;
  case KEY_F6: case KEY_F7:
    if (!focus_known) return false;
    if (down) request_focus(key == KEY_F7 ? FOCUS_HOUR : notification_quiet() ? FOCUS_OFF : FOCUS_MANUAL);
    return true;
  case KEY_ENTER: case KEY_KP_ENTER: case KEY_DELETE:
    if (down && count) command(key == KEY_DELETE ? "dismiss" : "open",notices[selected].id);
    return true;
  case KEY_UP: delta = -1; break;
  case KEY_DOWN: delta = 1; break;
  case KEY_PAGEUP: delta = -rows; break;
  case KEY_PAGEDOWN: delta = rows; break;
  case KEY_HOME: delta = -HISTORY_LIMIT; break;
  case KEY_END: delta = HISTORY_LIMIT; break;
  default: return false;
  }
  if (down && count) {
    selected = scroll_step(selected,count-1,delta);
    if (selected < top) top = selected;
    if (selected >= top+(size_t)rows) top = selected-(size_t)rows+1;
    scroll_bar_show(&scroll,hal.millis());
    desktop_invalidate();
  }
  return true;
}

void notification_view_scroll(int lines, int h) {
  struct ListView list = layout(0,h);
  top = scroll_step(top,scroll_last(count,(size_t)list.rows),lines);
  scroll_bar_show(&scroll,hal.millis());
  desktop_invalidate();
}

bool notification_view_motion(int y, bool down, int w, int h) {
  if (!scroll.dragging) return false;
  if (scroll_bar_motion(bar(w,layout(w,h)),&scroll,y,down,hal.millis(),&top)) desktop_invalidate();
  return true;
}

void notification_view_hover(int x, int y, int w, int h) {
  if (scroll_bar_hover(bar(w,layout(w,h)),&scroll,x,y,hal.millis())) desktop_invalidate();
}

void notification_view_tick(uint64_t now) {
  bool redraw = scroll_bar_tick(&scroll,now);
  if (focus_mode == FOCUS_HOUR && !notification_quiet()) {
    focus_mode = FOCUS_OFF;
    focus_end = 0;
    desktop_invalidate();
  }
  if (focus_requested && now >= focus_requested) {
    focus_requested = 0;
    focus_error = true;
    redraw = true;
  }
  if (banner_expires && (now >= banner_expires || !banner_allowed()))
    notification_banner_clear();
  if (waiting && now-opened >= LOAD_MS) {
    waiting = false;
    failed = true;
    redraw = true;
  }
  if (redraw && window_content_visible(WIN_NOTIFICATIONS)) desktop_invalidate();
}
