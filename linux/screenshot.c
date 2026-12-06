#define _GNU_SOURCE
#include "screenshot.h"
#include "app-document.h"
#include "clipboard.h"
#include "collection.h"
#include "controls.h"
#include "file-picker.h"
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
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

enum CaptureState { READY, SELECTING, COUNTDOWN, PENDING, SAVING, SAVED, COPIED,
                    CLIPBOARD_TOO_LARGE, FAILED, WINDOW_UNAVAILABLE };
enum CaptureMode { FULL, CURRENT_WINDOW, AREA, CAPTURE_MODES };
static const unsigned delays[] = {0,3,5,10};
enum { CAPTURE_ROW = 42, TIMER_Y = 167, FOLDER_Y = 216, RESULT_Y = 278,
       TIMER_OPTIONS = sizeof delays/sizeof *delays, FIRST_TIMER = CAPTURE_MODES,
       CHOOSE_FOLDER = FIRST_TIMER+TIMER_OPTIONS, DEFAULT_FOLDER, COPY_DESTINATION,
       OPEN_IMAGE, OPEN_LOCATION, COPY_PATH, PANEL_ACTIONS };
static enum CaptureState state;
static struct Region target;
static enum WinId capture_window = WIN_NONE;
static bool dragging, full_screen, path_copied;
static bool clipboard_option, capture_to_clipboard, clipboard_aborted;
static int start_x, start_y, end_x, end_y;
static int focused_action = -1;
static unsigned pressed_keys;
static unsigned delay_option, armed_delay, countdown;
static uint64_t started, capture_at;
static pid_t child;
static int channel = -1;
static int capture_client = -1;
static bool write_failed;
static uint8_t *payload;
static size_t payload_size, sent, received;
static char *encoded;
static size_t encoded_capacity;
static uint64_t clipboard_revision;
static char result[PATH_MAX];
static char folder[PATH_MAX], requested_output[PATH_MAX];
static bool custom_result;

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

static void reply_capture(enum CaptureState outcome) {
  if (capture_client < 0) return;
  bool copied = outcome == COPIED, saved = outcome == SAVED;
  unsigned char response[1+PATH_MAX] = {saved || copied ? 0 : outcome == CLIPBOARD_TOO_LARGE ? 5 : 4};
  size_t length = saved ? strlen(result)+1 : 0;
  if (length) memcpy(response+1,result,length);
  ssize_t n;
  do n = send(capture_client,response,length+1,MSG_NOSIGNAL); while (n < 0 && errno == EINTR);
  close(capture_client);
  capture_client = -1;
  requested_output[0] = 0;
}

static void release_encoded(void) {
  if (encoded) explicit_bzero(encoded,received);
  free(encoded);
  encoded = NULL;
  encoded_capacity = 0;
}

static void abort_clipboard_capture(void) {
  if (clipboard_aborted) return;
  clipboard_aborted = true;
  if (child > 0) kill(child,SIGTERM);
  if (channel >= 0) close(channel);
  channel = -1;
  if (payload) explicit_bzero(payload,payload_size);
  free(payload);
  payload = NULL;
  release_encoded();
  reply_capture(FAILED);
  desktop_invalidate();
}

void screenshot_cancel(void) {
  pressed_keys = 0;
  if (state == SAVING && capture_to_clipboard) abort_clipboard_capture();
  if (state != SELECTING && state != COUNTDOWN && state != PENDING) return;
  dragging = false;
  state = READY;
  reply_capture(FAILED);
  desktop_invalidate();
}

static bool capture_allowed(void) {
  return linux_screen_awake() && !screen_guard_active() && !power_waiting();
}

static void arm_capture(void) {
  if (armed_delay) {
    countdown = armed_delay;
    capture_at = hal.millis()+1000u*armed_delay;
    state = COUNTDOWN;
  } else state = PENDING;
  desktop_invalidate();
}

