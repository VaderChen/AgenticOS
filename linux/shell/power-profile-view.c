#define _GNU_SOURCE
#include "power-profile-view.h"
#include "../ui/collection.h"
#include "../ui/control-text.h"
#include "../input/keyboard.h"
#include "../monitor/monitor-view.h"
#include "power.h"
#include "strings.h"
#include "../ui/surface.h"
#include "windows.h"
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

enum { MODES = 32, PROFILE_BYTES = 32, LIST_Y = 140, ROW_H = 38, QUERY_TIMEOUT = 4000 };
enum Source { UNSUPPORTED, PLATFORM, CPU };
static const char *const sources[] = {"unsupported","platform","cpu"};
static struct Snapshot {
  enum Source source;
  unsigned count, policies;
  char active[PROFILE_BYTES], mode[MODES][PROFILE_BYTES];
} status;
static struct {
  pid_t child;
  int fd;
  bool applying, bad_reply;
  uint64_t deadline;
  size_t used;
  char reply[(MODES+1)*PROFILE_BYTES+40];
} query = {.fd=-1};
static struct {
  char mode[PROFILE_BYTES];
  enum Source source;
} requested;
static struct ScrollBarInput scrollbar;
static size_t top;
static unsigned notice;
static int selected = -1;
static bool loaded;

static bool token(const char *value) {
  size_t n = strspn(value,"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_");
  return n > 0 && n < PROFILE_BYTES && !value[n] && value[0] != '-' && value[0] != '_';
}

static bool parse(void) {
  struct Snapshot next = {0};
  char *line = strchr(query.reply,'\n');
  if (!line || memchr(query.reply,0,query.used)) return false;
  *line++ = 0;
  char source[12];
  int end = 0;
  if (sscanf(query.reply,"v1\t%11s\t%31s\t%u%n",source,next.active,&next.policies,&end) != 3 ||
      query.reply[end] || (strcmp(next.active,"-") && !token(next.active))) return false;
  if (!strcmp(source,sources[PLATFORM])) next.source = PLATFORM;
  else if (!strcmp(source,sources[CPU])) next.source = CPU;
  else if (strcmp(source,sources[UNSUPPORTED])) return false;
  if ((next.source == UNSUPPORTED) != (next.policies == 0)) return false;
  while (*line) {
    char *after = strchr(line,'\n');
    if (!after || next.count == MODES || next.source == UNSUPPORTED) return false;
    *after++ = 0;
    if (!token(line) || (next.count && strcmp(next.mode[next.count-1],line) >= 0)) return false;
    strcpy(next.mode[next.count++],line);
    line = after;
  }
  status = next;
  loaded = true;
  selected = -1;
  for (unsigned i=0; i<status.count; ++i)
    if (!strcmp(status.active,status.mode[i])) selected = (int)i;
  if (selected < 0 && status.count) selected = 0;
  top = 0;
  return true;
}

int power_profile_fd(void) { return query.fd; }
bool power_profile_pending(void) { return query.child > 0; }

static void close_output(void) {
  if (query.fd >= 0) close(query.fd);
  query.fd = -1;
}

static void start(bool apply) {
  if (power_profile_pending()) return;
  char *args[] = {"agenticos-monitor","power-profile","--ui",NULL};
  query.applying = apply;
  query.bad_reply = false;
  query.used = 0;
  query.reply[0] = 0;
  query.deadline = hal.millis()+QUERY_TIMEOUT;
  query.child = apply ? desktop_set_power_profile(sources[requested.source],requested.mode,&query.fd) :
                         desktop_start_helper(MONITOR_CLI_PATH,args,&query.fd,false);
  if (query.child > 0 && fcntl(query.fd,F_SETFL,O_NONBLOCK) >= 0)
    shutdown(query.fd,SHUT_WR);
  else {
    // 套用程序仍須執行完畢，避免在核心寫入中途打斷回復。
    if (query.child > 0 && !apply) kill(query.child,SIGKILL);
    close_output();
    query.bad_reply = true;
    notice = apply ? T_power_profile_apply_failed : T_power_profile_read_failed;
  }
  desktop_invalidate();
}

