#define _GNU_SOURCE
#include "clock-world.h"
#include "clock-zone.h"
#include <stdlib.h>
#include "collection.h"
#include "clock-ui.h"
#include "input-text.h"
#include "monitor-view.h"
#include "strings.h"
#include "surface.h"
#include "../kernel/input.h"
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
enum Action { LIST_CLOCKS, FIND_CLOCKS, ADD_CLOCK, REMOVE_CLOCK };
enum Focus { TOOLBAR, SEARCH_FIELD, CLOCK_ROWS };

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
  static char *const verbs[] = {"list","search","add","remove"};
  char locale[12];
  unsigned language = desktop_locale();
  snprintf(locale,sizeof locale,"%u",language);
  char *args[] = {"agenticos","--world-clock","--ui",locale,verbs[action],value,NULL};
  job.generation = view.generation;
  job.action = action;
  job.locale = language;
  job.minute = time(NULL)/60;
  job.deadline = linux_retention_ms()+JOB_TIMEOUT;
  job.used = 0;
  job.failed = false;
  view.error = 0;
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
  struct ClockRows rows = {0};
  if (!succeeded || !decode(&rows,job.action == FIND_CLOCKS)) {
    view.error = succeeded && job.used == sizeof "E\tfull\n"-1 &&
                 !memcmp(job.data,"E\tfull\n",job.used) ? T_world_clock_full : T_world_clock_error;
  } else {
    if (job.action == ADD_CLOCK) mode(false);
    view.rows = rows;
    view.error = 0;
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
  } else if (!clock_world_pending() &&
             (!view.loaded || view.minute != time(NULL)/60 || view.locale != desktop_locale())) {
    start(LIST_CLOCKS,NULL);
    if (!job.pid) { view.loaded = true; view.minute = job.minute; view.locale = job.locale; }
  }
  if (scroll_bar_tick(&view.scroll,hal.millis())) desktop_invalidate();
}

static struct ListView list(int w,int h) {
  int y=view.finding ? ROW_Y : 101;
  int row_height=(h-y-10)/4;
  if (row_height<54) row_height=54;
  if (row_height>78) row_height=78;
  struct ListView rows=list_view((struct ControlRect){12,y,w-28,h-y-10},view.finding ? ROW_HEIGHT : row_height);
  size_t last = scroll_last(view.rows.count,(size_t)rows.rows);
  if (view.top > last) view.top = last;
  return rows;
}
static struct ScrollBar bar(int w,struct ListView rows) {
  return scroll_bar((struct ControlRect){w-17,rows.area.y,15,rows.area.h},
                    view.rows.count,(size_t)rows.rows,view.top);
}
static struct ControlRect action_box(int w) { return view.finding ? control_quick_button(w-52,96) : clock_add_box(w,T_world_clock_add); }
static struct ControlRect back_box(void) { return control_quick_button(12,96); }
static struct ControlRect search_box(int w) { return (struct ControlRect){58,96,w-116,36}; }
static struct ControlRect row_button(struct ControlRect row) {
  return (struct ControlRect){row.x+row.w-48,row.y+(row.h-36)/2,34,36};
}
static bool busy(void) {
  return view.dirty || (view.finding && strcmp(view.query,view.observed)) ||
         (job.pid > 0 && job.generation == view.generation);
}
static bool retry_list(void) { return !view.finding && view.error == T_world_clock_error; }

