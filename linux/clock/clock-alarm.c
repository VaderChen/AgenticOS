#define _GNU_SOURCE
#include "clock-alarm.h"
#include "../ui/date-time-picker.h"
#include "clock-timer.h"
#include "../ui/collection.h"
#include "clock-ui.h"
#include "../ui/input-text.h"
#include "../monitor/monitor-view.h"
#include "../shell/notification-view.h"
#include "../shell/shell-menu.h"
#include "strings.h"
#include "../ui/surface.h"
#include "../../kernel/input.h"
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#ifndef CLOCK_TIMER_DIR
#define CLOCK_TIMER_DIR "/etc/agenticos"
#endif
#define ALARM_FILE CLOCK_TIMER_DIR "/alarms.state"

enum {
  MAX_ALARMS = 12, MAX_TITLE = 80, ROW_Y = 102, ROW_HEIGHT = 64,
  RING_MS = 60000, CUE_INTERVAL_MS = 8000,
};
static const struct { const char *verb; unsigned minutes,hint; } snoozes[] = {
  {"snooze-5",5,T_alarm_snooze_5}, {"snooze",9,T_alarm_snooze},
  {"snooze-15",15,T_alarm_snooze_15}, {"snooze-30",30,T_alarm_snooze_30},
};
enum { SNOOZE_COUNT = sizeof snoozes / sizeof snoozes[0] };
enum AlarmError { ALARM_OK, ALARM_INVALID, ALARM_FULL, ALARM_STALE, ALARM_IO };
struct Alarm {
  uint64_t id;
  unsigned minute, weekdays;
  time_t next, snooze, skipped;
  bool ringing;
  char title[MAX_TITLE+1];
};
static struct {
  uint64_t last_id;
  size_t count;
  struct Alarm rows[MAX_ALARMS];
} alarms;
static bool load_failed;
static time_t checked;
static uint64_t ring_until, cue_at;
static pid_t cue_child;

static struct {
  bool editing, picking;
  struct DateTimePicker picker;
  uint64_t id, selected;
  unsigned minute, weekdays;
  int focus;
  size_t top;
  enum AlarmError error;
  char title[DESKTOP_EDIT_BYTES];
  struct ScrollBarInput scroll;
} view;

static bool number(const char *text,uint64_t *out) {
  if (!text || *text < '0' || *text > '9') return false;
  char *tail;
  errno = 0;
  uintmax_t value = strtoumax(text,&tail,10);
  if (*tail || errno || value > UINT64_MAX) return false;
  *out = (uint64_t)value;
  return true;
}

static bool valid_title(const char *title) {
  if (!title || strlen(title) > MAX_TITLE) return false;
  for (const unsigned char *c = (const unsigned char *)title; *c; ++c)
    if (*c < ' ' || *c == 127) return false;
  return true;
}

static struct Alarm *lookup(uint64_t id) {
  for (size_t i = 0; i < alarms.count; ++i)
    if (alarms.rows[i].id == id) return &alarms.rows[i];
  return NULL;
}

static time_t occurrence(struct tm day,unsigned minute) {
  time_t earliest = 0;
  for (int dst = -1; dst <= 1; ++dst) {
    struct tm requested = day, actual;
    requested.tm_hour = (int)(minute/60);
    requested.tm_min = (int)(minute%60);
    requested.tm_sec = 0;
    requested.tm_isdst = dst;
    time_t candidate = mktime(&requested);
    if (candidate <= 0 || !localtime_r(&candidate,&actual) || actual.tm_year != day.tm_year ||
        actual.tm_yday != day.tm_yday || actual.tm_hour != (int)(minute/60) ||
        actual.tm_min != (int)(minute%60)) continue;
    if (!earliest || candidate < earliest) earliest = candidate;
  }
  return earliest;
}

static time_t next_occurrence(time_t after,unsigned minute,unsigned weekdays) {
  struct tm base;
  if (!localtime_r(&after,&base)) return 0;
  for (int offset = 0; offset < 16; ++offset) {
    struct tm day = base;
    day.tm_mday += offset;
    day.tm_hour = 12;
    day.tm_min = day.tm_sec = 0;
    day.tm_isdst = -1;
    time_t noon = mktime(&day);
    if (noon == (time_t)-1 || (weekdays && !(weekdays & (1u<<day.tm_wday)))) continue;
    time_t next = occurrence(day,minute);
    if (next > after) return next;
  }
  return 0;
}

static bool decode(char *row,struct Alarm *alarm) {
  uint64_t minute, weekdays, next, snooze, ringing;
  if (!number(strsep(&row,"\t"),&alarm->id) || !alarm->id || alarm->id > alarms.last_id ||
      !number(strsep(&row,"\t"),&minute) || minute >= 1440 ||
      !number(strsep(&row,"\t"),&weekdays) || weekdays > 127 ||
      !number(strsep(&row,"\t"),&next) || next > INT64_MAX ||
      !number(strsep(&row,"\t"),&snooze) || snooze > INT64_MAX ||
      !number(strsep(&row,"\t"),&ringing) || ringing > 1 ||
      (ringing && snooze) || !row) return false;
  char *title = strsep(&row,"\t");
  uint64_t skipped = 0;
  if (!valid_title(title) || (row && (!number(row,&skipped) || !skipped || skipped >= next ||
      !weekdays || ringing || snooze))) return false;
  alarm->minute = (unsigned)minute;
  alarm->weekdays = (unsigned)weekdays;
  alarm->next = (time_t)next;
  alarm->snooze = (time_t)snooze;
  alarm->ringing = ringing != 0;
  alarm->skipped = (time_t)skipped > time(NULL) ? (time_t)skipped : 0;
  memcpy(alarm->title,title,strlen(title)+1);
  return true;
}

