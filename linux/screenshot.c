#define _GNU_SOURCE
#include "screenshot.h"
#include "collection.h"
#include "controls.h"
#include "files-view.h"
#include "icons.h"
#include "monitor-view.h"
#include "power.h"
#include "shell-menu.h"
#include "strings.h"
#include "surface.h"
#include "windows.h"
#include <errno.h>
#include <limits.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

enum CaptureState { READY, SELECTING, PENDING, SAVING, SAVED, FAILED };
enum CaptureMode { FULL, CURRENT_WINDOW, AREA, CAPTURE_MODES };
enum { CAPTURE_ROW = 42, OPEN_IMAGE = CAPTURE_MODES, PANEL_ACTIONS };
static enum CaptureState state;
static struct Region target;
static bool dragging, full_screen;
static int start_x, start_y, end_x, end_y;
static int focused_action = -1;
static unsigned pressed_keys;
static uint64_t started;
static pid_t child;
static int channel = -1;
static bool write_failed;
static uint8_t *payload;
static size_t payload_size, sent, received;
static char result[PATH_MAX];

static uint8_t unpack(uint32_t pixel, struct BootChannel channel) {
  uint32_t mask = (1u << channel.bits)-1;
  return (uint8_t)((((pixel >> channel.offset) & mask)*255u + mask/2)/mask);
}

struct CaptureImage screenshot_pixels(const struct BootPanel *p, struct Region r) {
  const struct CaptureImage empty = {0};
  if (!p->pixels || p->bytes < 2 || p->bytes > 4 || p->stride < (size_t)p->width*p->bytes ||
      !r.w || !r.h || r.x >= p->width || r.y >= p->height || r.w > p->width-r.x || r.h > p->height-r.y ||
      (uint64_t)r.w*r.h > 4096u*4096u) return empty;
  struct BootChannel channels[] = {p->red,p->green,p->blue};
  for (unsigned i = 0; i < sizeof channels/sizeof *channels; ++i)
    if (!channels[i].bits || channels[i].bits > 16 || channels[i].offset > p->bytes*8-channels[i].bits)
      return empty;
  bool quarter = p->rotation == 90 || p->rotation == 270;
  struct CaptureImage out = {malloc((size_t)r.w*r.h*3),quarter ? r.h : r.w,quarter ? r.w : r.h};
  if (!out.rgb) return empty;
  for (unsigned y = 0; y < r.h; ++y) {
    const uint8_t *in = p->pixels+(size_t)(r.y+y)*p->stride+(size_t)r.x*p->bytes;
    for (unsigned x = 0; x < r.w; ++x, in += p->bytes) {
      uint32_t native = 0;
      memcpy(&native,in,p->bytes);
      unsigned dx = x, dy = y;
      switch (p->rotation) {
      case 90:  dx = y; dy = r.w-1-x; break;
      case 180: dx = r.w-1-x; dy = r.h-1-y; break;
      case 270: dx = r.h-1-y; dy = x; break;
      }
      uint8_t *rgb = out.rgb+((size_t)dy*out.width+dx)*3;
      for (unsigned c = 0; c < 3; ++c) rgb[c] = unpack(native,channels[c]);
    }
  }
  return out;
}

bool screenshot_selecting(void) { return state == SELECTING; }
bool screenshot_pending(void) { return state == PENDING; }
bool screenshot_saving(void) { return state == SAVING; }
int screenshot_fd(void) { return channel; }
short screenshot_events(void) { return POLLIN | (payload ? POLLOUT : 0); }

void screenshot_cancel(void) {
  pressed_keys = 0;
  if (state != SELECTING && state != PENDING) return;
  dragging = false;
  state = READY;
  desktop_invalidate();
}

static void start_capture(enum CaptureMode mode) {
  if (state == SAVING || state == PENDING || power_waiting() || screen_guard_active() || !linux_screen_awake()) return;
  if (mode == CURRENT_WINDOW) {
    enum WinId id = window_focus_excluding(WIN_SCREENSHOT);
    if (id == WIN_NONE) return;
    const struct Window *p = window_get(id);
    int x = p->x < 0 ? 0 : p->x;
    int y = p->y+LINUX_STATUS_HEIGHT;
    target = (struct Region){(unsigned)x,(unsigned)y,(unsigned)(p->x+p->w-x),(unsigned)p->h};
  }
  if (window_get(WIN_SCREENSHOT)->open) window_close(WIN_SCREENSHOT);
  shell_menu_close();
  windows_switcher_cancel();
  windows_cancel_move();
  dragging = false;
  focused_action = -1;
  full_screen = mode == FULL;
  state = mode == AREA ? SELECTING : PENDING;
  desktop_invalidate();
}

