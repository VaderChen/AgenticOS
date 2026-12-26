#define _GNU_SOURCE
#include "clock-world.h"
#include "clock-comparison.h"
#include "clock-local.h"
#include "clock-zone.h"
#include <stdlib.h>
#include "../ui/collection.h"
#include "clock-ui.h"
#include "../ui/input-text.h"
#include "../monitor/monitor-view.h"
#include "strings.h"
#include "../ui/surface.h"
#include "../../kernel/input.h"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

enum { MAX_RESULTS = 24, ROW_Y = 139, ROW_HEIGHT = 49, QUERY_DELAY = 180, JOB_TIMEOUT = 4000 };
enum Action { LIST_CLOCKS, FIND_CLOCKS, ADD_CLOCK, REMOVE_CLOCK, PREVIEW_CLOCKS, MEETING };
enum Focus { TOOLBAR, TIME_FIELD, SEARCH_FIELD, CLOCK_ROWS };

struct ClockRow {
  char zone[65], name[101], time[8], date[16], offset[12];
};
struct ClockRows {
  size_t count;
  struct ClockRow items[MAX_RESULTS];
};
static struct {
  struct ClockRows rows;
  char query[DESKTOP_EDIT_BYTES], observed[DESKTOP_EDIT_BYTES];
  bool finding, visible, loaded, dirty;
  enum Focus focus;
  unsigned generation, locale, error;
  time_t minute;
  uint64_t search_at;
  size_t selected, top;
  struct ScrollBarInput scroll;
} view;
static struct {
  pid_t pid;
  int fd;
  unsigned generation, locale;
  enum Action action;
  time_t minute;
  uint64_t deadline;
  size_t used;
  bool failed;
  char data[6144];
} job = {.fd = -1};

/* 比較用的時間與城市快照獨立保存，桌面小工具只讀取即時資料。 */
enum { MEETING_STEP=15, MEETING_DEFAULT=30, MEETING_MAX=540 };
static int meeting_minutes=MEETING_DEFAULT;
static struct {
  time_t minute;
  bool meeting;
  struct ClockRows rows;
  bool dirty;
} preview;
static struct {
  char text[DESKTOP_EDIT_BYTES];
  bool invalid;
} entry;
static const struct ClockRows *display_rows(void) {
  return preview.minute ? &preview.rows : &view.rows;
}
static void close_reader(void) {
  if (job.fd >= 0) close(job.fd);
  job.fd = -1;
}
static void cancel_job(void) {
  if (!job.deadline) return;
  job.deadline = 0;
  job.failed = true;
  if (job.pid > 0) kill(job.pid,SIGKILL);
  close_reader();
}

int clock_world_fd(void) { return job.fd; }
bool clock_world_pending(void) { return job.pid > 0; }

static bool field(char *dst, size_t capacity, const char *value) {
  if (!value || !*value || strlen(value) >= capacity) return false;
  memcpy(dst,value,strlen(value)+1);
  return true;
}

static bool decode(struct ClockRows *rows, bool search) {
  if (job.used < 3 || job.data[job.used-1] != '\n' || memchr(job.data,0,job.used)) return false;
  job.data[job.used] = 0;
  char *lines = job.data;
  if (strcmp(strsep(&lines,"\n"),"v1")) return false;
  while (*lines) {
    if (rows->count == MAX_RESULTS) return false;
    char *line = strsep(&lines,"\n");
    struct ClockRow *row = &rows->items[rows->count++];
    if (!field(row->zone,sizeof row->zone,strsep(&line,"\t")) ||
        !field(row->name,sizeof row->name,strsep(&line,"\t"))) return false;
    if (!search &&
        (!field(row->time,sizeof row->time,strsep(&line,"\t")) ||
         !field(row->date,sizeof row->date,strsep(&line,"\t")) ||
         !field(row->offset,sizeof row->offset,strsep(&line,"\t")))) return false;
    if (line) return false;
  }
  return true;
}

char *clock_world_editor(void) {
  if (view.focus==TIME_FIELD) return entry.text;
  return view.finding && view.focus == SEARCH_FIELD ? view.query : NULL;
}
static void focus(enum Focus next) {
  if (next != SEARCH_FIELD && clock_world_editor()) {
    desktop_commit_input();
    desktop_discard_input();
  }
  view.focus = next;
  if (next == SEARCH_FIELD) input_caret_reset();
}

