#define _POSIX_C_SOURCE 200809L
#include "controls.h"
#include "input-text.h"
#include "bluetooth-view.h"
#include "monitor-view.h"
#include "shell-menu.h"
#include "icons.h"
#include "strings.h"
#include "surface.h"
#include "windows.h"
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
static struct Snapshot shown, staging;
static struct Pairing prompt;
static int channel = -1;
static pid_t child;
static bool visible, collecting, retry, unavailable, forget_confirm;
static bool scan_on_ready;
static uint64_t closed_at;
static size_t cursor, page_rows = 1;
static char input_line[LINE_BYTES], pending[16], detail[IDENT];
static size_t used;
static unsigned error_id;
static void forget_controls(void);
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
  cursor = error_id = 0;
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
static void remember_selection(char selected[IDENT]) {
  selected[0] = 0;
  if (cursor < shown.count) copy_field(selected, IDENT, shown.devices[cursor].id);
}
static void restore_selection(const char *selected) {
  if (shown.count > 1) qsort(shown.devices, shown.count, sizeof *shown.devices, sort_devices);
  struct Device *keep = device(selected);
  cursor = keep ? (size_t)(keep - shown.devices) : 0;
  if (!device(detail)) { detail[0] = 0; forget_confirm = false; }
}
static void commit(void) {
  char selected[IDENT];
  remember_selection(selected);
  release(&shown);
  shown = staging;
  staging = (struct Snapshot){0};
  collecting = false;
  restore_selection(selected);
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
    char selected[IDENT];
    remember_selection(selected);
    struct Device *d = device(f[1]);
    if (n == 7) {
      if (!put_device(&shown,d,f)) return false;
    } else {
      if (!d) return true;
      *d = shown.devices[--shown.count];
    }
    restore_selection(selected);
    desktop_invalidate();
  } else if (collecting && staging.valid && !strcmp(f[0], "end") && n == 1) {
    commit();
    desktop_invalidate();
  } else if (!strcmp(f[0], "prompt") && n == 5) {
    enum Prompt kind = prompt_kind(f[2]);
    bool changed = kind != prompt.kind || strcmp(prompt.token, f[1]) || strcmp(prompt.id, f[3]);
    if (changed) memset(&prompt, 0, sizeof prompt);
    if (!kind || !*f[1] || !copy_field(prompt.token, sizeof prompt.token, f[1]) ||
        !copy_field(prompt.id, sizeof prompt.id, f[3]) ||
        !copy_field(prompt.value, sizeof prompt.value, f[4])) return false;
    prompt.kind = kind;
    if (changed && window_focus() != WIN_BLUETOOTH) linux_open_panel(WIN_BLUETOOTH);
    desktop_invalidate();
  } else if (!strcmp(f[0], "clear") && n == 1) {
    memset(&prompt, 0, sizeof prompt);
    desktop_invalidate();
  } else if (!strcmp(f[0], "result") && n == 4) {
    if (!strcmp(f[1], "watch")) return true;  /* 舊版服務仍提供完整快照。 */
    bool failed = strcmp(f[2], "ok") != 0;
    if (!strcmp(pending, f[1])) pending[0] = 0;
    if (failed && !strcmp(f[1], "reply")) prompt.answered = false;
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
bool bluetooth_editing(void) {
  return !prompt.answered && (prompt.kind == PIN || prompt.kind == PASSKEY);
}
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
bool bluetooth_submit(void) {
  if (!can_accept()) return false;
  const char *value = bluetooth_editing() ? prompt.input : NULL;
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

enum Action { TURN_ON, TURN_OFF, SCAN, STOP_SCAN, CANCEL_SEARCH, REFRESH, CHOOSE, BACK, PAIR, CONNECT, DISCONNECT, FORGET, REMOVE,
              EDIT, ACCEPT, REJECT, PREV, NEXT };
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
static void draw_button(enum Action action, int x, int y, int w, unsigned text,
                        bool primary, const char *target) {
  button(x, y, w, tr(text), primary);
  control(action, x, y-2, w, 38, target);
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
static void draw_prompt(int w) {
  const struct Device *d = device(prompt.id);
  const unsigned titles[] = {0, T_bt_compare, T_bt_pin, T_bt_passkey, T_bt_display, T_bt_authorize};
  label(18, 16, device_name(d), INK, 2, w - 16);
  int y = wrap(18, 60, w - 18, tr(titles[prompt.kind]), 0, 200, DIM) + 10;
  if (bluetooth_editing()) {
    control_field(18, y, w-36, 44, true);
    label(30,y+14,bluetooth_caption(),INK,1,w-28);
    if (window_focus() == WIN_BLUETOOTH)
      input_caret(30, w-28, y+9, 24, bluetooth_caption());
    control(EDIT,18,y,w-36,44,prompt.token);
    y += 62;
  } else if (*prompt.value) {
    label(18,y,prompt.value,ACCENT,2,w-18);
    y += 48;
  }
  if (!prompt.answered) {
    draw_button(REJECT,18,y,112,T_bt_reject,false,prompt.token);
    if (can_accept()) draw_button(ACCEPT,140,y,112,T_bt_accept,true,prompt.token);
  }
}
static void draw_detail(const struct Device *d, int w) {
  draw_button(BACK,14,12,92,T_back,false,NULL);
  linux_icon(d->icon,18,70,32,ACCENT,80);
  label(66,75,device_name(d),INK,2,w-16);
  label(20,118,tr(d->connected ? T_connected : d->paired ? T_bt_paired : T_bt_nearby),DIM,1,w-16);
  if (*pending) return;
  if (forget_confirm) {
    int y = wrap(20,162,w-20,tr(T_bt_forget_confirm),0,280,INK) + 10;
    draw_button(BACK,18,y,112,T_cancel_action,false,NULL);
    draw_button(REMOVE,140,y,136,T_bt_forget,true,d->id);
    return;
  }
  if (shown.powered)
    draw_button(d->connected ? DISCONNECT : d->paired ? CONNECT : PAIR,18,162,128,d->connected ? T_bt_disconnect : d->paired ? T_connect : T_bt_pair,true,d->id);
  if (d->paired)
    draw_button(FORGET,shown.powered?160:18,162,144,T_bt_forget,false,d->id);
}
void bluetooth_draw(int w, int h) {
  control_count = 0;
  bool loading = !shown.valid && !unavailable;
  if ((loading || scan_on_ready || shown.scanning || *pending) && !prompt.kind) {
    /* 與搜尋、停止和重新整理按鈕保留各自的觸控區。 */
    int x = *detail || w < 420 ? w - 38 : 280;
    linux_activity(x, 19, ACCENT);
  }
  if (prompt.kind) {
    draw_prompt(w);
    if (prompt.answered) linux_activity(w - 42, 16, ACCENT);
    if (error_id) label(16,h-28,tr(error_id),0x9e392f,1,w-16);
    return;
  }
  if (error_id || *pending) {
    unsigned text = operation_status();
    label(16,h-28,tr(text),error_id ? 0x9e392f : DIM,1,w-16);
  }
  struct Device *d = device(detail);
  if (d) { draw_detail(d,w); return; }
  page_rows = h > LIST_TOP + FOOT + ROW ? (size_t)((h-LIST_TOP-FOOT)/ROW) : 1;
  if (!shown.valid && !unavailable) {
    draw_button(scan_on_ready?CANCEL_SEARCH:SCAN,138,12,134,
                scan_on_ready?T_cancel_action:T_bt_scan,true,NULL);
    label(18,LIST_TOP+10,tr(scan_on_ready?T_bt_scan_queued:T_bt_starting),DIM,1,w-16);
    return;
  }
  if (unavailable || !shown.present) {
    draw_button(REFRESH,w-108,12,94,T_hardware_refresh,false,NULL);
    label(18,22,tr(unavailable?T_bt_unavailable:T_bt_no_adapter),DIM,1,w-118);
    return;
  }
  if (!*pending) {
    draw_button(shown.powered?TURN_OFF:TURN_ON,14,12,114,shown.powered?T_bt_turn_off:T_bt_turn_on,false,NULL);
    if (shown.powered) draw_button(shown.scanning?STOP_SCAN:SCAN,138,12,134,shown.scanning?T_bt_stop_scan:T_bt_scan,true,NULL);
    draw_button(REFRESH,w-108,12,94,T_hardware_refresh,false,NULL);
  } else label(16,22,shown.name,INK,1,w-16);
  if (!shown.powered) {
    label(18,LIST_TOP+10,tr(T_bt_off),DIM,1,w-16);
    return;
  }
  if (!shown.count) {
    wrap(18,LIST_TOP+10,w-16,tr(shown.scanning?T_bt_searching:T_bt_empty),0,h-FOOT,DIM);
    return;
  }
  size_t first = cursor / page_rows * page_rows;
  for (size_t i = first; i < shown.count && i < first + page_rows; ++i) {
    const struct Device *row = &shown.devices[i];
    int y = LIST_TOP + (int)(i-first)*ROW;
    if (i == cursor) control_row(12, y, w-24, ROW-4, true);
    else control_card(12, y, w-24, ROW-4);
    linux_icon(row->icon,24,y+9,24,ACCENT,80);
    label(62,y+13,device_name(row),INK,1,w-270);
    label(w-258,y+13,tr(row->connected?T_connected:row->paired?T_bt_paired:T_bt_nearby),DIM,1,w-150);
    control_details((struct ControlRect){12,y,w-24,ROW-4}, tr(T_card_details));
    control(CHOOSE,12,y,w-24,ROW-4,row->id);
  }
  if (!error_id && !*pending) {
    if (shown.scanning) label(18,h-31,tr(T_bt_searching),DIM,1,w-220);
    if (first) draw_button(PREV,w-206,h-43,92,T_previous,false,NULL);
    if (first+page_rows < shown.count) draw_button(NEXT,w-104,h-43,92,T_next,false,NULL);
  }
}
static bool act(enum Action action, const char *id) {
  if (prompt.kind) {
    if (strcmp(prompt.token, id)) return false;
    if (action == REJECT) reject();
    if (action == ACCEPT) bluetooth_submit();
    return action == EDIT && bluetooth_editing();
  }
  struct Device *d = device(id);
  if (action == CHOOSE && d) {
    copy_field(detail,sizeof detail,d->id);
    cursor = (size_t)(d - shown.devices);
    forget_confirm = false;
    error_id = 0;
  } else if (action == BACK) {
    if (forget_confirm) forget_confirm = false;
    else detail[0] = 0;
    error_id = 0;
  } else if (!unavailable && !shown.valid && (action == SCAN || action == CANCEL_SEARCH)) {
    scan_on_ready = action == SCAN;
  } else if (action == NEXT && cursor/page_rows+1 < (shown.count+page_rows-1)/page_rows)
    cursor = (cursor/page_rows+1)*page_rows;
  else if (action == PREV && cursor>=page_rows) cursor = (cursor/page_rows-1)*page_rows;
  else if (action == REFRESH) {
    if (!shown.valid && !unavailable) return false;
    if (channel >= 0) request("refresh",NULL,NULL,NULL);
    else { bluetooth_close(); bluetooth_open(); }
  } else if (!*pending && shown.present &&
             ((action == TURN_ON && !shown.powered) || (action == TURN_OFF && shown.powered)))
    request("power",action == TURN_ON ? "on" : "off",NULL,NULL);
  else if (!*pending && shown.powered &&
           ((action == SCAN && !shown.scanning) || (action == STOP_SCAN && shown.scanning)))
    request(action == SCAN ? "scan" : "stop",NULL,NULL,NULL);
  else if (!*pending && d && !strcmp(d->id, detail)) {
    if (!forget_confirm && shown.powered &&
        ((action == PAIR && !d->paired && !d->connected) ||
         (action == CONNECT && d->paired && !d->connected) ||
         (action == DISCONNECT && d->connected)))
      request(action == PAIR ? "pair" : action == CONNECT ? "connect" : "disconnect",d->id,NULL,NULL);
    else if (action == FORGET && d->paired) forget_confirm = true;
    else if (action == REMOVE && d->paired && forget_confirm && request("forget",d->id,NULL,NULL))
      forget_confirm = false;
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
bool bluetooth_input_hit(int x, int y) {
  const struct Control *c = hit_control(x, y);
  return bluetooth_editing() && c && c->action == EDIT;
}
bool bluetooth_tap(int x, int y) {
  const struct Control *c = hit_control(x, y);
  return c && act(c->action, c->target);
}
bool bluetooth_key(unsigned key, bool down) {
  if (!down) return true;
  if (prompt.kind) {
    if (key == KEY_ESCAPE) reject();
    else if (key == KEY_ENTER || key == KEY_KP_ENTER) bluetooth_submit();
    return true;
  }
  if (key == KEY_ESCAPE) {
    if (detail[0]) act(BACK,""); else window_close(WIN_BLUETOOTH);
  } else if (key == KEY_F5) act(REFRESH,"");
  else if (detail[0]) {
    struct Device *d = device(detail);
    if (d && (key == KEY_ENTER || key == KEY_KP_ENTER))
      act(forget_confirm ? REMOVE : d->connected ? DISCONNECT : d->paired ? CONNECT : PAIR,detail);
    else if (key == KEY_DELETE) act(FORGET,detail);
  } else if (key == KEY_UP && cursor) --cursor;
  else if (key == KEY_DOWN && cursor+1 < shown.count) ++cursor;
  else if (key == KEY_PAGEUP) act(PREV,"");
  else if (key == KEY_PAGEDOWN) act(NEXT,"");
  else if (key == KEY_ENTER || key == KEY_KP_ENTER) {
    if (!shown.valid && !unavailable) act(scan_on_ready ? CANCEL_SEARCH : SCAN,"");
    else if (!shown.powered && shown.present) act(TURN_ON,"");
    else if (cursor < shown.count) act(CHOOSE,shown.devices[cursor].id);
    else if (shown.powered) act(shown.scanning ? STOP_SCAN : SCAN,"");
    else act(REFRESH,"");
  }
  desktop_invalidate();
  return true;
}
