#define _GNU_SOURCE
#include "monitor-view.h"
#include "icons.h"
#include "strings.h"
#include "surface.h"
#include "windows.h"
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <pwd.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

enum { MAX_ROWS = 4096, SOURCES = 64, HISTORY = 48, SIDE_W = 170, ROW_H = 34 };
struct Row {
  char key[40], label[120], value[120], unit[32];
  char state[16], limits[6][32];
};
static struct Row *rows, *batch, detail;
static int rows_capacity, batch_capacity, batch_total, total;
static bool inventory, sampled_inventory, showing_detail;
static char sampled_source[40], last_sample[16], detail_time[16];
static char sources[SOURCES][40], selected[40] = "local";
static char fields[5][514], linebuf[4096], error[256];
static int count, pending, nsrc, top_source, offset, field, samples,
    stream = -1;
static size_t line_size;
static bool form, ipmi, cipher3, saving, discarded;
static pid_t pid;
static float charts[3][HISTORY];
static const char *const chart_keys[] = {"cpu", "gpu", "memory"};
static const unsigned chart_ink[] = {0x256bb8, 0x386e61, 0x8159a5};
static const unsigned captions[] = {T_monitor_name, T_monitor_endpoint,
                                    T_monitor_user, T_monitor_password,
                                    T_monitor_ca};

