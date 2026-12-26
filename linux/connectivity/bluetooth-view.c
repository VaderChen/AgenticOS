#define _POSIX_C_SOURCE 200809L
#include "../ui/collection.h"
#include "../ui/input-text.h"
#include "bluetooth-view.h"
#include "../monitor/monitor-view.h"
#include "../shell/shell-menu.h"
#include "../ui/icons.h"
#include "strings.h"
#include "../ui/surface.h"
#include "../shell/windows.h"
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

/* 此視窗只處理平台無關的服務協議。裝置識別碼由後端產生，原樣回傳。 */
enum { IDENT = 256, LINE_BYTES = 2048, LIST_TOP = 60, ROW = 48, FOOT = 54 };
struct Device { char id[IDENT], name[256]; bool paired, connected; enum Icon icon; };
struct Snapshot {
  bool valid, present, powered, scanning;
  char name[256];
  struct Device *devices;
  size_t count, capacity;
};
enum Prompt { NO_PROMPT, CONFIRM, PIN, PASSKEY, DISPLAY_CODE, AUTHORIZE };
struct Pairing { enum Prompt kind; char token[64], id[IDENT], value[128], input[17]; bool answered; };
enum Action { NO_ACTION, TURN_ON, TURN_OFF, SCAN, STOP_SCAN, CANCEL_SEARCH, REFRESH, CHOOSE,
              BACK, PAIR, CONNECT, DISCONNECT, FORGET, CANCEL_FORGET, REMOVE, EDIT, ACCEPT, REJECT };
static struct Snapshot shown, staging;
static struct Pairing prompt;
static int channel = -1;
static pid_t child;
static bool visible, collecting, retry, unavailable, forget_confirm;
static bool scan_on_ready;
static uint64_t closed_at;
static size_t cursor, first_visible, page_rows = 1;
static struct ScrollBarInput list_scroll;
static enum Action panel_focus, prompt_focus;
static char input_line[LINE_BYTES], pending[16], detail[IDENT];
static size_t used;
static unsigned error_id;
static void forget_controls(void);
static void focus_prompt(void);
static bool request(const char *verb, const char *a, const char *b, const char *c);

