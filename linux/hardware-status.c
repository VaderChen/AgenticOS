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
void linux_wireless_interface(char *out, size_t cap) {
  *out = 0;
  if (line("/run/agenticos-wifi/interface", out, cap) && if_nametoindex(out))
    return;
  *out = 0;
  DIR *d = opendir("/sys/class/net");
  if (!d)
    return;
  struct dirent *entry;
  while ((entry = readdir(d))) {
    char path[512];
    snprintf(path, sizeof path, "/sys/class/net/%s/wireless", entry->d_name);
    if (!access(path, F_OK)) {
      snprintf(out, cap, "%s", entry->d_name);
      break;
    }
    snprintf(path, sizeof path, "/sys/class/net/%s/phy80211", entry->d_name);
    if (!access(path, F_OK)) {
      snprintf(out, cap, "%s", entry->d_name);
      break;
    }
  }
  closedir(d);
}
void linux_battery_value(const char *attribute, char *out, size_t cap) {
  *out = 0;
  DIR *d = opendir("/sys/class/power_supply");
  if (!d)
    return;
  struct dirent *entry;
  while ((entry = readdir(d))) {
    char path[512], value[40];
    snprintf(path, sizeof path, "/sys/class/power_supply/%s/type",
             entry->d_name);
    if (!line(path, value, sizeof value) || strcmp(value, "Battery"))
      continue;
    snprintf(path, sizeof path, "/sys/class/power_supply/%s/scope",
             entry->d_name);
    if (line(path, value, sizeof value) && !strcmp(value, "Device"))
      continue;
    snprintf(path, sizeof path, "/sys/class/power_supply/%s/%s", entry->d_name,
             attribute);
    if (line(path, out, cap))
      break;
  }
  closedir(d);
}
