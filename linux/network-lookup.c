#define _POSIX_C_SOURCE 200809L
#include "network-lookup.h"
#include "clipboard.h"
#include "collection.h"
#include "input-text.h"
#include "monitor-view.h"
#include "strings.h"
#include "surface.h"
#include "windows.h"
#include "../kernel/ui.h"
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

enum { MAX_ROWS = 64, ADDRESS_BYTES = 80, RESULT_Y = 155, ROW_H = 34 };
enum Focus { HOST, LOOKUP, COPY, BACK, FOCUS_COUNT };

static struct {
  char host[DESKTOP_EDIT_BYTES], submitted[DESKTOP_EDIT_BYTES];
  char addresses[MAX_ROWS][ADDRESS_BYTES], copied[MAX_ROWS*ADDRESS_BYTES+1];
  char line[ADDRESS_BYTES+6];
  size_t used, count, top, copied_bytes;
  bool pending, limited, copied_notice;
  unsigned error;
  enum Focus focus;
  struct ScrollBarInput scroll;
  pid_t child;
  int fd;
} lookup = {.fd = -1};

static struct ControlRect back_button(void) { return (struct ControlRect){12,7,112,36}; }
static struct ControlRect host_field(int w) { return (struct ControlRect){14,79,w-165,36}; }
static struct ControlRect lookup_button(int w) { return (struct ControlRect){w-140,79,126,36}; }
static struct ControlRect copy_button(int w) {
  int width = text_width(tr(T_net_lookup_copy))+40;
  if (width < 154) width = 154;
  return (struct ControlRect){w-width-14,117,width,36};
}
struct ControlRect network_lookup_link(struct ControlRect card) {
  struct ControlRect button = card_details_rect(card);
  int width = text_width(tr(T_net_lookup))+16;
  if (width > button.w) {
    button.x -= width-button.w;
    button.w = width;
  }
  return button;
}
static struct ListView results(int w, int h) {
  return list_view((struct ControlRect){14,RESULT_Y,w-48,h-RESULT_Y-12},ROW_H);
}
static struct ScrollBar result_bar(int w, int h) {
  struct ListView view = results(w,h);
  return scroll_bar((struct ControlRect){w-29,RESULT_Y,20,view.area.h},lookup.count,(size_t)view.rows,lookup.top);
}
char *network_lookup_editor(void) { return lookup.focus == HOST ? lookup.host : NULL; }
const char *network_lookup_copy_text(void) {
  return lookup.focus == HOST ? lookup.host : lookup.pending ? NULL : lookup.copied;
}
static void clear_results(void) {
  lookup.count = lookup.top = lookup.copied_bytes = 0;
  lookup.copied[0] = 0;
  lookup.limited = lookup.copied_notice = false;
  lookup.scroll = (struct ScrollBarInput){0};
}
static void finish(unsigned error, bool terminate) {
  if (lookup.fd >= 0) close(lookup.fd);
  lookup.fd = -1;
  if (terminate && lookup.child > 0) kill(lookup.child,SIGKILL);
  lookup.pending = false;
  lookup.error = error;
  lookup.used = 0;
  if (error) clear_results();
}
void network_lookup_close(void) {
  finish(0,true);
  clear_results();
  lookup.host[0] = lookup.submitted[0] = 0;
  lookup.focus = HOST;
}
void network_lookup_open(void) { network_lookup_close(); }

