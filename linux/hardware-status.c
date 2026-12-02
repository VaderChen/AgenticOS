#define _POSIX_C_SOURCE 200809L
#include "hardware-status.h"
#include <dirent.h>
#include <net/if.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
static int line(const char *path, char *out, size_t cap) {
  FILE *f = fopen(path, "r");
  if (!f)
    return 0;
  char *s = fgets(out, (int)cap, f);
  fclose(f);
  if (!s)
    return 0;
  out[strcspn(out, "\r\n")] = 0;
  return *out != 0;
}
void linux_battery_sample(char *level, size_t cap, char *status, size_t status_cap) {
  *level = 0;
  if (status) *status = 0;
  DIR *d = opendir("/sys/class/power_supply");
  if (!d)
    return;
  struct dirent *entry;
  while ((entry = readdir(d))) {
    if (entry->d_name[0] == '.') continue;
    char path[512], value[40];
    snprintf(path, sizeof path, "/sys/class/power_supply/%s/type",
             entry->d_name);
    if (!line(path, value, sizeof value) || strcmp(value, "Battery"))
      continue;
    snprintf(path, sizeof path, "/sys/class/power_supply/%s/scope",
             entry->d_name);
    if (line(path, value, sizeof value) && !strcmp(value, "Device"))
      continue;
    snprintf(path, sizeof path, "/sys/class/power_supply/%s/capacity", entry->d_name);
    int found = line(path, level, cap);
    if (status && (found || !*status)) {
      if (found) *status = 0;
      snprintf(path, sizeof path, "/sys/class/power_supply/%s/status", entry->d_name);
      line(path, status, status_cap);
    }
    if (found) break;
  }
  closedir(d);
}
