#define _POSIX_C_SOURCE 200809L
#include "hardware-status.h"
#include "monitor-view.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

enum { BATTERY_NAME_BYTES = 256, ESTIMATE_BYTES = 32, ESTIMATE_REFRESH_MS = 12000,
       ESTIMATE_TIMEOUT_MS = 3000 };
static char current_battery[BATTERY_NAME_BYTES], flow;
static int host_level = -1;
static const char *host_state;

/* 主機桌面沿用原有控制通道。只接受單一狀態與十進位百分比。 */
bool linux_battery_host(const char *message) {
  if (!strcmp(message,"unavailable")) {
    host_level = -1;
    host_state = NULL;
    return true;
  }
  const char *state;
  switch (*message) {
    case 'C': state = "Charging"; break;
    case 'F': state = "Full"; break;
    case 'D': state = "Discharging"; break;
    case 'U': state = "Unknown"; break;
    default: return false;
  }
  if (message[1] != ':' || !message[2]) return false;
  int level = 0;
  for (const char *p = message+2; *p; ++p) {
    if (p-message >= 5 || *p < '0' || *p > '9') return false;
    level = level*10 + (*p-'0');
    if (level > 100) return false;
  }
  host_state = state;
  host_level = level;
  return true;
}

static bool attribute(int dir, const char *name, char *out, size_t cap) {
  int fd = openat(dir, name, O_RDONLY | O_CLOEXEC);
  if (fd < 0) return false;
  ssize_t n = read(fd, out, cap - 1);
  close(fd);
  if (n <= 0) return false;
  out[n] = 0;
  out[strcspn(out, "\r\n")] = 0;
  return *out != 0;
}

static bool charge_level(int dir, char *out, size_t cap) {
  char value[40];
  if (!attribute(dir,"capacity",value,sizeof value)) return false;
  unsigned number = 0;
  for (const char *p = value; *p; ++p) {
    if (*p < '0' || *p > '9') return false;
    number = number*10+(unsigned)(*p-'0');
    if (number > 100) return false;
  }
  snprintf(out,cap,"%u",number);
  return true;
}

static void select_estimate(const char *name, const char *status) {
  flow = !status ? 0 : !strcmp(status,"Charging") ? 'C' : !strcmp(status,"Discharging") ? 'D' : 0;
  snprintf(current_battery,sizeof current_battery,"%s",flow ? name : "");
}

void linux_battery_sample(uint64_t now, char *level, size_t cap, char *status, size_t status_cap) {
  static int battery = -1;
  static char cached_name[BATTERY_NAME_BYTES];
  static uint64_t rescan_at;
  *level = 0;
  if (status) *status = 0;
  select_estimate("",NULL);
  if (host_level >= 0) {
    snprintf(level,cap,"%d",host_level);
    if (status) snprintf(status,status_cap,"%s",host_state);
    return;
  }
  if (battery >= 0) {
    if (now < rescan_at && charge_level(battery,level,cap)) {
      if (status && attribute(battery,"status",status,status_cap)) select_estimate(cached_name,status);
      return;
    }
    close(battery);
    battery = -1;
  }
  DIR *d = opendir("/sys/class/power_supply");
  if (!d) return;
  struct dirent *entry;
  while ((entry = readdir(d))) {
    if (entry->d_name[0] == '.') continue;
    int fd = openat(dirfd(d), entry->d_name, O_RDONLY | O_CLOEXEC | O_DIRECTORY);
    if (fd < 0) continue;
    char value[40];
    if (attribute(fd, "type", value, sizeof value) && !strcmp(value, "Battery") &&
        !(attribute(fd, "scope", value, sizeof value) && !strcmp(value, "Device")) &&
        !(attribute(fd, "present", value, sizeof value) && !strcmp(value, "0"))) {
      char capacity[40], charging[64] = "";
      bool found = charge_level(fd,capacity,sizeof capacity);
      bool has_status = attribute(fd, "status", charging, sizeof charging);
      if (found && (battery < 0 || has_status)) {
        // 有些系統同時提供單純的電量計與完整的電池供電裝置。兩個值取自同一裝置。
        if (battery >= 0) close(battery);
        battery = fd;
        snprintf(cached_name,sizeof cached_name,"%s",entry->d_name);
        rescan_at = now + 10000;
        snprintf(level, cap, "%s", capacity);
        if (status) {
          snprintf(status,status_cap,"%s",charging);
          select_estimate(cached_name,charging);
        }
        if (has_status) break;
        continue;
      }
      if (status && battery < 0 && !*status && has_status) {
        snprintf(status, status_cap, "%s", charging);
        select_estimate(entry->d_name,charging);
      }
    }
    close(fd);
  }
  closedir(d);
}

