#define _GNU_SOURCE
#include "vault-view.h"
#include "../sharing/remote-viewer.h"
#include "../input/clipboard.h"
#include "../ui/collection.h"
#include "../ui/input-text.h"
#include "../ui/surface.h"
#include "strings.h"
#include <errno.h>
#include <grp.h>
#include <pwd.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

enum { ROWS = 8, ROW_TOP = 55, ROW_HEIGHT = 38, FIELD_TOP = 112,
       ACTION_WIDTH = 164, ACTION_STEP = ACTION_WIDTH + 8, ACTION_HEIGHT = 36, MAX_INPUT = 16384 };
enum VaultAction { VAULT_ADD, VAULT_DETAILS, VAULT_EDIT, VAULT_REMOVE, VAULT_AUTHORIZE, VAULT_ACTIONS };
static const struct {
  enum Icon icon;
  unsigned hint;
  const char *command;
} list_actions[] = {
  [VAULT_ADD] = {IC_NEW,T_vault_add,"add"},
  [VAULT_DETAILS] = {IC_INFO,T_card_details,"details"},
  [VAULT_EDIT] = {IC_SETTINGS,T_vault_edit,"edit"},
  [VAULT_REMOVE] = {IC_DELETE,T_delete_action,"delete"},
  [VAULT_AUTHORIZE] = {IC_LOCK,T_vault_authorize,"grant"},
};
enum Mode { CLOSED, WAITING, LIST, INPUT, CHOICE, CONFIRM, DETAIL, LEASE, DONE };
enum VaultFocus {
  FOCUS_REVIEW, FOCUS_ENTRIES, FOCUS_ADD,
  FOCUS_PREV = FOCUS_ADD + VAULT_ACTIONS, FOCUS_NEXT,
  FOCUS_INPUT, FOCUS_CHOICES, FOCUS_BACK, FOCUS_SUBMIT, FOCUS_REOPEN, FOCUS_COUNT
};
enum Field { ALIAS, IP, URL, HOST, PORT, HOST_KEY, KEY_FILE, USERNAME, PASSWORD, TOKEN,
             KEY_PHRASE, UNLOCK, NEW_PHRASE, REPEAT_PHRASE, KIND, HTTPS_AUTH, SSH_AUTH,
             REVIEW, REPLACE, DELETE, GRANT, DETAILS, FIELD_COUNT };
static const struct FieldInfo {
  const char *protocol;
  unsigned label;
  enum Mode mode;
  bool secret;
} fields[] = {
  [ALIAS]={"alias", T_vault_alias, INPUT, false},
  [IP]={"ip", T_vault_ip, INPUT, false},
  [URL]={"url", T_vault_url, INPUT, false},
  [HOST]={"host", T_vault_host, INPUT, false},
  [PORT]={"port", T_vault_port, INPUT, false},
  [HOST_KEY]={"host_key", T_vault_host_key, INPUT, false},
  [KEY_FILE]={"key_file", T_vault_key_file, INPUT, false},
  [USERNAME]={"username", T_vault_username, INPUT, true},
  [PASSWORD]={"password", T_vault_password, INPUT, true},
  [TOKEN]={"token", T_vault_token, INPUT, true},
  [KEY_PHRASE]={"key_phrase", T_vault_key_phrase, INPUT, true},
  [UNLOCK]={"unlock", T_vault_unlock, INPUT, true},
  [NEW_PHRASE]={"new_phrase", T_vault_new_phrase, INPUT, true},
  [REPEAT_PHRASE]={"repeat_phrase", T_vault_repeat_phrase, INPUT, true},
  [KIND]={"kind", T_vault_kind, CHOICE, false},
  [HTTPS_AUTH]={"https_auth", T_vault_auth, CHOICE, false},
  [SSH_AUTH]={"ssh_auth", T_vault_auth, CHOICE, false},
  [REVIEW]={"review", T_vault_review, CONFIRM, false},
  [REPLACE]={"replace", T_vault_replace, CONFIRM, false},
  [DELETE]={"delete", T_vault_delete_prompt, CONFIRM, false},
  [GRANT]={"grant", T_vault_grant_prompt, CONFIRM, false},
  [DETAILS]={"details", T_card_details, DETAIL, false},
};
static struct Row { char name[49], kind[8]; } rows[ROWS];
static struct Row target;
static char previous_name[sizeof target.name];
static char endpoint[2049], port[8];
static char entry[MAX_INPUT + 1], incoming[2304], pending[2304];
static unsigned status, count, used;
static int active_row = -1, socket_fd = -1;
static pid_t worker, retired;
static bool prev_page, next_page, bad_line, opening;
static enum Mode mode;
static enum Field field;
static enum VaultFocus focused_control = FOCUS_COUNT;
static unsigned active_choice;