static bool load(void) {
  int fd = open(ALARM_FILE,O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK);
  if (fd < 0) return errno == ENOENT;
  struct stat st;
  char data[CLOCK_ALARM_REPLY];
  if (fstat(fd,&st) || !S_ISREG(st.st_mode) || st.st_size <= 0 ||
      (uint64_t)st.st_size >= sizeof data) { close(fd); return false; }
  FILE *file = fdopen(fd,"r");
  if (!file) { close(fd); return false; }
  size_t used = fread(data,1,sizeof data,file);
  bool ok = !ferror(file);
  fclose(file);
  if (!ok || used != (size_t)st.st_size || data[used-1] != '\n' || memchr(data,0,used)) return false;
  data[used] = 0;
  char *rows = data;
  char *header = strsep(&rows,"\n");
  if (strcmp(strsep(&header,"\t"),"v1") || !number(header,&alarms.last_id)) return false;
  while (*rows) {
    if (alarms.count == MAX_ALARMS) return false;
    struct Alarm *alarm = &alarms.rows[alarms.count];
    if (!decode(strsep(&rows,"\n"),alarm) ||
        (alarms.count && alarms.rows[alarms.count-1].id >= alarm->id)) return false;
    ++alarms.count;
  }
  return true;
}

void clock_alarm_init(void) {
  load_failed = !load();
  if (load_failed) {
    alarms.count = 0;
    view.error = ALARM_IO;
  }
}

static int encode(char *out,size_t capacity,const struct Alarm *alarm) {
  int n = snprintf(out,capacity,"%" PRIu64 "\t%u\t%u\t%jd\t%jd\t%d\t%s\n",
                  alarm->id,alarm->minute,alarm->weekdays,(intmax_t)alarm->next,
                  (intmax_t)alarm->snooze,alarm->ringing,alarm->title);
  // 未略過時沿用原本七欄。明確記錄略過時間，避免時鐘回撥後誤判已響過的鬧鐘。
  if (n <= 0 || (size_t)n >= capacity || alarm->skipped <= time(NULL)) return n;
  --n;
  int extra = snprintf(out+n,capacity-(size_t)n,"\t%jd\n",(intmax_t)alarm->skipped);
  return extra < 0 ? -1 : n+extra;
}

static bool save(void) {
  if (load_failed) return false;
  int dir = open(CLOCK_TIMER_DIR,O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW);
  if (dir < 0) return false;
  char staging[] = CLOCK_TIMER_DIR "/.alarms.XXXXXX";
  int fd = mkstemp(staging);
  bool published = false;
  if (fd >= 0) {
    bool written = dprintf(fd,"v1\t%" PRIu64 "\n",alarms.last_id) > 0;
    for (size_t i = 0; written && i < alarms.count; ++i) {
      char row[192];
      int size = encode(row,sizeof row,&alarms.rows[i]);
      written = size > 0 && (size_t)size < sizeof row && dprintf(fd,"%s",row) == size;
    }
    bool durable = written && !fsync(fd);
    published = !close(fd) && durable && !rename(staging,ALARM_FILE);
    if (!published) unlink(staging);
  }
  if (published && fsync(dir)) perror("alarms state directory");
  close(dir);
  return published;
}

void clock_alarm_zone_changed(void) {
  time_t now = time(NULL);
  bool changed = false;
  for (size_t i = 0; i < alarms.count; ++i) {
    struct Alarm *alarm = &alarms.rows[i];
    if (alarm->next > now) {
      bool skipped = alarm->skipped > now;
      time_t first = next_occurrence(now,alarm->minute,alarm->weekdays);
      alarm->skipped = skipped ? first : 0;
      alarm->next = alarm->skipped ? next_occurrence(first,alarm->minute,alarm->weekdays) : first;
      changed = true;
    }
  }
  if (changed && !save()) view.error = ALARM_IO;
}

static enum AlarmError configure(uint64_t id,unsigned minute,unsigned weekdays,const char *title) {
  if (minute >= 1440 || weekdays > 127 || !valid_title(title)) return ALARM_INVALID;
  __typeof__(alarms) previous = alarms;
  struct Alarm *alarm = lookup(id);
  if (id && !alarm) return ALARM_STALE;
  time_t next = 0;
  if (!alarm || alarm->next) {
    next = next_occurrence(time(NULL),minute,weekdays);
    if (!next) return ALARM_INVALID;
  }
  if (!alarm) {
    if (alarms.count == MAX_ALARMS || alarms.last_id == UINT64_MAX) return ALARM_FULL;
    alarm = &alarms.rows[alarms.count++];
    alarm->id = ++alarms.last_id;
  }
  *alarm = (struct Alarm){.id=alarm->id,.minute=minute,.weekdays=weekdays,.next=next};
  memcpy(alarm->title,title,strlen(title)+1);
  if (!save()) { alarms = previous; return ALARM_IO; }
  view.selected = alarm->id;
  desktop_invalidate();
  return ALARM_OK;
}

