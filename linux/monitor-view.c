#define _GNU_SOURCE
#include "collection.h"
#include "files-view.h"
#include "input-text.h"
#include "monitor-view.h"
#include "process-view.h"
#include "icons.h"
#include "strings.h"
#include "surface.h"
#include "windows.h"
#include <errno.h>
#include <limits.h>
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
enum { CONTENT_X = SIDE_W+16, SCROLL_ZONE = 24 };
struct Row {
  unsigned source_id;
  char key[40], label[120], value[120], unit[32];
  char state[16], limits[6][32];
};
static struct Row *rows, *batch, detail;
static int rows_capacity, batch_capacity, batch_total, total;
static bool receiving, querying;
static bool inventory, sampled_inventory, showing_detail;
enum LocalPage { DEVICE, PROCESSES, DISKS, NETWORK, LOCAL_PAGES };
static enum LocalPage page, sampled_page;
static bool page_paused, io_analyze_selected;
static char io_detail[32];
static int io_top;
enum MonitorPane { MONITOR_NONE, MONITOR_SOURCES_PANE, MONITOR_DATA_PANE, MONITOR_PANES };
static enum MonitorPane scroll_capture;
static struct ScrollBarInput monitor_scroll_input[MONITOR_PANES];
static bool io_page(void) { return page == DISKS || page == NETWORK; }
static const unsigned page_labels[] = {T_monitor_local, T_monitor_processes, T_monitor_disks, T_net_status};
static const enum Icon page_icons[] = {IC_MONITOR, IC_USAGE, IC_DISK, IC_CABLE};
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
  querying = false;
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
  process_view_close();
  page_paused = false;
  forget_form();
  saving = false;
  receiving=false;
  free(rows);
  free(batch);
  rows = batch = NULL;
  rows_capacity = batch_capacity = count = pending = 0;
  sampled_source[0] = 0;
  showing_detail = false;
  scroll_capture = MONITOR_NONE;
  memset(monitor_scroll_input,0,sizeof monitor_scroll_input);
}
static pid_t start_helper(const char *path, char *const args[], int *output,
                          bool merge_errors, bool system) {
  int fds[2];
  if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, fds))
    return -1;
  pid_t child = fork();
  if (child == 0) {
    close(fds[0]);
    if (setsid() < 0 || dup2(fds[1], 0) < 0 || dup2(fds[1], 1) < 0 ||
        (merge_errors && dup2(fds[1], 2) < 0))
      _exit(126);
    if (fds[1] > 2)
      close(fds[1]);
    const struct passwd *u = system || geteuid() ? getpwuid(geteuid()) : getpwnam("agenticos");
    if (!u || (!system && !u->pw_uid))
      _exit(126);
    if (!system && !geteuid() && (initgroups(u->pw_name, u->pw_gid) || setgid(u->pw_gid) ||
                       setuid(u->pw_uid)))
      _exit(126);
    if (prctl(PR_SET_PDEATHSIG, SIGTERM) || getppid() == 1 || chdir(system ? "/" : u->pw_dir))
      _exit(126);
    char home[512];
    snprintf(home, sizeof home, "HOME=%s", u->pw_dir);
    char *env[] = {home, "PATH=/usr/local/bin:/usr/bin:/bin", "LANG=C.UTF-8",
                   NULL};
    execve(path, args, env);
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
pid_t desktop_start_helper(const char *path, char *const args[], int *output, bool merge_errors) {
  return start_helper(path,args,output,merge_errors,false);
}
pid_t desktop_unmount_volume(const char *id, const char *path, int *output) {
  char *args[] = {"agenticos-monitor","unmount-volume",(char *)id,(char *)path,"--ui",NULL};
  return start_helper(MONITOR_CLI_PATH,args,output,false,true);
}
pid_t monitor_start_cli(char *const args[], int *output) {
  return desktop_start_helper(MONITOR_CLI_PATH, args, output, true);
}
bool monitor_local_snapshot(char *out, size_t cap) {
  char *args[] = {"agenticos-monitor", "read", "local", NULL};
  int fd = -1;
  pid_t child = monitor_start_cli(args, &fd);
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
                   "--ui-events",
                   page == PROCESSES ? "--processes" : page == DISKS ? "--disks" : page == NETWORK ? "--network" : inventory ? "--inventory" : NULL,
                   NULL};
  char *create[] = {"agenticos-monitor", "add", "--form", NULL, NULL, NULL};
  if (ipmi && cipher3) {
    create[3] = "--cipher";
    create[4] = "3";
  } else if (!ipmi && *fields[4]) {
    create[3] = "--ca";
    create[4] = fields[4];
  }
  pid = monitor_start_cli(add ? create : watch, &stream);
  if (pid < 0)
    return false;
  querying = true;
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
    receiving=false; pending=batch_total=0;
    nsrc = 0;
    if (strcmp(sampled_source, selected) || sampled_inventory != inventory || sampled_page != page) {
      process_view_reset();
      sampled_page = page;
      io_detail[0] = 0; io_top = 0;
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
  if (stream < 0 && !form) {
    uint64_t now = hal.millis();
    scroll_bar_show(&monitor_scroll_input[MONITOR_SOURCES_PANE],now);
    scroll_bar_show(&monitor_scroll_input[MONITOR_DATA_PANE],now);
    start(false);
  }
}
bool monitor_editing(void) { return form && !saving; }
char *monitor_search_editor(void) {
  return !form && page == PROCESSES ? process_view_search_editor() : NULL;
}
void monitor_find(void) {
  if (!form && page == PROCESSES) process_view_find();
}
void monitor_end_search(void) {
  if (monitor_search_editor()) process_view_end_search();
}
const char *monitor_copy_text(void) {
  if (monitor_editing()) return field != 3 ? fields[field] : NULL;
  const char *search = monitor_search_editor();
  return search ? search : !form && page == PROCESSES ? process_view_location_text() : NULL;
}
const char *monitor_caption(void) {
  return tr(monitor_search_editor() ? T_proc_search : captions[field]);
}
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
      inventory = false;
      page = DEVICE;
      forget_form();
    } else
      snprintf(error, sizeof error, "%.240s", s);
    return;
  }
  if (!strncmp(s, "S\t", 2)) {
    if (strcmp(s + 2, "local") && nsrc < SOURCES)
      snprintf(sources[nsrc++], sizeof sources[0], "%.36s", s + 2);
    return;
  }
  if (!strcmp(s, "BEGIN")) {
    receiving=true;
    querying = true;
    pending = batch_total = 0;
    if (page == PROCESSES) process_view_begin();
    desktop_invalidate();
    return;
  }
  if (page == PROCESSES && receiving && (s[0] == 'P' || s[0] == 'U') && s[1] == '\t') {
    process_view_append(s);
    desktop_invalidate();
    return;
  }
  if (page == PROCESSES && !strcmp(s, "END")) {
    process_view_end();
    receiving = querying = false;
    error[0] = 0;
    desktop_invalidate();
    return;
  }
  if (!strncmp(s,"M\t",2) || !strncmp(s,"R\t",2)) {
    char *rest=s+2;
    unsigned source=(unsigned)batch_total;
    if (*s=='R') {
      char *number=strsep(&rest,"\t"), *end=NULL;
      unsigned long value=strtoul(number,&end,10);
      if (!rest || !*number || *end || value>UINT_MAX) return;
      source=(unsigned)value;
    }
    char *key = strsep(&rest, "\t"), *name = strsep(&rest, "\t"),
         *value = strsep(&rest, "\t");
    if (!key || !name || !value || !rest)
      return;
    if (strcmp(selected, "local") && !inventory && strcmp(key, "sensor") &&
        strcmp(key, "notice"))
      return;
    int slot=pending;
    if (*s=='R') for (int i=0; i<pending; ++i) if (batch[i].source_id==source) { slot=i; break; }
    if (slot==pending) ++batch_total;
    if (slot >= MAX_ROWS)
      return;
    if (slot == batch_capacity) {
      int capacity = batch_capacity ? batch_capacity * 2 : 32;
      struct Row *grown = realloc(batch, (size_t)capacity * sizeof *batch);
      if (!grown)
        return;
      batch = grown;
      batch_capacity = capacity;
    }
    if (slot==pending) ++pending;
    struct Row *r=&batch[slot];
    *r=(struct Row){.source_id=source};
    snprintf(r->key, sizeof r->key, "%s", key);
    snprintf(r->label, sizeof r->label, "%s", name);
    snprintf(r->value, sizeof r->value, "%s", value);
    snprintf(r->unit, sizeof r->unit, "%s", strsep(&rest, "\t"));
    if (rest)
      snprintf(r->state, sizeof r->state, "%s", strsep(&rest, "\t"));
    for (int i = 0; i < 6 && rest; ++i)
      snprintf(r->limits[i], sizeof r->limits[i], "%s", strsep(&rest, "\t"));
    desktop_invalidate();
    return;
  }
  if (!strcmp(s, "END")) {
    receiving=false;
    querying = false;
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
  } else if (*s) {
    querying = false;
    snprintf(error, sizeof error, "%.240s",
             !strncmp(s, "ERR\t", 4) ? s + 4 : s);
  }
  desktop_invalidate();
}
int monitor_fd(void) { return stream; }