static void mode(bool finding) {
  if (clock_world_editor()) desktop_discard_input();
  preview.meeting=false;
  preview.minute=0;
  preview.dirty=false;
  view.finding = finding;
  view.focus = finding ? SEARCH_FIELD : TOOLBAR;
  view.query[0] = view.observed[0] = 0;
  view.loaded = false;
  view.dirty = finding;
  view.search_at = 0;
  view.error = 0;
  view.rows.count = view.top = view.selected = 0;
  view.scroll = (struct ScrollBarInput){0};
  ++view.generation;
  if (finding) input_caret_reset();
}
void clock_world_leave(void) {
  mode(false);
  view.visible = false;
}

static void start(enum Action action, char *value) {
  static char *const verbs[] = {"list","search","add","remove","list","meeting"};
  char locale[12], duration[12];
  unsigned language = desktop_locale();
  snprintf(locale,sizeof locale,"%u",language);
  char *args[] = {"agenticos","--world-clock","--ui",locale,verbs[action],value,NULL,NULL};
  job.generation = view.generation;
  job.action = action;
  job.locale = language;
  job.minute = action==PREVIEW_CLOCKS ? preview.minute : time(NULL)/60;
  if (action==MEETING) {
    job.minute=preview.minute ? preview.minute : time(NULL)/60+1;
    // 在時間軸上前進，不沿用可能跨越夏令時間的當地偏移。
    if (preview.meeting) job.minute+=meeting_minutes;
    snprintf(duration,sizeof duration,"%d",meeting_minutes);
    view.error=0;
  }
  char stamp[32];
  if (action==PREVIEW_CLOCKS || action==LIST_CLOCKS || action==MEETING) {
    time_t sampled=job.minute*60;
    struct tm utc;
    if (!gmtime_r(&sampled,&utc) || !strftime(stamp,sizeof stamp,"%Y-%m-%dT%H:%M:00Z",&utc)) {
      view.error=T_world_clock_error;
      return;
    }
    args[5]=action==MEETING ? stamp : "--at";
    args[6]=action==MEETING ? duration : stamp;
  }
  job.deadline = linux_retention_ms()+JOB_TIMEOUT;
  job.used = 0;
  job.failed = false;
  if (!preview.minute || action==PREVIEW_CLOCKS) view.error = 0;
  job.pid = desktop_start_helper("/opt/agenticos/agenticos",args,&job.fd,false);
  if (job.pid > 0 && job.fd >= 0) {
    shutdown(job.fd,SHUT_WR);
    if (fcntl(job.fd,F_SETFL,O_NONBLOCK) == 0) {
      desktop_invalidate();
      return;
    }
  }
  cancel_job();
  view.error = T_world_clock_error;
  desktop_invalidate();
}
static void finish(bool succeeded) {
  if (job.generation != view.generation) return;
  if (job.action==MEETING) {
    job.data[job.used]=0;
    char *end=NULL;
    long long minute=succeeded && !strncmp(job.data,"M\t",2) ? strtoll(job.data+2,&end,10) : 0;
    if (end && end==job.data+job.used-1 && *end=='\n' && minute>=job.minute && minute-job.minute<7*1440) {
      preview.meeting=true;
      preview.minute=minute;
      preview.rows.count=0;
      preview.dirty=true;
      view.top=view.selected=0;
    } else view.error=succeeded && !strcmp(job.data,"none\n") ? T_world_clock_no_meeting : T_world_clock_error;
    desktop_invalidate();
    return;
  }
  struct ClockRows rows = {0};
  bool valid=succeeded && decode(&rows,job.action == FIND_CLOCKS);
  if (job.action==PREVIEW_CLOCKS) {
    if (job.minute!=preview.minute) return;
    if (valid) preview.rows=rows;
    else view.error=T_world_clock_error;
    if (view.visible) desktop_invalidate();
    return;
  }
  if (!valid) {
    view.error = succeeded && job.used == sizeof "E\tfull\n"-1 &&
                 !memcmp(job.data,"E\tfull\n",job.used) ? T_world_clock_full : T_world_clock_error;
  } else {
    if (job.action == ADD_CLOCK) mode(false);
    view.rows = rows;
    if (!preview.minute) view.error = 0;
    if (view.selected >= rows.count) view.selected = rows.count ? rows.count-1 : 0;
  }
  view.loaded = true;
  view.minute = job.minute;
  view.locale = job.locale;
  if (view.visible) desktop_invalidate();
}

