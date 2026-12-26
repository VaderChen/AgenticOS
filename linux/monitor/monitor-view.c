#define _GNU_SOURCE
#include "../input/clipboard.h"
#include "../clock/clock-env.h"
#include "../ui/collection.h"
#include "../ui/control-text.h"
#include "../files/file-picker.h"
#include "../connectivity/firewall-view.h"
#include "../files/files-view.h"
#include "../graphics/client.h"
#include "../ui/input-text.h"
#include "monitor-view.h"
#include "../connectivity/network-status.h"
#include "../shell/power.h"
#include "process-view.h"
#include "../ui/icons.h"
#include "strings.h"
#include "../ui/surface.h"
#include "../shell/windows.h"
#include <errno.h>
#include <limits.h>
#include <fcntl.h>
#include <grp.h>
#include <math.h>
#include <pwd.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

enum { MAX_ROWS = 4096, SOURCES = 64, HISTORY = 48, SIDE_W = 170, ROW_H = 34 };
enum { CONTENT_X = SIDE_W+16, SCROLL_ZONE = 24 };
struct Row {
  uint64_t owner_start_ticks;
  unsigned source_id;
  bool owner_start_known;
  char key[40], label[120], value[120], unit[33];
  char state[16], limits[6][32];
};
static struct Row *rows, *batch, detail;
static void monitor_network_sample(void);
static void monitor_network_reset(void);
static int rows_capacity, batch_capacity, batch_total, total;
static bool receiving, querying;
static bool stream_process_rows;
static bool showing_detail;
enum RemotePage { REMOTE_SENSORS, REMOTE_INVENTORY, REMOTE_POWER, REMOTE_BOOT, REMOTE_EVENTS,
                  REMOTE_HARDWARE, REMOTE_FIRMWARE, REMOTE_NETWORK, REMOTE_PAGES };
static const struct { char *operation; unsigned caption; enum Icon icon; } remote_pages[REMOTE_PAGES] = {
  [REMOTE_SENSORS] = {NULL,T_monitor_sensors,IC_WAVEFORM},
  [REMOTE_INVENTORY] = {NULL,T_monitor_inventory,IC_INFO},
  [REMOTE_POWER] = {"power",T_monitor_bmc_power,IC_POWER},
  [REMOTE_BOOT] = {"boot",T_monitor_bmc_boot,IC_PLAY},
  [REMOTE_EVENTS] = {"events",T_monitor_bmc_events,IC_TOOL_LOG},
  [REMOTE_HARDWARE] = {"hardware",T_hardware_info,IC_SETTINGS},
  [REMOTE_FIRMWARE] = {"firmware",T_monitor_bmc_firmware,IC_INSTALL},
  [REMOTE_NETWORK] = {"network",T_net_status,IC_CABLE},
};
static enum RemotePage remote_page, sampled_remote_page;
static int remote_row = -1;
static bool remote_done;
enum LocalPage { DEVICE, PROCESSES, DISKS, NETWORK, MEMORY, CPU_CORES, GPU_DEVICES, PRESSURE, SERVICES, BATTERY,
                 KERNEL_LOGS, THERMALS, BOOT, SYSTEM_LOGS, LOCAL_ACCOUNTS, INTERRUPTS, SCHEDULED_TASKS, LOCAL_PAGES, STORAGE = LOCAL_PAGES, TOP_IO, CONNECTIONS,
                 NEIGHBORS, BLOCK_DEVICES, SWAP, BLOCK_LAYOUT };
static enum LocalPage page, sampled_page;
static int top_io_sort = 2;
enum { IO_STORAGE, IO_CALLS, IO_LOGICAL, IO_MODES };
static int top_io_group(void) { return top_io_sort/3; }
static bool top_io_calls(void) { return top_io_group()==IO_CALLS; }
static int top_io_next_mode(void) { return (top_io_sort+3)%(3*IO_MODES); }
static struct ControlRect top_io_mode(int right) {
  return (struct ControlRect){right-142,10,100,34};
}
static char *const top_io_metrics[] = {
  "read","write","total","read_calls","write_calls","calls",
  "logical_read","logical_write","logical_total"
};
_Static_assert(sizeof top_io_metrics/sizeof *top_io_metrics==3*IO_MODES,"top_io_metrics");
static const unsigned top_io_headings[] = {T_top_io_read,T_top_io_write,T_top_io_total};
struct BootRun {
  uint64_t first, vulkan;
  bool measured, accelerated;
};
struct BootRuns { struct BootRun earliest, latest; };
static struct BootRuns boot_runs, pending_boot_runs;
static const char *const connection_filters[] = {"all","tcp","udp","listeners"};
static const char *const neighbor_filters[] = {"all","ipv4","ipv6"};
enum { CONNECTION_FILTERS = sizeof connection_filters / sizeof *connection_filters };
enum { NEIGHBOR_FILTERS = sizeof neighbor_filters / sizeof *neighbor_filters };
static int connection_filter;
static bool account_groups;
static char account_name[sizeof detail.label];
static int account_list_offset, account_list_cursor;
static const struct Row *selected_account(void);
static bool page_paused, io_analyze_selected;
static char io_detail[sizeof detail.unit];
static int io_top;
static struct {
  char device[65], partition[65], return_detail[sizeof io_detail];
  int return_scroll;
} block_layout;
static bool irq_soft, irq_sample = true;
static struct {
  pid_t retired;
  int cursor;
  bool reader, queued, done, limited;
  float cpu_busy, pending_cpu_busy;
} health_query;
static struct ProcessTarget {
  unsigned pid;
  uint64_t start;
  enum ProcessDetail view;
} process_target;
static unsigned process_target_notice;
static char service_detail[32], service_filter[DESKTOP_EDIT_BYTES], applied_service_filter[DESKTOP_EDIT_BYTES];
static bool service_focused;
enum { KERNEL_LOG_LEVELS = 3 };
static const char *const log_levels[KERNEL_LOG_LEVELS] = {"all","warning","error"};
static const unsigned log_level_labels[KERNEL_LOG_LEVELS] = {T_kernel_log_all,T_kernel_log_warnings,T_kernel_log_errors};
static char kernel_filter[DESKTOP_EDIT_BYTES], applied_kernel_filter[DESKTOP_EDIT_BYTES];
static char system_filter[DESKTOP_EDIT_BYTES], applied_system_filter[DESKTOP_EDIT_BYTES];
static bool log_focused, kernel_admin;
static struct {
  char draft[DESKTOP_EDIT_BYTES], applied[DESKTOP_EDIT_BYTES];
  bool focused;
} schedule_search;
static unsigned kernel_level = 1;
static void request_log(void);
static bool searchable_log(void) { return page == KERNEL_LOGS || page == SYSTEM_LOGS; }
static char *log_filter(bool applied) {
  if (page == SYSTEM_LOGS) return applied ? applied_system_filter : system_filter;
  return applied ? applied_kernel_filter : kernel_filter;
}
static const struct Row *selected_service(void);
enum { SERVICE_ACTIONS = 3, SERVICE_STARTUP = SERVICE_ACTIONS };
static const struct { const char *command; unsigned caption; enum Icon icon; } service_actions[SERVICE_ACTIONS] = {
  {"start",T_services_start,IC_PLAY}, {"stop",T_services_stop,IC_STOP}, {"restart",T_services_restart,IC_RELOAD},
};
static struct {
  pid_t child;
  char id[32];
  unsigned choice, notice;
  int focus;
  bool startup_enable;
} service_control = {.focus=-1};
static struct {
  char *body;
  char error[256];
  size_t used, top, extent;
  int measured_right;
  bool open, done, limited, follow_latest, permission, live, dependencies;
} log_view;
static bool service_log_open(void) {
  return page == SERVICES && log_view.open && !log_view.dependencies && *service_detail;
}
static struct {
  pid_t child;
  int input, channel;
  size_t length, received;
  char reply[1024];
  unsigned notice;
} log_export = {.input=-1,.channel=-1};
enum MonitorPane { MONITOR_NONE, MONITOR_SOURCES_PANE, MONITOR_DATA_PANE, MONITOR_PANES };
static enum MonitorPane scroll_capture;
static struct ScrollBarInput monitor_scroll_input[MONITOR_PANES];
static bool live_device_page(void) {
  return page == GPU_DEVICES || page == CPU_CORES || (page == INTERRUPTS && irq_sample);
}
static bool connection_page(void) { return page == CONNECTIONS || page == NEIGHBORS; }
static bool disk_subpage(void) { return page == STORAGE || page == TOP_IO || page == BLOCK_DEVICES || page == BLOCK_LAYOUT; }
static bool health_page(void) {
  return disk_subpage() || connection_page() || page == BATTERY ||
         page == THERMALS || page == LOCAL_ACCOUNTS || page == INTERRUPTS || page == SCHEDULED_TASKS || live_device_page();
}
static bool io_page(void) {
  return page == DISKS || page == NETWORK ||
         (health_page() && page != TOP_IO && page != BLOCK_LAYOUT && page != LOCAL_ACCOUNTS && !connection_page());
}
static const unsigned page_labels[LOCAL_PAGES] = {
  T_monitor_local, T_monitor_processes, T_monitor_disks, T_net_status, T_monitor_memory, T_cpu_cores, T_gpu_devices,
  T_pressure_title, T_monitor_services, T_battery_health, T_kernel_logs, T_thermal_title, T_boot_monitor_nav, T_system_logs,
  T_local_accounts_title, T_irq_title, T_scheduled_tasks
};
static const enum Icon page_icons[LOCAL_PAGES] = {
  IC_MONITOR, IC_USAGE, IC_DISK, IC_CABLE, IC_USAGE, IC_MONITOR, IC_DISPLAY, IC_USAGE, IC_SETTINGS, IC_BATTERY,
  IC_CONSOLE, IC_MONITOR, IC_TIME, IC_CONSOLE, IC_ACCOUNT, IC_WAVEFORM, IC_TIME
};
// Apple 相容層只開放能從目前裝置讀到的來源。原生 Linux 沿用完整清單。
static enum LocalPage visible_local_pages[LOCAL_PAGES];
static bool limited_local_sources;
static int local_page_count(void) {
  static int count = -1;
  static const char *const tokens[LOCAL_PAGES] = {
    [DEVICE]=" device ", [PROCESSES]=" processes ", [DISKS]=" disks ", [NETWORK]=" network ", [MEMORY]=" memory ",
    [CPU_CORES]=" cores ", [LOCAL_ACCOUNTS]=" accounts "
  };
  if (count < 0) {
    const char *pages = getenv("AGENTICOS_MONITOR_PAGES");
    limited_local_sources = pages != NULL;
    count = 0;
    for (int i=0; i<LOCAL_PAGES; ++i)
      if (!pages || (tokens[i] && strstr(pages,tokens[i]))) visible_local_pages[count++] = (enum LocalPage)i;
  }
  return count;
}
static enum LocalPage local_page_at(int index) {
  return index >= 0 && index < local_page_count() ? visible_local_pages[index] : LOCAL_PAGES;
}
static bool local_page_enabled(enum LocalPage target) {
  for (int i=0; i<local_page_count(); ++i) if (visible_local_pages[i] == target) return true;
  return false;
}

static char sampled_source[40], last_sample[16], detail_time[16];
static char sources[SOURCES][40], selected[40] = "local";
static bool remote_source(void) { return strcmp(selected,"local") != 0; }
static bool remote_snapshot(void) { return remote_source() && remote_page >= REMOTE_POWER; }
static char fields[5][514], linebuf[4096], error[256];
static int count, pending, nsrc, top_source, offset, field, samples,
    stream = -1;