bool screenshot_key(unsigned key, bool down, bool command, bool shift, bool alt, bool ctrl) {
  if (state == SELECTING && key == KEY_ESCAPE) {
    if (down) screenshot_cancel();
    return true;
  }
  unsigned bit = key == KEY_PRINT_SCREEN ? 1u : key == KEY_3 ? 2u : key == KEY_4 ? 4u : 0u;
  if (!bit) return state == SELECTING;
  if (!down && (pressed_keys & bit)) {
    pressed_keys &= ~bit;
    return true;
  }
  bool match = key == KEY_PRINT_SCREEN || (command && shift && !alt && !ctrl);
  if (!match) return state == SELECTING;
  if (down && !(pressed_keys & bit)) {
    pressed_keys |= bit;
    start_capture(key == KEY_4 ? AREA : key == KEY_PRINT_SCREEN && alt ? CURRENT_WINDOW : FULL);
  }
  return true;
}

static struct ControlRect selection_hint(int w) { return (struct ControlRect){(w-430)/2,12,430,44}; }
static struct ControlRect cancel_hint(int w) {
  struct ControlRect hint = selection_hint(w);
  return (struct ControlRect){hint.x+hint.w-96,hint.y+4,90,36};
}

static struct Region dragged_region(void) {
  return (struct Region){(unsigned)(start_x < end_x ? start_x : end_x),
                         (unsigned)(start_y < end_y ? start_y : end_y),
                         (unsigned)abs(end_x-start_x)+1,(unsigned)abs(end_y-start_y)+1};
}

void screenshot_draw_selection(int w) {
  if (state != SELECTING) return;
  linux_protect_browser_frame();
  if (!dragging) {
    struct ControlRect hint = selection_hint(w), cancel = cancel_hint(w);
    control_card(hint.x,hint.y,hint.w,hint.h);
    row_label(hint.x+14,hint.y,hint.w-116,hint.h,tr(T_screenshot_select_hint),INK,1,false);
    control_action(cancel.x,cancel.y,cancel.w,IC_CLOSE,tr(T_cancel_action),false);
    return;
  }
  struct Region r = dragged_region();
  int x = (int)r.x, y = (int)r.y-LINUX_STATUS_HEIGHT;
  rect(x,y,(int)r.w,2,ACCENT);
  rect(x,y+(int)r.h-1,(int)r.w,2,ACCENT);
  rect(x,y,2,(int)r.h,ACCENT);
  rect(x+(int)r.w-1,y,2,(int)r.h,ACCENT);
}

void screenshot_pointer(int x, int y, bool down, int w) {
  if (!dragging) {
    if (!down) return;
    if (control_contains(cancel_hint(w),x,y-LINUX_STATUS_HEIGHT)) {
      screenshot_cancel();
      return;
    }
    start_x = x;
    start_y = y;
    dragging = true;
  }
  end_x = x;
  end_y = y;
  if (!down) {
    target = dragged_region();
    dragging = false;
    if (target.w > 2 && target.h > 2) state = PENDING;
  }
  desktop_invalidate();
}

static void capture_result(enum CaptureState outcome) {
  state = outcome;
  focused_action = -1;
  if (linux_screen_awake() && !screen_guard_active() && !power_waiting()) window_open(WIN_SCREENSHOT);
  desktop_invalidate();
}

void screenshot_presented(int w, int h) {
  if (state != PENDING) return;
  struct Region r = full_screen ? (struct Region){0,0,(unsigned)w,(unsigned)h} : target;
  struct CaptureImage image = linux_capture_panel(r);
  if (!image.rgb) { capture_result(FAILED); return; }
  char columns[16], rows[16];
  snprintf(columns,sizeof columns,"%u",image.width);
  snprintf(rows,sizeof rows,"%u",image.height);
  char *args[] = {"agenticos","--screenshot-encode",columns,rows,NULL};
  child = desktop_start_helper("/opt/agenticos/agenticos",args,&channel,false);
  if (child < 0) {
    free(image.rgb);
    capture_result(FAILED);
    return;
  }
  payload = image.rgb;
  payload_size = (size_t)image.width*image.height*3;
  started = hal.millis();
  sent = received = 0;
  result[0] = 0;
  write_failed = false;
  state = SAVING;
  desktop_invalidate();
}

static void send_pixels(void) {
  if (!payload) return;
  size_t remaining = payload_size-sent;
  size_t count = remaining < 256*1024 ? remaining : 256*1024;
  ssize_t n = send(channel,payload+sent,count,MSG_DONTWAIT|MSG_NOSIGNAL);
  if (n > 0) sent += (size_t)n;
  else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) return;
  else write_failed = true;
  if (sent == payload_size || write_failed) {
    free(payload);
    payload = NULL;
    shutdown(channel,SHUT_WR);
  }
}