static bool start_capture(enum CaptureMode mode, unsigned delay, bool to_clipboard) {
  if (state == SAVING || state == COUNTDOWN || state == PENDING || !capture_allowed()) return false;
  enum WinId id = WIN_NONE;
  if (mode == CURRENT_WINDOW) {
    id = window_focus_excluding(WIN_SCREENSHOT);
    if (id == WIN_NONE) return false;
  }
  if (window_get(WIN_SCREENSHOT)->open) window_close(WIN_SCREENSHOT);
  shell_menu_close();
  windows_switcher_cancel();
  windows_cancel_move();
  dragging = false;
  focused_action = -1;
  capture_window = id;
  full_screen = mode == FULL;
  capture_to_clipboard = to_clipboard;
  clipboard_aborted = false;
  requested_output[0] = 0;
  armed_delay = delay;
  if (mode == AREA) {
    state = SELECTING;
    desktop_invalidate();
  } else arm_capture();
  return true;
}

static bool command_region(const char *numbers, const char *end, struct Region *area) {
  unsigned values[4];
  for (unsigned i = 0; i < 4; ++i) {
    if (*numbers < '0' || *numbers > '9') return false;
    char *next;
    unsigned long value = strtoul(numbers,&next,10);
    if (value > UINT_MAX || (i < 3 ? *next != ',' : next != end)) return false;
    values[i] = (unsigned)value;
    numbers = next+1;
  }
  *area = (struct Region){values[0],values[1],values[2],values[3]};
  return area->w && area->h;
}

bool screenshot_request(const char *command, int reply) {
  if (state == SELECTING || file_picker_belongs_to(WIN_SCREENSHOT)) return false;
  bool to_clipboard = *command == 'c';
  if (to_clipboard) ++command;
  const char *separator = strchr(command,'\n');
  if (!separator || separator == command) return false;
  const char *output = separator+1;
  if ((*output && (to_clipboard || *output != '/')) || strlen(output) >= sizeof requested_output) return false;
  enum CaptureMode mode;
  struct Region area = {0};
  if (*command == 'a' && command_region(command+1,separator,&area)) mode = AREA;
  else if (separator == command+1 && *command == 'w') mode = CURRENT_WINDOW;
  else if (separator == command+1 && *command == 'f') mode = FULL;
  else return false;
  if (!start_capture(mode,0,to_clipboard)) return false;
  if (mode == AREA) {
    target = area;
    arm_capture();
  }
  snprintf(requested_output,sizeof requested_output,"%s",output);
  capture_client = reply;
  return true;
}

static void cancel_countdown(void) {
  screenshot_cancel();
  if (capture_allowed()) linux_open_panel(WIN_SCREENSHOT);
}

unsigned screenshot_wait(uint64_t now, unsigned wait_ms) {
  if (state != COUNTDOWN) return wait_ms;
  uint64_t next = capture_at-1000u*(countdown-1);
  if (now >= next) return 0;
  return next-now < wait_ms ? (unsigned)(next-now) : wait_ms;
}

void screenshot_tick(uint64_t now) {
  if (state != COUNTDOWN) return;
  if (!capture_allowed()) { screenshot_cancel(); return; }
  if (now >= capture_at) {
    if (window_get(WIN_SCREENSHOT)->open) window_close(WIN_SCREENSHOT);
    state = PENDING;
  } else {
    unsigned remaining = (unsigned)((capture_at-now+999)/1000);
    if (remaining == countdown) return;
    countdown = remaining;
  }
  desktop_invalidate();
}

bool screenshot_key(unsigned key, bool down, bool command, bool shift, bool alt, bool ctrl) {
  if (key == KEY_ESCAPE && (state == SELECTING || state == COUNTDOWN)) {
    if (down) {
      if (state == COUNTDOWN) cancel_countdown();
      else screenshot_cancel();
    }
    return true;
  }
  unsigned bit = key == KEY_PRINT_SCREEN ? 1u : key == KEY_3 ? 2u : key == KEY_4 ? 4u : key == KEY_5 ? 8u : 0u;
  if (!bit) return state == SELECTING;
  if (!down && (pressed_keys & bit)) {
    pressed_keys &= ~bit;
    return true;
  }
  bool match = key == KEY_PRINT_SCREEN || (command && shift && !alt && (key != KEY_5 || !ctrl));
  if (!match) return state == SELECTING;
  if (down && !(pressed_keys & bit)) {
    if (key == KEY_5 && capture_allowed() && state != PENDING) {
      if (state == SELECTING || state == COUNTDOWN) screenshot_cancel();
      shell_menu_close();
      windows_switcher_cancel();
      linux_open_panel(WIN_SCREENSHOT);
    }
    pressed_keys |= bit;
    if (key != KEY_5)
      start_capture(key == KEY_4 ? AREA : key == KEY_PRINT_SCREEN && alt ? CURRENT_WINDOW : FULL,0,ctrl);
  }
  return true;
}