static bool can_skip(const struct Alarm *alarm,time_t now) {
  return alarm && alarm->weekdays && alarm->next > now && !alarm->ringing && !alarm->snooze;
}

static enum AlarmError change(uint64_t id,const char *verb) {
  struct Alarm *alarm = lookup(id);
  if (!alarm) return ALARM_STALE;
  __typeof__(alarms) previous = alarms;
  if (!strcmp(verb,"remove")) {
    size_t index = (size_t)(alarm-alarms.rows);
    --alarms.count;
    memmove(alarm,alarm+1,(alarms.count-index)*sizeof *alarm);
  } else if (!strcmp(verb,"skip") || !strcmp(verb,"unskip")) {
    time_t now = time(NULL);
    bool skip = !strcmp(verb,"skip");
    if (!can_skip(alarm,now) || skip == (alarm->skipped > now)) return ALARM_STALE;
    if (skip) {
      time_t following = next_occurrence(alarm->next,alarm->minute,alarm->weekdays);
      if (!following) return ALARM_INVALID;
      alarm->skipped = alarm->next;
      alarm->next = following;
    } else {
      alarm->next = alarm->skipped;
      alarm->skipped = 0;
    }
  } else if (!strcmp(verb,"enable")) {
    if (!alarm->next) alarm->next = next_occurrence(time(NULL),alarm->minute,alarm->weekdays);
    if (!alarm->next) return ALARM_INVALID;
    alarm->ringing = false;
    alarm->snooze = 0;
  } else if (!strcmp(verb,"disable")) {
    alarm->next = alarm->snooze = alarm->skipped = 0;
    alarm->ringing = false;
  } else if (!strcmp(verb,"cancel-snooze")) {
    if (!alarm->snooze || alarm->snooze<=time(NULL)) return ALARM_STALE;
    alarm->snooze=0;
  } else {
    unsigned minutes=0;
    for (int i=0;i<SNOOZE_COUNT;++i)
      if (!strcmp(verb,snoozes[i].verb)) minutes=snoozes[i].minutes;
    if (!minutes && strcmp(verb,"dismiss")) return ALARM_INVALID;
    if (!alarm->ringing) return ALARM_STALE;
    alarm->ringing = false;
    alarm->snooze = minutes ? time(NULL)+minutes*60 : 0;
  }
  if (!save()) { alarms = previous; return ALARM_IO; }
  desktop_invalidate();
  return ALARM_OK;
}

bool clock_alarm_ringing(void) {
  for (size_t i = 0; i < alarms.count; ++i)
    if (alarms.rows[i].ringing) return true;
  return false;
}

static time_t deadline(void) {
  time_t next = 0;
  for (size_t i = 0; i < alarms.count; ++i) {
    const struct Alarm *alarm = &alarms.rows[i];
    time_t due = alarm->snooze && (!alarm->next || alarm->snooze < alarm->next) ?
        alarm->snooze : alarm->next;
    if (due && (!next || due < next)) next = due;
  }
  return next;
}

static void play_cue(void) {
  char *args[] = {"agenticos","--alarm-cue",NULL};
  int output;
  if (!cue_child && !access("/opt/agenticos/voice/play",X_OK)) {
    pid_t pid = desktop_start_helper("/opt/agenticos/agenticos",args,&output,false);
    if (pid > 0) { close(output); cue_child = pid; }
  }
}

static void check_alarms(time_t now,uint64_t elapsed) {
  if (now <= 0 || now == checked) return;
  checked = now;
  for (size_t i=0;i<alarms.count;++i) {
    if (alarms.rows[i].skipped && alarms.rows[i].skipped <= now) {
      alarms.rows[i].skipped = 0;
      desktop_invalidate();
    }
  }
  time_t due = deadline();
  if (!due || due > now) return;
  __typeof__(alarms) previous = alarms;
  struct Alarm *first = NULL;
  for (size_t i = 0; i < alarms.count; ++i) {
    struct Alarm *alarm = &alarms.rows[i];
    bool regular = alarm->next && alarm->next <= now;
    bool snoozed = alarm->snooze && alarm->snooze <= now;
    if (!regular && !snoozed) continue;
    if (!first) first = alarm;
    alarm->skipped = 0;
    alarm->ringing = true;
    alarm->snooze = 0;
    if (regular) alarm->next = alarm->weekdays ? next_occurrence(now,alarm->minute,alarm->weekdays) : 0;
  }
  if (!save()) { alarms = previous; view.error = ALARM_IO; desktop_invalidate(); return; }
  if (first) {
    view.selected = first->id;
    if (!view.editing) view.top = (size_t)(first-alarms.rows);
    ring_until = elapsed+RING_MS;
    cue_at = elapsed;
    notification_alarm_banner(first->title);
    desktop_invalidate();
  }
}

void clock_alarm_poll(bool visible) {
  if (cue_child) {
    pid_t child = waitpid(cue_child,NULL,WNOHANG);
    if (child > 0 || (child < 0 && errno == ECHILD)) cue_child = 0;
  }
  if (!alarms.count && !visible) return;
  uint64_t elapsed = linux_retention_ms();
  if (alarms.count) check_alarms(time(NULL),elapsed);
  if (ring_until > elapsed && elapsed >= cue_at && clock_alarm_ringing()) {
    play_cue();
    cue_at = elapsed+CUE_INTERVAL_MS;
  }
  if (visible && scroll_bar_tick(&view.scroll,hal.millis())) desktop_invalidate();
}