static void show_mode(enum Mode next) {
  static const enum VaultFocus default_focus[] = {
    [CLOSED]=FOCUS_COUNT, [WAITING]=FOCUS_COUNT, [LIST]=FOCUS_ENTRIES,
    [INPUT]=FOCUS_INPUT, [CHOICE]=FOCUS_CHOICES, [CONFIRM]=FOCUS_BACK,
    [DETAIL]=FOCUS_BACK, [LEASE]=FOCUS_REOPEN, [DONE]=FOCUS_REOPEN,
  };
  mode = next;
  focused_control = default_focus[next];
  active_choice = 0;
  if (mode == LIST && active_row < 0) {
    if (count) active_row = 0;
    else focused_control = FOCUS_ADD;
  }
}

static void reap(void) {
  if (retired <= 0) return;
  pid_t result = waitpid(retired, NULL, WNOHANG);
  if (result > 0 || (result < 0 && errno == ECHILD)) retired = 0;
}
static void disconnect(void) {
  if (socket_fd >= 0) close(socket_fd);
  socket_fd = -1;
  if (worker > 0) {
    kill(worker, SIGKILL);
    retired = worker;
    worker = 0;
    reap();
  }
  explicit_bzero(entry, sizeof entry);
}
static void reset(void) {
  disconnect();
  explicit_bzero(incoming, sizeof incoming);
  explicit_bzero(endpoint, sizeof endpoint);
  used = count = status = 0;
  active_row = -1;
  target = (struct Row){0};
  previous_name[0] = 0;
  port[0] = 0;
  prev_page = next_page = bad_line = false;
  show_mode(CLOSED);
}
void vault_view_close(void) {
  reset();
  explicit_bzero(pending, sizeof pending);
  opening = false;
}
static void failed(void) {
  disconnect();
  show_mode(DONE);
  status = T_vault_error;
  desktop_invalidate();
}
static bool send_value(const char *value, bool cancel) {
  char out[MAX_INPUT + 3];
  size_t bytes = strlen(value);
  if (bytes > MAX_INPUT || socket_fd < 0) return false;
  out[0] = cancel ? '!' : '=';
  memcpy(out + 1, value, bytes);
  out[bytes + 1] = '\n';
  ssize_t sent = send(socket_fd, out, bytes + 2, MSG_NOSIGNAL | MSG_DONTWAIT);
  explicit_bzero(out, bytes + 2);
  explicit_bzero(entry, sizeof entry);
  if (sent != (ssize_t)(bytes + 2)) {
    failed();
    return false;
  }
  show_mode(WAITING);
  desktop_invalidate();
  return true;
}
static void start(void) {
  opening = false;
  const struct passwd *user = geteuid() ? getpwuid(geteuid()) : getpwnam("agenticos");
  int pair[2];
  if (!user || !user->pw_uid || socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair)) {
    failed();
    return;
  }
  pid_t parent = getpid();
  worker = fork();
  if (!worker) {
    close(pair[0]);
    if ((!geteuid() && (initgroups(user->pw_name, user->pw_gid) || setgid(user->pw_gid) || setuid(user->pw_uid))) ||
        prctl(PR_SET_PDEATHSIG, SIGKILL) || getppid() != parent || chdir(user->pw_dir) ||
        dup2(pair[1], STDIN_FILENO) < 0 || dup2(pair[1], STDOUT_FILENO) < 0)
      _exit(125);
    close(pair[1]);
    if (!freopen("/dev/null", "w", stderr)) _exit(125);
    char home[512];
    if (snprintf(home, sizeof home, "HOME=%s", user->pw_dir) >= (int)sizeof home) _exit(125);
    const char *program = "/opt/agenticos/agenticos";
    char *env[] = {home, "PATH=/usr/local/bin:/usr/bin:/bin", "LANG=C.UTF-8", NULL};
    execle(program, program, "--vault-gui", (char *)NULL, env);
    _exit(126);
  }
  close(pair[1]);
  socket_fd = pair[0];
  if (worker < 0) failed();
  else send_value(pending, false);
  explicit_bzero(pending, sizeof pending);
}
static void restart(void) {
  reset();
  show_mode(WAITING);
  opening = true;
  if (retired <= 0) start();
  desktop_invalidate();
}
void vault_view_open(const char *request) {
  if (request && strlen(request) < sizeof pending && !*pending)
    snprintf(pending, sizeof pending, "%s", request);
  if (mode == CLOSED || (request && mode == DONE)) restart();
  else desktop_invalidate();
}