static struct ControlRect selection_hint(int w) { return (struct ControlRect){(w-430)/2,12,430,44}; }
static struct ControlRect cancel_hint(int w) {
  struct ControlRect hint = selection_hint(w);
  return (struct ControlRect){hint.x+hint.w-96,hint.y+4,90,36};
}

static struct ControlRect countdown_hint(int w) { return (struct ControlRect){w-312,12,300,44}; }
static struct ControlRect countdown_cancel(int w) {
  struct ControlRect hint = countdown_hint(w);
  return (struct ControlRect){hint.x+hint.w-96,hint.y+4,90,36};
}

bool screenshot_cancel_at(int x, int y, int w) {
  if (state != COUNTDOWN || !capture_allowed() ||
      !control_contains(countdown_cancel(w),x,y-(int)linux_desktop_bar_height())) return false;
  cancel_countdown();
  return true;
}

static struct Region dragged_region(void) {
  return (struct Region){(unsigned)(start_x < end_x ? start_x : end_x),
                         (unsigned)(start_y < end_y ? start_y : end_y),
                         (unsigned)abs(end_x-start_x)+1,(unsigned)abs(end_y-start_y)+1};
}

void screenshot_draw_overlay(int w) {
  if (state != SELECTING && state != COUNTDOWN) return;
  linux_protect_retained_regions();
  if (state == COUNTDOWN) {
    struct ControlRect hint = countdown_hint(w), cancel = countdown_cancel(w);
    char text[96];
    snprintf(text,sizeof text,tr(T_screenshot_countdown),countdown);
    control_card(hint.x,hint.y,hint.w,hint.h);
    linux_icon(IC_TIME,hint.x+12,hint.y+12,20,ACCENT,0);
    row_label(hint.x+40,hint.y,hint.w-146,hint.h,text,INK,1,false);
    control_action(cancel.x,cancel.y,cancel.w,IC_CLOSE,tr(T_cancel_action),false);
    return;
  }
  if (!dragging) {
    struct ControlRect hint = selection_hint(w), cancel = cancel_hint(w);
    control_card(hint.x,hint.y,hint.w,hint.h);
    row_label(hint.x+14,hint.y,hint.w-116,hint.h,tr(T_screenshot_select_hint),INK,1,false);
    control_action(cancel.x,cancel.y,cancel.w,IC_CLOSE,tr(T_cancel_action),false);
    return;
  }
  struct Region r = dragged_region();
  int x = (int)r.x, y = (int)r.y-(int)linux_desktop_bar_height();
  rect(x,y,(int)r.w,2,ACCENT);
  rect(x,y+(int)r.h-1,(int)r.w,2,ACCENT);
  rect(x,y,2,(int)r.h,ACCENT);
  rect(x+(int)r.w-1,y,2,(int)r.h,ACCENT);
}