void clock_world_poll(short events) {
  if (!clock_world_pending()) return;
  if (job.fd >= 0 && events) {
    while (job.used < sizeof job.data-1) {
      ssize_t count = read(job.fd,job.data+job.used,sizeof job.data-1-job.used);
      if (count > 0) { job.used += (size_t)count; continue; }
      if (count < 0 && errno == EINTR) continue;
      if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK) && !(events & (POLLERR|POLLNVAL))) break;
      job.failed = count < 0;
      close_reader();
      break;
    }
    if (job.used == sizeof job.data-1) job.failed = true;
  }
  if (job.failed || linux_retention_ms() >= job.deadline) cancel_job();
  if (job.fd >= 0) return;
  int status = 0;
  pid_t child = waitpid(job.pid,&status,WNOHANG);
  if (!child || (child < 0 && errno == EINTR)) return;
  job.pid = 0;
  finish(child > 0 && !job.failed && WIFEXITED(status) && WEXITSTATUS(status) == 0);
}

static void schedule_search(uint64_t when) {
  strcpy(view.observed,view.query);
  view.rows.count = view.top = view.selected = 0;
  view.scroll = (struct ScrollBarInput){0};
  view.error = 0;
  view.dirty = true;
  view.search_at = when;
  // 保留已送出的新增或移除。只讓較舊的查詢結果失效。
  if (!job.pid || job.action == FIND_CLOCKS) ++view.generation;
}

void clock_world_tick(bool visible) {
  view.visible = visible;
  if (!visible) return;
  uint64_t now = linux_retention_ms();
  if (view.finding) {
    if (strcmp(view.query,view.observed)) schedule_search(now+QUERY_DELAY);
    if (!view.dirty && view.loaded && view.locale != desktop_locale()) schedule_search(now);
    if (view.dirty && now >= view.search_at && !clock_world_pending()) {
      view.dirty = false;
      start(FIND_CLOCKS,view.observed);
      if (!job.pid) { view.loaded = true; view.locale = desktop_locale(); }
    }
  } else if (!clock_world_pending() && preview.dirty) {
    preview.dirty=false;
    start(PREVIEW_CLOCKS,NULL);
  } else if (!clock_world_pending() &&
             (!view.loaded || view.minute != time(NULL)/60 || view.locale != desktop_locale())) {
    if (preview.minute && view.locale!=desktop_locale()) preview.dirty=true;
    start(LIST_CLOCKS,NULL);
    if (!job.pid) { view.loaded = true; view.minute = job.minute; view.locale = job.locale; }
  }
  if (scroll_bar_tick(&view.scroll,hal.millis())) desktop_invalidate();
}