static void response(char *line) {
  if (!strcmp(line, "M")) {
    if (active_row >= 0 && (unsigned)active_row < count)
      snprintf(previous_name,sizeof previous_name,"%s",rows[active_row].name);
    else previous_name[0] = 0;
    count = 0;
    active_row = -1;
    return;
  }
  if (line[1] != '\t') return;
  char type = line[0];
  char *save = NULL;
  char *value = strtok_r(line + 2, "\t", &save);
  if (!value) return;
  if (type == 'L' || type == 'D') {
    const char *kind = strtok_r(NULL, "\t", &save);
    if (!kind || (type == 'L' && count == ROWS)) return;
    struct Row *row = type == 'L' ? &rows[count++] : &target;
    snprintf(row->name, sizeof row->name, "%s", value);
    snprintf(row->kind, sizeof row->kind, "%s", kind);
    if (type == 'D') {
      const char *address = strtok_r(NULL, "\t", &save);
      const char *service = strtok_r(NULL, "\t", &save);
      snprintf(endpoint, sizeof endpoint, "%s", address ? address : "");
      snprintf(port, sizeof port, "%s", service ? service : "");
    }
  } else if (type == 'P') {
    for (unsigned i = 0; i < FIELD_COUNT; i++) {
      if (!strcmp(value, fields[i].protocol)) {
        explicit_bzero(entry, sizeof entry);
        field = i;
        show_mode(fields[i].mode);
        input_caret_reset();
        return;
      }
    }
    failed();
  } else if (type == 'V') {
    prev_page = !strcmp(value, "1");
    value = strtok_r(NULL, "\t", &save);
    next_page = value && !strcmp(value, "1");
    for (unsigned i = 0; i < count; ++i)
      if (!strcmp(rows[i].name,previous_name)) { active_row = (int)i; break; }
    previous_name[0] = 0;
    show_mode(LIST);
  } else if (type == 'A') {
    snprintf(target.name, sizeof target.name, "%s", value);
    status = 0;
    show_mode(LEASE);
  } else if (type == 'S') {
    status = !strcmp(value, "saved") ? T_vault_saved : !strcmp(value, "deleted") ? T_vault_deleted : T_vault_locked;
  } else if (type == 'E') {
    status = !strcmp(value, "unlock") ? T_vault_unlock_error : !strcmp(value, "phrase") ? T_vault_phrase_error :
      !strcmp(value, "conflict") ? T_vault_conflict : T_vault_error;
  }
}