void monitor_poll(void) {
  if (page != DEVICE && !form && window_get(WIN_MONITOR)->open) {
    if (window_get(WIN_MONITOR)->minimized) {
      if (!page_paused) { stop_reader(); process_view_reset(); page_paused = true; }
      return;
    }
    if (page_paused) { page_paused = false; start(false); }
  }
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
static void draw_form(int w) {
  linux_icon(IC_BACK, 14, 13, 24, ACCENT, 0);
  label(55, 17, tr(T_monitor_add), INK, 1, w - 10);
  int left = 18, middle = w / 2;
  control_action(left, 54, 145, IC_MONITOR, "Redfish", !ipmi);
  control_action(172, 54, 130, IC_MONITOR, "IPMI", ipmi);
  for (int i = 0; i < (ipmi ? 4 : 5); i++) {
    int x = left + (i % 2) * (middle - 4), y = 108 + (i / 2) * 62,
        cell = middle - 32;
    bool focused = i == field && monitor_editing() && window_focus() == WIN_MONITOR;
    label(x, y, tr(captions[i]), DIM, 1, x + cell);
    control_field(x, y + 22, cell, 34, focused);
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
    const char *placeholder = i == 4 ? tr(T_monitor_system_ca) : NULL;
    if (i == 1)
      placeholder = ipmi ? "bmc.example.org:623" : "https://bmc.example.org";
    input_draw_line(x + 8, y + 29, x + cell - 8, value, placeholder, focused);
  }
  if (ipmi) {
    label(left, 232, tr(T_monitor_cipher), DIM, 1, w - 20);
    control_action(left, 254, 148, IC_CHECK, "17 · SHA256", !cipher3);
    control_action(left + 157, 254, 138, IC_CHECK, "3 · SHA1", cipher3);
  }
  control_action(left, 308, 155, IC_CHECK, tr(T_monitor_save), true);
  if (*error)
    wrap(18, 354, w - 15, error, 354, 430, 0xb14a43);
}
static void chart(int x, int y, int w, int k) {
  static const char *names[] = {"CPU", "GPU", "RAM"};
  control_card(x, y, w, 105);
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
static int view_count(void) { return receiving && pending ? pending : count; }
static int view_total(void) { return receiving && pending ? batch_total : total; }
static const struct Row *view_rows(void) { return receiving && pending ? batch : rows; }
static struct ListView source_list(int h) {
  return list_view((struct ControlRect){7,47,SIDE_W-31,h-96},35);
}
static int monitor_row_height(void) { return strcmp(selected, "local") && !inventory ? 46 : ROW_H; }
static int list_y(bool local) {
  return (local ? 173 : 101) + (*error && view_count() ? 43 : 0);
}
static struct ListView reading_list(int right, int h) {
  int top = list_y(!strcmp(selected,"local"));
  return list_view((struct ControlRect){CONTENT_X,top,right-SCROLL_ZONE-CONTENT_X,h-38-top},
                    monitor_row_height());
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
  control_detail_title(x, right, detail.label, true);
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
static struct ListView io_list(int right, int h, int height, bool actions) {
  int top = actions ? 120 : 80;
  return list_view((struct ControlRect){CONTENT_X,top,right-SCROLL_ZONE-CONTENT_X,h-42-top},height);
}
static struct ControlRect io_mount_button(int right, bool analyze) {
  int width = (right-SCROLL_ZONE-CONTENT_X-8)/2;
  if (width > 168) width = 168;
  return (struct ControlRect){CONTENT_X+(analyze ? width+8 : 0),76,width,36};
}
static int io_records(const struct Row **out) {
  // 首次查詢逐筆顯示。後續更新保留上一份完整清單，避免點擊時項目位移。
  if (count || !receiving) { *out = rows; return count; }
  *out = batch;
  return pending;
}
static const char *io_label(const char *key) {
  static const struct { const char *key; unsigned label; } labels[] = {
    {"mount", T_io_mount}, {"device", T_io_device}, {"fs", T_io_fs}, {"access", T_io_access},
    {"size", T_io_size}, {"used", T_io_used}, {"avail", T_io_avail}, {"read", T_io_read},
    {"write", T_io_write}, {"link", T_io_link}, {"rxrate", T_io_rxrate}, {"txrate", T_io_txrate},
    {"rx", T_io_rx}, {"tx", T_io_tx}, {"rxerr", T_io_rxerr}, {"txerr", T_io_txerr}
  };
  for (size_t i = 0; i < sizeof labels / sizeof *labels; i++)
    if (!strcmp(key, labels[i].key)) return tr(labels[i].label);
  if (!strcmp(key, "ipv4")) return "IPv4";
  if (!strcmp(key, "ipv6")) return "IPv6";
  if (!strcmp(key, "mac")) return "MAC";
  return key;
}
static const char *io_value(const struct Row *r) {
  if (!strcmp(r->key, "access")) return tr(!strcmp(r->value, "ro") ? T_io_ro : T_io_rw);
  if (!strcmp(r->key, "link")) {
    if (!strcmp(r->value, "up")) return tr(T_connected);
    if (!strcmp(r->value, "down") || !strcmp(r->value, "lowerlayerdown")) return tr(T_disconnected);
    if (!strcmp(r->value, "unknown")) return tr(T_unknown);
  }
  return r->value;
}
struct IoPageLayout {
  const struct Row *records, *group;
  int begin, end, count, height, visible;
  bool actions;
};
static struct IoPageLayout io_layout(int h) {
  struct IoPageLayout v = {0};
  int length = io_records(&v.records);
  v.height = *io_detail ? 33 : 66;
  v.end = length;
  for (int i = 0; i < length; i++) {
    const struct Row *r = &v.records[i];
    if (strcmp(r->key, "item")) continue;
    if (!*io_detail) { v.count++; continue; }
    if (v.group) { v.end = i; break; }
    if (!strcmp(io_detail, r->unit)) { v.group = r; v.begin = i + 1; }
  }
  if (*io_detail && v.group) v.count = v.end - v.begin;
  v.actions = page == DISKS && v.group && !strcmp(v.group->state,"mount_path");
  v.visible = io_list(0,h,v.height,v.actions).rows;
  io_top = (int)scroll_step((size_t)io_top,scroll_last((size_t)v.count,(size_t)v.visible),0);
  return v;
}
static void draw_io(int x, int right, int h) {
  struct IoPageLayout v = io_layout(h);
  struct ListView list = io_list(right,h,v.height,v.actions);
  int row_right = x+list.area.w;
  control_detail_title(x, right - 38, v.group ? v.group->label : tr(page_labels[page]), *io_detail != 0);
  label(x, 54, tr(*io_detail ? T_card_details : page == DISKS ? T_io_mounts : T_io_interfaces), DIM, 1, right);
  if (querying) linux_activity(right - 26, 17, ACCENT);
  else linux_icon(IC_RELOAD, right - 26, 17, 21, ACCENT, 0);
  if (v.actions) {
    struct ControlRect open = io_mount_button(right,false), analyze = io_mount_button(right,true);
    control_action(open.x,open.y,open.w,IC_FOLDER,tr(T_io_open_mount),!io_analyze_selected);
    control_action(analyze.x,analyze.y,analyze.w,IC_USAGE,tr(T_files_info_largest),io_analyze_selected);
  }
  if (!v.count) {
    unsigned msg = *error ? T_monitor_unavailable : querying ? T_monitor_loading :
                   *io_detail && !v.group ? T_io_gone : T_monitor_no_reading;
    label(x,list.area.y+8,tr(msg),DIM,1,right);
    return;
  }
  int displayed = 0, index = 0;
  for (int i = v.begin; i < v.end && displayed < v.visible; i++) {
    const struct Row *r = &v.records[i];
    if (!*io_detail && strcmp(r->key, "item")) continue;
    if (index++ < io_top) continue;
    struct ControlRect row = list_view_row(list,displayed++);
    int y = row.y;
    if (*io_detail) {
      int middle = x+(row_right-x)/3;
      list_view_row_draw(row,false,(io_top+displayed-1)%2!=0);
      label(x, y + 6, io_label(r->key), DIM, 1, middle - 4);
      label(middle,y+6,io_value(r),INK,1,row_right);
    } else {
      struct ControlRect card = {x,y,list.area.w,v.height-4};
      control_card(card.x, card.y, card.w, card.h);
      label(x+12,y+7,r->label,INK,1,row_right-10);
      label(x + 12, y + 34, r->value, DIM, 1, card_details_rect(card).x - 8);
      control_details(card, tr(T_card_details));
    }
  }
  scroll_bar_draw(scroll_bar((struct ControlRect){right-22,list.area.y,22,list.area.h},
                             (size_t)v.count,(size_t)v.visible,(size_t)io_top),
                  &monitor_scroll_input[MONITOR_DATA_PANE]);
  char range[64];
  snprintf(range, sizeof range, "%d–%d / %d", io_top + 1, io_top + displayed, v.count);
  label(x, h - 30, range, DIM, 1, right - 94);
  if (*error) label(x + 150, h - 30, tr(T_monitor_stale), DIM, 1, right - 90);
}
static bool io_back(void) {
  if (!*io_detail) return false;
  io_detail[0] = 0;
  io_top = offset;
  return true;
}
static void tap_io(int x, int y, int right, int h) {
  struct IoPageLayout v = io_layout(h);
  if (y < 48 && x < SIDE_W+64 && io_back()) return;
  if (v.actions) {
    for (int action = 0; action < 2; ++action) {
      if (!control_contains(io_mount_button(right,action != 0),x,y)) continue;
      io_analyze_selected = action != 0;
      files_open_mount(v.group->unit,io_analyze_selected);
      return;
    }
  }
  int row = list_view_hit(io_list(right,h,v.height,v.actions),x,y);
  if (*io_detail || row < 0) return;
  int n = io_top+row;
  for (int i = 0; i < v.end; i++) {
    const struct Row *r = &v.records[i];
    if (!strcmp(r->key, "item") && n-- == 0) {
      snprintf(io_detail, sizeof io_detail, "%s", r->unit);
      io_analyze_selected = false;
      offset = io_top; io_top = 0;
      scroll_bar_show(&monitor_scroll_input[MONITOR_DATA_PANE],hal.millis());
      return;
    }
  }
}

static struct ScrollBar monitor_bar(enum MonitorPane pane, int w, int h) {
  if (pane == MONITOR_SOURCES_PANE) {
    struct ListView list = source_list(h);
    return scroll_bar((struct ControlRect){SIDE_W-22,list.area.y,20,list.area.h},
                      (size_t)(nsrc+LOCAL_PAGES),(size_t)list.rows,(size_t)top_source);
  }
  int right = w-15;
  if (page == PROCESSES) return process_view_bar(CONTENT_X,right,h);
  struct ListView list;
  size_t count, first;
  if (io_page()) {
    struct IoPageLayout layout = io_layout(h);
    list = io_list(right,h,layout.height,layout.actions);
    count = (size_t)layout.count;
    first = (size_t)io_top;
  } else {
    list = reading_list(right,h);
    count = showing_detail ? 0 : (size_t)view_count();
    first = (size_t)offset;
  }
  return scroll_bar((struct ControlRect){right-22,list.area.y,22,list.area.h},
                    count,(size_t)list.rows,first);
}
static size_t monitor_scroll_position(enum MonitorPane pane) {
  if (pane == MONITOR_SOURCES_PANE) return (size_t)top_source;
  if (page == PROCESSES) return process_view_position();
  return (size_t)(io_page() ? io_top : offset);
}
static void monitor_scroll_to(enum MonitorPane pane, size_t first, int h) {
  if (pane == MONITOR_SOURCES_PANE) top_source = (int)first;
  else if (page == PROCESSES) process_view_scroll_to(first,h);
  else if (io_page()) io_top = (int)first;
  else offset = (int)first;
}
static enum MonitorPane monitor_scroll_pane(int x) {
  return x < SIDE_W ? MONITOR_SOURCES_PANE : MONITOR_DATA_PANE;
}
static bool monitor_track_x(int x, int w) {
  return (x >= SIDE_W-22 && x < SIDE_W-2) || (x >= w-37 && x < w-15);
}
void monitor_scroll(int x, int y, int w, int h, int lines) {
  if (form || (page == PROCESSES && process_view_confirming()) || x < 0 || x >= w || y < 0 || y >= h) return;
  enum MonitorPane pane = monitor_scroll_pane(x);
  struct ScrollBar bar = monitor_bar(pane,w,h);
  if (!bar.last) return;
  monitor_scroll_to(pane,scroll_step(monitor_scroll_position(pane),bar.last,lines),h);
  scroll_bar_show(&monitor_scroll_input[pane],hal.millis());
  desktop_invalidate();
}
void monitor_scroll_hover(int x, int y, int w, int h) {
  if (form || !monitor_track_x(x,w)) return;
  enum MonitorPane pane = monitor_scroll_pane(x);
  if (scroll_bar_hover(monitor_bar(pane,w,h),&monitor_scroll_input[pane],x,y,hal.millis()))
    desktop_invalidate();
}
bool monitor_scroll_motion(int y, bool down, bool focused, int w, int h) {
  if (scroll_capture == MONITOR_NONE) return false;
  struct ScrollBarInput *input = &monitor_scroll_input[scroll_capture];
  if (!focused || form) {
    input->dragging = false;
    scroll_capture = MONITOR_NONE;
    return false;
  }
  size_t goal = monitor_scroll_position(scroll_capture);
  if (scroll_bar_motion(monitor_bar(scroll_capture,w,h),input,y,down,hal.millis(),&goal))
    monitor_scroll_to(scroll_capture,goal,h);
  if (!down) scroll_capture = MONITOR_NONE;
  return true;
}
void monitor_scroll_tick(uint64_t now) {
  bool sources_changed = scroll_bar_tick(&monitor_scroll_input[MONITOR_SOURCES_PANE],now);
  bool data_changed = scroll_bar_tick(&monitor_scroll_input[MONITOR_DATA_PANE],now);
  if (!form && (sources_changed || data_changed)) desktop_invalidate();
}
bool monitor_key(unsigned key, bool down, bool reverse, int w, int h) {
  if (!down || form) return true;
  if (page == PROCESSES && process_view_key(key,reverse,h)) return true;
  if (page == DISKS && *io_detail &&
      (key == KEY_TAB || key == KEY_LEFT || key == KEY_RIGHT || key == KEY_ENTER || key == KEY_KP_ENTER)) {
    struct IoPageLayout layout = io_layout(h);
    if (layout.actions) {
      if (key == KEY_ENTER || key == KEY_KP_ENTER) files_open_mount(layout.group->unit,io_analyze_selected);
      else {
        io_analyze_selected = key == KEY_TAB ? !io_analyze_selected : key == KEY_RIGHT;
        desktop_invalidate();
      }
      return true;
    }
  }
  if (key == KEY_ESCAPE || key == KEY_BACKSPACE) {
    bool back = io_page() ? io_back() : page == PROCESSES ? process_view_back() : showing_detail;
    if (back) showing_detail = false;
    else window_close(WIN_MONITOR);
  } else if (key == KEY_F5) {
    if (page != PROCESSES || !process_view_reload_resources()) start(false);
  } else {
    enum MonitorPane pane = MONITOR_DATA_PANE;
    struct ScrollBar bar = monitor_bar(pane,w,h);
    int lines = key == KEY_UP ? -1 : key == KEY_DOWN ? 1 : key == KEY_PAGEUP ? -(int)bar.visible :
                key == KEY_PAGEDOWN ? (int)bar.visible : 0;
    if (lines || key == KEY_HOME || key == KEY_END) {
      size_t first = key == KEY_HOME ? 0 : key == KEY_END ? bar.last :
                     scroll_step(monitor_scroll_position(pane),bar.last,lines);
      if (bar.last) {
        monitor_scroll_to(pane,first,h);
        scroll_bar_show(&monitor_scroll_input[pane],hal.millis());
      }
    }
  }
  desktop_invalidate();
  return true;
}

void monitor_draw(int w, int h) {
  if (form) {
    draw_form(w);
    if (saving) linux_activity(w - 42, 15, ACCENT);
    return;
  }
  rect(0, 0, SIDE_W, h, 0xf0f3f5);
  rect(SIDE_W - 1, 0, 1, h, LINE);
  label(14, 16, tr(T_monitor_sources), DIM, 1, SIDE_W - 8);
  struct ListView sources_list = source_list(h);
  int visible = sources_list.rows;
  int source_count = nsrc + LOCAL_PAGES;
  top_source = (int)scroll_step((size_t)top_source,scroll_last((size_t)source_count,(size_t)visible),0);
  for (int i = top_source; i < source_count && i < top_source + visible; i++) {
    struct ControlRect row = list_view_row(sources_list,i-top_source);
    int y = row.y;
    const char *source = i < LOCAL_PAGES ? "local" : sources[i - LOCAL_PAGES];
    bool active = !strcmp(selected, source) && (i >= LOCAL_PAGES || (int)page == i);
    list_view_row_draw(row,active,false);
    linux_icon(i < LOCAL_PAGES ? page_icons[i] : IC_MONITOR, 14, y + 6, 19, active ? ACCENT : DIM, 0);
    label(42, y + 7,
          i < LOCAL_PAGES ? tr(page_labels[i]) : source, INK,
          1,row.x+row.w-4);
  }
  scroll_bar_draw(monitor_bar(MONITOR_SOURCES_PANE,w,h),
                  &monitor_scroll_input[MONITOR_SOURCES_PANE]);
  control_action(7, h - 43, SIDE_W - 15, IC_NEW, tr(T_monitor_add), false);
  int x = CONTENT_X, right = w-15;
  if (page == PROCESSES) {
    process_view_draw(x,right,h,querying,error,&monitor_scroll_input[MONITOR_DATA_PANE]);
    return;
  }
  if (io_page()) { draw_io(x, right, h); return; }
  if (showing_detail) {
    draw_detail(x, right, h);
    if (querying) linux_activity(w - 42, 16, ACCENT);
    return;
  }
  bool local = !strcmp(selected, "local");
  int item_y = list_y(local);
  label(x, 14, local ? tr(T_monitor_local) : selected, INK, 2, right - 45);
  if (querying) linux_activity(right - 26, 17, ACCENT);
  else linux_icon(IC_RELOAD, right - 26, 17, 21, ACCENT, 0);
  if (local) {
    int cell = (right - x - 16) / 3;
    for (int k = 0; k < 3; k++)
      chart(x + k * (cell + 8), 54, cell, k);
  } else {
    control_action(x, 51, 128, IC_MONITOR, tr(T_monitor_sensors), !inventory);
    control_action(x + 138, 51, 144, IC_INFO, tr(T_monitor_inventory), inventory);
  }
  if (*error) {
    int y = local ? 173 : 101;
    label(x, y, tr(view_count() ? T_monitor_stale : T_monitor_unavailable), 0xb14a43,
          1, right);
    if (strcmp(error, tr(T_monitor_unavailable)))
      wrap(x, y + 20, right, error, y + 20, view_count() ? item_y - 1 : h - 12, DIM);
    if (!view_count())
      return;
  }
  if (!view_count()) {
    label(x, item_y,
          tr(*last_sample ? T_monitor_no_reading : T_monitor_loading), DIM, 1,
          right);
    return;
  }
  struct ListView list = reading_list(right,h);
  int row_right = x+list.area.w;
  offset = (int)scroll_step((size_t)offset,scroll_last((size_t)view_count(),(size_t)list.rows),0);
  for (int i = offset; i < view_count() && i < offset+list.rows; i++) {
    const struct Row *r = &view_rows()[i];
    struct ControlRect row = list_view_row(list,i-offset);
    int y = row.y;
    const char *name = r->label;
    if (!strcmp(r->key, "memory_used"))
      name = tr(T_monitor_ram_used);
    if (!strcmp(r->key, "memory_total"))
      name = tr(T_monitor_ram_total);
    bool more = !local && !inventory && !strcmp(r->key, "sensor");
    int value_right = more ? row_right-136 : row_right;
    int split = x + (value_right - x) * 3 / 5;
    if (more) {
      struct ControlRect card = {row.x,row.y,row.w,row.h-3};
      control_card(card.x, card.y, card.w, card.h);
      control_details(card, tr(T_card_details));
    } else list_view_row_draw(row,false,i%2!=0);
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
    label(name_x, y + 6, name, DIM, 1, split - 4);
    char value[166];
    snprintf(value, sizeof value, "%s %s", r->value, display_unit(r->unit));
    label(split, y + 6, value, INK, 1, value_right);
  }
  updated_at(x, h - 28, right - 100, last_sample);
  if (view_total() > view_count()) {
    char shown[36];
    snprintf(shown, sizeof shown, "%d / %d", view_count(), view_total());
    label(right - 205, h - 28, shown, DIM, 1, right - 92);
  }
  scroll_bar_draw(monitor_bar(MONITOR_DATA_PANE,w,h),&monitor_scroll_input[MONITOR_DATA_PANE]);
}
bool monitor_focus_input(int x, int y, int w) {
  if (!form) return page == PROCESSES && process_view_focus_search(x,y,CONTENT_X,w-15);
  if (!monitor_editing() || y < 130 || (y - 130) % 62 >= 34) return false;
  int middle = w / 2;
  int column = x >= middle;
  int left = 18 + column * (middle - 4);
  int index = (y - 130) / 62 * 2 + column;
  if (x < left || x >= left + middle - 32 || index >= (ipmi ? 4 : 5)) return false;
  field = index;
  desktop_invalidate();
  return true;
}
bool monitor_tap(int x, int y, int w, int h) {
  if (form) {
    if (saving)
      return false;
    if (monitor_focus_input(x, y, w)) return true;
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
  if (page == PROCESSES && process_view_confirming()) {
    process_view_tap(x,y,CONTENT_X,w-15,h);
    desktop_invalidate();
    return false;
  }
  if (monitor_track_x(x,w)) {
    enum MonitorPane pane = monitor_scroll_pane(x);
    size_t goal = monitor_scroll_position(pane);
    if (scroll_bar_press(monitor_bar(pane,w,h),&monitor_scroll_input[pane],x,y,hal.millis(),&goal)) {
      scroll_capture = pane;
      monitor_scroll_to(pane,goal,h);
      desktop_invalidate();
      return false;
    }
  }
  if (x < SIDE_W) {
    if (y >= h - 45) {
      monitor_end_search();
      stop_reader();
      forget_form();
      form = true;
      ipmi = false;
      cipher3 = false;
      error[0] = 0;
    } else {
      int row = list_view_hit(source_list(h),x,y), n = top_source+row;
      if (row >= 0 && n < nsrc+LOCAL_PAGES) {
        page = n < LOCAL_PAGES ? (enum LocalPage)n : DEVICE;
        snprintf(selected, sizeof selected, "%s", n < LOCAL_PAGES ? "local" : sources[n - LOCAL_PAGES]);
        inventory = showing_detail = false;
        scroll_bar_show(&monitor_scroll_input[MONITOR_DATA_PANE],hal.millis());
        start(false);
      }
    }
  } else if (page == PROCESSES) {
    if (y < 46 && x > w - 65) {
      if (!process_view_reload_resources()) start(false);
    }
    else process_view_tap(x, y, SIDE_W + 16, w - 15, h);
  } else if (io_page()) {
    if (y < 46 && x > w - 65) start(false);
    else tap_io(x, y, w - 15, h);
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
  } else if (strcmp(selected,"local") && !inventory) {
    int position = list_view_hit(reading_list(w-15,h),x,y);
    int index = offset + position;
    if (position >= 0 && index >= 0 &&
        index < view_count() && !strcmp(view_rows()[index].key, "sensor")) {
      detail = view_rows()[index];
      snprintf(detail_time, sizeof detail_time, "%s", last_sample);
      showing_detail = true;
    }
  }
  return false;
}