static bool copy_field(char *to, size_t capacity, const char *from) {
  size_t n = strlen(from);
  if (n >= capacity) return false;
  memcpy(to, from, n + 1);
  return true;
}
/* 服務以 Unicode 字元數限制名稱，面板以位元組保存。保留完整的 UTF-8 邊界。 */
static void copy_name(char *to, size_t capacity, const char *from) {
  size_t n = strlen(from);
  if (n >= capacity) {
    n = capacity - 1;
    while (n && ((unsigned char)from[n] & 0xc0) == 0x80) --n;
  }
  memcpy(to, from, n);
  to[n] = 0;
}
static void release(struct Snapshot *s) {
  free(s->devices);
  *s = (struct Snapshot){0};
}
static void close_channel(void) {
  if (channel >= 0) close(channel);
  channel = -1;
  used = 0;
  closed_at = hal.millis();
}
static bool launch(void) {
  char *args[] = {"agenticos-bluetooth", "--ui", NULL};
  child = desktop_start_helper("/usr/local/libexec/agenticos-bluetooth", args, &channel, false);
  if (child <= 0) return false;
  ssize_t subscribed;
  do subscribed = send(channel, "watch\n", 6, MSG_NOSIGNAL); while (subscribed < 0 && errno == EINTR);
  int flags = fcntl(channel, F_GETFL);
  if (subscribed != 6 || flags < 0 || fcntl(channel, F_SETFL, flags | O_NONBLOCK) < 0) {
    close_channel();
    return false;
  }
  return true;
}
void bluetooth_open(void) {
  if (visible) return;
  visible = true;
  if (child > 0) retry = true;
  else unavailable = !launch();
}
void bluetooth_close(void) {
  visible = retry = collecting = unavailable = forget_confirm = false;
  scan_on_ready = false;
  forget_controls();
  close_channel();
  release(&shown);
  release(&staging);
  memset(&prompt, 0, sizeof prompt);
  pending[0] = detail[0] = 0;
  cursor = first_visible = error_id = 0;
  panel_focus = prompt_focus = NO_ACTION;
  list_scroll = (struct ScrollBarInput){0};
}
static bool bit(const char *s) { return !strcmp(s, "0") || !strcmp(s, "1"); }
static struct Device *device(const char *id) {
  for (size_t i = 0; i < shown.count; ++i)
    if (!strcmp(id, shown.devices[i].id)) return &shown.devices[i];
  return NULL;
}
static enum Icon device_icon(const char *type) {
  if (!strcmp(type, "keyboard")) return IC_KEYBOARD;
  if (!strcmp(type, "headset") || !strcmp(type, "speaker")) return IC_VOLUME;
  if (!strcmp(type, "computer")) return IC_DISPLAY;
  return IC_BLUETOOTH;
}
static bool put_device(struct Snapshot *s, struct Device *row, char **f) {
  if (!*f[1] || !bit(f[2]) || !bit(f[3]) || !bit(f[4])) return false;
  if (!row && s->count == s->capacity) {
    size_t space = s->capacity ? s->capacity * 2 : 16;
    if (space > SIZE_MAX / sizeof(struct Device)) return false;
    struct Device *rows = realloc(s->devices, space * sizeof *rows);
    if (!rows) return false;
    s->devices = rows;
    s->capacity = space;
  }
  if (!row) row = &s->devices[s->count++];
  if (!copy_field(row->id, sizeof row->id, f[1])) return false;
  copy_name(row->name, sizeof row->name, f[6]);
  row->paired = *f[2] == '1';
  row->connected = *f[3] == '1';
  row->icon = device_icon(f[5]);
  return true;
}
static int sort_devices(const void *a, const void *b) {
  const struct Device *left = a, *right = b;
  if (left->connected != right->connected) return right->connected - left->connected;
  if (left->paired != right->paired) return right->paired - left->paired;
  int name = strcmp(left->name, right->name);
  return name ? name : strcmp(left->id, right->id);
}
static bool cursor_visible(void) {
  return cursor >= first_visible && cursor-first_visible < page_rows;
}
static void reveal_cursor(void) {
  if (cursor < first_visible) first_visible = cursor;
  else if (!cursor_visible()) first_visible = cursor-page_rows+1;
}
struct Selection { char device[IDENT], top[IDENT]; bool was_visible; };
static struct Selection remember_selection(void) {
  struct Selection selection = {.was_visible=cursor_visible()};
  if (cursor < shown.count) copy_field(selection.device,IDENT,shown.devices[cursor].id);
  if (first_visible && first_visible < shown.count)
    copy_field(selection.top,IDENT,shown.devices[first_visible].id);
  return selection;
}
static void restore_selection(const struct Selection *selected) {
  if (shown.count > 1) qsort(shown.devices, shown.count, sizeof *shown.devices, sort_devices);
  struct Device *keep = device(selected->device);
  struct Device *top = device(selected->top);
  cursor = keep ? (size_t)(keep-shown.devices) : scroll_step(cursor,shown.count ? shown.count-1 : 0,0);
  if (top && !list_scroll.dragging) first_visible = (size_t)(top-shown.devices);
  first_visible = scroll_step(first_visible,scroll_last(shown.count,page_rows),0);
  if (selected->was_visible && !list_scroll.dragging) reveal_cursor();
  if (*detail && !device(detail)) {
    detail[0] = 0;
    forget_confirm = false;
    panel_focus = CHOOSE;
  }
}
static void commit(void) {
  struct Selection selected = remember_selection();
  release(&shown);
  shown = staging;
  staging = (struct Snapshot){0};
  collecting = false;
  restore_selection(&selected);
  if (scan_on_ready) {
    scan_on_ready = false;
    if (shown.present && shown.powered) request("scan",NULL,NULL,NULL);
  }
}
static unsigned error_message(const char *code) {
  const struct { const char *code; unsigned text; } errors[] = {
    {"unavailable",T_bt_unavailable}, {"not_ready",T_bt_off}, {"not_found",T_bt_not_found},
    {"not_supported",T_bt_not_supported}, {"not_authorized",T_bt_denied}, {"rejected",T_bt_denied},
    {"auth_failed",T_bt_auth_failed}, {"timeout",T_bt_timeout}, {"busy",T_busy}
  };
  for (size_t i = 0; i < sizeof errors / sizeof *errors; ++i)
    if (!strcmp(errors[i].code, code)) return errors[i].text;
  return T_bt_failed;
}
static enum Prompt prompt_kind(const char *kind) {
  if (!strcmp(kind, "confirm")) return CONFIRM;
  if (!strcmp(kind, "pin")) return PIN;
  if (!strcmp(kind, "passkey")) return PASSKEY;
  if (!strcmp(kind, "display")) return DISPLAY_CODE;
  if (!strcmp(kind, "authorize")) return AUTHORIZE;
  return NO_PROMPT;
}
static bool message(char *line) {
  char *f[7] = {line};
  int n = 1;
  for (char *p = line; *p; ++p) if (*p == '\t') {
    if (n >= 7) return false;
    *p = 0;
    f[n++] = p + 1;
  }
  if (!strcmp(f[0], "begin") && n == 1) {
    release(&staging);
    collecting = true;
  } else if ((collecting || shown.valid) && !strcmp(f[0], "adapter") && n == 5 && bit(f[1]) && bit(f[2]) && bit(f[3])) {
    struct Snapshot *s = collecting ? &staging : &shown;
    s->valid = true;
    s->present = *f[1] == '1';
    s->powered = *f[2] == '1';
    s->scanning = *f[3] == '1';
    copy_name(s->name, sizeof s->name, f[4]);
    if (!collecting) desktop_invalidate();
  } else if (collecting && !strcmp(f[0], "device") && n == 7) {
    return put_device(&staging,NULL,f);
  } else if (!collecting && shown.valid && ((!strcmp(f[0],"upsert") && n == 7) ||
                                              (!strcmp(f[0],"remove") && n == 2))) {
    struct Selection selected = remember_selection();
    struct Device *d = device(f[1]);
    if (n == 7) {
      if (!put_device(&shown,d,f)) return false;
    } else {
      if (!d) return true;
      *d = shown.devices[--shown.count];
    }
    restore_selection(&selected);
    desktop_invalidate();
  } else if (collecting && staging.valid && !strcmp(f[0], "end") && n == 1) {
    commit();
    desktop_invalidate();
  } else if (!strcmp(f[0], "prompt") && n == 5) {
    enum Prompt kind = prompt_kind(f[2]);
    bool changed = kind != prompt.kind || strcmp(prompt.token, f[1]) || strcmp(prompt.id, f[3]);
    if (!kind || !*f[1] || !copy_field(prompt.token, sizeof prompt.token, f[1]) ||
        !copy_field(prompt.id, sizeof prompt.id, f[3]) ||
        !copy_field(prompt.value, sizeof prompt.value, f[4])) return false;
    prompt.kind = kind;
    if (changed) {
      prompt.answered = false;
      memset(prompt.input,0,sizeof prompt.input);
      list_scroll.dragging = false;
      focus_prompt();
    }
    if (changed && window_focus() != WIN_BLUETOOTH) linux_open_panel(WIN_BLUETOOTH);
    desktop_invalidate();
  } else if (!strcmp(f[0], "clear") && n == 1) {
    memset(&prompt, 0, sizeof prompt);
    prompt_focus = NO_ACTION;
    desktop_invalidate();
  } else if (!strcmp(f[0], "result") && n == 4) {
    if (!strcmp(f[1], "watch")) return true;  /* 舊版服務仍提供完整快照。 */
    bool failed = strcmp(f[2], "ok") != 0;
    if (!strcmp(pending, f[1])) pending[0] = 0;
    if (failed && !strcmp(f[1], "reply")) {
      prompt.answered = false;
      focus_prompt();
    }
    error_id = failed && strcmp(f[3], "canceled") ? error_message(f[3]) : 0;
    desktop_invalidate();
  } else return false;
  return true;
}
static void lost(void) {
  bluetooth_close();
  visible = unavailable = true;
  desktop_invalidate();
}
void bluetooth_poll(void) {
  if (scroll_bar_tick(&list_scroll,hal.millis())) desktop_invalidate();
  if (channel >= 0) {
    /* 每輪限制讀取量，以免持續搜尋時佔住繪圖執行緒。 */
    for (int i = 0; i < 8; ++i) {
      char buf[4096];
      ssize_t n = recv(channel, buf, sizeof buf, 0);
      if (n < 0 && errno == EINTR) continue;
      if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
      if (n <= 0) { lost(); break; }
      for (ssize_t j = 0; j < n; ++j) {
        if (buf[j] == '\n') {
          input_line[used] = 0;
          used = 0;
          if (!message(input_line)) { lost(); break; }
        } else if (!buf[j] || used + 1 >= sizeof input_line) { lost(); break; }
        else input_line[used++] = buf[j];
      }
      if (channel < 0) break;
    }
  }
  if (channel < 0 && child > 0) {
    pid_t done = waitpid(child, NULL, WNOHANG);
    if (done > 0 || (done < 0 && errno != EINTR)) {
      child = 0;
      if (visible && retry) {
        retry = false;
        unavailable = !launch();
        desktop_invalidate();
      }
    } else if (hal.millis() - closed_at > 3000) kill(child, SIGKILL);
  }
}
enum BluetoothIndicator bluetooth_indicator(void) {
  if (!shown.valid) return BT_UNKNOWN;
  if (!shown.present || !shown.powered) return BT_OFF;
  for (size_t i = 0; i < shown.count; ++i) if (shown.devices[i].connected) return BT_CONNECTED;
  return shown.scanning ? BT_SEARCHING : BT_ON;
}

