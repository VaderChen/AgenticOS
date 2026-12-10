#define _GNU_SOURCE
#include "clock-timer.h"
#include "clock-alarm.h"
#include "clock-world.h"
#include "collection.h"
#include "notification-view.h"
#include "strings.h"
#include "surface.h"
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#ifndef CLOCK_TIMER_DIR
#define CLOCK_TIMER_DIR "/etc/agenticos"
#endif
#define TIMER_FILE CLOCK_TIMER_DIR "/timers.state"
enum {
  MAX_TIMERS = 8, MAX_SECONDS = 86400, TITLE_BYTES = 80, ROW_Y = 233, ROW_HEIGHT = 51,
  TAB_Y = 58, TAB_HEIGHT = 30, MAX_LAPS = 64, LAP_Y = 232, LAP_HEIGHT = 34,
  STOPWATCH_REFRESH_MS = 100
};
enum TimerAction { TIMER_START, TIMER_PAUSE, TIMER_RESUME, TIMER_REMOVE };
enum TimerError { TIMER_OK, TIMER_INVALID, TIMER_FULL, TIMER_STATE, TIMER_IO };
enum StopwatchState { STOPWATCH_IDLE, STOPWATCH_RUNNING, STOPWATCH_PAUSED };
enum StopwatchAction { STOPWATCH_STATUS, STOPWATCH_START, STOPWATCH_PAUSE,
                       STOPWATCH_RESUME, STOPWATCH_LAP, STOPWATCH_RESET };
enum { START_BUTTON = 6, TIMER_LIST, TIMER_FOCUS_COUNT };
struct Timer {
  uint64_t id, ends, wall_end, paused;
  unsigned duration;
  bool signaled;
  char title[TITLE_BYTES+1];
};
static struct {
  struct Timer timers[MAX_TIMERS];
  size_t count;
  uint64_t last_id;
} state;
static char boot_id[37];
static size_t top, selected;
static int focus = START_BUTTON;
static unsigned duration = 300;
static enum TimerError error;
static uint64_t last_draw;
static struct ScrollBarInput scroll;
enum ClockPage { COUNTDOWN_PAGE, STOPWATCH_PAGE, ALARM_PAGE, WORLD_PAGE, CLOCK_PAGE_COUNT };
static enum ClockPage page;
static struct {
  uint64_t started, elapsed, laps[MAX_LAPS];
  size_t count;
  enum StopwatchState state;
} stopwatch;
static size_t lap_top;
static bool lap_focus;
static uint64_t last_stopwatch_draw;
static struct ScrollBarInput lap_scroll;

static uint64_t stopwatch_elapsed(uint64_t now) {
  return stopwatch.elapsed+(stopwatch.state == STOPWATCH_RUNNING ? now-stopwatch.started : 0);
}

static enum TimerError stopwatch_change(enum StopwatchAction action, uint64_t now) {
  switch (action) {
  case STOPWATCH_STATUS: return TIMER_OK;
  case STOPWATCH_START:
  case STOPWATCH_RESUME:
    if (stopwatch.state != (action == STOPWATCH_START ? STOPWATCH_IDLE : STOPWATCH_PAUSED))
      return TIMER_STATE;
    stopwatch.started = now;
    stopwatch.state = STOPWATCH_RUNNING;
    break;
  case STOPWATCH_PAUSE:
    if (stopwatch.state != STOPWATCH_RUNNING) return TIMER_STATE;
    stopwatch.elapsed = stopwatch_elapsed(now);
    stopwatch.state = STOPWATCH_PAUSED;
    break;
  case STOPWATCH_LAP:
    if (stopwatch.state != STOPWATCH_RUNNING) return TIMER_STATE;
    if (stopwatch.count == MAX_LAPS) return TIMER_FULL;
    stopwatch.laps[stopwatch.count++] = stopwatch_elapsed(now);
    if (lap_top && !lap_scroll.dragging) ++lap_top;
    if (stopwatch.count == MAX_LAPS) lap_focus = false;
    break;
  case STOPWATCH_RESET:
    if (stopwatch.state == STOPWATCH_RUNNING) return TIMER_STATE;
    stopwatch.state = STOPWATCH_IDLE;
    stopwatch.elapsed = stopwatch.count = lap_top = 0;
    lap_focus = false;
    lap_scroll = (struct ScrollBarInput){0};
    break;
  }
  if (page == STOPWATCH_PAGE && window_content_visible(WIN_TIME)) desktop_invalidate();
  return TIMER_OK;
}

