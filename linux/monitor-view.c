#define _GNU_SOURCE
#include "clipboard.h"
#include "collection.h"
#include "files-view.h"
#include "input-text.h"
#include "monitor-view.h"
#include "power.h"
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
enum LocalPage { DEVICE, PROCESSES, DISKS, NETWORK, MEMORY, CPU_CORES, SERVICES, BATTERY, KERNEL_LOGS,
                 THERMALS, GPU_DEVICES, BOOT, LOCAL_PAGES, STORAGE = LOCAL_PAGES };
static enum LocalPage page, sampled_page;
static bool page_paused, io_analyze_selected;
static char io_detail[32];
static int io_top;
static struct {
  pid_t retired;
  int cursor;
  bool reader, queued, done, limited;
} health_query;
static char service_detail[32], service_filter[DESKTOP_EDIT_BYTES], applied_service_filter[DESKTOP_EDIT_BYTES];
static bool service_focused;
enum { KERNEL_LOG_LEVELS = 3 };
static const char *const log_levels[KERNEL_LOG_LEVELS] = {"all","warning","error"};
static const unsigned log_level_labels[KERNEL_LOG_LEVELS] = {T_kernel_log_all,T_kernel_log_warnings,T_kernel_log_errors};
static char kernel_filter[DESKTOP_EDIT_BYTES], applied_kernel_filter[DESKTOP_EDIT_BYTES];
static bool kernel_focused, kernel_admin;
static unsigned kernel_level = 1;
static void request_log(void);
static const struct Row *selected_service(void);
enum { SERVICE_ACTIONS = 3 };
static const struct { const char *command; unsigned caption; } service_actions[SERVICE_ACTIONS] = {
  {"start",T_services_start}, {"stop",T_services_stop}, {"restart",T_services_restart},
};
static struct {
  pid_t child;
  char id[32];
  unsigned choice, notice;
  int focus;
} service_control = {.focus=-1};
static struct {
  char *body;
  char error[256];
  size_t used, top, extent;
  int measured_right;
  bool open, done, limited, follow_latest, permission;
} log_view;
enum MonitorPane { MONITOR_NONE, MONITOR_SOURCES_PANE, MONITOR_DATA_PANE, MONITOR_PANES };
static enum MonitorPane scroll_capture;
static struct ScrollBarInput monitor_scroll_input[MONITOR_PANES];
static bool live_device_page(void) { return page == GPU_DEVICES || page == CPU_CORES; }
static bool health_page(void) { return page == STORAGE || page == BATTERY || page == THERMALS || live_device_page(); }
static bool io_page(void) { return page == DISKS || page == NETWORK || health_page(); }
static const unsigned page_labels[LOCAL_PAGES] = {
  T_monitor_local, T_monitor_processes, T_monitor_disks, T_net_status, T_monitor_memory, T_cpu_cores, T_monitor_services,
  T_battery_health, T_kernel_logs, T_thermal_title, T_gpu_devices, T_boot_monitor_nav
};
static const enum Icon page_icons[LOCAL_PAGES] = {
  IC_MONITOR, IC_USAGE, IC_DISK, IC_CABLE, IC_USAGE, IC_MONITOR, IC_SETTINGS, IC_BATTERY, IC_CONSOLE,
  IC_MONITOR, IC_DISPLAY, IC_TIME
};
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
static const char *const memory_chart_keys[] = {"memory", "memory_some", "memory_full"};
static const unsigned chart_ink[] = {0x256bb8, 0x386e61, 0x8159a5};
static const unsigned captions[] = {T_monitor_name, T_monitor_endpoint,
                                    T_monitor_user, T_monitor_password,
                                    T_monitor_ca};