static bool request(const char *verb, const char *a, const char *b, const char *c) {
  if (channel < 0 || (*pending && strcmp(verb, "reply"))) return false;
  char packet[512];
  int n = snprintf(packet, sizeof packet, "%s%s%s%s%s%s%s\n", verb, a?"\t":"", a?a:"",
                   b?"\t":"", b?b:"", c?"\t":"", c?c:"");
  if (n <= 0 || n >= (int)sizeof packet) return false;
  ssize_t sent;
  do sent = send(channel, packet, (size_t)n, MSG_NOSIGNAL); while (sent < 0 && errno == EINTR);
  if (sent != n) {
    /* 部分傳送時關閉通道，避免與下一條命令拼接。 */
    if (sent < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
      error_id = T_busy;
      desktop_invalidate();
    } else lost();
    return false;
  }
  if (strcmp(verb, "reply")) copy_field(pending, sizeof pending, verb);
  error_id = 0;
  desktop_invalidate();
  return true;
}
static bool prompt_has_input(void) {
  return !prompt.answered && (prompt.kind == PIN || prompt.kind == PASSKEY);
}
bool bluetooth_editing(void) { return prompt_has_input() && prompt_focus == EDIT; }
const char *bluetooth_caption(void) {
  return *prompt.input ? prompt.input : tr(prompt.kind == PIN ? T_bt_pin : T_bt_passkey);
}
void bluetooth_character(char c) {
  if (!bluetooth_editing()) return;
  size_t n = strlen(prompt.input);
  if (c == '\b' && n) prompt.input[n - 1] = 0;
  else if (n < sizeof prompt.input - 1 && c >= 32 && c < 127 &&
           (prompt.kind == PIN || (n < 6 && c >= '0' && c <= '9'))) {
    prompt.input[n] = c;
    prompt.input[n + 1] = 0;
  }
  desktop_invalidate();
}
static bool can_accept(void) {
  if (!prompt.kind || prompt.kind == DISPLAY_CODE || prompt.answered) return false;
  if (prompt.kind == PASSKEY) return strlen(prompt.input) == 6;
  return prompt.kind != PIN || *prompt.input;
}
static void focus_prompt(void) {
  prompt_focus = prompt_has_input() ? EDIT : REJECT;
  input_caret_reset();
}
bool bluetooth_submit(void) {
  if (!can_accept()) return false;
  const char *value = prompt_has_input() ? prompt.input : NULL;
  if (!request("reply", prompt.token, "accept", value)) return false;
  prompt.answered = true;
  memset(prompt.input, 0, sizeof prompt.input);
  return true;
}
static void reject(void) {
  if (prompt.kind && !prompt.answered && request("reply", prompt.token, "reject", NULL)) {
    prompt.answered = true;
    memset(prompt.input, 0, sizeof prompt.input);
  }
}