static bool entry_error(void) { return view.focus==TIME_FIELD && entry.invalid; }
static bool meeting_enabled(void) {
  return !view.finding && view.focus!=TIME_FIELD && display_rows()->count>=2;
}
static struct ControlRect duration_box(int h,int step) {
  return (struct ControlRect){step<0 ? 12 : step>0 ? 118 : 48,h-42,step ? 34 : 68,34};
}
static struct ControlRect meeting_box(int w,int h) {
  return (struct ControlRect){160,h-42,w-172,34};
}
static bool meeting_ready(void) {
  return meeting_enabled() && (!view.error || view.error==T_world_clock_no_meeting);
}
static int adjusted_duration(int step) {
  int value=step ? meeting_minutes+step*MEETING_STEP : MEETING_DEFAULT;
  return value<MEETING_STEP ? MEETING_STEP : value>MEETING_MAX ? MEETING_MAX : value;
}
static void adjust_duration(int step) {
  int next=adjusted_duration(step);
  if (next==meeting_minutes || (job.pid && job.action==MEETING)) return;
  meeting_minutes=next;
  preview.meeting=false;
  view.error=0;
  desktop_invalidate();
}
static struct ListView list(int w,int h) {
  int y=ROW_Y;
  int available=h-y-(meeting_enabled() ? 48 : (view.error || entry_error() ? 30 : 10));
  int fit=available/54;
  int row_height=available/(fit>=4 ? 4 : fit>0 ? fit : 1);
  if (row_height<54) row_height=54;
  if (row_height>78) row_height=78;
  struct ListView rows=list_view((struct ControlRect){12,y,w-28,available},view.finding ? ROW_HEIGHT : row_height);
  size_t last = scroll_last(display_rows()->count,(size_t)rows.rows);
  if (view.top > last) view.top = last;
  return rows;
}
static struct ScrollBar bar(int w,struct ListView rows) {
  return scroll_bar((struct ControlRect){w-17,rows.area.y,15,rows.area.h},
                    display_rows()->count,(size_t)rows.rows,view.top);
}
static bool retry_list(void) { return !view.finding && view.error == T_world_clock_error; }
static struct ControlRect action_box(int w) {
  if (view.finding) return control_quick_button(w-52,96);
  if (preview.minute) return clock_add_box(w,T_world_clock_live);
  return retry_list() ? control_quick_button(w-52,54) : clock_add_box(w,T_world_clock_add);
}
static struct ControlRect back_box(void) { return control_quick_button(12,96); }
static struct ControlRect search_box(int w) { return (struct ControlRect){58,96,w-116,36}; }
static struct ControlRect row_button(struct ControlRect row) {
  return (struct ControlRect){row.x+row.w-48,row.y+(row.h-36)/2,34,36};
}
static void compare_time(int minutes) {
  if (job.pid && job.action==MEETING) ++view.generation;
  if (view.finding || (job.pid && (job.action==ADD_CLOCK || job.action==REMOVE_CLOCK))) return;
  preview.meeting=false;
  if (!minutes) {
    preview.minute=0;
    preview.dirty=false;
  } else {
    time_t base=preview.minute ? preview.minute : time(NULL)/60;
    preview.minute=base+minutes;
    preview.rows.count=0;
    preview.dirty=true;
  }
  view.error=0;
  desktop_invalidate();
}
static struct ControlRect step_box(int w,int direction) {
  return (struct ControlRect){direction<0 ? 12 : w-66,98,54,32};
}
static struct ControlRect stamp_box(int w) { return (struct ControlRect){72,98,w-144,32}; }
static void begin_entry(void) {
  if (job.pid && job.action==MEETING) ++view.generation;
  if (job.pid && (job.action==ADD_CLOCK || job.action==REMOVE_CLOCK)) return;
  time_t sample=preview.minute ? preview.minute*60 : time(NULL);
  struct tm local;
  if (!localtime_r(&sample,&local)) return;
  strftime(entry.text,sizeof entry.text,"%Y-%m-%d %H:%M",&local);
  entry.invalid=false;
  focus(TIME_FIELD);
  input_caret_reset();
}
static void end_entry(void) {
  desktop_discard_input();
  view.focus=TOOLBAR;
}
static void apply_entry(bool later) {
  if (desktop_commit_input()) return;
  time_t times[2];
  int count=clock_local_candidates(entry.text,times);
  if (!count) { entry.invalid=true; return; }
  end_entry();
  preview.meeting=false;
  preview.minute=times[later ? count-1 : 0];
  preview.rows.count=0;
  preview.dirty=true;
  view.error=0;
}
static void draw_comparison(int w) {
  if (view.focus==TIME_FIELD) {
    struct ControlRect b=stamp_box(w),left=step_box(w,-1),right=step_box(w,1);
    control_field(b.x,b.y,b.w,b.h,true);
    input_draw_line(b.x+6,b.y+7,b.x+b.w-6,entry.text,"YYYY-MM-DD HH:MM",true);
    time_t times[2];
    int count=clock_local_candidates(entry.text,times);
    if (count) entry.invalid=false;
    bool fold=count==2;
    unsigned first=fold ? T_world_clock_first : T_back;
    unsigned last=fold ? T_world_clock_second : T_done;
    clock_caption(left,tr(first),true,false);
    clock_caption(right,tr(last),true,true);
    control_hint(left,first);
    control_hint(right,last);
    return;
  }
  for (int step=-1;step<=1;step+=2) {
    struct ControlRect b=step_box(w,step);
    clock_caption(b,step<0 ? "−30" : "+30",true,false);
    control_hint(b,step<0 ? T_world_clock_earlier : T_world_clock_later);
  }
  char stamp[48],title[128];
  time_t sample=preview.minute ? preview.minute*60 : time(NULL);
  struct tm local;
  if (!localtime_r(&sample,&local)) return;
  strftime(stamp,sizeof stamp,"%Y-%m-%d  %H:%M",&local);
  struct ControlRect bar=stamp_box(w);
  snprintf(title,sizeof title,"%s  %s",tr(preview.minute ? T_clock_local : T_world_clock_compare),stamp);
  if (text_width_pixels(title,13)>bar.w-10)
    snprintf(title,sizeof title,"%s  %s",tr(preview.minute ? T_clock_local : T_world_clock_compare),stamp+5);
  if (text_width_pixels(title,12)>bar.w-8) snprintf(title,sizeof title,"%s",stamp);
  if (preview.minute && preview.rows.count) control_hint(bar,T_world_clock_compare);
  else if (!preview.minute) control_hint(bar,T_world_clock_edit);
  rounded(bar.x,bar.y,bar.w,bar.h,9,preview.minute ? TINT : ROW_SURFACE);
  control_fit_caption(bar,title,preview.minute ? ACCENT : INK,15,true);
}
static bool busy(void) {
  if (preview.minute) return preview.dirty || (job.pid && job.action==PREVIEW_CLOCKS);

  return view.dirty || (view.finding && strcmp(view.query,view.observed)) ||
         (job.pid > 0 && job.generation == view.generation);
}