unsigned clock_alarm_wait(unsigned wait_ms) {
  if (!alarms.count && !cue_child) return wait_ms;
  if (cue_child && wait_ms > 100) wait_ms = 100;
  uint64_t elapsed = linux_retention_ms();
  if (ring_until > elapsed && clock_alarm_ringing()) {
    uint64_t left = cue_at > elapsed ? cue_at-elapsed : 0;
    if (left < wait_ms) wait_ms = (unsigned)left;
  }
  time_t due = deadline();
  if (!due) return wait_ms;
  struct timespec now;
  if (clock_gettime(CLOCK_REALTIME,&now)) return wait_ms;
  uint64_t left = due <= now.tv_sec ? (checked == now.tv_sec ? 1000 : 0) :
      (uint64_t)(due-now.tv_sec) > UINT_MAX/1000 ? UINT_MAX :
      (uint64_t)(due-now.tv_sec)*1000-(uint64_t)now.tv_nsec/1000000;
  return left < wait_ms ? (unsigned)left : wait_ms;
}

size_t clock_alarm_request(const char *request,char *out,size_t capacity) {
  enum AlarmError error = load_failed ? ALARM_IO : ALARM_OK;
  if (!strcmp(request,"open")) {
    clock_timer_select_alarm();
    linux_open_panel(WIN_TIME);
  } else if (!error && strcmp(request,"list")) {
    char data[CLOCK_ALARM_REQUEST];
    if (strlen(request) >= sizeof data) return 0;
    memcpy(data,request,strlen(request)+1);
    char *args = data;
    const char *verb = strsep(&args,"\t");
    uint64_t id;
    if (!number(strsep(&args,"\t"),&id)) return 0;
    if (!strcmp(verb,"set")) {
      uint64_t minute, days;
      if (!number(strsep(&args,"\t"),&minute) || minute >= 1440 ||
          !number(strsep(&args,"\t"),&days) || days > 127) return 0;
      error = configure(id,(unsigned)minute,(unsigned)days,args);
    } else if (!id || args) return 0;
    else error = change(id,verb);
  }
  static const char *const errors[] = {NULL,"invalid","full","state","io"};
  int first = error ? snprintf(out,capacity,"E\t%s\n",errors[error]) : snprintf(out,capacity,"v1\n");
  if (first < 0 || (size_t)first >= capacity) return 0;
  size_t used = (size_t)first;
  if (!error) for (size_t i = 0; i < alarms.count; ++i) {
    int length = encode(out+used,capacity-used,&alarms.rows[i]);
    if (length < 0 || (size_t)length >= capacity-used) return 0;
    used += (size_t)length;
  }
  return used;
}

enum { ADD_ALARM, SELECT_ALARM, SNOOZE_ALARM, DISMISS_ALARM=SNOOZE_ALARM+SNOOZE_COUNT, FIRST_ALARM_PRESET };
enum {
  EDIT_TIME, FIRST_REPEAT, FIRST_DAY=FIRST_REPEAT+4,
  EDIT_TITLE = FIRST_DAY+7, SAVE_ALARM, CANCEL_ALARM, REMOVE_ALARM,
};
static const unsigned day_text[] = {
  T_alarm_mon,T_alarm_tue,T_alarm_wed,T_alarm_thu,T_alarm_fri,T_alarm_sat,T_alarm_sun,
};
static unsigned day_bit(int i) { return 1u<<((i+1)%7); }

static const unsigned repeat_masks[]={0,127,62,65};
static const unsigned repeat_titles[]={T_alarm_once,T_alarm_daily,T_clock_workdays,T_clock_weekends};
static int repeat_index(unsigned mask) {
  for (int i=0;i<FIRST_DAY-FIRST_REPEAT;++i)
    if (mask==repeat_masks[i]) return i;
  return -1;
}
static int edit_gap(int h) {
  int gap=(h-300)/6;
  return gap<0 ? 0 : gap>14 ? 14 : gap;
}
static struct ControlRect repeat_bar(int w,int h) {
  return (struct ControlRect){18,143+2*edit_gap(h),w-36,29};
}

char *clock_alarm_editor(void) {
  return view.editing && view.focus == EDIT_TITLE ? view.title : NULL;
}

void clock_alarm_leave(void) {
  if (clock_alarm_editor()) desktop_discard_input();
  view.picking = false;
  view.editing = false;
  view.focus = ADD_ALARM;
  view.scroll = (struct ScrollBarInput){0};
}

static void begin_edit(const struct Alarm *alarm) {
  struct tm local;
  time_t soon = time(NULL)+60;
  view.editing = true;
  view.focus = EDIT_TIME;
  view.id = alarm ? alarm->id : 0;
  view.minute = alarm ? alarm->minute :
      localtime_r(&soon,&local) ? (unsigned)(60*local.tm_hour+local.tm_min) : 8*60;
  view.weekdays = alarm ? alarm->weekdays : 0;
  snprintf(view.title,sizeof view.title,"%s",alarm ? alarm->title : "");
}