static enum Action link_action(const struct Device *d) {
  return d->connected ? DISCONNECT : d->paired ? CONNECT : PAIR;
}
struct ActionList {
  const struct Device *device;
  enum Action items[4], fallback;
  size_t count;
};
static struct ActionList panel_actions(void) {
  struct ActionList list = {0};
  if (prompt.kind) {
    if (!prompt.answered) {
      if (prompt_has_input()) list.items[list.count++] = EDIT;
      list.items[list.count++] = REJECT;
      if (can_accept()) list.items[list.count++] = ACCEPT;
      list.fallback = list.items[0];
    }
    return list;
  }
  list.device = *detail ? device(detail) : NULL;
  if (list.device) {
    list.items[list.count++] = list.fallback = forget_confirm ? CANCEL_FORGET : BACK;
    if (!*pending) {
      if (forget_confirm) {
        if (list.device->paired) list.items[list.count++] = REMOVE;
      } else {
        if (shown.powered) list.items[list.count++] = link_action(list.device);
        if (list.device->paired) list.items[list.count++] = FORGET;
      }
    }
    return list;
  }
  if (!shown.valid && !unavailable) {
    list.items[list.count++] = list.fallback = scan_on_ready ? CANCEL_SEARCH : SCAN;
    return list;
  }
  if (unavailable || !shown.present) {
    list.items[list.count++] = list.fallback = REFRESH;
    return list;
  }
  if (!*pending) {
    list.items[list.count++] = list.fallback = shown.powered ? TURN_OFF : TURN_ON;
    if (shown.powered) list.items[list.count++] = list.fallback = shown.scanning ? STOP_SCAN : SCAN;
    list.items[list.count++] = REFRESH;
  }
  if (shown.powered && shown.count) list.items[list.count++] = list.fallback = CHOOSE;
  return list;
}
static bool has_action(struct ActionList list,enum Action action) {
  for (size_t i=0; i<list.count; ++i) if (list.items[i] == action) return true;
  return false;
}
static enum Action active_action(struct ActionList list) {
  enum Action focus = prompt.kind ? prompt_focus : panel_focus;
  return has_action(list,focus) ? focus : list.fallback;
}
static struct ListView device_list(int w,int h) {
  return list_view((struct ControlRect){12,LIST_TOP,w-42,h-LIST_TOP-FOOT},ROW);
}
static struct ScrollBar device_bar(int w,int h) {
  struct ListView list = device_list(w,h);
  size_t count = !prompt.kind && !*detail && shown.powered ? shown.count : 0;
  return scroll_bar((struct ControlRect){w-28,LIST_TOP,16,list.area.h},count,
                    (size_t)list.rows,first_visible);
}
void bluetooth_scroll(int x,int y,int w,int h,int lines) {
  struct ScrollBar bar = device_bar(w,h);
  if (!bar.last || !lines || !control_contains((struct ControlRect){12,LIST_TOP,w-24,bar.track.h},x,y)) return;
  first_visible = scroll_step(first_visible,bar.last,lines);
  scroll_bar_show(&list_scroll,hal.millis());
  desktop_invalidate();
}
void bluetooth_hover(int x,int y,int w,int h) {
  if (scroll_bar_hover(device_bar(w,h),&list_scroll,x,y,hal.millis())) desktop_invalidate();
}
bool bluetooth_motion(int y,bool down,int w,int h) {
  if (!list_scroll.dragging) return false;
  struct ScrollBar bar = device_bar(w,h);
  bool dragging = down && bar.last;
  if (scroll_bar_motion(bar,&list_scroll,y,dragging,hal.millis(),&first_visible) || !dragging)
    desktop_invalidate();
  return true;
}

