#define _POSIX_C_SOURCE 200809L
#include "hardware-status.h"
#include <dirent.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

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

void linux_battery_sample(uint64_t now, char *level, size_t cap, char *status, size_t status_cap) {
  static int battery = -1;
  static uint64_t rescan_at;
  *level = 0;
  if (status) *status = 0;
  if (battery >= 0) {
    if (now < rescan_at && charge_level(battery,level,cap)) {
      if (status) attribute(battery, "status", status, status_cap);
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
        rescan_at = now + 10000;
        snprintf(level, cap, "%s", capacity);
        if (status) snprintf(status, status_cap, "%s", charging);
        if (has_status) break;
        continue;
      }
      if (status && battery < 0 && !*status && has_status)
        snprintf(status, status_cap, "%s", charging);
    }
    close(fd);
  }
  closedir(d);
}