static struct ControlRect edit_control(int i,int w,int h) {
  int gap=edit_gap(h);
  if (i==EDIT_TIME) return (struct ControlRect){w-150,101+gap,126,36};
  if (i < FIRST_DAY) return control_segment(repeat_bar(w,h),i-FIRST_REPEAT,FIRST_DAY-FIRST_REPEAT);
  if (i < EDIT_TITLE) {
    struct ControlRect b=control_segment((struct ControlRect){16,178+3*gap,w-32,30},i-FIRST_DAY,7);
    b.x+=2;
    b.w-=4;
    return b;
  }
  if (i == EDIT_TITLE) return (struct ControlRect){18,214+4*gap,w-36,34};
  int width=w>=420 ? 118 : 40;
  int y=254+5*gap;
  if (i == SAVE_ALARM) return (struct ControlRect){w-18-width,y,width,36};
  if (i == CANCEL_ALARM) return (struct ControlRect){w-26-2*width,y,width,36};
  return (struct ControlRect){18,y,w>=510 ? 182 : 40,36};
}

static void draw_action(struct ControlRect box,enum Icon icon,unsigned hint,bool focus,bool primary) {
  if (focus) control_focus_outline(box);
  if (box.w<=48) control_icon_action(box,icon,hint,primary);
  else {
    control_action(box.x,box.y,box.w,icon,tr(hint),primary);
    control_hint(box,hint);
  }
}

static void draw_edit(int w,int h) {
  int gap=edit_gap(h);
  clock_card(12,97,w-24,198+6*gap);
  const struct Alarm *original=lookup(view.id);
  bool disabled=original && !original->next;
  time_t next=disabled ? 0 : next_occurrence(time(NULL),view.minute,view.weekdays);
  char schedule[48];
  struct tm local;
  if (next && localtime_r(&next,&local))
    strftime(schedule,sizeof schedule,"%Y-%m-%d  %H:%M",&local);
  else snprintf(schedule,sizeof schedule,"%s",disabled ? tr(T_alarm_off) : "—");
  control_fit_caption((struct ControlRect){23,100+gap,w-180,20},tr(T_alarm_next),INK,15,false);
  control_fit_caption((struct ControlRect){23,120+gap,w-180,19},schedule,DIM,13,false);
  picker_time_field(edit_control(EDIT_TIME,w,h),view.minute,view.focus==EDIT_TIME,view.picking);
  control_segments(repeat_bar(w,h),repeat_titles,FIRST_DAY-FIRST_REPEAT,repeat_index(view.weekdays));
  for (int i=FIRST_REPEAT;i<FIRST_DAY;++i)
    control_hint(edit_control(i,w,h),repeat_titles[i-FIRST_REPEAT]);
  if (view.focus>=FIRST_REPEAT && view.focus<FIRST_DAY)
    control_focus_outline(edit_control(view.focus,w,h));
  for (int i = 0; i < 7; ++i) {
    struct ControlRect box = edit_control(FIRST_DAY+i,w,h);
    control_hint(box,day_text[i]);
    bool active = (view.weekdays & day_bit(i)) != 0;
    if (view.focus == FIRST_DAY+i) control_focus_outline(box);
    control_face(box.x,box.y,box.w,box.h,active);
    control_fit_caption(box,tr(day_text[i]),active ? ON_ACCENT : INK,14,true);
  }
  struct ControlRect box = edit_control(EDIT_TITLE,w,h);
  bool focused = view.focus == EDIT_TITLE && window_focus() == WIN_TIME;
  control_field(box.x,box.y,box.w,box.h,focused);
  control_hint(box,T_alarm_title_hint);
  input_draw_line(box.x+8,box.y+9,box.x+box.w-8,view.title,tr(T_alarm_title_hint),focused);
  draw_action(edit_control(SAVE_ALARM,w,h),IC_CHECK,T_monitor_save,view.focus == SAVE_ALARM,true);
  draw_action(edit_control(CANCEL_ALARM,w,h),IC_CLOSE,T_cancel_action,view.focus == CANCEL_ALARM,false);
  if (view.id)
    draw_action(edit_control(REMOVE_ALARM,w,h),IC_DELETE,T_alarm_remove,view.focus == REMOVE_ALARM,false);
}

static struct ListView list(int w,int h) {
  struct ListView rows = list_view((struct ControlRect){12,ROW_Y,w-36,h-ROW_Y-28},ROW_HEIGHT);
  size_t last = scroll_last(alarms.count,(size_t)rows.rows);
  if (view.top > last) view.top = last;
  return rows;
}
static struct ScrollBar bar(int w,int h) {
  struct ListView rows = list(w,h);
  return scroll_bar((struct ControlRect){w-22,ROW_Y,18,rows.area.h},alarms.count,(size_t)rows.rows,view.top);
}
static struct ControlRect list_action(int i,int w) {
  struct ControlRect add=clock_add_box(w,T_alarm_add);
  const struct Alarm *selected=lookup(view.selected);
  if (selected && selected->ringing && add.x<370)
    add=(struct ControlRect){w-50,54,36,36};
  if (i==ADD_ALARM) return add;
  int step=(add.x-10)/(SNOOZE_COUNT+1);
  if (step>54) step=54;
  return (struct ControlRect){add.x-step*(DISMISS_ALARM-i+1),54,step-6,36};
}
static struct ControlRect toggle_box(struct ControlRect row) {
  return (struct ControlRect){row.x+row.w-47,row.y+4,36,row.h-8};
}