static void draw_city(struct ControlRect row,struct ControlRect button,const struct ClockRow *clock,
                      const struct tm *local,const char *zone,bool inline_badge) {
  int x=row.x+12, right=button.x-10, top=row.y+(row.h-46)/2-1;
  char badge[20],difference[20]="",detail[112];
  snprintf(badge,sizeof badge,"UTC%s",clock->offset);
  int badge_width=text_width_pixels(badge,12)+12;
  int column=badge_width>76 ? badge_width : 76;
  int width=right-column-x-8;
  int day=0;
  bool here=!strcmp(clock->zone,zone);
  struct ClockComparison comparison;
  if (!here && local && clock_compare(clock->time,clock->offset,(int)(local->tm_gmtoff/60),&comparison)) {
    int delta=comparison.difference;
    day=comparison.days;
    snprintf(difference,sizeof difference,"%c%02d:%02d",delta<0 ? '-' : '+',abs(delta)/60,abs(delta)%60);
  }
  const char *tag=here ? tr(T_clock_local) :
                  day==-2 ? tr(T_clock_two_days_back) : day==-1 ? tr(T_clock_yesterday) :
                  day==1 ? tr(T_clock_tomorrow) : day==2 ? tr(T_clock_two_days_ahead) : NULL;
  int name_width=width;
  if (tag) {
    int tw=text_width_pixels(tag,12)+12;
    if (tw+40<=width) {
      name_width-=tw+6;
      int tx=x+text_width_pixels(clock->name,18)+6;
      if (tx>x+width-tw) tx=x+width-tw;
      rounded(tx,top+3,tw,19,6,TINT);
      row_label_pixels(tx,top+3,tw,19,tag,ACCENT,12,true);
    }
  }
  control_ellipsis((struct ControlRect){x,top,name_width,24},clock->name,INK,18);
  snprintf(detail,sizeof detail,"%s",clock->date);
  if (*difference) {
    snprintf(detail,sizeof detail,"%s · %s %s",clock->date,tr(T_clock_difference),difference);
    if (text_width_pixels(detail,13)>width)
      snprintf(detail,sizeof detail,"%s · %s",clock->date,difference);
  }
  int pixels=text_width_pixels(detail,13)>width ? 12 : 13;
  if (*difference && text_width_pixels(detail,pixels)>width)
    snprintf(detail,sizeof detail,"%s · %s",strlen(clock->date)==10 ? clock->date+5 : clock->date,difference);
  control_ellipsis((struct ControlRect){x,top+25,width,20},detail,DIM,pixels);
  if (inline_badge && text_width_pixels(detail,pixels)+badge_width+10>width) inline_badge=false;
  int bx=inline_badge ? x+text_width_pixels(detail,pixels)+9 : right-badge_width;
  rounded(bx,top+25,badge_width,19,5,NAV);
  row_label_pixels(bx,top+25,badge_width,19,badge,DIM,12,true);
  int size=inline_badge ? 23 : 20;
  int tw=text_width_pixels(clock->time,size);
  row_label_pixels(right-tw,inline_badge ? row.y : top,tw,inline_badge ? row.h-4 : 24,clock->time,INK,size,false);
}