void clock_world_draw(int w,int h) {
  struct ControlRect action = action_box(w);
  if (!view.finding && !retry_list()) clock_add_action(action,T_world_clock_add,view.focus==TOOLBAR);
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
  if (busy() && (view.finding || !view.rows.count)) {
    linux_activity(view.finding ? 20 : 16,ROW_Y+10,ACCENT);
    row_label(42,ROW_Y,w-56,38,tr(view.finding ? T_quick_launch_loading : T_monitor_loading),DIM,1,false);
    return;
  } else if (busy()) linux_activity(w-78,107,ACCENT);
  if (!view.rows.count && view.loaded && !view.error)
    row_label(20,ROW_Y,w-36,36,tr(view.finding ? T_world_clock_no_results : T_world_clock_empty),DIM,1,false);
  struct ListView rows = list(w,h);
  for (int i = 0; i < rows.rows && view.top+(size_t)i < view.rows.count; ++i) {
    size_t index = view.top+(size_t)i;
    struct ControlRect row = list_view_row(rows,i);
    const struct ClockRow *clock = &view.rows.items[index];
    struct ControlRect button = row_button(row);
    bool selected=view.focus==CLOCK_ROWS && view.selected==index;
    if (view.finding) {
      list_view_row_draw(row,selected,true);
      label(row.x+9,row.y+7,clock->name,INK,1,button.x-8);
      label(row.x+9,row.y+27,clock->zone,DIM,1,button.x-8);
    } else {
      if (selected) rounded(row.x-2,row.y,row.w+4,row.h-3,13,ACCENT);
      clock_card(row.x,row.y+2,row.w,row.h-7);
      int x=row.x+14, width=button.x-x-68;
      row_label_pixels(x,row.y+(row.h-50)/2,width,25,clock->name,INK,19,false);
      char badge[20], detail[120];
      snprintf(badge,sizeof badge,"UTC%s",clock->offset);
      snprintf(detail,sizeof detail,"%s",clock->date);
      time_t now=time(NULL);
      struct tm local;
      int hour,minute;
      if (!strcmp(clock->zone,clock_zone_local_id())) {
        snprintf(detail,sizeof detail,"%s · %s",clock->date,tr(T_clock_local));
      } else if (localtime_r(&now,&local) && sscanf(clock->offset+1,"%2d:%2d",&hour,&minute)==2) {
        int delta=(clock->offset[0]=='-' ? -1 : 1)*(hour*60+minute)-(int)(local.tm_gmtoff/60);
        snprintf(detail,sizeof detail,"%s · %s %c%02d:%02d",clock->date,tr(T_clock_difference),
                 delta<0 ? '-' : '+',abs(delta)/60,abs(delta)%60);
      }
      int bw=text_width_pixels(badge,12)+12, dw=text_width_pixels(detail,13);
      if (dw+bw+9>width) { snprintf(detail,sizeof detail,"%s",clock->date); dw=text_width_pixels(detail,13); }
      row_label_pixels(x,row.y+(row.h-50)/2+28,width,21,detail,DIM,13,false);
      if (dw+bw+7<=width) {
        rounded(x+dw+7,row.y+(row.h-50)/2+29,bw,19,5,NAV);
        row_label_pixels(x+dw+7,row.y+(row.h-50)/2+29,bw,19,badge,DIM,12,true);
      }
      row_label_pixels(button.x-72,row.y,68,row.h-4,clock->time,INK,23,true);
      control_face(button.x,button.y,button.w,button.h,false);
    }
    if (!busy()) {
      linux_icon(view.finding ? IC_ADD : IC_DELETE,button.x+7,button.y+8,20,DIM,0);
      control_hint(button,view.finding ? T_world_clock_select : T_world_clock_remove);
    }
  }
  scroll_bar_draw(bar(w,rows),&view.scroll);
  if (view.error) label(16,h-24,tr(view.error),INK,1,w-14);
}

static void use_row(void) {
  if (view.selected >= view.rows.count || busy() || clock_world_pending()) return;
  start(view.finding ? ADD_CLOCK : REMOVE_CLOCK,view.rows.items[view.selected].zone);
}
static void submit_search(void) {
  if (clock_world_pending() && job.action == ADD_CLOCK) return;
  focus(CLOCK_ROWS);
  schedule_search(0);
}
static void use_toolbar(void) {
  if (view.finding) submit_search();
  else if (retry_list()) { view.loaded = false; view.error = 0; }
  else if (!clock_world_pending()) mode(true);
}
void clock_world_tap(int x,int y,int w,int h) {
  if (view.finding && control_contains(back_box(),x,y)) mode(false);
  else if (control_contains(action_box(w),x,y)) use_toolbar();
  else if (view.finding && control_contains(search_box(w),x,y)) focus(SEARCH_FIELD);
  else {
    struct ListView rows = list(w,h);
    if (!scroll_bar_press(bar(w,rows),&view.scroll,x,y,hal.millis(),&view.top)) {
      int hit = list_view_hit(rows,x,y);
      if (hit < 0 || busy() || view.top+(size_t)hit >= view.rows.count) return;
      view.selected = view.top+(size_t)hit;
      focus(CLOCK_ROWS);
      if (view.finding || control_contains(row_button(list_view_row(rows,hit)),x,y)) use_row();
    }
  }
  desktop_invalidate();
}

bool clock_world_key(unsigned key,bool down,bool reverse,int h) {
  switch (key) {
  case KEY_ESCAPE:
    if (!view.finding) return false;
    if (down) mode(false);
    break;
  case KEY_TAB:
    if (down) {
      if (view.finding) {
        if (view.focus == SEARCH_FIELD) focus(!reverse && view.rows.count ? CLOCK_ROWS : TOOLBAR);
        else if (view.focus == CLOCK_ROWS) focus(reverse ? SEARCH_FIELD : TOOLBAR);
        else focus(reverse && view.rows.count ? CLOCK_ROWS : SEARCH_FIELD);
      } else if (view.rows.count) focus(view.focus == TOOLBAR ? CLOCK_ROWS : TOOLBAR);
    }
    break;
  case KEY_UP: case KEY_DOWN: case KEY_PAGEUP: case KEY_PAGEDOWN:
    if (down && view.rows.count && !busy()) {
      int rows = list(0,h).rows;
      int step = key == KEY_PAGEUP || key == KEY_PAGEDOWN ? rows : 1;
      if (view.focus == CLOCK_ROWS)
        view.selected = scroll_step(view.selected,view.rows.count-1,key == KEY_UP || key == KEY_PAGEUP ? -step : step);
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
    if (down && !view.finding && view.focus == CLOCK_ROWS) use_row();
    break;
  default: return false;
  }
  if (down) desktop_invalidate();
  return true;
}

void clock_world_scroll(int lines,int h) {
  size_t next = scroll_step(view.top,scroll_last(view.rows.count,(size_t)list(0,h).rows),lines);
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