static struct ControlRect skip_box(struct ControlRect row) {
  return (struct ControlRect){row.x+row.w-91,row.y+(row.h-36)/2,36,36};
}

static void draw_alarm_row(const struct Alarm *alarm,struct ControlRect row) {
  bool selected = alarm->id == view.selected;
  clock_card_selected(row.x,row.y+3,row.w,row.h-7,selected);
  bool enabled=alarm->next || alarm->snooze || alarm->ringing;
  time_t now = time(NULL);
  char time[8], detail[96]="";
  snprintf(time,sizeof time,"%02u:%02u",alarm->minute/60,alarm->minute%60);
  control_fit_caption((struct ControlRect){row.x+10,row.y,76,row.h},time,
                      alarm->ringing ? ACCENT : enabled ? INK : DIM,26,false);
  int left=row.x+94, width=row.w-150;
  bool skipped = alarm->skipped > now;
  if (alarm->snooze) {
    width -= 44;
    draw_action(skip_box(row),IC_CLOSE,T_alarm_cancel_snooze,false,false);
  } else if (can_skip(alarm,now)) {
    width -= 44;
    draw_action(skip_box(row),skipped ? IC_BACK : IC_FORWARD,
                skipped ? T_alarm_unskip : T_alarm_skip,false,skipped);
  }
  const char *title=*alarm->title ? alarm->title : tr(T_alarm);
  control_ellipsis((struct ControlRect){left,row.y+8,width,24},title,enabled ? INK : DIM,16);
  int index=repeat_index(alarm->weekdays);
  if (alarm->ringing || alarm->snooze) {
    unsigned status=alarm->ringing ? T_alarm_ringing : T_alarm_snoozed;
    snprintf(detail,sizeof detail,"%s",tr(status));
  } else if (index>=0) snprintf(detail,sizeof detail,"%s",tr(repeat_titles[index]));
  else for (int i=0;i<7;++i) {
    if (!(alarm->weekdays & day_bit(i))) continue;
    size_t n=strlen(detail);
    snprintf(detail+n,sizeof detail-n,"%s%s",n ? " " : "",tr(day_text[i]));
  }
  if (!enabled) {
    char repeat[96];
    memcpy(repeat,detail,sizeof repeat);
    snprintf(detail,sizeof detail,"%s  ·  %.72s",tr(T_alarm_off),repeat);
  }
  struct tm local;
  time_t next=alarm->snooze && (!alarm->next || alarm->snooze<alarm->next) ? alarm->snooze : alarm->next;
  if (!alarm->ringing && next && localtime_r(&next,&local)) {
    size_t n=strlen(detail);
    strftime(detail+n,sizeof detail-n,"  ·  %m/%d %H:%M",&local);
    if (skipped || (alarm->snooze && text_width_pixels(detail,13)>width)) strftime(detail,sizeof detail,"%m/%d %H:%M",&local);
    else if (text_width_pixels(detail,13)>width) detail[n]=0;
  }
  control_fit_caption((struct ControlRect){left,row.y+32,width,21},detail,
                      alarm->ringing || alarm->snooze || skipped ? ACCENT : DIM,13,false);
  struct ControlRect toggle = toggle_box(row);
  if (alarm->ringing)
    linux_icon(IC_BELL,toggle.x+8,toggle.y+(toggle.h-20)/2,20,ACCENT,0);
  else {
    control_switch(toggle,alarm->next || alarm->snooze,selected && view.focus == SELECT_ALARM);
    control_hint(toggle,alarm->next || alarm->snooze ? T_alarm_disable : T_alarm_enable);
  }
}

static bool selection_is_ringing(void) {
  const struct Alarm *selected = lookup(view.selected);
  return selected && selected->ringing;
}

static const struct AlarmPreset { unsigned minute,days,title; } presets[]={
  {7*60,62,T_clock_workdays},{8*60+30,65,T_clock_weekends},{12*60+30,0,T_clock_lunch}
};
static struct ControlRect preset_box(int i,int w,int h) {
  int col=(w-44)/3;
  if (col>132) col=132;
  return (struct ControlRect){(w-col*3)/2+i*col+2,(ROW_Y+h)/2+49,col-4,30};
}
static void empty_alarms(int w,int h) {
  clock_card(12,ROW_Y,w-24,h-ROW_Y-16);
  int mid=(ROW_Y+h)/2;
  linux_icon(IC_ALARM_CLOCK,w/2-24,mid-74,48,0xd99158,0);
  row_label_pixels(22,mid-17,w-44,30,tr(T_alarm_empty),INK,23,true);
  control_fit_caption((struct ControlRect){22,mid+15,w-44,26},tr(T_clock_alarm_hint),DIM,15,true);
  for (int i=0;i<3;++i) {
    char text[64];
    snprintf(text,sizeof text,"%02u:%02u %s",presets[i].minute/60,presets[i].minute%60,tr(presets[i].title));
    clock_caption(preset_box(i,w,h),text,true,view.focus==FIRST_ALARM_PRESET+i);
  }
}

int clock_alarm_header_end(int w) {
  if (view.editing) return view.error ? 0 : w-16;
  return list_action(selection_is_ringing() ? SNOOZE_ALARM : ADD_ALARM,w).x-8;
}