void clock_world_draw(int w,int h) {
  struct ControlRect action = action_box(w);
  if (!view.finding) draw_comparison(w);
  if (preview.minute) {
    if (view.focus==TOOLBAR) control_focus_outline(action);
    control_action(action.x,action.y,action.w,IC_TIME,tr(T_world_clock_live),true);
    control_hint(action,T_world_clock_live);
  }
  else if (busy() && !view.finding && display_rows()->count) {
    control_face(action.x,action.y,action.w,action.h,false);
    linux_activity(action.x+action.w/2-12,action.y+6,ACCENT);
  } else if (!view.finding && !retry_list()) clock_add_action(action,T_world_clock_add,view.focus==TOOLBAR);
  else {
    if (view.focus==TOOLBAR && window_focus()==WIN_TIME) control_focus_outline(action);
    control_icon_action(action,view.finding ? IC_SEARCH : IC_RELOAD,
                        view.finding ? T_files_search : T_notification_retry,!view.finding);
  }
  if (view.finding) {
    control_icon_action(back_box(),IC_BACK,T_back,false);
    struct ControlRect box = search_box(w);
    bool focused = clock_world_editor() && window_focus() == WIN_TIME;
    control_field(box.x,box.y,box.w,box.h,focused);
    input_draw_line(box.x+8,box.y+10,box.x+box.w-8,view.query,tr(T_world_clock_search),focused);
  }
  if (busy() && (view.finding || !display_rows()->count)) {
    linux_activity(view.finding ? 20 : 16,ROW_Y+10,ACCENT);
    row_label(42,ROW_Y,w-56,38,tr(view.finding ? T_quick_launch_loading : T_monitor_loading),DIM,1,false);
    return;
  }
  if (!display_rows()->count && view.loaded && !view.error)
    row_label(20,ROW_Y,w-36,36,tr(view.finding ? T_world_clock_no_results : T_world_clock_empty),DIM,1,false);
  time_t sampled=(preview.minute ? preview.minute : view.minute)*60;
  struct tm local;
  const struct tm *reference=view.finding ? NULL : localtime_r(&sampled,&local);
  const char *zone=clock_zone_local_id();
  // 整欄一起換行，避免本機與其他城市的時間基線不同。
  int full_width=text_width_pixels("0000-00-00 ·  -00:00",13)+text_width_pixels(tr(T_clock_difference),13);
  bool inline_badge=w>=full_width+text_width_pixels("UTC+00:00",12)+204;
  struct ListView rows = list(w,h);
  for (int i = 0; i < rows.rows && view.top+(size_t)i < display_rows()->count; ++i) {
    size_t index = view.top+(size_t)i;
    struct ControlRect row = list_view_row(rows,i);
    const struct ClockRow *clock = &display_rows()->items[index];
    struct ControlRect button = row_button(row);
    bool selected=view.focus==CLOCK_ROWS && view.selected==index;
    if (view.finding) {
      list_view_row_draw(row,selected,true);
      int width=button.x-row.x-17;
      control_ellipsis((struct ControlRect){row.x+9,row.y+3,width,22},clock->name,INK,16);
      control_ellipsis((struct ControlRect){row.x+9,row.y+25,width,20},clock->zone,DIM,13);
    } else {
      clock_card_selected(row.x,row.y+2,row.w,row.h-7,selected);
      if (preview.minute) button.x=row.x+row.w-4;
      draw_city(row,button,clock,reference,zone,inline_badge);
      if (preview.minute) continue;
      control_face(button.x,button.y,button.w,button.h,false);
    }
    if (!busy()) {
      linux_icon(view.finding ? IC_ADD : IC_DELETE,button.x+7,button.y+8,20,DIM,0);
      control_hint(button,view.finding ? T_world_clock_select : T_world_clock_remove);
    }
  }
  scroll_bar_draw(bar(w,rows),&view.scroll);
  if (meeting_ready()) {
    bool searching=job.pid && job.action==MEETING;
    char label[48];
    snprintf(label,sizeof label,"%d %s",meeting_minutes,tr(T_world_clock_min));
    for (int step=-1;step<=1;step++) {
      struct ControlRect item=duration_box(h,step);
      bool enabled=!searching && adjusted_duration(step)!=meeting_minutes;
      if (step) control_face(item.x,item.y,item.w,item.h,false);
      control_fit_caption(item,step<0 ? "−" : step>0 ? "+" : label,
                          step ? (enabled ? ACCENT : DIM) : INK,step ? 19 : 14,true);
      if (enabled) control_hint(item,step<0 ? T_world_clock_shorter : step>0 ? T_world_clock_longer : T_world_clock_duration_reset);
    }
    struct ControlRect box=meeting_box(w,h);
    control_face(box.x,box.y,box.w,box.h,false);
    if (searching) linux_activity(box.x+box.w/2-12,box.y+5,ACCENT);
    else {
      unsigned title=preview.meeting ? T_world_clock_next_meeting : T_world_clock_meeting;
      unsigned caption=view.error ? view.error : title;
      if (text_width_pixels(tr(caption),14)+12>box.w)
        caption=view.error ? T_world_clock_no_slot : preview.meeting ? T_world_clock_next_short : T_world_clock_find_short;
      control_fit_caption(box,tr(caption),busy() ? DIM : ACCENT,14,true);
      if (!busy()) control_hint(box,title);
    }
  } else if (entry_error() || view.error)
    control_fit_caption((struct ControlRect){12,h-28,w-24,24},tr(entry_error() ? T_world_clock_invalid : view.error),INK,14,false);
}