static void submit(void) {
  if (lookup.pending || lookup.child > 0 || !lookup.host[0]) return;
  clear_results();
  strcpy(lookup.submitted,lookup.host);
  lookup.error = 0;
  char *args[] = {"agenticos-monitor","resolve-host",lookup.submitted,"--ui-events",NULL};
  lookup.child = desktop_start_helper(MONITOR_CLI_PATH,args,&lookup.fd,false);
  if (lookup.child <= 0 || fcntl(lookup.fd,F_SETFL,O_NONBLOCK) < 0) {
    finish(T_net_lookup_failed,true);
    return;
  }
  shutdown(lookup.fd,SHUT_WR);
  lookup.pending = true;
}
static void copy_results(void) {
  if (lookup.pending || !lookup.count) return;
  clipboard_copy(lookup.copied);
  lookup.copied_notice = true;
}
static void accept_action(void) {
  if (lookup.focus == COPY) copy_results();
  else if (lookup.focus == LOOKUP && lookup.pending) finish(T_net_lookup_cancelled,true);
  else submit();
}
bool network_lookup_accept(void) {
  if (lookup.focus == HOST && desktop_commit_input()) return false;
  accept_action();
  desktop_invalidate();
  return true;
}
static void read_event(void) {
  const char *line = lookup.line;
  if (!strcmp(line,"END\t0") || !strcmp(line,"END\t1")) {
    lookup.limited = line[4] == '1';
    finish(lookup.count ? 0 : T_net_lookup_empty,false);
  } else if (!strncmp(line,"ERR\t",4)) {
    unsigned error = !strcmp(line+4,"invalid") ? T_net_lookup_invalid :
                     !strcmp(line+4,"empty") ? T_net_lookup_empty : T_net_lookup_failed;
    finish(error,false);
  } else if (!strncmp(line,"ADDR\t",5) && line[5] && lookup.count < MAX_ROWS) {
    size_t length = strlen(line+5);
    if (length >= ADDRESS_BYTES) { finish(T_net_lookup_failed,true); return; }
    memcpy(lookup.addresses[lookup.count++],line+5,length+1);
    memcpy(lookup.copied+lookup.copied_bytes,line+5,length);
    lookup.copied_bytes += length;
    lookup.copied[lookup.copied_bytes++] = '\n';
    lookup.copied[lookup.copied_bytes] = 0;
  } else finish(T_net_lookup_failed,true);
}
void network_lookup_poll(bool visible, uint64_t now) {
  if (lookup.child > 0) {
    pid_t done = waitpid(lookup.child,NULL,WNOHANG);
    if (done > 0 || (done < 0 && errno == ECHILD)) lookup.child = 0;
  }
  if (!visible) return;
  bool changed = scroll_bar_tick(&lookup.scroll,now);
  char buffer[512];
  for (int chunk = 0; lookup.pending && chunk < 8; ++chunk) {
    ssize_t count = read(lookup.fd,buffer,sizeof buffer);
    if (count < 0 && (errno == EAGAIN || errno == EINTR)) break;
    changed = true;
    if (count <= 0) { finish(T_net_lookup_failed,count < 0); break; }
    for (ssize_t i = 0; i < count && lookup.pending; ++i) {
      if (buffer[i] == '\n') {
        lookup.line[lookup.used] = 0;
        read_event();
        lookup.used = 0;
      } else if (buffer[i] < 32 && buffer[i] != '\t') {
        finish(T_net_lookup_failed,true);
      } else if (lookup.used+1 < sizeof lookup.line) {
        lookup.line[lookup.used++] = buffer[i];
      } else finish(T_net_lookup_failed,true);
    }
  }
  if (changed) desktop_invalidate();
}
static void action(struct ControlRect at, enum Focus focus, enum Icon icon, unsigned title, bool active) {
  if (lookup.focus == focus && active && window_focus() == WIN_WIFI)
    rounded(at.x-2,at.y-2,at.w+4,at.h+4,CONTROL_RADIUS,ACCENT);
  control_action(at.x,at.y,at.w,icon,tr(title),false);
}
void network_lookup_draw(int w, int h) {
  action(back_button(),BACK,IC_BACK,T_back,true);
  label(139,14,tr(T_net_lookup),INK,1,w-16);
  label(14,55,tr(T_net_lookup_host),DIM,1,w-16);
  struct ControlRect field = host_field(w);
  bool focused = lookup.focus == HOST && window_focus() == WIN_WIFI;
  control_field(field.x,field.y,field.w,field.h,focused);
  input_draw_line(field.x+10,field.y+10,field.x+field.w-10,lookup.host,"",focused);
  action(lookup_button(w),LOOKUP,lookup.pending ? IC_CLOSE : IC_SEARCH,
         lookup.pending ? T_cancel_action : T_net_lookup_run,lookup.pending || *lookup.host);
  if (lookup.pending) {
    linux_activity(14,122,ACCENT);
    label(41,127,tr(T_net_lookup_wait),DIM,1,w-14);
  } else if (lookup.error) {
    label(14,127,tr(lookup.error),DIM,1,w-14);
  } else if (lookup.count) {
    struct ControlRect copy = copy_button(w);
    label(14,127,lookup.copied_notice ? tr(T_net_lookup_copied) :
          lookup.limited ? tr(T_net_lookup_limited) : lookup.submitted,DIM,1,copy.x-8);
    action(copy,COPY,IC_COPY,T_net_lookup_copy,true);
  }
  struct ListView view = results(w,h);
  struct ScrollBar bar = result_bar(w,h);
  if (lookup.top > bar.last) lookup.top = bar.last;
  for (int i = 0; i < view.rows && lookup.top+(size_t)i < lookup.count; ++i) {
    struct ControlRect row = list_view_row(view,i);
    const char *ip = lookup.addresses[lookup.top+(size_t)i];
    list_view_row_draw(row,false,false);
    row_label(row.x+8,row.y,58,row.h,strchr(ip,':') ? "IPv6" : "IPv4",DIM,1,false);
    row_label(row.x+72,row.y,row.w-78,row.h,ip,INK,1,false);
  }
  scroll_bar_draw(bar,&lookup.scroll);
}
bool network_lookup_focus_input(int x, int y, int w) {
  if (!control_contains(host_field(w),x,y)) return false;
  lookup.focus = HOST;
  input_caret_reset();
  return true;
}
bool network_lookup_tap(int x, int y, int w, int h) {
  if (control_contains(back_button(),x,y)) return false;
  if (network_lookup_focus_input(x,y,w)) return true;
  if (control_contains(lookup_button(w),x,y)) {
    if (lookup.focus == HOST) desktop_commit_input();
    lookup.focus = LOOKUP;
    accept_action();
  } else if (lookup.count && !lookup.pending && control_contains(copy_button(w),x,y)) {
    lookup.focus = COPY;
    copy_results();
  } else if (scroll_bar_press(result_bar(w,h),&lookup.scroll,x,y,hal.millis(),&lookup.top)) {
    desktop_discard_input();
  }
  return true;
}
static bool copy_available(void) { return lookup.count && !lookup.pending; }
bool network_lookup_back_key(unsigned key) {
  return (key == KEY_ESCAPE && !lookup.pending) ||
         ((key == KEY_ENTER || key == KEY_KP_ENTER) && lookup.focus == BACK);
}
bool network_lookup_key(unsigned key, bool shift, int h) {
  if (key == KEY_TAB) {
    desktop_discard_input();
    do {
      lookup.focus = (lookup.focus + (shift ? FOCUS_COUNT-1 : 1)) % FOCUS_COUNT;
    } while (lookup.focus == COPY && !copy_available());
  } else if (key == KEY_ESCAPE) {
    if (lookup.pending) finish(T_net_lookup_cancelled,true);
  } else if (key == KEY_PAGEUP || key == KEY_PAGEDOWN || key == KEY_UP || key == KEY_DOWN) {
    int step = key == KEY_UP ? -1 : key == KEY_DOWN ? 1 : results(400,h).rows * (key == KEY_PAGEUP ? -1 : 1);
    network_lookup_scroll(step,h);
  } else return lookup.focus != HOST;
  desktop_invalidate();
  return true;
}
void network_lookup_scroll(int lines, int h) {
  struct ScrollBar bar = result_bar(400,h);
  if (!bar.last) return;
  lookup.top = scroll_step(lookup.top,bar.last,lines);
  scroll_bar_show(&lookup.scroll,hal.millis());
  desktop_invalidate();
}
void network_lookup_hover(int x, int y, int w, int h) {
  if (scroll_bar_hover(result_bar(w,h),&lookup.scroll,x,y,hal.millis())) desktop_invalidate();
}
bool network_lookup_motion(int y, bool down, int w, int h) {
  if (!lookup.scroll.dragging) return false;
  if (scroll_bar_motion(result_bar(w,h),&lookup.scroll,y,down,hal.millis(),&lookup.top)) desktop_invalidate();
  return true;
}