static void stop_reader(void) {
  if (stream >= 0) {
    close(stream);
    stream = -1;
  }
  if (pid > 0) {
    kill(-pid, SIGKILL);
    kill(pid, SIGKILL);
    while (waitpid(pid, NULL, 0) < 0 && errno == EINTR) {
    }
    pid = 0;
  }
  line_size = 0;
  discarded = false;
}
static void forget_form(void) {
  explicit_bzero(fields, sizeof fields);
  field = 0;
  form = false;
}
void monitor_close(void) {
  stop_reader();
  forget_form();
  saving = false;
  free(rows);
  free(batch);
  rows = batch = NULL;
  rows_capacity = batch_capacity = count = pending = 0;
  sampled_source[0] = 0;
  showing_detail = false;
}
static pid_t launch_cli(char *const args[], int *output) {
  int fds[2];
  if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, fds))
    return -1;
  pid_t child = fork();
  if (child == 0) {
    close(fds[0]);
    if (setsid() < 0 || dup2(fds[1], 0) < 0 || dup2(fds[1], 1) < 0 ||
        dup2(fds[1], 2) < 0)
      _exit(126);
    if (fds[1] > 2)
      close(fds[1]);
    const struct passwd *u =
        geteuid() ? getpwuid(geteuid()) : getpwnam("agenticos");
    if (!u || !u->pw_uid)
      _exit(126);
    if (!geteuid() && (initgroups(u->pw_name, u->pw_gid) || setgid(u->pw_gid) ||
                       setuid(u->pw_uid)))
      _exit(126);
    if (prctl(PR_SET_PDEATHSIG, SIGTERM) || getppid() == 1 || chdir(u->pw_dir))
      _exit(126);
    char home[512];
    snprintf(home, sizeof home, "HOME=%s", u->pw_dir);
    char *env[] = {home, "PATH=/usr/local/bin:/usr/bin:/bin", "LANG=C.UTF-8",
                   NULL};
    execve("/usr/local/bin/agenticos-monitor", args, env);
    _exit(127);
  }
  close(fds[1]);
  if (child < 0) {
    close(fds[0]);
    return -1;
  }
  *output = fds[0];
  return child;
}
bool monitor_local_snapshot(char *out, size_t cap) {
  char *args[] = {"agenticos-monitor", "read", "local", NULL};
  int fd = -1;
  pid_t child = launch_cli(args, &fd);
  if (child < 0)
    return false;
  shutdown(fd, SHUT_WR);
  struct timeval timeout = {.tv_sec = 2};
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout);
  size_t used = 0;
  ssize_t n = 0;
  while (used + 1 < cap) {
    n = read(fd, out + used, cap - used - 1);
    if (n < 0 && errno == EINTR)
      continue;
    if (n <= 0)
      break;
    used += (size_t)n;
  }
  out[used] = 0;
  close(fd);
  if (n != 0)
    kill(child, SIGKILL);
  int status = 0;
  while (waitpid(child, &status, 0) < 0) {
    if (errno != EINTR)
      return false;
  }
  return n == 0 && used && WIFEXITED(status) && WEXITSTATUS(status) == 0;
}
static bool start_reader(bool add) {
  stop_reader();
  char *watch[] = {"agenticos-monitor",
                   "watch",
                   selected,
                   "--ui-v2",
                   inventory ? "--inventory" : NULL,
                   NULL};
  char *create[] = {"agenticos-monitor", "add", "--form", NULL, NULL, NULL};
  if (ipmi && cipher3) {
    create[3] = "--cipher";
    create[4] = "3";
  } else if (!ipmi && *fields[4]) {
    create[3] = "--ca";
    create[4] = fields[4];
  }
  pid = launch_cli(add ? create : watch, &stream);
  if (pid < 0)
    return false;
  saving = add;
  if (add) {
    error[0] = 0;
    char message[2200];
    int size = snprintf(message, sizeof message, "%s\n%s\n%s\n%s\n%s\n",
                        ipmi ? "ipmi" : "redfish", fields[0], fields[1],
                        fields[2], fields[3]);
    ssize_t sent = send(stream, message, (size_t)size, MSG_NOSIGNAL);
    explicit_bzero(message, sizeof message);
    explicit_bzero(fields[3], sizeof fields[3]);
    if (sent != size) {
      stop_reader();
      saving = false;
      return false;
    }
  } else {
    nsrc = 0;
    if (strcmp(sampled_source, selected) || sampled_inventory != inventory) {
      snprintf(sampled_source, sizeof sampled_source, "%s", selected);
      sampled_inventory = inventory;
      count = total = offset = samples = 0;
      error[0] = last_sample[0] = 0;
      showing_detail = false;
    }
  }
  shutdown(stream, SHUT_WR);
  fcntl(stream, F_SETFL, fcntl(stream, F_GETFL) | O_NONBLOCK);
  return true;
}
static void start(bool add) {
  if (!start_reader(add))
    snprintf(error, sizeof error, "%s", tr(T_monitor_unavailable));
  desktop_invalidate();
}
void monitor_open(void) {
  if (stream < 0 && !form)
    start(false);
}
bool monitor_editing(void) { return form && !saving; }
const char *monitor_caption(void) { return tr(captions[field]); }
void monitor_character(char ch) {
  if (!monitor_editing())
    return;
  char *s = fields[field];
  size_t n = strlen(s);
  if (ch == '\b') {
    if (n)
      s[n - 1] = 0;
  } else if (ch >= 32 && ch < 127 &&
             n < (field == 0   ? 36u
                  : field == 2 ? 128u
                               : 512u)) {
    s[n] = ch;
    s[n + 1] = 0;
  }
}
bool monitor_next(void) {
  if (!monitor_editing())
    return false;
  if (field < 3) {
    field++;
    return true;
  }
  for (int i = 0; i < 4; i++)
    if (!*fields[i]) {
      field = i;
      return true;
    }
  start(true);
  return false;
}
static void receive_line(char *s) {
  if (saving) {
    if (!strcmp(s, "OK")) {
      snprintf(selected, sizeof selected, "%.36s", fields[0]);
      forget_form();
    } else
      snprintf(error, sizeof error, "%.240s", s);
    return;
  }
  if (!strncmp(s, "S\t", 2)) {
    if (nsrc < SOURCES)
      snprintf(sources[nsrc++], sizeof sources[0], "%.36s", s + 2);
    return;
  }
  if (!strcmp(s, "BEGIN")) {
    pending = batch_total = 0;
    return;
  }
  if (!strncmp(s, "M\t", 2)) {
    char *rest = s + 2;
    char *key = strsep(&rest, "\t"), *name = strsep(&rest, "\t"),
         *value = strsep(&rest, "\t");
    if (!key || !name || !value || !rest)
      return;
    if (strcmp(selected, "local") && !inventory && strcmp(key, "sensor") &&
        strcmp(key, "notice"))
      return;
    batch_total++;
    if (pending >= MAX_ROWS)
      return;
    if (pending == batch_capacity) {
      int capacity = batch_capacity ? batch_capacity * 2 : 32;
      struct Row *grown = realloc(batch, (size_t)capacity * sizeof *batch);
      if (!grown)
        return;
      batch = grown;
      batch_capacity = capacity;
    }
    struct Row *r = &batch[pending++];
    *r = (struct Row){0};
    snprintf(r->key, sizeof r->key, "%s", key);
    snprintf(r->label, sizeof r->label, "%s", name);
    snprintf(r->value, sizeof r->value, "%s", value);
    snprintf(r->unit, sizeof r->unit, "%s", strsep(&rest, "\t"));
    if (rest)
      snprintf(r->state, sizeof r->state, "%s", strsep(&rest, "\t"));
    for (int i = 0; i < 6 && rest; ++i)
      snprintf(r->limits[i], sizeof r->limits[i], "%s", strsep(&rest, "\t"));
    return;
  }
  if (!strcmp(s, "END")) {
    struct Row *previous = rows;
    rows = batch;
    batch = previous;
    int capacity = rows_capacity;
    rows_capacity = batch_capacity;
    batch_capacity = capacity;
    count = pending;
    total = batch_total;
    time_t now = time(NULL);
    struct tm local;
    if (localtime_r(&now, &local))
      strftime(last_sample, sizeof last_sample, "%H:%M:%S", &local);
    error[0] = 0;
    for (int k = 0; k < 3; k++) {
      float value = -1;
      for (int r = 0; r < count; r++)
        if (!strcmp(rows[r].key, chart_keys[k])) {
          value = strtof(rows[r].value, NULL);
          break;
        }
      memmove(charts[k], charts[k] + 1, (HISTORY - 1) * sizeof(float));
      charts[k][HISTORY - 1] = value;
    }
    if (samples < HISTORY)
      samples++;
  } else if (*s)
    snprintf(error, sizeof error, "%.240s",
             !strncmp(s, "ERR\t", 4) ? s + 4 : s);
  desktop_invalidate();
}
void monitor_poll(void) {
  if (stream < 0)
    return;
  char b[2048];
  for (int i = 0; i < 16; i++) {
    ssize_t n = read(stream, b, sizeof b);
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR))
      return;
    if (n <= 0) {
      bool added = saving && !form;
      stop_reader();
      saving = false;
      if (added)
        start(false);
      else if (!*error)
        snprintf(error, sizeof error, "%s", tr(T_monitor_unavailable));
      desktop_invalidate();
      return;
    }
    for (ssize_t j = 0; j < n; j++) {
      if (b[j] == '\n') {
        if (!discarded) {
          linebuf[line_size] = 0;
          receive_line(linebuf);
        }
        line_size = 0;
        discarded = false;
      } else if (line_size + 1 < sizeof linebuf)
        linebuf[line_size++] = b[j];
      else
        discarded = true;
    }
  }
}
static void push_button(int x, int y, int w, enum Icon icon, const char *text,
                        bool active) {
  rounded(x, y, w, 36, 8, active ? ACCENT : 0xeaf0f3);
  linux_icon(icon, x + 9, y + 8, 20, active ? PAPER : INK, 0);
  label(x + 36, y + 9, text, active ? PAPER : INK, 1, x + w - 5);
}
static void draw_form(int w) {
  linux_icon(IC_BACK, 14, 13, 24, ACCENT, 0);
  label(55, 17, tr(T_monitor_add), INK, 1, w - 10);
  int left = 18, middle = w / 2;
  push_button(left, 54, 145, IC_MONITOR, "Redfish", !ipmi);
  push_button(172, 54, 130, IC_MONITOR, "IPMI", ipmi);
  for (int i = 0; i < (ipmi ? 4 : 5); i++) {
    int x = left + (i % 2) * (middle - 4), y = 108 + (i / 2) * 62,
        cell = middle - 32;
    label(x, y, tr(captions[i]), DIM, 1, x + cell);
    rounded(x, y + 22, cell, 34, 7, i == field ? ACCENT : LINE);
    rounded(x + 1, y + 23, cell - 2, 32, 6, PAPER);
    const char *value = fields[i];
    char mask[40];
    if (i == 3) {
      size_t n = strlen(value);
      if (n > sizeof mask - 1)
        n = sizeof mask - 1;
      memset(mask, '*', n);
      mask[n] = 0;
      value = mask;
    }
    if (!*value && i == 4)
      value = tr(T_monitor_system_ca);
    if (!*value && i == 1)
      value = ipmi ? "bmc.example.org:623" : "https://bmc.example.org";
    label(x + 8, y + 29, value, *fields[i] ? INK : DIM, 1, x + cell - 8);
  }
  if (ipmi) {
    label(left, 232, tr(T_monitor_cipher), DIM, 1, w - 20);
    push_button(left, 254, 148, IC_CHECK, "17 · SHA256", !cipher3);
    push_button(left + 157, 254, 138, IC_CHECK, "3 · SHA1", cipher3);
  }
  push_button(left, 308, 155, IC_CHECK, tr(T_monitor_save), true);
  if (*error)
    wrap(18, 354, w - 15, error, 354, 430, 0xb14a43);
}
static void chart(int x, int y, int w, int k) {
  static const char *names[] = {"CPU", "GPU", "RAM"};
  rounded(x, y, w, 105, 9, 0xeef2f5);
  label(x + 12, y + 9, names[k], DIM, 1, x + w - 6);
  float v = samples ? charts[k][HISTORY - 1] : -1;
  char txt[24];
  if (v >= 0)
    snprintf(txt, sizeof txt, "%.1f %%", (double)v);
  else
    snprintf(txt, sizeof txt, "—");
  label(x + 12, y + 31, txt, INK, 2, x + w - 6);
  int cw = w - 24;
  rect(x + 12, y + 92, cw, 1, 0xc8d0d5);
  for (int j = HISTORY - samples; j < HISTORY; j++) {
    float pt = charts[k][j];
    if (pt < 0 || pt > 100)
      continue;
    int a = j * cw / HISTORY, b = (j + 1) * cw / HISTORY,
        bar = (int)(pt * 0.30f) + 1;
    rect(x + 12 + a, y + 92 - bar, b - a > 1 ? b - a - 1 : 1, bar,
         chart_ink[k]);
  }
}
static int visible_sources(int h) {
  int n = (h - 123) / 35;
  return n > 0 ? n : 1;
}
static int list_y(bool local) {
  return (local ? 173 : 101) + (*error && count ? 43 : 0);
}