size_t stopwatch_request(const char *request, char *out, size_t capacity) {
  static const char *const actions[] = {"status","start","pause","resume","lap","reset"};
  unsigned action = 0;
  while (action < sizeof actions/sizeof *actions && strcmp(request,actions[action])) ++action;
  if (action == sizeof actions/sizeof *actions) return 0;
  uint64_t now = linux_retention_ms();
  enum TimerError result = stopwatch_change((enum StopwatchAction)action,now);
  static const char *const names[] = {"idle","running","paused"};
  int first = result ? snprintf(out,capacity,"E\t%s\n",result == TIMER_FULL ? "full" : "state") :
      snprintf(out,capacity,"v1\t%s\t%" PRIu64 "\n",names[stopwatch.state],stopwatch_elapsed(now));
  if (first < 0 || (size_t)first >= capacity) return 0;
  size_t length = (size_t)first;
  if (result) return length;
  for (size_t i = 0; i < stopwatch.count; ++i) {
    int size = snprintf(out+length,capacity-length,"%" PRIu64 "\n",stopwatch.laps[i]);
    if (size < 0 || (size_t)size >= capacity-length) return 0;
    length += (size_t)size;
  }
  return length;
}

static uint64_t wall_ms(void) {
  struct timespec t;
  if (clock_gettime(CLOCK_REALTIME,&t) || t.tv_sec < 0) return 0;
  return (uint64_t)t.tv_sec*1000+(uint64_t)t.tv_nsec/1000000;
}
static uint64_t remaining(const struct Timer *timer, uint64_t now) {
  return timer->paused ? timer->paused : timer->ends > now ? timer->ends-now : 0;
}
static bool number(const char *text, uint64_t *value) {
  if (!text || *text < '0' || *text > '9') return false;
  char *end;
  errno = 0;
  uintmax_t parsed = strtoumax(text,&end,10);
  if (*end || errno == ERANGE || parsed > UINT64_MAX) return false;
  *value = (uint64_t)parsed;
  return true;
}
static bool valid_title(const char *text) {
  if (!text || strlen(text) > TITLE_BYTES) return false;
  for (const unsigned char *c = (const unsigned char *)text; *c; ++c)
    if (*c < ' ' || *c == 127) return false;
  return true;
}
static void load_boot_id(void) {
  FILE *file = fopen("/proc/sys/kernel/random/boot_id","r");
  if (!file) return;
  char line[40];
  if (fgets(line,sizeof line,file) && strlen(line) == 37 && line[36] == '\n') {
    line[36] = 0;
    if (strspn(line,"0123456789abcdef-") == 36) memcpy(boot_id,line,sizeof boot_id);
  }
  fclose(file);
}
static bool saved_timer(char *line, bool same_boot, uint64_t now, uint64_t wall, struct Timer *timer) {
  uint64_t seconds;
  if (!number(strsep(&line,"\t"),&timer->id) || !timer->id || timer->id > state.last_id ||
      !number(strsep(&line,"\t"),&seconds) || !seconds || seconds > MAX_SECONDS ||
      !number(strsep(&line,"\t"),&timer->ends) ||
      !number(strsep(&line,"\t"),&timer->wall_end) ||
      !number(strsep(&line,"\t"),&timer->paused) || timer->paused > seconds*1000 ||
      (timer->paused && (timer->ends || timer->wall_end)) ||
      !valid_title(line)) return false;
  timer->duration = (unsigned)seconds;
  snprintf(timer->title,sizeof timer->title,"%s",line);
  if (!timer->paused) {
    bool was_finished = !timer->ends && !timer->wall_end;
    uint64_t left = same_boot ? remaining(timer,now) :
                    timer->wall_end > wall ? timer->wall_end-wall : 0;
    if (left > seconds*1000) left = seconds*1000;
    timer->ends = left ? now+left : 0;
    if (!left) timer->wall_end = 0;
    else if (!same_boot) timer->wall_end = wall+left;
    timer->signaled = was_finished;
  }
  return true;
}
void clock_timer_init(void) {
  clock_alarm_init();
  load_boot_id();
  int fd = open(TIMER_FILE,O_RDONLY|O_NONBLOCK|O_NOFOLLOW|O_CLOEXEC);
  if (fd < 0) return;
  struct stat stat;
  if (fstat(fd,&stat) || !S_ISREG(stat.st_mode) || stat.st_size >= 1800) { close(fd); return; }
  FILE *input = fdopen(fd,"r");
  if (!input) { close(fd); return; }
  char data[1800];
  size_t size = fread(data,1,sizeof data,input);
  fclose(input);
  if (!size || size != (size_t)stat.st_size || data[size-1] != '\n' || memchr(data,0,size)) return;
  data[size] = 0;
  char *row = data, *header = strsep(&row,"\n");
  if (strcmp(strsep(&header,"\t"),"v1")) return;
  const char *saved_boot = strsep(&header,"\t");
  if (!saved_boot || !number(header,&state.last_id)) return;
  bool same_boot = *boot_id && !strcmp(saved_boot,boot_id);
  uint64_t now = linux_retention_ms(), wall = wall_ms();
  while (*row && state.count < MAX_TIMERS) {
    struct Timer timer = {0};
    if (!saved_timer(strsep(&row,"\n"),same_boot,now,wall,&timer) ||
        (state.count && state.timers[state.count-1].id >= timer.id)) break;
    state.timers[state.count++] = timer;
  }
}
static bool save(void) {
  int dir = open(CLOCK_TIMER_DIR,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
  if (dir < 0) return false;
  char staging[] = CLOCK_TIMER_DIR "/.timers.XXXXXX";
  int fd = mkstemp(staging);
  bool renamed = false;
  if (fd >= 0) {
    bool written = dprintf(fd,"v1\t%s\t%" PRIu64 "\n",boot_id,state.last_id) > 0;
    for (size_t i = 0; written && i < state.count; ++i) {
      const struct Timer *t = &state.timers[i];
      written = dprintf(fd,"%" PRIu64 "\t%u\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\t%s\n",
                        t->id,t->duration,t->ends,t->wall_end,t->paused,t->title) > 0;
    }
    bool synced = written && !fsync(fd);
    renamed = !close(fd) && synced && !rename(staging,TIMER_FILE);
    if (!renamed) unlink(staging);
  }
  // rename 已成功時應保留新狀態，避免再把舊內容當成目前狀態。
  if (renamed && fsync(dir)) perror("timers state directory");
  close(dir);
  return renamed;
}
static enum TimerError change(enum TimerAction action, uint64_t value, const char *title) {
  uint64_t now = linux_retention_ms();
  __typeof__(state) before = state;
  if (action == TIMER_START) {
    if (!value || value > MAX_SECONDS || !valid_title(title)) return TIMER_INVALID;
    if (state.count == MAX_TIMERS || state.last_id == UINT64_MAX) return TIMER_FULL;
    struct Timer *t = &state.timers[state.count++];
    *t = (struct Timer){.id=++state.last_id,.duration=(unsigned)value,
                        .ends=now+value*1000,.wall_end=wall_ms()+value*1000};
    snprintf(t->title,sizeof t->title,"%s",title);
  } else {
    size_t index = 0;
    while (index < state.count && state.timers[index].id != value) ++index;
    if (index == state.count) return TIMER_STATE;
    struct Timer *t = &state.timers[index];
    if (action == TIMER_REMOVE) {
      --state.count;
      memmove(t,t+1,(state.count-index)*sizeof *t);
    } else if (action == TIMER_PAUSE && !t->paused && t->ends > now) {
      t->paused = t->ends-now;
      t->ends = t->wall_end = 0;
    } else if (action == TIMER_RESUME && t->paused) {
      t->ends = now+t->paused;
      t->wall_end = wall_ms()+t->paused;
      t->paused = 0;
    } else return TIMER_STATE;
  }
  if (!save()) { state = before; return TIMER_IO; }
  if (selected >= state.count) selected = state.count ? state.count-1 : 0;
  desktop_invalidate();
  return TIMER_OK;
}
bool clock_timer_finished(void) {
  if (clock_alarm_ringing()) return true;
  if (!state.count) return false;
  uint64_t now = linux_retention_ms();
  for (size_t i = 0; i < state.count; ++i) if (!remaining(&state.timers[i],now)) return true;
  return false;
}
void clock_timer_poll(bool can_draw) {
  bool visible = can_draw && window_content_visible(WIN_TIME);
  clock_alarm_poll(visible && page == ALARM_PAGE);
  clock_world_tick(visible && page == WORLD_PAGE);
  if (!visible && !state.count) return;
  uint64_t now = linux_retention_ms();
  const struct Timer *finished = NULL;
  for (size_t i = 0; i < state.count; ++i) {
    struct Timer *t = &state.timers[i];
    if (t->signaled || remaining(t,now)) continue;
    t->signaled = true;
    t->ends = t->wall_end = 0;
    finished = t;
  }
  if (finished) {
    if (!save()) error = TIMER_IO;
    notification_timer_banner(finished->title);
    desktop_invalidate();
  }
  if (!visible) return;
  bool scrolled = page < ALARM_PAGE && scroll_bar_tick(page == STOPWATCH_PAGE ? &lap_scroll : &scroll,hal.millis());
  uint64_t sample = stopwatch_elapsed(now)/STOPWATCH_REFRESH_MS;
  bool refresh = page == STOPWATCH_PAGE && stopwatch.state == STOPWATCH_RUNNING && sample != last_stopwatch_draw;
  if (now/1000 != last_draw || refresh || scrolled) {
    last_draw = now/1000;
    last_stopwatch_draw = sample;
    desktop_invalidate();
  }
}
unsigned clock_timer_wait(unsigned wait_ms, bool can_draw) {
  wait_ms = clock_alarm_wait(wait_ms);
  bool live_stopwatch = can_draw && page == STOPWATCH_PAGE && stopwatch.state == STOPWATCH_RUNNING &&
      window_content_visible(WIN_TIME);
  if (!live_stopwatch && !state.count) return wait_ms;
  uint64_t now = linux_retention_ms();
  if (live_stopwatch) {
    unsigned next = STOPWATCH_REFRESH_MS-(unsigned)(stopwatch_elapsed(now)%STOPWATCH_REFRESH_MS);
    if (next < wait_ms) wait_ms = next;
  }
  for (size_t i = 0; i < state.count; ++i) {
    const struct Timer *t = &state.timers[i];
    if (t->paused || t->signaled) continue;
    uint64_t left = remaining(t,now);
    if (left < wait_ms) wait_ms = (unsigned)left;
  }
  return wait_ms;
}
static const char *state_name(const struct Timer *t, uint64_t now) {
  return t->paused ? "paused" : remaining(t,now) ? "running" : "finished";
}
size_t clock_timer_request(const char *request, char *out, size_t capacity) {
  const char *const errors[] = {NULL,"invalid","full","state","io"};
  enum TimerError result = TIMER_OK;
  if (strcmp(request,"list")) {
    char args[144];
    if (strlen(request) >= sizeof args) return 0;
    strcpy(args,request);
    char *values = args;
    const char *verb = strsep(&values,"\t");
    uint64_t value;
    if (!number(strsep(&values,"\t"),&value)) return 0;
    if (!strcmp(verb,"start")) result = change(TIMER_START,value,values);
    else if (values) return 0;
    else if (!strcmp(verb,"pause")) result = change(TIMER_PAUSE,value,"");
    else if (!strcmp(verb,"resume")) result = change(TIMER_RESUME,value,"");
    else if (!strcmp(verb,"cancel")) result = change(TIMER_REMOVE,value,"");
    else return 0;
  }
  int prefix = result ? snprintf(out,capacity,"E\t%s\n",errors[result]) : snprintf(out,capacity,"v1\n");
  if (prefix < 0 || (size_t)prefix >= capacity) return 0;
  size_t length = (size_t)prefix;
  if (result) return length;
  uint64_t now = linux_retention_ms();
  for (size_t i = 0; i < state.count; ++i) {
    const struct Timer *t = &state.timers[i];
    int n = snprintf(out+length,capacity-length,"%" PRIu64 "\t%u\t%" PRIu64 "\t%s\t%s\n",
                     t->id,t->duration,remaining(t,now),state_name(t,now),t->title);
    if (n < 0 || (size_t)n >= capacity-length) return 0;
    length += (size_t)n;
  }
  return length;
}

static struct ControlRect control(int i, int w) {
  if (i == START_BUTTON) return (struct ControlRect){w/2-22,175,44,36};
  int column = (w-40)/3;
  return (struct ControlRect){20+i/2*column+(i%2 ? column-37 : 0),130,34,36};
}
static struct ListView list(int w, int h) {
  struct ListView result = list_view((struct ControlRect){12,ROW_Y,w-36,h-ROW_Y-28},ROW_HEIGHT);
  size_t last = scroll_last(state.count,(size_t)result.rows);
  if (top > last) top = last;
  return result;
}
static struct ScrollBar bar(int w, struct ListView rows) {
  return scroll_bar((struct ControlRect){w-22,ROW_Y,18,rows.area.h},state.count,(size_t)rows.rows,top);
}
static struct ControlRect row_action(struct ControlRect row, bool remove) {
  return (struct ControlRect){row.x+row.w-(remove ? 38 : 77),row.y+6,34,36};
}
static void format_time(char time[16], unsigned seconds) {
  snprintf(time,16,"%02u:%02u:%02u",seconds/3600,seconds/60%60,seconds%60);
}
static void frame_for(struct ControlRect box, bool selected_control) {
  if (selected_control)
    rounded(box.x-2,box.y-2,box.w+4,box.h+4,CONTROL_RADIUS,ACCENT);
}

static struct ControlRect tab_box(int index, int w) {
  int column = (w-24-6*(CLOCK_PAGE_COUNT-1))/CLOCK_PAGE_COUNT;
  return (struct ControlRect){12+index*(column+6),TAB_Y,column,TAB_HEIGHT};
}
static void switch_tab(enum ClockPage next) {
  if (page == next) return;
  if (page == ALARM_PAGE) clock_alarm_leave();
  if (page == WORLD_PAGE) clock_world_leave();
  scroll.dragging = lap_scroll.dragging = false;
  page = next;
  desktop_invalidate();
}
void clock_timer_select_countdown(void) {
  switch_tab(COUNTDOWN_PAGE);
}
void clock_timer_select_alarm(void) {
  switch_tab(ALARM_PAGE);
}
void clock_timer_select_world(void) {
  switch_tab(WORLD_PAGE);
}
char *clock_timer_editor(void) {
  if (page == WORLD_PAGE) return clock_world_editor();
  return page == ALARM_PAGE ? clock_alarm_editor() : NULL;
}
void clock_timer_close(void) {
  if (page == ALARM_PAGE) clock_alarm_leave();
  if (page == WORLD_PAGE) clock_world_leave();
}
static struct ControlRect stopwatch_button(bool secondary, int w) {
  return (struct ControlRect){w/2+(secondary ? 4 : -48),157,44,36};
}
static struct ListView lap_list(int w, int h) {
  struct ListView rows = list_view((struct ControlRect){12,LAP_Y,w-36,h-LAP_Y-12},LAP_HEIGHT);
  size_t last = scroll_last(stopwatch.count,(size_t)rows.rows);
  if (lap_top > last) lap_top = last;
  return rows;
}
static struct ScrollBar lap_bar(int w, struct ListView rows) {
  return scroll_bar((struct ControlRect){w-22,LAP_Y,18,rows.area.h},
                    stopwatch.count,(size_t)rows.rows,lap_top);
}
static void format_stopwatch(char text[32], uint64_t ms, bool precision) {
  snprintf(text,32,"%02" PRIu64 ":%02u:%02u.%0*u",ms/3600000,
           (unsigned)(ms/60000%60),(unsigned)(ms/1000%60),
           precision ? 3 : 1,(unsigned)(precision ? ms%1000 : ms/100%10));
}
static bool lap_button_enabled(void) {
  return stopwatch.state == STOPWATCH_PAUSED ||
      (stopwatch.state == STOPWATCH_RUNNING && stopwatch.count < MAX_LAPS);
}
static void stopwatch_use(bool secondary) {
  enum StopwatchAction action;
  switch (stopwatch.state) {
  case STOPWATCH_RUNNING: action = secondary ? STOPWATCH_LAP : STOPWATCH_PAUSE; break;
  case STOPWATCH_PAUSED: action = secondary ? STOPWATCH_RESET : STOPWATCH_RESUME; break;
  default:
    if (secondary) return;
    action = STOPWATCH_START;
  }
  stopwatch_change(action,linux_retention_ms());
}
static void stopwatch_draw(int w, int h) {
  control_card(12,94,w-24,108);
  char text[32];
  format_stopwatch(text,stopwatch_elapsed(linux_retention_ms()),false);
  row_label(20,100,w-40,50,text,INK,3,true);
  bool running = stopwatch.state == STOPWATCH_RUNNING;
  bool paused = stopwatch.state == STOPWATCH_PAUSED;
  bool secondary_enabled = lap_button_enabled();
  struct ControlRect primary = stopwatch_button(false,w), secondary = stopwatch_button(true,w);
  frame_for(primary,!lap_focus || !secondary_enabled);
  control_icon_action(primary,running ? IC_PAUSE : IC_PLAY,
      running ? T_stopwatch_pause : paused ? T_stopwatch_resume : T_stopwatch_start,true);
  if (secondary_enabled) {
    frame_for(secondary,lap_focus);
    control_icon_action(secondary,paused ? IC_RELOAD : IC_TIME,
                        paused ? T_stopwatch_reset : T_stopwatch_lap,false);
  } else if (running) {
    row_label(secondary.x,secondary.y,w-20-secondary.x,secondary.h,
              tr(T_stopwatch_full),DIM,1,false);
  }
  struct ListView rows = lap_list(w,h);
  int col = (rows.area.w-60)/2;
  row_label(21,206,44,26,tr(T_stopwatch_lap_number),DIM,1,false);
  row_label(64,206,col,26,tr(T_stopwatch_split),DIM,1,true);
  row_label(64+col,206,col,26,tr(T_stopwatch_total),DIM,1,true);
  if (!stopwatch.count && rows.rows)
    row_label(21,LAP_Y,w-36,LAP_HEIGHT,tr(T_stopwatch_empty),DIM,1,false);
  for (int i = 0; i < rows.rows && lap_top+(size_t)i < stopwatch.count; ++i) {
    size_t lap = stopwatch.count-1-lap_top-(size_t)i;
    struct ControlRect row = list_view_row(rows,i);
    list_view_row_draw(row,false,true);
    snprintf(text,sizeof text,"%zu",lap+1);
    row_label(21,row.y,42,row.h,text,INK,1,false);
    format_stopwatch(text,stopwatch.laps[lap]-(lap ? stopwatch.laps[lap-1] : 0),true);
    row_label(64,row.y,col,row.h,text,INK,1,true);
    format_stopwatch(text,stopwatch.laps[lap],true);
    row_label(64+col,row.y,col,row.h,text,INK,1,true);
  }
  scroll_bar_draw(lap_bar(w,rows),&lap_scroll);
}

void clock_timer_draw(int w, int h) {
  time_t now = time(NULL);
  struct tm local;
  if (localtime_r(&now,&local)) {
    char text[80];
    if (strftime(text,sizeof text,"%Y-%m-%d  %H:%M:%S",&local)) label(18,10,text,INK,2,w-16);
    if (strftime(text,sizeof text,"%Z  UTC%z",&local)) label(18,38,text,DIM,1,w-16);
  }
  static const unsigned tabs[] = {T_countdown_timer,T_stopwatch,T_alarm,T_world_clock};
  static const enum Icon icons[] = {IC_TIME,IC_PLAY,IC_BELL,IC_GLOBE};
  for (int i = 0; i < CLOCK_PAGE_COUNT; ++i) {
    struct ControlRect box = tab_box(i,w);
    bool active = (enum ClockPage)i == page;
    const char *title = tr(tabs[i]);
    if (text_width(title)+10 > box.w) control_icon_action(box,icons[i],tabs[i],active);
    else {
      control_face(box.x,box.y,box.w,box.h,active);
      row_label(box.x,box.y,box.w,box.h,title,active ? PAPER : INK,1,true);
    }
  }
  if (page == STOPWATCH_PAGE) { stopwatch_draw(w,h); return; }
  if (page == ALARM_PAGE) { clock_alarm_draw(w,h); return; }
  if (page == WORLD_PAGE) { clock_world_draw(w,h); return; }
  control_card(12,92,w-24,128);
  static const unsigned captions[] = {T_timer_hours,T_timer_minutes,T_timer_seconds};
  static const unsigned step_hints[][2] = {
    {T_timer_subtract_hour,T_timer_add_hour},
    {T_timer_subtract_minute,T_timer_add_minute},
    {T_timer_subtract_second,T_timer_add_second},
  };
  unsigned values[] = {duration/3600,duration/60%60,duration%60};
  int column = (w-40)/3;
  for (int i = 0; i < 3; ++i) {
    int x = 20+i*column;
    row_label(x,101,column,23,tr(captions[i]),DIM,1,true);
    char digits[4];
    snprintf(digits,sizeof digits,"%02u",values[i]);
    row_label(x+35,130,column-72,36,digits,INK,1,true);
    for (int choice = 0; choice < 2; ++choice) {
      int index = i*2+choice;
      struct ControlRect box = control(index,w);
      frame_for(box,focus == index);
      control_icon_action(box,choice ? IC_ADD : IC_MINIMIZE,step_hints[i][choice],false);
    }
  }
  struct ControlRect start = control(START_BUTTON,w);
  frame_for(start,focus == START_BUTTON);
  control_icon_action(start,IC_PLAY,T_timer_start,true);
  struct ListView rows = list(w,h);
  uint64_t sample = linux_retention_ms();
  if (!state.count && rows.rows) row_label(21,ROW_Y,w-36,42,tr(T_timer_empty),DIM,1,false);
  for (int i = 0; i < rows.rows && top+(size_t)i < state.count; ++i) {
    size_t index = top+(size_t)i;
    const struct Timer *timer = &state.timers[index];
    uint64_t left = remaining(timer,sample);
    struct ControlRect row = list_view_row(rows,i);
    list_view_row_draw(row,focus == TIMER_LIST && selected == index,true);
    char digits[16];
    format_time(digits,(unsigned)((left+999)/1000));
    label(row.x+9,row.y+8,digits,left ? INK : ACCENT,1,row.x+99);
    const char *detail = *timer->title ? timer->title :
        tr(timer->paused ? T_plan_paused : left ? T_timer_running : T_timer_finished);
    label(row.x+101,row.y+8,detail,INK,1,row.x+row.w-83);
    int track = row.w-93;
    rounded(row.x+9,row.y+34,track,4,2,LINE);
    int elapsed = (int)((uint64_t)track*(timer->duration*1000-left)/(timer->duration*1000));
    if (elapsed >= 4) rounded(row.x+9,row.y+34,elapsed,4,2,ACCENT);
    struct ControlRect remove = row_action(row,true);
    linux_icon(IC_CLOSE,remove.x+7,remove.y+8,20,DIM,0);
    control_hint(remove,T_hint_remove_item);
    if (left) {
      struct ControlRect toggle = row_action(row,false);
      linux_icon(timer->paused ? IC_PLAY : IC_PAUSE,toggle.x+7,toggle.y+8,20,ACCENT,0);
      control_hint(toggle,timer->paused ? T_stopwatch_resume : T_plan_pause);
    }
  }
  scroll_bar_draw(bar(w,rows),&scroll);
  static const unsigned errors[] = {0,T_timer_invalid,T_timer_full,T_timer_state,T_timer_io};
  if (error) label(18,h-24,tr(errors[error]),INK,1,w-14);
}
static void use_control(int index) {
  if (index == START_BUTTON) error = change(TIMER_START,duration,"");
  else {
    static const int steps[] = {3600,60,1};
    int next = (int)duration + (index%2 ? steps[index/2] : -steps[index/2]);
    duration = next < 0 ? 0u : next > MAX_SECONDS ? MAX_SECONDS : (unsigned)next;
    error = TIMER_OK;
  }
  desktop_invalidate();
}
static void use_timer(size_t index, bool remove) {
  if (index >= state.count) return;
  const struct Timer *t = &state.timers[index];
  if (!remove && !remaining(t,linux_retention_ms())) return;
  error = change(remove ? TIMER_REMOVE : t->paused ? TIMER_RESUME : TIMER_PAUSE,t->id,"");
  if (!state.count) focus = START_BUTTON;
  desktop_invalidate();
}
void clock_timer_tap(int x, int y, int w, int h) {
  for (int i = 0; i < CLOCK_PAGE_COUNT; ++i) {
    if (control_contains(tab_box(i,w),x,y)) { switch_tab((enum ClockPage)i); return; }
  }
  if (page == ALARM_PAGE) { clock_alarm_tap(x,y,w,h); return; }
  if (page == WORLD_PAGE) { clock_world_tap(x,y,w,h); return; }
  if (page == STOPWATCH_PAGE) {
    if (control_contains(stopwatch_button(false,w),x,y)) {
      lap_focus = false;
      stopwatch_use(false);
    } else if (lap_button_enabled() && control_contains(stopwatch_button(true,w),x,y)) {
      lap_focus = true;
      stopwatch_use(true);
    } else if (scroll_bar_press(lap_bar(w,lap_list(w,h)),&lap_scroll,x,y,hal.millis(),&lap_top)) {
      desktop_invalidate();
    }
    return;
  }
  for (int i = 0; i <= START_BUTTON; ++i) {
    if (control_contains(control(i,w),x,y)) { focus = i; use_control(i); return; }
  }
  struct ListView rows = list(w,h);
  if (scroll_bar_press(bar(w,rows),&scroll,x,y,hal.millis(),&top)) {
    desktop_invalidate();
    return;
  }
  int i = list_view_hit(rows,x,y);
  if (i < 0 || top+(size_t)i >= state.count) return;
  selected = top+(size_t)i;
  focus = TIMER_LIST;
  struct ControlRect row = list_view_row(rows,i);
  if (control_contains(row_action(row,true),x,y)) use_timer(selected,true);
  else if (control_contains(row_action(row,false),x,y)) use_timer(selected,false);
  desktop_invalidate();
}
static bool stopwatch_key(unsigned key, bool down, int h) {
  switch (key) {
  case KEY_TAB: case KEY_LEFT: case KEY_RIGHT:
    if (down && lap_button_enabled()) lap_focus = !lap_focus;
    break;
  case KEY_ENTER: case KEY_KP_ENTER: case KEY_SPACE:
    if (down) stopwatch_use(lap_focus && lap_button_enabled());
    break;
  case KEY_UP: case KEY_DOWN: case KEY_PAGEUP: case KEY_PAGEDOWN:
    if (down) {
      int page = key == KEY_PAGEUP || key == KEY_PAGEDOWN ? lap_list(0,h).rows : 1;
      clock_timer_scroll(key == KEY_UP || key == KEY_PAGEUP ? -page : page,h);
    }
    return true;
  default: return false;
  }
  if (down) desktop_invalidate();
  return true;
}
bool clock_timer_key(unsigned key, bool down, bool reverse, int h) {
  if (key == KEY_F12) {
    if (down) clock_timer_select_world();
    return true;
  }
  if (key == KEY_F6 || key == KEY_F7) {
    if (down) switch_tab(key == KEY_F7 ? ALARM_PAGE : page == STOPWATCH_PAGE ? COUNTDOWN_PAGE : STOPWATCH_PAGE);
    return true;
  }
  if (page == ALARM_PAGE && clock_alarm_key(key,down,reverse,h)) return true;
  if (page == WORLD_PAGE && clock_world_key(key,down,reverse,h)) return true;
  if (key == KEY_ESCAPE) {
    if (down) window_close(WIN_TIME);
    return true;
  }
  if (page >= ALARM_PAGE) return false;
  if (page == STOPWATCH_PAGE) return stopwatch_key(key,down,h);
  switch (key) {
  case KEY_TAB: case KEY_LEFT: case KEY_RIGHT:
    if (down) {
      int count = state.count ? TIMER_FOCUS_COUNT : START_BUTTON+1;
      focus = (focus+count+((key == KEY_LEFT || (key == KEY_TAB && reverse)) ? -1 : 1))%count;
    }
    break;
  case KEY_UP: case KEY_DOWN:
    if (down && state.count) {
      if (focus == TIMER_LIST) selected = scroll_step(selected,state.count-1,key == KEY_UP ? -1 : 1);
      focus = TIMER_LIST;
    }
    break;
  case KEY_ENTER: case KEY_KP_ENTER: case KEY_SPACE:
    if (down) {
      if (focus == TIMER_LIST) use_timer(selected,false);
      else use_control(focus);
    }
    break;
  case KEY_DELETE:
    if (down && focus == TIMER_LIST) use_timer(selected,true);
    break;
  default: return false;
  }
  if (down) {
    size_t visible = (size_t)list(0,h).rows;
    if (focus == TIMER_LIST && visible) {
      if (selected < top) top = selected;
      else if (selected >= top+visible) top = selected-visible+1;
      scroll_bar_show(&scroll,hal.millis());
    }
    desktop_invalidate();
  }
  return true;
}
void clock_timer_scroll(int lines, int h) {
  if (page == ALARM_PAGE) { clock_alarm_scroll(lines,h); return; }
  if (page == WORLD_PAGE) { clock_world_scroll(lines,h); return; }
  if (page == STOPWATCH_PAGE) {
    size_t next = scroll_step(lap_top,scroll_last(stopwatch.count,(size_t)lap_list(0,h).rows),lines);
    if (next == lap_top) return;
    lap_top = next;
    scroll_bar_show(&lap_scroll,hal.millis());
    desktop_invalidate();
    return;
  }
  size_t next = scroll_step(top,scroll_last(state.count,(size_t)list(0,h).rows),lines);
  if (next == top) return;
  top = next;
  scroll_bar_show(&scroll,hal.millis());
  desktop_invalidate();
}
void clock_timer_hover(int x, int y, int w, int h) {
  if (page == ALARM_PAGE) { clock_alarm_hover(x,y,w,h); return; }
  if (page == WORLD_PAGE) { clock_world_hover(x,y,w,h); return; }
  struct ScrollBar track = page == STOPWATCH_PAGE ? lap_bar(w,lap_list(w,h)) : bar(w,list(w,h));
  if (scroll_bar_hover(track,page == STOPWATCH_PAGE ? &lap_scroll : &scroll,x,y,hal.millis())) desktop_invalidate();
}
bool clock_timer_motion(int y, bool down, int w, int h) {
  if (page == ALARM_PAGE) return clock_alarm_motion(y,down,w,h);
  if (page == WORLD_PAGE) return clock_world_motion(y,down,w,h);
  if (page == STOPWATCH_PAGE) {
    if (!lap_scroll.dragging) return false;
    if (scroll_bar_motion(lap_bar(w,lap_list(w,h)),&lap_scroll,y,down,hal.millis(),&lap_top))
      desktop_invalidate();
    return true;
  }
  if (!scroll.dragging) return false;
  if (scroll_bar_motion(bar(w,list(w,h)),&scroll,y,down,hal.millis(),&top)) desktop_invalidate();
  return true;
}