void vault_view_poll(void) {
  reap();
  if (opening && retired <= 0) start();
  if (socket_fd < 0) return;
  char chunk[4096];
  ssize_t bytes = recv(socket_fd, chunk, sizeof chunk, MSG_DONTWAIT);
  if (bytes < 0 && (errno == EAGAIN || errno == EINTR)) return;
  if (bytes <= 0) {
    disconnect();
    show_mode(DONE);
    if (!status) status = T_vault_locked;
    desktop_invalidate();
    return;
  }
  for (ssize_t i = 0; i < bytes; i++) {
    if (chunk[i] == '\n') {
      incoming[used] = 0;
      if (!bad_line && used) response(incoming);
      used = 0;
      bad_line = false;
    } else if (used < sizeof incoming - 1) incoming[used++] = chunk[i];
    else bad_line = true;
  }
  desktop_invalidate();
}
int vault_view_fd(void) { return socket_fd; }

bool vault_view_editing(void) { return mode == INPUT && focused_control == FOCUS_INPUT; }
static struct ControlRect input_box(int w) {
  return (struct ControlRect){16,FIELD_TOP,w-32,38};
}
bool vault_view_focus_input(int x, int y, int w) {
  if (mode != INPUT || !control_contains(input_box(w),x,y)) return false;
  focused_control = FOCUS_INPUT;
  input_caret_reset();
  desktop_invalidate();
  return true;
}
const char *vault_view_caption(void) { return vault_view_editing() ? tr(fields[field].label) : ""; }
const char *vault_view_copy_text(void) { return vault_view_editing() && !fields[field].secret ? entry : NULL; }
void vault_view_character(char key) {
  if (!vault_view_editing()) return;
  size_t n = strlen(entry);
  if (key == '\b') {
    while (n && ((unsigned char)entry[--n] & 0xc0) == 0x80) entry[n] = 0;
    entry[n] = 0;
  } else if (key >= 32 && key < 127 && n < MAX_INPUT) {
    entry[n] = key;
    entry[n + 1] = 0;
  }
  status = 0;
  input_caret_reset();
  desktop_invalidate();
}
void vault_view_paste(const char *text) {
  if (!vault_view_editing()) return;
  char part[CLIPBOARD_CAPACITY];
  size_t size = strcspn(text, "\r\n\t");
  snprintf(part, sizeof part, "%.*s", (int)size, text);
  clipboard_append(entry, sizeof entry, part);
  explicit_bzero(part, sizeof part);
  status = 0;
  input_caret_reset();
  desktop_invalidate();
}

struct Choice { const char *value; unsigned label; };
static const struct Choice kinds[] = {{"https",T_vault_https},{"ip",T_vault_ip},
  {"ssh",T_vault_ssh},{"sftp",T_vault_sftp}};