void power_profile_poll(uint64_t now,short events) {
  if (scroll_bar_tick(&scrollbar,now) && window_content_visible(WIN_POWER_PROFILE)) desktop_invalidate();
  if (!power_profile_pending()) return;
  if (query.fd >= 0 && events) {
    ssize_t read_bytes = read(query.fd,query.reply+query.used,sizeof query.reply-query.used-1);
    if (read_bytes > 0) {
      query.used += (size_t)read_bytes;
      query.reply[query.used] = 0;
      if (query.used == sizeof query.reply-1) {
        query.bad_reply = true;
        close_output();
      }
    } else if (!read_bytes || (errno != EAGAIN && errno != EINTR)) {
      if (read_bytes < 0) query.bad_reply = true;
      close_output();
    }
  }
  if (!query.applying && now >= query.deadline) {
    kill(query.child,SIGKILL);
    query.bad_reply = true;
    close_output();
  }
  if (query.fd >= 0) return;
  int child_status = 0;
  pid_t done = waitpid(query.child,&child_status,WNOHANG);
  if (!done || (done < 0 && errno == EINTR)) return;
  query.child = 0;
  if (done < 0 || query.bad_reply || !WIFEXITED(child_status) || WEXITSTATUS(child_status) || !parse()) {
    if (query.applying) {
      notice = T_power_profile_apply_failed;
      loaded = false;
      if (window_get(WIN_POWER_PROFILE)->open) start(false);
    } else if (!notice) {
      loaded = false;
      notice = T_power_profile_read_failed;
    }
  }
  if (window_content_visible(WIN_POWER_PROFILE)) desktop_invalidate();
}

void power_profile_open(void) {
  notice = 0;
  loaded = false;
  selected = -1;
  top = 0;
  start(false);
}

void power_profile_close(void) {
  scrollbar = (struct ScrollBarInput){0};
}

static const char *mode_label(const char *mode) {
  static const struct { const char *mode; unsigned label; } labels[] = {
    {"low-power",T_power_profile_low}, {"quiet",T_power_profile_quiet},
    {"cool",T_power_profile_cool}, {"balanced",T_power_profile_balanced},
    {"balanced-performance",T_power_profile_balanced_performance},
    {"performance",T_power_profile_performance}, {"custom",T_power_profile_custom},
  };
  for (size_t i=0; i<sizeof labels/sizeof *labels; ++i)
    if (!strcmp(mode,labels[i].mode)) return tr(labels[i].label);
  return mode;
}

static struct ControlRect refresh_button(int w) { return control_quick_button(w-50,8); }
static struct ControlRect apply_button(int w,int h) { return (struct ControlRect){w-123,h-45,111,36}; }
static struct ListView list(int w,int h) {
  return list_view((struct ControlRect){12,LIST_Y,w-48,h-LIST_Y-46},ROW_H);
}
static struct ScrollBar bar(int w,int h) {
  struct ListView view = list(w,h);
  return scroll_bar((struct ControlRect){w-33,view.area.y,22,view.area.h},
                    loaded ? status.count : 0,(size_t)view.rows,top);
}
static bool can_apply(void) {
  return loaded && !power_profile_pending() && selected >= 0 && (unsigned)selected < status.count &&
         strcmp(status.mode[selected],status.active);
}
static void write_authorized(void) {
  if (window_get(WIN_POWER_PROFILE)->open) start(true);
}
static void apply_selected(void) {
  if (!can_apply()) return;
  strcpy(requested.mode,status.mode[selected]);
  requested.source = status.source;
  const char *mode = status.source == PLATFORM ? mode_label(requested.mode) : requested.mode;
  notice = screen_guard_authorize(T_power_profile_change,mode,write_authorized) ? 0 : T_power_profile_admin;
  desktop_invalidate();
}
static void refresh(void) {
  if (power_profile_pending()) return;
  notice = 0;
  start(false);
}

