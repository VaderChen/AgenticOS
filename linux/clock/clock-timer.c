#define _GNU_SOURCE
#include "clock-timer.h"
#include "../input/clipboard.h"
#include "../ui/input-text.h"
#include "clock-zone.h"
#include "clock-alarm.h"
#include "clock-world.h"
#include "../ui/collection.h"
#include "clock-ui.h"
#include "../shell/notification-view.h"
#include "strings.h"
#include "../ui/surface.h"
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <math.h>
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
#define PRESET_FILE CLOCK_TIMER_DIR "/timer-presets.state"
enum {
  PRESET_COUNT = 5, MAX_TIMERS = 8, MAX_SECONDS = 86400, TITLE_BYTES = 80, ROW_HEIGHT = 51,
  TAB_Y = 9, TAB_HEIGHT = 31, MAX_LAPS = 64, LAP_Y = 263, LAP_HEIGHT = 34,
  STOPWATCH_REFRESH_MS = 50
};
enum TimerAction { TIMER_START, TIMER_RENAME, TIMER_PAUSE, TIMER_RESUME, TIMER_RESET, TIMER_RESTART, TIMER_DUPLICATE, TIMER_ADD_MINUTE, TIMER_SUBTRACT_MINUTE, TIMER_REMOVE };
enum TimerError { TIMER_OK, TIMER_INVALID, TIMER_FULL, TIMER_STATE, TIMER_IO, TIMER_TITLE_INVALID };
enum StopwatchState { STOPWATCH_IDLE, STOPWATCH_RUNNING, STOPWATCH_PAUSED };
enum StopwatchAction { STOPWATCH_STATUS, STOPWATCH_START, STOPWATCH_PAUSE,
                       STOPWATCH_RESUME, STOPWATCH_LAP, STOPWATCH_RESET, STOPWATCH_UNDO };
enum { TITLE_FIELD = 6, START_BUTTON, RESET_DURATION, PRESET_TOGGLE, FIRST_PRESET,
       SAVE_PRESET=FIRST_PRESET+PRESET_COUNT, RESTORE_PRESET, TIMER_LIST, TIMER_FOCUS_COUNT };
struct TimerPreset {
  unsigned seconds; // 零表示沿用內建時長
  char title[TITLE_BYTES+1];
};
static const unsigned preset_minutes[PRESET_COUNT]={1,3,5,10,15};
static struct TimerPreset presets[PRESET_COUNT];
static int preset_action, picked_preset=-1;
static unsigned preset_seconds(unsigned i) {
  return presets[i].seconds ? presets[i].seconds : preset_minutes[i]*60;
}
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
static char draft_title[DESKTOP_EDIT_BYTES], rename_title[DESKTOP_EDIT_BYTES];
static uint64_t rename_id;
static enum TimerError error;
static uint64_t last_draw;
static struct ScrollBarInput scroll;
enum ClockPage { ZONE_PAGE, COUNTDOWN_PAGE, STOPWATCH_PAGE, ALARM_PAGE, WORLD_PAGE, CLOCK_PAGE_COUNT };
static enum ClockPage page;
static struct {
  uint64_t started, elapsed, laps[MAX_LAPS];
  size_t count;
  enum StopwatchState state;
} stopwatch;
static size_t lap_top;
static bool lap_focus;
static uint64_t last_stopwatch_draw, lap_copied_until;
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
  case STOPWATCH_UNDO:
    if (!stopwatch.count) return TIMER_STATE;
    // 只退回最近一次分圈的界線。保留總計時，下一圈從前一個界線開始。
    --stopwatch.count;
    if (lap_top) --lap_top;
    lap_scroll = (struct ScrollBarInput){0};
    break;
  case STOPWATCH_RESET:
    if (stopwatch.state == STOPWATCH_RUNNING) return TIMER_STATE;
    stopwatch.state = STOPWATCH_IDLE;
    stopwatch.elapsed = stopwatch.count = lap_top = 0;
    lap_focus = false;
    lap_scroll = (struct ScrollBarInput){0};
    break;
  }
  if (action == STOPWATCH_LAP || action == STOPWATCH_RESET || action == STOPWATCH_UNDO) lap_copied_until = 0;
  if (page == STOPWATCH_PAGE && window_content_visible(WIN_TIME)) desktop_invalidate();
  return TIMER_OK;
}