void screenshot_pointer(int x, int y, bool down, int w) {
  if (!dragging) {
    if (!down) return;
    if (control_contains(cancel_hint(w),x,y-(int)linux_desktop_bar_height())) {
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
    if (target.w > 2 && target.h > 2) arm_capture();
  }
  desktop_invalidate();
}

static void capture_result(enum CaptureState outcome) {
  if (capture_client >= 0) {
    reply_capture(outcome);
    state = READY;
    desktop_invalidate();
    return;
  }
  if (clipboard_aborted) {
    state = READY;
    desktop_invalidate();
    return;
  }
  state = outcome;
  path_copied = false;
  focused_action = -1;
  if (capture_allowed()) window_open(WIN_SCREENSHOT);
  desktop_invalidate();
}

void screenshot_presented(int w, int h) {
  if (state != PENDING) return;
  if (!capture_allowed()) { screenshot_cancel(); return; }
  struct Region r = target;
  if (full_screen || (capture_window != WIN_NONE && window_fullscreen_id() == capture_window)) {
    r = (struct Region){0,0,(unsigned)w,(unsigned)h};
  } else if (capture_window != WIN_NONE) {
    if (!window_content_visible(capture_window)) { capture_result(WINDOW_UNAVAILABLE); return; }
    const struct Window *p = window_get(capture_window);
    int x = p->x < 0 ? 0 : p->x;
    int right = p->x+p->w;
    if (right <= x) { capture_result(WINDOW_UNAVAILABLE); return; }
    r = (struct Region){(unsigned)x,(unsigned)(p->y+LINUX_STATUS_HEIGHT),(unsigned)(right-x),(unsigned)p->h};
  } else if (capture_client >= 0 && (r.x >= (unsigned)w || r.y >= (unsigned)h ||
             r.w > (unsigned)w-r.x || r.h > (unsigned)h-r.y)) {
    capture_result(FAILED);
    return;
  }
  struct CaptureImage image = linux_capture_panel(r);
  if (!image.rgb) { capture_result(FAILED); return; }
  char columns[16], rows[16];
  snprintf(columns,sizeof columns,"%u",image.width);
  snprintf(rows,sizeof rows,"%u",image.height);
  char *destination = *requested_output ? requested_output : folder;
  char *option = capture_to_clipboard ? "--clipboard" :
                 !*destination ? NULL : *requested_output ? "--output" : "--directory";
  char *args[] = {"agenticos","--screenshot-encode",columns,rows,option,
                  capture_to_clipboard ? NULL : destination,NULL};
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
  clipboard_revision = clipboard_files.revision;
  result[0] = 0;
  custom_result = option != NULL;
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

static bool append_output(const char *data, size_t length) {
  size_t total = received+length;
  if (capture_to_clipboard) {
    if (total > CLIPBOARD_IMAGE_LIMIT) return false;
    if (total+1 > encoded_capacity) {
      size_t capacity = (total+1+16383)&~(size_t)16383;
      if (capacity > CLIPBOARD_IMAGE_LIMIT+1) capacity = CLIPBOARD_IMAGE_LIMIT+1;
      char *next = realloc(encoded,capacity);
      if (!next) return false;
      encoded = next;
      encoded_capacity = capacity;
    }
    memcpy(encoded+received,data,length);
  } else {
    if (total >= sizeof result) return false;
    memcpy(result+received,data,length);
  }
  received = total;
  return true;
}

static void receive_output(void) {
  char chunk[16384];
  ssize_t n = recv(channel,chunk,sizeof chunk,MSG_DONTWAIT);
  if (n > 0 && append_output(chunk,(size_t)n)) {
    if (capture_to_clipboard) explicit_bzero(chunk,(size_t)n);
    return;
  }
  if (n > 0 && capture_to_clipboard) explicit_bzero(chunk,(size_t)n);
  if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) return;
  if (n != 0 || payload) write_failed = true;
  close(channel);
  channel = -1;
  free(payload);
  payload = NULL;
}

void screenshot_poll(short events) {
  if (state != SAVING) return;
  if (capture_to_clipboard && !capture_allowed()) abort_clipboard_capture();
  if (channel >= 0 && (events & POLLOUT)) send_pixels();
  if (channel >= 0 && (events & (POLLIN|POLLHUP|POLLERR))) receive_output();
  if (channel >= 0) return;
  int status;
  pid_t done = waitpid(child,&status,WNOHANG);
  if (done == 0 || (done < 0 && errno == EINTR)) return;
  bool valid = done == child && WIFEXITED(status) && WEXITSTATUS(status) == 0 &&
               !write_failed && received && !clipboard_aborted;
  enum CaptureState outcome = FAILED;
  if (capture_to_clipboard) {
    if (valid && encoded) {
      encoded[received] = 0;
      if (received == sizeof "E\tlimit"-1 && !memcmp(encoded,"E\tlimit",received))
        outcome = CLIPBOARD_TOO_LARGE;
      else if (clipboard_files.revision == clipboard_revision && clipboard_take_image(encoded,received)) {
        encoded = NULL;
        app_document_mirror_clipboard();
        outcome = COPIED;
      }
    }
    release_encoded();
  } else {
    result[received] = 0;
    if (valid && result[0] == '/' && !memchr(result,0,received)) outcome = SAVED;
  }
  capture_result(outcome);
}

static struct ControlRect action_row(int w, enum CaptureMode mode) {
  return (struct ControlRect){12,10+mode*CAPTURE_ROW,w-24,36};
}

static struct ControlRect timer_button(int w, unsigned option) {
  const int space = w-24-(TIMER_OPTIONS-1)*6;
  int left = (int)option*space/TIMER_OPTIONS, right = ((int)option+1)*space/TIMER_OPTIONS;
  return (struct ControlRect){12+left+(int)option*6,TIMER_Y,right-left,36};
}

static struct ControlRect clipboard_button(int w) {
  int width = w >= 400 ? 142 : 110;
  return (struct ControlRect){w-width-12,FOLDER_Y,width,36};
}

static struct ControlRect folder_button(int w, bool reset) {
  int right = clipboard_button(w).x-6;
  int reset_width = *folder ? 80 : 0;
  return reset ? (struct ControlRect){right-reset_width,FOLDER_Y,reset_width,36} :
                 (struct ControlRect){12,FOLDER_Y,right-12-(reset_width ? reset_width+6 : 0),36};
}

static void choose_folder(const char *path, void *context) {
  (void)context;
  snprintf(folder,sizeof folder,"%s",path);
  desktop_invalidate();
}

static struct ControlRect result_button(int w, int h, unsigned action) {
  const int space = w-24-16;
  int index = (int)action-OPEN_IMAGE;
  int left = index*space/3, right = (index+1)*space/3;
  return (struct ControlRect){12+left+index*8,h-42,right-left,36};
}

static bool action_enabled(int action) {
  if (state == SAVING || state == COUNTDOWN || state == PENDING || state == SELECTING) return false;
  if (action >= OPEN_IMAGE) return state == SAVED;
  if (action == DEFAULT_FOLDER) return *folder;
  return action != CURRENT_WINDOW || window_focus_excluding(WIN_SCREENSHOT) != WIN_NONE;
}

static void activate(int action) {
  if (!action_enabled(action)) return;
  if (action < CAPTURE_MODES) start_capture((enum CaptureMode)action,delays[delay_option],clipboard_option);
  else if (action < CHOOSE_FOLDER) {
    focused_action = action;
    delay_option = (unsigned)(action-FIRST_TIMER);
    desktop_invalidate();
  } else if (action == CHOOSE_FOLDER) {
    clipboard_option = false;
    file_picker_open(WIN_SCREENSHOT,folder,NULL,choose_folder,NULL);
  } else if (action == DEFAULT_FOLDER) {
    folder[0] = 0;
    clipboard_option = false;
    focused_action = CHOOSE_FOLDER;
    desktop_invalidate();
  } else if (action == COPY_DESTINATION) {
    clipboard_option = !clipboard_option;
    focused_action = COPY_DESTINATION;
    desktop_invalidate();
  } else if (action == OPEN_IMAGE) files_open_image(result);
  else if (action == OPEN_LOCATION) {
    const char *slash = strrchr(result,'/');
    char folder[PATH_MAX];
    snprintf(folder,sizeof folder,"%.*s",slash == result ? 1 : (int)(slash-result),result);
    files_open_directory(folder);
  } else if (action == COPY_PATH) {
    clipboard_copy(result);
    path_copied = true;
    desktop_invalidate();
  }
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
  if (!down || !action_enabled(FULL)) return true;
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
    window_draw_loading(WIN_SCREENSHOT,tr(capture_to_clipboard ? T_screenshot_copying : T_screenshot_saving),started,w);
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
  label(14,143,tr(T_screenshot_delay),DIM,1,w-14);
  for (unsigned option = 0; option < TIMER_OPTIONS; ++option) {
    struct ControlRect r = timer_button(w,option);
    char text[56];
    if (delays[option]) snprintf(text,sizeof text,tr(T_screenshot_delay_seconds),delays[option]);
    else snprintf(text,sizeof text,"%s",tr(T_screenshot_immediate));
    if (focused_action == (int)(FIRST_TIMER+option)) {
      rounded(r.x,r.y,r.w,r.h,CONTROL_RADIUS,ACCENT);
      control_row(r.x+2,r.y+2,r.w-4,r.h-4,delay_option == option);
    } else control_row(r.x,r.y,r.w,r.h,delay_option == option);
    if (delay_option == option) linux_icon(IC_CHECK,r.x+8,r.y+10,16,ACCENT,0);
    row_label(r.x+23,r.y,r.w-46,r.h,text,INK,1,true);
  }
  struct ControlRect location = folder_button(w,false);
  control_action(location.x,location.y,location.w,IC_FOLDER,tr(T_screenshot_destination),
                 focused_action == CHOOSE_FOLDER);
  struct ControlRect clip = clipboard_button(w);
  if (focused_action == COPY_DESTINATION)
    rounded(clip.x-2,clip.y-2,clip.w+4,clip.h+4,CONTROL_RADIUS,ACCENT);
  control_action(clip.x,clip.y,clip.w,IC_COPY,tr(T_screenshot_copy_image),clipboard_option);
  label(14,FOLDER_Y+39,clipboard_option ? tr(T_screenshot_clipboard_destination) :
        *folder ? folder : "Pictures/Screenshots",DIM,1,w-14);
  if (*folder) {
    struct ControlRect reset = folder_button(w,true);
    control_action(reset.x,reset.y,reset.w,IC_RESTORE,tr(T_screenshot_destination_default),
                   focused_action == DEFAULT_FOLDER);
  }
  if (state == SAVED) {
    unsigned label_id = custom_result ? T_screenshot_saved_custom : T_screenshot_saved;
    label(14,RESULT_Y,tr(path_copied ? T_screenshot_path_copied : label_id),INK,1,w-14);
    label(14,RESULT_Y+24,strrchr(result,'/')+1,DIM,1,w-14);
    static const unsigned actions[] = {T_screenshot_open,T_files_search_locate,T_files_copy_path};
    static const enum Icon action_icons[] = {IC_OPEN,IC_FOLDER,IC_COPY};
    for (int action = OPEN_IMAGE; action < PANEL_ACTIONS; ++action) {
      struct ControlRect r = result_button(w,h,(unsigned)action);
      control_action(r.x,r.y,r.w,action_icons[action-OPEN_IMAGE],tr(actions[action-OPEN_IMAGE]),
                     focused_action == action || (focused_action < 0 && action == OPEN_IMAGE));
    }
  } else {
    unsigned message = 0;
    switch (state) {
    case COPIED: message = T_screenshot_copied; break;
    case CLIPBOARD_TOO_LARGE: message = T_screenshot_clipboard_limit; break;
    case FAILED: message = capture_to_clipboard ? T_screenshot_copy_failed : T_screenshot_failed; break;
    case WINDOW_UNAVAILABLE: message = T_screenshot_window_unavailable; break;
    default: break;
    }
    if (message) label(14,RESULT_Y,tr(message),INK,1,w-14);
  }
}

void screenshot_tap(int x, int y, int w, int h) {
  for (enum CaptureMode mode = FULL; mode < CAPTURE_MODES; ++mode)
    if (control_contains(action_row(w,mode),x,y)) {
      activate((int)mode);
      return;
    }
  for (unsigned option = 0; option < TIMER_OPTIONS; ++option)
    if (control_contains(timer_button(w,option),x,y)) { activate((int)(FIRST_TIMER+option)); return; }
  if (control_contains(folder_button(w,false),x,y)) { activate(CHOOSE_FOLDER); return; }
  if (*folder && control_contains(folder_button(w,true),x,y)) { activate(DEFAULT_FOLDER); return; }
  if (control_contains(clipboard_button(w),x,y)) { activate(COPY_DESTINATION); return; }
  if (state != SAVED) return;
  for (unsigned action = OPEN_IMAGE; action < PANEL_ACTIONS; ++action)
    if (control_contains(result_button(w,h,action),x,y)) { activate((int)action); return; }
}
