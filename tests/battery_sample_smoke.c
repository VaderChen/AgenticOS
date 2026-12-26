#define _POSIX_C_SOURCE 200809L
#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#endif
#undef NDEBUG
#include <assert.h>
#include <dirent.h>
#include <poll.h>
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
#include "../linux/monitor/hardware-status.c"
#undef opendir

static unsigned requests;
static const char *reply;
pid_t desktop_start_helper(const char *path, char *const args[], int *output, bool merge_errors) {
  assert(!strcmp(path,MONITOR_CLI_PATH) && !merge_errors);
  assert(!strcmp(args[1],"power") && !strcmp(args[2],"--estimate-ui") && !strcmp(args[3],"battery") && !args[4]);
  ++requests;
  int fds[2];
  assert(pipe(fds) == 0);
  pid_t child = fork();
  assert(child >= 0);
  if (!child) {
    close(fds[0]);
    if (!reply) for (;;) pause();
    assert(write(fds[1],reply,strlen(reply)) == (ssize_t)strlen(reply));
    close(fds[1]);
    _exit(0);
  }
  close(fds[1]);
  *output = fds[0];
  return child;
}

static void finish_estimate(uint64_t now, bool visible) {
  for (unsigned i = 0; i < 500 && linux_battery_estimate_pending(); ++i) {
    struct pollfd reader = {linux_battery_estimate_fd(),POLLIN,0};
    assert(poll(&reader,1,2) >= 0);
    linux_battery_estimate_poll(now,visible,reader.revents);
  }
  assert(!linux_battery_estimate_pending());
}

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
  bool loading;
  assert(!linux_battery_estimate_poll(0,false,0) && !requests);
  reply = "C\t1:07:12\n";
  assert(linux_battery_estimate_poll(0,true,0) && requests == 1);
  assert(!*linux_battery_estimate_text(&loading) && loading);
  finish_estimate(0,true);
  assert(!strcmp(linux_battery_estimate_text(&loading),"1:07:12") && !loading);
  put("battery/capacity", "26\n"); put("battery/status", "Discharging\n");
  sample(1000, "26", "Discharging"); assert(scans == 1);
  assert(!*linux_battery_estimate_text(&loading) && !loading);
  reply = "C\t1:07:12\n";
  assert(linux_battery_estimate_poll(1000,true,0) && requests == 2);
  finish_estimate(1000,true);
  assert(!*linux_battery_estimate_text(&loading) && !loading);
  reply = "D\t10:11:12\n";
  assert(!linux_battery_estimate_poll(12999,true,0) && requests == 2);
  assert(linux_battery_estimate_poll(13000,true,0) && requests == 3);
  finish_estimate(13000,true);
  assert(!strcmp(linux_battery_estimate_text(&loading),"10:11:12") && !loading);
  reply = NULL;
  assert(linux_battery_estimate_poll(25000,true,0) && requests == 4);
  assert(!linux_battery_estimate_poll(25001,false,0));
  finish_estimate(25001,false);
  assert(!*linux_battery_estimate_text(&loading) && !loading);
  assert(linux_battery_estimate_poll(26000,true,0) && requests == 5);
  assert(!*linux_battery_estimate_text(&loading) && loading);
  assert(linux_battery_estimate_poll(29000,true,0));
  finish_estimate(29000,true);
  assert(!*linux_battery_estimate_text(&loading) && !loading);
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
  assert(linux_battery_host("C:82"));
  sample(15000,"82","Charging");
  assert(!linux_battery_host("C:101") && !linux_battery_host("F:") && !linux_battery_host("U:0x2"));
  assert(!linux_battery_host("D:-1") && !linux_battery_host("C:0000") && !linux_battery_host("X:99"));
  sample(16000,"82","Charging");
  assert(linux_battery_host("F:100"));
  sample(17000,"100","Full");
  assert(linux_battery_host("D:100"));
  sample(18000,"100","Discharging");
  assert(linux_battery_host("U:0"));
  sample(19000,"0","Unknown");
  assert(linux_battery_host("unavailable"));
  sample(20000,"","");
  assert(!rmdir("mouse") && !rmdir("gauge") && !rmdir("battery") && !rmdir("absent") && !chdir("/") && !rmdir(dir));
  puts("電池切換、外接周邊排除、續航更新、隱藏取消與查詢逾時通過");
}