static struct {
  pid_t child;
  int fd;
  uint64_t next, deadline;
  size_t used;
  char name[BATTERY_NAME_BYTES], direction, wire[ESTIMATE_BYTES], text[ESTIMATE_BYTES];
} estimate = {.fd = -1};

int linux_battery_estimate_fd(void) { return estimate.fd; }
bool linux_battery_estimate_pending(void) { return estimate.child > 0; }

const char *linux_battery_estimate_text(bool *loading) {
  bool current = flow == estimate.direction && !strcmp(current_battery,estimate.name);
  *loading = current && estimate.deadline && !estimate.text[0];
  return current ? estimate.text : "";
}

static void close_estimate_reader(void) {
  if (estimate.fd >= 0) close(estimate.fd);
  estimate.fd = -1;
}

static void cancel_estimate(void) {
  if (estimate.deadline && estimate.child > 0) kill(estimate.child,SIGKILL);
  estimate.deadline = 0;
  close_estimate_reader();
}

static void start_estimate(uint64_t now) {
  char *args[] = {"agenticos-monitor","power","--estimate-ui",estimate.name,NULL};
  estimate.next = now + ESTIMATE_REFRESH_MS;
  estimate.used = 0;
  estimate.deadline = now + ESTIMATE_TIMEOUT_MS;
  estimate.child = desktop_start_helper(MONITOR_CLI_PATH,args,&estimate.fd,false);
  if (estimate.child <= 0 || fcntl(estimate.fd,F_SETFL,O_NONBLOCK) < 0) cancel_estimate();
}

static void read_estimate(void) {
  while (estimate.used < sizeof estimate.wire) {
    ssize_t n = read(estimate.fd,estimate.wire+estimate.used,sizeof estimate.wire-estimate.used);
    if (n > 0) { estimate.used += (size_t)n; continue; }
    if (n < 0 && errno == EINTR) continue;
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return;
    if (n < 0) cancel_estimate();
    else close_estimate_reader();
    return;
  }
  cancel_estimate();
}

static void decode_estimate(void) {
  estimate.text[0] = 0;
  size_t n = estimate.used;
  char *wire = estimate.wire;
  if (n < sizeof "D\t0:00:00\n"-1 || wire[0] != estimate.direction || wire[1] != '\t' || wire[n-1] != '\n') return;
  wire[n-1] = 0;
  const char *duration = wire+2;
  size_t hours = strspn(duration,"0123456789");
  const char *suffix = duration+hours;
  if (!hours || n != hours+sizeof "D\t:00:00\n"-1 || suffix[0] != ':' || suffix[3] != ':' ||
      strspn(suffix+1,"0123456789") != 2 || strspn(suffix+4,"0123456789") != 2) return;
  memcpy(estimate.text,duration,n-2);
}

bool linux_battery_estimate_poll(uint64_t now, bool visible, short events) {
  char direction = visible ? flow : 0;
  const char *name = direction ? current_battery : "";
  bool changed = direction != estimate.direction || strcmp(name,estimate.name);
  if (changed) {
    cancel_estimate();
    snprintf(estimate.name,sizeof estimate.name,"%s",name);
    estimate.direction = direction;
    estimate.next = 0;
    estimate.text[0] = 0;
  }
  if (estimate.deadline && now >= estimate.deadline) {
    cancel_estimate();
    estimate.text[0] = 0;
    changed = true;
  }
  if (estimate.fd >= 0 && (events & (POLLERR|POLLNVAL))) cancel_estimate();
  else if (estimate.fd >= 0 && events) read_estimate();
  if (estimate.child > 0 && estimate.fd < 0) {
    int status;
    pid_t child = waitpid(estimate.child,&status,WNOHANG);
    if (child > 0 || (child < 0 && errno == ECHILD)) {
      if (estimate.deadline && child > 0 && WIFEXITED(status) && !WEXITSTATUS(status)) decode_estimate();
      else estimate.text[0] = 0;
      estimate.deadline = 0;
      estimate.child = 0;
      changed = true;
    }
  }
  if (direction && estimate.child <= 0 && now >= estimate.next) {
    start_estimate(now);
    changed = true;
  }
  return visible && changed;
}