static void use_row(void) {
  if (preview.minute || view.selected >= view.rows.count || busy() || clock_world_pending()) return;
  start(view.finding ? ADD_CLOCK : REMOVE_CLOCK,view.rows.items[view.selected].zone);
}
static void submit_search(void) {
  if (clock_world_pending() && job.action == ADD_CLOCK) return;
  focus(CLOCK_ROWS);
  schedule_search(0);
}
static void use_toolbar(void) {
  if (preview.minute) compare_time(0);
  else if (view.finding) submit_search();
  else if (retry_list()) { view.loaded = false; view.error = 0; }
  else if (!clock_world_pending()) mode(true);
}
void clock_world_tap(int x,int y,int w,int h) {
  if (view.focus==TIME_FIELD) {
    time_t times[2];
    if (control_contains(step_box(w,1),x,y)) apply_entry(true);
    else if (control_contains(step_box(w,-1),x,y) && clock_local_candidates(entry.text,times)==2) apply_entry(false);
    else if (!control_contains(stamp_box(w),x,y)) {
      end_entry();
      if (control_contains(action_box(w),x,y)) use_toolbar();
    }
  }
  else if (meeting_ready() && y>=h-42 && y<h-8) {
    for (int step=-1;step<=1;step++)
      if (control_contains(duration_box(h,step),x,y)) adjust_duration(step);
    if (control_contains(meeting_box(w,h),x,y) && !busy() && !job.pid) start(MEETING,NULL);
  }
  else if (!view.finding && control_contains(stamp_box(w),x,y)) begin_entry();
  else if (!view.finding && control_contains(step_box(w,-1),x,y)) compare_time(-30);
  else if (!view.finding && control_contains(step_box(w,1),x,y)) compare_time(30);
  else if (view.finding && control_contains(back_box(),x,y)) mode(false);
  else if (control_contains(action_box(w),x,y)) use_toolbar();
  else if (view.finding && control_contains(search_box(w),x,y)) focus(SEARCH_FIELD);
  else {
    struct ListView rows = list(w,h);
    if (!scroll_bar_press(bar(w,rows),&view.scroll,x,y,hal.millis(),&view.top)) {
      int hit = list_view_hit(rows,x,y);
      if (hit < 0 || busy() || view.top+(size_t)hit >= display_rows()->count) return;
      view.selected = view.top+(size_t)hit;
      focus(CLOCK_ROWS);
      if (view.finding || control_contains(row_button(list_view_row(rows,hit)),x,y)) use_row();
    }
  }
  desktop_invalidate();
}