static unsigned state_label(const char *state) {
  if (!strcmp(state, "ok"))
    return T_monitor_ok;
  if (!strcmp(state, "warning"))
    return T_monitor_warning;
  if (!strcmp(state, "critical"))
    return T_monitor_critical;
  if (!strcmp(state, "unavailable"))
    return T_monitor_no_reading;
  return T_unknown;
}
static unsigned state_color(const char *state) {
  if (!strcmp(state, "ok"))
    return 0x277154;
  if (!strcmp(state, "warning"))
    return 0x996020;
  if (!strcmp(state, "critical"))
    return 0xb23f3b;
  return DIM;
}
static void updated_at(int x, int y, int right, const char *stamp) {
  if (!*stamp)
    return;
  char text[100];
  snprintf(text, sizeof text, "%s  %s", tr(T_monitor_updated), stamp);
  label(x, y, text, DIM, 1, right);
}
static const char *display_unit(const char *unit) {
  static const struct {
    const char *source, *symbol;
  } units[] = {{"Cel", "°C"},       {"degrees C", "°C"},  {"[degF]", "°F"},
               {"degrees F", "°F"}, {"{rev}/min", "RPM"}, {"percent", "%"}};
  for (size_t i = 0; i < sizeof units / sizeof units[0]; ++i)
    if (!strcmp(unit, units[i].source))
      return units[i].symbol;
  return unit;
}
static void draw_detail(int x, int right, int h) {
  linux_icon(IC_BACK, x, 15, 24, ACCENT, 0);
  label(x + 35, 14, detail.label, INK, 2, right);
  label(x, 67, tr(T_monitor_value), DIM, 1, right);
  char text[170];
  snprintf(text, sizeof text, "%s %s", detail.value, display_unit(detail.unit));
  label(x, 92, text, INK, 2, right);
  label(x, 141, tr(T_monitor_health), DIM, 1, right);
  label(x, 166, tr(state_label(detail.state)), state_color(detail.state), 1,
        right);
  bool has_limits = false;
  for (int i = 0; i < 6; i++)
    if (*detail.limits[i])
      has_limits = true;
  if (has_limits) {
    const unsigned levels[] = {T_monitor_warning, T_monitor_critical,
                               T_monitor_fatal};
    int lower = x + (right - x) * 2 / 5, upper = x + (right - x) * 7 / 10;
    label(x, 209, tr(T_monitor_limits), INK, 1, lower - 5);
    label(lower, 209, tr(T_monitor_lower), DIM, 1, upper - 5);
    label(upper, 209, tr(T_monitor_upper), DIM, 1, right);
    int y = 241;
    for (int i = 0; i < 3 && y + 22 < h - 30; ++i) {
      const char *lo = detail.limits[2 - i], *hi = detail.limits[3 + i];
      if (!*lo && !*hi)
        continue;
      label(x, y, tr(levels[i]), DIM, 1, lower - 5);
      label(lower, y, *lo ? lo : "—", INK, 1, upper - 5);
      label(upper, y, *hi ? hi : "—", INK, 1, right);
      y += 29;
    }
  }
  updated_at(x, h - 29, right, detail_time);
}
void monitor_draw(int w, int h) {
  if (form) {
    draw_form(w);
    return;
  }
  rect(0, 0, SIDE_W, h, 0xf0f3f5);
  rect(SIDE_W - 1, 0, 1, h, LINE);
  label(14, 16, tr(T_monitor_sources), DIM, 1, SIDE_W - 8);
  int visible = visible_sources(h);
  for (int i = top_source; i < nsrc && i < top_source + visible; i++) {
    int y = 47 + (i - top_source) * 35;
    bool active = !strcmp(selected, sources[i]);
    if (active)
      rounded(7, y, SIDE_W - 15, 32, 7, 0xd8e6ed);
    linux_icon(IC_MONITOR, 14, y + 6, 19, active ? ACCENT : DIM, 0);
    label(42, y + 7,
          !strcmp(sources[i], "local") ? tr(T_monitor_local) : sources[i], INK,
          1, SIDE_W - 11);
  }
  if (nsrc > visible) {
    linux_icon(IC_UP, 48, h - 70, 20, ACCENT, 0);
    linux_icon(IC_DOWN, 101, h - 70, 20, ACCENT, 0);
  }
  push_button(7, h - 43, SIDE_W - 15, IC_NEW, tr(T_monitor_add), false);
  int x = SIDE_W + 16, right = w - 15;
  if (showing_detail) {
    draw_detail(x, right, h);
    return;
  }
  bool local = !strcmp(selected, "local");
  int item_y = list_y(local);
  label(x, 14, local ? tr(T_monitor_local) : selected, INK, 2, right - 45);
  linux_icon(IC_RELOAD, right - 26, 17, 21, ACCENT, 0);
  if (local) {
    int cell = (right - x - 16) / 3;
    for (int k = 0; k < 3; k++)
      chart(x + k * (cell + 8), 54, cell, k);
  } else {
    push_button(x, 51, 128, IC_MONITOR, tr(T_monitor_sensors), !inventory);
    push_button(x + 138, 51, 144, IC_INFO, tr(T_monitor_inventory), inventory);
  }
  if (*error) {
    int y = local ? 173 : 101;
    label(x, y, tr(count ? T_monitor_stale : T_monitor_unavailable), 0xb14a43,
          1, right);
    if (strcmp(error, tr(T_monitor_unavailable)))
      wrap(x, y + 20, right, error, y + 20, count ? item_y - 1 : h - 12, DIM);
    if (!count)
      return;
  }
  if (!count) {
    label(x, item_y,
          tr(*last_sample ? T_monitor_no_reading : T_monitor_loading), DIM, 1,
          right);
    return;
  }
  int visible_rows = (h - 38 - item_y) / ROW_H;
  if (visible_rows < 1)
    visible_rows = 1;
  if (offset > count - visible_rows)
    offset = count - visible_rows;
  if (offset < 0)
    offset = 0;
  for (int i = offset; i < count && i < offset + visible_rows; i++) {
    const struct Row *r = &rows[i];
    int y = item_y + (i - offset) * ROW_H;
    const char *name = r->label;
    if (!strcmp(r->key, "memory_used"))
      name = tr(T_monitor_ram_used);
    if (!strcmp(r->key, "memory_total"))
      name = tr(T_monitor_ram_total);
    int name_x = x;
    if (!local && (*r->state || !strcmp(r->key, "notice"))) {
      const char *state = !strcmp(r->key, "notice") ? "warning" : r->state;
      enum Icon icon = IC_INFO;
      if (!strcmp(state, "ok"))
        icon = IC_CHECK;
      else if (!strcmp(state, "critical"))
        icon = IC_CLOSE;
      else if (!strcmp(state, "unavailable"))
        icon = IC_PAUSE;
      linux_icon(icon, x, y + 5, 18, state_color(state), 0);
      name_x += 24;
    }
    label(name_x, y + 6, name, DIM, 1, x + (right - x) * 3 / 5 - 4);
    char value[166];
    snprintf(value, sizeof value, "%s %s", r->value, display_unit(r->unit));
    label(x + (right - x) * 3 / 5, y + 6, value, INK, 1, right);
    rect(x, y + ROW_H - 1, right - x, 1, 0xe0e5e8);
  }
  updated_at(x, h - 28, right - 100, last_sample);
  if (total > count) {
    char shown[36];
    snprintf(shown, sizeof shown, "%d / %d", count, total);
    label(right - 205, h - 28, shown, DIM, 1, right - 92);
  }
  if (count > visible_rows) {
    linux_icon(IC_UP, right - 86, h - 32, 22, ACCENT, 0);
    linux_icon(IC_DOWN, right - 36, h - 32, 22, ACCENT, 0);
  }
}
bool monitor_tap(int x, int y, int w, int h) {
  if (form) {
    if (saving)
      return false;
    if (y < 42 && x < 52) {
      forget_form();
      start(false);
      return false;
    }
    if (y >= 54 && y < 92 && x < 305) {
      ipmi = x >= 172;
      if (field == 4)
        field = 0;
      return false;
    }
    if (y >= 108 && y < 232) {
      field = ((y - 108) / 62) * 2 + (x >= w / 2);
      return true;
    }
    if (y >= 232 && y < 293) {
      if (ipmi) {
        if (y >= 254 && x < 315)
          cipher3 = x >= 175;
        return false;
      }
      if (x < w / 2) {
        field = 4;
        return true;
      }
    }
    if (y >= 308 && y < 344 && x < 177) {
      field = 3;
      return monitor_next();
    }
    return false;
  }
  if (x < SIDE_W) {
    if (y >= h - 45) {
      stop_reader();
      forget_form();
      form = true;
      ipmi = false;
      cipher3 = false;
      error[0] = 0;
    } else if (y >= h - 77 && nsrc > visible_sources(h)) {
      if (x < SIDE_W / 2 && top_source > 0)
        top_source--;
      else if (x >= SIDE_W / 2 && top_source + visible_sources(h) < nsrc)
        top_source++;
    } else if (y >= 47) {
      int n = top_source + (y - 47) / 35;
      if (n < nsrc && (y - 47) / 35 < visible_sources(h)) {
        snprintf(selected, sizeof selected, "%s", sources[n]);
        inventory = showing_detail = false;
        start(false);
      }
    }
  } else if (showing_detail) {
    if (y < 47 && x < SIDE_W + 62)
      showing_detail = false;
  } else if (y < 46 && x > w - 65)
    start(false);
  else if (strcmp(selected, "local") && y >= 51 && y < 87) {
    int left = SIDE_W + 16;
    if ((x >= left && x < left + 128) || (x >= left + 138 && x < left + 282)) {
      bool next = x >= left + 138;
      if (inventory != next) {
        inventory = next;
        start(false);
      }
    }
  } else if (y >= h - 40 && x >= w - 115) {
    offset += x < w - 64 ? -5 : 5;
  } else if (strcmp(selected, "local") && !inventory && y >= list_y(false) &&
             y < h - 38) {
    int position = (y - list_y(false)) / ROW_H;
    int index = offset + position;
    if (position < (h - 38 - list_y(false)) / ROW_H && index >= 0 &&
        index < count && !strcmp(rows[index].key, "sensor")) {
      detail = rows[index];
      snprintf(detail_time, sizeof detail_time, "%s", last_sample);
      showing_detail = true;
    }
  }
  return false;
}