void power_profile_draw(int w,int h) {
  bool busy = power_profile_pending();
  struct ControlRect reload = refresh_button(w);
  if (busy) linux_activity(reload.x+8,reload.y+7,ACCENT);
  else control_icon_action(reload,IC_RELOAD,T_hardware_refresh,false);
  if (!loaded || status.source == UNSUPPORTED) {
    unsigned message = busy ? T_monitor_loading : notice ? notice : T_power_profile_unsupported;
    control_status_card((struct ControlRect){12,54,w-24,h-66},notice ? IC_INFO : IC_POWER,
                        T_power_profile_title,message,notice!=0);
    return;
  }
  unsigned source = status.source == PLATFORM ? T_power_profile_platform : T_power_profile_cpu;
  linux_icon(IC_POWER,16,16,20,ACCENT,0);
  control_fit_caption((struct ControlRect){44,8,reload.x-52,36},tr(source),INK,linux_font_pixels(16),false);
  control_card(12,55,w-24,57);
  control_fit_caption((struct ControlRect){24,61,w-48,20},tr(T_power_profile_current),DIM,14,false);
  const char *current = !strcmp(status.active,"-") ? tr(T_power_profile_mixed) :
                        status.source == PLATFORM ? mode_label(status.active) : status.active;
  control_fit_caption((struct ControlRect){24,81,w-48,26},current,ACCENT,linux_font_pixels(17),false);
  if (status.count) label(15,122,tr(T_power_profile_choices),DIM,1,w-16);
  struct ListView view = list(w,h);
  struct ScrollBar track = bar(w,h);
  top = scroll_step(top,track.last,0);
  for (int i=0; i<view.rows && top+(size_t)i<status.count; ++i) {
    unsigned idx = (unsigned)(top+(size_t)i);
    struct ControlRect row = list_view_row(view,i);
    list_view_row_draw(row,(int)idx == selected,i%2 != 0);
    const char *label = status.source == PLATFORM ? mode_label(status.mode[idx]) : status.mode[idx];
    control_fit_caption((struct ControlRect){row.x+10,row.y,row.w-50,row.h},label,INK,linux_font_pixels(15),false);
    if (!strcmp(status.mode[idx],status.active))
      linux_icon(IC_CHECK,row.x+row.w-30,row.y+(row.h-18)/2,18,ACCENT,0);
  }
  if (!status.count) {
    struct ControlRect empty={12,122,w-24,h-132-(notice ? 46 : 0)};
    control_status_card(empty,IC_INFO,empty.h<60 ? T_power_profile_no_common : T_power_profile_choices,
                        T_power_profile_no_common,false);
  }
  scroll_bar_draw(track,&scrollbar);
  bool apply = can_apply();
  if (notice) row_label(15,h-46,apply ? w-145 : w-30,36,tr(notice),DANGER_INK,1,false);
  else if (busy && query.applying)
    row_label(15,h-46,w-30,36,tr(T_power_profile_applying),DIM,1,false);
  if (apply) {
    struct ControlRect button = apply_button(w,h);
    control_action(button.x,button.y,button.w,IC_CHECK,tr(T_power_profile_apply),true);
  }
}

void power_profile_tap(int x,int y,int w,int h) {
  if (control_contains(refresh_button(w),x,y)) refresh();
  else if (control_contains(apply_button(w,h),x,y) && can_apply()) apply_selected();
  else if (loaded && !power_profile_pending()) {
    if (!scroll_bar_press(bar(w,h),&scrollbar,x,y,hal.millis(),&top)) {
      struct ScrollBar track = bar(w,h);
      top = scroll_step(top,track.last,0);
      int row = list_view_hit(list(w,h),x,y);
      if (row >= 0 && top+(size_t)row<status.count) {
        selected = (int)top+row;
        notice = 0;
      }
    }
    desktop_invalidate();
  }
}

bool power_profile_key(unsigned key,bool down,bool shift,int h) {
  switch (key) {
  case KEY_ESCAPE: if (down) window_close(WIN_POWER_PROFILE); return true;
  case KEY_F5: if (down) refresh(); return true;
  case KEY_ENTER: case KEY_KP_ENTER: case KEY_SPACE: if (down) apply_selected(); return true;
  case KEY_HOME: case KEY_END: case KEY_UP: case KEY_DOWN: case KEY_TAB:
    if (down && loaded && status.count && !power_profile_pending()) {
      int delta = key == KEY_UP || (key == KEY_TAB && shift) ? -1 : 1;
      if (key == KEY_HOME) selected = 0;
      else if (key == KEY_END) selected = (int)status.count-1;
      else selected = (int)scroll_step((size_t)selected,status.count-1,delta);
      size_t visible = (size_t)list(0,h).rows;
      if ((size_t)selected < top) top = (size_t)selected;
      else if (visible && (size_t)selected >= top+visible) top = (size_t)selected-visible+1;
      if (status.count > visible) scroll_bar_show(&scrollbar,hal.millis());
      notice = 0;
      desktop_invalidate();
    }
    return true;
  default: return false;
  }
}

void power_profile_hover(int x,int y,int w,int h) {
  if (scroll_bar_hover(bar(w,h),&scrollbar,x,y,hal.millis())) desktop_invalidate();
}

void power_profile_scroll(int x,int y,int lines,int w,int h) {
  struct ScrollBar track = bar(w,h);
  if (!track.last || !control_contains((struct ControlRect){0,LIST_Y,w,list(w,h).area.h},x,y)) return;
  top = scroll_step(top,track.last,-lines);
  scroll_bar_show(&scrollbar,hal.millis());
  desktop_invalidate();
}

bool power_profile_motion(int y,bool down,int w,int h) {
  if (!scrollbar.dragging) return false;
  if (scroll_bar_motion(bar(w,h),&scrollbar,y,down,hal.millis(),&top)) desktop_invalidate();
  return true;
}