void clock_alarm_draw(int w,int h) {
  if (view.editing) {
    draw_edit(w,h);
    if (view.picking) picker_draw(&view.picker,picker_box(PICK_TIME,w,298));
  }
  else {
    struct ControlRect add=list_action(ADD_ALARM,w);
    if (add.w==36) draw_action(add,IC_ADD,T_alarm_add,view.focus==ADD_ALARM,true);
    else clock_add_action(add,T_alarm_add,view.focus==ADD_ALARM);
    if (selection_is_ringing()) {
      for (int n=0;n<SNOOZE_COUNT;++n) {
        int index=SNOOZE_ALARM+n;
        struct ControlRect box=list_action(index,w);
        char label[24];
        snprintf(label,sizeof label,"%u%s",snoozes[n].minutes,tr(T_alarm_minute_unit));
        if (view.focus==index) control_focus_outline(box);
        control_face(box.x,box.y,box.w,box.h,false);
        control_fit_caption(box,label,INK,linux_font_pixels(15),true);
        control_hint(box,snoozes[n].hint);
      }
      draw_action(list_action(DISMISS_ALARM,w),IC_CHECK,T_alarm_dismiss,view.focus == DISMISS_ALARM,false);
    }
    struct ListView rows = list(w,h);
    if (!alarms.count) empty_alarms(w,h);
    for (int i = 0;i < rows.rows && view.top+(size_t)i < alarms.count;++i)
      draw_alarm_row(&alarms.rows[view.top+(size_t)i],list_view_row(rows,i));
    scroll_bar_draw(bar(w,h),&view.scroll);
  }
  if (view.error && !view.picking) {
    static const unsigned errors[] = {0,T_alarm_invalid,T_alarm_full,T_alarm_stale,T_alarm_io};
    struct ControlRect message={16,h-24,w-32,22};
    if (view.editing) message=(struct ControlRect){16,52,w-32,40};
    control_fit_caption(message,tr(errors[view.error]),INK,15,false);
  }
}

static void edit_focus(int i) {
  if (i != EDIT_TITLE && clock_alarm_editor()) {
    desktop_commit_input();
    desktop_discard_input();
  }
  view.focus = i;
}

static void edit_use(int i) {
  if (i==EDIT_TIME) {
    picker_open(&view.picker,PICK_TIME,(struct PickerValue){.hour=view.minute/60,.minute=view.minute%60});
    view.picking=true;
  } else if (i < FIRST_DAY) view.weekdays=repeat_masks[i-FIRST_REPEAT];
  else if (i < EDIT_TITLE) view.weekdays ^= day_bit(i-FIRST_DAY);
  else if (i == CANCEL_ALARM) { view.error=ALARM_OK; clock_alarm_leave(); }
  else if (i == SAVE_ALARM)
    view.error = configure(view.id,view.minute,view.weekdays,view.title);
  else if (i == REMOVE_ALARM) view.error = change(view.id,"remove");
  if ((i == SAVE_ALARM || i == REMOVE_ALARM) && !view.error) clock_alarm_leave();
}

static void list_use(int i) {
  if (i == ADD_ALARM) begin_edit(NULL);
  else if (!alarms.count && i>=FIRST_ALARM_PRESET && i<FIRST_ALARM_PRESET+3) {
    const struct AlarmPreset *preset=&presets[i-FIRST_ALARM_PRESET];
    begin_edit(NULL);
    view.minute=preset->minute;
    view.weekdays=preset->days;
    snprintf(view.title,sizeof view.title,"%s",tr(preset->title));
  } else if (i == SELECT_ALARM) {
    const struct Alarm *alarm = lookup(view.selected);
    if (alarm && !alarm->ringing) begin_edit(alarm);
  } else if (selection_is_ringing() && i>=SNOOZE_ALARM && i<=DISMISS_ALARM) {
    view.error = change(view.selected,i==DISMISS_ALARM ? "dismiss" : snoozes[i-SNOOZE_ALARM].verb);
    if (!view.error) view.focus = SELECT_ALARM;
  }
}

static void toggle(const struct Alarm *alarm) {
  if (alarm && !alarm->ringing)
    view.error = change(alarm->id,alarm->next || alarm->snooze ? "disable" : "enable");
}

static void alarm_picker_result(enum PickerResult result) {
  if (result==PICK_CONFIRMED) view.minute=view.picker.value.hour*60+view.picker.value.minute;
  view.picking=result==PICK_EDITING;
  desktop_invalidate();
}