size_t stopwatch_request(const char *request, char *out, size_t capacity) {
  static const char *const actions[] = {"status","start","pause","resume","lap","reset","undo"};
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
static bool load_state(const char *path,char *data,size_t capacity) {
  int fd = open(path,O_RDONLY|O_NONBLOCK|O_NOFOLLOW|O_CLOEXEC);
  if (fd < 0) return false;
  struct stat stat;
  if (fstat(fd,&stat) || !S_ISREG(stat.st_mode) || stat.st_size<=0 ||
      (uint64_t)stat.st_size>=capacity) { close(fd); return false; }
  FILE *input = fdopen(fd,"r");
  if (!input) { close(fd); return false; }
  size_t size = fread(data,1,capacity,input);
  fclose(input);
  if (size != (size_t)stat.st_size || data[size-1] != '\n' || memchr(data,0,size)) return false;
  data[size] = 0;
  return true;
}
static void load_presets(void) {
  char data[512], *rows=data;
  if (!load_state(PRESET_FILE,data,sizeof data) || strcmp(strsep(&rows,"\n"),"v1")) return;
  struct TimerPreset loaded[PRESET_COUNT]={0};
  while (*rows) {
    char *line=strsep(&rows,"\n");
    uint64_t slot,seconds;
    if (!number(strsep(&line,"\t"),&slot) || !slot || slot>PRESET_COUNT ||
        loaded[slot-1].seconds || !number(strsep(&line,"\t"),&seconds) ||
        !seconds || seconds>MAX_SECONDS || !valid_title(line)) return;
    loaded[slot-1].seconds=(unsigned)seconds;
    strcpy(loaded[slot-1].title,line);
  }
  memcpy(presets,loaded,sizeof loaded);
}
void clock_timer_init(void) {
  clock_zone_init();
  clock_alarm_init();
  load_boot_id();
  load_presets();
  char data[1800];
  if (!load_state(TIMER_FILE,data,sizeof data)) return;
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
static bool write_timers(int fd) {
  if (dprintf(fd,"v1\t%s\t%" PRIu64 "\n",boot_id,state.last_id)<=0) return false;
  for (size_t i=0;i<state.count;++i) {
    const struct Timer *t=&state.timers[i];
    if (dprintf(fd,"%" PRIu64 "\t%u\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\t%s\n",
                t->id,t->duration,t->ends,t->wall_end,t->paused,t->title)<=0) return false;
  }
  return true;
}
static bool write_presets(int fd) {
  if (dprintf(fd,"v1\n")<=0) return false;
  for (unsigned i=0;i<PRESET_COUNT;++i) {
    if (presets[i].seconds && dprintf(fd,"%u\t%u\t%s\n",i+1,presets[i].seconds,presets[i].title)<=0)
      return false;
  }
  return true;
}
static bool save_state(const char *path,bool (*write_data)(int)) {
  int dir = open(CLOCK_TIMER_DIR,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
  if (dir < 0) return false;
  char staging[] = CLOCK_TIMER_DIR "/.timers.XXXXXX";
  int fd = mkstemp(staging);
  bool renamed = false;
  if (fd >= 0) {
    bool synced = write_data(fd) && !fsync(fd);
    renamed = !close(fd) && synced && !rename(staging,path);
    if (!renamed) unlink(staging);
  }
  // rename 已成功時應保留新狀態，避免再把舊內容當成目前狀態。
  if (renamed && fsync(dir)) perror("timers state directory");
  close(dir);
  return renamed;
}
static bool save(void) { return save_state(TIMER_FILE,write_timers); }
static enum TimerError update_preset(unsigned index,unsigned seconds,const char *title) {
  if (index>=PRESET_COUNT || seconds>MAX_SECONDS || !valid_title(title) ||
      (!seconds && *title)) return TIMER_INVALID;
  struct TimerPreset before=presets[index];
  presets[index].seconds=seconds;
  strcpy(presets[index].title,title);
  if (!save_state(PRESET_FILE,write_presets)) {
    presets[index]=before;
    return TIMER_IO;
  }
  if (page==COUNTDOWN_PAGE) desktop_invalidate();
  return TIMER_OK;
}
static bool can_adjust_minute(const struct Timer *t, uint64_t now, enum TimerAction action) {
  if (action == TIMER_SUBTRACT_MINUTE) return t->duration > 60 && remaining(t,now) > 60000;
  return action == TIMER_ADD_MINUTE && t->duration <= MAX_SECONDS-60 && remaining(t,now) > 0;
}
static bool set_running(struct Timer *t,bool run,uint64_t now,uint64_t wall) {
  if (run && t->paused) {
    t->ends=now+t->paused;
    t->wall_end=wall+t->paused;
    t->paused=0;
  } else if (!run && !t->paused && t->ends>now) {
    t->paused=t->ends-now;
    t->ends=t->wall_end=0;
  } else return false;
  return true;
}

static bool reset_timer(struct Timer *t) {
  if (t->paused==t->duration*1000) return false;
  t->ends=t->wall_end=0;
  t->paused=t->duration*1000;
  t->signaled=false;
  return true;
}

static bool restart_finished(struct Timer *t,uint64_t now,uint64_t wall) {
  if (remaining(t,now)) return false;
  t->ends=now+t->duration*1000;
  t->wall_end=wall+t->duration*1000;
  t->signaled=false;
  return true;
}

static enum TimerError change_group(enum TimerAction action) {
  uint64_t now=linux_retention_ms(), wall=wall_ms();
  __typeof__(state) before=state;
  size_t kept=0, next=selected;
  bool changed=false;
  for (size_t i=0;i<state.count;++i) {
    struct Timer *t=&state.timers[i];
    if (action==TIMER_REMOVE) {
      if (!remaining(t,now)) {
        if (i<selected) --next;
        changed=true;
        continue;
      }
      state.timers[kept++]=*t;
    } else if (action==TIMER_RESET) {
      if (t->paused && reset_timer(t)) changed=true;
    } else if (action==TIMER_RESTART) {
      if (restart_finished(t,now,wall)) changed=true;
    } else if (set_running(t,action==TIMER_RESUME,now,wall)) changed=true;
  }
  if (!changed) return TIMER_OK;
  if (action==TIMER_REMOVE) state.count=kept;
  if (!save()) { state=before; return TIMER_IO; }
  selected=next<state.count ? next : state.count ? state.count-1 : 0;
  desktop_invalidate();
  return TIMER_OK;
}
static enum TimerError change(enum TimerAction action, uint64_t value, const char *title) {
  uint64_t now = linux_retention_ms();
  __typeof__(state) before = state;
  if (action == TIMER_DUPLICATE) {
    size_t i = 0;
    while (i < state.count && state.timers[i].id != value) ++i;
    if (i == state.count) return TIMER_STATE;
    const struct Timer *source = &state.timers[i];
    title = source->title;
    value = source->duration;
    action = TIMER_START;
  }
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
    if (action == TIMER_RENAME) {
      if (!valid_title(title)) return TIMER_INVALID;
      snprintf(t->title,sizeof t->title,"%s",title);
    } else if (action == TIMER_REMOVE) {
      --state.count;
      memmove(t,t+1,(state.count-index)*sizeof *t);
    } else if (can_adjust_minute(t,now,action)) {
      bool add = action == TIMER_ADD_MINUTE;
      uint64_t left = remaining(t,now);
      left = add ? left+60000 : left-60000;
      t->duration = add ? t->duration+60 : t->duration-60;
      if (t->paused) t->paused = left;
      else {
        t->ends = now+left;
        t->wall_end = wall_ms()+left;
      }
    } else if (action == TIMER_RESET) {
      if (!reset_timer(t)) return TIMER_OK;
    } else if (action == TIMER_RESTART) {
      if (!restart_finished(t,now,wall_ms())) return TIMER_STATE;
    } else if (action==TIMER_PAUSE || action==TIMER_RESUME) {
      if (!set_running(t,action==TIMER_RESUME,now,wall_ms())) return TIMER_STATE;
    } else return TIMER_STATE;
  }
  if (!save()) { state = before; return TIMER_IO; }
  if (action==TIMER_REMOVE && selected<before.count && before.timers[selected].id>value) --selected;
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
  clock_zone_poll(linux_retention_ms());
  bool visible = can_draw && window_content_visible(WIN_TIME);
  clock_alarm_poll(visible && page == ALARM_PAGE);
  clock_world_tick((visible && page == WORLD_PAGE) ||
                   (desktop_mode()==HOME_DESKTOP && window_focus()==WIN_NONE && theme_widget(THEME_WIDGET_WORLD)));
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
  bool scrolled = page >= COUNTDOWN_PAGE && page < ALARM_PAGE && scroll_bar_tick(page == STOPWATCH_PAGE ? &lap_scroll : &scroll,hal.millis());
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
// 清單回傳所有格子，修改只回傳目標格。啟動在同一個桌面事件內讀取設定和建立倒數。
static size_t preset_reply(char *out,size_t capacity,unsigned slot,uint64_t started) {
  int n=snprintf(out,capacity,"presets-v1\n");
  if (n<0 || (size_t)n>=capacity) return 0;
  size_t length=(size_t)n;
  for (unsigned i=0;i<PRESET_COUNT;++i) {
    if (slot && i+1!=slot) continue;
    n=snprintf(out+length,capacity-length,"%u\t%u\t%u\t%" PRIu64 "\t%s\n",
               i+1,preset_seconds(i),presets[i].seconds ? 1u : 0u,started,presets[i].title);
    if (n<0 || (size_t)n>=capacity-length) return 0;
    length+=(size_t)n;
  }
  return length;
}
size_t clock_timer_request(const char *request, char *out, size_t capacity) {
  const char *const errors[] = {NULL,"invalid","full","state","io"};
  enum TimerError result = TIMER_OK;
  if (!strcmp(request,"presets")) return preset_reply(out,capacity,0,0);
  if (!strcmp(request,"pause-all")) result=change_group(TIMER_PAUSE);
  else if (!strcmp(request,"resume-all")) result=change_group(TIMER_RESUME);
  else if (!strcmp(request,"reset-paused")) result=change_group(TIMER_RESET);
  else if (!strcmp(request,"restart-finished")) result=change_group(TIMER_RESTART);
  else if (!strcmp(request,"clear-finished")) result=change_group(TIMER_REMOVE);
  else if (strcmp(request,"list")) {
    char args[144];
    if (strlen(request) >= sizeof args) return 0;
    strcpy(args,request);
    char *values = args;
    const char *verb = strsep(&values,"\t");
    uint64_t value;
    if (!number(strsep(&values,"\t"),&value)) return 0;
    if (!strcmp(verb,"save-preset") || !strcmp(verb,"reset-preset") || !strcmp(verb,"start-preset")) {
      bool start=!strcmp(verb,"start-preset");
      if (!value || value>PRESET_COUNT) result=TIMER_INVALID;
      else {
        unsigned index=(unsigned)value-1;
        if (!strcmp(verb,"save-preset")) {
          uint64_t seconds;
          if (!number(strsep(&values,"\t"),&seconds) || !seconds || seconds>MAX_SECONDS)
            result=TIMER_INVALID;
          else result=update_preset(index,(unsigned)seconds,values);
        } else if (values) return 0;
        else if (start) result=change(TIMER_START,preset_seconds(index),presets[index].title);
        else result=update_preset(index,0,"");
        if (!result) return preset_reply(out,capacity,index+1,start ? state.last_id : 0);
      }
    } else if (!strcmp(verb,"start")) result = change(TIMER_START,value,values);
    else if (!strcmp(verb,"rename")) result = change(TIMER_RENAME,value,values);
    else if (values) return 0;
    else if (!strcmp(verb,"pause")) result = change(TIMER_PAUSE,value,"");
    else if (!strcmp(verb,"resume")) result = change(TIMER_RESUME,value,"");
    else if (!strcmp(verb,"subtract-minute")) result = change(TIMER_SUBTRACT_MINUTE,value,"");
    else if (!strcmp(verb,"add-minute")) result = change(TIMER_ADD_MINUTE,value,"");
    else if (!strcmp(verb,"duplicate")) result = change(TIMER_DUPLICATE,value,"");
    else if (!strcmp(verb,"reset")) result = change(TIMER_RESET,value,"");
    else if (!strcmp(verb,"restart")) result = change(TIMER_RESTART,value,"");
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

/* 可調高度分配給讀數與操作區，矮視窗仍保留至少一列紀錄。 */
static int clock_spacing(int h) {
  int extra=(h-376)/2;
  return extra < -12 ? -12 : extra > 64 ? 64 : extra;
}
/* 卡片、操作列和清單共用同一組座標，縮小視窗時先讓出標題空間。 */
static bool show_presets=true;
struct TimerLayout {
  int dial_height, play_y, panel_y, presets_y, rows_y, step;
  bool heading;
};
static struct TimerLayout timer_layout(int h) {
  int height=h<330 ? 61 : 81+clock_spacing(h);
  if (height>100) height=100;
  int play=101+height+(h<330 ? 5 : 8);
  int panel=play+(h<330 ? 41 : 52);
  int step=43;
  int available=h-panel-12;
  bool heading=available>=step+64 || (!show_presets && !error);
  int y=panel+5+(heading ? 24 : 0);
  int rows_y=y+(show_presets || error ? 31 : 0);
  int space=h-rows_y-12;
  if (space>=step) {
    step=space/(space/step);
    if (step>ROW_HEIGHT) step=ROW_HEIGHT;
  }
  return (struct TimerLayout){height,play,panel,y,rows_y,step,heading};
}
struct TimerDial {
  struct ControlRect card,ring,step[2];
};
static struct TimerDial timer_dial(int unit,int w,int h) {
  int gap=w<420 ? 8 : 14;
  int span=w-24-2*gap;
  int x=12+unit*span/3+unit*gap;
  int width=(unit+1)*span/3-unit*span/3;
  int height=timer_layout(h).dial_height;
  int button=width<124 ? 22 : 30;
  int diameter=width-2*button-16;
  if (diameter>height-29) diameter=height-29;
  if (diameter>68) diameter=68;
  if (diameter<32) diameter=32;
  int spacing=(width-diameter-2*button-8)/2;
  if (spacing>12) spacing=12;
  if (spacing<1) spacing=1;
  int cx=x+width/2,cy=101+(height+20)/2;
  return (struct TimerDial){
    .card={x,101,width,height},
    .ring={cx-diameter/2,cy-diameter/2,diameter,diameter},
    .step={{cx-diameter/2-spacing-button,cy-15,button,30},
           {cx+(diameter+1)/2+spacing,cy-15,button,30}}
  };
}
static struct ControlRect control(int i, int w, int h) {
  if (i==START_BUTTON) {
    int size=h<330 ? 36 : 42;
    return (struct ControlRect){(w-size)/2,timer_layout(h).play_y,size,size};
  }
  return timer_dial(i/2,w,h).step[i%2];
}
static struct ControlRect timer_side(int w,int h,bool presets) {
  int width=w<400 ? 96 : 116;
  if (width>w/2-42) width=w/2-42;
  return (struct ControlRect){presets ? w/2+32 : w/2-32-width,timer_layout(h).play_y+(h<330 ? 3 : 6),width,30};
}
static struct ControlRect preset_box(int i,int w,int h) {
  int col=(w-44-64)/PRESET_COUNT;
  if (col>112) col=112;
  int y=timer_layout(h).presets_y;
  if (i>=PRESET_COUNT)
    return (struct ControlRect){24+PRESET_COUNT*col+(i-PRESET_COUNT)*32,y,28,27};
  return (struct ControlRect){24+i*col,y,col-4,27};
}
static bool presets_visible(void) { return show_presets && !error && !rename_id; }
static int current_preset(void) {
  if (preset_action) return -1;
  // 啟動成功會清空名稱欄，同一時長仍以使用者剛選的格號為準。
  if (picked_preset>=0 && preset_seconds(picked_preset)==duration) return picked_preset;
  for (int i=0;i<PRESET_COUNT;++i)
    if (!presets[i].seconds && preset_seconds(i)==duration) return i;
  return -1;
}
static struct ListView list(int w, int h) {
  struct TimerLayout layout=timer_layout(h);
  struct ListView result=list_view((struct ControlRect){18,layout.rows_y,w-44,h-layout.rows_y-12},layout.step);
  size_t last = scroll_last(state.count,(size_t)result.rows);
  if (top > last) top = last;
  return result;
}
static struct ScrollBar bar(int w, struct ListView rows) {
  return scroll_bar((struct ControlRect){w-22,rows.area.y,18,rows.area.h},state.count,(size_t)rows.rows,top);
}
// 窄視窗將名稱排到時間下方，繪圖與點按使用同一組欄位。
static bool compact_timer_row(struct ControlRect row) { return row.w<400; }
static struct ControlRect timer_column(struct ControlRect row,int column) {
  bool compact=compact_timer_row(row);
  int width=compact ? 30 : 34, gap=compact ? 2 : 5;
  return (struct ControlRect){row.x+row.w-4-width-column*(width+gap),row.y+(row.h-36)/2,width,36};
}
static struct ControlRect row_action(struct ControlRect row, bool remove) {
  return timer_column(row,remove ? 0 : 1);
}
static struct ControlRect minute_button(struct ControlRect row,enum TimerAction action) {
  return timer_column(row,action==TIMER_ADD_MINUTE ? 2 : 3);
}
static struct ControlRect duplicate_button(struct ControlRect row) {
  return timer_column(row,4);
}
static struct ControlRect reset_button(struct ControlRect row) {
  return timer_column(row,5);
}
static struct ControlRect timer_name_box(struct ControlRect row) {
  bool compact=compact_timer_row(row);
  int left=compact ? 9 : 98;
  return (struct ControlRect){row.x+left,row.y+(compact ? 20 : 3),
                              reset_button(row).x-row.x-left-6,compact ? row.h-25 : 26};
}
static void format_time(char time[16], unsigned seconds) {
  snprintf(time,16,"%02u:%02u:%02u",seconds/3600,seconds/60%60,seconds%60);
}
static void frame_for(struct ControlRect box, bool selected_control) {
  if (selected_control)
    rounded(box.x-2,box.y-2,box.w+4,box.h+4,CONTROL_RADIUS,ACCENT);
}

static const unsigned tabs[CLOCK_PAGE_COUNT]={T_clock_zone,T_countdown_timer,T_stopwatch,T_alarm,T_world_clock};
struct ClockTabs {
  struct ControlRect boxes[CLOCK_PAGE_COUNT];
  int widths[CLOCK_PAGE_COUNT], pixels;
};

static struct ClockTabs clock_tabs(int w) {
  struct ClockTabs layout={0};
  int span=w-28, left=14, required=0;
  // 優先保留等寬分頁，長譯名可借用其他分頁的留白。
  for (int px=15;px>=12;--px) {
    int total=0, widest=0;
    for (int i=0;i<CLOCK_PAGE_COUNT;++i) {
      int width=text_width_pixels(tr(tabs[i]),px);
      layout.widths[i]=width;
      total+=width+32;
      if (width>widest) widest=width;
    }
    if (total<=span) {
      layout.pixels=px;
      if ((widest+32)*CLOCK_PAGE_COUNT>span) required=total;
      break;
    }
  }
  for (int i=0;i<CLOCK_PAGE_COUNT;++i) {
    int space=span-required;
    int width=(i+1)*space/CLOCK_PAGE_COUNT-i*space/CLOCK_PAGE_COUNT;
    if (required) width+=layout.widths[i]+32;
    layout.boxes[i]=(struct ControlRect){left,TAB_Y,width,TAB_HEIGHT};
    left+=width;
  }
  return layout;
}
static struct ControlRect timer_title_box(int w) {
  return (struct ControlRect){w/2,46,w-w/2-16,30};
}
static void timer_focus(int next) {
  if (next<FIRST_PRESET || next==TIMER_LIST) preset_action=0;
  if (focus == TITLE_FIELD && next != TITLE_FIELD) {
    desktop_commit_input();
    desktop_discard_input();
  }
  if (next!=TITLE_FIELD) rename_id=0;
  focus=next;
}
static void begin_rename(void) {
  if (selected>=state.count) return;
  timer_focus(TITLE_FIELD);
  rename_id=state.timers[selected].id;
  strcpy(rename_title,state.timers[selected].title);
  error=TIMER_OK;
  input_caret_reset();
  desktop_invalidate();
}
static void save_rename(void) {
  if (desktop_commit_input()) return;
  error=valid_title(rename_title) ? change(TIMER_RENAME,rename_id,rename_title) : TIMER_TITLE_INVALID;
  if (!error) timer_focus(TIMER_LIST);
  desktop_invalidate();
}
static void switch_tab(enum ClockPage next) {
  if (page == next) return;
  preset_action=0;
  if (page == COUNTDOWN_PAGE && focus == TITLE_FIELD) timer_focus(START_BUTTON);
  if (page == ZONE_PAGE) clock_zone_reset();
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
  if (page == COUNTDOWN_PAGE && focus == TITLE_FIELD) return rename_id ? rename_title : draft_title;
  if (page == WORLD_PAGE) return clock_world_editor();
  return page == ALARM_PAGE ? clock_alarm_editor() : NULL;
}
void clock_timer_close(void) {
  preset_action=0;
  if (page == COUNTDOWN_PAGE && focus == TITLE_FIELD) desktop_discard_input();
  rename_id=0;
  if (focus == TITLE_FIELD) focus=START_BUTTON;
  draft_title[0]=0;
  if (error == TIMER_TITLE_INVALID) error=TIMER_OK;
  if (page == ALARM_PAGE) clock_alarm_leave();
  if (page == WORLD_PAGE) clock_world_leave();
  page = ZONE_PAGE;
  clock_zone_reset();
}
static struct ControlRect stopwatch_button(bool secondary, int w,int h) {
  if (!secondary) return (struct ControlRect){w/2-22,162+clock_spacing(h),44,44};
  return (struct ControlRect){w/2+(stopwatch.state == STOPWATCH_PAUSED ? 34 : -112),169+clock_spacing(h),78,30};
}
static struct ListView lap_list(int w, int h) {
  int y=LAP_Y+clock_spacing(h), available=h-y-12;
  int height=LAP_HEIGHT;
  if (available>=30 && available/30>available/LAP_HEIGHT) height=available/(available/30);
  struct ListView rows=list_view((struct ControlRect){12,y,w-36,available},height);
  size_t last = scroll_last(stopwatch.count,(size_t)rows.rows);
  if (lap_top > last) lap_top = last;
  return rows;
}
static struct ScrollBar lap_bar(int w, struct ListView rows) {
  return scroll_bar((struct ControlRect){w-22,rows.area.y,18,rows.area.h},
                    stopwatch.count,(size_t)rows.rows,lap_top);
}
static void format_stopwatch(char text[32], uint64_t ms, bool precision) {
  snprintf(text,32,"%02" PRIu64 ":%02u:%02u.%0*u",ms/3600000,
           (unsigned)(ms/60000%60),(unsigned)(ms/1000%60),
           precision ? 3 : 2,(unsigned)(precision ? ms%1000 : ms/10%100));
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
static uint64_t lap_split(size_t lap) {
  return stopwatch.laps[lap]-(lap ? stopwatch.laps[lap-1] : 0);
}

bool clock_timer_undo_lap(bool down) {
  if (page != STOPWATCH_PAGE) return false;
  if (down) stopwatch_change(STOPWATCH_UNDO,linux_retention_ms());
  return true;
}

bool clock_timer_copy_laps(bool down) {
  if (page!=STOPWATCH_PAGE || !stopwatch.count) return false;
  if (!down) return true;
  char table[STOPWATCH_REPLY]="lap\tsplit_ms\ttotal_ms";
  size_t used=strlen(table);
  for (size_t i=0;i<stopwatch.count;++i) {
    int n=snprintf(table+used,sizeof table-used,"\n%zu\t%" PRIu64 "\t%" PRIu64,
                   i+1,lap_split(i),stopwatch.laps[i]);
    if (n<0 || (size_t)n>=sizeof table-used) return true;
    used+=(size_t)n;
  }
  lap_copied_until=clipboard_copy(table) ? linux_retention_ms()+1800 : 0;
  desktop_invalidate();
  return true;
}

static struct ControlRect lap_copy_box(int w) {
  int width=text_width(tr(T_stopwatch_copied))+48;
  if (width<108) width=108;
  if (width>w-352) width=36;
  return (struct ControlRect){w-14-width,54,width,36};
}

static struct ControlRect lap_undo_box(int w) {
  return (struct ControlRect){lap_copy_box(w).x-42,54,36,36};
}

static void stopwatch_history(int w,int h) {
  struct ListView rows=lap_list(w,h);
  int y=rows.area.y-43;
  int first=rows.area.w/3;
  if (first>144) first=144;
  bool compare=rows.area.w-first>=420;
  int col=(rows.area.w-first)/(compare?3:2), split_x=rows.area.x+first;
  int total_x=split_x+(compare?2:1)*col;
  char text[64];
  snprintf(text,sizeof text,"%s  %zu / %d",tr(T_clock_laps),stopwatch.count,MAX_LAPS);
  int title_width=text_width_pixels(text,16)+2;
  row_label_pixels(16,y,title_width,23,text,INK,16,false);
  if (stopwatch.count) {
    char average[32];
    format_stopwatch(average,stopwatch.laps[stopwatch.count-1]/stopwatch.count,true);
    snprintf(text,sizeof text,"%s  %s",tr(T_stopwatch_mean),average);
    int width=text_width_pixels(text,13)+2;
    if (title_width+width+40<=w)
      row_label_pixels(w-16-width,y,width,23,text,DIM,13,false);
  }
  control_fit_caption((struct ControlRect){21,y+22,first-10,20},tr(T_stopwatch_lap_number),DIM,14,false);
  control_fit_caption((struct ControlRect){split_x,y+22,col,20},tr(T_stopwatch_split),DIM,14,true);
  if (compare) {
    static const char *const titles[]={"vs previous","與前圈差距","前周との差","이전 랩 대비"};
    unsigned locale=desktop_locale();
    control_fit_caption((struct ControlRect){split_x+col,y+22,col,20},titles[locale<4?locale:0],DIM,14,true);
  }
  control_fit_caption((struct ControlRect){total_x,y+22,col,20},tr(T_stopwatch_total),DIM,14,true);
  if (!stopwatch.count) {
    int height=h-rows.area.y-14;
    if (height>128) height=128;
    clock_card(12,rows.area.y,w-24,height);
    control_fit_caption((struct ControlRect){26,rows.area.y,w-100,height},tr(T_stopwatch_empty),DIM,15,false);
    if (height>=38) linux_icon(IC_STOPWATCH,w-65,rows.area.y+(height-30)/2,30,LINE,0);
    return;
  }
  uint64_t fastest=lap_split(0), slowest=fastest;
  for (size_t i=1;i<stopwatch.count;++i) {
    uint64_t split=lap_split(i);
    if (split<fastest) fastest=split;
    if (split>slowest) slowest=split;
  }
  char longest[32];
  format_stopwatch(longest,stopwatch.laps[stopwatch.count-1],true);
  int pixels=15;
  while (pixels>10 && text_width_pixels(longest,pixels)>col-10) --pixels;
  for (int i=0;i<rows.rows && lap_top+(size_t)i<stopwatch.count;++i) {
    size_t lap=stopwatch.count-1-lap_top-(size_t)i;
    uint64_t split=lap_split(lap);
    struct ControlRect row=list_view_row(rows,i);
    list_view_row_draw(row,false,lap%2==0);
    snprintf(text,sizeof text,"%02zu",lap+1);
    row_label_pixels(21,row.y,24,row.h,text,INK,14,false);
    if (fastest!=slowest && (split==fastest || split==slowest)) {
      const char *label=tr(split==fastest ? T_stopwatch_fastest : T_stopwatch_slowest);
      int width=text_width_pixels(label,12)+12;
      if (width>split_x-48) width=split_x-48;
      unsigned ink=split==fastest ? ACCENT : DIM;
      rounded(44,row.y+(row.h-20)/2,width,20,10,clock_tone(PAPER,ink,32));
      row_label_pixels(44,row.y,width,row.h,label,ink,12,true);
    }
    format_stopwatch(text,split,true);
    row_label_pixels(split_x,row.y,col,row.h,text,INK,pixels,true);
    if (compare) {
      if (!lap) strcpy(text,"—");
      else {
        uint64_t prior=lap_split(lap-1);
        text[0]=split<prior ? '-' : split>prior ? '+' : ' ';
        format_stopwatch(text+1,split<prior ? prior-split : split-prior,true);
      }
      control_fit_caption((struct ControlRect){split_x+col,row.y,col,row.h},text,DIM,pixels,true);
    }
    format_stopwatch(text,stopwatch.laps[lap],true);
    row_label_pixels(total_x,row.y,col,row.h,text,DIM,pixels,true);
  }
  scroll_bar_draw(lap_bar(w,rows),&lap_scroll);
}

static void stopwatch_draw(int w, int h) {
  int extra=clock_spacing(h);
  clock_card(12,100,w-24,116+extra);
  char text[32];
  uint64_t now=linux_retention_ms(), elapsed=stopwatch_elapsed(now);
  int readout=56+extra;
  if (stopwatch.count) {
    struct ControlRect box=lap_copy_box(w);
    bool copied=now<lap_copied_until;
    enum Icon icon=copied ? IC_CHECK : IC_COPY;
    if (box.w==36) control_icon_face(box,icon,copied);
    else control_action(box.x,box.y,box.w,icon,tr(copied ? T_stopwatch_copied : T_clipboard_copy),false);
    control_hint(box,T_stopwatch_copy);
    control_icon_action(lap_undo_box(w),IC_RESTORE,T_stopwatch_undo,false);
    if (extra>=20 && stopwatch.count<MAX_LAPS) {
      char current[96];
      format_stopwatch(text,elapsed-stopwatch.laps[stopwatch.count-1],false);
      snprintf(current,sizeof current,"%s  %s",tr(T_stopwatch_current),text);
      readout-=20;
      control_fit_caption((struct ControlRect){22,102+readout,w-44,20},current,DIM,14,true);
    }
  }
  format_stopwatch(text,elapsed,false);
  char *fraction=strchr(text,'.');
  char tail[4];
  memcpy(tail,fraction,sizeof tail);
  *fraction=0;
  int px=extra<0 ? 42 : 56;
  while (px>16 && text_width_pixels(text,px)+text_width_pixels(tail,px)>w-48) --px;
  int whole=text_width_pixels(text,px), part=text_width_pixels(tail,px);
  int left=(w-whole-part)/2;
  row_label_pixels(left,102,whole+1,readout,text,INK,px,false);
  row_label_pixels(left+whole,102,part+1,readout,tail,ACCENT,px,false);
  bool running=stopwatch.state==STOPWATCH_RUNNING, paused=stopwatch.state==STOPWATCH_PAUSED;
  struct ControlRect lap={w/2-112,169+extra,78,30}, reset={w/2+34,169+extra,78,30};
  clock_caption(lap,tr(T_stopwatch_lap_number),running && lap_button_enabled(),lap_focus && running);
  clock_caption(reset,tr(T_stopwatch_reset),paused,lap_focus && paused);
  if (running && lap_button_enabled()) control_hint(lap,T_stopwatch_lap);
  if (paused) control_hint(reset,T_stopwatch_reset);
  clock_round_action(stopwatch_button(false,w,h),running ? IC_PAUSE : IC_PLAY,
                     running ? T_stopwatch_pause : paused ? T_stopwatch_resume : T_stopwatch_start,!lap_focus);
  stopwatch_history(w,h);
}

static const struct { enum TimerAction action; enum Icon icon; unsigned hint; } group_buttons[]={
  {TIMER_PAUSE,IC_PAUSE,T_timer_pause_all},
  {TIMER_RESUME,IC_PLAY,T_timer_resume_all},
  {TIMER_RESET,IC_STOP,T_timer_reset_paused},
  {TIMER_RESTART,IC_RELOAD,T_timer_restart_finished},
  {TIMER_REMOVE,IC_DELETE,T_timer_clear_finished}
};
enum { GROUP_BUTTON_COUNT=sizeof group_buttons/sizeof group_buttons[0] };
static struct ControlRect group_box(int i,int w,int h) {
  struct TimerLayout layout=timer_layout(h);
  return (struct ControlRect){w-18-(GROUP_BUTTON_COUNT-i)*34,layout.heading ? layout.panel_y+3 : 77,30,22};
}
static bool group_enabled(int i,uint64_t now) {
  for (size_t n=0;n<state.count;++n) {
    const struct Timer *t=&state.timers[n];
    switch (group_buttons[i].action) {
    case TIMER_PAUSE: if (!t->paused && t->ends>now) return true; break;
    case TIMER_RESUME: if (t->paused) return true; break;
    case TIMER_RESET: if (t->paused && t->paused!=t->duration*1000) return true; break;
    case TIMER_RESTART:
    case TIMER_REMOVE: if (!remaining(t,now)) return true; break;
    default: return false;
    }
  }
  return false;
}
void clock_timer_draw(int w, int h) {
  time_t now = time(NULL);
  struct tm local;
  static const enum Icon icons[] = {IC_TIME,IC_COUNTDOWN,IC_STOPWATCH,IC_ALARM_CLOCK,IC_GLOBE};
  rect(0,0,w,h,clock_tone(NAV,LINE,28));
  rounded(11,TAB_Y-3,w-22,TAB_HEIGHT+6,18,clock_tone(NAV,LINE,114));
  struct ClockTabs layout=clock_tabs(w);
  for (int i=0;i<CLOCK_PAGE_COUNT;++i) {
    struct ControlRect box=layout.boxes[i];
    bool active=(enum ClockPage)i==page;
    if (active) rounded(box.x,box.y,box.w,box.h,box.h/2,ACCENT);
    const char *title=tr(tabs[i]);
    bool fits=layout.pixels!=0;
    int width=layout.widths[i];
    int x=box.x+(box.w-(fits ? width+23 : 18))/2;
    linux_icon(icons[i],x,box.y+6,18,active ? ON_ACCENT : DIM,0);
    if (fits) row_label_pixels(x+23,box.y,width+1,box.h,title,active ? ON_ACCENT : INK,layout.pixels,false);
    control_hint(box,tabs[i]);
  }
  int header_end=page==ALARM_PAGE ? clock_alarm_header_end(w) : page==WORLD_PAGE ? w/2 : w-16;
  if (page==COUNTDOWN_PAGE) {
    struct ControlRect box=timer_title_box(w);
    header_end=box.x-10;
    bool editing=focus==TITLE_FIELD && window_focus()==WIN_TIME;
    control_field(box.x,box.y,box.w,box.h,editing);
    control_hint(box,T_timer_title_hint);
    input_draw_line(box.x+8,box.y+7,box.x+box.w-8,rename_id ? rename_title : draft_title,tr(rename_id ? T_files_rename : T_timer_title_hint),editing);
  }
  if (page!=ZONE_PAGE && header_end>16 && localtime_r(&now,&local)) {
    char text[96];
    int end=header_end;
    if (page==STOPWATCH_PAGE && stopwatch.count) end=lap_undo_box(w).x-8;
    row_label_pixels(15,48,end-15,28,tr(tabs[page]),INK,22,false);
    if (page==COUNTDOWN_PAGE) end=state.count && !timer_layout(h).heading ? group_box(0,w,h).x-6 : w-16;
    char stamp[48];
    strftime(stamp,sizeof stamp,"%Y-%m-%d  %H:%M:%S",&local);
    long offset=local.tm_gmtoff/60;
    snprintf(text,sizeof text,"%s   %s  UTC%c%02ld:%02ld",stamp,local.tm_zone,
             offset<0 ? '-' : '+',labs(offset)/60,labs(offset)%60);
    if (text_width_pixels(text,13)>end-16)
      snprintf(text,sizeof text,"%s  UTC%c%02ld:%02ld",stamp,offset<0 ? '-' : '+',labs(offset)/60,labs(offset)%60);
    if (text_width_pixels(text,13)>end-16) snprintf(text,sizeof text,"%s",stamp);
    int pixels=13;
    while (pixels>10 && text_width_pixels(text,pixels)>end-16) --pixels;
    if (page==COUNTDOWN_PAGE && preset_action)
      control_fit_caption((struct ControlRect){16,78,end-16,18},
          tr(preset_action==SAVE_PRESET ? T_timer_choose_save : T_timer_choose_restore),ACCENT,13,false);
    else control_ellipsis((struct ControlRect){16,78,end-16,18},text,DIM,pixels);
  }
  if (page == ZONE_PAGE) { clock_zone_draw(w,h); return; }
  if (page == STOPWATCH_PAGE) { stopwatch_draw(w,h); return; }
  if (page == ALARM_PAGE) { clock_alarm_draw(w,h); return; }
  if (page == WORLD_PAGE) { clock_world_draw(w,h); return; }
  struct TimerLayout layout_timer=timer_layout(h);
  static const unsigned captions[] = {T_timer_hours,T_timer_minutes,T_timer_seconds};
  static const unsigned step_hints[][2] = {
    {T_timer_subtract_hour,T_timer_add_hour},
    {T_timer_subtract_minute,T_timer_add_minute},
    {T_timer_subtract_second,T_timer_add_second},
  };
  unsigned values[] = {duration/3600,duration/60%60,duration%60};
  for (int i=0;i<3;++i) {
    struct TimerDial dial=timer_dial(i,w,h);
    struct ControlRect card=dial.card;
    clock_card(card.x,card.y,card.w,card.h);
    row_label_pixels(card.x,card.y+2,card.w,20,tr(captions[i]),INK,15,true);
    char digits[4];
    snprintf(digits,sizeof digits,"%02u",values[i]);
    int diameter=dial.ring.w,r=diameter/2;
    int cx=dial.ring.x+r,cy=dial.ring.y+r;
    rounded(cx-r,cy-r,diameter,diameter,r,LINE);
    rounded(cx-r+3,cy-r+3,diameter-6,diameter-6,r-3,clock_tone(PAPER,NAV,78));
    int limit=i ? 60 : 24;
    for (unsigned step=0;step<values[i]*96/(unsigned)limit;++step) {
      float angle=step*0.06544985f;
      int dx=(int)lroundf(sinf(angle)*(r-2)),dy=(int)lroundf(cosf(angle)*(r-2));
      rounded(cx+dx-1,cy-dy-1,3,3,1,ACCENT);
    }
    row_label_pixels(cx-r,cy-r,diameter,diameter,digits,INK,diameter/2,true);
    for (int choice = 0; choice < 2; ++choice) {
      int index = i*2+choice;
      struct ControlRect box=dial.step[choice];
      frame_for(box,focus == index);
      control_icon_action(box,choice ? IC_ADD : IC_MINIMIZE,step_hints[i][choice],false);
    }
  }
  struct ControlRect start = control(START_BUTTON,w,h);
  clock_round_action(start,rename_id ? IC_CHECK : IC_PLAY,rename_id ? T_monitor_save : T_timer_start,focus==START_BUTTON);
  clock_caption(timer_side(w,h,false),tr(T_stopwatch_reset),true,focus==RESET_DURATION);
  clock_caption(timer_side(w,h,true),tr(T_clock_presets),true,focus==PRESET_TOGGLE);
  clock_card(12,layout_timer.panel_y,w-24,h-layout_timer.panel_y-6);
  if (layout_timer.heading)
    row_label_pixels(24,layout_timer.panel_y+3,state.count ? group_box(0,w,h).x-30 : w-48,23,tr(T_clock_timers),INK,17,false);
  if (state.count) for (int i=0;i<GROUP_BUTTON_COUNT;++i) {
    struct ControlRect box=group_box(i,w,h);
    control_draw_icon(box,group_buttons[i].icon,false,group_enabled(i,linux_retention_ms()));
    control_hint(box,group_buttons[i].hint);
  }
  int active_slot=current_preset();
  if (presets_visible()) for (int i=0;i<TIMER_LIST-FIRST_PRESET;++i) {
    struct ControlRect box=preset_box(i,w,h);
    if (i>=PRESET_COUNT) {
      bool pin=FIRST_PRESET+i==SAVE_PRESET;
      frame_for(box,focus==FIRST_PRESET+i);
      control_icon_action(box,pin ? IC_PIN : IC_RELOAD,pin ? T_timer_save_preset : T_timer_restore_preset,
                          preset_action==FIRST_PRESET+i);
      continue;
    }
    unsigned seconds=preset_seconds(i);
    char title[48];
    if (seconds%60 || seconds>=3600) {
      format_time(title,seconds);
      if (seconds<3600) memmove(title,title+3,6);
    } else {
      snprintf(title,sizeof title,"%u %s",seconds/60,tr(T_timer_minutes));
      if (text_width_pixels(title,12)>box.w-8) snprintf(title,sizeof title,"%u min",seconds/60);
    }
    bool active=i==active_slot;
    if (focus==FIRST_PRESET+i) rounded(box.x-2,box.y-2,box.w+4,box.h+4,15,ACCENT);
    rounded(box.x,box.y,box.w,box.h,13,active ? ACCENT : LINE);
    rounded(box.x+1,box.y+1,box.w-2,box.h-2,12,active ? TINT : PAPER);
    if (presets[i].seconds) {
      if (box.w<70) rounded(box.x+box.w/2-4,box.y+22,8,2,1,ACCENT);
      else {
        rounded(box.x+6,box.y+11,5,5,2,ACCENT);
        box.x+=13;
        box.w-=17;
      }
    }
    if (*presets[i].title) {
      int time_width=text_width_pixels(title,11)+4;
      if (box.w-time_width>=36) {
        row_label_pixels(box.x+box.w-time_width,box.y,time_width,box.h,title,DIM,11,true);
        box.w-=time_width;
      }
      control_ellipsis(box,presets[i].title,active ? ACCENT : INK,12);
    } else {
      int px=12;
      while (px>8 && text_width_pixels(title,px)>box.w-2) --px;
      row_label_pixels(box.x,box.y,box.w,box.h,title,active ? ACCENT : INK,px,true);
    }
  }
  struct ListView rows = list(w,h);
  uint64_t sample = linux_retention_ms();
  if (!state.count) {
    linux_icon(IC_COUNTDOWN,24,layout_timer.rows_y+4,18,DIM,0);
    control_ellipsis((struct ControlRect){49,layout_timer.rows_y,w-70,26},tr(T_timer_empty),DIM,14);
  }
  for (int i = 0; i < rows.rows && top+(size_t)i < state.count; ++i) {
    size_t index = top+(size_t)i;
    const struct Timer *timer = &state.timers[index];
    uint64_t left = remaining(timer,sample);
    struct ControlRect row = list_view_row(rows,i);
    list_view_row_draw(row,(focus == TIMER_LIST && selected == index) || rename_id==timer->id,true);
    char digits[16];
    format_time(digits,(unsigned)((left+999)/1000));
    bool compact=compact_timer_row(row);
    row_label_pixels(row.x+9,row.y+(compact ? 0 : 3),85,compact ? 20 : 26,
                     digits,left ? INK : ACCENT,17,false);
    const char *detail = *timer->title ? timer->title :
        tr(timer->paused ? T_plan_paused : left ? T_timer_running : T_timer_finished);
    struct ControlRect first=reset_button(row), copy=duplicate_button(row);
    linux_icon(IC_STOP,first.x+(first.w-20)/2,first.y+8,20,ACCENT,0);
    control_hint(first,T_timer_reset);
    linux_icon(IC_COPY,copy.x+(copy.w-20)/2,copy.y+8,20,ACCENT,0);
    control_hint(copy,T_timer_duplicate);
    control_ellipsis(timer_name_box(row),detail,INK,14);
    control_hint(timer_name_box(row),T_files_rename);
    int track = first.x-row.x-16;
    for (int add=0; add<=1; ++add) {
      enum TimerAction action=add ? TIMER_ADD_MINUTE : TIMER_SUBTRACT_MINUTE;
      if (!can_adjust_minute(timer,sample,action)) continue;
      struct ControlRect button=minute_button(row,action);
      clock_caption(button,add ? "+1" : "−1",true,false);
      control_hint(button,add ? T_timer_extend : T_timer_shorten);
    }
    int track_y=row.y+(compact ? row.h-5 : 34);
    rounded(row.x+9,track_y,track,4,2,LINE);
    int elapsed = (int)((uint64_t)track*(timer->duration*1000-left)/(timer->duration*1000));
    if (elapsed >= 4) rounded(row.x+9,track_y,elapsed,4,2,ACCENT);
    struct ControlRect remove = row_action(row,true);
    linux_icon(IC_CLOSE,remove.x+(remove.w-20)/2,remove.y+8,20,DIM,0);
    control_hint(remove,T_hint_remove_item);
    struct ControlRect toggle = row_action(row,false);
    linux_icon(!left ? IC_RELOAD : timer->paused ? IC_PLAY : IC_PAUSE,toggle.x+(toggle.w-20)/2,toggle.y+8,20,ACCENT,0);
    control_hint(toggle,!left ? T_timer_restart : timer->paused ? T_stopwatch_resume : T_plan_pause);
  }
  scroll_bar_draw(bar(w,rows),&scroll);
  static const unsigned errors[] = {0,T_timer_invalid,T_timer_full,T_timer_state,T_timer_io,T_timer_title_invalid};
  if (error) {
    const char *message=tr(errors[error]);
    int pixels=14;
    while (pixels>10 && text_width_pixels(message,pixels)>w-48) --pixels;
    control_ellipsis((struct ControlRect){24,layout_timer.presets_y,w-48,27},message,DANGER_INK,pixels);
  }
}
static void use_control(int index,int h) {
  if (index == START_BUTTON) {
    error=valid_title(draft_title) ? change(TIMER_START,duration,draft_title) : TIMER_TITLE_INVALID;
    if (!error) {
      draft_title[0]=0;
      selected=state.count-1;
      top=scroll_last(state.count,(size_t)list(0,h).rows);
    }
  } else if (index==PRESET_TOGGLE) {
    show_presets=error || !show_presets;
    error=TIMER_OK;
  } else if (index==SAVE_PRESET || index==RESTORE_PRESET) {
    preset_action=preset_action==index ? 0 : index;
    if (preset_action==SAVE_PRESET && (!duration || !valid_title(draft_title))) {
      preset_action=0;
      error=duration ? TIMER_TITLE_INVALID : TIMER_INVALID;
      focus=START_BUTTON;
    } else if (preset_action) focus=FIRST_PRESET;
  } else if (index==RESET_DURATION || (index>=FIRST_PRESET && index<SAVE_PRESET)) {
    error=TIMER_OK;
    if (index==RESET_DURATION) {
      duration=0;
      picked_preset=-1;
    } else {
      unsigned slot=(unsigned)(index-FIRST_PRESET);
      if (preset_action==SAVE_PRESET) error=update_preset(slot,duration,draft_title);
      else if (preset_action==RESTORE_PRESET) error=update_preset(slot,0,"");
      else {
        if (presets[slot].seconds) strcpy(draft_title,presets[slot].title);
        else if (picked_preset>=0 && presets[picked_preset].seconds &&
                 !strcmp(draft_title,presets[picked_preset].title)) draft_title[0]=0;
        duration=preset_seconds(slot);
      }
      if (!error) picked_preset=preset_action==RESTORE_PRESET ? -1 : (int)slot;
    }
    preset_action=0;
    focus=START_BUTTON;
  } else {
    static const int steps[] = {3600,60,1};
    int next = (int)duration + (index%2 ? steps[index/2] : -steps[index/2]);
    duration = next < 0 ? 0u : next > MAX_SECONDS ? MAX_SECONDS : (unsigned)next;
    error = TIMER_OK;
  }
  desktop_invalidate();
}
static void duplicate_selected_timer(int h) {
  if (selected>=state.count) return;
  error=change(TIMER_DUPLICATE,state.timers[selected].id,"");
  if (!error) {
    selected=state.count-1;
    top=scroll_last(state.count,(size_t)list(0,h).rows);
  }
  desktop_invalidate();
}
static void adjust_selected_timer(enum TimerAction action) {
  if (selected>=state.count) return;
  error=change(action,state.timers[selected].id,"");
  desktop_invalidate();
}
static void use_timer(size_t index, bool remove) {
  if (index >= state.count) return;
  const struct Timer *t = &state.timers[index];
  enum TimerAction action=remove ? TIMER_REMOVE : t->paused ? TIMER_RESUME :
                          remaining(t,linux_retention_ms()) ? TIMER_PAUSE : TIMER_RESTART;
  error=change(action,t->id,"");
  if (!state.count) focus = START_BUTTON;
  desktop_invalidate();
}
void clock_timer_tap(int x, int y, int w, int h) {
  struct ClockTabs layout=clock_tabs(w);
  for (int i = 0; i < CLOCK_PAGE_COUNT; ++i) {
    if (control_contains(layout.boxes[i],x,y)) { switch_tab((enum ClockPage)i); return; }
  }
  if (page == ZONE_PAGE) { clock_zone_tap(x,y,w,h); return; }
  if (page == ALARM_PAGE) { clock_alarm_tap(x,y,w,h); return; }
  if (page == WORLD_PAGE) { clock_world_tap(x,y,w,h); return; }
  if (page == STOPWATCH_PAGE) {
    if (stopwatch.count && control_contains(lap_undo_box(w),x,y)) {
      clock_timer_undo_lap(true);
    } else if (stopwatch.count && control_contains(lap_copy_box(w),x,y)) {
      clock_timer_copy_laps(true);
    } else if (control_contains(stopwatch_button(false,w,h),x,y)) {
      lap_focus = false;
      stopwatch_use(false);
    } else if (lap_button_enabled() && control_contains(stopwatch_button(true,w,h),x,y)) {
      lap_focus = true;
      stopwatch_use(true);
    } else if (scroll_bar_press(lap_bar(w,lap_list(w,h)),&lap_scroll,x,y,hal.millis(),&lap_top)) {
      desktop_invalidate();
    }
    return;
  }
  if (state.count) for (int i=0;i<GROUP_BUTTON_COUNT;++i) {
    if (!control_contains(group_box(i,w,h),x,y)) continue;
    if (group_enabled(i,linux_retention_ms())) {
      timer_focus(TIMER_LIST);
      error=change_group(group_buttons[i].action);
      desktop_invalidate();
    }
    return;
  }
  for (int i=0;i<TIMER_LIST;++i) {
    struct ControlRect box;
    if (i==TITLE_FIELD) box=timer_title_box(w);
    else if (i<=START_BUTTON) box=control(i,w,h);
    else if (i<FIRST_PRESET) box=timer_side(w,h,i==PRESET_TOGGLE);
    else if (presets_visible()) box=preset_box(i-FIRST_PRESET,w,h);
    else break;
    if (control_contains(box,x,y)) {
      if (i==START_BUTTON && rename_id) { save_rename(); return; }
      timer_focus(i);
      if (i==TITLE_FIELD) {
        if (error==TIMER_TITLE_INVALID) error=TIMER_OK;
        desktop_invalidate();
      } else use_control(i,h);
      return;
    }
  }
  struct ListView rows = list(w,h);
  if (scroll_bar_press(bar(w,rows),&scroll,x,y,hal.millis(),&top)) {
    desktop_invalidate();
    return;
  }
  int i = list_view_hit(rows,x,y);
  if (i < 0 || top+(size_t)i >= state.count) return;
  selected = top+(size_t)i;
  timer_focus(TIMER_LIST);
  struct ControlRect row = list_view_row(rows,i);
  if (control_contains(row_action(row,true),x,y)) use_timer(selected,true);
  else if (control_contains(row_action(row,false),x,y)) use_timer(selected,false);
  else if (control_contains(reset_button(row),x,y)) adjust_selected_timer(TIMER_RESET);
  else if (control_contains(duplicate_button(row),x,y)) duplicate_selected_timer(h);
  else if (control_contains(timer_name_box(row),x,y)) begin_rename();
  else {
    enum TimerAction action = control_contains(minute_button(row,TIMER_ADD_MINUTE),x,y)
        ? TIMER_ADD_MINUTE : TIMER_SUBTRACT_MINUTE;
    if (control_contains(minute_button(row,action),x,y) &&
        can_adjust_minute(&state.timers[selected],linux_retention_ms(),action))
      adjust_selected_timer(action);
  }
  desktop_invalidate();
}
static bool stopwatch_key(unsigned key, bool down, int h) {
  switch (key) {
  case KEY_HOME: case KEY_END:
    if (down) clock_timer_scroll(key==KEY_HOME ? -MAX_LAPS : MAX_LAPS,h);
    return true;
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
static bool timer_selected_visible(int h) {
  struct ListView rows=list(0,h);
  return selected>=top && selected-top<(size_t)rows.rows;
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
  if (page == ZONE_PAGE && clock_zone_key(key,down,reverse,h)) return true;
  if (page == ALARM_PAGE && clock_alarm_key(key,down,reverse,h)) return true;
  if (page == WORLD_PAGE && clock_world_key(key,down,reverse,h)) return true;
  if (page==COUNTDOWN_PAGE && focus==TITLE_FIELD && key!=KEY_TAB) {
    if (key!=KEY_ENTER && key!=KEY_KP_ENTER && key!=KEY_ESCAPE) return false;
    if (down) {
      if (key==KEY_ESCAPE) {
        desktop_discard_input();
        focus=rename_id ? TIMER_LIST : START_BUTTON;
        rename_id=0;
        error=TIMER_OK;
      } else if (rename_id) {
        save_rename();
      } else if (!desktop_commit_input()) {
        timer_focus(START_BUTTON);
        use_control(START_BUTTON,h);
      }
      desktop_invalidate();
    }
    return true;
  }
  if (key == KEY_ESCAPE) {
    if (down && preset_action) {
      preset_action=0;
      desktop_invalidate();
    } else if (down) window_close(WIN_TIME);
    return true;
  }
  if (page >= ALARM_PAGE || page == ZONE_PAGE) return false;
  if (page == STOPWATCH_PAGE) return stopwatch_key(key,down,h);
  switch (key) {
  case KEY_F2:
    if (focus!=TIMER_LIST) return false;
    if (down && timer_selected_visible(h)) begin_rename();
    return true;
  case KEY_TAB: case KEY_LEFT: case KEY_RIGHT:
    if (down) {
      int count=state.count ? TIMER_FOCUS_COUNT : TIMER_LIST;
      int step=key==KEY_LEFT || (key==KEY_TAB && reverse) ? -1 : 1;
      bool presets_enabled=presets_visible();
      int next=focus;
      do { next=(next+count+step)%count; }
      while (!presets_enabled && next>=FIRST_PRESET && next<TIMER_LIST);
      timer_focus(next);
    }
    break;
  case KEY_UP: case KEY_DOWN: case KEY_HOME: case KEY_END: case KEY_PAGEUP: case KEY_PAGEDOWN:
    if (down && state.count) {
      int step=key==KEY_PAGEUP || key==KEY_PAGEDOWN ? list(0,h).rows : 1;
      if (key==KEY_HOME) selected=0;
      else if (key==KEY_END) selected=state.count-1;
      else if (focus==TIMER_LIST)
        selected=scroll_step(selected,state.count-1,key==KEY_UP || key==KEY_PAGEUP ? -step : step);
      timer_focus(TIMER_LIST);
    }
    break;
  case KEY_ENTER: case KEY_KP_ENTER: case KEY_SPACE:
    if (down) {
      if (focus == TIMER_LIST) { if (timer_selected_visible(h)) use_timer(selected,false); }
      else use_control(focus,h);
    }
    break;
  case KEY_R:
    if (focus!=TIMER_LIST) return false;
    if (down && timer_selected_visible(h)) adjust_selected_timer(TIMER_RESET);
    break;
  case KEY_D:
    if (focus!=TIMER_LIST) return false;
    if (down && timer_selected_visible(h)) duplicate_selected_timer(h);
    break;
  case KEY_EQUAL: case KEY_KP_PLUS: case KEY_MINUS: case KEY_KP_MINUS:
    if (focus!=TIMER_LIST) return false;
    if (down && timer_selected_visible(h))
      adjust_selected_timer(key==KEY_EQUAL || key==KEY_KP_PLUS ? TIMER_ADD_MINUTE : TIMER_SUBTRACT_MINUTE);
    break;
  case KEY_DELETE:
    if (down && focus == TIMER_LIST && timer_selected_visible(h)) use_timer(selected,true);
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
  if (page == ZONE_PAGE) { clock_zone_scroll(lines,h); return; }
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
  if (page == ZONE_PAGE) { return; }
  if (page == ALARM_PAGE) { clock_alarm_hover(x,y,w,h); return; }
  if (page == WORLD_PAGE) { clock_world_hover(x,y,w,h); return; }
  struct ScrollBar track = page == STOPWATCH_PAGE ? lap_bar(w,lap_list(w,h)) : bar(w,list(w,h));
  if (scroll_bar_hover(track,page == STOPWATCH_PAGE ? &lap_scroll : &scroll,x,y,hal.millis())) desktop_invalidate();
}
bool clock_timer_motion(int y, bool down, int w, int h) {
  if (page == ZONE_PAGE) { return false; }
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