bool monitor_health_reap_pending(void) { return health_query.retired > 0; }
void monitor_poll_health_reap(void) {
  if (!monitor_health_reap_pending()) return;
  pid_t result = waitpid(health_query.retired,NULL,WNOHANG);
  if (result > 0 || (result < 0 && errno == ECHILD)) health_query.retired = 0;
}
static void stop_reader(void) {
  querying = false;
  health_query.queued = false;
  if (stream >= 0) {
    close(stream);
    stream = -1;
  }
  if (pid > 0) {
    kill(-pid, SIGKILL);
    kill(pid, SIGKILL);
    if (health_query.reader) {
      // 裝置可能還在核心等待 I/O。由事件迴圈收尾，切換頁面時不用等待。
      health_query.retired = pid;
      monitor_poll_health_reap();
    } else while (waitpid(pid, NULL, 0) < 0 && errno == EINTR) {}
    pid = 0;
  }
  if (health_query.reader) receiving = false;
  health_query.reader = false;
  line_size = 0;
  discarded = false;
}
static void forget_form(void) {
  explicit_bzero(fields, sizeof fields);
  field = 0;
  form = false;
}
static void close_log_view(void) {
  if (log_view.open) {
    monitor_scroll_input[MONITOR_DATA_PANE] = (struct ScrollBarInput){0};
    scroll_capture = MONITOR_NONE;
  }
  if (log_view.body) explicit_bzero(log_view.body,CLIPBOARD_CAPACITY);
  free(log_view.body);
  memset(&log_view,0,sizeof log_view);
}
void monitor_close(void) {
  stop_reader();
  close_log_view();
  process_view_close();
  page_paused = false;
  health_query.done = health_query.limited = false;
  forget_form();
  saving = false;
  receiving=false;
  free(rows);
  free(batch);
  rows = batch = NULL;
  rows_capacity = batch_capacity = count = pending = 0;
  sampled_source[0] = 0;
  service_detail[0] = service_filter[0] = applied_service_filter[0] = 0;
  service_focused = false;
  kernel_filter[0] = applied_kernel_filter[0] = 0;
  kernel_focused = kernel_admin = false;
  kernel_level = 1;
  service_control.focus = -1;
  showing_detail = false;
  scroll_capture = MONITOR_NONE;
  memset(monitor_scroll_input,0,sizeof monitor_scroll_input);
}
void monitor_session_locked(void) {
  if (kernel_admin) window_close(WIN_MONITOR);
}
static pid_t start_helper(const char *path, char *const args[], int *output,
                          bool merge_errors, bool system,int input) {
  int fds[2];
  if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, fds))
    return -1;
  pid_t child = fork();
  if (child == 0) {
    close(fds[0]);
    if (setsid() < 0 || dup2(input < 0 ? fds[1] : input, 0) < 0 || dup2(fds[1], 1) < 0 ||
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
  return start_helper(path,args,output,merge_errors,false,-1);
}
pid_t desktop_start_file_input(const char *path,char *const args[],int input,int *output) {
  return start_helper(path,args,output,false,false,input);
}
pid_t desktop_unmount_volume(const char *id, const char *path, int *output) {
  char *args[] = {"agenticos-monitor","unmount-volume",(char *)id,(char *)path,"--ui",NULL};
  return start_helper(MONITOR_CLI_PATH,args,output,false,true,-1);
}
pid_t desktop_list_volumes(int *output, bool external) {
  char *args[] = {"agenticos-monitor","volumes",external ? "--ui-external" : "--ui",NULL};
  return start_helper(MONITOR_CLI_PATH,args,output,false,external,-1);
}
pid_t desktop_mount_volume(const char *path, const char *token, int *output) {
  char *args[] = {"agenticos-monitor","mount-volume",(char *)path,(char *)token,"--ui",NULL};
  return start_helper(MONITOR_CLI_PATH,args,output,false,true,-1);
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
  const bool health = !add && health_page();
  if (health && sampled_page == page && (health_query.reader || health_query.queued) && querying) return true;
  stop_reader();
  close_log_view();
  if (add || page != KERNEL_LOGS) kernel_admin = false;
  if (!add) {
    receiving = false;
    pending = batch_total = 0;
    if (!health && page != KERNEL_LOGS) nsrc = 0;
    if (strcmp(sampled_source, selected) || sampled_inventory != inventory || sampled_page != page) {
      process_view_reset();
      sampled_page = page;
      io_detail[0] = 0; io_top = 0;
      health_query.cursor = 0;
      service_detail[0] = service_filter[0] = applied_service_filter[0] = 0;
      service_focused = false;
      snprintf(sampled_source, sizeof sampled_source, "%s", selected);
      sampled_inventory = inventory;
      count = total = offset = samples = 0;
      error[0] = last_sample[0] = 0;
      showing_detail = false;
    }
  }
  if (!add && page == KERNEL_LOGS) {
    request_log();
    return true;
  }
  if (health) {
    monitor_poll_health_reap();
    health_query.done = health_query.limited = false;
    if (monitor_health_reap_pending()) {
      health_query.queued = querying = true;
      return true;
    }
  }
  char *watch[] = {"agenticos-monitor",
                   "watch",
                   selected,
                   "--ui-events",
                   page == PROCESSES ? "--processes" : page == DISKS ? "--disks" :
                   page == NETWORK ? "--network" : page == MEMORY ? "--memory" :
                   page == SERVICES ? "--services" : page == BOOT ? "--boot" : inventory ? "--inventory" : NULL,
                   NULL};
  char *create[] = {"agenticos-monitor", "add", "--form", NULL, NULL, NULL};
  if (ipmi && cipher3) {
    create[3] = "--cipher";
    create[4] = "3";
  } else if (!ipmi && *fields[4]) {
    create[3] = "--ca";
    create[4] = fields[4];
  }
  char *health_args[] = {"agenticos-monitor","storage-health","--ui-events",NULL};
  char *battery_args[] = {"agenticos-monitor","power","--health","--ui-events",NULL};
  char *thermal_args[] = {"agenticos-monitor","thermal-status","--ui-events",NULL};
  char *gpu_args[] = {"agenticos-monitor","gpu-status","--ui-events",NULL};
  char *cpu_args[] = {"agenticos-monitor","cpu-activity","--ui-events",NULL};
  // 固定參數只讀 SMART 與 sysfs。Linux 的 NVMe 管理命令需要系統服務權限。
  if (health && page == STORAGE) pid = start_helper(MONITOR_CLI_PATH,health_args,&stream,true,true,-1);
  else pid = monitor_start_cli(!add && page == THERMALS ? thermal_args :
                               !add && page == GPU_DEVICES ? gpu_args :
                               !add && page == CPU_CORES ? cpu_args :
                               health ? battery_args : add ? create : watch,&stream);
  if (pid < 0)
    return false;
  health_query.reader = health;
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
  }
  shutdown(stream, SHUT_WR);
  if (fcntl(stream,F_SETFL,O_NONBLOCK) < 0) {
    stop_reader();
    saving = false;
    return false;
  }
  return true;
}
static void start(bool add) {
  if (!start_reader(add))
    snprintf(error, sizeof error, "%s", tr(T_monitor_unavailable));
  desktop_invalidate();
}
bool monitor_service_action_pending(void) { return service_control.child > 0; }
void monitor_poll_service_action(void) {
  if (!monitor_service_action_pending()) return;
  int status;
  pid_t reaped = waitpid(service_control.child,&status,WNOHANG);
  if (!reaped || (reaped < 0 && errno == EINTR)) return;
  service_control.child = 0;
  service_control.notice = reaped > 0 && WIFEXITED(status) && WEXITSTATUS(status) == 0 ?
                           T_services_control_done : T_services_control_failed;
  if (page == SERVICES && window_get(WIN_MONITOR)->open && !page_paused && !log_view.open && !form)
    start(false);
  desktop_invalidate();
}
static unsigned kernel_log_error(const char *code) {
  if (!strcmp(code,"permission")) return T_kernel_log_permission;
  if (!strcmp(code,"invalid_filter")) return T_kernel_log_invalid;
  return T_kernel_log_error;
}
static void request_log(void) {
  stop_reader();
  close_log_view();
  log_view.open = log_view.follow_latest = true;
  log_view.body = calloc(CLIPBOARD_CAPACITY,1);
  bool kernel = page == KERNEL_LOGS;
  if (log_view.body && (kernel || *service_detail)) {
    char *service_args[] = {"agenticos-monitor","service-log",service_detail,"--ui-events",NULL};
    char *kernel_args[] = {"agenticos-monitor","kernel-log",applied_kernel_filter,
                           (char *)log_levels[kernel_level],"100","--ui-events",NULL};
    pid = start_helper(MONITOR_CLI_PATH,kernel ? kernel_args : service_args,&stream,true,kernel && kernel_admin,-1);
    if (pid > 0) {
      shutdown(stream,SHUT_WR);
      if (fcntl(stream,F_SETFL,fcntl(stream,F_GETFL) | O_NONBLOCK) >= 0) querying = true;
      else stop_reader();
    }
  }
  if (!querying) {
    log_view.done = true;
    snprintf(log_view.error,sizeof log_view.error,"%s",tr(kernel ? T_kernel_log_error : T_services_logs_error));
  }
  desktop_invalidate();
}
static void read_kernel_log_as_admin(void) {
  if (page != KERNEL_LOGS || form || !log_view.permission || !window_content_visible(WIN_MONITOR)) return;
  kernel_admin = true;
  request_log();
}
static void authorize_kernel_log(void) {
  if (!log_view.permission || screen_guard_active()) return;
  monitor_end_search();
  if (!screen_guard_authorize(T_kernel_log_admin,tr(T_kernel_logs),read_kernel_log_as_admin)) {
    snprintf(log_view.error,sizeof log_view.error,"%s",tr(T_services_control_admin));
    desktop_invalidate();
  }
}
void monitor_open(void) {
  if (stream < 0 && !form) {
    if (health_page() && health_query.done) return;
    if (log_view.open) {
      if (!log_view.done) request_log();
      return;
    }
    uint64_t now = hal.millis();
    scroll_bar_show(&monitor_scroll_input[MONITOR_SOURCES_PANE],now);
    scroll_bar_show(&monitor_scroll_input[MONITOR_DATA_PANE],now);
    start(false);
  }
}
void monitor_open_battery(void) {
  window_open(WIN_MONITOR);
  if (form && saving) return;
  if (form) forget_form();
  monitor_end_search();
  page = BATTERY;
  inventory = false;
  snprintf(selected,sizeof selected,"local");
  start(false);
}
bool monitor_editing(void) { return form && !saving; }
char *monitor_search_editor(void) {
  if (!form && page == SERVICES && service_focused) return service_filter;
  if (!form && page == KERNEL_LOGS && kernel_focused) return kernel_filter;
  return !form && page == PROCESSES ? process_view_search_editor() : NULL;
}
void monitor_find(void) {
  if (!form && page == PROCESSES) process_view_find();
  if (!form && page == KERNEL_LOGS) {
    kernel_focused = true;
    input_caret_reset();
    desktop_invalidate();
  }
  if (!form && page == SERVICES && !log_view.open) {
    service_detail[0] = 0;
    service_focused = true;
    input_caret_reset();
    desktop_invalidate();
  }
}
void monitor_end_search(void) {
  if (page == KERNEL_LOGS && kernel_focused) {
    strcpy(kernel_filter,applied_kernel_filter);
    kernel_focused = false;
    desktop_discard_input();
    desktop_invalidate();
  } else if (page == SERVICES && service_focused) {
    service_focused = false;
    desktop_discard_input();
    desktop_invalidate();
  } else if (monitor_search_editor()) process_view_end_search();
}
void monitor_accept_search(void) {
  if (!form && page == KERNEL_LOGS) {
    strcpy(applied_kernel_filter,kernel_filter);
    request_log();
  }
  monitor_end_search();
}
const char *monitor_copy_text(void) {
  if (monitor_editing()) return field != 3 ? fields[field] : NULL;
  const char *search = monitor_search_editor();
  if (!search && !form && log_view.open) return log_view.done && log_view.used ? log_view.body : NULL;
  if (!search && !form && page == SERVICES) {
    const struct Row *service = selected_service();
    return service ? service->label : NULL;
  }
  return search ? search : !form && page == PROCESSES ? process_view_copy_text() : NULL;
}
const char *monitor_caption(void) {
  if (monitor_search_editor())
    return tr(page == KERNEL_LOGS ? T_kernel_log_filter : page == SERVICES ? T_services_search : T_proc_search);
  return tr(captions[field]);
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
static void log_view_line(const char *line) {
  if (log_view.done || !log_view.body) return;
  if (!strcmp(line,"END\t0") || !strcmp(line,"END\t1")) {
    log_view.limited |= line[4] == '1';
    log_view.done = true;
    querying = false;
  } else if (!strncmp(line,"ERR\t",4)) {
    log_view.body[0] = 0;
    log_view.used = log_view.extent = log_view.top = 0;
    log_view.measured_right = 0;
    log_view.done = true;
    querying = false;
    if (page == KERNEL_LOGS) {
      log_view.permission = !kernel_admin && !strcmp(line+4,"permission");
      snprintf(log_view.error,sizeof log_view.error,"%s",tr(kernel_log_error(line+4)));
    } else {
      clipboard_append(log_view.error,sizeof log_view.error,line+4);
      if (!*log_view.error) snprintf(log_view.error,sizeof log_view.error,"%s",tr(T_services_logs_error));
    }
  } else {
    const char *part = !strncmp(line,"L\t",2) ? line+2 : !strcmp(line,"N") ? "\n" : NULL;
    if (!part) return;
    size_t len = strlen(part);
    if (len >= CLIPBOARD_CAPACITY-log_view.used) log_view.limited = true;
    else {
      memcpy(log_view.body+log_view.used,part,len+1);
      log_view.used += len;
      log_view.measured_right = 0;
    }
  }
  desktop_invalidate();
}

static void receive_line(char *s) {
  if (log_view.open) { log_view_line(s); return; }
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
  if ((page == MEMORY || page == BOOT) && !strcmp(s,"BEGIN")) {
    stop_reader();
    receiving = false;
    snprintf(error,sizeof error,"%s",tr(T_monitor_unavailable));
    desktop_invalidate();
    return;
  }
  if (!strcmp(s,page == MEMORY ? "BEGIN\tmemory" : page == BOOT ? "BEGIN\tboot" : "BEGIN")) {
    receiving=true;
    querying = true;
    pending = batch_total = 0;
    if (live_device_page()) health_query.limited = false;
    if (page == PROCESSES) process_view_begin();
    desktop_invalidate();
    return;
  }
  if (health_page() && !strcmp(s,"LIMIT")) {
    if (receiving) health_query.limited = true;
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
    if ((page == SERVICES && (!receiving || strcmp(key,"service"))) ||
        ((page == MEMORY || page == BOOT || health_page()) && !receiving)) return;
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
    if ((page == MEMORY || page == BOOT || health_page()) && !receiving) return;
    if (page == MEMORY && (pending < 3 ||
        strcmp(batch[0].key,memory_chart_keys[0]) || strcmp(batch[1].key,memory_chart_keys[1]) ||
        strcmp(batch[2].key,memory_chart_keys[2]))) {
      receiving = querying = false;
      snprintf(error,sizeof error,"%s",tr(T_monitor_unavailable));
      desktop_invalidate();
      return;
    }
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
    if (health_page()) health_query.done = true;
    for (int k = 0; (page == DEVICE || page == MEMORY) && k < 3; k++) {
      float value = -1;
      const char *key = page == MEMORY ? memory_chart_keys[k] : chart_keys[k];
      for (int r = 0; r < count; r++)
        if (!strcmp(rows[r].key, key)) {
          char *end;
          float reading = strtof(rows[r].value, &end);
          if (end != rows[r].value && !*end && reading >= 0 && reading <= 100) value = reading;
          break;
        }
      memmove(charts[k], charts[k] + 1, (HISTORY - 1) * sizeof(float));
      charts[k][HISTORY - 1] = value;
    }
    if ((page == DEVICE || page == MEMORY) && samples < HISTORY)
      samples++;
  } else if (*s) {
    querying = false;
    if (page == MEMORY || page == BOOT || page == SERVICES || health_page()) receiving = false;
    if (health_page()) health_query.done = true;
    const char *message = !strncmp(s, "ERR\t", 4) ? s + 4 : s;
    if (page == SERVICES && !strcmp(message,"service_manager_unavailable"))
      message = tr(T_services_unavailable);
    snprintf(error, sizeof error, "%.240s", message);
  }
  desktop_invalidate();
}
int monitor_fd(void) { return stream; }

void monitor_poll(void) {
  if (page != DEVICE && !form && window_get(WIN_MONITOR)->open) {
    if (window_get(WIN_MONITOR)->minimized ||
        ((live_device_page() || page == BOOT) && (!linux_screen_awake() || screen_guard_active() ||
                                                 !window_content_visible(WIN_MONITOR)))) {
      if (!page_paused) { stop_reader(); process_view_reset(); page_paused = true; }
      return;
    }
    if (page_paused) {
      page_paused = false;
      if (log_view.open) {
        if (!log_view.done) request_log();
      } else if (live_device_page() || !health_page() || !health_query.done) start(false);
    }
    if (health_page() && health_query.queued && !monitor_health_reap_pending()) {
      health_query.queued = false;
      start(false);
    }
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
      bool health_done = health_query.reader && health_query.done && !live_device_page();
      if (health_query.reader) health_query.done = true;
      stop_reader();
      saving = false;
      if (log_view.open) {
        if (!log_view.done) log_view_line("ERR\t");
      } else if (added)
        start(false);
      else if (!health_done && !*error)
        snprintf(error, sizeof error, "%s", tr(T_monitor_unavailable));
      desktop_invalidate();
      return;
    }
    for (ssize_t j = 0; j < n; j++) {
      if (b[j] == '\n') {
        if (!discarded) {
          linebuf[line_size] = 0;
          receive_line(linebuf);
          if (stream < 0) return;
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
  if (!saving) control_hint((struct ControlRect){8,4,38,38},T_back);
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
static struct ControlRect cpu_chart_shortcut(int x,int y,int w) {
  return (struct ControlRect){x+w-39,y+6,32,28};
}
static void chart(int x, int y, int w, int k, float maximum) {
  static const char *names[] = {"CPU", "GPU", "RAM"};
  static const unsigned memory_names[] = {T_monitor_ram_used, T_monitor_ram_some, T_monitor_ram_full};
  control_card(x, y, w, 105);
  label(x + 12, y + 9, page == MEMORY ? tr(memory_names[k]) : names[k], DIM, 1, x + w - 6);
  if (page == DEVICE && k == 0)
    control_icon_action(cpu_chart_shortcut(x,y,w),IC_MONITOR,T_cpu_cores,false);
  float v = samples ? charts[k][HISTORY - 1] : -1;
  char txt[24];
  if (v >= 0)
    snprintf(txt, sizeof txt, page == MEMORY && k > 0 ? "%.2f %%" : "%.1f %%", (double)v);
  else
    snprintf(txt, sizeof txt, "—");
  label(x + 12, y + 31, txt, INK, 2, x + w - 6);
  int cw = w - 24;
  int height = 30;
  if (page == MEMORY && k > 0) {
    height = 23;
    if (v >= 0) {
      snprintf(txt,sizeof txt,"0–%.0f %%",(double)maximum);
      int right = x+w-12;
      label(right-text_width(txt),y+55,txt,DIM,1,right);
    }
  }
  rect(x + 12, y + 92, cw, 1, 0xc8d0d5);
  for (int j = HISTORY - samples; j < HISTORY; j++) {
    float pt = charts[k][j];
    if (pt < 0 || pt > 100)
      continue;
    int a = j * cw / HISTORY, b = (j + 1) * cw / HISTORY,
        bar = (int)(pt * height / maximum) + 1;
    rect(x + 12 + a, y + 92 - bar, b - a > 1 ? b - a - 1 : 1, bar,
         chart_ink[k]);
  }
}
static float memory_pressure_scale(void) {
  float peak = 0;
  for (int k = 1; k < 3; ++k)
    for (int i = HISTORY-samples; i < HISTORY; ++i)
      if (charts[k][i] > peak) peak = charts[k][i];
  static const float scales[] = {1,5,20,100};
  for (size_t i = 0; i < sizeof scales / sizeof *scales; ++i)
    if (peak <= scales[i]) return scales[i];
  return 100;
}
static int skip_chart_rows(int length) {
  return page == MEMORY ? (length < 3 ? length : 3) : 0;
}
static int view_count(void) {
  int length = receiving && pending ? pending : count;
  return length-skip_chart_rows(length);
}
static int view_total(void) {
  int length = receiving && pending ? batch_total : total;
  return length-skip_chart_rows(length);
}
static const struct Row *view_rows(void) {
  const struct Row *data = receiving && pending ? batch : rows;
  int length = receiving && pending ? pending : count;
  return data ? data+skip_chart_rows(length) : NULL;
}
static struct ListView source_list(int h) {
  return list_view((struct ControlRect){7,47,SIDE_W-31,h-96},35);
}
static int monitor_row_height(void) { return strcmp(selected, "local") && !inventory ? 46 : ROW_H; }
static int list_y(bool local) {
  int top = local ? (page == BOOT ? 55 : 173) : 101;
  return top + (*error && view_count() ? 43 : 0);
}
static struct ListView reading_list(int right, int h) {
  int top = list_y(!strcmp(selected,"local"));
  return list_view((struct ControlRect){CONTENT_X,top,right-SCROLL_ZONE-CONTENT_X,h-38-top},
                    monitor_row_height());
}

static const char *reading_label(const struct Row *row) {
  static const struct { const char *key; unsigned caption; } labels[] = {
    {"memory_used",T_monitor_ram_used}, {"memory_total",T_monitor_ram_total},
    {"memory_available",T_monitor_ram_available}, {"memory_available_estimated",T_monitor_ram_estimated},
    {"memory_free",T_monitor_ram_free}, {"memory_cache",T_monitor_ram_cache},
    {"memory_shared",T_monitor_ram_shared}, {"memory_slab_reclaimable",T_monitor_ram_reclaimable},
    {"memory_slab_unreclaimable",T_monitor_ram_unreclaimable}, {"memory_swap_used",T_monitor_swap_used},
    {"memory_swap_total",T_monitor_swap_total},
    {"boot_uptime",T_boot_uptime}, {"boot_awake",T_boot_awake}, {"boot_suspended",T_boot_suspended},
    {"boot_launch",T_boot_launch}, {"boot_splash",T_boot_splash}, {"boot_first",T_boot_first},
    {"boot_desktop",T_boot_desktop}, {"boot_vulkan",T_boot_vulkan}, {"boot_renderer",T_boot_renderer},
  };
  for (size_t i = 0; i < sizeof labels / sizeof *labels; ++i)
    if (!strcmp(row->key,labels[i].key)) return tr(labels[i].caption);
  return row->label;
}

void monitor_format_bytes(char *out,size_t capacity,uint64_t value) {
  static const char *const units[] = {"B","KiB","MiB","GiB","TiB","PiB","EiB"};
  double bytes = (double)value;
  size_t unit = 0;
  while (bytes >= 1024 && unit+1 < sizeof units / sizeof *units) {
    bytes /= 1024;
    ++unit;
  }
  snprintf(out,capacity,unit ? "%.2f %s" : "%.0f %s",bytes,units[unit]);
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
  control_detail_title(x, right, detail.label, T_back);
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
static struct ControlRect storage_button(int right) {
  int width = text_width(tr(T_storage_health))+39;
  return (struct ControlRect){right-width,40,width,36};
}
static int io_records(const struct Row **out) {
  // 健康頁逐台更新；已開啟的裝置在該次讀值送達前沿用上一份快照。
  if (receiving && pending) {
    if (!count || (health_page() && !live_device_page() && !*io_detail)) { *out = batch; return pending; }
    if (health_page() && page != CPU_CORES)
      for (int i = 0; i < pending; ++i)
        if (!strcmp(batch[i].key,"item") && !strcmp(batch[i].unit,io_detail)) {
          *out = batch;
          return pending;
        }
  }
  *out = rows;
  return count;
}
static const char *io_label(const char *key) {
  static const struct { const char *key; unsigned label; } labels[] = {
    {"mount", T_io_mount}, {"device", T_io_device}, {"fs", T_io_fs}, {"access", T_io_access},
    {"size", T_io_size}, {"used", T_io_used}, {"avail", T_io_avail}, {"read", T_io_read},
    {"write", T_io_write}, {"link", T_io_link}, {"rxrate", T_io_rxrate}, {"txrate", T_io_txrate},
    {"rx", T_io_rx}, {"tx", T_io_tx}, {"rxerr", T_io_rxerr}, {"txerr", T_io_txerr},
    {"wear", T_storage_wear}, {"wear_a", T_storage_wear_a}, {"wear_b", T_storage_wear_b},
    {"spare", T_storage_spare}, {"spare_limit", T_storage_spare_threshold},
    {"temperature", T_storage_temperature}, {"smart_warning", T_storage_warning_bits},
    {"media_errors", T_storage_media_errors}, {"power_hours", T_storage_power_hours},
    {"power_cycles", T_storage_power_cycles}, {"unsafe_shutdowns", T_storage_unsafe_shutdowns},
    {"reserve_state", T_storage_reserve}, {"health_query", T_storage_read},
    {"battery_model", T_battery_model}, {"battery_level", T_power_level}, {"battery_status", T_power_state},
    {"battery_maximum", T_battery_maximum}, {"battery_condition", T_battery_condition},
    {"battery_cycles", T_battery_cycles}, {"battery_full", T_battery_full_capacity}, {"battery_design", T_battery_design_capacity},
    {"thermal_device",T_io_device}, {"thermal_kind",T_thermal_kind}, {"thermal_mode",T_thermal_mode},
    {"thermal_policy",T_thermal_policy}, {"thermal_current",T_thermal_current},
    {"thermal_max_state",T_thermal_max_state}, {"thermal_transitions",T_thermal_transitions},
    {"thermal_chip",T_thermal_chip}, {"thermal_input_raw",T_thermal_input_raw},
    {"thermal_max_raw",T_thermal_max_raw}, {"thermal_crit_raw",T_thermal_crit_raw},
    {"thermal_alarm",T_thermal_alarm}, {"thermal_crit_alarm",T_thermal_crit_alarm},
    {"thermal_fault",T_thermal_fault}, {"thermal_rpm",T_thermal_rpm},
    {"thermal_min_rpm",T_thermal_min_rpm}, {"thermal_max_rpm",T_thermal_max_rpm},
    {"thermal_target_rpm",T_thermal_target_rpm},
    {"gpu_identifier",T_gpu_identifier}, {"gpu_driver",T_hardware_driver},
    {"gpu_pci",T_gpu_pci}, {"gpu_ids",T_gpu_ids}, {"gpu_nodes",T_gpu_nodes},
    {"gpu_source",T_gpu_source}, {"gpu_runtime",T_gpu_runtime},
    {"gpu_utilization",T_gpu_utilization}, {"gpu_memory_busy",T_gpu_memory_busy},
    {"gpu_vram",T_gpu_vram}, {"gpu_gtt",T_gpu_gtt},
    {"gpu_clock",T_gpu_clock}, {"gpu_requested_clock",T_gpu_requested_clock},
    {"gpu_temperature_source",T_gpu_temperature_source}
  };
  for (size_t i = 0; i < sizeof labels / sizeof *labels; i++)
    if (!strcmp(key, labels[i].key)) return tr(labels[i].label);
  if (!strcmp(key, "ipv4")) return "IPv4";
  if (!strcmp(key, "ipv6")) return "IPv6";
  if (!strcmp(key, "mac")) return "MAC";
  return key;
}
static unsigned storage_label(const char *state) {
  if (!strcmp(state,"quiet")) return T_storage_no_warnings;
  if (!strcmp(state,"permission")) return T_storage_permission;
  if (!strcmp(state,"missing")) return T_storage_missing;
  if (!strcmp(state,"exceeded")) return T_storage_exceeded;
  if (!strcmp(state,"worn")) return T_storage_worn;
  if (!strcmp(state,"unavailable")) return T_monitor_unavailable;
  return state_label(state);
}
unsigned monitor_battery_status_label(const char *status) {
  if (!strcmp(status,"Charging")) return T_charging;
  if (!strcmp(status,"Discharging")) return T_discharging;
  if (!strcmp(status,"Full")) return T_battery_full;
  if (!strcmp(status,"Not charging")) return T_not_charging;
  return T_unknown;
}
static const char *battery_condition(const char *value) {
  static const struct { const char *value; unsigned caption; } labels[] = {
    {"Good",T_monitor_ok}, {"Overheat",T_battery_overheat}, {"Hot",T_battery_overheat},
    {"Dead",T_battery_dead}, {"Over voltage",T_battery_over_voltage}, {"Cold",T_battery_cold},
    {"Over current",T_battery_over_current}, {"Unspecified failure",T_battery_fault},
    {"Watchdog timer expire",T_battery_watchdog}, {"Safety timer expire",T_battery_safety_timer},
    {"Calibration required",T_battery_calibration}, {"Warm",T_battery_warm}, {"Cool",T_battery_cool},
    {"Unknown",T_unknown}
  };
  for (size_t i = 0; i < sizeof labels/sizeof *labels; ++i)
    if (!strcmp(value,labels[i].value)) return tr(labels[i].caption);
  return value;
}
static unsigned thermal_kind(const char *value) {
  if (!strcmp(value,"zone")) return T_thermal_zone;
  if (!strcmp(value,"hwmon")) return T_thermal_sensor;
  if (!strcmp(value,"cooling")) return T_thermal_cooling;
  if (!strcmp(value,"fan")) return T_thermal_fan;
  return T_unknown;
}
static unsigned gpu_power_label(const char *state) {
  if (!strcmp(state,"active")) return T_proc_gpu_active;
  if (!strcmp(state,"suspended") || !strcmp(state,"suspending")) return T_gpu_suspended;
  if (!strcmp(state,"resuming")) return T_gpu_resuming;
  return T_unknown;
}
static const char *io_value(const struct Row *r) {
  if (page == STORAGE &&
      (!strcmp(r->key,"health_query") || !strcmp(r->key,"reserve_state") ||
       !strcmp(r->value,"unknown") || !strcmp(r->value,"exceeded")))
    return tr(storage_label(r->value));
  if (page == BATTERY) {
    if (!*r->value) return tr(T_unknown);
    if (!strcmp(r->key,"battery_status")) return tr(monitor_battery_status_label(r->value));
    if (!strcmp(r->key,"battery_condition")) return battery_condition(r->value);
  }
  if (page == THERMALS) {
    if (!*r->value) return tr(T_unknown);
    if (!strcmp(r->key,"thermal_kind")) return tr(thermal_kind(r->value));
    if (!strcmp(r->key,"thermal_alarm") || !strcmp(r->key,"thermal_crit_alarm") ||
        !strcmp(r->key,"thermal_fault"))
      return tr(!strcmp(r->value,"1") ? T_thermal_flag_on :
                !strcmp(r->value,"0") ? T_thermal_flag_off : T_unknown);
    if (!strcmp(r->key,"thermal_mode")) {
      if (!strcmp(r->value,"enabled")) return tr(T_thermal_enabled);
      if (!strcmp(r->value,"disabled")) return tr(T_thermal_disabled);
    }
  }
  if (page == GPU_DEVICES) {
    if (!*r->value) return tr(T_unknown);
    if (!strcmp(r->key,"gpu_runtime")) return tr(gpu_power_label(r->value));
  }
  if (!strcmp(r->key, "access")) return tr(!strcmp(r->value, "ro") ? T_io_ro : T_io_rw);
  if (!strcmp(r->key, "link")) {
    if (!strcmp(r->value, "up")) return tr(T_connected);
    if (!strcmp(r->value, "down") || !strcmp(r->value, "lowerlayerdown")) return tr(T_disconnected);
    if (!strcmp(r->value, "unknown")) return tr(T_unknown);
  }
  return r->value;
}
enum { CPU_DETAIL_FIELDS = 14, CPU_POLICY_INDEX = 3 };
struct CpuField { unsigned title; const char *value; };
static unsigned cpu_state_label(const char *state) {
  if (!strcmp(state,"online")) return T_cpu_online;
  if (!strcmp(state,"offline")) return T_cpu_offline;
  return T_unknown;
}
static int cpu_fields(const struct Row *core,const struct Row *policy,struct CpuField *out) {
  const struct CpuField usage[] = {
    {T_proc_state,tr(cpu_state_label(core->state))}, {T_cpu_busy,core->value},
    {T_cpu_idle,core->limits[0]}, {T_cpu_iowait,core->limits[1]}, {T_cpu_steal,core->limits[2]},
    {T_cpu_policy,core->limits[CPU_POLICY_INDEX]},
  };
  int used = sizeof usage/sizeof *usage;
  if (out) memcpy(out,usage,sizeof usage);
  if (!policy) return used;
  const struct CpuField clocks[] = {
    {T_hardware_driver,policy->value}, {T_cpu_governor,policy->unit},
    {T_cpu_scaling_clock,policy->limits[0]}, {T_cpu_hardware_clock,policy->limits[1]},
    {T_cpu_scaling_min,policy->limits[2]}, {T_cpu_scaling_max,policy->limits[3]},
    {T_cpu_hardware_min,policy->limits[4]}, {T_cpu_hardware_max,policy->limits[5]},
  };
  if (out) memcpy(out+used,clocks,sizeof clocks);
  return used+(int)(sizeof clocks/sizeof *clocks);
}
struct IoPageLayout {
  const struct Row *records, *group, *policy;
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
  if (*io_detail && v.group) {
    if (page == CPU_CORES) {
      const char *policy_id = v.group->limits[CPU_POLICY_INDEX];
      for (int i = 0; *policy_id && i < length; ++i) {
        const struct Row *r = &v.records[i];
        if (!strcmp(r->key,"cpu_policy") && !strcmp(r->label,policy_id)) { v.policy = r; break; }
      }
      v.begin = 0;
      v.end = v.count = cpu_fields(v.group,v.policy,NULL);
    } else v.count = v.end-v.begin;
  }
  v.actions = page == DISKS && v.group && !strcmp(v.group->state,"mount_path");
  v.visible = io_list(0,h,v.height,v.actions).rows;
  io_top = (int)scroll_step((size_t)io_top,scroll_last((size_t)v.count,(size_t)v.visible),0);
  if (health_page() && !*io_detail && health_query.cursor >= v.count)
    health_query.cursor = v.count > 0 ? v.count-1 : 0;
  return v;
}
static void draw_cpu_usage(struct ControlRect card,const struct Row *r) {
  int right = card_details_rect(card).x-10;
  unsigned state = cpu_state_label(r->state);
  const char *summary = *r->value ? r->value : tr(state == T_cpu_offline ? state : T_unknown);
  label(card.x+12,card.y+33,summary,DIM,1,right);
  int left = card.x+98;
  if (!*r->value || right-left < 34) return;
  char *end;
  float reading = strtof(r->value,&end);
  if (end == r->value || strcmp(end,"%") || !(reading >= 0 && reading <= 100)) return;
  rounded(left,card.y+39,right-left,6,3,LINE);
  int filled = (int)((right-left)*reading/100.0f+0.5f);
  if (filled > 0) rounded(left,card.y+39,filled,6,filled < 6 ? filled/2 : 3,ACCENT);
}
static void draw_io(int x, int right, int h) {
  struct IoPageLayout v = io_layout(h);
  struct ListView list = io_list(right,h,v.height,v.actions);
  int row_right = x+list.area.w;
  const bool health = health_page(), health_button = page == DISKS && !*io_detail;
  unsigned title = page == STORAGE ? T_storage_health : page_labels[page];
  unsigned subtitle = *io_detail ? T_card_details : page == STORAGE ? T_storage_devices :
                      page == BATTERY ? T_battery_sources :
                      page == THERMALS ? T_thermal_sources :
                      page == GPU_DEVICES ? T_gpu_utilization :
                      page == CPU_CORES ? T_cpu_busy :
                      page == DISKS ? T_io_mounts : T_io_interfaces;
  control_detail_title(x, right - 38, v.group ? v.group->label : tr(title), *io_detail || page == STORAGE ? T_back : 0);
  struct ControlRect health_action = storage_button(right);
  label(x,54,tr(subtitle),DIM,1,health_button ? health_action.x-8 : right);
  if (health_button)
    control_action(health_action.x,health_action.y,health_action.w,IC_MONITOR,tr(T_storage_health),false);
  if (querying) linux_activity(right - 26, 17, ACCENT);
  else control_icon_action((struct ControlRect){right-34,10,34,34},IC_RELOAD,T_hardware_refresh,false);
  if (v.actions) {
    struct ControlRect open = io_mount_button(right,false), analyze = io_mount_button(right,true);
    control_action(open.x,open.y,open.w,IC_FOLDER,tr(T_io_open_mount),!io_analyze_selected);
    control_action(analyze.x,analyze.y,analyze.w,IC_USAGE,tr(T_files_info_largest),io_analyze_selected);
  }
  if (!v.count) {
    unsigned msg = *error ? T_monitor_unavailable : querying ? T_monitor_loading :
                   *io_detail && !v.group ? T_io_gone : page == STORAGE ? T_storage_empty :
                   page == BATTERY ? T_battery_empty : page == THERMALS ? T_thermal_empty :
                   page == GPU_DEVICES ? T_gpu_empty : T_monitor_no_reading;
    label(x,list.area.y+8,tr(msg),DIM,1,right);
    return;
  }
  int displayed = 0, index = 0;
  bool cpu_detail = page == CPU_CORES && v.group;
  struct CpuField fields[CPU_DETAIL_FIELDS];
  if (cpu_detail) cpu_fields(v.group,v.policy,fields);
  for (int i = v.begin; i < v.end && displayed < v.visible; i++) {
    const struct Row *r = cpu_detail ? NULL : &v.records[i];
    if (!*io_detail && strcmp(r->key, "item")) continue;
    if (index++ < io_top) continue;
    struct ControlRect row = list_view_row(list,displayed++);
    int y = row.y;
    if (*io_detail) {
      int middle = x+(row_right-x)/(health ? 2 : 3);
      list_view_row_draw(row,false,(io_top+displayed-1)%2!=0);
      if (cpu_detail) {
        label(x,y+6,tr(fields[i].title),DIM,1,middle-4);
        label(middle,y+6,*fields[i].value ? fields[i].value : tr(T_unknown),INK,1,row_right);
        continue;
      }
      char threshold[164];
      const char *caption = io_label(r->key);
      if (page == THERMALS && !strcmp(r->key,"thermal_trip")) {
        snprintf(threshold,sizeof threshold,"%s %s",tr(T_thermal_trip),r->label);
        caption = threshold;
      }
      label(x,y+6,caption,DIM,1,middle-4);
      label(middle,y+6,io_value(r),INK,1,row_right);
    } else {
      struct ControlRect card = {x,y,list.area.w,v.height-4};
      control_card(card.x, card.y, card.w, card.h);
      if (health && health_query.cursor == index-1)
        control_row(card.x+1,card.y+1,card.w-2,card.h-2,true);
      label(x+12,y+7,r->label,INK,1,row_right-10);
      if (page == THERMALS) {
        char summary[200];
        bool fault = !strcmp(r->state,"fault");
        snprintf(summary,sizeof summary,"%s · %s",tr(thermal_kind(r->limits[0])),
                 fault ? tr(T_thermal_fault) : *r->value ? r->value : tr(T_unknown));
        if (*r->state && !fault) {
          size_t used = strlen(summary);
          snprintf(summary+used,sizeof summary-used," · %s",tr(state_label(r->state)));
        }
        label(x+12,y+34,summary,state_color(fault ? "critical" : r->state),1,card_details_rect(card).x-8);
      } else if (page == GPU_DEVICES) {
        unsigned power = gpu_power_label(r->state);
        const char *summary = *r->value ? r->value : tr(power == T_proc_gpu_active ? T_unknown : power);
        label(x+12,y+34,summary,DIM,1,card_details_rect(card).x-8);
      } else if (page == CPU_CORES) {
        draw_cpu_usage(card,r);
      } else if (health) {
        char summary[160];
        snprintf(summary,sizeof summary,"%s · %s",*r->value ? r->value : tr(T_unknown),
                 tr(storage_label(r->state)));
        label(x+12,y+34,summary,state_color(!strcmp(r->state,"worn") ? "warning" : r->state),
              1,card_details_rect(card).x-8);
      } else label(x+12,y+34,r->value,DIM,1,card_details_rect(card).x-8);
      control_details(card, tr(T_card_details));
    }
  }
  scroll_bar_draw(scroll_bar((struct ControlRect){right-22,list.area.y,22,list.area.h},
                             (size_t)v.count,(size_t)v.visible,(size_t)io_top),
                  &monitor_scroll_input[MONITOR_DATA_PANE]);
  char range[64];
  snprintf(range, sizeof range, "%d–%d / %d", io_top + 1, io_top + displayed, v.count);
  label(x, h - 30, range, DIM, 1, right - 94);
  if (*error) label(x+150,h-30,tr(T_monitor_stale),DIM,1,right-12);
  else if (health && !*io_detail && health_query.limited)
    label(x+150,h-30,tr(page == THERMALS ? T_thermal_limited :
                        page == GPU_DEVICES ? T_gpu_limit :
                        page == CPU_CORES ? T_cpu_cores_limited : T_storage_limited),DIM,1,right-12);
}
static bool io_back(void) {
  if (*io_detail) {
    io_detail[0] = 0;
    io_top = offset;
    return true;
  }
  if (page != STORAGE) return false;
  page = DISKS;
  start(false);
  return true;
}
static void io_pick(const struct IoPageLayout *view, int index) {
  for (int i = 0, n = index; i < view->end; i++) {
    const struct Row *r = &view->records[i];
    if (strcmp(r->key,"item") || n-- != 0) continue;
    snprintf(io_detail,sizeof io_detail,"%s",r->unit);
    health_query.cursor = index;
    io_analyze_selected = false;
    offset = io_top; io_top = 0;
    scroll_bar_show(&monitor_scroll_input[MONITOR_DATA_PANE],hal.millis());
    return;
  }
}
static void open_storage(void) {
  page = STORAGE;
  start(false);
}
static void tap_io(int x, int y, int right, int h) {
  if (page == DISKS && !*io_detail && control_contains(storage_button(right),x,y)) {
    open_storage();
    return;
  }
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
  if (!*io_detail && row >= 0) io_pick(&v,io_top+row);
}

static struct ListView service_list(int right,int h) {
  return list_view((struct ControlRect){CONTENT_X,96,right-SCROLL_ZONE-CONTENT_X,h-136},58);
}
static struct ControlRect service_search_field(int right) {
  return (struct ControlRect){CONTENT_X,52,right-CONTENT_X,34};
}
static struct ControlRect service_clear_search(struct ControlRect field) {
  return (struct ControlRect){field.x+field.w-34,field.y,34,field.h};
}
static bool service_matches(const struct Row *service) {
  return !strcmp(service->key,"service") && (!*service_filter || strcasestr(service->label,service_filter));
}
static size_t service_count(void) {
  const struct Row *records;
  int length = io_records(&records);
  size_t matched = 0;
  for (int i = 0; i < length; ++i)
    if (service_matches(&records[i])) ++matched;
  return matched;
}
static const struct Row *selected_service(void) {
  if (!*service_detail) return NULL;
  const struct Row *records;
  int length = io_records(&records);
  for (int i = 0; i < length; ++i)
    if (!strcmp(records[i].key,"service") && !strcmp(records[i].unit,service_detail)) return &records[i];
  return NULL;
}
static bool service_manageable(const struct Row *r) { return r && !strcmp(r->limits[2],"manage"); }
static void perform_service_action(void) {
  if (!service_manageable(selected_service()) || strcmp(service_detail,service_control.id) ||
      !window_get(WIN_MONITOR)->open || page != SERVICES || form || log_view.open) {
    service_control.notice = T_services_gone;
    return;
  }
  char *args[] = {"agenticos-monitor","service-control",(char *)service_actions[service_control.choice].command,
                  service_control.id,"--id",NULL};
  int reply = -1;
  service_control.child = start_helper(MONITOR_CLI_PATH,args,&reply,false,true,-1);
  if (reply >= 0) close(reply);
  service_control.notice = service_control.child > 0 ? 0 : T_services_control_failed;
}
static void authorize_service_action(const struct Row *r,unsigned choice) {
  if (!service_manageable(r) || monitor_service_action_pending() || screen_guard_active()) return;
  snprintf(service_control.id,sizeof service_control.id,"%s",r->unit);
  service_control.choice = choice;
  service_control.notice = screen_guard_authorize(service_actions[choice].caption,r->label,perform_service_action) ?
                           0 : T_services_control_admin;
  desktop_invalidate();
}
static struct ControlRect service_action_button(int x,int right,int h,unsigned choice) {
  int width = (right-x-16)/SERVICE_ACTIONS;
  if (width > 148) width = 148;
  return (struct ControlRect){x+(int)choice*(width+8),h-81,width,36};
}
static void draw_service_actions(const struct Row *r,int x,int right,int h) {
  if (!service_manageable(r)) {
    label(x,h-68,tr(T_services_control_unsupported),DIM,1,right);
    return;
  }
  if (monitor_service_action_pending()) {
    linux_activity(x+4,h-75,ACCENT);
    label(x+28,h-68,tr(T_services_control_working),DIM,1,right);
    return;
  }
  for (unsigned i = 0; i < SERVICE_ACTIONS; ++i) {
    struct ControlRect b = service_action_button(x,right,h,i);
    bool focused = service_control.focus == (int)i && window_focus() == WIN_MONITOR;
    control_face(b.x,b.y,b.w,b.h,focused);
    row_label(b.x+6,b.y,b.w-12,b.h,tr(service_actions[i].caption),focused ? PAPER : INK,1,true);
  }
}
static unsigned service_state(const char *state) {
  if (!strcmp(state,"running")) return T_services_running;
  if (!strcmp(state,"stopped")) return T_services_stopped;
  if (!strcmp(state,"failed")) return T_services_failed;
  if (!strcmp(state,"changing")) return T_services_changing;
  return T_unknown;
}
static unsigned service_color(unsigned state) {
  if (state == T_services_running) return state_color("ok");
  if (state == T_services_failed) return state_color("critical");
  if (state == T_services_changing) return state_color("warning");
  return DIM;
}
static const char *service_configuration(const struct Row *r) {
  if (!strcmp(r->value,"?")) return tr(T_unknown);
  if (!*r->value) return tr(T_services_unassigned);
  if (!strcmp(r->limits[0],"BusyBox init")) {
    if (!strcmp(r->value,"sysinit")) return tr(T_services_init);
    if (!strcmp(r->value,"wait")) return tr(T_services_wait);
    if (!strcmp(r->value,"once")) return tr(T_services_once);
    if (!strcmp(r->value,"respawn")) return tr(T_services_respawn);
    if (!strcmp(r->value,"askfirst")) return tr(T_services_askfirst);
  }
  return r->value;
}
static void draw_service_detail(const struct Row *r,int x,int right,int h) {
  if (!r) {
    label(x,66,tr(querying ? T_monitor_loading : T_services_gone),DIM,1,right);
    return;
  }
  const int split = x+(right-x)/3;
  const unsigned state = service_state(r->state);
  const unsigned labels[] = {T_services_manager,T_proc_state,T_services_state_detail,T_services_activation};
  const char *raw_state = r->limits[1];
  bool show_pid = false;
  if (!strcmp(r->limits[0],"BusyBox init")) {
    if (!strncmp(raw_state,"PID ",4)) { raw_state += 4; show_pid = true; }
    else if (!strcmp(raw_state,"not_observed")) raw_state = tr(T_services_not_observed);
    else if (!strcmp(raw_state,"prior_process_ended")) raw_state = tr(T_services_prior_process_ended);
  }
  const char *values[] = {r->limits[0],tr(state),raw_state,service_configuration(r)};
  int value_width = right-14-split;
  if (value_width < 1) return;
  int bottom = 207+20*(text_width(values[3])/value_width);
  if (bottom > h-91) bottom = h-91;
  control_card(x,57,right-x,bottom-57);
  for (int i = 0; i < 4; ++i) {
    int y = 68+i*35;
    if (y+22 >= bottom) break;
    label(x+11,y+6,i == 2 && show_pid ? "PID" : tr(labels[i]),DIM,1,split-6);
    if (i < 3) {
      label(split,y+6,*values[i] ? values[i] : "—",i == 1 ? service_color(state) : INK,1,right-10);
      rect(x+9,y+28,right-x-18,1,LINE);
    } else wrap(split,y+6,right-10,values[i],y,bottom-5,INK);
  }
}

enum { LOG_FOOT = 43 };
static int log_body_top(void) { return page == KERNEL_LOGS ? 163 : 87; }
static struct ControlRect log_copy_button(int right) {
  return (struct ControlRect){right-185,8,139,36};
}
static struct ScrollBar log_view_bar(int right,int h) {
  if (log_view.measured_right != right) {
    log_view.measured_right = right;
    log_view.extent = log_view.used ? (size_t)wrap(CONTENT_X+10,0,right-33,log_view.body,1,0,INK) : 0;
  }
  int top = log_body_top(), visible = h-top-LOG_FOOT;
  if (visible < 0) visible = 0;
  return scroll_bar((struct ControlRect){right-22,top,20,visible},
                    log_view.extent,(size_t)visible,log_view.top);
}
static void draw_log_body(int x,int right,int h) {
  int top = log_body_top();
  bool kernel = page == KERNEL_LOGS;
  label(x,kernel ? 138 : 56,tr(kernel ? T_kernel_log_columns : T_services_logs),DIM,1,right);
  control_card(x,top-8,right-x,h-top-25);
  const int bottom = h-LOG_FOOT;
  if (log_view.used) {
    struct ScrollBar bar = log_view_bar(right,h);
    if (log_view.follow_latest || log_view.top > bar.last) log_view.top = bar.last;
    wrap(x+10,top-(int)log_view.top,right-33,log_view.body,top,bottom,INK);
    scroll_bar_draw(log_view_bar(right,h),&monitor_scroll_input[MONITOR_DATA_PANE]);
  } else {
    const char *message = *log_view.error ? log_view.error :
      tr(querying ? T_monitor_loading : kernel ? T_kernel_log_empty : T_services_logs_empty);
    wrap(x+10,top+8,right-13,message,top,bottom,DIM);
  }
  if (log_view.limited) label(x,h-27,tr(T_services_logs_limited),DIM,1,right);
}

static struct ControlRect kernel_search_field(int right) { return service_search_field(right-116); }
static struct ControlRect kernel_search_button(int right) {
  return (struct ControlRect){right-106,52,106,34};
}
static struct ControlRect kernel_level_button(int right,unsigned level) {
  int width = (right-CONTENT_X-16)/KERNEL_LOG_LEVELS;
  return (struct ControlRect){CONTENT_X+(width+8)*(int)level,93,width,34};
}
static void draw_kernel_logs(int x,int right,int h) {
  struct ControlRect copy = log_copy_button(right);
  bool can_copy = log_view.done && log_view.used;
  control_detail_title(x,can_copy || log_view.permission ? copy.x-10 : right-38,tr(T_kernel_logs), 0);
  if (can_copy) control_action(copy.x,copy.y,copy.w,IC_COPY,tr(T_clipboard_copy),false);
  if (log_view.permission) control_action(copy.x,copy.y,copy.w,IC_LOCK,tr(T_kernel_log_admin),false);
  if (querying) linux_activity(right-26,17,ACCENT);
  else control_icon_action((struct ControlRect){right-34,10,34,34},IC_RELOAD,T_hardware_refresh,false);
  struct ControlRect field = kernel_search_field(right), search = kernel_search_button(right);
  bool focused = kernel_focused && window_focus() == WIN_MONITOR;
  control_field(field.x,field.y,field.w,field.h,focused);
  input_draw_line(field.x+10,field.y+9,field.x+field.w-9,kernel_filter,tr(T_kernel_log_filter),focused);
  control_action(search.x,search.y,search.w,IC_SEARCH,tr(T_files_search),false);
  for (unsigned i = 0; i < KERNEL_LOG_LEVELS; ++i) {
    struct ControlRect level = kernel_level_button(right,i);
    button(level.x,level.y,level.w,tr(log_level_labels[i]),kernel_level == i);
  }
  if (kernel_admin)
    label(right-140,138,tr(T_kernel_log_admin_active),DIM,1,right);
  draw_log_body(x,right,h);
}
static void tap_kernel_logs(int x,int y,int right) {
  if (y < 46 && x >= right-38) request_log();
  else if (log_view.permission && control_contains(log_copy_button(right),x,y)) authorize_kernel_log();
  else if (log_view.done && log_view.used && control_contains(log_copy_button(right),x,y)) {
    monitor_end_search();
    clipboard_copy(log_view.body);
  } else if (control_contains(kernel_search_field(right),x,y)) monitor_find();
  else if (control_contains(kernel_search_button(right),x,y)) monitor_accept_search();
  else {
    for (unsigned i = 0; i < KERNEL_LOG_LEVELS; ++i) {
      if (!control_contains(kernel_level_button(right,i),x,y)) continue;
      kernel_level = i;
      monitor_accept_search();
      break;
    }
  }
}

static void draw_services(int x,int right,int h) {
  const struct Row *current = selected_service();
  bool action = log_view.open ? log_view.done && log_view.used : current != NULL;
  struct ControlRect action_box = log_copy_button(right);
  control_detail_title(x,action ? action_box.x-10 : right-38,current ? current->label : tr(T_monitor_services), *service_detail != 0 ? T_back : 0);
  if (action) control_action(action_box.x,action_box.y,action_box.w,
                             log_view.open ? IC_COPY : IC_CONSOLE,
                             tr(log_view.open ? T_clipboard_copy : T_services_logs),false);
  if (querying) linux_activity(right-26,17,ACCENT);
  else control_icon_action((struct ControlRect){right-34,10,34,34},IC_RELOAD,T_hardware_refresh,false);
  if (log_view.open) { draw_log_body(x,right,h); return; }
  if (*service_detail) {
    draw_service_detail(current,x,right,h);
    if (current) draw_service_actions(current,x,right,h);
    if (service_control.notice && !strcmp(service_detail,service_control.id))
      label(x,h-29,tr(service_control.notice),INK,1,right);
    else if (*error) label(x,h-29,tr(T_monitor_stale),DIM,1,right);
    else updated_at(x,h-29,right,last_sample);
    return;
  }
  if (strcmp(applied_service_filter,service_filter)) {
    snprintf(applied_service_filter,sizeof applied_service_filter,"%s",service_filter);
    offset = 0;
  }
  struct ControlRect field = service_search_field(right);
  bool focused = service_focused && window_focus() == WIN_MONITOR;
  control_field(field.x,field.y,field.w,field.h,focused);
  linux_icon(IC_SEARCH,field.x+9,field.y+9,16,DIM,0);
  int text_end = field.x+field.w-8;
  if (*service_filter) {
    struct ControlRect clear = service_clear_search(field);
    linux_icon(IC_CLOSE,clear.x+7,clear.y+9,16,DIM,0);
    control_hint(clear,T_hint_clear_search);
    text_end = clear.x;
  }
  input_draw_line(field.x+33,field.y+9,text_end,service_filter,tr(T_services_search),focused);
  const struct ListView list = service_list(right,h);
  size_t total_services = service_count();
  if (!total_services) {
    const char *message = *error && !view_count() ? error : querying && !view_count() ?
      tr(T_monitor_loading) : tr(*service_filter ? T_services_no_matches : T_monitor_no_reading);
    wrap(x,list.area.y+8,right,message,list.area.y,h-42,DIM);
    if (*error && view_count()) label(x,h-29,tr(T_monitor_stale),DIM,1,right);
    return;
  }
  offset = (int)scroll_step((size_t)offset,scroll_last(total_services,(size_t)list.rows),0);
  const struct Row *records;
  int length = io_records(&records), visited = 0, shown = 0;
  for (int i = 0; i < length && shown < list.rows; ++i) {
    const struct Row *r = &records[i];
    if (!service_matches(r) || visited++ < offset) continue;
    struct ControlRect card = list_view_row(list,shown++);
    card.h -= 4;
    control_card(card.x,card.y,card.w,card.h);
    control_details(card,tr(T_card_details));
    label(card.x+11,card.y+6,r->label,INK,1,card.x+card.w-9);
    unsigned state = service_state(r->state);
    label(card.x+11,card.y+30,tr(state),service_color(state),1,card_details_rect(card).x-8);
  }
  scroll_bar_draw(scroll_bar((struct ControlRect){right-22,list.area.y,22,list.area.h},
                  total_services,(size_t)list.rows,(size_t)offset),&monitor_scroll_input[MONITOR_DATA_PANE]);
  if (*error) label(x,h-29,tr(T_monitor_stale),DIM,1,right);
  else {
    char range[64];
    snprintf(range,sizeof range,"%d–%d / %zu",offset+1,offset+shown,total_services);
    label(x,h-29,range,DIM,1,right);
  }
}
static void tap_services(int x,int y,int right,int h) {
  if (log_view.open) {
    if (y < 46 && x >= right-38) request_log();
    else if (y < 48 && x < SIDE_W+62) start(false);
    else if (log_view.done && log_view.used && control_contains(log_copy_button(right),x,y))
      clipboard_copy(log_view.body);
    return;
  }
  if (y < 46 && x >= right-38) { start(false); return; }
  if (*service_detail) {
    const struct Row *r = selected_service();
    if (y < 48 && x < SIDE_W+62) {
      service_detail[0] = 0;
      service_control.focus = -1;
    } else if (r && control_contains(log_copy_button(right),x,y)) request_log();
    else if (service_manageable(r) && !monitor_service_action_pending())
      for (unsigned i = 0; i < SERVICE_ACTIONS; ++i)
        if (control_contains(service_action_button(CONTENT_X,right,h,i),x,y)) {
          service_control.focus = (int)i;
          authorize_service_action(r,i);
          break;
        }
    return;
  }
  struct ControlRect search = service_search_field(right);
  if (*service_filter && control_contains(service_clear_search(search),x,y)) {
    desktop_discard_input();
    service_filter[0] = 0;
    offset = 0;
    monitor_find();
    return;
  }
  if (control_contains(search,x,y)) { monitor_find(); return; }
  int row = list_view_hit(service_list(right,h),x,y);
  if (row < 0) return;
  const struct Row *records;
  int length = io_records(&records), target = offset+row;
  for (int i = 0; i < length; ++i)
    if (service_matches(&records[i]) && target-- == 0) {
      monitor_end_search();
      snprintf(service_detail,sizeof service_detail,"%s",records[i].unit);
      service_control.focus = -1;
      break;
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
  if (log_view.open) return log_view_bar(right,h);
  struct ListView list;
  size_t count, first;
  if (io_page()) {
    struct IoPageLayout layout = io_layout(h);
    list = io_list(right,h,layout.height,layout.actions);
    count = (size_t)layout.count;
    first = (size_t)io_top;
  } else if (page == SERVICES) {
    list = service_list(right,h);
    count = *service_detail ? 0 : service_count();
    first = (size_t)offset;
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
  if (log_view.open) return log_view.top;
  if (page == PROCESSES) return process_view_position();
  return (size_t)(io_page() ? io_top : offset);
}
static void monitor_scroll_to(enum MonitorPane pane, size_t first, int w, int h) {
  if (pane == MONITOR_SOURCES_PANE) top_source = (int)first;
  else if (log_view.open) { log_view.follow_latest = false; log_view.top = first; }
  else if (page == PROCESSES) process_view_scroll_to(first,w-15-CONTENT_X,h);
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
  if (log_view.open && pane == MONITOR_DATA_PANE)
    lines = lines < -32768 ? -655360 : lines > 32768 ? 655360 : lines*20;
  monitor_scroll_to(pane,scroll_step(monitor_scroll_position(pane),bar.last,lines),w,h);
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
    monitor_scroll_to(scroll_capture,goal,w,h);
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
  if (page == PROCESSES && process_view_key(key,reverse,w-15-CONTENT_X,h)) return true;
  if (page == DISKS && !*io_detail && key == KEY_F6) {
    open_storage();
    return true;
  }
  if (health_page() && !*io_detail &&
      (key == KEY_UP || key == KEY_DOWN || key == KEY_ENTER || key == KEY_KP_ENTER)) {
    struct IoPageLayout layout = io_layout(h);
    if (!layout.count) return true;
    if (key == KEY_ENTER || key == KEY_KP_ENTER) io_pick(&layout,health_query.cursor);
    else {
      health_query.cursor = (int)scroll_step((size_t)health_query.cursor,(size_t)layout.count-1,key == KEY_UP ? -1 : 1);
      if (health_query.cursor < io_top) io_top = health_query.cursor;
      else if (layout.visible && health_query.cursor >= io_top+layout.visible)
        io_top = health_query.cursor-layout.visible+1;
      scroll_bar_show(&monitor_scroll_input[MONITOR_DATA_PANE],hal.millis());
    }
    desktop_invalidate();
    return true;
  }
  if (page == SERVICES && !log_view.open && service_manageable(selected_service()) &&
      !monitor_service_action_pending()) {
    if (key == KEY_TAB) {
      int current = service_control.focus;
      service_control.focus = current < 0 ? (reverse ? SERVICE_ACTIONS-1 : 0) :
                              (current+(reverse ? SERVICE_ACTIONS-1 : 1))%SERVICE_ACTIONS;
      desktop_invalidate();
      return true;
    }
    if ((key == KEY_ENTER || key == KEY_KP_ENTER) && service_control.focus >= 0) {
      authorize_service_action(selected_service(),(unsigned)service_control.focus);
      return true;
    }
  }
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
    if (page == KERNEL_LOGS) {
      if (kernel_focused) monitor_end_search();
      else window_close(WIN_MONITOR);
      return true;
    }
    if (log_view.open) { start(false); return true; }
    if (page == SERVICES && (*service_detail || service_focused || *service_filter)) {
      if (*service_detail) { service_detail[0] = 0; service_control.focus = -1; }
      else {
        monitor_end_search();
        service_filter[0] = 0;
        offset = 0;
      }
      desktop_invalidate();
      return true;
    }
    bool back = io_page() ? io_back() : page == PROCESSES ? process_view_back() : showing_detail;
    if (back) showing_detail = false;
    else window_close(WIN_MONITOR);
  } else if (page == KERNEL_LOGS && !kernel_focused && (key == KEY_LEFT || key == KEY_RIGHT)) {
    kernel_level = (kernel_level+(key == KEY_LEFT ? KERNEL_LOG_LEVELS-1 : 1))%KERNEL_LOG_LEVELS;
    monitor_accept_search();
  } else if (page == KERNEL_LOGS && !kernel_focused && (key == KEY_ENTER || key == KEY_KP_ENTER) && log_view.permission) {
    authorize_kernel_log();
  } else if (key == KEY_F5) {
    if (log_view.open) request_log();
    else if (page != PROCESSES || !process_view_reload_resources()) start(false);
  } else {
    enum MonitorPane pane = MONITOR_DATA_PANE;
    struct ScrollBar bar = monitor_bar(pane,w,h);
    int lines = key == KEY_UP ? -1 : key == KEY_DOWN ? 1 : key == KEY_PAGEUP ? -(int)bar.visible :
                key == KEY_PAGEDOWN ? (int)bar.visible : 0;
    if (log_view.open && (key == KEY_UP || key == KEY_DOWN)) lines *= 20;
    if (lines || key == KEY_HOME || key == KEY_END) {
      size_t first = key == KEY_HOME ? 0 : key == KEY_END ? bar.last :
                     scroll_step(monitor_scroll_position(pane),bar.last,lines);
      if (bar.last) {
        monitor_scroll_to(pane,first,w,h);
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
    bool active = !strcmp(selected, source) && (i >= LOCAL_PAGES || (page == STORAGE ? DISKS : (int)page) == i);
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
  if (page == SERVICES) { draw_services(x,right,h); return; }
  if (page == KERNEL_LOGS) { draw_kernel_logs(x,right,h); return; }
  if (showing_detail) {
    draw_detail(x, right, h);
    if (querying) linux_activity(w - 42, 16, ACCENT);
    return;
  }
  bool local = !strcmp(selected, "local");
  int item_y = list_y(local);
  label(x, 14, local ? tr(page == BOOT ? T_boot_monitor : page_labels[page]) : selected, INK, 2, right - 45);
  if (querying) linux_activity(right - 26, 17, ACCENT);
  else control_icon_action((struct ControlRect){right-34,10,34,34},IC_RELOAD,T_hardware_refresh,false);
  if (local && page != BOOT) {
    int cell = (right - x - 16) / 3;
    float pressure_scale = page == MEMORY ? memory_pressure_scale() : 100;
    for (int k = 0; k < 3; k++)
      chart(x + k * (cell + 8), 54, cell, k, k ? pressure_scale : 100);
  } else if (!local) {
    control_action(x, 51, 128, IC_MONITOR, tr(T_monitor_sensors), !inventory);
    control_action(x + 138, 51, 144, IC_INFO, tr(T_monitor_inventory), inventory);
  }
  if (*error) {
    int y = item_y-(view_count() ? 43 : 0);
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
    const char *name = local ? reading_label(r) : r->label;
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
    if (page == BOOT && !strcmp(r->key,"boot_renderer"))
      snprintf(value,sizeof value,"%s",!strcmp(r->value,"vulkan") ? "Vulkan" : tr(T_software_renderer));
    else if (page == MEMORY && !strcmp(r->unit,"B")) monitor_format_bytes(value,sizeof value,strtoull(r->value,NULL,10));
    else snprintf(value, sizeof value, "%s %s", r->value, display_unit(r->unit));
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
  if (!form && page == KERNEL_LOGS && control_contains(kernel_search_field(w-15),x,y)) {
    monitor_find();
    return true;
  }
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
      monitor_scroll_to(pane,goal,w,h);
      desktop_invalidate();
      return false;
    }
  }
  if (x < SIDE_W) {
    if (y >= h - 45) {
      monitor_end_search();
      stop_reader();
      close_log_view();
      kernel_admin = false;
      forget_form();
      form = true;
      ipmi = false;
      cipher3 = false;
      error[0] = 0;
    } else {
      int row = list_view_hit(source_list(h),x,y), n = top_source+row;
      if (row >= 0 && n < nsrc+LOCAL_PAGES) {
        monitor_end_search();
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
  } else if (page == SERVICES) {
    tap_services(x,y,w-15,h);
  } else if (page == KERNEL_LOGS) {
    tap_kernel_logs(x,y,w-15);
  } else if (showing_detail) {
    if (y < 47 && x < SIDE_W + 62)
      showing_detail = false;
  } else if (y < 46 && x > w - 65)
    start(false);
  else if (page == DEVICE && !strcmp(selected,"local") &&
           control_contains(cpu_chart_shortcut(CONTENT_X,54,(w-15-CONTENT_X-16)/3),x,y)) {
    page = CPU_CORES;
    start(false);
  }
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