void clock_alarm_tap(int x,int y,int w,int h) {
  if (view.picking) {
    alarm_picker_result(picker_tap(&view.picker,picker_box(PICK_TIME,w,298),x,y));
    return;
  }
  if (view.editing) {
    int end = view.id ? REMOVE_ALARM : CANCEL_ALARM;
    for (int i = EDIT_TIME;i <= end;++i) {
      if (!control_contains(edit_control(i,w,h),x,y)) continue;
      edit_focus(i);
      edit_use(i);
      desktop_invalidate();
      return;
    }
    return;
  }
  if (!alarms.count) for (int i=0;i<3;++i) {
    if (control_contains(preset_box(i,w,h),x,y)) {
      list_use(FIRST_ALARM_PRESET+i);
      desktop_invalidate();
      return;
    }
  }
  if (selection_is_ringing()) {
    for (int i=SNOOZE_ALARM;i<=DISMISS_ALARM;++i) {
      if (!control_contains(list_action(i,w),x,y)) continue;
      list_use(i);
      desktop_invalidate();
      return;
    }
  }
  if (control_contains(list_action(ADD_ALARM,w),x,y)) list_use(ADD_ALARM);
  else if (!scroll_bar_press(bar(w,h),&view.scroll,x,y,hal.millis(),&view.top)) {
    struct ListView rows = list(w,h);
    int i = list_view_hit(rows,x,y);
    if (i < 0 || view.top+(size_t)i >= alarms.count) return;
    const struct Alarm *alarm = &alarms.rows[view.top+(size_t)i];
    view.selected = alarm->id;
    view.focus = SELECT_ALARM;
    if (control_contains(toggle_box(list_view_row(rows,i)),x,y)) toggle(alarm);
    else if (alarm->snooze && control_contains(skip_box(list_view_row(rows,i)),x,y))
      view.error = change(alarm->id,"cancel-snooze");
    else if (can_skip(alarm,time(NULL)) && control_contains(skip_box(list_view_row(rows,i)),x,y))
      view.error = change(alarm->id,alarm->skipped > time(NULL) ? "unskip" : "skip");
    else list_use(SELECT_ALARM);
  }
  desktop_invalidate();
}

static bool edit_key(unsigned key,bool down,bool reverse) {
  int last = view.id ? REMOVE_ALARM : CANCEL_ALARM;
  bool activation = key == KEY_ENTER || key == KEY_KP_ENTER ||
      (key == KEY_SPACE && !clock_alarm_editor());
  if (key != KEY_TAB && key != KEY_ESCAPE && !activation) return false;
  if (!down) return true;
  if (key == KEY_TAB) edit_focus((view.focus+last+1+(reverse ? -1 : 1))%(last+1));
  else if (key == KEY_ESCAPE) { view.error = ALARM_OK; clock_alarm_leave(); }
  else if (view.focus == EDIT_TITLE) {
    if (!desktop_commit_input()) { edit_focus(SAVE_ALARM); edit_use(SAVE_ALARM); }
  } else edit_use(view.focus);
  desktop_invalidate();
  return true;
}

bool clock_alarm_key(unsigned key,bool down,bool reverse,int h) {
  if (view.picking) {
    if (down) alarm_picker_result(picker_key(&view.picker,key,reverse));
    return true;
  }
  if (view.editing) return edit_key(key,down,reverse);
  if ((key == KEY_S || key == KEY_Z) && view.focus == SELECT_ALARM) {
    if (down) {
      view.error = change(view.selected,key==KEY_Z ? "cancel-snooze" : reverse ? "unskip" : "skip");
      desktop_invalidate();
    }
    return true;
  }
  int last = selection_is_ringing() ? DISMISS_ALARM : alarms.count ? SELECT_ALARM : FIRST_ALARM_PRESET+2;
  switch (key) {
  case KEY_TAB:
    if (down) {
      do { view.focus=(view.focus+last+1+(reverse ? -1 : 1))%(last+1); }
      while (!alarms.count && view.focus>ADD_ALARM && view.focus<FIRST_ALARM_PRESET);
    }
    break;
  case KEY_UP: case KEY_DOWN: case KEY_HOME: case KEY_END: case KEY_PAGEUP: case KEY_PAGEDOWN:
    if (down && alarms.count) {
      const struct Alarm *alarm = lookup(view.selected);
      size_t index = alarm ? (size_t)(alarm-alarms.rows) : 0;
      int visible = list(0,h).rows;
      int distance = key == KEY_PAGEUP || key == KEY_PAGEDOWN ? visible : 1;
      if (key == KEY_HOME || key == KEY_END) index = key == KEY_HOME ? 0 : alarms.count-1;
      else if (alarm && view.focus == SELECT_ALARM)
        index = scroll_step(index,alarms.count-1,key == KEY_UP || key == KEY_PAGEUP ? -distance : distance);
      view.selected = alarms.rows[index].id;
      view.focus = SELECT_ALARM;
      if (index < view.top) view.top = index;
      else if (visible > 0 && index >= view.top+(size_t)visible) view.top = index-(size_t)visible+1;
      scroll_bar_show(&view.scroll,hal.millis());
    }
    break;
  case KEY_SPACE: case KEY_ENTER: case KEY_KP_ENTER:
    if (down) {
      if (key == KEY_SPACE && view.focus == SELECT_ALARM) toggle(lookup(view.selected));
      else list_use(view.focus <= last ? view.focus : ADD_ALARM);
    }
    break;
  default: return false;
  }
  if (down) desktop_invalidate();
  return true;
}

void clock_alarm_scroll(int lines,int h) {
  if (view.editing) return;
  size_t next = scroll_step(view.top,scroll_last(alarms.count,(size_t)list(0,h).rows),lines);
  if (next == view.top) return;
  view.top = next;
  scroll_bar_show(&view.scroll,hal.millis());
  desktop_invalidate();
}
void clock_alarm_hover(int x,int y,int w,int h) {
  if (!view.editing && scroll_bar_hover(bar(w,h),&view.scroll,x,y,hal.millis())) desktop_invalidate();
}
bool clock_alarm_motion(int y,bool down,int w,int h) {
  if (!view.scroll.dragging) return false;
  if (scroll_bar_motion(bar(w,h),&view.scroll,y,down,hal.millis(),&view.top)) desktop_invalidate();
  return true;
}