static const struct Choice https[] = {{"none",T_vault_auth_none},{"basic",T_vault_auth_basic},{"bearer",T_vault_token}};
static const struct Choice ssh[] = {{"password",T_vault_password},{"key",T_vault_key_file}};
static const struct Choice *choices(unsigned *total) {
  *total = field == KIND ? 4 : field == HTTPS_AUTH ? 3 : 2;
  return field == KIND ? kinds : field == HTTPS_AUTH ? https : ssh;
}
static void destination(int w) {
  if (!*target.name) return;
  control_card(16, 46, w - 32, 56);
  char title[80];
  snprintf(title, sizeof title, "%s · %s", target.name, target.kind);
  label(28, 55, title, INK, 1, w - 30);
  char address[2100];
  snprintf(address, sizeof address, "%s%s%s", endpoint, *port ? " · " : "", port);
  label(28, 77, address, DIM, 1, w - 30);
}
static bool list_action_enabled(enum VaultAction button) {
  return button == VAULT_ADD || (active_row >= 0 && (unsigned)active_row < count &&
         (button != VAULT_AUTHORIZE || strcmp(rows[active_row].kind,"ip")));
}
static bool focusable(enum VaultFocus control) {
  if (mode == LIST && control >= FOCUS_ADD && control < FOCUS_PREV)
    return list_action_enabled((enum VaultAction)(control-FOCUS_ADD));
  switch (control) {
  case FOCUS_REVIEW: return mode == LIST && *pending;
  case FOCUS_ENTRIES: return mode == LIST && count;
  case FOCUS_PREV: return mode == LIST && prev_page;
  case FOCUS_NEXT: return mode == LIST && next_page;
  case FOCUS_INPUT: return mode == INPUT;
  case FOCUS_CHOICES: return mode == CHOICE;
  case FOCUS_BACK: return mode == INPUT || mode == CHOICE || mode == CONFIRM || mode == DETAIL;
  case FOCUS_SUBMIT: return mode == INPUT || mode == CONFIRM;
  case FOCUS_REOPEN: return mode == LEASE || mode == DONE;
  default: return false;
  }
}
static struct ControlRect button_box(enum VaultFocus control,int w,int h) {
  if (control >= FOCUS_ADD && control < FOCUS_PREV)
    return control_quick_button(16+(CONTROL_QUICK_WIDTH+CONTROL_QUICK_GAP)*(control-FOCUS_ADD),8);
  if (control == FOCUS_PREV || control == FOCUS_NEXT)
    return control_quick_button(w-(control == FOCUS_NEXT ? 56 : 104),8);
  if (control == FOCUS_REVIEW)
    return (struct ControlRect){w-ACTION_WIDTH-16,ROW_TOP,ACTION_WIDTH,ACTION_HEIGHT};
  return (struct ControlRect){16+(control == FOCUS_SUBMIT ? ACTION_STEP : 0),h-50,ACTION_WIDTH,ACTION_HEIGHT};
}
static struct ListView vault_rows(int w,int top,unsigned total) {
  return list_view((struct ControlRect){16,top,w-32,(int)total*ROW_HEIGHT},ROW_HEIGHT);
}
static struct ListView entry_list(int w,int h) {
  int top = ROW_TOP+(*pending ? ROW_HEIGHT+4 : 0);
  if (!*pending && android_account_available()) top+=ROW_HEIGHT+4;
  int available = h-top-32;
  int row_height = ROW_HEIGHT;
  if (count && available < (int)count*ROW_HEIGHT) {
    row_height = available/(int)count;
    if (row_height < 24) row_height = 24;
  }
  return list_view((struct ControlRect){16,top,w-32,(int)count*row_height},row_height);
}
static void focus_outline(enum VaultFocus control,struct ControlRect box) {
  if (focused_control == control && window_focus() == WIN_VAULT)
    control_focus_outline(box);
}
static void draw_action(enum VaultFocus control,int w,int h,enum Icon icon,unsigned title,bool primary) {
  struct ControlRect box = button_box(control,w,h);
  focus_outline(control,box);
  if (box.w == ACTION_WIDTH) control_action(box.x,box.y,box.w,icon,tr(title),primary);
  else control_icon_action(box,icon,title,primary);
}
void vault_view_draw(int w, int h) {
  if (status) label(16,mode == LIST ? h-26 : h-73,tr(status),DIM,1,w-16);
  if (mode == WAITING) {
    window_draw_loading(WIN_VAULT, tr(T_vault_working), hal.millis(), w);
  } else if (mode == LIST) {
    struct ListView list = entry_list(w,h);
    if (!*pending && android_account_available())
      control_action(16,ROW_TOP,w-32,IC_ACCOUNT,tr(android_account_label()),false);
    else if (!count) label(16,list.area.y,tr(T_vault_empty),DIM,1,w-16);
    for (unsigned i = 0; i < count; i++) {
      struct ControlRect row = list_view_row(list,(int)i);
      row.h -= 4;
      bool selected = (int)i == active_row;
      if (selected) focus_outline(FOCUS_ENTRIES,row);
      control_row(row.x,row.y,row.w,row.h,selected);
      row_label(28,row.y,w-153,row.h,rows[i].name,INK,1,false);
      row_label(w-104,row.y,76,row.h,rows[i].kind,DIM,1,false);
    }
    for (enum VaultAction i = VAULT_ADD; i < VAULT_ACTIONS; ++i)
      if (list_action_enabled(i))
        draw_action(FOCUS_ADD+i,w,h,list_actions[i].icon,list_actions[i].hint,i == VAULT_ADD);
    if (prev_page) draw_action(FOCUS_PREV,w,h,IC_BACK,T_previous,false);
    if (next_page) draw_action(FOCUS_NEXT,w,h,IC_FORWARD,T_next,false);
    if (*pending) draw_action(FOCUS_REVIEW,w,h,IC_CHECK,T_vault_review_request,true);
  } else if (mode == INPUT || mode == CHOICE || mode == CONFIRM || mode == DETAIL) {
    label(16, 18, tr(fields[field].label), INK, 1, w - 16);
    destination(w);
    if (mode == INPUT) {
      char masked[160];
      const char *shown = entry;
      if (fields[field].secret) {
        size_t n = strlen(entry);
        if (n >= sizeof masked) n = sizeof masked - 1;
        memset(masked, '*', n);
        masked[n] = 0;
        shown = masked;
      }
      struct ControlRect box = input_box(w);
      bool focus = vault_view_editing() && window_focus() == WIN_VAULT;
      control_field(box.x,box.y,box.w,box.h,focus);
      input_draw_line(box.x+12,box.y+11,w-30,shown,NULL,focus);
      draw_action(FOCUS_SUBMIT,w,h,IC_CHECK,T_next_step,true);
    } else if (mode == CHOICE) {
      unsigned total;
      const struct Choice *items = choices(&total);
      struct ListView list = vault_rows(w,FIELD_TOP,total);
      for (unsigned i = 0; i < total; i++) {
        struct ControlRect row = list_view_row(list,(int)i);
        row.h -= 4;
        if (i == active_choice) focus_outline(FOCUS_CHOICES,row);
        control_row(row.x,row.y,row.w,row.h,false);
        label(28,row.y+10,tr(items[i].label),INK,1,w-20);
      }
    } else if (mode == CONFIRM) {
      draw_action(FOCUS_SUBMIT,w,h,field == DELETE ? IC_DELETE : IC_CHECK,
                  field == DELETE ? T_delete_action : T_vault_confirm,true);
    }
    draw_action(FOCUS_BACK,w,h,IC_BACK,mode == DETAIL ? T_back : T_cancel_action,false);
  } else if (focusable(FOCUS_REOPEN)) {
    if (mode == LEASE) {
      label(16, 18, tr(T_vault_lease), INK, 1, w - 16);
      destination(w);
    }
    draw_action(FOCUS_REOPEN,w,h,IC_LOCK,mode == LEASE ? T_vault_end_lease : T_vault_reopen,false);
  }
}

