#define _GNU_SOURCE
#include "vault-view.h"
#include "clipboard.h"
#include "collection.h"
#include "input-text.h"
#include "surface.h"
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

enum { ROWS = 8, ROW_TOP = 17, ROW_HEIGHT = 38, FIELD_TOP = 112,
       ACTION_WIDTH = 118, ACTION_STEP = 126, ACTION_HEIGHT = 36, MAX_INPUT = 16384 };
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
static char endpoint[2049], port[8];
static char entry[MAX_INPUT + 1], incoming[2304], pending[2304];
static unsigned status, count, used;
static int active_row = -1, socket_fd = -1;
static pid_t worker, retired;
static bool prev_page, next_page, bad_line, opening;
static unsigned shift;
static enum Mode mode;
static enum Field field;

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
  port[0] = 0;
  prev_page = next_page = bad_line = false;
  mode = CLOSED;
}
void vault_view_close(void) {
  reset();
  explicit_bzero(pending, sizeof pending);
  opening = false;
  shift = 0;
}
static void failed(void) {
  disconnect();
  mode = DONE;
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
  mode = WAITING;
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
  mode = WAITING;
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
        mode = fields[i].mode;
        input_caret_reset();
        return;
      }
    }
    failed();
  } else if (type == 'V') {
    prev_page = !strcmp(value, "1");
    value = strtok_r(NULL, "\t", &save);
    next_page = value && !strcmp(value, "1");
    mode = LIST;
  } else if (type == 'A') {
    snprintf(target.name, sizeof target.name, "%s", value);
    status = 0;
    mode = LEASE;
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
    mode = DONE;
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

bool vault_view_editing(void) { return mode == INPUT; }
bool vault_view_input_hit(int x, int y, int w) {
  return mode == INPUT && x >= 16 && x < w - 16 && y >= FIELD_TOP && y < FIELD_TOP + 38;
}
const char *vault_view_caption(void) { return mode == INPUT ? tr(fields[field].label) : ""; }
const char *vault_view_copy_text(void) { return mode == INPUT && !fields[field].secret ? entry : NULL; }
void vault_view_character(char key) {
  if (mode != INPUT) return;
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
  if (mode != INPUT) return;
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
static void action(int x, int y, enum Icon icon, unsigned label_id, bool primary) {
  control_action(x, y, ACTION_WIDTH, icon, tr(label_id), primary);
}
static struct ControlRect list_action_box(enum VaultAction button,int y) {
  return (struct ControlRect){16+48*button,y,40,ACTION_HEIGHT};
}
static bool list_action_enabled(enum VaultAction button) {
  return button == VAULT_ADD || (active_row >= 0 &&
         (button != VAULT_AUTHORIZE || strcmp(rows[active_row].kind,"ip")));
}
static struct ControlRect page_button(int w,int y,bool next) {
  return (struct ControlRect){w-(next ? 56 : 104),y,40,ACTION_HEIGHT};
}
void vault_view_draw(int w, int h) {
  const int bottom = h - 50;
  if (status) label(16, h - 73, tr(status), DIM, 1, w - 16);
  if (mode == WAITING) {
    window_draw_loading(WIN_VAULT, tr(T_vault_working), hal.millis(), w);
  } else if (mode == LIST) {
    int top = *pending ? ROW_TOP + ROW_HEIGHT : ROW_TOP;
    if (!count) label(16, top, tr(T_vault_empty), DIM, 1, w - 16);
    for (unsigned i = 0; i < count; i++) {
      int y = top + i * ROW_HEIGHT;
      control_row(16, y, w - 32, ROW_HEIGHT - 3, (int)i == active_row);
      label(28, y + 10, rows[i].name, INK, 1, w - 125);
      label(w - 104, y + 10, rows[i].kind, DIM, 1, w - 28);
    }
    for (enum VaultAction i = VAULT_ADD; i < VAULT_ACTIONS; ++i)
      if (list_action_enabled(i))
        control_icon_action(list_action_box(i,bottom),list_actions[i].icon,list_actions[i].hint,i == VAULT_ADD);
    if (prev_page) control_icon_action(page_button(w,bottom,false),IC_BACK,T_previous,false);
    if (next_page) control_icon_action(page_button(w,bottom,true),IC_FORWARD,T_next,false);
    if (*pending) action(w - 134, 8, IC_CHECK, T_vault_review_request, true);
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
      bool focus = window_focus() == WIN_VAULT;
      control_field(16, FIELD_TOP, w - 32, 38, focus);
      input_draw_line(28, FIELD_TOP + 11, w - 30, shown, NULL, focus);
      action(16 + ACTION_STEP, bottom, IC_CHECK, T_next_step, true);
    } else if (mode == CHOICE) {
      unsigned total;
      const struct Choice *items = choices(&total);
      for (unsigned i = 0; i < total; i++) {
        int y = FIELD_TOP + i * ROW_HEIGHT;
        control_row(16, y, w - 32, ROW_HEIGHT - 3, false);
        label(28, y + 10, tr(items[i].label), INK, 1, w - 20);
      }
    } else if (mode == CONFIRM) {
      action(16 + ACTION_STEP, bottom, field == DELETE ? IC_DELETE : IC_CHECK,
             field == DELETE ? T_delete_action : T_vault_confirm, true);
    }
    action(16, bottom, IC_BACK, mode == DETAIL ? T_back : T_cancel_action, false);
  } else {
    if (mode == LEASE) {
      label(16, 18, tr(T_vault_lease), INK, 1, w - 16);
      destination(w);
    }
    action(16, bottom, IC_LOCK, mode == LEASE ? T_vault_end_lease : T_vault_reopen, false);
  }
}

void vault_view_tap(int x, int y, int w, int h) {
  const int bottom = h - 50;
  if (mode == LIST && *pending && x >= w - 134 && x < w - 16 && y >= 8 && y < 8 + ACTION_HEIGHT) {
    restart();
    return;
  }
  int top = *pending ? ROW_TOP + ROW_HEIGHT : ROW_TOP;
  if (mode == LIST && x >= 16 && x < w - 16 && y >= top && y < top + (int)count * ROW_HEIGHT) {
    active_row = (y - top) / ROW_HEIGHT;
    desktop_invalidate();
    return;
  }
  if (mode == CHOICE && x >= 16 && x < w - 16 && y >= FIELD_TOP && y < bottom) {
    unsigned total;
    const struct Choice *items = choices(&total);
    unsigned index = (y - FIELD_TOP) / ROW_HEIGHT;
    if (index < total) send_value(items[index].value, false);
    return;
  }
  if (y < bottom || y >= bottom + ACTION_HEIGHT || x < 16) return;
  if (mode == LIST) {
    if (prev_page && control_contains(page_button(w,bottom,false),x,y)) {
      send_value("prev",false);
      return;
    }
    if (next_page && control_contains(page_button(w,bottom,true),x,y)) {
      send_value("next",false);
      return;
    }
    for (enum VaultAction i = VAULT_ADD; i < VAULT_ACTIONS; ++i) {
      if (!list_action_enabled(i) || !control_contains(list_action_box(i,bottom),x,y)) continue;
      if (i == VAULT_ADD) send_value(list_actions[i].command,false);
      else {
        char request[72];
        snprintf(request,sizeof request,"%s\t%s",list_actions[i].command,rows[active_row].name);
        target = (struct Row){0};
        status = 0;
        send_value(request,false);
      }
      break;
    }
    return;
  }
  int button = (x - 16) / ACTION_STEP;
  if ((x - 16) % ACTION_STEP >= ACTION_WIDTH) return;
  if ((mode == INPUT || mode == CONFIRM || mode == CHOICE || mode == DETAIL) && !button) {
    send_value("", mode != DETAIL);
  } else if (mode == INPUT && button == 1) {
    send_value(entry, false);
  } else if (mode == CONFIRM && button == 1) {
    send_value("yes", false);
  } else if ((mode == LEASE || mode == DONE) && !button) {
    restart();
  }
}

bool vault_view_key(unsigned key, bool down) {
  if (key == KEY_LEFT_SHIFT || key == KEY_RIGHT_SHIFT) {
    unsigned bit = key == KEY_LEFT_SHIFT ? 1u : 2u;
    shift = down ? shift | bit : shift & ~bit;
    return true;
  }
  if (!down) return true;
  if (key == KEY_ESCAPE) {
    if (mode == INPUT || mode == CHOICE || mode == CONFIRM || mode == DETAIL) send_value("", mode != DETAIL);
    else window_close(WIN_VAULT);
  } else if (key == KEY_ENTER || key == KEY_KP_ENTER) {
    if (mode == INPUT) send_value(entry, false);
    else if (mode == DETAIL) send_value("", false);
  } else if (mode == INPUT) {
    char letter = text_key(key, shift != 0);
    if (letter) vault_view_character(letter);
  }
  return true;
}
