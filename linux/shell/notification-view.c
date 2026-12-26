#define _POSIX_C_SOURCE 200809L
#include "notification-view.h"
#include "../clock/clock-timer.h"
#include "../ui/collection.h"
#include "../ui/date-time-picker.h"
#include "desktop-open.h"
#include "../ui/icons.h"
#include "power.h"
#include "shell-menu.h"
#include "strings.h"
#include "../ui/surface.h"
#include "windows.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { HISTORY_LIMIT = 64, TITLE_BYTES = 160, ROW_HEIGHT = 110, LOAD_MS = 8000, BANNER_MS = 6000 };
enum FocusMode { FOCUS_OFF, FOCUS_MANUAL, FOCUS_HOUR, FOCUS_SCHEDULE };
struct QuietSchedule { unsigned start,end,days,skip; };
static struct QuietSchedule schedule, draft;
static struct DateTimePicker schedule_picker;
static bool schedule_known, schedule_edit, schedule_error, schedule_uncertain, last_quiet;
static int schedule_selection, schedule_field = -1;
static unsigned schedule_serial, schedule_pending, schedule_edit_ticket;
static uint64_t schedule_deadline;
static time_t schedule_minute = (time_t)-1;
static unsigned schedule_occurrence;
static struct Notice {
  unsigned long long id;
  unsigned kind;
  bool read;
  char time[17], title[TITLE_BYTES+1], thread[24];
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
  schedule_edit = false;
  schedule_edit_ticket = 0;
  schedule_field = -1;
  waiting = true;
  opened = hal.millis();
  age_updated = opened;
  send_frame(NOTIFICATIONS_FRAME,"list");
  desktop_invalidate();
}

void notification_view_close(void) {
  waiting = false;
  schedule_edit = false;
  schedule_edit_ticket = 0;
  schedule_field = -1;
  scroll = (struct ScrollBarInput){0};
  send_frame(NOTIFICATIONS_FRAME,"close");
}

bool notification_unread(void) { return unread; }
static bool schedule_valid(unsigned start,unsigned end,unsigned days) {
  return start < 1440 && end < 1440 && start != end && days && days <= 127;
}

static unsigned schedule_local(const struct QuietSchedule *rule,struct tm local) {
  unsigned minute = (unsigned)(local.tm_hour*60+local.tm_min);
  int weekday = (local.tm_wday+6)%7;
  int year = local.tm_year+1900, month = local.tm_mon+1, day = local.tm_mday;
  if (rule->start > rule->end && minute < rule->end) {
    weekday = (weekday+6)%7;
    if (!--day) {
      if (!--month) { month = 12; --year; }
      day = picker_days(year,month);
    }
  } else if (minute < rule->start || (rule->start < rule->end && minute >= rule->end)) return 0;
  unsigned date = (unsigned)(year*10000+month*100+day);
  return (rule->days & (1u<<weekday)) && date != rule->skip ? date : 0;
}

static unsigned scheduled_now(time_t now) {
  if (!schedule.days) return 0;
  if (now/60 != schedule_minute) {
    struct tm local;
    schedule_minute = now/60;
    schedule_occurrence = localtime_r(&now,&local) ? schedule_local(&schedule,local) : 0;
  }
  return schedule_occurrence;
}

void notification_clock_zone_changed(void) { schedule_minute = (time_t)-1; }

static enum FocusMode current_focus(void) {
  if (focus_mode == FOCUS_MANUAL) return FOCUS_MANUAL;
  if (focus_mode == FOCUS_OFF && !schedule.days) return FOCUS_OFF;
  time_t now = time(NULL);
  if (focus_mode == FOCUS_HOUR && now < focus_end) return FOCUS_HOUR;
  return scheduled_now(now) ? FOCUS_SCHEDULE : FOCUS_OFF;
}

bool notification_quiet(void) {
  return current_focus() != FOCUS_OFF;
}

size_t notification_focus_line(char *output,size_t capacity) {
  if (!focus_known) return 0;
  enum FocusMode mode = current_focus();
  int used = snprintf(output,capacity,"v1\t%d\t%lld\n",
                      mode,mode == FOCUS_HOUR ? (long long)focus_end : 0);
  return used > 0 && (size_t)used < capacity ? (size_t)used : 0;
}

size_t notification_schedule_line(char *output,size_t capacity) {
  if (!schedule_known) return 0;
  int used = snprintf(output,capacity,"v1\t%u\t%u\t%u\t%d\n",
                      schedule.start,schedule.end,schedule.days,scheduled_now(time(NULL)) != 0);
  return used > 0 && (size_t)used < capacity ? (size_t)used : 0;
}