static void activate(enum VaultFocus control) {
  if (!focusable(control)) return;
  if (control == FOCUS_REVIEW || control == FOCUS_REOPEN) {
    restart();
  } else if (control == FOCUS_PREV || control == FOCUS_NEXT) {
    send_value(control == FOCUS_PREV ? "prev" : "next",false);
  } else if (control == FOCUS_BACK) {
    send_value("",mode != DETAIL);
  } else if (control == FOCUS_INPUT || control == FOCUS_SUBMIT) {
    send_value(mode == INPUT ? entry : "yes",false);
  } else if (control == FOCUS_CHOICES) {
    unsigned total;
    const struct Choice *items = choices(&total);
    if (active_choice < total) send_value(items[active_choice].value,false);
  } else {
    enum VaultAction action = control == FOCUS_ENTRIES ? VAULT_DETAILS : (enum VaultAction)(control-FOCUS_ADD);
    target = (struct Row){0};
    status = 0;
    if (action == VAULT_ADD) send_value(list_actions[action].command,false);
    else {
      char request[72];
      snprintf(request,sizeof request,"%s\t%s",list_actions[action].command,rows[active_row].name);
      send_value(request,false);
    }
  }
}

void vault_view_tap(int x, int y, int w, int h) {
  if (mode==LIST && !*pending && android_account_available() &&
      control_contains((struct ControlRect){16,ROW_TOP,w-32,36},x,y)) {
    window_close(WIN_VAULT);
    android_account_open();
    return;
  }
  if (vault_view_focus_input(x,y,w)) return;
  if (mode == LIST) {
    int row = list_view_hit(entry_list(w,h),x,y);
    if (row >= 0) {
      active_row = row;
      focused_control = FOCUS_ENTRIES;
      desktop_invalidate();
      return;
    }
  } else if (mode == CHOICE) {
    unsigned total;
    choices(&total);
    int row = list_view_hit(vault_rows(w,FIELD_TOP,total),x,y);
    if (row >= 0) {
      active_choice = (unsigned)row;
      activate(FOCUS_CHOICES);
      return;
    }
  }
  for (enum VaultFocus control = FOCUS_REVIEW; control < FOCUS_COUNT; ++control) {
    if (control == FOCUS_INPUT || control == FOCUS_ENTRIES || control == FOCUS_CHOICES) continue;
    if (control_contains(button_box(control,w,h),x,y) && focusable(control)) {
      activate(control);
      return;
    }
  }
}