static size_t line_size;
static bool form, ipmi, cipher3, saving, discarded;
static pid_t pid;
static float charts[3][HISTORY];
static const char *const chart_keys[] = {"cpu", "gpu", "memory"};
static const char *const memory_chart_keys[] = {"memory", "memory_some", "memory_full"};
static const char *const pressure_chart_keys[] = {"pressure_cpu", "pressure_memory", "pressure_io"};
static const char *const *resource_chart_keys(void) {
  return page == MEMORY ? memory_chart_keys : page == PRESSURE ? pressure_chart_keys : NULL;
}
static const unsigned chart_ink[] = {ACCENT, SUCCESS_INK, CHART_ALT};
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
  process_target.pid = 0;
  process_target_notice = 0;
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
static void release_log_export_input(void) {
  if (log_export.input < 0) return;
  close(log_export.input);
  log_export.input = -1;
}
static void dismiss_log_export(void) {
  if (log_export.input >= 0 && file_picker_belongs_to(WIN_MONITOR)) window_close(WIN_FILE_PICKER);
  release_log_export_input();
  log_export.notice = 0;
}
static void close_log_view(void) {
  dismiss_log_export();
  if (log_view.open) {
    monitor_scroll_input[MONITOR_DATA_PANE] = (struct ScrollBarInput){0};
    scroll_capture = MONITOR_NONE;
  }
  if (log_view.body) explicit_bzero(log_view.body,CLIPBOARD_CAPACITY);
  free(log_view.body);
  memset(&log_view,0,sizeof log_view);
}
void monitor_close(void) {
  monitor_network_reset();
  stop_reader();
  close_log_view();
  process_view_close();
  page_paused = false;
  health_query.done = health_query.limited = false;
  forget_form();
  saving = false;
  receiving=false;
  remote_done = false;
  remote_row = -1;
  free(rows);
  free(batch);
  rows = batch = NULL;
  rows_capacity = batch_capacity = count = pending = 0;
  boot_runs = pending_boot_runs = (struct BootRuns){0};
  sampled_source[0] = 0;
  service_detail[0] = service_filter[0] = applied_service_filter[0] = 0;
  service_focused = false;
  kernel_filter[0] = applied_kernel_filter[0] = 0;
  system_filter[0] = applied_system_filter[0] = 0;
  log_focused = kernel_admin = false;
  schedule_search.draft[0] = schedule_search.applied[0] = 0;
  schedule_search.focused = false;
  kernel_level = 1;
  service_control.focus = -1;
  showing_detail = false;
  scroll_capture = MONITOR_NONE;
  memset(monitor_scroll_input,0,sizeof monitor_scroll_input);
}
void monitor_session_locked(void) {
  dismiss_log_export();
  if (kernel_admin || log_view.live) window_close(WIN_MONITOR);
}
static bool add_helper_group(gid_t gpu) {
  int count = getgroups(0,NULL);
  if (count < 0) return false;
  gid_t *groups = malloc(((size_t)count+1)*sizeof *groups);
  if (!groups) return false;
  int got = getgroups(count,groups);
  bool ok = got == count;
  if (ok) {
    int i = 0;
    while (i < count && groups[i] != gpu) ++i;
    if (i == count) {
      groups[count] = gpu;
      ok = !setgroups((size_t)count+1,groups);
    }
  }
  free(groups);
  return ok;
}
static pid_t start_helper_group(const char *path, char *const args[], int *output,
                               bool merge_errors, bool system,int input,gid_t gpu,int channel,int cache) {
  // 系統監視器以獨立環境執行。一般帳號的工具另沿用桌面時區。
  char dispatch_limit[64];
  char *dispatch_env = NULL;
  if (!strcmp(path,MONITOR_CLI_PATH)) {
    const char *limit = getenv("AGENTICOS_MAX_PARALLEL_SAMPLES");
    if (limit && *limit && strlen(limit) <= 20 && !limit[strspn(limit,"0123456789")]) {
      snprintf(dispatch_limit,sizeof dispatch_limit,"AGENTICOS_MAX_PARALLEL_SAMPLES=%s",limit);
      dispatch_env = dispatch_limit;
    }
  }
  int fds[2] = {-1,channel};
  if (channel < 0 && socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, fds))
    return -1;
  pid_t child = fork();
  if (child == 0) {
    if (fds[0] >= 0) close(fds[0]);
    if (setsid() < 0 || dup2(input < 0 ? fds[1] : input, 0) < 0 || dup2(fds[1], 1) < 0 ||
        (merge_errors && dup2(fds[1], 2) < 0))
      _exit(126);
    if (fds[1] > 2)
      close(fds[1]);
    const struct passwd *u = system || geteuid() ? getpwuid(geteuid()) : getpwnam("agenticos");
    if (!u || (!system && !u->pw_uid))
      _exit(126);
    if (!system && !geteuid() && (initgroups(u->pw_name, u->pw_gid) ||
          (gpu && !add_helper_group(gpu)) || setgid(u->pw_gid) || setuid(u->pw_uid)))
      _exit(126);
    if (gpu && prctl(PR_SET_NO_NEW_PRIVS,1,0,0,0)) _exit(126);
    if (prctl(PR_SET_PDEATHSIG, SIGTERM) || getppid() == 1 || chdir(system ? "/" : u->pw_dir))
      _exit(126);
    char home[512];
    if (cache >= 3 && !fcntl(cache,F_SETFD,0)) {
      snprintf(dispatch_limit,sizeof dispatch_limit,"AGENTICOS_OFFICE_CACHE_FD=%d",cache);
      dispatch_env = dispatch_limit;
    }
    snprintf(home, sizeof home, "HOME=%s", u->pw_dir);
    char *env[] = {home, "PATH=/usr/local/bin:/usr/bin:/bin", "LANG=C.UTF-8",
                   dispatch_env, NULL, NULL};
    if (!system) env[dispatch_env ? 4 : 3] = desktop_time_zone_env();
    execve(path, args, env);
    _exit(127);
  }
  if (channel >= 0) return child;
  close(fds[1]);
  if (child < 0) {
    close(fds[0]);
    return -1;
  }
  *output = fds[0];
  return child;
}
static pid_t start_helper(const char *path,char *const args[],int *output,
                          bool merge_errors,bool system,int input) {
  return start_helper_group(path,args,output,merge_errors,system,input,0,-1,-1);
}
pid_t desktop_start_helper(const char *path, char *const args[], int *output, bool merge_errors) {
  return start_helper(path,args,output,merge_errors,false,-1);
}
pid_t desktop_start_office_read(char *const args[],int *output,int cache) {
  return start_helper_group("/opt/agenticos/agenticos",args,output,false,false,-1,0,-1,cache);
}
pid_t desktop_start_reply_follower(char *const args[],int channel) {
  return start_helper_group("/opt/agenticos/agenticos",args,NULL,false,true,-1,0,channel,-1);
}
pid_t desktop_start_wallpaper_nvdec(char *const args[],int *output) {
  struct stat device;
  if (lstat("/dev/nvidiactl",&device) || !S_ISCHR(device.st_mode) || !device.st_gid) return -1;
  return start_helper_group("/usr/local/libexec/agenticos-wallpaper-nvidia",args,output,
                            false,false,-1,device.st_gid,-1,-1);
}
pid_t desktop_set_power_profile(const char *source,const char *mode,int *output) {
  char *args[] = {"agenticos-monitor","power-profile","set",(char *)source,(char *)mode,"--ui",NULL};
  return start_helper(MONITOR_CLI_PATH,args,output,false,true,-1);
}
pid_t desktop_set_audio_device(const char *direction,const char *id,int *output) {
  char *args[] = {"agenticos-monitor","audio-devices","set",(char *)direction,(char *)id,"--ui",NULL};
  return start_helper(MONITOR_CLI_PATH,args,output,false,true,-1);
}
#ifndef AOS_FIREWALL_TOOL
#define AOS_FIREWALL_TOOL "/opt/agenticos/agenticos"
#endif
pid_t desktop_start_firewall(enum FirewallCommand command,struct FirewallRuleInput rule,
                             struct FirewallRuleInput original,const char *service,
                             enum FirewallStatusFormat format,int *output) {
  static char *const commands[] = {
    [FIREWALL_STATUS]="status", [FIREWALL_ENABLE]="enable", [FIREWALL_DISABLE]="disable",
    [FIREWALL_ALLOW]="allow", [FIREWALL_REMOVE]="remove", [FIREWALL_REPLACE]="replace",
    [FIREWALL_PAUSE]="pause", [FIREWALL_RESUME]="resume",
    [FIREWALL_STATUS_STATS]="status",
    [FIREWALL_PAUSE_SERVICE]="pause-service", [FIREWALL_RESUME_SERVICE]="resume-service",
  };
  if ((unsigned)command >= sizeof commands/sizeof *commands) return -1;
  char *args[15] = {"agenticos","--firewall",commands[command]};
  size_t count = 3;
  if (command==FIREWALL_REPLACE) {
    args[count++] = original.udp ? "udp" : "tcp";
    args[count++] = original.port;
    args[count++] = *original.source ? original.source : "-";
  }
  if (command==FIREWALL_ALLOW || command==FIREWALL_REMOVE || command==FIREWALL_REPLACE ||
      command==FIREWALL_PAUSE || command==FIREWALL_RESUME) {
    args[count++] = rule.udp ? "udp" : "tcp";
    args[count++] = rule.port;
    if (*rule.source) args[count++] = rule.source;
    if (command==FIREWALL_REPLACE && *original.interface) {
      args[count++] = "--from-interface";
      args[count++] = original.interface;
    }
    if (*rule.interface) {
      args[count++] = "--interface";
      args[count++] = rule.interface;
    }
  } else if (command==FIREWALL_PAUSE_SERVICE || command==FIREWALL_RESUME_SERVICE) {
    if (!service) return -1;
    args[count++] = (char *)service;
  }
  args[count] = format==PORT_RANGE_STATUS ? "--ui-port-ranges" :
                format==INTERFACE_STATUS ? "--ui-interfaces" : format==SERVICE_STATUS ? "--ui-services" :
                command==FIREWALL_STATUS_STATS ? "--ui-stats" : "--ui";
  return start_helper(AOS_FIREWALL_TOOL,args,output,false,true,-1);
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
pid_t desktop_mount_volume(const char *path, const char *token, bool read_only, int *output) {
  char *args[] = {"agenticos-monitor","mount-volume",(char *)path,(char *)token,"--ui",
                  read_only ? "--read-only" : NULL,NULL};
  return start_helper(MONITOR_CLI_PATH,args,output,false,true,-1);
}
pid_t monitor_start_cli(char *const args[], int *output) {
  // 只有固定的本機取樣指令需要讀取 NVIDIA 裝置。
  bool gpu_query=args[1] && args[2] &&
    ((!strcmp(args[1],"gpu-status") && !strcmp(args[2],"--ui-events") && !args[3]) ||
     ((!strcmp(args[1],"watch") || !strcmp(args[1],"read")) && !strcmp(args[2],"local") &&
      (!args[3] || (!strcmp(args[3],"--ui-events") && !args[4]))));
  struct stat device;
  if (gpu_query && !lstat("/dev/nvidiactl",&device) && S_ISCHR(device.st_mode) &&
      device.st_uid==0 && device.st_gid)
    return start_helper_group(MONITOR_CLI_PATH,args,output,true,false,-1,device.st_gid,-1,-1);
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
    remote_done = false;
    receiving = false;
    pending = batch_total = 0;
    if (!health && !searchable_log()) nsrc = 0;
    if (strcmp(sampled_source, selected) || sampled_remote_page != remote_page || sampled_page != page) {
      if (page==NETWORK || sampled_page==NETWORK) monitor_network_reset();
      if (sampled_page != page) {
        log_focused = false;
        if (searchable_log()) strcpy(log_filter(false),log_filter(true));
      }
      process_view_reset();
      sampled_page = page;
      io_detail[0] = 0; io_top = 0;
      health_query.cursor = 0;
      service_detail[0] = service_filter[0] = applied_service_filter[0] = 0;
      service_focused = false;
      snprintf(sampled_source, sizeof sampled_source, "%s", selected);
      sampled_remote_page = remote_page;
      remote_row = -1;
      count = total = offset = samples = 0;
      error[0] = last_sample[0] = 0;
      showing_detail = false;
    }
  }
  if (!add && searchable_log()) {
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
                   page == NETWORK ? "--network" : page == MEMORY ? "--memory" : page == SWAP ? "--swap" : page == PRESSURE ? "--pressure" :
                   page == SERVICES ? "--services" : page == BOOT ? "--boot" :
                   remote_source() && remote_page == REMOTE_INVENTORY ? "--inventory" : NULL,
                   NULL};
  char *remote[] = {"agenticos-monitor","bmc",selected,remote_pages[remote_page].operation,"--ui-events",NULL};
  char *create[] = {"agenticos-monitor", "add", "--form", NULL, NULL, NULL};
  if (ipmi && cipher3) {
    create[3] = "--cipher";
    create[4] = "3";
  } else if (!ipmi && *fields[4]) {
    create[3] = "--ca";
    create[4] = fields[4];
  }
  char *health_args[] = {"agenticos-monitor","storage-health","--ui-events",NULL};
  char *block_args[] = {"agenticos-monitor","block-devices","--ui-events",NULL};
  char *layout_args[] = {"agenticos-monitor","block-layout",block_layout.device,"--ui-events",NULL};
  char *battery_args[] = {"agenticos-monitor","power","--health","--ui-events",NULL};
  char *thermal_args[] = {"agenticos-monitor","thermal-status","--ui-events",NULL};
  char *gpu_args[] = {"agenticos-monitor","gpu-status","--ui-events",NULL};
  char *cpu_args[] = {"agenticos-monitor","cpu-activity","--ui-events",NULL};
  char *irq_args[] = {"agenticos-monitor","irq-load",irq_soft ? "soft" : "hard",io_detail,"all",
                      irq_sample ? "--sample" : "--ui-events",irq_sample ? "--ui-events" : NULL,NULL};
  char *top_io_args[] = {"agenticos-monitor","top-io","--sort",top_io_metrics[top_io_sort],"--ui-events",NULL};
  char *schedule_args[] = {"agenticos-monitor","scheduled-tasks","--ui-events",
                           "--filter",schedule_search.applied,NULL};
  char *connection_args[] = {"agenticos-monitor",page == NEIGHBORS ? "neighbors" : "connections",
    (char *)(page == NEIGHBORS ? neighbor_filters[connection_filter] : connection_filters[connection_filter]),"--ui-events",NULL};
  char *account_args[] = {"agenticos-monitor","accounts",account_groups ? "groups" : "users","--ui-events",NULL,NULL};
  if (*account_name) {
    account_args[2] = account_groups ? "group" : "user";
    account_args[3] = account_name;
    account_args[4] = "--ui-events";
  }
  // 固定參數只讀 SMART 與 sysfs。原始磁碟查詢需要系統服務權限。
  if (health && page == STORAGE) pid = start_helper(MONITOR_CLI_PATH,health_args,&stream,true,true,-1);
  else pid = monitor_start_cli(!add && page == THERMALS ? thermal_args :
                               !add && page == GPU_DEVICES ? gpu_args :
                               !add && page == CPU_CORES ? cpu_args :
                               !add && page == INTERRUPTS ? irq_args :
                               !add && page == TOP_IO ? top_io_args :
                               !add && page == SCHEDULED_TASKS ? schedule_args :
                               !add && page == BLOCK_DEVICES ? block_args :
                               !add && page == BLOCK_LAYOUT ? layout_args :
                               !add && connection_page() ? connection_args :
                               !add && page == LOCAL_ACCOUNTS ? account_args :
                               !add && remote_snapshot() ? remote :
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
static void request_report(bool live,bool keep,bool dependencies) {
  stop_reader();
  if (!keep) close_log_view();
  if (!log_view.body) log_view.body = calloc(CLIPBOARD_CAPACITY,1);
  log_view.open = true;
  log_view.live = live;
  log_view.dependencies = dependencies;
  log_view.done = false;
  if (!keep) log_view.follow_latest = !dependencies;
  if (live && log_view.used && log_view.body[log_view.used-1] != '\n') {
    while (log_view.used && log_view.body[log_view.used-1] != '\n') --log_view.used;
    log_view.body[log_view.used] = 0;
    log_view.measured_right = 0;
  }
  log_view.error[0] = 0;
  bool kernel = page == KERNEL_LOGS;
  if (log_view.body && (searchable_log() || *service_detail)) {
    char *service_args[] = {"agenticos-monitor","service-log",service_detail,"--ui-events",NULL};
    char *service_live_args[] = {"agenticos-monitor","service-log",service_detail,"--follow","--ui-events",NULL};
    char *dependency_args[] = {"agenticos-monitor","service-dependencies",service_detail,"--ui-events",NULL};
    char *kernel_args[] = {"agenticos-monitor","kernel-log",applied_kernel_filter,
                           (char *)log_levels[kernel_level],"100","--ui-events",NULL};
    char *system_args[] = {"agenticos-monitor","system-log","--filter",applied_system_filter,"100","--ui-events",NULL};
    char *live_args[] = {"agenticos-monitor","system-log","--follow","--filter",applied_system_filter,"--ui-events",NULL};
    char **args = dependencies ? dependency_args :
                  kernel ? kernel_args : page == SYSTEM_LOGS ? (live ? live_args : system_args) :
                  live ? service_live_args : service_args;
    pid = start_helper(MONITOR_CLI_PATH,args,&stream,true,kernel && kernel_admin,-1);
    if (pid > 0) {
      shutdown(stream,SHUT_WR);
      if (fcntl(stream,F_SETFL,fcntl(stream,F_GETFL) | O_NONBLOCK) >= 0) querying = true;
      else stop_reader();
    }
  }
  if (!querying) {
    log_view.done = true;
    log_view.live = false;
    snprintf(log_view.error,sizeof log_view.error,"%s",tr(dependencies ? T_services_dependencies_error : kernel ? T_kernel_log_error :
             page == SYSTEM_LOGS ? T_system_logs_error : T_services_logs_error));
  }
  desktop_invalidate();
}
static void request_log_mode(bool live,bool keep) { request_report(live,keep,false); }
static void request_log(void) { request_log_mode(false,false); }
static void request_service_dependencies(void) { request_report(false,false,true); }
static void refresh_report(void) {
  if (log_view.dependencies) request_service_dependencies();
  else request_log_mode(log_view.live,log_view.live);
}
static void toggle_log_follow(void) {
  monitor_end_search();
  if (log_view.live) {
    stop_reader();
    log_view.live = false;
    log_view.done = true;
    desktop_invalidate();
  } else {
    log_view.follow_latest = true;
    request_log_mode(true,true);
  }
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
  if (!remote_source() && page < LOCAL_PAGES && !local_page_enabled(page)) page = local_page_at(0);
  if (stream < 0 && !form) {
    if (remote_snapshot() && remote_done) return;
    if (health_page() && health_query.done) return;
    if (log_view.open) {
      if (!log_view.done && !page_paused) refresh_report();
      return;
    }
    uint64_t now = hal.millis();
    scroll_bar_show(&monitor_scroll_input[MONITOR_SOURCES_PANE],now);
    scroll_bar_show(&monitor_scroll_input[MONITOR_DATA_PANE],now);
    start(false);
  }
}
void monitor_open_processes(void) {
  window_open(WIN_MONITOR);
  // 保留正在編輯的遠端來源、確認操作和已開啟的程序詳情。
  if (form) return;
  if (!local_page_enabled(PROCESSES) || (page==PROCESSES && !remote_source())) {
    // 關窗會結束取樣，但仍記得上次的頁面。
    monitor_open();
    return;
  }
  monitor_end_search();
  snprintf(selected,sizeof selected,"local");
  remote_page=REMOTE_SENSORS;
  page=PROCESSES;
  start(false);
}
void monitor_open_battery(void) {
  if (!local_page_enabled(BATTERY)) return;
  window_open(WIN_MONITOR);
  if (form && saving) return;
  if (form) forget_form();
  monitor_end_search();
  page = BATTERY;
  remote_page = REMOTE_SENSORS;
  snprintf(selected,sizeof selected,"local");
  start(false);
}
void monitor_open_local_accounts(void) {
  if (!local_page_enabled(LOCAL_ACCOUNTS)) return;
  window_open(WIN_MONITOR);
  if (form && saving) return;
  if (form) forget_form();
  monitor_end_search();
  page = LOCAL_ACCOUNTS;
  remote_page = REMOTE_SENSORS;
  snprintf(selected,sizeof selected,"local");
  account_groups = false;
  account_name[0] = 0;
  count = total = offset = health_query.cursor = 0;
  start(false);
}
bool monitor_editing(void) { return form && !saving; }
char *monitor_search_editor(void) {
  if (!form && page == SERVICES && service_focused) return service_filter;
  if (!form && searchable_log() && log_focused) return log_filter(false);
  if (!form && page == SCHEDULED_TASKS && schedule_search.focused) return schedule_search.draft;
  return !form && page == PROCESSES ? process_view_search_editor() : NULL;
}
void monitor_find(void) {
  if (!form && page == PROCESSES) process_view_find();
  if (!form && page == SCHEDULED_TASKS) {
    if (*io_detail) { io_detail[0] = 0; io_top = offset; }
    schedule_search.focused = true;
    input_caret_reset();
    desktop_invalidate();
  }
  if (!form && searchable_log()) {
    log_focused = true;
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
  if (page == SCHEDULED_TASKS && schedule_search.focused) {
    strcpy(schedule_search.draft,schedule_search.applied);
    schedule_search.focused = false;
    desktop_discard_input();
    desktop_invalidate();
  } else if (searchable_log() && log_focused) {
    strcpy(log_filter(false),log_filter(true));
    log_focused = false;
    desktop_discard_input();
    desktop_invalidate();
  } else if (page == SERVICES && service_focused) {
    service_focused = false;
    desktop_discard_input();
    desktop_invalidate();
  } else if (monitor_search_editor()) process_view_end_search();
}
static void apply_schedule_search(void) {
  if (!strcmp(schedule_search.applied,schedule_search.draft)) return;
  strcpy(schedule_search.applied,schedule_search.draft);
  stop_reader();
  count = total = offset = io_top = health_query.cursor = 0;
  io_detail[0] = error[0] = last_sample[0] = 0;
  scroll_bar_show(&monitor_scroll_input[MONITOR_DATA_PANE],hal.millis());
  start(false);
}
void monitor_accept_search(void) {
  if (!form && page == SCHEDULED_TASKS && !*io_detail) apply_schedule_search();
  if (!form && searchable_log()) {
    strcpy(log_filter(true),log_filter(false));
    request_log_mode(log_view.live,false);
  }
  monitor_end_search();
}
static bool log_has_text(void) {
  return !form && log_view.open && (log_view.done || log_view.live) && log_view.used;
}
static int block_layout_count(void) { return count > 0 ? count-1 : 0; }
static const char *block_layout_copy(void) {
  const int index = health_query.cursor;
  if (*error || index < 0 || index >= block_layout_count()) return NULL;
  const struct Row *part = &rows[index+1];
  static char text[256];
  snprintf(text,sizeof text,"%.64s (%s)\n%s: %s B\n%s: %s B",part->label,part->state,
           tr(T_block_start),part->value,tr(T_block_layout_length),part->unit);
  return text;
}
const char *monitor_copy_text(void) {
  if (monitor_editing()) return field != 3 ? fields[field] : NULL;
  if (!form && page == BLOCK_LAYOUT) return block_layout_copy();
  if (page == LOCAL_ACCOUNTS && !form) {
    const struct Row *row = selected_account();
    return row ? (*account_name ? row->value : row->label) : NULL;
  }
  if (!form && remote_snapshot() && showing_detail) return detail.value;
  if (!form && !remote_source() && page == NEIGHBORS && showing_detail) {
    static char neighbor[sizeof detail.label+sizeof detail.value+sizeof detail.limits[0]+sizeof detail.state+4];
    snprintf(neighbor,sizeof neighbor,"%s\t%s\t%s\t%s",detail.label,detail.limits[0],detail.value,detail.state);
    return neighbor;
  }
  if (!form && !remote_source() && page == CONNECTIONS && showing_detail) {
    static char endpoints[sizeof detail.label+sizeof detail.value];
    snprintf(endpoints,sizeof endpoints,"%s\n%s",detail.label,detail.value);
    return endpoints;
  }
  const char *search = monitor_search_editor();
  if (!search && !form && log_view.open)
    return log_has_text() ? log_view.body : NULL;
  if (!search && !form && page == SERVICES) {
    const struct Row *service = selected_service();
    return service ? service->label : NULL;
  }
  return search ? search : !form && page == PROCESSES ? process_view_copy_text() : NULL;
}
static bool can_export_log(void) {
  return log_has_text() && log_export.child <= 0 && log_export.input < 0;
}
static void choose_log_export(const char *destination,void *context) {
  (void)context;
  if (log_export.input < 0) return;
  char length[24];
  snprintf(length,sizeof length,"%zu",log_export.length);
  char *args[] = {"agenticos","--files","--ui","document-copy",(char *)destination,"0",length,NULL};
  log_export.received = 0;
  log_export.reply[0] = 0;
  log_export.child = desktop_start_file_input("/opt/agenticos/agenticos",args,log_export.input,&log_export.channel);
  release_log_export_input();
  log_export.notice = log_export.child > 0 ? T_text_saving : T_files_io;
  desktop_invalidate();
}
bool monitor_export_log(bool down) {
  if (!can_export_log()) return false;
  if (!down) return true;
  monitor_end_search();
  // 固定按下匯出時的日誌，讓即時追蹤可在選擇位置時繼續更新。
  log_export.input = memfd_create("agenticos-log-export",MFD_CLOEXEC);
  if (log_export.input >= 0) {
    size_t sent = 0;
    while (sent < log_view.used) {
      ssize_t count = write(log_export.input,log_view.body+sent,log_view.used-sent);
      if (count > 0) sent += (size_t)count;
      else if (count < 0 && errno == EINTR) continue;
      else break;
    }
    if (sent == log_view.used && lseek(log_export.input,0,SEEK_SET) == 0) {
      log_export.length = sent;
      log_export.notice = 0;
      const char *name = log_view.dependencies ? "service-dependencies.txt" :
                         page == KERNEL_LOGS ? "kernel.log" : page == SYSTEM_LOGS ? "system.log" : "service.log";
      unsigned title = log_view.dependencies ? T_services_dependencies_export : T_monitor_log_export;
      file_picker_save(WIN_MONITOR,".",name,title,choose_log_export,NULL);
      return true;
    }
  }
  release_log_export_input();
  log_export.notice = T_files_io;
  desktop_invalidate();
  return true;
}
int monitor_log_export_fd(void) { return log_export.channel; }
void monitor_poll_log_export(void) {
  if (log_export.input >= 0 && !file_picker_belongs_to(WIN_MONITOR)) release_log_export_input();
  if (log_export.child <= 0) return;
  for (unsigned i = 0; i < 4; ++i) {
    char chunk[512];
    ssize_t count = recv(log_export.channel,chunk,sizeof chunk,MSG_DONTWAIT);
    if (count < 0 && (errno == EAGAIN || errno == EINTR || errno == EWOULDBLOCK)) return;
    if (count > 0) {
      size_t take = (size_t)count;
      if (take >= sizeof log_export.reply-log_export.received)
        take = sizeof log_export.reply-log_export.received-1;
      memcpy(log_export.reply+log_export.received,chunk,take);
      log_export.received += take;
      log_export.reply[log_export.received] = 0;
      continue;
    }
    int status;
    pid_t reaped = waitpid(log_export.child,&status,WNOHANG);
    if (!reaped || (reaped < 0 && errno == EINTR)) return;
    close(log_export.channel);
    log_export.channel = -1;
    log_export.child = 0;
    if (log_export.notice != T_text_saving) return;
    log_export.notice = T_files_io;
    if (!count && reaped > 0 && WIFEXITED(status) && !WEXITSTATUS(status)) {
      if (!strncmp(log_export.reply,"S\t",2)) log_export.notice = T_text_saved;
      else if (!strncmp(log_export.reply,"U\t",2)) log_export.notice = T_text_saved_unconfirmed;
      else if (!strcmp(log_export.reply,"E\texists\n")) log_export.notice = T_files_exists;
      else if (!strcmp(log_export.reply,"E\tpermission\n")) log_export.notice = T_files_permission;
    }
    desktop_invalidate();
    return;
  }
}
const char *monitor_caption(void) {
  if (monitor_search_editor()) {
    if (page == SCHEDULED_TASKS) return tr(T_scheduled_search);
    return tr(searchable_log() ? T_kernel_log_filter : page == SERVICES ? T_services_search : T_proc_search);
  }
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
static void append_live_log(const char *text) {
  size_t length = strlen(text);
  if (length+1 >= CLIPBOARD_CAPACITY) { log_view.limited = true; return; }
  if (log_view.used+length+1 >= CLIPBOARD_CAPACITY) {
    size_t drop = log_view.used+length+2-CLIPBOARD_CAPACITY;
    const char *end = strchr(log_view.body+drop-1,'\n');
    size_t bytes = end ? (size_t)(end-log_view.body)+1 : log_view.used;
    if (!log_view.follow_latest && log_view.top && log_view.measured_right) {
      char saved = log_view.body[bytes];
      log_view.body[bytes] = 0;
      int removed = wrap(CONTENT_X+10,0,log_view.measured_right-33,log_view.body,1,0,INK);
      log_view.body[bytes] = saved;
      if (removed > 0) log_view.top -= (size_t)removed < log_view.top ? (size_t)removed : log_view.top;
    }
    log_view.used -= bytes;
    memmove(log_view.body,log_view.body+bytes,log_view.used);
    log_view.limited = true;
  }
  memcpy(log_view.body+log_view.used,text,length);
  log_view.used += length;
  log_view.body[log_view.used++] = '\n';
  log_view.body[log_view.used] = 0;
  log_view.measured_right = 0;
}

static void append_report_part(const char *part) {
  size_t len = strlen(part);
  if (len >= CLIPBOARD_CAPACITY-log_view.used) log_view.limited = true;
  else {
    memcpy(log_view.body+log_view.used,part,len+1);
    log_view.used += len;
    log_view.measured_right = 0;
  }
}
static unsigned dependency_heading(const char *kind) {
  static const struct { const char *key; unsigned title; } headings[] = {
    {"requires",T_dependency_requires}, {"required_by",T_dependency_required_by},
    {"wants",T_dependency_wants}, {"wanted_by",T_dependency_wanted_by},
    {"uses",T_dependency_uses}, {"used_by",T_dependency_used_by},
    {"before",T_dependency_before}, {"after",T_dependency_after},
    {"missing",T_dependency_missing}, {"provides",T_dependency_provides}, {"provided_by",T_dependency_provided_by},
    {"requisite",T_dependency_requisite}, {"requisite_of",T_dependency_requisite_of},
    {"binds_to",T_dependency_binds_to}, {"bound_by",T_dependency_bound_by},
    {"part_of",T_dependency_part_of}, {"consists_of",T_dependency_consists_of},
    {"conflicts",T_dependency_conflicts}, {"conflicted_by",T_dependency_conflicted_by},
    {"triggers",T_dependency_triggers}, {"triggered_by",T_dependency_triggered_by},
    {"upholds",T_dependency_upholds}, {"upheld_by",T_dependency_upheld_by},
  };
  for (size_t i = 0; i < sizeof headings/sizeof *headings; ++i)
    if (!strcmp(kind,headings[i].key)) return headings[i].title;
  return 0;
}
static void log_view_line(const char *line) {
  if (log_view.done || !log_view.body) return;
  if (log_view.live && !strcmp(line,"READY")) {
    querying = false;
  } else if (log_view.live && !strncmp(line,"A\t",2)) {
    append_live_log(line+2);
  } else if (!strcmp(line,"END\t0") || !strcmp(line,"END\t1")) {
    log_view.limited |= line[4] == '1';
    log_view.done = true;
    log_view.live = false;
    querying = false;
  } else if (!strncmp(line,"ERR\t",4)) {
    if (!log_view.live) {
      log_view.body[0] = 0;
      log_view.used = log_view.extent = log_view.top = 0;
      log_view.measured_right = 0;
    }
    log_view.live = false;
    log_view.done = true;
    querying = false;
    if (page == KERNEL_LOGS) {
      log_view.permission = !kernel_admin && !strcmp(line+4,"permission");
      snprintf(log_view.error,sizeof log_view.error,"%s",tr(kernel_log_error(line+4)));
    } else if (page == SYSTEM_LOGS) {
      unsigned message = !strcmp(line+4,"permission") ? T_system_logs_permission :
                         !strcmp(line+4,"invalid_filter") ? T_kernel_log_invalid : T_system_logs_error;
      snprintf(log_view.error,sizeof log_view.error,"%s",tr(message));
    } else if (log_view.dependencies) {
      snprintf(log_view.error,sizeof log_view.error,"%s",tr(T_services_dependencies_error));
    } else if (!strcmp(line+4,"permission")) {
      snprintf(log_view.error,sizeof log_view.error,"%s",tr(T_system_logs_permission));
    } else if (!strcmp(line+4,"unavailable")) {
      snprintf(log_view.error,sizeof log_view.error,"%s",tr(T_services_logs_error));
    } else {
      clipboard_append(log_view.error,sizeof log_view.error,line+4);
      if (!*log_view.error) snprintf(log_view.error,sizeof log_view.error,"%s",tr(T_services_logs_error));
    }
  } else if (log_view.dependencies && !strncmp(line,"G\t",2)) {
    unsigned heading = dependency_heading(line+2);
    if (heading) {
      char text[256];
      snprintf(text,sizeof text,"%s%s\n",log_view.used ? "\n" : "",tr(heading));
      append_report_part(text);
    }
  } else {
    const char *part = !strncmp(line,"L\t",2) ? line+2 : !strcmp(line,"N") ? "\n" : NULL;
    if (!part) return;
    append_report_part(part);
  }
  desktop_invalidate();
}

static bool row_u64(const char *text,uint64_t *value) {
  if (*text < '0' || *text > '9') return false;
  char *end;
  errno = 0;
  unsigned long long number = strtoull(text,&end,10);
  if (*end || errno == ERANGE) return false;
  *value = (uint64_t)number;
  return true;
}

static bool read_boot_run(char **rest,struct BootRun *run) {
  const char *first = strsep(rest,"\t");
  const char *vulkan = strsep(rest,"\t");
  if (!first || !vulkan) return false;
  if (!strcmp(first,"-")) return !strcmp(vulkan,"-");
  if (!row_u64(first,&run->first)) return false;
  run->measured = true;
  if (!strcmp(vulkan,"-")) return true;
  if (!row_u64(vulkan,&run->vulkan) || run->vulkan < run->first) return false;
  run->accelerated = true;
  return true;
}

static bool top_io_identity(const struct Row *row,struct ProcessTarget *target) {
  uint64_t pid, start;
  if (!row_u64(row->limits[0],&pid) || !pid || pid > INT_MAX ||
      !row_u64(row->limits[1],&start)) return false;
  *target = (struct ProcessTarget){.pid=(unsigned)pid,.start=start};
  return true;
}

static bool top_io_batch_valid(void) {
  if (!pending || strcmp(batch[0].key,"top_io_coverage")) return false;
  const struct Row *coverage = &batch[0];
  uint64_t compared, active, visible, denied, unavailable;
  if (!row_u64(coverage->value,&compared) || !row_u64(coverage->limits[0],&active) ||
      !row_u64(coverage->limits[1],&visible) || !row_u64(coverage->limits[2],&denied) ||
      !row_u64(coverage->limits[3],&unavailable) || denied > visible || unavailable > visible-denied ||
      compared > visible-denied-unavailable || active > compared || (uint64_t)(pending-1) != (active > 10 ? 10 : active))
    return false;
  for (int i = 1; i < pending; ++i) {
    const struct Row *row = &batch[i];
    struct ProcessTarget target;
    uint64_t reading;
    if (strcmp(row->key,"top_io_process") || strcmp(row->unit,top_io_calls() ? "calls/s" : "B/s") || !top_io_identity(row,&target) ||
        !row_u64(row->value,&reading) || !row_u64(row->limits[2],&reading) ||
        !row_u64(row->limits[3],&reading)) return false;
  }
  return true;
}

static bool irq_batch_valid(void) {
  uint64_t matched, columns, skipped;
  if (!pending || strcmp(batch[0].key,"irq_summary") ||
      !row_u64(batch[0].label,&matched) || !row_u64(batch[0].unit,&columns) || !columns ||
      !row_u64(batch[0].state,&skipped)) return false;
  uint64_t groups = 0;
  bool events = false;
  for (int i=1; i<pending; ++i) {
    if (!strcmp(batch[i].key,"item")) {
      if (!*batch[i].unit || (groups && !events)) return false;
      ++groups;
      events = false;
    } else if (!groups) return false;
    else if (!strcmp(batch[i].key,"irq_events")) {
      if (events) return false;
      events = true;
    }
  }
  return (!groups || events) && groups == (matched > 10 ? 10 : matched);
}

static bool swap_batch_valid(void) {
  uint64_t devices, reading;
  if (pending < 2 || strcmp(batch[0].key,"swap_capacity") || strcmp(batch[1].key,"swap_paging") ||
      !row_u64(batch[0].label,&devices) || !row_u64(batch[0].value,&reading) ||
      !row_u64(batch[0].unit,&reading) || devices < (uint64_t)(pending-2)) return false;
  for (int i = 2; i < pending; ++i) {
    const struct Row *row = &batch[i];
    if (strcmp(row->key,"swap_device") || !*row->label || !row_u64(row->value,&reading) ||
        !row_u64(row->unit,&reading) ||
        (strcmp(row->state,"zram") && strcmp(row->state,"partition") && strcmp(row->state,"file"))) return false;
  }
  return true;
}

static bool block_layout_batch_valid(void) {
  uint64_t capacity, previous_start = 0;
  if (pending < 1 || pending > 513 || strcmp(batch[0].key,"layout") || !*batch[0].label ||
      strlen(batch[0].label)>64 || !row_u64(batch[0].value,&capacity) ||
      (strcmp(batch[0].state,"0") && strcmp(batch[0].state,"1"))) return false;
  for (int i=1; i<pending; ++i) {
    uint64_t start,length;
    const struct Row *range = &batch[i];
    if (strcmp(range->key,"partition_range") || !*range->label || strlen(range->label)>64 ||
        !row_u64(range->value,&start) || !row_u64(range->unit,&length) || !length ||
        start < previous_start || start > capacity || length > capacity-start) return false;
    previous_start = start;
  }
  return true;
}

static bool local_overview(void) { return page==DEVICE && !remote_source(); }

static double monitor_number(const char *text) {
  if (!text || *text<'0' || *text>'9') return -1;
  char *end;
  double value=strtod(text,&end);
  return !*end && isfinite(value) && value>=0 ? value : -1;
}

static float chart_percent(const char *text) {
  double value=monitor_number(text);
  return value<=100 ? (float)value : -1;
}
// 取樣端依負載排序。曲線依卡名配對，保留暫缺的樣本，避免把兩張卡接成一條線。
static struct GpuTrace {
  char name[sizeof rows[0].label];
  float history[HISTORY];
} gpu_traces[2];
static void sample_gpus(void) {
  if (!samples) memset(gpu_traces,0,sizeof gpu_traces);
  const struct Row *top[2]={0};
  int n=0;
  for (int r=0;r<count && n<2;++r) {
    const struct Row *row=&rows[r];
    if ((!strcmp(row->key,"gpu") || !strncmp(row->key,"gpu_",4)) &&
        *row->label && !strcmp(row->unit,"%") && chart_percent(row->value)>=0)
      top[n++]=row;
  }
  for (int k=0;k<2;++k) {
    struct GpuTrace *trace=&gpu_traces[k];
    memmove(trace->history,trace->history+1,(HISTORY-1)*sizeof(float));
    trace->history[HISTORY-1]=-1;
    for (int j=0;j<n;++j) {
      if (top[j] && !strcmp(trace->name,top[j]->label)) {
        trace->history[HISTORY-1]=chart_percent(top[j]->value);
        top[j]=NULL;
      }
    }
  }
  for (int j=0;j<n;++j) if (top[j]) {
    int k=gpu_traces[0].history[HISTORY-1]<0 ? 0 : 1;
    struct GpuTrace *trace=&gpu_traces[k];
    strcpy(trace->name,top[j]->label);
    for (int t=0;t<HISTORY-1;++t) trace->history[t]=-1;
    trace->history[HISTORY-1]=chart_percent(top[j]->value);
  }
}


static void receive_line(char *s) {
  if (log_view.open) { log_view_line(s); return; }
  if (saving) {
    if (!strcmp(s, "OK")) {
      snprintf(selected, sizeof selected, "%.36s", fields[0]);
      remote_page = REMOTE_SENSORS;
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
  const char *begin = remote_snapshot() ? "BEGIN\tbmc" :
                      page == MEMORY ? "BEGIN\tmemory" : page == SWAP ? "BEGIN\tswap" :
                      page == PRESSURE ? "BEGIN\tpressure" : page == BOOT ? "BEGIN\tboot" :
                      page == TOP_IO ? "BEGIN\ttop-io" : page == CONNECTIONS ? "BEGIN\tconnections" :
                      page == NEIGHBORS ? "BEGIN\tneighbors" :
                      page == INTERRUPTS ? "BEGIN\tirq-load" :
                      page == SCHEDULED_TASKS ? "BEGIN\tscheduled-tasks" :
                      page == BLOCK_DEVICES ? "BEGIN\tblock-devices" :
                      page == BLOCK_LAYOUT ? "BEGIN\tblock-layout" :
                      page == LOCAL_ACCOUNTS ? "BEGIN\taccounts" : "BEGIN";
  if (strcmp(begin,"BEGIN") && !strcmp(s,"BEGIN")) {
    stop_reader();
    receiving = false;
    snprintf(error,sizeof error,"%s",tr(T_monitor_unavailable));
    desktop_invalidate();
    return;
  }
  if (!strcmp(s,begin)) {
    receiving=true;
    querying = true;
    pending = batch_total = 0;
    if (page == CPU_CORES) health_query.pending_cpu_busy = -1;
    if (page == BOOT) pending_boot_runs = (struct BootRuns){0};
    if (live_device_page()) health_query.limited = false;
    if (page == PROCESSES) stream_process_rows = process_view_begin();
    desktop_invalidate();
    return;
  }
  if (page == BOOT && receiving && !strncmp(s,"B\t",2)) {
    struct BootRuns runs = {0};
    char *rest = s+2;
    if (read_boot_run(&rest,&runs.earliest) && read_boot_run(&rest,&runs.latest) &&
        !rest && runs.latest.measured)
      pending_boot_runs = runs;
    return;
  }
  if (page == CPU_CORES && receiving && !strncmp(s,"CPU\t",4)) {
    health_query.pending_cpu_busy = chart_percent(s+4);
    return;
  }
  if (health_page() && !strcmp(s,"LIMIT")) {
    if (receiving) health_query.limited = true;
    return;
  }
  if (page == PROCESSES && receiving && (s[0] == 'P' || s[0] == 'U') && s[1] == '\t') {
    if (process_view_append(s) && stream_process_rows) desktop_invalidate();
    return;
  }
  if (page == PROCESSES && !strcmp(s, "END")) {
    process_view_end();
    receiving = querying = false;
    error[0] = 0;
    if (process_target.pid) {
      enum ProcessDetailResult result =
          process_view_open_detail(process_target.pid,process_target.start,process_target.view);
      process_target_notice = result == PROCESS_DETAIL_MISSING ? T_proc_signal_changed :
                              result == PROCESS_DETAIL_GPU_UNAVAILABLE ? T_proc_gpu_unavailable : 0;
    }
    process_target.pid = 0;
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
        (page == CONNECTIONS && (!receiving || strcmp(key,"connection"))) ||
        (page == NEIGHBORS && (!receiving || strcmp(key,"neighbor"))) ||
        (page == LOCAL_ACCOUNTS && strcmp(key,"account")) ||
        ((local_overview() || resource_chart_keys() || page == BOOT || page == SWAP || health_page()) && !receiving)) return;
    if (remote_snapshot()) {
      if (!receiving || (strcmp(key,"bmc_record") && strcmp(key,"notice") &&
                         strcmp(key,"bmc_limit") && strcmp(key,"bmc_partial"))) return;
    } else if (remote_source() && remote_page == REMOTE_SENSORS &&
               strcmp(key,"sensor") && strcmp(key,"notice")) return;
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
    append(r->label,sizeof r->label,name);
    snprintf(r->value, sizeof r->value, "%s", value);
    snprintf(r->unit, sizeof r->unit, "%s", strsep(&rest, "\t"));
    if (rest)
      snprintf(r->state, sizeof r->state, "%s", strsep(&rest, "\t"));
    for (int i = 0; i < 6 && rest; ++i)
      snprintf(r->limits[i], sizeof r->limits[i], "%s", strsep(&rest, "\t"));
    if (page == CONNECTIONS && rest && !strcmp(r->key,"connection"))
      r->owner_start_known = row_u64(rest,&r->owner_start_ticks);
    desktop_invalidate();
    return;
  }
  if (!strcmp(s, "END")) {
    const char *const *resource_keys = resource_chart_keys();
    if ((local_overview() || remote_snapshot() || resource_keys || page == NETWORK || page == BOOT || page == SWAP || health_page()) && !receiving) return;
    if (resource_keys && (pending < 3 ||
        strcmp(batch[0].key,resource_keys[0]) || strcmp(batch[1].key,resource_keys[1]) ||
        strcmp(batch[2].key,resource_keys[2]))) {
      receiving = querying = false;
      snprintf(error,sizeof error,"%s",tr(T_monitor_unavailable));
      desktop_invalidate();
      return;
    }
    if ((page == TOP_IO && !top_io_batch_valid()) || (page == INTERRUPTS && !irq_batch_valid())) {
      receiving = querying = false;
      health_query.done = true;
      snprintf(error,sizeof error,"%s",tr(T_monitor_unavailable));
      desktop_invalidate();
      return;
    }
    if ((page == SWAP && !swap_batch_valid()) || (page == BLOCK_LAYOUT && !block_layout_batch_valid())) {
      receiving = querying = false;
      if (page == BLOCK_LAYOUT) health_query.done = true;
      snprintf(error,sizeof error,"%s",tr(T_monitor_unavailable));
      desktop_invalidate();
      return;
    }
    receiving=false;
    querying = false;
    if (page == CPU_CORES) health_query.cpu_busy = health_query.pending_cpu_busy;
    struct Row *previous = rows;
    rows = batch;
    batch = previous;
    int capacity = rows_capacity;
    rows_capacity = batch_capacity;
    batch_capacity = capacity;
    count = pending;
    total = batch_total;
    if (page == BLOCK_LAYOUT) {
      health_query.cursor = count > 1 ? 0 : -1;
      for (int i=1; i<count; ++i)
        if (!strcmp(block_layout.partition,rows[i].label)) { health_query.cursor = i-1; break; }
      if (offset > health_query.cursor) offset = health_query.cursor < 0 ? 0 : health_query.cursor;
    }
    if (page==NETWORK && !remote_source()) monitor_network_sample();
    if (page == BOOT) boot_runs = pending_boot_runs;
    if ((connection_page() || page == LOCAL_ACCOUNTS) && health_query.cursor >= count)
      health_query.cursor = count ? count-1 : 0;
    if (remote_snapshot()) {
      remote_done = true;
      if (remote_row >= count) remote_row = count-1;
    }
    time_t now = time(NULL);
    struct tm local;
    if (localtime_r(&now, &local))
      strftime(last_sample, sizeof last_sample, "%H:%M:%S", &local);
    error[0] = 0;
    if (health_page()) health_query.done = true;
    for (int k = 0; !remote_source() && (page == DEVICE || resource_keys) && k < 3; k++) {
      float value = -1;
      const char *key = resource_keys ? resource_keys[k] : chart_keys[k];
      for (int r = 0; r < count; r++)
        if (!strcmp(rows[r].key, key)) {
          value=chart_percent(rows[r].value);
          break;
        }
      memmove(charts[k], charts[k] + 1, (HISTORY - 1) * sizeof(float));
      charts[k][HISTORY - 1] = value;
    }
    if (!remote_source() && page==DEVICE) sample_gpus();
    if (!remote_source() && (page == DEVICE || resource_keys) && samples < HISTORY)
      samples++;
  } else if (*s) {
    querying = false;
    if (local_overview() || remote_snapshot() || resource_chart_keys() || page == NETWORK || page == BOOT || page == SWAP || page == SERVICES || health_page())
      receiving = false;
    if (health_page()) health_query.done = true;
    const char *message = (page == TOP_IO || page == INTERRUPTS) ? tr(T_monitor_unavailable) :
                          !strncmp(s, "ERR\t", 4) ? s + 4 : s;
    if (page == SERVICES && !strcmp(message,"service_manager_unavailable"))
      message = tr(T_services_unavailable);
    if (remote_snapshot() && !strcmp(message,"bmc_disabled")) message = tr(T_monitor_bmc_disabled);
    if (remote_snapshot() && !strcmp(message,"bmc_unavailable")) message = tr(T_monitor_unavailable);
    snprintf(error, sizeof error, "%.240s", message);
  }
  desktop_invalidate();
}
int monitor_fd(void) { return stream; }

void monitor_poll(void) {
  if ((page != DEVICE || remote_source()) && !form && window_get(WIN_MONITOR)->open) {
    if (window_get(WIN_MONITOR)->minimized ||
        ((remote_source() || log_view.live || live_device_page() || page == PRESSURE || page == BOOT ||
          page == TOP_IO || page == LOCAL_ACCOUNTS || page == INTERRUPTS || page == SCHEDULED_TASKS ||
          connection_page()) && (!linux_screen_awake() || screen_guard_active() ||
                                                 !window_content_visible(WIN_MONITOR)))) {
      if (!page_paused) {
        stop_reader();
        if (remote_source()) receiving = false;
        process_view_reset();
        page_paused = true;
      }
      return;
    }
    if (page_paused) {
      page_paused = false;
      if (log_view.open) {
        if (!log_view.done) refresh_report();
      } else if (!(remote_snapshot() && remote_done) &&
                 (live_device_page() || !health_page() || !health_query.done)) start(false);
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
      bool finished = (health_query.reader && health_query.done && !live_device_page()) ||
                      (remote_snapshot() && remote_done);
      if (health_query.reader) health_query.done = true;
      stop_reader();
      if (local_overview()) receiving=false;
      saving = false;
      if (log_view.open) {
        if (!log_view.done) log_view_line("ERR\t");
      } else if (added)
        start(false);
      else if (!finished && !*error)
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
static const struct ControlRect form_back = {8,4,40,36};
static const struct ControlRect form_protocol[] = {{18,54,145,36},{172,54,130,36}};
static const struct ControlRect form_cipher[] = {{18,254,148,36},{175,254,138,36}};
static const struct ControlRect form_save = {18,308,155,36};

static void draw_form(int w) {
  if (!saving) control_icon_action(form_back,IC_BACK,T_back,false);
  label(55, 17, tr(T_monitor_add), INK, 1, w - 10);
  int left = 18, middle = w / 2;
  for (unsigned i = 0; i < 2; ++i) {
    struct ControlRect button = form_protocol[i];
    control_action(button.x,button.y,button.w,IC_MONITOR,i ? "IPMI" : "Redfish",i == ipmi);
  }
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
    for (unsigned i = 0; i < 2; ++i) {
      struct ControlRect button = form_cipher[i];
      control_action(button.x,button.y,button.w,IC_CHECK,i ? "3 · SHA1" : "17 · SHA256",i == cipher3);
    }
  }
  control_action(form_save.x,form_save.y,form_save.w,IC_CHECK,tr(T_monitor_save),true);
  if (*error)
    wrap(18, 354, w - 15, error, 354, 430, DANGER_INK);
}
static int visible_charts(int indices[3]) {
  int count = 0;
  for (int k=0; k<3; ++k) {
    if (page == DEVICE && k == 1 && !local_page_enabled(GPU_DEVICES)) continue;
    if (page == DEVICE && k == 2 && !local_page_enabled(MEMORY)) continue;
    if (page == MEMORY && k > 0 && !local_page_enabled(PRESSURE)) continue;
    indices[count++] = k;
  }
  return count;
}

static int chart_width(int width,int count) { return (width - 8*(count-1))/count; }

static struct ControlRect cpu_chart_shortcut(int x,int y,int w) {
  return (struct ControlRect){x+w-39,y+6,32,28};
}
static void chart(int x, int y, int w, int k, float maximum) {
  static const char *names[] = {"CPU", "GPU", "RAM"};
  static const char *pressure_names[] = {"CPU", "RAM", "I/O"};
  static const unsigned memory_names[] = {T_monitor_ram_used, T_monitor_ram_some, T_monitor_ram_full};
  const bool stall = page == PRESSURE || (page == MEMORY && k > 0);
  const char *heading = page == MEMORY ? tr(memory_names[k]) : names[k];
  char title[36];
  if (page == PRESSURE) {
    snprintf(title,sizeof title,"%s · %s",pressure_names[k],tr(T_pressure_chart_period));
    heading = title;
  }
  control_card(x, y, w, 105);
  label(x + 12, y + 9, heading, DIM, 1, x + w - 6);
  if (page == DEVICE && k == 0)
    control_icon_action(cpu_chart_shortcut(x,y,w),IC_MONITOR,T_cpu_cores,false);
  float v = samples ? charts[k][HISTORY - 1] : -1;
  char txt[24];
  if (v >= 0)
    snprintf(txt, sizeof txt, stall ? "%.2f %%" : "%.1f %%", (double)v);
  else
    snprintf(txt, sizeof txt, "—");
  label(x + 12, y + 31, txt, INK, 2, x + w - 6);
  int cw = w - 24;
  int height = 30;
  if (stall) {
    height = 23;
    if (v >= 0) {
      snprintf(txt,sizeof txt,"0–%.0f %%",(double)maximum);
      int right = x+w-12;
      label(right-text_width(txt),y+55,txt,DIM,1,right);
    }
  }
  rect(x + 12, y + 92, cw, 1, LINE);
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
static float pressure_scale(void) {
  float peak = 0;
  for (int k = page == MEMORY ? 1 : 0; k < 3; ++k)
    for (int i = HISTORY-samples; i < HISTORY; ++i)
      if (charts[k][i] > peak) peak = charts[k][i];
  static const float scales[] = {1,5,20,100};
  for (size_t i = 0; i < sizeof scales / sizeof *scales; ++i)
    if (peak <= scales[i]) return scales[i];
  return 100;
}
static int skip_chart_rows(int length) {
  return resource_chart_keys() ? (length < 3 ? length : 3) : 0;
}
/* 首次取樣逐筆呈現，之後等整批完成才一起更換圖表與明細。 */
static bool preview_batch(void) {
  return receiving && pending && !(local_overview() && samples);
}
static int view_count(void) {
  int length = preview_batch() ? pending : count;
  return length-skip_chart_rows(length);
}
static int view_total(void) {
  int length = preview_batch() ? batch_total : total;
  return length-skip_chart_rows(length);
}
static const struct Row *view_rows(void) {
  const struct Row *data = preview_batch() ? batch : rows;
  int length = preview_batch() ? pending : count;
  return data ? data+skip_chart_rows(length) : NULL;
}
static int graphics_overview_index(void) {
  if (page != DEVICE || remote_source() || !local_page_enabled(GPU_DEVICES)) return -1;
  const struct Row *data = view_rows();
  int length = view_count();
  if (!length) return -1;
  for (int i = 0; i < length; ++i)
    if (!strcmp(data[i].key,"cpu")) return i+1;
  return 0;
}
static int reading_count(void) {
  int rows = view_count();
  return rows + (rows && page == DEVICE && !remote_source());
}
static const char *graphics_overview_value(void) {
  /* 多顯卡時，負載感測器可能與桌面合成器使用不同裝置。 */
  const struct Row *data=view_rows();
  for (int i=0;i<view_count();++i)
    if (!strcmp(data[i].key,"gpu") && *data[i].label && chart_percent(data[i].value)>=0)
      return data[i].label;
  const char *name = graphics_device();
  return name && *name && graphics_device_kind() != GFX_DEVICE_CPU ? name : tr(T_hardware_unreported);
}
static struct ListView source_list(int h) {
  return list_view((struct ControlRect){8,43,SIDE_W-30,h-98},34);
}
static int remote_columns(int right) {
  int available = right-CONTENT_X;
  if (available >= REMOTE_PAGES*CONTROL_QUICK_WIDTH+(REMOTE_PAGES-1)*4) return REMOTE_PAGES;
  if (available >= 4*CONTROL_QUICK_WIDTH+3*CONTROL_QUICK_GAP) return 4;
  return available >= 2*CONTROL_QUICK_WIDTH+CONTROL_QUICK_GAP ? 2 : 1;
}
static int remote_caption_y(int right) {
  int columns = remote_columns(right);
  return 51 + ((REMOTE_PAGES+columns-1)/columns)*(CONTROL_QUICK_HEIGHT+CONTROL_QUICK_GAP);
}
static int monitor_row_height(void) {
  return remote_snapshot() ? 58 : remote_source() && remote_page == REMOTE_SENSORS ? 46 : ROW_H;
}
static int boot_comparison_height(int right) {
  return page == BOOT && right-CONTENT_X >= 160 && boot_runs.latest.measured && view_count()
    ? (boot_runs.earliest.measured ? 126 : 92) : 0;
}
static int list_y(int right) {
  int top = remote_source() ? remote_caption_y(right)+25 :
            page == DEVICE ? 230 : page == BOOT ? 55+boot_comparison_height(right) : page == PRESSURE ? 197 : 173;
  return top + (*error && (view_count() || (page==DEVICE && !remote_source())) ? 43 : 0);
}
static struct ListView reading_list(int right, int h) {
  int top = list_y(right);
  return list_view((struct ControlRect){CONTENT_X,top,right-SCROLL_ZONE-CONTENT_X,h-(page == DEVICE && !remote_source() ? 10 : 38)-top},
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
    {"memory_active",T_monitor_ram_active},
    {"memory_inactive",T_monitor_ram_inactive},
    {"memory_active_anon",T_monitor_ram_active_anon},
    {"memory_inactive_anon",T_monitor_ram_inactive_anon},
    {"memory_active_file",T_monitor_ram_active_file},
    {"memory_inactive_file",T_monitor_ram_inactive_file},
    {"boot_uptime",T_boot_uptime}, {"boot_awake",T_boot_awake}, {"boot_suspended",T_boot_suspended},
    {"boot_launch",T_boot_launch}, {"boot_splash",T_boot_splash}, {"boot_first",T_boot_first},
    {"boot_desktop",T_boot_desktop}, {"boot_vulkan",T_boot_vulkan}, {"boot_renderer",T_boot_renderer},
    {"boot_initial_first",T_boot_initial_first}, {"boot_initial_desktop",T_boot_initial_desktop},
    {"boot_vulkan_wait",T_boot_vulkan_wait},
    {"pressure_cpu_some",T_pressure_cpu_some}, {"pressure_memory_some",T_pressure_memory_some},
    {"pressure_memory_full",T_pressure_memory_full}, {"pressure_io_some",T_pressure_io_some},
    {"pressure_io_full",T_pressure_io_full}, {"pressure_load",T_pressure_load},
    {"agent_battery",T_agent_battery},
    {"agent_ram",T_agent_ram},
    {"agent_host_ram",T_agent_host_ram},
    {"agent_group_ram",T_agent_group_ram},
    {"agent_cpu_quota",T_agent_cpu_quota},
    {"agent_affinity",T_agent_affinity},
    {"agent_tasks",T_agent_tasks},
    {"agent_fds",T_agent_fds}, {"agent_as",T_agent_as},
    {"agent_threads",T_agent_threads},
    {"agent_cache",T_agent_cache},
    {"agent_dispatch",T_dispatch_slots},
    {"pressure_running",T_pressure_running}, {"pressure_blocked",T_pressure_blocked},
  };
  if (page == BOOT && boot_runs.earliest.measured && !strcmp(row->key,"boot_first"))
    return tr(T_boot_latest_first);
  for (size_t i = 0; i < sizeof labels / sizeof *labels; ++i)
    if (!strcmp(row->key,labels[i].key)) return tr(labels[i].caption);
  return row->label;
}

static const char *dispatch_reason(const char *code) {
  if (!strcmp(code,"capacity")) return tr(T_dispatch_capacity);
  if (!strcmp(code,"memory")) return tr(T_dispatch_memory);
  if (!strcmp(code,"io")) return tr(T_dispatch_io);
  if (!strcmp(code,"cpu")) return tr(T_dispatch_cpu);
  if (!strcmp(code,"cgroup_memory")) return tr(T_dispatch_cgroup_memory);
  if (!strcmp(code,"cpu_affinity")) return tr(T_dispatch_cpu_affinity);
  if (!strcmp(code,"cgroup_cpu")) return tr(T_dispatch_cgroup_cpu);
  if (!strcmp(code,"process_as")) return tr(T_dispatch_process_as);
  if (!strcmp(code,"process_fds")) return tr(T_dispatch_process_fds);
  if (!strcmp(code,"cgroup_pids")) return tr(T_dispatch_cgroup_pids);
  if (!strcmp(code,"thermal")) return tr(T_dispatch_thermal);
  if (!strcmp(code,"battery")) return tr(T_dispatch_battery);
  if (!strcmp(code,"low_power")) return tr(T_dispatch_low_power);
  if (!strcmp(code,"contention")) return tr(T_dispatch_contention);
  return tr(T_unknown);
}

static void dispatch_reading(const struct Row *r,int x,int y,int right) {
  char text[160];
  snprintf(text,sizeof text,"%s · %s",r->value,dispatch_reason(r->unit));
  label(x,y+6,text,INK,1,right);
  int end=x+text_width(text);
  unsigned workers,capacity;
  char extra;
  if (right-end<64 || sscanf(r->value,"%1u / %1u%c",&workers,&capacity,&extra)!=2 ||
      !workers || workers>capacity || capacity>4) return;
  int width=(right-end-12)/(int)capacity;
  if (width>20) width=20;
  for (unsigned i=0;i<capacity;++i)
    rect(right-(int)(capacity-i)*width,y+11,width-3,7,i<workers ? ACCENT : LINE);
}

static uint64_t boot_run_duration(struct BootRun run) {
  return run.accelerated ? run.vulkan : run.first;
}

static void boot_comparison_run(int x,int right,int y,struct BootRun run,uint64_t maximum,unsigned title) {
  char duration[48];
  snprintf(duration,sizeof duration,"%llu.%03llu s",
           (unsigned long long)(run.first/1000),(unsigned long long)(run.first%1000));
  int split = right-text_width(duration)-10;
  label(x,y,tr(title),INK,1,split-4);
  label(split,y,duration,INK,1,right);
  int width = right-x, bar_y = y+23;
  int first = (int)((double)run.first/(double)maximum*width);
  int total = (int)((double)boot_run_duration(run)/(double)maximum*width);
  rounded(x,bar_y,width,7,3,LINE);
  if (first > 0) rect(x,bar_y,first,7,ACCENT);
  if (total > first) rect(x+first,bar_y,total-first,7,CHART_ALT);
}

static void draw_boot_comparison(int x,int right) {
  int height = boot_comparison_height(right);
  if (!height) return;
  uint64_t first_total = boot_run_duration(boot_runs.earliest);
  uint64_t last_total = boot_run_duration(boot_runs.latest);
  uint64_t maximum = first_total > last_total ? first_total : last_total;
  if (!maximum) maximum = 1;
  control_card(x,54,right-x,height-8);
  x += 10;
  right -= 10;
  label(x,62,tr(T_boot_compare_title),INK,1,right);
  rounded(x,86,8,8,3,ACCENT);
  label(x+13,82,tr(T_boot_compare_frame),DIM,1,right);
  if (first_total > boot_runs.earliest.first || last_total > boot_runs.latest.first) {
    int legend = x+21+text_width(tr(T_boot_compare_frame));
    rounded(legend,86,8,8,3,CHART_ALT);
    label(legend+13,82,tr(T_boot_compare_vulkan),DIM,1,right);
  }
  if (boot_runs.earliest.measured)
    boot_comparison_run(x,right,101,boot_runs.earliest,maximum,T_boot_compare_earliest);
  boot_comparison_run(x,right,boot_runs.earliest.measured?135:101,boot_runs.latest,maximum,T_boot_compare_latest);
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
    return SUCCESS_INK;
  if (!strcmp(state, "warning"))
    return WARNING_INK;
  if (!strcmp(state, "critical"))
    return DANGER_INK;
  return DIM;
}
static void updated_at(int x, int y, int right, const char *stamp) {
  if (!*stamp)
    return;
  char text[100];
  snprintf(text, sizeof text, "%s  %s", tr(T_monitor_updated), stamp);
  label(x, y, text, DIM, 1, right);
}
enum { DEVICE_SUMMARY_ROWS = 6, DEVICE_CARD_Y = 73, DEVICE_CARD_H = 121 };
static const char *device_reading(const char *key) {
  const struct Row *data=view_rows();
  for (int i=0;i<view_count();++i) if (!strcmp(data[i].key,key)) return data[i].value;
  return NULL;
}
static const enum LocalPage device_pages[]={CPU_CORES,GPU_DEVICES,MEMORY};

static struct ControlRect device_card(int right,int index) {
  int span=right-CONTENT_X;
  int left=(span+8)*index/3;
  int next=(span+8)*(index+1)/3;
  return (struct ControlRect){CONTENT_X+left,DEVICE_CARD_Y,next-left-8,DEVICE_CARD_H};
}

static float device_value(int metric) {
  return samples ? charts[metric][HISTORY-1] : chart_percent(device_reading(chart_keys[metric]));
}

static bool device_memory(const char *used,const char *total,uint64_t *occupied,uint64_t *capacity) {
  double a=monitor_number(used), b=monitor_number(total);
  if (a<0 || b<=0 || a>b || b>=0x1p43) return false;
  *occupied=(uint64_t)(a*1048576);
  *capacity=(uint64_t)(b*1048576);
  return *capacity!=0;
}

static long device_cpu_count(void) {
  static uint64_t checked;
  static long cores;
  uint64_t now=hal.millis()+1;
  if (checked && now-checked<30000) return cores;
  checked=now;
  FILE *stat=fopen("/proc/stat","r");
  cores=0;
  if (stat) {
    char line[512];
    while (fgets(line,sizeof line,stat) && !strncmp(line,"cpu",3))
      cores+=line[3]>='0' && line[3]<='9';
    fclose(stat);
  }
  if (!cores) cores=sysconf(_SC_NPROCESSORS_ONLN);
  return cores;
}
static bool device_summary_metric(const char *key) {
  static const char *const keys[]={"cpu","gpu","memory","memory_used","memory_total"};
  for (size_t i=0;i<sizeof keys/sizeof *keys;++i) if (!strcmp(key,keys[i])) return true;
  return false;
}
static int device_row_count(void) {
  int length=DEVICE_SUMMARY_ROWS;
  const struct Row *data=view_rows();
  for (int i=0;i<view_count();++i) if (!device_summary_metric(data[i].key)) ++length;
  return length;
}
/* 未取得樣本時不畫零負載；讀值與圖表共用同一個百分比範圍。 */
static bool device_percent(float value) {
  return isfinite(value) && value>=0 && value<=100;
}
static void device_line(int x,int y,int width,int height,const float *points,unsigned color,bool fill) {
  int previous=-1;
  for (int column=0;column<width;++column) {
    float index=(float)column*(HISTORY-1)/(width-1>0 ? width-1 : 1);
    int first=(int)index, second=first+1<HISTORY ? first+1 : first;
    float a=points[first],b=points[second];
    if (first<HISTORY-samples || !device_percent(a) || !device_percent(b)) { previous=-1; continue; }
    int point=y+height-2-(int)((a+(b-a)*(index-first))*(height-3)/100);
    if (previous<0) previous=point;
    int top=point<previous ? point : previous;
    int bottom=point>previous ? point : previous;
    if (fill) rect(x+column,point+2,1,y+height-point-2,ROW_SURFACE);
    rect(x+column,top,1,bottom-top+2,color);
    previous=point;
  }
}
static void device_graph(int x,int y,int width,int metric,unsigned color) {
  const int height=29;
  if (width<=0) return;
  rect(x,y+height,width,1,LINE);
  if (metric==2) {
    float value=device_value(metric);
    if (!device_percent(value)) return;
    int bars=(width+2)/5;
    int lit=(int)(value*bars/100.f+.5f);
    int start=x+(width-bars*5+2)/2;
    for (int i=0;i<bars;++i) {
      rounded(start+i*5,y+13,3,15,1,i<lit ? color : LINE);
    }
    return;
  }
  device_line(x,y,width,height,charts[metric],color,true);
}
static void gpu_summary(int x,int y,int width) {
  const unsigned colors[]={0x138899,0xd87827};
  rect(x,y+79,width,1,LINE);
  for (int k=0;k<2;k++) {
    const struct GpuTrace *trace=&gpu_traces[k];
    const char *name=trace->name;
    if (!strncmp(name,"NVIDIA GeForce ",15)) name+=15;
    float value=trace->history[HISTORY-1];
    char text[24]="—";
    if (device_percent(value)) snprintf(text,sizeof text,"%.1f %%",(double)value);
    int row=y+k*21, w=width<110 ? 40 : 54;
    rect(x,row+9,9,3,colors[k]);
    if (width>w+17) control_ellipsis((struct ControlRect){x+13,row,width-w-16,21},name,INK,12);
    control_fit_caption((struct ControlRect){x+width-w,row,w,21},text,INK,12,false);
    device_line(x,y+50,width,29,trace->history,colors[k],false);
  }
}
static void device_summary(int x,int right,int h) {
  static const unsigned titles[]={T_monitor_card_cpu,T_monitor_card_gpu,T_monitor_card_ram};
  static const char *short_titles[]={"CPU","GPU","RAM"};
  static const enum Icon icons[]={IC_MONITOR,IC_COLORS,IC_USAGE};
  const unsigned colors[]={ACCENT,0x238899,CHART_ALT};
  const char *used=device_reading("memory_used"),*total_ram=device_reading("memory_total");
  const char *gpu=graphics_overview_value();
  char memory[80]="—",available[80]="—",cores[72]="—",used_text[32]="—";
  uint64_t occupied,capacity;
  if (device_memory(used,total_ram,&occupied,&capacity)) {
    char total_text[32];
    monitor_format_bytes(used_text,sizeof used_text,occupied);
    monitor_format_bytes(total_text,sizeof total_text,capacity);
    snprintf(memory,sizeof memory,"%s / %s",used_text,total_text);
    monitor_format_bytes(available,sizeof available,capacity-occupied);
  }
  long n=device_cpu_count();
  if (n>0) snprintf(cores,sizeof cores,tr(T_monitor_core_count),n);
  char values_pct[3][24];
  for (int i=0;i<3;i++) {
    float value=device_value(i);
    if (device_percent(value)) snprintf(values_pct[i],sizeof values_pct[i],"%.1f %%",(double)value);
    else strcpy(values_pct[i],"—");
  }
  const char *notes[]={cores,gpu,memory};
  int refresh=right-34;
  int title_end=refresh-8;
  row_label_pixels(x,44,right-x,19,tr(T_monitor_device_subtitle),DIM,13,false);
  if (querying) linux_activity(right-25,16,ACCENT);
  else control_icon_action((struct ControlRect){refresh,9,34,34},IC_RELOAD,T_hardware_refresh,false);
  if (*last_sample && right-x>=360) {
    char stamp[96];
    snprintf(stamp,sizeof stamp,"%s %s",tr(T_monitor_updated),last_sample);
    int stamp_x=refresh-text_width_pixels(stamp,12)-10;
    if (stamp_x-x>=text_width_pixels(tr(T_monitor_local),20)+12) {
      title_end=stamp_x-12;
      row_label_pixels(stamp_x,9,refresh-stamp_x-5,34,stamp,DIM,12,false);
    }
  }
  control_fit_caption((struct ControlRect){x,10,title_end-x,33},tr(T_monitor_local),INK,25,false);
  for (int i=0;i<3;++i) {
    struct ControlRect card=device_card(right,i);
    int left=card.x, width=card.w, pad=width<115 ? 8 : 11;
    int inner=width-2*pad;
    control_card(left,card.y,width,card.h);
    int title_space=width-pad-34;
    const char *title=tr(titles[i]);
    if (text_width_pixels(title,12)>title_space) title=short_titles[i];
    control_fit_caption((struct ControlRect){left+pad,card.y+8,title_space,24},title,INK,14,false);
    linux_icon(icons[i],left+width-pad-18,card.y+11,18,colors[i],0);
    if (local_page_enabled(device_pages[i])) control_hint(card,page_labels[device_pages[i]]);
    if (i==1 && samples && *gpu_traces[1].name) {
      gpu_summary(left+pad,card.y+30,inner);
      continue;
    }
    control_fit_caption((struct ControlRect){left+pad,card.y+30,inner,29},values_pct[i],INK,24,false);
    device_graph(left+pad,card.y+62,inner,i,colors[i]);
    const char *note=notes[i];
    char compact[32];
    if (text_width_pixels(note,12)>inner) {
      if (i==2) note=used_text;
      if (i==0 && n>0) {
        snprintf(compact,sizeof compact,"%ld CPU",n);
        note=compact;
      }
    }
    control_ellipsis((struct ControlRect){left+pad,card.y+94,inner,21},note,DIM,12);
  }
  control_fit_caption((struct ControlRect){x,202,right-x,23},tr(T_monitor_device_details),INK,16,false);
  if (*error) row_label_pixels(x,232,right-x,35,tr(view_count() ? T_monitor_stale : T_monitor_unavailable),DANGER_INK,13,false);
  struct utsname system;
  char platform[112]="—",uptime[64]="—";
  if (!uname(&system)) {
    const char *arch=strcmp(system.machine,"aarch64") ? system.machine : "ARM64";
    snprintf(platform,sizeof platform,"%.24s · %.22s %.40s",arch,system.sysname,system.release);
  }
  struct timespec boot;
  if (!clock_gettime(CLOCK_BOOTTIME,&boot)) {
    uint64_t minutes=(uint64_t)boot.tv_sec/60;
    snprintf(uptime,sizeof uptime,tr(T_monitor_uptime_value),(unsigned long long)(minutes/1440),
             (unsigned long long)(minutes/60%24),(unsigned long long)(minutes%60));
  }
  const unsigned fields[]={T_cpu_busy,T_monitor_card_gpu,T_monitor_memory,T_monitor_ram_available,T_about_arch,T_boot_uptime};
  const char *values[]={values_pct[0],gpu,memory,available,platform,uptime};
  struct ListView list=reading_list(right,h);
  int displayed=device_row_count();
  offset=(int)scroll_step((size_t)offset,scroll_last((size_t)displayed,(size_t)list.rows),0);
  int visible=displayed<list.rows ? displayed : list.rows;
  control_card(list.area.x,list.area.y,list.area.w,visible*ROW_H+2);
  const struct Row *readings=view_rows();
  int next=0;
  for (int i=0;i<displayed && i<offset+list.rows;++i) {
    const char *name,*value;
    char converted[156];
    if (i<DEVICE_SUMMARY_ROWS) { name=tr(fields[i]); value=values[i]; }
    else {
      while (device_summary_metric(readings[next].key)) ++next;
      const struct Row *item=&readings[next++];
      name=item->label;
      snprintf(converted,sizeof converted,"%s %s",item->value,item->unit);
      value=converted;
    }
    if (i<offset) continue;
    struct ControlRect r=list_view_row(list,i-offset);
    r.x+=1; r.w-=2;
    list_view_row_draw(r,false,i%2!=0);
    int font=r.w<390 ? 12 : 13;
    int split=r.w*36/100;
    if (split<122) split=r.w<265 ? r.w*46/100 : 122;
    if (i==1 && text_width_pixels(name,font)>split-20) name="GPU";
    if (i==4 && text_width_pixels(platform,font)>r.w-split-10) {
      char *suffix=strchr(platform,'-');
      if (suffix) *suffix=0;
    }
    control_ellipsis((struct ControlRect){r.x+11,r.y,split-20,r.h},name,INK,font);
    control_ellipsis((struct ControlRect){r.x+split,r.y,r.w-split-10,r.h},value,INK,font);
  }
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
  if (remote_snapshot()) {
    control_detail_title(x,right,tr(T_card_details),T_back);
    control_card(x,63,right-x,h-108);
    int next = wrap(x+13,79,right-13,detail.label,79,126,DIM);
    wrap(x+13,next+9,right-13,detail.value,next+9,h-55,INK);
    updated_at(x,h-29,right,detail_time);
    return;
  }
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
static bool scheduled_list(void) { return page == SCHEDULED_TASKS && !*io_detail; }
static struct ControlRect schedule_search_box(int right) {
  return (struct ControlRect){CONTENT_X,76,right-CONTENT_X-48,34};
}
static struct ControlRect schedule_search_submit(int right) {
  return (struct ControlRect){right-40,76,40,34};
}
static struct ControlRect schedule_search_clear(struct ControlRect box) {
  return (struct ControlRect){box.x+box.w-34,box.y,34,box.h};
}
static struct ListView io_list(int right, int h, int height, bool actions) {
  if (page==NETWORK) {
    int top=*io_detail ? (h>=450 ? 244 : 234) : 80;
    return list_view((struct ControlRect){CONTENT_X,top,right-SCROLL_ZONE-CONTENT_X,h-(*io_detail ? 16 : 39)-top},height);
  }
  if (page==DISKS) {
    int top=*io_detail ? 229 : 80;
    return list_view((struct ControlRect){CONTENT_X,top,right-SCROLL_ZONE-CONTENT_X,h-(*io_detail ? 17 : 39)-top},height);
  }
  int top = actions || scheduled_list() ? 120 : page == INTERRUPTS && !*io_detail ? 89 : 80;
  return list_view((struct ControlRect){CONTENT_X,top,right-SCROLL_ZONE-CONTENT_X,h-42-top},height);
}
enum { IRQ_HARD, IRQ_SOFT, IRQ_TOTAL, IRQ_RATE, IRQ_CONTROLS };
static struct ControlRect irq_button(int right,unsigned option) {
  int width = (right-CONTENT_X-14)/IRQ_CONTROLS;
  if (width > 118) width = 118;
  if (width < 0) width = 0;
  return (struct ControlRect){CONTENT_X+(int)option*width+(option >= IRQ_TOTAL ? 10 : 0),
                             49,width-2,32};
}
static struct ControlRect io_mount_button(bool analyze) {
  return (struct ControlRect){CONTENT_X+(analyze ? 48 : 0),76,40,36};
}
static struct ControlRect storage_button(int right) {
  return (struct ControlRect){right-40,40,40,36};
}
static struct ControlRect top_io_button(int right) {
  return (struct ControlRect){right-88,40,40,36};
}
static struct ControlRect block_devices_button(int right) {
  return (struct ControlRect){right-136,40,40,36};
}
static struct ControlRect connections_button(int right) {
  return (struct ControlRect){right-35,49,35,27};
}
static struct ControlRect neighbors_button(int right) {
  return (struct ControlRect){right-76,49,35,27};
}
static struct ControlRect monitor_refresh_button(int right) {
  return control_quick_button(right-CONTROL_QUICK_WIDTH,10);
}

static struct ControlRect block_layout_button(int right) { return control_quick_button(right-88,10); }
static struct ControlRect block_layout_track(int right) {
  return (struct ControlRect){CONTENT_X,80,right-CONTENT_X-3,26};
}
static struct ListView block_layout_list(int right,int h) {
  return list_view((struct ControlRect){CONTENT_X,143,right-CONTENT_X-SCROLL_ZONE,h-154},46);
}
static struct ScrollBar block_layout_bar(int right,int h) {
  struct ListView list = block_layout_list(right,h);
  return scroll_bar((struct ControlRect){right-22,list.area.y,22,list.area.h},
                    (size_t)block_layout_count(),(size_t)list.rows,(size_t)offset);
}
static uint64_t block_layout_capacity(void) {
  uint64_t capacity=0;
  if (count && !*error) row_u64(rows[0].value,&capacity);
  return capacity;
}
static struct ControlRect block_layout_span(struct ControlRect track, uint64_t capacity, uint64_t start,uint64_t length) {
  int left = (int)((__uint128_t)start*(unsigned)track.w/capacity);
  int end = (int)((__uint128_t)(start+length)*(unsigned)track.w/capacity);
  return (struct ControlRect){track.x+left,track.y+3,end>left ? end-left : 1,track.h-6};
}
static void draw_block_layout(int right,int h) {
  int x = CONTENT_X;
  control_detail_title(x,block_layout_button(right).x-4,tr(T_block_layout),T_back);
  if (querying) linux_activity(right-27,18,ACCENT);
  else control_icon_action(monitor_refresh_button(right),IC_RELOAD,T_hardware_refresh,false);
  if (!count || *error) {
    label(x,60,tr(querying ? T_monitor_loading : T_monitor_unavailable),DIM,1,right);
    return;
  }
  uint64_t capacity = block_layout_capacity();
  char amount[40], text[260];
  monitor_format_bytes(amount,sizeof amount,capacity);
  snprintf(text,sizeof text,"%.64s (%s) · %s",rows[0].label,rows[0].unit,amount);
  row_label(x,49,right-x,26,text,INK,1,false);
  if (!capacity) { label(x,90,tr(T_block_layout_no_media),DIM,1,right); return; }
  struct ControlRect track = block_layout_track(right);
  if (track.w<=0) return;
  rounded(track.x,track.y,track.w,track.h,5,CONTROL_BOUNDARY);
  for (int i=0; i<block_layout_count(); ++i) {
    uint64_t start=0,length=0;
    row_u64(rows[i+1].value,&start);
    row_u64(rows[i+1].unit,&length);
    struct ControlRect part = block_layout_span(track,capacity,start,length);
    rect(part.x,part.y,part.w,part.h,TINT);
    if (part.w>1) rect(part.x+part.w-1,part.y,1,part.h,LINE);
  }
  if (block_layout_copy()) {
    const struct Row *selected_part = &rows[health_query.cursor+1];
    uint64_t start=0,length=0;
    row_u64(selected_part->value,&start);
    row_u64(selected_part->unit,&length);
    struct ControlRect part = block_layout_span(track,capacity,start,length);
    rect(part.x,part.y,part.w,part.h,ACCENT);
    control_icon_action(block_layout_button(right),IC_COPY,T_block_layout_copy,false);
  }
  unsigned note = !strcmp(rows[0].state,"1") ? T_block_layout_overlap : T_block_layout_outside;
  row_label(x,109,right-x,26,tr(note),DIM,1,false);
  if (!block_layout_count()) { label(x,152,tr(T_block_layout_empty),DIM,1,right); return; }
  struct ListView list = block_layout_list(right,h);
  offset = (int)scroll_step((size_t)offset,block_layout_bar(right,h).last,0);
  for (int i=0; i<list.rows && offset+i<block_layout_count(); ++i) {
    int index = offset+i;
    const struct Row *part = &rows[index+1];
    struct ControlRect row = list_view_row(list,i);
    list_view_row_draw(row,index==health_query.cursor,index%2!=0);
    snprintf(text,sizeof text,"%.64s · %s",part->label,part->state);
    row_label(row.x+8,row.y,row.w-16,23,text,INK,1,false);
    uint64_t start=0,length=0;
    row_u64(part->value,&start);
    row_u64(part->unit,&length);
    char start_label[40];
    monitor_format_bytes(start_label,sizeof start_label,start);
    monitor_format_bytes(amount,sizeof amount,length);
    snprintf(text,sizeof text,"%s %s   ·   %s %s",tr(T_block_start),start_label,tr(T_block_layout_length),amount);
    row_label(row.x+8,row.y+23,row.w-16,22,text,DIM,1,false);
  }
  scroll_bar_draw(block_layout_bar(right,h),&monitor_scroll_input[MONITOR_DATA_PANE]);
}

static void block_layout_select(int index,int right,int h) {
  if (*error || index<0 || index>=block_layout_count()) return;
  health_query.cursor = index;
  snprintf(block_layout.partition,sizeof block_layout.partition,"%.64s",rows[index+1].label);
  int visible = block_layout_list(right,h).rows;
  if (index<offset) offset = index;
  else if (visible && index>=offset+visible) offset = index-visible+1;
  scroll_bar_show(&monitor_scroll_input[MONITOR_DATA_PANE],hal.millis());
  desktop_invalidate();
}

static void block_layout_back(void) {
  page = BLOCK_DEVICES;
  start(false);
  snprintf(io_detail,sizeof io_detail,"%s",block_layout.return_detail);
  offset = block_layout.return_scroll;
}

static void tap_block_layout(int x,int y,int right,int h) {
  if (control_contains(control_detail_back(CONTENT_X),x,y)) { block_layout_back(); return; }
  if (control_contains(monitor_refresh_button(right),x,y)) { start(false); return; }
  if (control_contains(block_layout_button(right),x,y)) {
    const char *range = block_layout_copy();
    if (range) clipboard_copy(range);
    return;
  }
  struct ControlRect track = block_layout_track(right);
  uint64_t capacity = block_layout_capacity();
  if (capacity && control_contains(track,x,y)) {
    int picked = -1;
    uint64_t shortest = UINT64_MAX;
    for (int i=0; i<block_layout_count(); ++i) {
      uint64_t start=0,length=0;
      row_u64(rows[i+1].value,&start);
      row_u64(rows[i+1].unit,&length);
      struct ControlRect range = block_layout_span(track,capacity,start,length);
      if (x>=range.x && x<range.x+range.w && length<=shortest) { picked = i; shortest = length; }
    }
    block_layout_select(picked,right,h);
  } else {
    int hit = list_view_hit(block_layout_list(right,h),x,y);
    if (hit>=0) block_layout_select(offset+hit,right,h);
  }
}

static void key_block_layout(unsigned key,int right,int h) {
  if (key==KEY_ESCAPE || key==KEY_BACKSPACE) { block_layout_back(); return; }
  if (key==KEY_F5) { start(false); return; }
  int last = block_layout_count()-1;
  if (last<0) return;
  int index = health_query.cursor, visible = block_layout_list(right,h).rows;
  if (key==KEY_HOME) index = 0;
  else if (key==KEY_END) index = last;
  else if (key==KEY_LEFT || key==KEY_UP) index--;
  else if (key==KEY_RIGHT || key==KEY_DOWN) index++;
  else if (key==KEY_PAGEUP) index -= visible;
  else if (key==KEY_PAGEDOWN) index += visible;
  else return;
  block_layout_select(index<0 ? 0 : index>last ? last : index,right,h);
}

static struct ControlRect memory_swap_button(int right) {
  return (struct ControlRect){right-80,10,34,34};
}

static unsigned swap_devices(void) {
  return count > 2 ? (unsigned)(count-2) : 0;
}

static unsigned swap_detail_rows(void) {
  return !strcmp(detail.state,"zram") ? 9 : 4;
}

static struct ListView swap_list(int right,int h) {
  int y = showing_detail ? 90 : 173;
  return list_view((struct ControlRect){CONTENT_X,y,right-SCROLL_ZONE-CONTENT_X,h-y-38},
                   showing_detail ? ROW_H : 59);
}

static struct ScrollBar swap_bar(int right,int h) {
  struct ListView list = swap_list(right,h);
  return scroll_bar((struct ControlRect){right-22,list.area.y,22,list.area.h},
                    showing_detail ? swap_detail_rows() : swap_devices(),(size_t)list.rows,
                    (size_t)(showing_detail ? io_top : offset));
}

static void swap_amount(char out[32],const char *value,bool speed) {
  uint64_t bytes;
  if (!row_u64(value,&bytes)) {
    strcpy(out,"—");
    return;
  }
  monitor_format_bytes(out,30,bytes);
  if (speed) strcat(out,"/s");
}

static const char *swap_type(const struct Row *row) {
  return !strcmp(row->state,"zram") ? "zram" :
         tr(!strcmp(row->state,"file") ? T_monitor_swap_file : T_monitor_swap_partition);
}

static void open_swap_detail(unsigned index) {
  if (index >= swap_devices()) return;
  detail = rows[index+2];
  snprintf(detail_time,sizeof detail_time,"%s",last_sample);
  showing_detail = true;
  io_top = 0;
  desktop_invalidate();
}

static void swap_back(void) {
  if (showing_detail) showing_detail = false;
  else {
    page = MEMORY;
    start(false);
  }
  desktop_invalidate();
}

static void draw_swap_detail(int right,int h,struct ListView list) {
  const struct { unsigned caption; const char *value; bool bytes; } fields[] = {
    {T_monitor_swap_type,swap_type(&detail),false},
    {T_monitor_swap_used,detail.value,true}, {T_monitor_swap_total,detail.unit,true},
    {T_monitor_swap_priority,detail.limits[0],false},
    {T_monitor_swap_algorithm,detail.limits[1],false},
    {T_monitor_swap_original,detail.limits[2],true}, {T_monitor_swap_compressed,detail.limits[3],true},
    {T_monitor_swap_ram,detail.limits[4],true}, {T_monitor_swap_ratio,detail.limits[5],false},
  };
  unsigned length = swap_detail_rows();
  io_top = (int)scroll_step((size_t)io_top,scroll_last(length,(size_t)list.rows),0);
  label(CONTENT_X,56,detail.label,INK,1,right-12);
  for (unsigned i = (unsigned)io_top; i < length && i < (unsigned)(io_top+list.rows); ++i) {
    struct ControlRect row = list_view_row(list,(int)i-io_top);
    list_view_row_draw(row,false,i%2 != 0);
    char amount[32];
    const char *value = *fields[i].value ? fields[i].value : "—";
    if (fields[i].bytes) { swap_amount(amount,value,false); value = amount; }
    int split = row.x+row.w*3/5;
    row_label(row.x+6,row.y,split-row.x-12,row.h,tr(fields[i].caption),DIM,1,false);
    row_label(split,row.y,row.x+row.w-split-6,row.h,value,INK,1,false);
  }
  updated_at(CONTENT_X,h-28,right,detail_time);
}

static void draw_swap(int right,int h) {
  int x = CONTENT_X;
  control_icon_action(control_detail_back(x),IC_BACK,T_back,false);
  label(x+46,14,tr(showing_detail ? T_card_details : T_monitor_swap),INK,2,right-45);
  struct ListView list = swap_list(right,h);
  if (showing_detail) draw_swap_detail(right,h,list);
  else {
    if (querying) linux_activity(right-26,17,ACCENT);
    else control_icon_action(monitor_refresh_button(right),IC_RELOAD,T_hardware_refresh,false);
    if (count < 2) {
      label(x,66,tr(*error ? T_monitor_unavailable : T_monitor_loading),DIM,1,right);
      return;
    }
    const struct Row *capacity = &rows[0], *paging = &rows[1];
    static const unsigned captions[] = {T_monitor_swap_used,T_monitor_swap_in,T_monitor_swap_out};
    const char *values[] = {capacity->value,paging->value,paging->unit};
    int cell = (right-x-16)/3;
    for (int i = 0; i < 3; ++i) {
      int left = x+i*(cell+8), end = left+cell-8;
      char amount[32], sub[84];
      swap_amount(amount,values[i],i != 0);
      if (!i) {
        char size[32];
        swap_amount(size,capacity->unit,false);
        snprintf(sub,sizeof sub,"%s · %s",tr(T_monitor_swap_total),size);
      } else {
        const char *pages = paging->limits[i-1];
        snprintf(sub,sizeof sub,"%s · %s",tr(T_monitor_swap_pages),*pages ? pages : "—");
      }
      control_card(left,53,cell,88);
      label(left+9,62,tr(captions[i]),DIM,1,end);
      label(left+9,84,amount,INK,2,end);
      label(left+9,117,sub,DIM,1,end);
    }
    label(x,150,tr(T_monitor_swap_devices),DIM,1,right);
    unsigned devices = swap_devices();
    offset = (int)scroll_step((size_t)offset,scroll_last(devices,(size_t)list.rows),0);
    for (unsigned i = (unsigned)offset; i < devices && i < (unsigned)(offset+list.rows); ++i) {
      const struct Row *dev = &rows[i+2];
      struct ControlRect row = list_view_row(list,(int)i-offset);
      char used[32], size[32], summary[112];
      swap_amount(used,dev->value,false);
      swap_amount(size,dev->unit,false);
      snprintf(summary,sizeof summary,"%s · %s / %s",swap_type(dev),used,size);
      control_card(row.x,row.y,row.w,row.h-4);
      struct ControlRect action = control_quick_button(row.x+row.w-48,row.y+9);
      label(row.x+10,row.y+6,dev->label,INK,1,action.x-6);
      label(row.x+10,row.y+29,summary,DIM,1,action.x-6);
      control_icon_action(action,IC_FORWARD,T_card_details,false);
    }
    if (!devices) label(x,177,tr(T_monitor_swap_empty),DIM,1,right);
    if (*error) label(x,h-28,tr(T_monitor_stale),DIM,1,right);
    else {
      updated_at(x,h-28,right-100,last_sample);
      uint64_t all;
      if (row_u64(capacity->label,&all) && all > devices) {
        char summary[48];
        snprintf(summary,sizeof summary,"%u / %llu",devices,(unsigned long long)all);
        label(right-text_width(summary)-5,h-28,summary,DIM,1,right);
      }
    }
  }
  scroll_bar_draw(swap_bar(right,h),&monitor_scroll_input[MONITOR_DATA_PANE]);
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
    {"job_kind", T_scheduled_kind}, {"job_source", T_scheduled_source}, {"job_schedule", T_scheduled_expression},
    {"job_estimate", T_scheduled_estimate},
    {"job_account", T_account}, {"job_target", T_scheduled_target}, {"job_state", T_proc_state},
    {"job_startup", T_services_activation}, {"job_next", T_scheduled_next}, {"job_last", T_scheduled_last},
    {"job_monotonic", T_scheduled_monotonic},
    {"size", T_io_size}, {"used", T_io_used}, {"avail", T_io_avail}, {"read", T_io_read},
    {"write", T_io_write}, {"link", T_io_link}, {"rxrate", T_io_rxrate}, {"txrate", T_io_txrate},
    {"rx", T_io_rx}, {"tx", T_io_tx}, {"rxerr", T_io_rxerr}, {"txerr", T_io_txerr},
    {"wear", T_storage_wear}, {"wear_a", T_storage_wear_a}, {"wear_b", T_storage_wear_b},
    {"spare", T_storage_spare}, {"spare_limit", T_storage_spare_threshold},
    {"temperature", T_storage_temperature}, {"smart_warning", T_storage_warning_bits},
    {"media_errors", T_storage_media_errors}, {"power_hours", T_storage_power_hours},
    {"power_cycles", T_storage_power_cycles}, {"unsafe_shutdowns", T_storage_unsafe_shutdowns},
    {"reallocated_sectors",T_storage_reallocated_sectors}, {"pending_sectors",T_storage_pending_sectors},
    {"uncorrectable_sectors",T_storage_uncorrectable_sectors}, {"grown_defects",T_storage_grown_defects},
    {"reserve_state", T_storage_reserve}, {"health_query", T_storage_read},
    {"block_kind",T_block_kind}, {"block_number",T_block_number}, {"block_parent",T_block_parent},
    {"block_model",T_block_model}, {"block_partition_number",T_block_partition_number},
    {"block_start",T_block_start}, {"block_backing",T_block_backing},
    {"block_removable",T_block_removable}, {"block_logical",T_block_logical},
    {"block_physical",T_block_physical}, {"block_mount_count",T_block_mount_count},
    {"block_mount",T_io_mount},
    {"battery_model", T_battery_model}, {"battery_level", T_power_level}, {"battery_status", T_power_state},
    {"battery_time_to_empty", T_battery_time_to_empty}, {"battery_time_to_full", T_battery_time_to_full},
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
    {"gpu_vram",T_gpu_vram}, {"gpu_vram_free",T_gpu_vram_free}, {"gpu_gtt",T_gpu_gtt},
    {"gpu_clock",T_gpu_clock}, {"gpu_requested_clock",T_gpu_requested_clock},
    {"gpu_temperature_source",T_gpu_temperature_source},
    {"irq_driver",T_irq_driver}, {"irq_events",T_irq_events}, {"irq_delta",T_irq_delta},
    {"irq_rate",T_irq_rate}, {"irq_scope",T_irq_scope},
    {"irq_configured",T_irq_configured}, {"irq_effective",T_irq_effective}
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
  if (!strcmp(state,"partial")) return T_storage_partial;
  if (!strcmp(state,"standby")) return T_storage_standby;
  if (!strcmp(state,"power_unknown")) return T_storage_power_unknown;
  if (!strcmp(state,"smartctl_missing")) return T_storage_smartctl_missing;
  if (!strcmp(state,"smart_unsupported")) return T_storage_smart_unsupported;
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
static const char *disk_access_mode(const char *mode) {
  return tr(!strcmp(mode,"ro") ? T_io_ro : !strcmp(mode,"rw") ? T_io_rw : T_unknown);
}
static unsigned block_kind_label(const char *kind) {
  if (!strcmp(kind,"partition")) return T_block_partition;
  if (!strcmp(kind,"mapped")) return T_block_mapped;
  if (!strcmp(kind,"virtual")) return T_block_virtual;
  if (!strcmp(kind,"disk")) return T_block_disk;
  return T_unknown;
}
static const char *disk_mount_propagation(const char *mode) {
  if (!strcmp(mode,"private")) return tr(T_io_mount_private);
  if (!strcmp(mode,"shared")) return tr(T_io_mount_shared);
  if (!strcmp(mode,"slave")) return tr(T_io_mount_slave);
  if (!strcmp(mode,"shared+slave")) return tr(T_io_mount_shared_slave);
  if (!strcmp(mode,"unbindable")) return tr(T_io_mount_unbindable);
  return tr(T_unknown);
}
static const char *io_value(const struct Row *r) {
  if (page == BLOCK_DEVICES) {
    if (!*r->value) return tr(T_unknown);
    if (!strcmp(r->key,"block_kind")) return tr(block_kind_label(r->value));
    if (!strcmp(r->key,"block_removable"))
      return tr(!strcmp(r->value,"1") ? T_block_yes : T_block_no);
  }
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
  if (page == INTERRUPTS) {
    if (!strcmp(r->key,"irq_scope") && !strcmp(r->value,"global")) return tr(T_irq_global);
    if (!*r->value) return tr(T_unknown);
  }
  if (!strcmp(r->key, "access")) return disk_access_mode(r->value);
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
static const unsigned disk_activity_labels[] = {
  T_io_disk_busy, T_io_read_latency, T_io_write_latency, T_io_queue_depth, T_io_in_flight, T_io_operations
};
static const unsigned disk_capacity_labels[] = {
  T_io_bytes_free, T_io_bytes_restricted, T_io_inode_total, T_io_inode_used, T_io_inode_available,
};
static const unsigned disk_mount_labels[] = {
  T_io_mount_access, T_io_filesystem_access, T_io_mount_propagation,
};
enum { DISK_MOUNT_FIELDS = sizeof disk_mount_labels/sizeof *disk_mount_labels };

struct IoPageLayout {
  const struct Row *records, *group, *policy, *capacity, *mount_mode, *irq_summary;
  int begin, end, count, height, visible, disk_fields, address_rows;
  const char *read_request, *write_request;
  bool actions,stacked;
};
enum { DISK_PROPERTIES=6, NET_STATISTICS=13 };
static struct IoPageLayout io_layout_for(int right,int h) {
  struct IoPageLayout v = {0};
  int length = io_records(&v.records);
  v.height = *io_detail ? 33 : 66;
  v.end = length;
  for (int i = 0; i < length; i++) {
    const struct Row *r = &v.records[i];
    if (page == INTERRUPTS && !strcmp(r->key,"irq_summary")) v.irq_summary = r;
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
    } else {
      v.count = v.end-v.begin;
      if (page == DISKS) {
        if (*v.group->limits[0]) {
          v.disk_fields = sizeof disk_activity_labels/sizeof *disk_activity_labels;
          v.count += v.disk_fields;
        }
        for (int i = v.begin; i < v.end; ++i) {
          const struct Row *r = &v.records[i];
          if (!strcmp(r->state,"request_size")) {
            if (!strcmp(r->key,"read")) v.read_request=r->limits[0];
            if (!strcmp(r->key,"write")) v.write_request=r->limits[0];
          }
          if (!v.capacity && !strcmp(r->key,"size") && !strcmp(r->state,"capacity")) {
            v.capacity = r;
            v.count += sizeof disk_capacity_labels/sizeof *disk_capacity_labels;
          } else if (!v.mount_mode && !strcmp(r->key,"access") && !strcmp(r->state,"mount_policy")) {
            v.mount_mode = r;
            v.count += DISK_MOUNT_FIELDS;
          }
        }
      }
    }
  }
  v.stacked=v.group && right-CONTENT_X-SCROLL_ZONE<536;
  v.actions = page == DISKS && v.group && !strcmp(v.group->state,"mount_path");
  if (page==DISKS) {
    v.height=*io_detail ? 25 : 114;
    if (v.group) {
      v.count=11+v.disk_fields+(v.stacked ? DISK_PROPERTIES : 0);
      if (v.disk_fields && v.read_request && v.write_request) v.count+=2;
    }
  }
  if (page==NETWORK) {
    v.height=*io_detail ? 26 : 116;
    if (v.group) {
      int ipv4=0,ipv6=0,radio=0;
      for (int i=v.begin;i<v.end;++i) {
        const struct Row *r=&v.records[i];
        ipv4+=!strcmp(r->key,"ipv4");
        ipv6+=!strcmp(r->key,"ipv6");
        if (!strcmp(r->key,"link_info") && !strcmp(r->value,"wireless")) radio=2;
      }
      v.address_rows=(ipv4 ? ipv4 : 1)+(ipv6 ? ipv6 : 1)+4+radio;
      v.count=v.address_rows;
      if (v.stacked) v.count+=NET_STATISTICS;
      else if (v.count<NET_STATISTICS) v.count=NET_STATISTICS;
    }
  }
  v.visible = io_list(0,h,v.height,v.actions).rows;
  io_top = (int)scroll_step((size_t)io_top,scroll_last((size_t)v.count,(size_t)v.visible),0);
  if (io_page() && !*io_detail && health_query.cursor >= v.count)
    health_query.cursor = v.count > 0 ? v.count-1 : 0;
  if ((page==DISKS || page==NETWORK) && !*io_detail && v.count && v.visible>0) {
    if (health_query.cursor<io_top) health_query.cursor=io_top;
    if (health_query.cursor>=io_top+v.visible) health_query.cursor=io_top+v.visible-1;
  }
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
static struct ScrollBar monitor_bar(enum MonitorPane pane,int w,int h);
struct DiskReading {
  const char *device,*kind,*mode,*options,*read,*write;
  const char *size,*used,*available;
  uint64_t total,occupied,free;
  bool measured;
};
static struct DiskReading disk_reading(const struct Row *data,int begin,int end) {
  struct DiskReading disk={0};
  for (int i=begin;i<end && strcmp(data[i].key,"item");++i) {
    const struct Row *r=&data[i];
    if (!strcmp(r->key,"device")) disk.device=r->value;
    else if (!strcmp(r->key,"fs")) disk.kind=r->value;
    else if (!strcmp(r->key,"access")) disk.mode=io_value(r);
    else if (!strcmp(r->key,"mount_options")) disk.options=r->value;
    else if (!strcmp(r->key,"read")) disk.read=r->value;
    else if (!strcmp(r->key,"write")) disk.write=r->value;
    else if (!strcmp(r->key,"size")) disk.size=r->value;
    else if (!strcmp(r->key,"used")) disk.used=r->value;
    else if (!strcmp(r->key,"avail")) disk.available=r->value;
    else if (!strcmp(r->key,"space_bytes")) {
      disk.measured=row_u64(r->value,&disk.total) && row_u64(r->limits[0],&disk.occupied) &&
                    row_u64(r->limits[1],&disk.free) && disk.total &&
                    disk.occupied<=disk.total && disk.free<=disk.total-disk.occupied;
    }
  }
  return disk;
}
static const char *disk_value(const char *value) { return value && *value ? value : "—"; }
static struct ControlRect disk_toolbar(int right,int slot) {
  int width=*io_detail && right-CONTENT_X<540 ? 36 : 92;
  return (struct ControlRect){right-width-(2-slot)*(width+6),6,width,32};
}
static struct ControlRect disk_files_action(int right,bool analyze) {
  return (struct ControlRect){right-(analyze ? 44 : 94),51,42,28};
}
static void disk_button(struct ControlRect r,enum Icon icon,unsigned caption,bool enabled) {
  control_face(r.x,r.y,r.w,r.h,false);
  unsigned ink=enabled ? INK : DIM;
  if (r.w<50 || text_width_pixels(tr(caption),12)>r.w-6) linux_icon(icon,r.x+(r.w-18)/2,r.y+(r.h-18)/2,18,ink,0);
  else if (text_width_pixels(tr(caption),12)>r.w-32) {
    control_fit_caption((struct ControlRect){r.x+3,r.y,r.w-6,r.h},tr(caption),ink,13,true);
  } else {
    linux_icon(icon,r.x+8,r.y+(r.h-17)/2,17,ink,0);
    control_fit_caption((struct ControlRect){r.x+28,r.y,r.w-31,r.h},tr(caption),ink,13,false);
  }
  control_hint(r,caption);
}
// 雙欄共用捲軸，短欄抵達最後一列後保持可見。單欄仍依整份清單捲動。
static int io_table_first(bool stacked,int top,int rows,int visible) {
  int last=(int)scroll_last((size_t)rows,(size_t)visible);
  return stacked || top<last ? top : last;
}
static uint64_t disk_restricted(struct DiskReading disk) {
  return disk.measured ? disk.total-disk.occupied-disk.free : 0;
}
static void disk_progress(int x,int y,int w,struct DiskReading disk) {
  rounded(x,y,w,7,3,LINE);
  if (!disk.measured || w<=0) return;
  int used=(int)(w*(double)disk.occupied/disk.total+0.5);
  int unavailable=(int)(w*(double)(disk.total-disk.free)/disk.total+0.5);
  if (unavailable>used)
    rounded(x,y,unavailable,7,unavailable<6 ? unavailable/2 : 3,WARNING_INK);
  if (used>0) {
    rounded(x,y,used,7,used<6 ? used/2 : 3,ACCENT);
    if (unavailable>used && used>=6) rect(x+used-3,y,3,7,ACCENT);
  }
}
static void io_caption(int x,int y,int w,int h,const char *text,unsigned ink,int pixels) {
  while (pixels>12 && text_width_pixels(text,pixels)>w) --pixels;
  control_ellipsis((struct ControlRect){x,y,w,h},text,ink,pixels);
}
static void io_footer(int x,int right,int h,const char *summary) {
  rect(x,h-38,right-x,1,LINE);
  char stamp[96];
  snprintf(stamp,sizeof stamp,"%s  %s",tr(T_monitor_updated),last_sample);
  int width=right-x, used=text_width_pixels(summary,12);
  if (*last_sample) {
    const char *time=used+text_width_pixels(stamp,12)+12<=width ? stamp : last_sample;
    int size=text_width_pixels(time,12);
    if (used+size+12<=width) {
      row_label_pixels(right-size,h-36,size,29,time,DIM,12,false);
      width-=size+12;
    }
  }
  io_caption(x,h-36,width,29,summary,DIM,12);
}
static void io_rate_pair(int x,int y,int width,const char *first,const char *second,bool network) {
  const char *values[]={first,second};
  const char *arrows[]={"↓","↑"};
  const unsigned labels[]={network ? T_io_rxrate : T_io_read,network ? T_io_txrate : T_io_write};
  int half=width/2;
  char text[2][180];
  bool compact=false;
  for (int i=0;i<2;++i) {
    snprintf(text[i],sizeof text[i],"%s %s%s%s",tr(labels[i]),network ? arrows[i] : "",network ? " " : "",values[i]);
    if (text_width_pixels(text[i],12)>half-4) compact=true;
  }
  for (int i=0;i<2;++i) {
    if (compact) snprintf(text[i],sizeof text[i],"%s %s",
                          network ? arrows[i] : tr(i ? T_top_io_write : T_top_io_read),values[i]);
    int pixels=12;
    while (pixels>10 && text_width_pixels(text[i],pixels)>half-4) --pixels;
    control_ellipsis((struct ControlRect){x+i*half,y,half-4,20},text[i],i ? SUCCESS_INK : ACCENT,pixels);
  }
}
static void io_details_action(struct ControlRect r,bool selected) {
  control_face(r.x,r.y,r.w,r.h,selected);
  row_label_pixels(r.x+4,r.y,r.w-22,r.h,tr(T_card_details),selected ? ON_ACCENT : INK,12,true);
  linux_icon(IC_FORWARD,r.x+r.w-19,r.y+(r.h-14)/2,14,selected ? ON_ACCENT : DIM,0);
  control_hint(r,T_card_details);
}
static void disk_card(struct ControlRect r,const struct Row *mount,struct DiskReading disk,bool selected) {
  control_card(r.x,r.y,r.w,r.h);
  linux_icon(IC_DISK,r.x+13,r.y+12,24,ACCENT,0);
  char title[255],usage[460],percent[24];
  if (!strcmp(mount->label,"/"))
    snprintf(title,sizeof title,"/ (%s · %s)",tr(T_io_disk_root),disk_value(disk.kind));
  else snprintf(title,sizeof title,"%s · %s",mount->label,disk_value(disk.kind));
  io_caption(r.x+47,r.y+8,r.w-162,25,title,INK,17);
  const char *description=disk.device && disk.kind && !strcmp(disk.device,disk.kind) ? disk.mode : disk.device;
  io_caption(r.x+47,r.y+31,r.w-162,20,disk_value(description),DIM,12);
  struct ControlRect action={r.x+r.w-103,r.y+12,92,28};
  io_details_action(action,selected);
  double ratio=disk.measured ? (double)disk.occupied/disk.total : 0;
  disk_progress(r.x+13,r.y+54,r.w-26,disk);
  snprintf(percent,sizeof percent,disk.measured ? "%.1f%%" : "—",ratio*100);
  snprintf(usage,sizeof usage,tr(T_io_disk_used_available),disk_value(disk.used),disk_value(disk.size),percent,disk_value(disk.available));
  if (text_width_pixels(usage,12)>r.w-26)
    snprintf(usage,sizeof usage,"%s / %s  ·  %s",disk_value(disk.used),disk_value(disk.size),percent);
  if (!disk.measured && !disk.used && !disk.size) snprintf(usage,sizeof usage,"%s",disk_value(mount->value));
  io_caption(r.x+13,r.y+64,r.w-26,21,usage,INK,13);
  io_rate_pair(r.x+13,r.y+84,r.w-26,disk_value(disk.read),disk_value(disk.write),false);
}
static void disk_ring(int cx,int cy,int radius,struct DiskReading disk) {
  double used=disk.measured ? (double)disk.occupied/disk.total : 0;
  double spare=disk.measured ? (double)(disk.total-disk.free)/disk.total : 0;
  int hole=radius-9;
  for (int y=-radius;y<=radius;++y) for (int x=-radius;x<=radius;++x) {
    int distance=x*x+y*y;
    if (distance>radius*radius || distance<hole*hole) continue;
    double position=(atan2((double)x,(double)-y)+6.283185307179586)/6.283185307179586;
    if (position>=1) position-=1;
    rect(cx+x,cy+y,1,1,position<used ? ACCENT : position<spare ? WARNING_INK : LINE);
  }
}
static unsigned io_metric_ink(unsigned title,const char *value) {
  if (title==T_io_inode_available && !strcmp(value,"0")) return DANGER_INK;
  if (title==T_io_avail && !strcmp(value,"0 B")) return DANGER_INK;
  return INK;
}
static void disk_metric(int x,int y,int width,int h,unsigned label,const char *value) {
  rect(x,y+h-1,width,1,LINE);
  value=disk_value(value);
  int left=width*43/100, needed=text_width_pixels(value,12)+6;
  int label_width=text_width_pixels(tr(label),12)+8;
  if (left<label_width) left=label_width;
  if (left>width-needed) left=width-needed;
  if (left<width/4) left=width/4;
  io_caption(x,y,left-5,h,tr(label),DIM,12);
  io_caption(x+left,y,width-left,h,value,io_metric_ink(label,value),13);
}
#include "monitor-network.inc"
#include "monitor-memory.inc"
static void draw_disks(int x,int right,int h,struct IoPageLayout v,struct ListView list) {
  bool detail=*io_detail;
  int title_x=x+(detail ? 46 : 0);
  int body_right=x+list.area.w;
  char title[230], summary[255];
  if (detail && v.group && !strcmp(v.group->label,"/"))
    snprintf(title,sizeof title,"%s — / (%s)",tr(T_io_disk_details),tr(T_io_disk_root));
  else if (detail && v.group) snprintf(title,sizeof title,"%s — %s",tr(T_io_disk_details),v.group->label);
  else snprintf(title,sizeof title,"%s",tr(detail ? T_io_disk_details : T_monitor_disks));
  if (detail) control_icon_action(control_detail_back(x),IC_BACK,T_back,false);
  int title_width=disk_toolbar(right,detail ? 0 : 2).x-title_x-8;
  if (detail && v.group && text_width_pixels(title,14)>title_width)
    snprintf(title,sizeof title,"%s",!strcmp(v.group->label,"/") ? tr(T_io_disk_root) : v.group->label);
  io_caption(title_x,5,title_width,34,title,INK,23);
  disk_button(disk_toolbar(right,2),IC_RELOAD,T_monitor_refresh,true);
  if (!detail || !v.group) {
    io_caption(title_x,43,right-title_x-(!limited_local_sources && !detail ? 146 : 0),22,tr(T_io_disks_subtitle),DIM,13);
    if (!limited_local_sources && !detail) {
      control_icon_action(block_devices_button(right),IC_TREE,T_block_devices,false);
      control_icon_action(top_io_button(right),IC_USAGE,T_top_io_title,false);
      control_icon_action(storage_button(right),IC_MONITOR,T_storage_health,false);
    }
    if (!v.count || detail) {
      label(x,91,tr(*error ? T_monitor_unavailable : querying ? T_monitor_loading : detail ? T_io_gone : T_monitor_no_reading),DIM,1,right);
      return;
    }
    int item=0,displayed=0;
    uint64_t total=0;
    bool measured=true;
    for (int i=0;i<v.end;++i) if (!strcmp(v.records[i].key,"item")) {
      struct DiskReading disk=disk_reading(v.records,i+1,v.end);
      if (disk.measured && UINT64_MAX-total>=disk.total) total+=disk.total;
      else measured=false;
      if (item++<io_top || displayed>=v.visible) continue;
      struct ControlRect r=list_view_row(list,displayed++);
      r.h-=8;
      disk_card(r,&v.records[i],disk,item-1==health_query.cursor);
    }
    char capacity[38]="—";
    if (measured) monitor_format_bytes(capacity,sizeof capacity,total);
    snprintf(summary,sizeof summary,tr(T_io_disk_footer),v.count,capacity);
    io_footer(x,right,h,*error ? tr(T_monitor_stale) : summary);
  } else {
    struct DiskReading disk=disk_reading(v.records,v.begin,v.end);
    snprintf(summary,sizeof summary,"%s · %s",disk_value(disk.kind),
             disk_value(disk.device && disk.kind && !strcmp(disk.device,disk.kind) ? disk.mode : disk.device));
    io_caption(x,49,right-x-(v.actions ? 102 : 0),25,*error ? tr(T_monitor_stale) : summary,*error ? DANGER_INK : DIM,13);
    bool unmount=v.actions && files_can_unmount(v.group->label);
    disk_button(disk_toolbar(right,0),IC_UP,T_files_unmount,unmount);
    disk_button(disk_toolbar(right,1),IC_MONITOR,T_io_disk_check,!limited_local_sources);
    if (v.actions) {
      control_icon_action(disk_files_action(right,false),IC_FOLDER,T_io_open_mount,!io_analyze_selected);
      control_icon_action(disk_files_action(right,true),IC_USAGE,T_files_info_largest,io_analyze_selected);
    }
    int span=body_right-x;
    bool compact=span<565;
    int radius=span<350 ? 26 : 36;
    int label_x=x+2*radius+23;
    int split=compact ? body_right : x+span*3/5;
    control_card(x,87,span,99);
    if (disk.measured) disk_ring(x+radius+12,136,radius,disk);
    else linux_icon(IC_DISK,x+radius-3,121,30,DIM,0);
    uint64_t restricted=disk_restricted(disk);
    char reserved[48]="—";
    if (restricted) {
      if (v.capacity && *v.capacity->limits[1]) snprintf(reserved,sizeof reserved,"%s",v.capacity->limits[1]);
      else monitor_format_bytes(reserved,sizeof reserved,restricted);
    }
    const unsigned fields[]={T_io_used,T_io_avail,T_io_restricted_short,T_io_size};
    const char *values[]={disk.used,disk.available,reserved,disk.size};
    const uint64_t amounts[]={disk.occupied,disk.free,restricted};
    const unsigned colors[]={ACCENT,LINE,WARNING_INK};
    int row=restricted ? 22 : 28;
    int y=restricted ? 92 : 94;
    for (int i=0;i<4;++i) {
      if (i==2 && !restricted) continue;
      const char *value=disk_value(values[i]);
      if (disk.measured && i<3) {
        rounded(label_x,y+row/2-4,8,8,4,colors[i]);
        snprintf(summary,sizeof summary,"%s  ·  %.1f%%",value,100.0*amounts[i]/disk.total);
        if (text_width_pixels(summary,12)+text_width_pixels(tr(fields[i]),12)+36<=split-label_x) value=summary;
      }
      disk_metric(label_x+13,y,split-label_x-25,row,fields[i],value);
      y+=row;
    }
    if (!compact) {
      rect(split,102,1,69,LINE);
      io_caption(split+15,94,body_right-split-28,22,tr(T_io_fs),INK,14);
      snprintf(summary,sizeof summary,"%s · %s",disk_value(disk.kind),disk_value(disk.mode));
      io_caption(split+15,116,body_right-split-28,20,summary,DIM,13);
      const char *available=v.capacity ? disk_value(v.capacity->limits[4]) : "—";
      io_caption(split+15,138,body_right-split-28,20,tr(T_io_inode_available),INK,13);
      io_caption(split+15,158,body_right-split-28,20,available,
                 !strcmp(available,"0") ? DANGER_INK : DIM,13);
    }
    int width=v.stacked ? span : (span-12)/2, right_card=v.stacked ? x : x+width+12;
    const char *propagation=v.mount_mode ? disk_mount_propagation(v.mount_mode->limits[2]) : NULL;
    const char *filesystem=v.mount_mode ? disk_access_mode(v.mount_mode->limits[1]) : NULL;
    struct DiskField { unsigned title; const char *value; };
    const struct DiskField properties[]={
      {T_io_mount,v.group->label},{T_io_device,disk.device},{T_io_fs,disk.kind},
      {T_io_access,disk.mode},{T_io_disk_mount_options,disk.options},{T_io_mount_propagation,propagation},
    };
    struct DiskField performance[]={
      {T_io_size,disk.size},{T_io_used,disk.used},{T_io_avail,disk.available},
      {T_io_read,disk.read},{T_io_write,disk.write},{T_io_filesystem_access,filesystem},
      {T_io_bytes_free,NULL},{T_io_bytes_restricted,NULL},{T_io_inode_total,NULL},{T_io_inode_used,NULL},{T_io_inode_available,NULL},
      {T_io_disk_busy,NULL},{T_io_read_latency,NULL},{T_io_write_latency,NULL},{T_io_queue_depth,NULL},{T_io_in_flight,NULL},{T_io_operations,NULL},
      {T_io_read_request,v.read_request},{T_io_write_request,v.write_request},
    };
    for (int i=0;i<5;++i) if (v.capacity) performance[6+i].value=v.capacity->limits[i];
    for (int i=0;i<6;++i) if (v.disk_fields) performance[11+i].value=v.group->limits[i];
    _Static_assert(sizeof properties/sizeof *properties==DISK_PROPERTIES,"掛載欄位數");
    control_card(x,197,width,h-211);
    if (!v.stacked) control_card(right_card,197,width,h-211);
    if (!v.stacked || io_top<DISK_PROPERTIES) {
      bool mixed=v.stacked && io_top+v.visible>DISK_PROPERTIES;
      io_caption(x+12,200,width-24,27,tr(mixed ? T_io_disk_details : T_io_disk_mount_properties),INK,15);
    }
    if (!v.stacked || io_top>=DISK_PROPERTIES)
      io_caption(right_card+12,200,width-24,27,tr(T_io_disk_capacity_performance),INK,15);
    int first=io_table_first(v.stacked,io_top,DISK_PROPERTIES,v.visible);
    for (int i=0;i<v.visible && i+io_top<v.count;++i) {
      int index=i+io_top, y=list_view_row(list,i).y;
      if (i+first<DISK_PROPERTIES)
        disk_metric(x+12,y,width-24,list.row_height,properties[i+first].title,properties[i+first].value);
      if (v.stacked) index-=DISK_PROPERTIES;
      if (index>=0)
        disk_metric(right_card+12,y,width-24,list.row_height,performance[index].title,performance[index].value);
    }
  }
  scroll_bar_draw(monitor_bar(MONITOR_DATA_PANE,right+15,h),&monitor_scroll_input[MONITOR_DATA_PANE]);
}
static void draw_io(int x, int right, int h) {
  struct IoPageLayout v = io_layout_for(right,h);
  struct ListView list = io_list(right,h,v.height,v.actions);
  if (page==DISKS) { draw_disks(x,right,h,v,list); return; }
  if (page==NETWORK) { draw_network_monitor(x,right,h,v,list); return; }
  int row_right = x+list.area.w;
  const bool health = health_page(), health_button = !limited_local_sources && page == DISKS && !*io_detail;
  const bool network_button = !limited_local_sources && page == NETWORK && !*io_detail;
  unsigned title = page == STORAGE ? T_storage_health :
                   page == BLOCK_DEVICES ? T_block_devices : page_labels[page];
  unsigned subtitle = *io_detail ? T_card_details : page == STORAGE || page == BLOCK_DEVICES ? T_storage_devices :
                      page == BATTERY ? T_battery_sources :
                      page == THERMALS ? T_thermal_sources :
                      page == GPU_DEVICES ? T_gpu_utilization :
                      page == CPU_CORES ? T_cpu_busy :
                      page == SCHEDULED_TASKS ? T_scheduled_sources :
                      page == DISKS ? T_io_mounts : T_io_interfaces;
  bool layout_action = page == BLOCK_DEVICES && v.group && !limited_local_sources;
  int title_right = layout_action ? block_layout_button(right).x-6 : right-38;
  control_detail_title(x,network_button ? neighbors_button(right).x-8 : title_right,v.group ? v.group->label : tr(title),
                       *io_detail || disk_subpage() ? T_back : 0);
  if (layout_action) control_icon_action(block_layout_button(right),IC_USAGE,T_block_layout,false);
  struct ControlRect health_action = storage_button(right);
  struct ControlRect ranking = top_io_button(right);
  if (page == INTERRUPTS && !*io_detail) {
    static const unsigned titles[] = {T_irq_hard,T_irq_soft,T_irq_total_mode,T_irq_rate_mode};
    for (unsigned i=0; i<IRQ_CONTROLS; ++i) {
      struct ControlRect option = irq_button(right,i);
      bool active = i == (irq_soft ? IRQ_SOFT : IRQ_HARD) || i == (irq_sample ? IRQ_RATE : IRQ_TOTAL);
      control_row(option.x,option.y,option.w,option.h,active);
      row_label(option.x+2,option.y,option.w-4,option.h,tr(titles[i]),INK,1,true);
    }
  } else if (page == CPU_CORES && !*io_detail && health_query.done && health_query.cpu_busy >= 0) {
    char overall[96];
    snprintf(overall,sizeof overall,"%s  %.1f%%",tr(subtitle),health_query.cpu_busy);
    label(x,54,overall,DIM,1,right);
  } else label(x,54,tr(subtitle),DIM,1,health_button ? block_devices_button(right).x-8 : right);
  if (health_button) {
    control_icon_action(block_devices_button(right),IC_TREE,T_block_devices,false);
    control_icon_action(ranking,IC_USAGE,T_top_io_title,false);
    control_icon_action(health_action,IC_MONITOR,T_storage_health,false);
  }
  if (network_button) {
    control_icon_action(neighbors_button(right),IC_CABLE,T_neighbors_title,false);
    control_icon_action(connections_button(right),IC_LINK,T_connections_title,false);
  }
  if (querying) linux_activity(right - 26, 17, ACCENT);
  else control_icon_action(monitor_refresh_button(right),IC_RELOAD,T_hardware_refresh,false);
  if (v.actions) {
    control_icon_action(io_mount_button(false),IC_FOLDER,T_io_open_mount,!io_analyze_selected);
    control_icon_action(io_mount_button(true),IC_USAGE,T_files_info_largest,io_analyze_selected);
  }
  if (scheduled_list()) {
    struct ControlRect box = schedule_search_box(right);
    bool focused = schedule_search.focused && window_focus() == WIN_MONITOR;
    control_field(box.x,box.y,box.w,box.h,focused);
    int end = box.x+box.w-9;
    if (*schedule_search.draft) {
      struct ControlRect clear = schedule_search_clear(box);
      linux_icon(IC_CLOSE,clear.x+8,clear.y+9,16,DIM,0);
      control_hint(clear,T_hint_clear_search);
      end = clear.x;
    }
    input_draw_line(box.x+10,box.y+9,end,schedule_search.draft,tr(T_scheduled_search),focused);
    control_icon_action(schedule_search_submit(right),IC_SEARCH,T_files_search,false);
  }
  if (!v.count) {
    unsigned msg = *error ? (scheduled_list() && !strcmp(error,"invalid_filter") ?
                             T_scheduled_search_invalid : T_monitor_unavailable) : querying ? T_monitor_loading :
                   *io_detail && !v.group ? T_io_gone :
                   page == SCHEDULED_TASKS ? (*schedule_search.applied ? T_scheduled_no_matches : T_scheduled_empty) :
                   page == STORAGE || page == BLOCK_DEVICES ? T_storage_empty :
                   page == BATTERY ? T_battery_empty : page == THERMALS ? T_thermal_empty :
                   page == GPU_DEVICES ? T_gpu_empty : page == INTERRUPTS ? T_irq_empty : T_monitor_no_reading;
    label(x,list.area.y+8,tr(msg),DIM,1,right);
    if (scheduled_list() && !querying && !*error && health_query.limited)
      label(x,list.area.y+34,tr(T_scheduled_partial),DIM,1,right);
    return;
  }
  int displayed = 0, index = 0;
  bool cpu_detail = page == CPU_CORES && v.group;
  struct CpuField fields[CPU_DETAIL_FIELDS];
  if (cpu_detail) cpu_fields(v.group,v.policy,fields);
  int end = *io_detail ? v.begin+v.count : v.end;
  for (int i = v.begin; i < end && displayed < v.visible; i++) {
    const struct Row *r = cpu_detail || i >= v.end ? NULL : &v.records[i];
    if (!*io_detail && strcmp(r->key, "item")) continue;
    if (index++ < io_top) continue;
    struct ControlRect row = list_view_row(list,displayed++);
    int y = row.y;
    if (*io_detail) {
      int middle = x+(row_right-x)/(health || page == DISKS ? 2 : 3);
      list_view_row_draw(row,false,(io_top+displayed-1)%2!=0);
      if (cpu_detail) {
        label(x,y+6,tr(fields[i].title),DIM,1,middle-4);
        label(middle,y+6,*fields[i].value ? fields[i].value : tr(T_unknown),INK,1,row_right);
        continue;
      }
      if (i >= v.end) {
        int metric = i-v.end;
        if (v.mount_mode) {
          if (metric < DISK_MOUNT_FIELDS) {
            const char *mode = v.mount_mode->limits[metric];
            const char *value = metric == 2 ? disk_mount_propagation(mode) : disk_access_mode(mode);
            label(x,y+6,tr(disk_mount_labels[metric]),DIM,1,middle-4);
            label(middle,y+6,value,INK,1,row_right);
            continue;
          }
          metric -= DISK_MOUNT_FIELDS;
        }
        bool activity = metric < v.disk_fields;
        if (!activity) metric -= v.disk_fields;
        unsigned title = activity ? disk_activity_labels[metric] : disk_capacity_labels[metric];
        const char *value = (activity ? v.group : v.capacity)->limits[metric];
        label(x,y+6,tr(title),DIM,1,middle-4);
        uint32_t ink = io_metric_ink(title,value);
        label(middle,y+6,*value ? value : "—",ink,1,row_right);
        continue;
      }
      char threshold[164];
      const char *caption = io_label(r->key);
      if (page == THERMALS && !strcmp(r->key,"thermal_trip")) {
        snprintf(threshold,sizeof threshold,"%s %s",tr(T_thermal_trip),r->label);
        caption = threshold;
      }
      if (page == INTERRUPTS &&
          (!strcmp(r->key,"irq_cpu_events") || !strcmp(r->key,"irq_cpu_delta"))) {
        snprintf(threshold,sizeof threshold,"%s · %s",r->label,
                 tr(!strcmp(r->key,"irq_cpu_events") ? T_irq_events : T_irq_delta));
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
      } else if (page == INTERRUPTS) {
        const struct Row *next = i+1 < v.end ? &v.records[i+1] : NULL;
        const char *source = next && !strcmp(next->key,"irq_driver") ? next->value : "";
        char summary[240];
        snprintf(summary,sizeof summary,"%s%s%s%s",*r->value ? r->value : tr(T_unknown),
                 irq_sample && *r->value ? " / s" : "",*source ? " · " : "",source);
        label(x+12,y+34,summary,DIM,1,card_details_rect(card).x-8);
      } else if (page == BLOCK_DEVICES) {
        char summary[200];
        snprintf(summary,sizeof summary,"%s · %s%s%s",tr(block_kind_label(r->state)),
                 *r->value ? r->value : tr(T_unknown),*r->limits[0] ? " · " : "",r->limits[0]);
        label(x+12,y+34,summary,DIM,1,card_details_rect(card).x-8);
      } else if (page == SCHEDULED_TASKS) {
        label(x+12,y+34,r->value,DIM,1,card_details_rect(card).x-8);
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
    label(x+150,h-30,tr(page == BLOCK_DEVICES ? T_block_limited : page == THERMALS ? T_thermal_limited :
                        page == GPU_DEVICES ? T_gpu_limit :
                        page == CPU_CORES ? T_cpu_cores_limited :
                        page == SCHEDULED_TASKS ? T_scheduled_partial :
                        page == INTERRUPTS ? T_irq_limited : T_storage_limited),DIM,1,right-12);
  else if (page == INTERRUPTS && v.irq_summary) {
    const struct Row *summary = v.irq_summary;
    if (*summary->state && strcmp(summary->state,"0"))
      label(x+150,h-30,tr(T_irq_partial),DIM,1,right-12);
    else if (*summary->value) {
      char period[160];
      snprintf(period,sizeof period,"%s · %s s",tr(T_irq_sample_window),summary->value);
      label(x+150,h-30,period,DIM,1,right-12);
    }
  }
}
static void irq_restart(bool clear) {
  stop_reader();
  if (clear) {
    count = total = pending = batch_total = 0;
    last_sample[0] = error[0] = 0;
    health_query.cursor = 0;
  }
  start(false);
}
static void irq_mode(unsigned option) {
  bool soft = option < IRQ_TOTAL ? option == IRQ_SOFT : irq_soft;
  bool sample = option >= IRQ_TOTAL ? option == IRQ_RATE : irq_sample;
  if (soft == irq_soft && sample == irq_sample) return;
  irq_soft = soft;
  irq_sample = sample;
  io_top = offset = 0;
  irq_restart(true);
}
static bool io_back(void) {
  if (*io_detail) {
    io_detail[0] = 0;
    io_top = offset;
    if (page == INTERRUPTS && irq_sample) irq_restart(true);
    return true;
  }
  if (!disk_subpage() && !connection_page()) return false;
  if (connection_page() && showing_detail) return true;
  page = connection_page() ? NETWORK : DISKS;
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
    if (page == INTERRUPTS && irq_sample) irq_restart(false);
    return;
  }
}
static void open_storage(void) {
  page = STORAGE;
  start(false);
}
static void open_top_io(void) {
  page = TOP_IO;
  start(false);
}
static void open_block_devices(void) {
  page = BLOCK_DEVICES;
  start(false);
}
static void open_block_layout(int right,int h) {
  struct IoPageLayout view = io_layout_for(right,h);
  if (limited_local_sources || !view.group || page!=BLOCK_DEVICES) return;
  snprintf(block_layout.device,sizeof block_layout.device,"%.64s",view.group->label);
  snprintf(block_layout.partition,sizeof block_layout.partition,"%s",block_layout.device);
  snprintf(block_layout.return_detail,sizeof block_layout.return_detail,"%s",io_detail);
  block_layout.return_scroll = offset;
  page = BLOCK_LAYOUT;
  start(false);
}
static void open_connections(void) {
  connection_filter = 0;
  page = CONNECTIONS;
  start(false);
}
static void open_neighbors(void) {
  connection_filter = 0;
  page = NEIGHBORS;
  start(false);
}
static void tap_io(int x, int y, int right, int h) {
  if (page == INTERRUPTS && !*io_detail) {
    for (unsigned i=0; i<IRQ_CONTROLS; ++i) {
      if (!control_contains(irq_button(right,i),x,y)) continue;
      irq_mode(i);
      return;
    }
  }
  if (!limited_local_sources && page == NETWORK && !*io_detail && control_contains(neighbors_button(right),x,y)) {
    open_neighbors();
    return;
  }
  if (!limited_local_sources && page == NETWORK && !*io_detail && control_contains(connections_button(right),x,y)) {
    open_connections();
    return;
  }
  if (page==NETWORK) {
    if (control_contains(monitor_net_toolbar(right,true),x,y)) { linux_open_network_diagnostics(); return; }
    if (control_contains(monitor_net_toolbar(right,false),x,y)) { start(false); return; }
  }
  if (!limited_local_sources && page == DISKS && !*io_detail && control_contains(top_io_button(right),x,y)) {
    open_top_io();
    return;
  }
  if (!limited_local_sources && page == DISKS && !*io_detail && control_contains(storage_button(right),x,y)) {
    open_storage();
    return;
  }
  if (!limited_local_sources && page == DISKS && !*io_detail && control_contains(block_devices_button(right),x,y)) {
    open_block_devices();
    return;
  }
  struct IoPageLayout v = io_layout_for(right,h);
  if (control_contains(control_detail_back(CONTENT_X),x,y) && io_back()) return;
  if (page==BLOCK_DEVICES && v.group && control_contains(block_layout_button(right),x,y)) {
    open_block_layout(right,h); return;
  }
  if (page==DISKS) {
    if (control_contains(disk_toolbar(right,2),x,y)) { start(false); return; }
    if (v.group && control_contains(disk_toolbar(right,1),x,y) && !limited_local_sources) {
      open_storage(); return;
    }
    if (v.actions && files_can_unmount(v.group->label) && control_contains(disk_toolbar(right,0),x,y)) {
      files_confirm_unmount(v.group->unit,v.group->label); return;
    }
  }
  if (v.actions) {
    for (int action = 0; action < 2; ++action) {
      if (!control_contains(disk_files_action(right,action != 0),x,y)) continue;
      io_analyze_selected = action != 0;
      files_open_mount(v.group->unit,io_analyze_selected);
      return;
    }
  }
  int row = list_view_hit(io_list(right,h,v.height,v.actions),x,y);
  if (!*io_detail && row >= 0) io_pick(&v,io_top+row);
}

static int top_io_count(void) { return count > 0 ? count-1 : 0; }
static struct ListView top_io_list(int right,int h) {
  return list_view((struct ControlRect){CONTENT_X,142,right-CONTENT_X-SCROLL_ZONE,h-184},42);
}
static struct ScrollBar top_io_bar(int right,int h) {
  struct ListView list = top_io_list(right,h);
  return scroll_bar((struct ControlRect){right-22,list.area.y,22,list.area.h},
                    (size_t)top_io_count(),(size_t)list.rows,(size_t)offset);
}
static void top_io_rate(char *text,size_t size,const char *raw) {
  uint64_t rate = 0;
  row_u64(raw,&rate);
  if (top_io_calls()) {
    snprintf(text,size,"%llu/s",(unsigned long long)rate);
    return;
  }
  char amount[28];
  monitor_format_bytes(amount,sizeof amount,rate);
  snprintf(text,size,"%s/s",amount);
}
static void open_process_target(struct ProcessTarget target) {
  page = PROCESSES;
  start(false);
  if (querying) process_target = target;
}
bool monitor_open_process_gpu(unsigned pid,uint64_t start_ticks) {
  if (!local_page_enabled(PROCESSES) || !pid || (form && saving)) return false;
  if (form) forget_form();
  monitor_end_search();
  snprintf(selected,sizeof selected,"local");
  remote_page = REMOTE_SENSORS;
  process_view_clear_detail();
  window_open(WIN_MONITOR);
  open_process_target((struct ProcessTarget){.pid=pid,.start=start_ticks,.view=PROCESS_DETAIL_GPU});
  return querying;
}
static void top_io_open(int index) {
  struct ProcessTarget target;
  if (index >= 0 && index < top_io_count() && top_io_identity(&rows[index+1],&target))
    open_process_target(target);
}
static struct ControlRect top_io_heading(struct ListView list,int index) {
  int column = (list.area.w-114)/3;
  if (column > 134) column = 134;
  return (struct ControlRect){list.area.x+list.area.w-25-(3-index)*column,113,column-6,26};
}
static void top_io_change_sort(int index) {
  if (querying || index == top_io_sort) return;
  top_io_sort = index;
  // 改變排行時重新從全部程序取樣，避免舊榜單顯示在新的欄名下。
  count = total = offset = health_query.cursor = 0;
  error[0] = last_sample[0] = 0;
  start(false);
}
static void draw_top_io(int x,int right,int h) {
  struct ControlRect mode = top_io_mode(right);
  static const unsigned titles[IO_MODES]={T_top_io_title,T_top_io_calls_title,T_top_io_logical_title};
  static const unsigned captions[IO_MODES]={T_top_io_bytes,T_top_io_calls,T_top_io_logical};
  int group=top_io_group();
  control_detail_title(x,mode.x-6,tr(titles[group]),T_back);
  control_face(mode.x,mode.y,mode.w,mode.h,group!=IO_STORAGE);
  control_fit_caption(mode,tr(captions[group]),group!=IO_STORAGE ? ON_ACCENT : INK,13,true);
  control_hint(mode,T_top_io_toggle);
  struct ControlRect refresh = {right-34,10,34,34};
  if (querying) linux_activity(right-26,17,ACCENT);
  else control_icon_action(refresh,IC_RELOAD,T_hardware_refresh,false);
  if (!count) {
    label(x,58,tr(querying ? T_monitor_loading : T_monitor_unavailable),DIM,1,right);
    return;
  }

  const struct Row *coverage = rows;
  char breadth[256], missing[256];
  snprintf(breadth,sizeof breadth,"%s %s/%s · %s %s",tr(T_top_io_compared),coverage->value,
           coverage->limits[1],tr(T_top_io_active),coverage->limits[0]);
  snprintf(missing,sizeof missing,"%s %s · %s %s",tr(T_top_io_denied),coverage->limits[2],
           tr(T_top_io_unavailable),coverage->limits[3]);
  control_card(x,51,right-x,57);
  row_label(x+9,54,right-x-18,24,breadth,INK,1,false);
  row_label(x+9,78,right-x-18,24,missing,DIM,1,false);
  int length = top_io_count();
  struct ListView list = top_io_list(right,h);
  struct ControlRect first = top_io_heading(list,0);
  int rates = first.x, column = first.w+6;
  row_label(x+9,113,rates-x-12,26,tr(T_monitor_name),DIM,1,false);
  for (int i = 0; i < 3; ++i) {
    struct ControlRect r = top_io_heading(list,i);
    bool active = i == top_io_sort%3;
    control_face(r.x,r.y,r.w,r.h,active);
    control_fit_caption(r,tr(top_io_headings[i]),active ? ON_ACCENT : INK,13,true);
  }
  if (!length) {
    if (!strcmp(coverage->value,"0")) label(x,150,tr(T_monitor_no_reading),DIM,1,right);
    else if (top_io_sort == 2) label(x,150,tr(T_top_io_idle),DIM,1,right);
    else {
      char idle[100];
      snprintf(idle,sizeof idle,"%s  0 %s",tr(top_io_headings[top_io_sort%3]),tr(top_io_calls() ? T_top_io_calls : T_top_io_bytes));
      label(x,150,idle,DIM,1,right);
    }
  } else {
    struct ScrollBar bar = top_io_bar(right,h);
    if ((size_t)offset > bar.last) offset = (int)bar.last;
    if (health_query.cursor >= length) health_query.cursor = length-1;
    for (int i = 0; i < list.rows && i+offset < length; ++i) {
      int index = i+offset;
      const struct Row *entry = &rows[index+1];
      struct ControlRect row = list_view_row(list,i);
      list_view_row_draw(row,index == health_query.cursor,index%2 != 0);
      const char *col[] = {entry->value,entry->limits[2],entry->limits[3]};
      for (int j = 0; j < 3; ++j) {
        char rate[32];
        top_io_rate(rate,sizeof rate,col[j]);
        row_label(rates+j*column,row.y,column-6,row.h,rate,INK,1,false);
      }
      char pid[24];
      snprintf(pid,sizeof pid,"PID %.10s",entry->limits[0]);
      row_label(x+9,row.y,rates-x-12,21,*entry->label ? entry->label : tr(T_unknown),INK,1,false);
      row_label(x+9,row.y+21,rates-x-12,21,pid,DIM,1,false);
      linux_icon(IC_FORWARD,row.x+row.w-20,row.y+13,16,ACCENT,0);
      control_hint((struct ControlRect){row.x+row.w-26,row.y,26,row.h},T_top_io_open_process);
    }
    scroll_bar_draw(top_io_bar(right,h),&monitor_scroll_input[MONITOR_DATA_PANE]);
  }
  if (*error) label(x,h-29,tr(T_monitor_stale),DIM,1,right);
  else updated_at(x,h-29,right,last_sample);
}

static void tap_top_io(int x,int y,int right,int h) {
  if (control_contains(control_detail_back(CONTENT_X),x,y)) io_back();
  else if (control_contains(top_io_mode(right),x,y)) top_io_change_sort(top_io_next_mode());
  else if (control_contains((struct ControlRect){right-34,10,34,34},x,y)) start(false);
  else {
    struct ListView list = top_io_list(right,h);
    for (int i = 0; i < 3; ++i) {
      if (count && control_contains(top_io_heading(list,i),x,y)) {
        top_io_change_sort(3*top_io_group()+i);
        return;
      }
    }
    int row = list_view_hit(list,x,y);
    if (row >= 0) top_io_open(row+offset);
  }
}

static struct ControlRect connection_filter_box(int index,int right) {
  int available = right-CONTENT_X-18, last = text_width(tr(T_connections_listeners))+12;
  if (page == NEIGHBORS) {
    int width = available/NEIGHBOR_FILTERS;
    return (struct ControlRect){CONTENT_X+index*(width+6),56,width,34};
  }
  if (last < available/CONNECTION_FILTERS) last = available/CONNECTION_FILTERS;
  if (last > available/2) last = available/2;
  int short_count = CONNECTION_FILTERS-1;
  int column = (available-last)/short_count;
  return (struct ControlRect){CONTENT_X+index*(column+6),56,
                             index == short_count ? available-column*short_count : column,34};
}
static struct ListView connection_list(int right,int h) {
  return list_view((struct ControlRect){CONTENT_X,124,right-SCROLL_ZONE-CONTENT_X,h-160},58);
}
static int connection_count(void) { return !count && receiving ? pending : count; }
static struct ScrollBar connection_bar(int right,int h) {
  struct ListView list = connection_list(right,h);
  return scroll_bar((struct ControlRect){right-22,list.area.y,22,list.area.h},
                    showing_detail ? 0 : (size_t)connection_count(),(size_t)list.rows,(size_t)offset);
}
static void connection_reload(void) {
  showing_detail = false;
  start(false);
}
static void change_connection_filter(int filter) {
  if (filter == connection_filter) return;
  stop_reader();
  connection_filter = filter;
  count = offset = health_query.cursor = 0;
  connection_reload();
}
static void show_connection(int index) {
  if (index < 0 || index >= connection_count()) return;
  health_query.cursor = index;
  detail = (!count && receiving ? batch : rows)[index];
  showing_detail = true;
  desktop_invalidate();
}
static const char *connection_owner(const struct Row *row,char *out,size_t capacity) {
  if (!*row->limits[4]) return tr(T_unknown);
  snprintf(out,capacity,"%.31s%sPID %.31s",row->limits[5],*row->limits[5] ? " · " : "",row->limits[4]);
  return out;
}
static unsigned connection_owner_pid(const struct Row *row) {
  uint64_t pid;
  return row->owner_start_known && row_u64(row->limits[4],&pid) && pid <= INT_MAX ? (unsigned)pid : 0;
}
static void open_connection_owner(void) {
  unsigned pid = connection_owner_pid(&detail);
  if (pid) open_process_target((struct ProcessTarget){.pid=pid,.start=detail.owner_start_ticks,
                                                       .view=PROCESS_DETAIL_SOCKETS});
}
static struct ControlRect connection_copy(int right) { return connections_button(right); }
static struct ControlRect connection_process_button(int right) {
  return control_quick_button(connection_copy(right).x-CONTROL_QUICK_WIDTH-CONTROL_QUICK_GAP,10);
}
static const char *neighbor_state(const char *state) {
  static const struct { const char *state; unsigned label; } labels[] = {
    {"REACHABLE",T_neighbor_reachable}, {"STALE",T_neighbor_stale}, {"INCOMPLETE",T_neighbor_incomplete},
    {"DELAY",T_neighbor_delay}, {"PROBE",T_neighbor_probe}, {"FAILED",T_neighbor_failed},
    {"NOARP",T_neighbor_noarp}, {"PERMANENT",T_neighbor_permanent},
  };
  for (size_t i = 0; i < sizeof labels/sizeof *labels; ++i)
    if (!strcmp(state,labels[i].state)) return tr(labels[i].label);
  return tr(T_unknown);
}
static void draw_neighbor_detail(int x,int right,int h) {
  struct ControlRect copy = connection_copy(right);
  control_detail_title(x,copy.x-10,detail.label,T_back);
  const unsigned captions[] = {T_net_interface,T_neighbor_link_address,T_proc_state};
  const char *const values[] = {detail.limits[0],detail.value,neighbor_state(detail.state)};
  for (int i = 0; i < 3; ++i) {
    int y = 52+i*52;
    label(x,y,tr(captions[i]),DIM,1,right);
    row_label(x,y+14,right-x-4,32,values[i],INK,1,false);
  }
  updated_at(x,h-29,right,last_sample);
  control_icon_action(copy,IC_COPY,T_clipboard_copy,false);
}
static void draw_connection_detail(int x,int right,int h) {
  char title[64], owner[84];
  snprintf(title,sizeof title,"%.31s · %.15s",detail.unit,detail.state);
  unsigned owner_pid = connection_owner_pid(&detail);
  struct ControlRect copy = connection_copy(right), process = connection_process_button(right);
  control_detail_title(x,(owner_pid ? process.x : copy.x)-10,title,T_back);
  const unsigned captions[] = {T_connection_local,T_connection_remote};
  const char *const endpoints[] = {detail.label,detail.value};
  for (int i = 0; i < 2; ++i) {
    int y = 53+i*52;
    label(x,y,tr(captions[i]),DIM,1,right);
    row_label(x,y+14,right-x-4,32,endpoints[i],INK,1,false);
  }
  const unsigned keys[] = {T_connection_owner,T_connection_uid,T_connection_rx,T_connection_tx,T_connection_inode};
  const char *const values[] = {connection_owner(&detail,owner,sizeof owner),
                               detail.limits[1],detail.limits[2],detail.limits[3],detail.limits[0]};
  int column = (right-x-12)/2;
  for (int i = 0; i < (int)(sizeof keys/sizeof *keys); ++i) {
    int left = x+(i%2)*(column+12), y = 156+(i/2)*50;
    row_label(left,y,column,25,tr(keys[i]),DIM,1,false);
    row_label(left,y+23,column,25,values[i],INK,1,false);
  }
  updated_at(x,h-29,right,last_sample);
  if (owner_pid) control_icon_action(process,IC_OPEN,T_connection_open_process,false);
  control_icon_action(copy,IC_COPY,T_connection_copy,false);
}
static void draw_connections(int x,int right,int h) {
  bool neighbors = page == NEIGHBORS;
  if (showing_detail) {
    if (neighbors) draw_neighbor_detail(x,right,h);
    else draw_connection_detail(x,right,h);
  }
  else {
    control_detail_title(x,right-44,tr(neighbors ? T_neighbors_title : T_connections_title),T_back);
    const char *const captions[] = {tr(T_connections_all),"TCP","UDP",tr(T_connections_listeners)};
    const char *const neighbor_captions[] = {tr(T_connections_all),"IPv4","IPv6"};
    for (int i = 0; i < (neighbors ? NEIGHBOR_FILTERS : CONNECTION_FILTERS); ++i) {
      struct ControlRect box = connection_filter_box(i,right);
      control_row(box.x,box.y,box.w,box.h,i == connection_filter);
      row_label(box.x+2,box.y,box.w-4,box.h,neighbors ? neighbor_captions[i] : captions[i],INK,1,true);
    }
    struct ListView list = connection_list(right,h);
    struct ScrollBar bar = connection_bar(right,h);
    if ((size_t)offset > bar.last) offset = (int)bar.last;
    int length = connection_count();
    if (!length) {
      unsigned status = *error ? T_monitor_unavailable : querying ? T_monitor_loading :
                        neighbors ? T_neighbors_empty : T_connections_empty;
      label(x,list.area.y+8,tr(status),DIM,1,right);
    } else {
      int half = list.area.w/2;
      row_label(x+9,97,half-14,24,neighbors ? "IP" : tr(T_connection_local),DIM,1,false);
      row_label(x+half,97,list.area.w-half-10,24,tr(neighbors ? T_neighbor_link_address : T_connection_remote),DIM,1,false);
    }
    const struct Row *data = !count && receiving ? batch : rows;
    for (int i = 0; i < list.rows && offset+i < length; ++i) {
      int index = offset+i;
      const struct Row *entry = &data[index];
      struct ControlRect row = list_view_row(list,i);
      list_view_row_draw(row,index == health_query.cursor,index%2 != 0);
      char protocol[128], owner[84];
      snprintf(protocol,sizeof protocol,"%s · %s",entry->unit,
               neighbors ? neighbor_state(entry->state) : entry->state);
      int split = row.x+row.w/2;
      row_label(row.x+9,row.y+2,split-row.x-13,24,protocol,ACCENT,1,false);
      row_label(split,row.y+2,row.x+row.w-split-10,24,
                neighbors ? entry->limits[0] : connection_owner(entry,owner,sizeof owner),DIM,1,false);
      row_label(row.x+9,row.y+26,split-row.x-13,26,entry->label,INK,1,false);
      row_label(split,row.y+26,row.x+row.w-split-10,26,entry->value,INK,1,false);
    }
    scroll_bar_draw(bar,&monitor_scroll_input[MONITOR_DATA_PANE]);
    if (length && *error) label(x,h-29,tr(T_monitor_stale),DIM,1,right);
    else if (!querying && health_query.limited) label(x,h-29,tr(T_connections_limited),DIM,1,right);
    else updated_at(x,h-29,right,last_sample);
  }
  struct ControlRect refresh = monitor_refresh_button(right);
  if (querying) linux_activity(refresh.x+8,refresh.y+7,ACCENT);
  else control_icon_action(refresh,IC_RELOAD,T_hardware_refresh,false);
}
static void tap_connections(int x,int y,int right,int h) {
  if (control_contains(control_detail_back(CONTENT_X),x,y)) {
    if (showing_detail) showing_detail = false;
    else io_back();
    desktop_invalidate();
  } else if (!querying && control_contains(monitor_refresh_button(right),x,y)) {
    connection_reload();
  } else if (showing_detail) {
    if (control_contains(connection_copy(right),x,y)) clipboard_copy(monitor_copy_text());
    else if (page == CONNECTIONS && control_contains(connection_process_button(right),x,y)) open_connection_owner();
  } else {
    for (int i = 0; i < (page == NEIGHBORS ? NEIGHBOR_FILTERS : CONNECTION_FILTERS); ++i)
      if (control_contains(connection_filter_box(i,right),x,y)) { change_connection_filter(i); return; }
    int row = list_view_hit(connection_list(right,h),x,y);
    if (row >= 0) show_connection(offset+row);
  }
}

static struct ListView account_list(int right,int h) {
  int top = *account_name ? 64 : 115;
  return list_view((struct ControlRect){CONTENT_X,top,right-SCROLL_ZONE-CONTENT_X,h-top-37},ROW_H);
}
static struct ScrollBar account_bar(int right,int h) {
  struct ListView list = account_list(right,h);
  return scroll_bar((struct ControlRect){right-22,list.area.y,22,list.area.h},
                    (size_t)view_count(),(size_t)list.rows,(size_t)offset);
}
static const struct Row *selected_account(void) {
  return health_query.cursor >= 0 && health_query.cursor < view_count() ?
         &view_rows()[health_query.cursor] : NULL;
}
static void query_accounts(int first,int cursor) {
  count = total = 0;
  offset = first;
  health_query.cursor = cursor;
  last_sample[0] = error[0] = 0;
  scroll_bar_show(&monitor_scroll_input[MONITOR_DATA_PANE],hal.millis());
  start(false);
}
static void change_account_kind(bool groups) {
  if (groups == account_groups) return;
  account_groups = groups;
  query_accounts(0,0);
}
static void open_account(int index) {
  if (*account_name || index < 0 || index >= view_count()) return;
  snprintf(account_name,sizeof account_name,"%s",view_rows()[index].label);
  account_list_offset = offset;
  account_list_cursor = index;
  query_accounts(0,0);
}
static void account_back(void) {
  if (!*account_name) { window_close(WIN_MONITOR); return; }
  account_name[0] = 0;
  query_accounts(account_list_offset,account_list_cursor);
}
static const char *account_field(const char *field) {
  static const struct { const char *key; unsigned title; } labels[] = {
    {"home",T_local_accounts_home}, {"shell",T_local_accounts_shell},
    {"primary_group",T_local_accounts_primary_group},
    {"supplementary_group",T_local_accounts_supplementary_group},
    {"primary_member",T_local_accounts_primary_member},
    {"supplementary_member",T_local_accounts_supplementary_member},
    {"no_members",T_local_accounts_no_members},
  };
  if (!strcmp(field,"uid")) return "UID";
  if (!strcmp(field,"gid")) return "GID";
  for (size_t i = 0; i < sizeof labels/sizeof *labels; ++i)
    if (!strcmp(labels[i].key,field)) return tr(labels[i].title);
  return field;
}
static struct ControlRect account_kind(int right,bool groups) {
  int width = (right-CONTENT_X-8)/2;
  return (struct ControlRect){CONTENT_X+groups*(width+8),54,width,34};
}
static struct ControlRect account_copy(int right) {
  return control_quick_button(right-2*CONTROL_QUICK_WIDTH-CONTROL_QUICK_GAP,10);
}
static void draw_accounts(int x,int right,int h) {
  struct ControlRect copy = account_copy(right), refresh = monitor_refresh_button(right);
  bool detail_open = *account_name != 0;
  if (detail_open) control_detail_title(x,copy.x-8,account_name,T_back);
  else {
    label(x,15,tr(T_local_accounts_title),INK,2,copy.x-8);
    for (unsigned i = 0; i < 2; ++i) {
      struct ControlRect box = account_kind(right,i);
      control_row(box.x,box.y,box.w,box.h,i == account_groups);
      row_label(box.x+4,box.y,box.w-8,box.h,
                tr(i ? T_local_accounts_groups : T_local_accounts_users),INK,1,true);
    }
  }
  if (querying) linux_activity(refresh.x+8,refresh.y+7,ACCENT);
  else control_icon_action(refresh,IC_RELOAD,T_hardware_refresh,false);
  const struct Row *data = view_rows();
  int length = view_count();
  struct ListView list = account_list(right,h);
  struct ScrollBar bar = account_bar(right,h);
  int first = (int)scroll_step((size_t)offset,bar.last,0);
  if (!querying) offset = first;
  if (selected_account()) control_icon_action(copy,IC_COPY,T_clipboard_copy,false);
  int column = detail_open ? list.area.w/3 : list.area.w*3/5;
  if (!detail_open && length > 0) {
    label(x+8,95,tr(T_local_accounts_name),DIM,1,x+column-5);
    label(x+column,95,account_groups ? "GID" : "UID",DIM,1,right-25);
  }
  for (int i = 0; i < list.rows && first+i < length; ++i) {
    int index = first+i;
    struct ControlRect r = list_view_row(list,i);
    list_view_row_draw(r,index == health_query.cursor,index%2 != 0);
    row_label(r.x+8,r.y,column-12,r.h,detail_open ? account_field(data[index].label) : data[index].label,INK,1,false);
    row_label(r.x+column,r.y,r.w-column-10,r.h,data[index].value,INK,1,false);
  }
  scroll_bar_draw(bar,&monitor_scroll_input[MONITOR_DATA_PANE]);
  if (!length)
    label(x+8,list.area.y+9,tr(*error ? T_monitor_unavailable :
                              querying ? T_monitor_loading : T_monitor_no_reading),DIM,1,right-9);
  else if (*error) label(x,h-28,tr(T_monitor_stale),DIM,1,right);
  else if (health_query.limited) label(x,h-28,tr(T_local_accounts_limited),DIM,1,right);
  else updated_at(x,h-28,right,last_sample);
}
static void tap_accounts(int x,int y,int right,int h) {
  if (*account_name && control_contains(control_detail_back(CONTENT_X),x,y)) account_back();
  else if (!querying && control_contains(monitor_refresh_button(right),x,y)) start(false);
  else if (selected_account() && control_contains(account_copy(right),x,y)) clipboard_copy(monitor_copy_text());
  else if (!*account_name && control_contains(account_kind(right,false),x,y)) change_account_kind(false);
  else if (!*account_name && control_contains(account_kind(right,true),x,y)) change_account_kind(true);
  else {
    int row = list_view_hit(account_list(right,h),x,y);
    int first = (int)scroll_step((size_t)offset,account_bar(right,h).last,0);
    if (row < 0 || first+row >= view_count()) return;
    offset = first;
    if (*account_name) health_query.cursor = first+row;
    else open_account(first+row);
  }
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
static bool service_has_dependencies(const struct Row *r) {
  return r && (!strcmp(r->limits[0],"OpenRC") || !strcmp(r->limits[0],"systemd"));
}
static int service_startup_state(const struct Row *r) {
  if (!service_manageable(r)) return -1;
  if (!strcmp(r->limits[3],"on")) return 1;
  if (!strcmp(r->limits[3],"off")) return 0;
  return -1;
}
static void perform_service_action(void) {
  const struct Row *r = selected_service();
  bool startup = service_control.choice == SERVICE_STARTUP;
  if (!service_manageable(r) || (startup && service_startup_state(r) < 0) ||
      strcmp(service_detail,service_control.id) ||
      !window_get(WIN_MONITOR)->open || page != SERVICES || form || log_view.open) {
    service_control.notice = T_services_gone;
    return;
  }
  const char *command = startup ? (service_control.startup_enable ? "enable" : "disable") :
                                  service_actions[service_control.choice].command;
  char *args[] = {"agenticos-monitor","service-control",(char *)command,
                  service_control.id,"--id",NULL};
  int reply = -1;
  service_control.child = start_helper(MONITOR_CLI_PATH,args,&reply,false,true,-1);
  if (reply >= 0) close(reply);
  service_control.notice = service_control.child > 0 ? 0 : T_services_control_failed;
}
static void authorize_service_action(const struct Row *r,unsigned choice) {
  if (!service_manageable(r) || choice > SERVICE_STARTUP ||
      monitor_service_action_pending() || screen_guard_active()) return;
  unsigned caption;
  if (choice == SERVICE_STARTUP) {
    int state = service_startup_state(r);
    if (state < 0) return;
    service_control.startup_enable = state == 0;
    caption = service_control.startup_enable ? T_services_enable_startup : T_services_disable_startup;
  } else caption = service_actions[choice].caption;
  snprintf(service_control.id,sizeof service_control.id,"%s",r->unit);
  service_control.choice = choice;
  service_control.notice = screen_guard_authorize(caption,r->label,perform_service_action) ?
                           0 : T_services_control_admin;
  desktop_invalidate();
}
static struct ControlRect service_action_button(int x,int h,unsigned choice) {
  return (struct ControlRect){x+(int)choice*48,h-81,40,36};
}
static struct ControlRect service_startup_button(int x,int right,int h) {
  x += SERVICE_ACTIONS*48;
  return (struct ControlRect){x,h-81,right-x,36};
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
    struct ControlRect b = service_action_button(x,h,i);
    bool focused = service_control.focus == (int)i && window_focus() == WIN_MONITOR;
    control_icon_action(b,service_actions[i].icon,service_actions[i].caption,focused);
  }
  int startup = service_startup_state(r);
  if (startup >= 0) {
    unsigned title = !strcmp(r->limits[0],"OpenRC") ? T_services_startup_openrc : T_services_startup;
    struct ControlRect box = service_startup_button(x,right,h);
    bool focused = service_control.focus == SERVICE_STARTUP && window_focus() == WIN_MONITOR;
    control_switch_row(box,tr(title),startup != 0,focused);
    control_hint(box,title);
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
static int log_body_top(void) { return page == KERNEL_LOGS ? 163 : page == SYSTEM_LOGS ? 106 : 87; }
static struct ControlRect log_copy_button(int right) {
  return control_quick_button(right-2*CONTROL_QUICK_WIDTH-CONTROL_QUICK_GAP,8);
}
static struct ControlRect log_refresh_button(int right) {
  return control_quick_button(right-CONTROL_QUICK_WIDTH,8);
}
static struct ControlRect log_export_button(int right) {
  struct ControlRect copy = log_copy_button(right);
  return control_quick_button(copy.x-CONTROL_QUICK_WIDTH-CONTROL_QUICK_GAP,copy.y);
}
static struct ControlRect log_live_button(int right) {
  struct ControlRect save = log_export_button(right);
  return control_quick_button(save.x-CONTROL_QUICK_WIDTH-CONTROL_QUICK_GAP,save.y);
}
static void draw_log_follow(struct ControlRect button) {
  control_icon_action(button,log_view.live ? IC_PAUSE : IC_PLAY,
                      log_view.live ? T_system_logs_pause : T_system_logs_follow,log_view.live);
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
  if (page != SYSTEM_LOGS)
    label(x,kernel ? 138 : 56,tr(kernel ? T_kernel_log_columns :
          log_view.dependencies ? T_services_dependencies : T_services_logs),DIM,1,right);
  control_card(x,top-8,right-x,h-top-25);
  const int bottom = h-LOG_FOOT;
  if (log_view.used) {
    struct ScrollBar bar = log_view_bar(right,h);
    if (log_view.follow_latest || log_view.top > bar.last) log_view.top = bar.last;
    wrap(x+10,top-(int)log_view.top,right-33,log_view.body,top,bottom,INK);
    scroll_bar_draw(log_view_bar(right,h),&monitor_scroll_input[MONITOR_DATA_PANE]);
  } else {
    const char *message = *log_view.error ? log_view.error :
      tr(querying ? T_monitor_loading : kernel ? T_kernel_log_empty :
         page == SYSTEM_LOGS ? T_system_logs_empty :
         log_view.dependencies ? T_services_dependencies_empty : T_services_logs_empty);
    wrap(x+10,top+8,right-13,message,top,bottom,DIM);
  }
  int status_end = right;
  if (log_export.notice) {
    const char *notice = tr(log_export.notice);
    int available = (right-x)*2/3, width = text_width(notice)+2;
    int left = right-(width < available ? width : available);
    label(left,h-27,notice,DIM,1,right);
    status_end = left-10;
    if (log_export.notice == T_text_saving) {
      linux_activity(left-16,h-27,ACCENT);
      status_end -= 20;
    }
  }
  if (*log_view.error && log_view.used) label(x,h-27,log_view.error,DIM,1,status_end);
  else if (log_view.limited) label(x,h-27,tr(log_view.dependencies ? T_services_dependencies_limited :
                                           T_services_logs_limited),DIM,1,status_end);
  else if (log_view.live && !querying) label(x,h-27,tr(T_system_logs_following),DIM,1,status_end);
}

static struct ControlRect kernel_search_field(int right) { return service_search_field(right-48); }
static struct ControlRect kernel_search_button(int right) {
  return (struct ControlRect){right-40,52,40,34};
}
static struct ControlRect kernel_level_button(int right,unsigned level) {
  int width = (right-CONTENT_X-16)/KERNEL_LOG_LEVELS;
  return (struct ControlRect){CONTENT_X+(width+8)*(int)level,93,width,34};
}
static void draw_searchable_log(int x,int right,int h) {
  struct ControlRect copy = log_copy_button(right);
  struct ControlRect save = log_export_button(right);
  bool can_copy = log_has_text(), can_save = can_export_log();
  bool kernel = page == KERNEL_LOGS;
  struct ControlRect follow = log_live_button(right);
  int title_end = !kernel ? follow.x : can_save ? save.x :
                  can_copy || log_view.permission ? copy.x : log_refresh_button(right).x;
  control_detail_title(x,title_end-10,
                       tr(kernel ? T_kernel_logs : T_system_logs),0);
  if (!kernel) draw_log_follow(follow);
  if (log_view.permission) control_icon_action(copy,IC_LOCK,T_kernel_log_admin,false);
  else if (can_copy) control_icon_action(copy,IC_COPY,T_clipboard_copy,false);
  if (can_save) control_icon_action(save,IC_INSTALL,T_monitor_log_export,false);
  if (querying) linux_activity(right-26,17,ACCENT);
  else if (!log_view.live) control_icon_action(log_refresh_button(right),IC_RELOAD,T_hardware_refresh,false);
  struct ControlRect field = kernel_search_field(right), search = kernel_search_button(right);
  bool focused = log_focused && window_focus() == WIN_MONITOR;
  control_field(field.x,field.y,field.w,field.h,focused);
  input_draw_line(field.x+10,field.y+9,field.x+field.w-9,log_filter(false),tr(T_kernel_log_filter),focused);
  control_icon_action(search,IC_SEARCH,T_files_search,false);
  for (unsigned i = 0; kernel && i < KERNEL_LOG_LEVELS; ++i) {
    struct ControlRect level = kernel_level_button(right,i);
    button(level.x,level.y,level.w,tr(log_level_labels[i]),kernel_level == i);
  }
  if (kernel_admin)
    label(right-140,138,tr(T_kernel_log_admin_active),DIM,1,right);
  draw_log_body(x,right,h);
}
static void tap_searchable_log(int x,int y,int right) {
  if (page == SYSTEM_LOGS && control_contains(log_live_button(right),x,y)) toggle_log_follow();
  else if (!querying && !log_view.live && control_contains(log_refresh_button(right),x,y)) request_log();
  else if (log_view.permission && control_contains(log_copy_button(right),x,y)) authorize_kernel_log();
  else if (log_has_text() && control_contains(log_copy_button(right),x,y)) {
    monitor_end_search();
    clipboard_copy(log_view.body);
  } else if (control_contains(log_export_button(right),x,y) && monitor_export_log(true)) {
    return;
  } else if (control_contains(kernel_search_field(right),x,y)) monitor_find();
  else if (control_contains(kernel_search_button(right),x,y)) monitor_accept_search();
  else if (page == KERNEL_LOGS) {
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
  bool action = log_view.open ? log_has_text() : current != NULL;
  struct ControlRect action_box = log_copy_button(right);
  struct ControlRect save = log_export_button(right);
  struct ControlRect follow = log_live_button(right);
  bool can_follow = service_log_open();
  bool can_save = can_export_log();
  bool dependencies = !log_view.open && service_has_dependencies(current);
  int title_end = can_follow ? follow.x-10 :
                  can_save || dependencies ? save.x-10 : action ? action_box.x-10 : right-38;
  control_detail_title(x,title_end,current ? current->label : tr(T_monitor_services),
                       log_view.open || *service_detail ? T_back : 0);
  if (action) control_icon_action(action_box,log_view.open ? IC_COPY : IC_CONSOLE,
                                  log_view.open ? T_clipboard_copy : T_services_logs,false);
  if (can_save) control_icon_action(save,IC_INSTALL,log_view.dependencies ? T_services_dependencies_export :
                                   T_monitor_log_export,false);
  if (dependencies) control_icon_action(save,IC_BRANCH,T_services_dependencies,false);
  if (can_follow) draw_log_follow(follow);
  if (querying) linux_activity(right-26,17,ACCENT);
  else if (!log_view.live) control_icon_action(log_refresh_button(right),IC_RELOAD,T_hardware_refresh,false);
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
    if (service_log_open() && control_contains(log_live_button(right),x,y)) toggle_log_follow();
    else if (!querying && !log_view.live && control_contains(log_refresh_button(right),x,y)) refresh_report();
    else if (control_contains(control_detail_back(CONTENT_X),x,y)) start(false);
    else if (log_has_text() && control_contains(log_copy_button(right),x,y))
      clipboard_copy(log_view.body);
    else if (control_contains(log_export_button(right),x,y)) monitor_export_log(true);
    return;
  }
  if (!querying && control_contains(log_refresh_button(right),x,y)) { start(false); return; }
  if (*service_detail) {
    const struct Row *r = selected_service();
    if (control_contains(control_detail_back(CONTENT_X),x,y)) {
      service_detail[0] = 0;
      service_control.focus = -1;
    } else if (service_has_dependencies(r) && control_contains(log_export_button(right),x,y)) request_service_dependencies();
    else if (r && control_contains(log_copy_button(right),x,y)) request_log();
    else if (service_manageable(r) && !monitor_service_action_pending()) {
      if (service_startup_state(r) >= 0 &&
          control_contains(service_startup_button(CONTENT_X,right,h),x,y)) {
        service_control.focus = SERVICE_STARTUP;
        authorize_service_action(r,SERVICE_STARTUP);
        return;
      }
      for (unsigned i = 0; i < SERVICE_ACTIONS; ++i)
        if (control_contains(service_action_button(CONTENT_X,h,i),x,y)) {
          service_control.focus = (int)i;
          authorize_service_action(r,i);
          break;
        }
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
                      (size_t)(nsrc+local_page_count()),(size_t)list.rows,(size_t)top_source);
  }
  int right = w-15;
  if (page == PROCESSES) return process_view_bar(CONTENT_X,right,h);
  if (page == TOP_IO) return top_io_bar(right,h);
  if (page == BLOCK_LAYOUT) return block_layout_bar(right,h);
  if (connection_page()) return connection_bar(right,h);
  if (page == SWAP) return swap_bar(right,h);
  if (page == LOCAL_ACCOUNTS) return account_bar(right,h);
  if (log_view.open) return log_view_bar(right,h);
  if (page == MEMORY && !remote_source()) {
    struct ListView memory = memory_details_list(right,h);
    return scroll_bar((struct ControlRect){right-22,memory.area.y,22,memory.area.h},
                      memory_detail_count(),(size_t)memory.rows,(size_t)offset);
  }
  struct ListView list;
  size_t count, first;
  if (io_page()) {
    struct IoPageLayout layout = io_layout_for(right,h);
    list = io_list(right,h,layout.height,layout.actions);
    count = (size_t)layout.count;
    first = (size_t)io_top;
  } else if (page == SERVICES) {
    list = service_list(right,h);
    count = *service_detail ? 0 : service_count();
    first = (size_t)offset;
  } else {
    list = reading_list(right,h);
    count = showing_detail ? 0 : (size_t)(page==DEVICE && !remote_source() ? device_row_count() : reading_count());
    first = (size_t)offset;
  }
  return scroll_bar((struct ControlRect){right-22,list.area.y,22,list.area.h},
                    count,(size_t)list.rows,first);
}
static size_t monitor_scroll_position(enum MonitorPane pane) {
  if (pane == MONITOR_SOURCES_PANE) return (size_t)top_source;
  if (log_view.open) return log_view.top;
  if (page == PROCESSES) return process_view_position();
  return (size_t)(io_page() || (page == SWAP && showing_detail) ? io_top : offset);
}
static void monitor_scroll_to(enum MonitorPane pane, size_t first, int w, int h) {
  if (pane == MONITOR_SOURCES_PANE) top_source = (int)first;
  else if (log_view.open) {
    log_view.follow_latest = log_view.live && first == monitor_bar(pane,w,h).last;
    log_view.top = first;
  }
  else if (page == PROCESSES) process_view_scroll_to(first,w-15-CONTENT_X,h);
  else if (io_page() || (page == SWAP && showing_detail)) io_top = (int)first;
  else offset = (int)first;
}
static enum MonitorPane monitor_scroll_pane(int x) {
  return x < SIDE_W ? MONITOR_SOURCES_PANE : MONITOR_DATA_PANE;
}
static bool monitor_track_x(int x, int w) {
  return (x >= SIDE_W-22 && x < SIDE_W-2) || (x >= w-37 && x < w-15);
}
void monitor_scroll(int x, int y, int w, int h, int lines) {
  if (form || (page == PROCESSES && (process_view_confirming() || process_view_menu_open())) || x < 0 || x >= w || y < 0 || y >= h) return;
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
static void change_remote_page(enum RemotePage next) {
  if (remote_page == next) return;
  remote_page = next;
  monitor_scroll_input[MONITOR_DATA_PANE] = (struct ScrollBarInput){0};
  scroll_capture = MONITOR_NONE;
  start(false);
}
static void open_remote_detail(int index) {
  if (index < 0 || index >= view_count()) return;
  const struct Row *record = &view_rows()[index];
  if (strcmp(record->key,remote_snapshot() ? "bmc_record" : "sensor")) return;
  detail = *record;
  remote_row = index;
  snprintf(detail_time,sizeof detail_time,"%s",last_sample);
  showing_detail = true;
  desktop_invalidate();
}
bool monitor_key(unsigned key, bool down, bool reverse, int w, int h) {
  if (!down || form) return true;
  if (page==BLOCK_LAYOUT) { key_block_layout(key,w-15,h); return true; }
  if (page==BLOCK_DEVICES && *io_detail && key==KEY_F6) { open_block_layout(w-15,h); return true; }
  if (remote_source() && !showing_detail) {
    if (key == KEY_LEFT || key == KEY_RIGHT || key == KEY_TAB) {
      int back = key == KEY_LEFT || (key == KEY_TAB && reverse);
      change_remote_page((remote_page+(back ? REMOTE_PAGES-1 : 1))%REMOTE_PAGES);
      return true;
    }
    if (key == KEY_F5 && querying) return true;
    if (remote_page != REMOTE_INVENTORY) {
      if (key == KEY_ENTER || key == KEY_KP_ENTER) {
        open_remote_detail(remote_row);
        return true;
      }
      if (view_count() && (key == KEY_UP || key == KEY_DOWN || key == KEY_PAGEUP ||
                            key == KEY_PAGEDOWN || key == KEY_HOME || key == KEY_END)) {
        int visible = reading_list(w-15,h).rows;
        int step = key == KEY_UP ? -1 : key == KEY_DOWN ? 1 : key == KEY_PAGEUP ? -visible : visible;
        remote_row = key == KEY_HOME ? 0 : key == KEY_END ? view_count()-1 :
                     remote_row < 0 ? (offset < view_count() ? offset : view_count()-1) :
                     (int)scroll_step((size_t)remote_row,(size_t)view_count()-1,step);
        if (remote_row < offset) offset = remote_row;
        else if (visible && remote_row >= offset+visible) offset = remote_row-visible+1;
        scroll_bar_show(&monitor_scroll_input[MONITOR_DATA_PANE],hal.millis());
        desktop_invalidate();
        return true;
      }
    }
  }
  if (page == PROCESSES && process_view_key(key,reverse,w-15-CONTENT_X,h)) return true;
  if (page == INTERRUPTS && !*io_detail && (key == KEY_F6 || key == KEY_F7)) {
    irq_mode(key == KEY_F6 ? (irq_soft ? IRQ_HARD : IRQ_SOFT) : (irq_sample ? IRQ_TOTAL : IRQ_RATE));
    return true;
  }
  if (!limited_local_sources && page == DISKS && !*io_detail && key == KEY_F6) {
    open_storage();
    return true;
  }
  if (!limited_local_sources && page == DISKS && !*io_detail && key == KEY_F7) {
    open_top_io();
    return true;
  }
  if (!limited_local_sources && page == DISKS && !*io_detail && key == KEY_F8) {
    open_block_devices();
    return true;
  }
  if (!limited_local_sources && page == NETWORK && !*io_detail && key == KEY_F6) {
    open_connections();
    return true;
  }
  if (!limited_local_sources && page == NETWORK && !*io_detail && key == KEY_F7) {
    open_neighbors();
    return true;
  }
  if (page==NETWORK && key==KEY_F8) {
    linux_open_network_diagnostics();
    return true;
  }
  if (page == LOCAL_ACCOUNTS) {
    if (key == KEY_ESCAPE || key == KEY_BACKSPACE) account_back();
    else if (!*account_name && (key == KEY_LEFT || key == KEY_RIGHT || key == KEY_TAB))
      change_account_kind(key == KEY_TAB ? !account_groups : key == KEY_RIGHT);
    else if (key == KEY_F5 && !querying) start(false);
    else if (key == KEY_ENTER || key == KEY_KP_ENTER) open_account(health_query.cursor);
    else if (view_count() && (key == KEY_UP || key == KEY_DOWN || key == KEY_PAGEUP ||
                              key == KEY_PAGEDOWN || key == KEY_HOME || key == KEY_END)) {
      int visible = account_list(w-15,h).rows;
      int step = key == KEY_UP ? -1 : key == KEY_DOWN ? 1 : key == KEY_PAGEUP ? -visible : visible;
      int last = view_count()-1;
      health_query.cursor = key == KEY_HOME ? 0 : key == KEY_END ? last :
                            (int)scroll_step((size_t)health_query.cursor,(size_t)last,step);
      if (health_query.cursor < offset) offset = health_query.cursor;
      else if (visible && health_query.cursor >= offset+visible) offset = health_query.cursor-visible+1;
      scroll_bar_show(&monitor_scroll_input[MONITOR_DATA_PANE],hal.millis());
    }
    desktop_invalidate();
    return true;
  }
  if (connection_page()) {
    if (key == KEY_F5) { if (!querying) connection_reload(); return true; }
    if (!showing_detail && (key == KEY_LEFT || key == KEY_RIGHT)) {
      int filters = page == NEIGHBORS ? NEIGHBOR_FILTERS : CONNECTION_FILTERS;
      int step = key == KEY_LEFT ? filters-1 : 1;
      change_connection_filter((connection_filter+step)%filters);
      return true;
    }
    if (key == KEY_ENTER || key == KEY_KP_ENTER) {
      if (!showing_detail) show_connection(health_query.cursor);
      else if (page == CONNECTIONS) open_connection_owner();
      return true;
    }
    if (!showing_detail && count && (key == KEY_UP || key == KEY_DOWN || key == KEY_PAGEUP ||
                                     key == KEY_PAGEDOWN || key == KEY_HOME || key == KEY_END)) {
      int visible = connection_list(w-15,h).rows;
      int step = key == KEY_UP ? -1 : key == KEY_DOWN ? 1 : key == KEY_PAGEUP ? -visible : visible;
      health_query.cursor = key == KEY_HOME ? 0 : key == KEY_END ? count-1 :
          (int)scroll_step((size_t)health_query.cursor,(size_t)count-1,step);
      if (health_query.cursor < offset) offset = health_query.cursor;
      else if (visible && health_query.cursor >= offset+visible) offset = health_query.cursor-visible+1;
      scroll_bar_show(&monitor_scroll_input[MONITOR_DATA_PANE],hal.millis());
      desktop_invalidate();
      return true;
    }
  }
  if (page == TOP_IO && key == KEY_TAB) {
    top_io_change_sort(top_io_next_mode());
    return true;
  }
  if (page == TOP_IO && (key == KEY_LEFT || key == KEY_RIGHT)) {
    top_io_change_sort(3*top_io_group()+(top_io_sort+(key == KEY_LEFT ? 2 : 1))%3);
    return true;
  }
  if (page == TOP_IO && (key == KEY_ENTER || key == KEY_KP_ENTER || key == KEY_UP || key == KEY_DOWN ||
                         key == KEY_PAGEUP || key == KEY_PAGEDOWN || key == KEY_HOME || key == KEY_END)) {
    int length = top_io_count();
    if (!length) return true;
    if (key == KEY_ENTER || key == KEY_KP_ENTER) top_io_open(health_query.cursor);
    else {
      int visible = top_io_list(w-15,h).rows;
      int step = key == KEY_UP ? -1 : key == KEY_DOWN ? 1 : key == KEY_PAGEUP ? -visible : visible;
      health_query.cursor = key == KEY_HOME ? 0 : key == KEY_END ? length-1 :
          (int)scroll_step((size_t)health_query.cursor,(size_t)length-1,step);
      if (health_query.cursor < offset) offset = health_query.cursor;
      else if (visible && health_query.cursor >= offset+visible) offset = health_query.cursor-visible+1;
      scroll_bar_show(&monitor_scroll_input[MONITOR_DATA_PANE],hal.millis());
    }
    desktop_invalidate();
    return true;
  }
  if (io_page() && !*io_detail &&
      (key == KEY_UP || key == KEY_DOWN || key == KEY_ENTER || key == KEY_KP_ENTER)) {
    struct IoPageLayout layout = io_layout_for(w-15,h);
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
  const struct Row *service = page == SERVICES ? selected_service() : NULL;
  if (!log_view.open && service_manageable(service) &&
      !monitor_service_action_pending()) {
    int actions = SERVICE_ACTIONS + (service_startup_state(service) >= 0);
    int current = service_control.focus;
    if (key == KEY_TAB) {
      service_control.focus = current < 0 || current >= actions ? (reverse ? actions-1 : 0) :
                              (current+(reverse ? actions-1 : 1))%actions;
      desktop_invalidate();
      return true;
    }
    if ((key == KEY_ENTER || key == KEY_KP_ENTER || (key == KEY_SPACE && current == SERVICE_STARTUP)) &&
        current >= 0 && current < actions) {
      authorize_service_action(service,(unsigned)current);
      return true;
    }
  }
  if (page == DISKS && *io_detail &&
      (key == KEY_TAB || key == KEY_LEFT || key == KEY_RIGHT || key == KEY_ENTER || key == KEY_KP_ENTER)) {
    struct IoPageLayout layout = io_layout_for(w-15,h);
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
    if (page == SWAP) { swap_back(); return true; }
    if (searchable_log()) {
      if (log_focused) monitor_end_search();
      else window_close(WIN_MONITOR);
      return true;
    }
    if (log_view.open) { start(false); return true; }
    if (page == SCHEDULED_TASKS && schedule_search.focused) {
      monitor_end_search();
      return true;
    }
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
    bool back = io_page() || page == TOP_IO || connection_page() ? io_back() :
                page == PROCESSES ? process_view_back() : showing_detail;
    if (back) showing_detail = false;
    else window_close(WIN_MONITOR);
  } else if (!limited_local_sources && page == MEMORY && key == KEY_F6) {
    page = SWAP;
    start(false);
  } else if (page == SWAP && !showing_detail && (key == KEY_ENTER || key == KEY_KP_ENTER)) {
    open_swap_detail((unsigned)offset);
  } else if (page == KERNEL_LOGS && !log_focused && (key == KEY_LEFT || key == KEY_RIGHT)) {
    kernel_level = (kernel_level+(key == KEY_LEFT ? KERNEL_LOG_LEVELS-1 : 1))%KERNEL_LOG_LEVELS;
    monitor_accept_search();
  } else if (page == KERNEL_LOGS && !log_focused && (key == KEY_ENTER || key == KEY_KP_ENTER) && log_view.permission) {
    authorize_kernel_log();
  } else if (key == KEY_F6 && ((page == SYSTEM_LOGS && !log_focused) || service_log_open())) {
    toggle_log_follow();
  } else if (page == SERVICES && key == KEY_F6 && !log_view.open && service_has_dependencies(service)) {
    request_service_dependencies();
  } else if (key == KEY_F5) {
    if (log_view.open) refresh_report();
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

static struct ControlRect add_source_button(int h) {
  return (struct ControlRect){11,h-45,SIDE_W-22,34};
}
static struct ControlRect remote_view_button(enum RemotePage view,int right) {
  int columns = remote_columns(right);
  int gap = CONTROL_QUICK_GAP;
  if (columns == REMOTE_PAGES) {
    int available_gap = (right-CONTENT_X-columns*CONTROL_QUICK_WIDTH)/(columns-1);
    if (gap > available_gap) gap = available_gap;
  }
  return control_quick_button(CONTENT_X+view%columns*(CONTROL_QUICK_WIDTH+gap),
                              51+view/columns*(CONTROL_QUICK_HEIGHT+CONTROL_QUICK_GAP));
}

void monitor_draw(int w, int h) {
  if (form) {
    draw_form(w);
    if (saving) linux_activity(w - 42, 15, ACCENT);
    return;
  }
  rect(0, 0, SIDE_W, h, NAV);
  rect(SIDE_W - 1, 0, 1, h, LINE);
  row_label_pixels(14,9,SIDE_W-26,28,tr(T_monitor_sources),DIM,13,false);
  struct ListView sources_list = source_list(h);
  int visible = sources_list.rows;
  int locals = local_page_count(), source_count = nsrc + locals;
  top_source = (int)scroll_step((size_t)top_source,scroll_last((size_t)source_count,(size_t)visible),0);
  for (int i = top_source; i < source_count && i < top_source + visible; i++) {
    struct ControlRect row = list_view_row(sources_list,i-top_source);
    int y = row.y;
    int local = (int)local_page_at(i);
    const char *source = i < locals ? "local" : sources[i - locals];
    int active_page = disk_subpage() ? DISKS : connection_page() ? NETWORK : page == SWAP ? MEMORY : (int)page;
    bool active = !strcmp(selected,source) && (i >= locals || active_page == local);
    if (active) rounded(row.x,y+1,row.w,row.h-2,8,TINT);
    linux_icon(i < locals ? page_icons[local] : IC_MONITOR, 14, y + 6, 19, active ? ACCENT : DIM, 0);
    row_label_pixels(39,y,row.x+row.w-39-(active ? 19 : 3),row.h,
                     i < locals ? tr(page_labels[local]) : source,INK,14,false);
    if (active) linux_icon(IC_CHECK,row.x+row.w-17,y+10,13,ACCENT,0);
  }
  scroll_bar_draw(monitor_bar(MONITOR_SOURCES_PANE,w,h),
                  &monitor_scroll_input[MONITOR_SOURCES_PANE]);
  rect(0,h-54,SIDE_W-1,1,LINE);
  if (page != PROCESSES || !process_view_confirming()) {
    struct ControlRect r=add_source_button(h);
    control_face(r.x,r.y,r.w,r.h,false);
    linux_icon(IC_ADD,r.x+9,r.y+8,18,INK,0);
    row_label_pixels(r.x+32,r.y,r.w-39,r.h,tr(T_monitor_add_source),INK,13,false);
  }
  int x = CONTENT_X, right = w-15;
  if (page == PROCESSES) {
    process_view_draw(x,right,h,querying,
                      process_target_notice ? tr(process_target_notice) : *error ? tr(T_monitor_unavailable) : "",
                      &monitor_scroll_input[MONITOR_DATA_PANE]);
    return;
  }
  if (page == TOP_IO) { draw_top_io(x,right,h); return; }
  if (page == BLOCK_LAYOUT) { draw_block_layout(right,h); return; }
  if (connection_page()) { draw_connections(x,right,h); return; }
  if (page == SWAP) { draw_swap(right,h); return; }
  if (page == LOCAL_ACCOUNTS) { draw_accounts(x,right,h); return; }
  if (io_page()) { draw_io(x, right, h); return; }
  if (page == MEMORY && !remote_source()) { draw_memory_monitor(x,right,h); return; }
  if (page == SERVICES) { draw_services(x,right,h); return; }
  if (searchable_log()) { draw_searchable_log(x,right,h); return; }
  if (page == DEVICE && !remote_source()) {
    device_summary(x,right,h);
    scroll_bar_draw(monitor_bar(MONITOR_DATA_PANE,w,h),&monitor_scroll_input[MONITOR_DATA_PANE]);
    return;
  }
  if (showing_detail) {
    draw_detail(x, right, h);
    if (querying) linux_activity(w - 42, 16, ACCENT);
    return;
  }
  bool local = !remote_source();
  int item_y = list_y(right);
  label(x, 14, local ? tr(page == BOOT ? T_boot_monitor : page_labels[page]) : selected, INK, 2,right-45);
  if (querying) linux_activity(right - 26, 17, ACCENT);
  else control_icon_action((struct ControlRect){right-34,10,34,34},IC_RELOAD,T_hardware_refresh,false);
  if (local && page == BOOT) draw_boot_comparison(x,right);
  else if (local) {
    int keys[3], n = visible_charts(keys), cell = chart_width(right-x,n);
    float scale = resource_chart_keys() ? pressure_scale() : 100;
    for (int i=0; i<n; ++i)
      chart(x+i*(cell+8),54,cell,keys[i],(keys[i] || page == PRESSURE) ? scale : 100);
    if (page == PRESSURE) label(x,168,tr(T_pressure_periods),DIM,1,right);
  } else if (!local) {
    for (enum RemotePage view = 0; view < REMOTE_PAGES; ++view)
      control_icon_action(remote_view_button(view,right),remote_pages[view].icon,
                          remote_pages[view].caption,view == remote_page);
    label(x,remote_caption_y(right),tr(remote_pages[remote_page].caption),DIM,1,right);
  }
  if (*error) {
    int y = item_y-(view_count() ? 43 : 0);
    label(x, y, tr(view_count() ? T_monitor_stale : T_monitor_unavailable), DANGER_INK,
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
  int displayed = reading_count(), graphics_index = graphics_overview_index();
  offset = (int)scroll_step((size_t)offset,scroll_last((size_t)displayed,(size_t)list.rows),0);
  for (int i = offset; i < displayed && i < offset+list.rows; i++) {
    struct ControlRect row = list_view_row(list,i-offset);
    int y = row.y;
    if (i == graphics_index) {
      int split = x + (row_right-x)*3/5;
      list_view_row_draw(row,false,i%2!=0);
      label(x,y+6,tr(T_gpu_devices),DIM,1,split-4);
      label(split,y+6,graphics_overview_value(),INK,1,row_right);
      continue;
    }
    const struct Row *r = &view_rows()[i-(graphics_index >= 0 && i > graphics_index)];
    if (remote_snapshot()) {
      if (strcmp(r->key,"bmc_record")) {
        const char *message = !strcmp(r->key,"bmc_limit") ? tr(T_monitor_bmc_limit) :
                              !strcmp(r->key,"bmc_partial") ? tr(T_monitor_bmc_partial) : r->value;
        wrap(row.x+6,y+8,row_right,message,y+8,y+row.h-5,DIM);
      } else {
        if (i == remote_row) control_row(row.x,y,row.w,row.h-3,true);
        else control_card(row.x,y,row.w,row.h-3);
        struct ControlRect detail = control_quick_button(row_right-46,y+(row.h-36)/2);
        label(x+10,y+7,r->label,DIM,1,detail.x-6);
        label(x+10,y+29,r->value,INK,1,detail.x-6);
        control_icon_action(detail,IC_FORWARD,T_card_details,false);
      }
      continue;
    }
    const char *name = local ? reading_label(r) : r->label;
    bool more = remote_source() && remote_page == REMOTE_SENSORS && !strcmp(r->key, "sensor");
    int value_right = more ? row_right-136 : row_right;
    int split = x + (value_right - x) * (page == PRESSURE ? 2 : 3) / 5;
    if (more) {
      struct ControlRect card = {row.x,row.y,row.w,row.h-3};
      if (i == remote_row) control_row(card.x,card.y,card.w,card.h,true);
      else control_card(card.x, card.y, card.w, card.h);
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
    if ((page == PRESSURE || page == MEMORY) && !strcmp(r->key,"agent_dispatch")) {
      dispatch_reading(r,split,y,value_right);
      continue;
    }
    char value[166];
    if (page == BOOT && !strcmp(r->key,"boot_renderer"))
      snprintf(value,sizeof value,"%s",!strcmp(r->value,"vulkan") ? "Vulkan" : tr(T_software_renderer));
    else if (page == PRESSURE && !strcmp(r->key,"agent_threads") && !strcmp(r->value,"auto"))
      snprintf(value,sizeof value,"%s",tr(T_dispatch_engine_auto));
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
  if (!form && scheduled_list()) {
    struct ControlRect box = schedule_search_box(w-15);
    if (control_contains(box,x,y) &&
        (!*schedule_search.draft || !control_contains(schedule_search_clear(box),x,y))) {
      monitor_find();
      return true;
    }
  }
  if (!form && searchable_log() && control_contains(kernel_search_field(w-15),x,y)) {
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
    if (control_contains(form_back,x,y)) {
      forget_form();
      start(false);
      return false;
    }
    for (unsigned i = 0; i < 2; ++i) {
      if (!control_contains(form_protocol[i],x,y)) continue;
      ipmi = i != 0;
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
        for (unsigned i = 0; i < 2; ++i)
          if (control_contains(form_cipher[i],x,y)) cipher3 = i != 0;
        return false;
      }
      if (x < w / 2) {
        field = 4;
        return true;
      }
    }
    if (control_contains(form_save,x,y)) {
      field = 3;
      return monitor_next();
    }
    return false;
  }
  if (page == PROCESSES && (process_view_confirming() || process_view_menu_open())) {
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
    if (control_contains(add_source_button(h),x,y)) {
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
      int locals = local_page_count();
      if (row >= 0 && n < nsrc+locals) {
        if (local_page_at(n) == LOCAL_ACCOUNTS) { monitor_open_local_accounts(); return false; }
        monitor_end_search();
        page = n < locals ? local_page_at(n) : DEVICE;
        snprintf(selected, sizeof selected, "%s", n < locals ? "local" : sources[n - locals]);
        remote_page = REMOTE_SENSORS;
        showing_detail = false;
        scroll_bar_show(&monitor_scroll_input[MONITOR_DATA_PANE],hal.millis());
        start(false);
      }
    }
  } else if (page == PROCESSES) {
    if (process_view_refresh_hit(x,y,w-15)) {
      if (!process_view_reload_resources()) start(false);
    }
    else process_view_tap(x, y, SIDE_W + 16, w - 15, h);
  } else if (page == TOP_IO) {
    tap_top_io(x,y,w-15,h);
  } else if (page == BLOCK_LAYOUT) {
    tap_block_layout(x,y,w-15,h);
  } else if (connection_page()) {
    tap_connections(x,y,w-15,h);
  } else if (page == SWAP) {
    int right = w-15;
    if (control_contains(control_detail_back(CONTENT_X),x,y)) swap_back();
    else if (!showing_detail) {
      if (control_contains(monitor_refresh_button(right),x,y)) start(false);
      else {
        int row = list_view_hit(swap_list(right,h),x,y);
        if (row >= 0) open_swap_detail((unsigned)(offset+row));
      }
    }
  } else if (page == MEMORY && !remote_source()) {
    if (control_contains(monitor_refresh_button(w-15),x,y)) start(false);
    else if (!limited_local_sources && control_contains(memory_swap_button(w-15),x,y)) {
      page = SWAP;
      start(false);
    }
  } else if (page == LOCAL_ACCOUNTS) {
    tap_accounts(x,y,w-15,h);
  } else if (io_page()) {
    if (scheduled_list()) {
      if (monitor_focus_input(x,y,w)) return true;
      if (control_contains(schedule_search_submit(w-15),x,y)) {
        monitor_accept_search();
        return false;
      }
      struct ControlRect box = schedule_search_box(w-15);
      if (*schedule_search.draft && control_contains(schedule_search_clear(box),x,y)) {
        schedule_search.draft[0] = 0;
        monitor_accept_search();
        return false;
      }
      monitor_end_search();
    }
    if (control_contains(monitor_refresh_button(w-15),x,y)) start(false);
    else tap_io(x, y, w - 15, h);
  } else if (page == SERVICES) {
    tap_services(x,y,w-15,h);
  } else if (searchable_log()) {
    tap_searchable_log(x,y,w-15);
  } else if (showing_detail) {
    if (control_contains(control_detail_back(CONTENT_X),x,y)) {
      showing_detail = false;
      desktop_invalidate();
    }
  } else if (y < 46 && x > w - 65) {
    if (!remote_source() || !querying) start(false);
  }
  else if (page == DEVICE && !remote_source()) {
    for (int i=0;i<3;++i)
      if (local_page_enabled(device_pages[i]) && control_contains(device_card(w-15,i),x,y)) {
        page=device_pages[i];
        start(false);
        break;
      }
  }
  else if (remote_source()) {
    for (enum RemotePage view = 0; view < REMOTE_PAGES; ++view)
      if (control_contains(remote_view_button(view,w-15),x,y)) {
        change_remote_page(view);
        return false;
      }
    int position = list_view_hit(reading_list(w-15,h),x,y);
    if (position >= 0 && remote_page != REMOTE_INVENTORY) open_remote_detail(offset+position);
  }
  return false;
}