bool clock_world_key(unsigned key,bool down,bool reverse,int h) {
  if (view.focus==TIME_FIELD) {
    if (key!=KEY_ENTER && key!=KEY_KP_ENTER && key!=KEY_ESCAPE && key!=KEY_TAB) return false;
    if (down) {
      if (key==KEY_ESCAPE || key==KEY_TAB) end_entry();
      else apply_entry(reverse);
      desktop_invalidate();
    }
    return true;
  }
  switch (key) {
  case KEY_MINUS: case KEY_KP_MINUS: case KEY_EQUAL: case KEY_KP_PLUS:
    if (!meeting_ready()) return false;
    if (down) adjust_duration(key==KEY_MINUS || key==KEY_KP_MINUS ? -1 : 1);
    break;
  case KEY_F3:
    if (!meeting_ready()) return false;
    if (down && !busy() && !job.pid) start(MEETING,NULL);
    break;
  case KEY_F2:
    if (view.finding) return false;
    if (down) begin_entry();
    break;
  case KEY_LEFT: case KEY_RIGHT:
    if (view.finding) return false;
    if (down) compare_time((key==KEY_LEFT ? -1 : 1)*(reverse ? 1440 : 30));
    break;
  case KEY_ESCAPE:
    if (preview.minute) {
      if (down) compare_time(0);
      break;
    }
    if (!view.finding) return false;
    if (down) mode(false);
    break;
  case KEY_TAB:
    if (down) {
      if (view.finding) {
        if (view.focus == SEARCH_FIELD) focus(!reverse && display_rows()->count ? CLOCK_ROWS : TOOLBAR);
        else if (view.focus == CLOCK_ROWS) focus(reverse ? SEARCH_FIELD : TOOLBAR);
        else focus(reverse && display_rows()->count ? CLOCK_ROWS : SEARCH_FIELD);
      } else if (display_rows()->count) focus(view.focus == TOOLBAR ? CLOCK_ROWS : TOOLBAR);
    }
    break;
  case KEY_UP: case KEY_DOWN: case KEY_PAGEUP: case KEY_PAGEDOWN:
    if (down && display_rows()->count && !busy()) {
      int rows = list(0,h).rows;
      int step = key == KEY_PAGEUP || key == KEY_PAGEDOWN ? rows : 1;
      if (view.focus == CLOCK_ROWS)
        view.selected = scroll_step(view.selected,display_rows()->count-1,key == KEY_UP || key == KEY_PAGEUP ? -step : step);
      focus(CLOCK_ROWS);
      if (view.selected < view.top) view.top = view.selected;
      else if (rows > 0 && view.selected >= view.top+(size_t)rows) view.top = view.selected-(size_t)rows+1;
      scroll_bar_show(&view.scroll,hal.millis());
    }
    break;
  case KEY_ENTER: case KEY_KP_ENTER: case KEY_SPACE:
    if (key == KEY_SPACE && clock_world_editor()) return false;
    if (down) {
      if (view.focus != CLOCK_ROWS) use_toolbar();
      else if (view.finding) use_row();
    }
    break;
  case KEY_DELETE:
    if (clock_world_editor()) return false;
    if (down && !view.finding && view.focus == CLOCK_ROWS) {
      struct ListView rows=list(0,h);
      if (view.selected>=view.top && view.selected-view.top<(size_t)rows.rows) use_row();
    }
    break;
  default: return false;
  }
  if (down) desktop_invalidate();
  return true;
}

void clock_world_scroll(int lines,int h) {
  size_t next = scroll_step(view.top,scroll_last(display_rows()->count,(size_t)list(0,h).rows),lines);
  if (next == view.top) return;
  view.top = next;
  scroll_bar_show(&view.scroll,hal.millis());
  desktop_invalidate();
}
void clock_world_hover(int x,int y,int w,int h) {
  if (scroll_bar_hover(bar(w,list(w,h)),&view.scroll,x,y,hal.millis())) desktop_invalidate();
}
bool clock_world_motion(int y,bool down,int w,int h) {
  if (!view.scroll.dragging) return false;
  if (scroll_bar_motion(bar(w,list(w,h)),&view.scroll,y,down,hal.millis(),&view.top)) desktop_invalidate();
  return true;
}

const char *clock_world_widget_row(unsigned index,const char **time) {
  if (view.finding || index>=view.rows.count) return NULL;
  *time=view.rows.items[index].time;
  return view.rows.items[index].name;
}
