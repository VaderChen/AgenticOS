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

enum { HISTORY_LIMIT = 64, TITLE_BYTES = 160, ROW_HEIGHT = 110, LOAD_MS = 8000, BANNER_MS = 6000 };
enum FocusMode { FOCUS_OFF, FOCUS_MANUAL, FOCUS_HOUR };
static struct Notice {
  unsigned long long id;
  unsigned kind;
  bool read;
  char time[17], title[TITLE_BYTES+1];
} notices[HISTORY_LIMIT];
static size_t count, top, selected;
static bool waiting, failed, filter_unread, focus_options;
static unsigned unread;
static uint64_t opened, age_updated;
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
  failed = focus_options = false;
  waiting = true;
  opened = hal.millis();
  age_updated = opened;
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
    if (sscanf(text+6,"%u",&value) == 1) unread = value;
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

static size_t filtered_count(void) {
  size_t total = 0;
  for (size_t i = 0; i < count; ++i) total += !filter_unread || !notices[i].read;
  return total;
}
static size_t filtered_index(size_t position) {
  for (size_t i = 0; i < count; ++i)
    if ((!filter_unread || !notices[i].read) && position-- == 0) return i;
  return count;
}
static size_t filtered_position(size_t index) {
  size_t position = 0;
  for (size_t i = 0; i < index && i < count; ++i) position += !filter_unread || !notices[i].read;
  return position;
}
static int list_top(void) { return focus_options ? 146 : 93; }

static struct ListView layout(int w, int h) {
  int start = list_top();
  struct ListView list = list_view((struct ControlRect){12,start,w-36,h-start-32},ROW_HEIGHT);
  size_t last = scroll_last(filtered_count(),(size_t)list.rows);
  if (top > last) top = last;
  return list;
}

static struct ScrollBar bar(int w, struct ListView list) {
  return scroll_bar((struct ControlRect){w-22,list_top(),18,list.area.h},filtered_count(),(size_t)list.rows,top);
}
static struct ControlRect filter_button(int w) { return control_quick_button(w-52,8); }
static struct ControlRect options_button(int w) { return control_quick_button(w-98,8); }
static struct ControlRect clear_button(int w) {
  int width = text_width(tr(T_notification_clear))+18;
  if (width > w-188) width = w-188;
  return (struct ControlRect){w-106-width,8,width,36};
}
static struct ControlRect quiet_button(int w) {
  unsigned title = notification_quiet() ? T_notification_quiet_on : T_notification_quiet_off;
  int width = text_width(tr(title))+45;
  return (struct ControlRect){12,49,width < w-24 ? width : w-24,33};
}
static int empty_label_y(void) { return list_top()+10; }
static struct ControlRect retry_button(void) {
  return (struct ControlRect){16,empty_label_y()+33,40,34};
}

static void notice_time(const struct Notice *notice,time_t now,char text[50]) {
  unsigned year,month,day,hour,minute;
  char extra;
  if (sscanf(notice->time,"%4u-%2u-%2u %2u:%2u%c",&year,&month,&day,&hour,&minute,&extra) == 5 &&
      year >= 1970 && year < 10000 && month >= 1 && month <= 12 && day >= 1 && day <= 31 &&
      hour <= 23 && minute <= 59) {
    struct tm local = {.tm_year=(int)year-1900,.tm_mon=(int)month-1,.tm_mday=(int)day,
                       .tm_hour=(int)hour,.tm_min=(int)minute,.tm_isdst=-1};
    time_t stamp = mktime(&local);
    double age = difftime(now,stamp);
    if (stamp >= 0 && age >= 0 && age < 24*3600) {
      unsigned minutes = (unsigned)age/60;
      snprintf(text,50,tr(!minutes ? T_notification_now :
               minutes < 60 ? T_notification_minutes : T_notification_hours),minutes < 60 ? minutes : minutes/60);
      return;
    }
  }
  snprintf(text,50,"%.10s",notice->time);
}

