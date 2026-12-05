#define _POSIX_C_SOURCE 200809L
#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#endif
#undef NDEBUG
#include <assert.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static unsigned scans;
static DIR *power_directory(const char *path) {
  assert(!strcmp(path, "/sys/class/power_supply"));
  ++scans;
  return opendir(".");
}
#define opendir power_directory
#include "../linux/hardware-status.c"
#undef opendir

static void put(const char *path, const char *value) {
  FILE *f = fopen(path, "w");
  assert(f && fputs(value, f) >= 0 && !fclose(f));
}
static void sample(uint64_t when, const char *capacity, const char *state) {
  char level[16], status[32];
  linux_battery_sample(when, level, sizeof level, status, sizeof status);
  assert(!strcmp(level, capacity) && !strcmp(status, state));
}
int main(void) {
  char dir[] = "/tmp/power-sample.XXXXXX";
  assert(mkdtemp(dir) && !chdir(dir));
  assert(!mkdir("mouse", 0700) && !mkdir("gauge", 0700) && !mkdir("battery", 0700));
  assert(!mkdir("absent",0700));
  put("absent/type","Battery\n"); put("absent/present","0\n");
  put("absent/capacity","97\n"); put("absent/status","Full\n");
  put("mouse/type", "Battery\n"); put("mouse/scope", "Device\n");
  put("mouse/status", "Full\n"); put("mouse/capacity", "100\n");
  put("gauge/type", "Battery\n"); put("gauge/capacity", "24\n");
  put("battery/type", "Battery\n"); put("battery/status", "Charging\n");
  put("battery/capacity", "25\n");
  sample(0, "25", "Charging");
  put("battery/capacity", "26\n"); put("battery/status", "Discharging\n");
  sample(1000, "26", "Discharging"); assert(scans == 1);
  put("battery/capacity","101\n");
  sample(2000, "24", ""); assert(scans == 2);
  put("battery/capacity", "27\n");
  sample(12000, "27", "Discharging"); assert(scans == 3);
  assert(!unlink("battery/capacity") && !unlink("gauge/capacity"));
  sample(13000, "", "Discharging");
  const char *files[] = {"mouse/type", "mouse/scope", "mouse/status", "mouse/capacity",
      "gauge/type", "battery/type", "battery/status", "absent/type", "absent/present", "absent/capacity", "absent/status"};
  for (size_t i=0; i<sizeof files/sizeof *files; ++i) assert(!unlink(files[i]));
  sample(14000, "", "");
  assert(!rmdir("mouse") && !rmdir("gauge") && !rmdir("battery") && !rmdir("absent") && !chdir("/") && !rmdir(dir));
  puts("電池切換、即時取樣、外接周邊排除與狀態回復通過");
}