bool notification_schedule_busy(void) { return schedule_pending != 0; }

unsigned notification_request_schedule(unsigned start,unsigned end,unsigned days) {
  if (!schedule_known || schedule_pending ||
      ((start || end || days) && !schedule_valid(start,end,days))) return 0;
  if (!++schedule_serial) ++schedule_serial;
  schedule_pending = schedule_serial;
  schedule_deadline = hal.millis()+LOAD_MS;
  schedule_error = schedule_uncertain = false;
  char out[56];
  snprintf(out,sizeof out,"schedule\t%u\t%u\t%u\t%u",schedule_pending,start,end,days);
  send_frame(NOTIFICATIONS_FRAME,out);
  desktop_invalidate();
  return schedule_pending;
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
  char text[TITLE_BYTES+96], kind[17];
  if (!length || length >= sizeof text) return false;
  memcpy(text,line,length);
  text[length] = 0;
  int start = 0;
  unsigned read;
  if (sscanf(text,"%llu\t%u\t%16[^\t]\t%16[^\t]\t%n",&notice->id,&read,kind,notice->time,&start) != 4 ||
      !start || !notice->id || read > 1) return false;
  if (!strcmp(kind,"done")) notice->kind = T_notification_done;
  else if (!strcmp(kind,"ready")) notice->kind = T_notification_ready;
  else if (!strcmp(kind,"paused")) notice->kind = T_notification_paused;
  else if (!strcmp(kind,"reply_completed")) notice->kind = T_notification_reply_completed;
  else if (!strcmp(kind,"reply_failed")) notice->kind = T_notification_reply_failed;
  else if (!strcmp(kind,"reply_recovered")) notice->kind = T_notification_reply_recovered;
  else return false;
  notice->thread[0] = 0;
  char *title = text+start, *thread = strchr(title,'\t');
  if (!strncmp(kind,"reply_",6)) {
    if (!thread || !thread[1] || strlen(thread+1) >= sizeof notice->thread || strchr(thread+1,'\t')) return false;
    *thread++ = 0;
    memcpy(notice->thread,thread,strlen(thread)+1);
  } else if (thread) return false;
  size_t title_size = strlen(title);
  if (title_size > TITLE_BYTES) return false;
  notice->read = read != 0;
  memcpy(notice->title,title,title_size+1);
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

static void schedule_frame(const char *text) {
  struct QuietSchedule next;
  int length = 0;
  if (sscanf(text,"%u\t%u\t%u\t%u%n",&next.start,&next.end,&next.days,&next.skip,&length) != 4 ||
      !length || text[length]) return;
  if ((!next.days && (next.start || next.end || next.skip)) ||
      (next.days && !schedule_valid(next.start,next.end,next.days))) return;
  if (schedule_known && schedule.start == next.start && schedule.end == next.end &&
      schedule.days == next.days && schedule.skip == next.skip) return;
  schedule_known = true;
  schedule = next;
  schedule_minute = (time_t)-1;
  if (notification_quiet()) notification_banner_clear();
}

static void schedule_result(const char *text) {
  unsigned ticket,saved;
  int length = 0;
  if (sscanf(text,"%u\t%u%n",&ticket,&saved,&length) != 2 || !length ||
      text[length] || saved > 1 || !ticket || ticket != schedule_pending) return;
  schedule_pending = 0;
  schedule_error = !saved;
  if (saved && schedule_edit_ticket == ticket) {
    schedule_edit = false;
    schedule_field = -1;
  }
  schedule_edit_ticket = 0;
  desktop_open_schedule_response(ticket,saved != 0);
  desktop_invalidate();
}

void notification_view_frame(const char *text,const char *visible_thread) {
  if (!strncmp(text,"badge\t",6)) {
    unsigned value;
    if (sscanf(text+6,"%u",&value) == 1) unread = value;
    return;
  }
  if (!strncmp(text,"focus\t",6)) {
    focus_frame(text+6);
    return;
  }
  if (!strncmp(text,"schedule\t",9)) {
    schedule_frame(text+9);
    return;
  }
  if (!strncmp(text,"schedule-result\t",16)) {
    schedule_result(text+16);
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
    if (notice.thread[0] && visible_thread && !strcmp(notice.thread,visible_thread)) return;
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
static int list_top(void) { return focus_options ? (schedule_known ? 191 : 146) : 93; }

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
static unsigned notice_open_label(const struct Notice *notice) {
  return notice->thread[0] ? T_notification_view_reply : T_notification_view_plan;
}
static struct ControlRect notice_action(struct ControlRect card,const struct Notice *notice,bool mark) {
  int x = card.x+53, width = text_width(tr(notice_open_label(notice)))+18;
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
  enum FocusMode current = current_focus();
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
  else if (current == FOCUS_SCHEDULE) label(13,125,tr(T_focus_schedule_active),DIM,1,right);
  else if (current == FOCUS_HOUR) {
    struct tm local;
    char stamp[16], title[90];
    if (localtime_r(&focus_end,&local) && strftime(stamp,sizeof stamp,"%H:%M",&local)) {
      snprintf(title,sizeof title,tr(T_focus_until),stamp);
      label(13,125,title,DIM,1,right);
    }
  }
}

enum ScheduleControl { SCHEDULE_START,SCHEDULE_END,SCHEDULE_DAY,SCHEDULE_REMOVE=SCHEDULE_DAY+7,
                       SCHEDULE_CANCEL,SCHEDULE_SAVE,SCHEDULE_CONTROLS };
static const unsigned weekdays[] = {
  T_alarm_mon,T_alarm_tue,T_alarm_wed,T_alarm_thu,T_alarm_fri,T_alarm_sat,T_alarm_sun
};

static struct ControlRect schedule_button(int w) { return (struct ControlRect){12,142,w-24,36}; }

static void schedule_row(int w) {
  struct ControlRect r = schedule_button(w);
  char stamp[32];
  if (schedule.days)
    snprintf(stamp,sizeof stamp,"%02u:%02u – %02u:%02u",
             schedule.start/60,schedule.start%60,schedule.end/60,schedule.end%60);
  else snprintf(stamp,sizeof stamp,"%s",tr(T_focus_schedule_disabled));
  int width = text_width(stamp)+8;
  if (width > r.w/2) width = r.w/2;
  control_face(r.x,r.y,r.w,r.h,false);
  row_label_pixels(r.x+10,r.y,r.w-width-44,r.h,tr(T_focus_schedule),INK,14,false);
  row_label_pixels(r.x+r.w-width-29,r.y,width,r.h,stamp,DIM,13,false);
  linux_icon(IC_FORWARD,r.x+r.w-23,r.y+10,16,DIM,0);
  control_hint(r,T_focus_schedule);
}

static struct ControlRect schedule_control(int item,int w) {
  if (item < SCHEDULE_DAY) {
    int width = (w-34)/2;
    return (struct ControlRect){12+item*(width+10),68,width,36};
  }
  if (item < SCHEDULE_REMOVE) {
    int cell = (w-20)/7;
    return (struct ControlRect){12+(item-SCHEDULE_DAY)*cell,139,cell-4,34};
  }
  int width = (w-36)/3;
  return (struct ControlRect){12+(item-SCHEDULE_REMOVE)*(width+6),202,width,36};
}

static bool schedule_control_enabled(int item) {
  if (item == SCHEDULE_SAVE)
    return !schedule_pending && schedule_valid(draft.start,draft.end,draft.days);
  if (item == SCHEDULE_REMOVE) return !schedule_pending && schedule.days;
  return true;
}

static void schedule_editor_draw(int w,int h) {
  row_label(12,6,w-24,30,tr(T_focus_schedule),INK,1,false);
  for (int item = 0; item < SCHEDULE_CONTROLS; ++item) {
    struct ControlRect r = schedule_control(item,w);
    bool selected = schedule_field < 0 && schedule_selection == item;
    if (item < SCHEDULE_DAY) {
      bool start = item == SCHEDULE_START;
      row_label(r.x,41,r.w,25,tr(start ? T_focus_schedule_start : T_focus_schedule_end),DIM,1,false);
      picker_time_field(r,start ? draft.start : draft.end,selected,schedule_field == item);
    } else {
      bool day = item < SCHEDULE_REMOVE;
      bool enabled = schedule_control_enabled(item);
      bool active = day ? (draft.days & (1u<<(item-SCHEDULE_DAY))) != 0 : enabled && item == SCHEDULE_SAVE;
      unsigned title = day ? weekdays[item-SCHEDULE_DAY] : item == SCHEDULE_REMOVE ? T_focus_schedule_remove :
                       item == SCHEDULE_CANCEL ? T_cancel_action : T_focus_schedule_save;
      if (selected) control_focus_outline(r);
      control_face(r.x,r.y,r.w,r.h,active);
      row_label(r.x,r.y,r.w,r.h,tr(title),active ? ON_ACCENT : enabled ? INK : DIM,1,true);
      control_hint(r,title);
    }
  }
  row_label(12,111,w-24,25,tr(T_alarm_repeat),DIM,1,false);
  if (schedule_pending) linux_activity(14,177,ACCENT);
  else if (schedule_error || schedule_uncertain)
    row_label_pixels(12,176,w-24,24,tr(schedule_error ? T_focus_save_error : T_focus_schedule_pending),DIM,13,false);
  else if (draft.start > draft.end)
    row_label_pixels(12,176,w-24,24,tr(T_focus_schedule_overnight),DIM,13,false);
  if (schedule_field >= 0) picker_draw(&schedule_picker,picker_box(PICK_TIME,w,h-8));
}

static void schedule_editor_open(void) {
  if (!schedule_known) return;
  draft = schedule.days ? schedule : (struct QuietSchedule){22*60,7*60,127,0};
  schedule_selection = SCHEDULE_START;
  schedule_field = -1;
  schedule_error = schedule_uncertain = false;
  schedule_edit = focus_options = true;
  scroll = (struct ScrollBarInput){0};
  desktop_invalidate();
}

static void schedule_editor_choose(int item) {
  schedule_selection = item;
  if (item < SCHEDULE_DAY) {
    unsigned minute = item == SCHEDULE_START ? draft.start : draft.end;
    schedule_field = item;
    picker_open(&schedule_picker,PICK_TIME,(struct PickerValue){.hour=(int)(minute/60),.minute=(int)(minute%60)});
  } else if (item < SCHEDULE_REMOVE) draft.days ^= 1u<<(item-SCHEDULE_DAY);
  else if (item == SCHEDULE_CANCEL) schedule_edit = false;
  else if (schedule_control_enabled(item))
    schedule_edit_ticket = item == SCHEDULE_REMOVE ? notification_request_schedule(0,0,0) :
                           notification_request_schedule(draft.start,draft.end,draft.days);
  desktop_invalidate();
}

static void schedule_picker_result(enum PickerResult result) {
  if (result == PICK_CONFIRMED) {
    unsigned minute = (unsigned)(schedule_picker.value.hour*60+schedule_picker.value.minute);
    if (schedule_field == SCHEDULE_START) draft.start = minute;
    else draft.end = minute;
  }
  if (result != PICK_EDITING) schedule_field = -1;
  desktop_invalidate();
}

static void request_focus(enum FocusMode mode) {
  static const char *const choices[] = {"focus\toff","focus\tmanual","focus\thour"};
  if (waiting || !focus_known || focus_requested) return;
  focus_requested = hal.millis()+LOAD_MS;
  focus_error = false;
  unsigned date = mode == FOCUS_OFF ? scheduled_now(time(NULL)) : 0;
  if (date) {
    char request[32];
    snprintf(request,sizeof request,"focus\toff\t%08u",date);
    send_frame(NOTIFICATIONS_FRAME,request);
  } else send_frame(NOTIFICATIONS_FRAME,choices[mode]);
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
  if (schedule_edit) { schedule_editor_draw(w,h); return; }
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
    if (focus_options) {
      focus_draw(w);
      if (schedule_known) schedule_row(w);
    }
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
      linux_icon(notice->thread[0] ? IC_CHAT : IC_PLAN,card.x+14,card.y+15,25,notice->read ? DIM : ACCENT,0);
      row_label_pixels(card.x+53,card.y+4,dismiss.x-card.x-59,25,tr(notice->kind),INK,15,false);
      row_label_pixels(card.x+53,card.y+29,card.w-66,21,notice->title,DIM,13,false);
      linux_icon(IC_CLOSE,dismiss.x+8,dismiss.y+7,17,DIM,0);
      control_hint(dismiss,T_hint_remove_item);
      for (int mark = 0; mark <= !notice->read; ++mark) {
        struct ControlRect action = notice_action(card,notice,mark != 0);
        control_face(action.x,action.y,action.w,action.h,!mark);
        row_label(action.x,action.y,action.w,action.h,
                  tr(mark ? T_notification_mark : notice_open_label(notice)),mark ? INK : ON_ACCENT,1,true);
      }
    }
    scroll_bar_draw(bar(w,list),&scroll);
  }
  snprintf(summary,sizeof summary,tr(T_notification_total),(unsigned)total);
  rect(12,h-30,w-24,1,LINE);
  row_label(12,h-29,w-24,27,summary,DIM,1,false);
}

static void open_notice(const struct Notice *notice) {
  command("open",notice->id);
  if (notice->thread[0] && window_get(WIN_NOTIFICATIONS)->open) window_close(WIN_NOTIFICATIONS);
}

void notification_view_tap(int x, int y, int w, int h) {
  if (schedule_edit) {
    if (schedule_field >= 0)
      schedule_picker_result(picker_tap(&schedule_picker,picker_box(PICK_TIME,w,h-8),x,y));
    else for (int item = 0; item < SCHEDULE_CONTROLS; ++item) {
      if (!control_contains(schedule_control(item,w),x,y)) continue;
      schedule_editor_choose(item);
      break;
    }
    return;
  }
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
    if (schedule_known && control_contains(schedule_button(w),x,y)) { schedule_editor_open(); return; }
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
  const struct Notice *notice = &notices[selected];
  if (control_contains(dismiss_button(card),x,y)) command("dismiss",notice->id);
  else if (!notice->read && control_contains(notice_action(card,notice,true),x,y)) command("read",notice->id);
  else open_notice(notice);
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
  linux_icon(banner.thread[0] ? IC_CHAT : banner.id || banner.kind == T_alarm_ringing ? IC_BELL : IC_TIME,
             box.x+13,box.y+11,22,ACCENT,0);
  label(box.x+46,box.y+10,tr(banner.kind),INK,1,right-45);
  label(box.x+46,box.y+35,banner.title,DIM,1,right-45);
  struct ControlRect dismiss = banner_dismiss_button(box);
  linux_icon(IC_CLOSE,dismiss.x+10,dismiss.y+9,18,DIM,0);
}

bool notification_banner_tap(int x,int y,int w) {
  if (!notification_banner_contains(x,y,w)) return false;
  if (!control_contains(banner_dismiss_button(banner_box(w)),x,y)) {
    if (banner.id) open_notice(&banner);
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
  if (schedule_edit) {
    if (!down) return true;
    if (schedule_field >= 0) schedule_picker_result(picker_key(&schedule_picker,key,false));
    else if (key == KEY_ESCAPE) { schedule_edit = false; desktop_invalidate(); }
    else if (key == KEY_ENTER || key == KEY_KP_ENTER || key == KEY_SPACE)
      schedule_editor_choose(schedule_selection);
    else if (key == KEY_TAB || key == KEY_RIGHT || key == KEY_LEFT || key == KEY_UP || key == KEY_DOWN) {
      int delta = key == KEY_LEFT || key == KEY_UP ? -1 : 1;
      schedule_selection = (schedule_selection+delta+SCHEDULE_CONTROLS)%SCHEDULE_CONTROLS;
      desktop_invalidate();
    }
    return true;
  }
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
  case KEY_F8:
    if (!schedule_known) return false;
    if (down) schedule_editor_open();
    return true;
  case KEY_ENTER: case KEY_KP_ENTER: case KEY_DELETE:
    if (down && selected < count && (!filter_unread || !notices[selected].read)) {
      if (key == KEY_DELETE) command("dismiss",notices[selected].id);
      else open_notice(&notices[selected]);
    }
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
  if (schedule_edit) return;
  struct ListView list = layout(0,h);
  top = scroll_step(top,scroll_last(filtered_count(),(size_t)list.rows),lines);
  scroll_bar_show(&scroll,hal.millis());
  desktop_invalidate();
}

bool notification_view_motion(int y, bool down, int w, int h) {
  if (schedule_edit || !scroll.dragging) return false;
  if (scroll_bar_motion(bar(w,layout(w,h)),&scroll,y,down,hal.millis(),&top)) desktop_invalidate();
  return true;
}

void notification_view_hover(int x, int y, int w, int h) {
  if (schedule_edit) return;
  if (scroll_bar_hover(bar(w,layout(w,h)),&scroll,x,y,hal.millis())) desktop_invalidate();
}

void notification_view_tick(uint64_t now) {
  bool redraw = scroll_bar_tick(&scroll,now);
  if (focus_mode == FOCUS_HOUR && time(NULL) >= focus_end) {
    focus_mode = FOCUS_OFF;
    focus_end = 0;
    desktop_invalidate();
  }
  bool quiet = notification_quiet();
  if (quiet != last_quiet) {
    last_quiet = quiet;
    desktop_invalidate();
  }
  if (schedule_pending && now >= schedule_deadline) {
    schedule_pending = schedule_edit_ticket = 0;
    schedule_uncertain = true;
    redraw = true;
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