static struct ControlRect dismiss_button(struct ControlRect row) {
  return (struct ControlRect){row.x+row.w-40,row.y+5,34,30};
}
static struct ControlRect notice_action(struct ControlRect card,bool mark) {
  int x = card.x+53, width = text_width(tr(T_notification_view_plan))+18;
  if (mark) { x += width+7; width = text_width(tr(T_notification_mark))+18; }
  return (struct ControlRect){x,card.y+card.h-33,width,26};
}
static struct ControlRect notice_card(struct ControlRect row,size_t position,time_t now,char stamp[50]) {
  size_t index = filtered_index(position);
  notice_time(&notices[index],now,stamp);
  if (position > top) {
    char previous[50];
    notice_time(&notices[filtered_index(position-1)],now,previous);
    if (!strcmp(previous,stamp)) stamp[0] = 0;
  }
  int heading = *stamp ? 24 : 0;
  return (struct ControlRect){row.x,row.y+heading,row.w,row.h-heading-7};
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
    buttons[i] = (struct ControlRect){x,89,size,33};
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
  int right = w-12;
  if (focus_requested) linux_activity(14,124,ACCENT);
  else if (focus_error) label(13,125,tr(T_focus_save_error),DIM,1,right);
  else if (current == FOCUS_HOUR) {
    struct tm local;
    char stamp[16], title[90];
    if (localtime_r(&focus_end,&local) && strftime(stamp,sizeof stamp,"%H:%M",&local)) {
      snprintf(title,sizeof title,tr(T_focus_until),stamp);
      label(13,125,title,DIM,1,right);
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
void notification_toggle_quiet(void) {
  if (!focus_known) {
    focus_requested=hal.millis()+LOAD_MS;
    send_frame(NOTIFICATIONS_FRAME,"focus\tmanual");
    desktop_invalidate();
  } else request_focus(notification_quiet() ? FOCUS_OFF : FOCUS_MANUAL);
}


void notification_view_draw(int w, int h) {
  char badge[24], summary[90];
  snprintf(badge,sizeof badge,"%u",unread);
  int badge_width = text_width(badge)+37;
  control_row(12,12,badge_width,28,false);
  linux_icon(IC_BELL,19,17,18,unread ? ACCENT : DIM,0);
  row_label(40,12,badge_width-29,28,badge,INK,1,true);
  struct ControlRect clear = clear_button(w), quiet = quiet_button(w);
  control_face(clear.x,clear.y,clear.w,clear.h,false);
  row_label(clear.x+3,clear.y,clear.w-6,clear.h,tr(T_notification_clear),count ? INK : DIM,1,true);
  control_icon_action(options_button(w),IC_SETTINGS,T_notification_settings,focus_options);
  control_icon_action(filter_button(w),IC_LIST_VIEW,
                      filter_unread ? T_notification_show_all : T_notification_only_unread,filter_unread);
  if (focus_known) {
    bool active = notification_quiet();
    unsigned title = active ? T_notification_quiet_on : T_notification_quiet_off;
    control_face(quiet.x,quiet.y,quiet.w,quiet.h,active);
    unsigned color = active ? ON_ACCENT : INK;
    linux_icon(IC_NIGHT_LIGHT,quiet.x+9,quiet.y+8,17,color,0);
    row_label(quiet.x+32,quiet.y,quiet.w-38,quiet.h,tr(title),color,1,false);
    control_hint(quiet,title);
    if (focus_options) focus_draw(w);
    else if (focus_requested) linux_activity(quiet.x+quiet.w+6,quiet.y+7,ACCENT);
  }
  rect(12,list_top()-6,w-24,1,LINE);
  size_t total = filtered_count();
  if (!total || waiting || failed) {
    unsigned title = waiting ? T_notification_loading : failed ? T_notification_unavailable :
                     filter_unread ? T_notification_no_unread : T_notification_empty;
    label(16,empty_label_y(),tr(title),DIM,1,w-12);
    if (waiting) linux_activity(w-32,empty_label_y(),ACCENT);
    if (failed) control_icon_action(retry_button(),IC_RELOAD,T_notification_retry,false);
  } else {
    struct ListView list = layout(w,h);
    time_t now = time(NULL);
    for (int i = 0; i < list.rows && top+(size_t)i < total; ++i) {
      size_t pos = top+(size_t)i, index = filtered_index(pos);
      const struct Notice *notice = &notices[index];
      char stamp[50];
      struct ControlRect row = list_view_row(list,i), card = notice_card(row,pos,now,stamp);
      struct ControlRect dismiss = dismiss_button(card);
      if (*stamp) row_label_pixels(row.x,row.y,row.w,22,stamp,DIM,13,false);
      control_card(card.x,card.y,card.w,card.h);
      if (selected == index) rounded(card.x+3,card.y+11,3,card.h-22,1,ACCENT);
      linux_icon(IC_PLAN,card.x+14,card.y+15,25,notice->read ? DIM : ACCENT,0);
      row_label_pixels(card.x+53,card.y+4,dismiss.x-card.x-59,25,tr(notice->kind),INK,15,false);
      row_label_pixels(card.x+53,card.y+29,card.w-66,21,notice->title,DIM,13,false);
      linux_icon(IC_CLOSE,dismiss.x+8,dismiss.y+7,17,DIM,0);
      control_hint(dismiss,T_hint_remove_item);
      for (int mark = 0; mark <= !notice->read; ++mark) {
        struct ControlRect action = notice_action(card,mark != 0);
        control_face(action.x,action.y,action.w,action.h,!mark);
        row_label(action.x,action.y,action.w,action.h,
                  tr(mark ? T_notification_mark : T_notification_view_plan),mark ? INK : ON_ACCENT,1,true);
      }
    }
    scroll_bar_draw(bar(w,list),&scroll);
  }
  snprintf(summary,sizeof summary,tr(T_notification_total),(unsigned)total);
  rect(12,h-30,w-24,1,LINE);
  row_label(12,h-29,w-24,27,summary,DIM,1,false);
}

void notification_view_tap(int x, int y, int w, int h) {
  if (control_contains(options_button(w),x,y) && focus_known) {
    focus_options = !focus_options;
    desktop_invalidate();
    return;
  }
  if (control_contains(filter_button(w),x,y)) {
    filter_unread = !filter_unread;
    top = 0;
    selected = filtered_index(0);
    desktop_invalidate();
    return;
  }
  if (focus_known && control_contains(quiet_button(w),x,y)) {
    request_focus(notification_quiet() ? FOCUS_OFF : FOCUS_MANUAL);
    return;
  }
  if (focus_options) {
    struct ControlRect buttons[3];
    focus_buttons(w,buttons);
    for (enum FocusMode mode = FOCUS_OFF; mode <= FOCUS_HOUR; ++mode)
      if (control_contains(buttons[mode],x,y)) { request_focus(mode); return; }
  }
  if (failed && control_contains(retry_button(),x,y)) {
    notification_view_open();
    return;
  }
  if (!waiting && !failed && count && control_contains(clear_button(w),x,y)) {
    command("dismiss-through",notices[0].id);
    return;
  }
  struct ListView list = layout(w,h);
  if (scroll_bar_press(bar(w,list),&scroll,x,y,hal.millis(),&top)) { desktop_invalidate(); return; }
  int row = list_view_hit(list,x,y);
  size_t position = row < 0 ? filtered_count() : top+(size_t)row;
  if (position >= filtered_count()) return;
  char stamp[50];
  struct ControlRect card = notice_card(list_view_row(list,row),position,time(NULL),stamp);
  if (!control_contains(card,x,y)) return;
  selected = filtered_index(position);
  const char *action = control_contains(dismiss_button(card),x,y) ? "dismiss" :
                       !notices[selected].read && control_contains(notice_action(card,true),x,y) ? "read" : "open";
  command(action,notices[selected].id);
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
    if (down && selected < count && (!filter_unread || !notices[selected].read))
      command(key == KEY_DELETE ? "dismiss" : "open",notices[selected].id);
    return true;
  case KEY_UP: delta = -1; break;
  case KEY_DOWN: delta = 1; break;
  case KEY_PAGEUP: delta = -rows; break;
  case KEY_PAGEDOWN: delta = rows; break;
  case KEY_HOME: delta = -HISTORY_LIMIT; break;
  case KEY_END: delta = HISTORY_LIMIT; break;
  default: return false;
  }
  size_t visible = filtered_count();
  if (down && visible) {
    size_t position = scroll_step(filtered_position(selected),visible-1,delta);
    selected = filtered_index(position);
    if (position < top) top = position;
    if (position >= top+(size_t)rows) top = position-(size_t)rows+1;
    scroll_bar_show(&scroll,hal.millis());
    desktop_invalidate();
  }
  return true;
}

void notification_view_scroll(int lines, int h) {
  struct ListView list = layout(0,h);
  top = scroll_step(top,scroll_last(filtered_count(),(size_t)list.rows),lines);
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
  if (count && now-age_updated >= 60000) {
    age_updated = now;
    redraw = true;
  }
  if (redraw && window_content_visible(WIN_NOTIFICATIONS)) desktop_invalidate();
}