static void receive_path(void) {
  char extra;
  size_t room = sizeof result-1-received;
  ssize_t n = recv(channel,room ? result+received : &extra,room ? room : 1,MSG_DONTWAIT);
  if (n > 0 && room) {
    received += (size_t)n;
    return;
  }
  if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) return;
  if (n != 0 || payload) write_failed = true;
  close(channel);
  channel = -1;
  free(payload);
  payload = NULL;
}

void screenshot_poll(short events) {
  if (state != SAVING) return;
  if (channel >= 0 && (events & POLLOUT)) send_pixels();
  if (channel >= 0 && (events & (POLLIN|POLLHUP|POLLERR))) receive_path();
  if (channel >= 0) return;
  int status;
  pid_t done = waitpid(child,&status,WNOHANG);
  if (done == 0 || (done < 0 && errno == EINTR)) return;
  result[received] = 0;
  bool valid = done == child && WIFEXITED(status) && WEXITSTATUS(status) == 0 &&
               !write_failed && received && result[0] == '/' && !memchr(result,0,received);
  capture_result(valid ? SAVED : FAILED);
}

static struct ControlRect action_row(int w, enum CaptureMode mode) {
  return (struct ControlRect){12,10+mode*CAPTURE_ROW,w-24,36};
}

static struct ControlRect open_button(int h) { return (struct ControlRect){12,h-42,150,36}; }

static bool action_enabled(int action) {
  if (state == SAVING) return false;
  if (action == OPEN_IMAGE) return state == SAVED;
  return action != CURRENT_WINDOW || window_focus_excluding(WIN_SCREENSHOT) != WIN_NONE;
}

static void activate(int action) {
  if (!action_enabled(action)) return;
  if (action == OPEN_IMAGE) files_open_image(result);
  else start_capture((enum CaptureMode)action);
}

bool screenshot_panel_key(unsigned key, bool down, bool reverse) {
  if (key == KEY_ESCAPE) {
    if (down) { focused_action = -1; window_close(WIN_SCREENSHOT); }
    return true;
  }
  if (key == KEY_ENTER || key == KEY_KP_ENTER) {
    if (down) activate(focused_action >= 0 ? focused_action : state == SAVED ? OPEN_IMAGE : FULL);
    return true;
  }
  if (key != KEY_UP && key != KEY_DOWN && key != KEY_TAB) return false;
  if (!down || state == SAVING) return true;
  int step = key == KEY_UP || (key == KEY_TAB && reverse) ? PANEL_ACTIONS-1 : 1;
  int action = focused_action >= 0 ? focused_action : step == 1 ? PANEL_ACTIONS-1 : 0;
  do { action = (action+step)%PANEL_ACTIONS; } while (!action_enabled(action));
  focused_action = action;
  desktop_invalidate();
  return true;
}

void screenshot_draw(int w, int h) {
  static const unsigned captions[] = {T_screenshot_full,T_screenshot_window,T_screenshot_area};
  static const enum Icon icons[] = {IC_DISPLAY,IC_RESTORE,IC_SEARCH};
  if (state == SAVING) {
    window_draw_loading(WIN_SCREENSHOT,tr(T_screenshot_saving),started,w);
    return;
  }
  for (enum CaptureMode mode = FULL; mode < CAPTURE_MODES; ++mode) {
    struct ControlRect r = action_row(w,mode);
    if (!action_enabled((int)mode)) {
      row_label(r.x+30,r.y,r.w-30,r.h,tr(captions[mode]),DIM,1,false);
      continue;
    }
    control_action(r.x,r.y,r.w,icons[mode],tr(captions[mode]),focused_action == (int)mode);
  }
  if (state == SAVED) {
    label(14,145,tr(T_screenshot_saved),INK,1,w-14);
    label(14,169,strrchr(result,'/')+1,DIM,1,w-14);
    struct ControlRect open = open_button(h);
    control_action(open.x,open.y,open.w,IC_OPEN,tr(T_screenshot_open),focused_action < 0 || focused_action == OPEN_IMAGE);
  } else if (state == FAILED) label(14,145,tr(T_screenshot_failed),INK,1,w-14);
}

void screenshot_tap(int x, int y, int w, int h) {
  for (enum CaptureMode mode = FULL; mode < CAPTURE_MODES; ++mode)
    if (control_contains(action_row(w,mode),x,y)) {
      activate((int)mode);
      return;
    }
  if (control_contains(open_button(h),x,y)) activate(OPEN_IMAGE);
}