static void move_focus(bool reverse) {
  if (focused_control == FOCUS_COUNT) return;
  for (int i = 1; i <= FOCUS_COUNT; ++i) {
    enum VaultFocus next = (focused_control+(reverse ? FOCUS_COUNT-i : i))%FOCUS_COUNT;
    if (!focusable(next)) continue;
    focused_control = next;
    input_caret_reset();
    desktop_invalidate();
    return;
  }
}

bool vault_view_key(unsigned key,bool down,bool shift) {
  if (!down) return true;
  bool editing = vault_view_editing();
  if (key == KEY_ESCAPE) {
    if (focusable(FOCUS_BACK)) activate(FOCUS_BACK);
    else window_close(WIN_VAULT);
  } else if (key == KEY_TAB) {
    move_focus(shift);
  } else if (key == KEY_ENTER || key == KEY_KP_ENTER || (key == KEY_SPACE && !editing)) {
    activate(focused_control);
  } else if (mode == LIST && (key == KEY_PAGEUP || key == KEY_PAGEDOWN)) {
    activate(key == KEY_PAGEUP ? FOCUS_PREV : FOCUS_NEXT);
  } else if (editing) {
    char letter = text_key(key,shift);
    if (letter) vault_view_character(letter);
  } else if ((focused_control == FOCUS_ENTRIES || focused_control == FOCUS_CHOICES) &&
             (key == KEY_UP || key == KEY_DOWN || key == KEY_HOME || key == KEY_END)) {
    bool selecting_entry = focused_control == FOCUS_ENTRIES;
    unsigned total = count;
    if (!selecting_entry) choices(&total);
    if (!total) return true;
    size_t position = selecting_entry ? (size_t)active_row : active_choice;
    position = key == KEY_HOME ? 0 : key == KEY_END ? total-1 :
      scroll_step(position,total-1,key == KEY_UP ? -1 : 1);
    if (selecting_entry) active_row = (int)position;
    else active_choice = (unsigned)position;
    desktop_invalidate();
  }
  return true;
}