struct Control { int x,y,w,h; enum Action action; char target[IDENT]; };
/* 觸控依據最近一次送到面板的按鈕與裝置 ID，搜尋清單重新排序時仍選中原裝置。 */
static struct Control *controls;
static size_t control_count, control_capacity;
static void control(enum Action action, int x, int y, int w, int h, const char *target) {
  if (control_count == control_capacity) {
    size_t cap = control_capacity ? control_capacity * 2 : 16;
    struct Control *p = realloc(controls, cap * sizeof *p);
    if (!p) return;
    controls = p;
    control_capacity = cap;
  }
  struct Control *c = &controls[control_count++];
  *c = (struct Control){.action=action,.x=x,.y=y,.w=w,.h=h};
  if (target) copy_field(c->target, sizeof c->target, target);
}
static void forget_controls(void) {
  free(controls);
  controls = NULL;
  control_count = control_capacity = 0;
}
static void draw_button(enum Action action,enum Action focus,int x,int y,enum Icon icon,
                        unsigned title,bool primary,const char *target) {
  struct ControlRect box = {x,y,154,36};
  if (action == focus) control_focus_outline(box);
  control_action(box.x,box.y,box.w,icon,tr(title),primary);
  control(action,box.x,box.y,box.w,box.h,target);
}
static void draw_shortcut(enum Action action,enum Action focus,int x,int y,enum Icon icon,unsigned title,
                          bool selected,const char *target) {
  struct ControlRect box = {x,y,40,36};
  if (action == focus) control_focus_outline(box);
  control_icon_action(box,icon,title,selected);
  control(action,box.x,box.y,box.w,box.h,target);
}
static const char *device_name(const struct Device *d) {
  return d && *d->name ? d->name : tr(T_unknown);
}
static unsigned operation_status(void) {
  if (error_id) return error_id;
  if (!strcmp(pending, "pair")) return T_bt_pairing;
  if (!strcmp(pending, "connect")) return T_wifi_joining;
  if (!strcmp(pending, "disconnect")) return T_bt_disconnecting;
  if (*pending) return T_working;
  return shown.scanning ? T_bt_searching : 0;
}
static void draw_prompt(int w,struct ActionList list,enum Action focus) {
  const struct Device *d = device(prompt.id);
  const unsigned titles[] = {0, T_bt_compare, T_bt_pin, T_bt_passkey, T_bt_display, T_bt_authorize};
  label(18, 16, device_name(d), INK, 2, w - 16);
  int y = wrap(18, 60, w - 18, tr(titles[prompt.kind]), 0, 200, DIM) + 10;
  if (has_action(list,EDIT)) {
    bool focused = focus == EDIT;
    control_field(18, y, w-36, 44, focused);
    input_draw_line(30,y+14,w-28,bluetooth_caption(),NULL,focused);
    control(EDIT,18,y,w-36,44,prompt.token);
    y += 62;
  } else if (*prompt.value) {
    label(18,y,prompt.value,ACCENT,2,w-18);
    y += 48;
  }
  if (has_action(list,REJECT))
    draw_button(REJECT,focus,18,y,IC_CLOSE,T_bt_reject,false,prompt.token);
  if (has_action(list,ACCEPT))
    draw_button(ACCEPT,focus,180,y,IC_CHECK,T_bt_accept,true,prompt.token);
}
static void draw_detail(int w,struct ActionList list,enum Action focus) {
  const struct Device *d = list.device;
  if (!forget_confirm) draw_shortcut(BACK,focus,14,12,IC_BACK,T_back,false,NULL);
  linux_icon(d->icon,18,70,32,ACCENT,80);
  label(66,75,device_name(d),INK,2,w-16);
  label(20,118,tr(d->connected ? T_connected : d->paired ? T_bt_paired : T_bt_nearby),DIM,1,w-16);
  if (forget_confirm) {
    int y = wrap(20,162,w-20,tr(T_bt_forget_confirm),0,280,INK) + 10;
    draw_button(CANCEL_FORGET,focus,18,y,IC_CLOSE,T_cancel_action,false,d->id);
    if (has_action(list,REMOVE)) draw_button(REMOVE,focus,180,y,IC_DELETE,T_bt_forget,true,d->id);
    return;
  }
  enum Action action = link_action(d);
  if (has_action(list,action)) {
    enum Icon icon = action == DISCONNECT ? IC_CLOSE : action == CONNECT ? IC_LINK : IC_BLUETOOTH;
    unsigned title = action == DISCONNECT ? T_bt_disconnect : action == CONNECT ? T_connect : T_bt_pair;
    draw_shortcut(action,focus,18,162,icon,title,action != DISCONNECT,d->id);
  }
  if (has_action(list,FORGET))
    draw_shortcut(FORGET,focus,shown.powered ? 66 : 18,162,IC_DELETE,T_bt_forget,false,d->id);
}
void bluetooth_draw(int w, int h) {
  control_count = 0;
  struct ActionList actions = panel_actions();
  enum Action focus = window_focus() == WIN_BLUETOOTH ? active_action(actions) : NO_ACTION;
  bool loading = !shown.valid && !unavailable;
  if ((loading || scan_on_ready || shown.scanning || *pending) && !prompt.kind) {
    int x = *detail || *pending ? w-38 : 114;
    linux_activity(x, 19, ACCENT);
  }
  if (prompt.kind) {
    draw_prompt(w,actions,focus);
    if (prompt.answered) linux_activity(w - 42, 16, ACCENT);
    if (error_id) label(16,h-28,tr(error_id),DANGER_INK,1,w-16);
    return;
  }
  if (error_id || *pending) {
    unsigned text = operation_status();
    label(16,h-28,tr(text),error_id ? DANGER_INK : DIM,1,w-16);
  }
  if (actions.device) { draw_detail(w,actions,focus); return; }
  struct ListView list = device_list(w,h);
  size_t rows = list.rows > 0 ? (size_t)list.rows : 1;
  bool reveal = page_rows != rows && cursor_visible();
  page_rows = rows;
  first_visible = scroll_step(first_visible,scroll_last(shown.count,page_rows),0);
  if (reveal) reveal_cursor();
  if (!shown.valid && !unavailable) {
    draw_shortcut(scan_on_ready ? CANCEL_SEARCH : SCAN,focus,62,12,
                  scan_on_ready ? IC_CLOSE : IC_SEARCH,
                  scan_on_ready ? T_cancel_action : T_bt_scan,scan_on_ready,NULL);
    label(18,LIST_TOP+10,tr(scan_on_ready?T_bt_scan_queued:T_bt_starting),DIM,1,w-16);
    return;
  }
  if (unavailable || !shown.present) {
    draw_shortcut(REFRESH,focus,w-54,12,IC_RELOAD,T_hardware_refresh,false,NULL);
    label(18,22,tr(unavailable?T_bt_unavailable:T_bt_no_adapter),DIM,1,w-62);
    return;
  }
  if (!*pending) {
    enum Action power = shown.powered ? TURN_OFF : TURN_ON;
    struct ControlRect toggle = {14,12,40,36};
    control_switch(toggle,shown.powered,focus == power);
    control_hint(toggle,shown.powered ? T_bt_turn_off : T_bt_turn_on);
    control(power,toggle.x,toggle.y,toggle.w,toggle.h,NULL);
    if (shown.powered)
      draw_shortcut(shown.scanning ? STOP_SCAN : SCAN,focus,62,12,
                    shown.scanning ? IC_CLOSE : IC_SEARCH,
                    shown.scanning ? T_bt_stop_scan : T_bt_scan,shown.scanning,NULL);
    draw_shortcut(REFRESH,focus,w-54,12,IC_RELOAD,T_hardware_refresh,false,NULL);
  } else label(16,22,shown.name,INK,1,w-46);
  if (!shown.powered) {
    label(18,LIST_TOP+10,tr(T_bt_off),DIM,1,w-16);
    return;
  }
  if (!shown.count) {
    wrap(18,LIST_TOP+10,w-16,tr(shown.scanning?T_bt_searching:T_bt_empty),0,h-FOOT,DIM);
    return;
  }
  for (size_t i = first_visible; i < shown.count && i-first_visible < (size_t)list.rows; ++i) {
    const struct Device *row = &shown.devices[i];
    struct ControlRect box = list_view_row(list,(int)(i-first_visible));
    box.h -= 4;
    int y = box.y;
    if (i == cursor) {
      if (focus == CHOOSE) control_focus_outline(box);
      control_row(box.x,box.y,box.w,box.h,true);
    } else control_card(box.x,box.y,box.w,box.h);
    linux_icon(row->icon,24,y+9,24,ACCENT,80);
    label(62,y+13,device_name(row),INK,1,w-270);
    label(w-258,y+13,tr(row->connected?T_connected:row->paired?T_bt_paired:T_bt_nearby),DIM,1,w-150);
    control_details(box,tr(T_card_details));
    control(CHOOSE,box.x,box.y,box.w,box.h,row->id);
  }
  scroll_bar_draw(device_bar(w,h),&list_scroll);
  if (!error_id && !*pending && shown.scanning)
    label(18,h-31,tr(T_bt_searching),DIM,1,w-12);
}
static void refresh_devices(void) {
  if (prompt.kind || *pending || (!shown.valid && !unavailable)) return;
  if (channel >= 0) request("refresh",NULL,NULL,NULL);
  else { bluetooth_close(); bluetooth_open(); desktop_invalidate(); }
}
static bool act(struct ActionList list,enum Action action,const char *id) {
  if (!has_action(list,action)) return false;
  if (prompt.kind) {
    if (strcmp(prompt.token, id)) return false;
    if (action == REJECT) reject();
    if (action == ACCEPT) bluetooth_submit();
    if (action != EDIT) return false;
    prompt_focus = EDIT;
    input_caret_reset();
    desktop_invalidate();
    return true;
  }
  const struct Device *d = list.device;
  /* 點擊仍用畫面送出時的 ID。服務更新後，不會對其他裝置執行舊按鈕的動作。 */
  if (d && action != BACK && strcmp(d->id,id)) return false;
  panel_focus = action;
  switch (action) {
  case CHOOSE:
    d = device(id);
    if (!d) return false;
    copy_field(detail,sizeof detail,d->id);
    cursor = (size_t)(d-shown.devices);
    panel_focus = shown.powered ? link_action(d) : BACK;
    error_id = 0;
    break;
  case BACK:
    detail[0] = 0;
    panel_focus = CHOOSE;
    reveal_cursor();
    error_id = 0;
    break;
  case CANCEL_FORGET:
    forget_confirm = false;
    panel_focus = FORGET;
    error_id = 0;
    break;
  case REFRESH: refresh_devices(); break;
  case TURN_ON: case TURN_OFF:
    request("power",action == TURN_ON ? "on" : "off",NULL,NULL);
    break;
  case SCAN: case STOP_SCAN: case CANCEL_SEARCH:
    if (!shown.valid) scan_on_ready = action == SCAN;
    else request(action == SCAN ? "scan" : "stop",NULL,NULL,NULL);
    break;
  case PAIR: case CONNECT: case DISCONNECT:
    request(action == PAIR ? "pair" : action == CONNECT ? "connect" : "disconnect",d->id,NULL,NULL);
    break;
  case FORGET:
    forget_confirm = true;
    panel_focus = CANCEL_FORGET;
    break;
  case REMOVE:
    if (request("forget",d->id,NULL,NULL)) {
      forget_confirm = false;
      panel_focus = BACK;
    }
    break;
  default: break;
  }
  desktop_invalidate();
  return false;
}
static const struct Control *hit_control(int x, int y) {
  for (size_t i = 0; i < control_count; ++i) {
    const struct Control *c = &controls[i];
    if (x >= c->x && x < c->x+c->w && y >= c->y && y < c->y+c->h)
      return c;
  }
  return NULL;
}
bool bluetooth_focus_input(int x,int y) {
  const struct Control *c = hit_control(x, y);
  return c && c->action == EDIT && act(panel_actions(),EDIT,c->target);
}
bool bluetooth_tap(int x,int y,int w,int h) {
  if (scroll_bar_press(device_bar(w,h),&list_scroll,x,y,hal.millis(),&first_visible)) {
    desktop_invalidate();
    return false;
  }
  const struct Control *c = hit_control(x, y);
  return c && act(panel_actions(),c->action,c->target);
}
static void move_focus(struct ActionList list,enum Action focus,bool reverse) {
  for (size_t i=0; i<list.count; ++i) {
    if (list.items[i] != focus) continue;
    enum Action next = list.items[(i+(reverse ? list.count-1 : 1))%list.count];
    if (prompt.kind) {
      prompt_focus = next;
      input_caret_reset();
    } else {
      panel_focus = next;
      if (next == CHOOSE) reveal_cursor();
    }
    desktop_invalidate();
    return;
  }
}
static void move_cursor(unsigned key) {
  if (key == KEY_HOME) cursor = 0;
  else if (key == KEY_END) cursor = shown.count-1;
  else {
    int step = key == KEY_UP || key == KEY_DOWN ? 1 : (int)page_rows;
    cursor = scroll_step(cursor,shown.count-1,key == KEY_UP || key == KEY_PAGEUP ? -step : step);
  }
  panel_focus = CHOOSE;
  reveal_cursor();
  scroll_bar_show(&list_scroll,hal.millis());
  desktop_invalidate();
}
bool bluetooth_key(unsigned key,bool down,bool shift) {
  if (!down) return true;
  struct ActionList list = panel_actions();
  enum Action focus = active_action(list);
  if (key == KEY_ESCAPE) {
    if (prompt.kind) reject();
    else if (list.device) act(list,forget_confirm ? CANCEL_FORGET : BACK,detail);
    else window_close(WIN_BLUETOOTH);
  } else if (key == KEY_TAB) {
    move_focus(list,focus,shift);
  } else if (key == KEY_ENTER || key == KEY_KP_ENTER || (key == KEY_SPACE && focus != EDIT)) {
    if (focus == EDIT) bluetooth_submit();
    else if (focus == CHOOSE && !cursor_visible()) {
      reveal_cursor();
      desktop_invalidate();
    } else {
      const char *id = prompt.kind ? prompt.token : list.device ? detail :
                       focus == CHOOSE ? shown.devices[cursor].id : "";
      act(list,focus,id);
    }
  } else if (key == KEY_F5) {
    refresh_devices();
  } else if (key == KEY_DELETE && list.device) {
    act(list,FORGET,detail);
  } else if (has_action(list,CHOOSE) &&
             (key == KEY_UP || key == KEY_DOWN || key == KEY_HOME || key == KEY_END ||
              key == KEY_PAGEUP || key == KEY_PAGEDOWN)) {
    move_cursor(key);
  } else if (focus == EDIT) {
    static const char keypad[] = {[KEY_KP_0]='0',[KEY_KP_1]='1',[KEY_KP_2]='2',[KEY_KP_3]='3',
      [KEY_KP_4]='4',[KEY_KP_5]='5',[KEY_KP_6]='6',[KEY_KP_7]='7',[KEY_KP_8]='8',[KEY_KP_9]='9'};
    char c = key < sizeof keypad && keypad[key] ? keypad[key] : text_key(key,shift);
    if (c) bluetooth_character(c);
  }
  return true;
}
