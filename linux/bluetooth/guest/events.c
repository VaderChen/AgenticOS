#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
enum { LIMIT = 64 };
struct report {
  uint16_t type, code;
  int32_t value;
};
_Static_assert(sizeof(struct report) == 8, "事件協定");
struct input {
  int fd;
  dev_t id;
  unsigned char down[KEY_CNT];
};
static struct input inputs[LIMIT];
static int port = -1;
static void send_report(uint16_t type, uint16_t code, int32_t value) {
  struct report item = {type, code, value};
  if (port >= 0 && write(port, &item, sizeof item) != sizeof item) {
    close(port);
    port = -1;
  }
}
static void forget_input(struct input *d) {
  /* 裝置若在按鍵按住時離線，清掉其宿主端狀態。 */
  for (unsigned i = 0; i < KEY_CNT; ++i)
    if (d->down[i]) {
      d->down[i] = 0;
      int elsewhere = 0;
      for (int j = 0; j < LIMIT; ++j)
        if (inputs[j].fd >= 0 && inputs[j].down[i])
          elsewhere = 1;
      if (!elsewhere)
        send_report(EV_KEY, i, 0);
    }
  send_report(EV_SYN, SYN_REPORT, 0);
  close(d->fd);
  d->fd = -1;
}
static void refresh_inputs(void) {
  DIR *dir = opendir("/dev/input");
  if (!dir)
    return;
  struct dirent *ent;
  while ((ent = readdir(dir))) {
    if (strncmp(ent->d_name, "event", 5))
      continue;
    struct stat s;
    if (fstatat(dirfd(dir), ent->d_name, &s, AT_SYMLINK_NOFOLLOW) ||
        !S_ISCHR(s.st_mode))
      continue;
    int free_slot = -1, known = 0;
    for (int i = 0; i < LIMIT; ++i) {
      if (inputs[i].fd < 0)
        free_slot = i;
      else if (inputs[i].id == s.st_rdev)
        known = 1;
    }
    if (known || free_slot < 0)
      continue;
    int fd = openat(dirfd(dir), ent->d_name, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    struct input_id info = {0};
    if (fd < 0)
      continue;
    if (ioctl(fd, EVIOCGID, &info) < 0 || info.bustype != BUS_BLUETOOTH) {
      close(fd);
      continue;
    }
    inputs[free_slot] = (struct input){.fd = fd, .id = s.st_rdev};
  }
  closedir(dir);
}
static int64_t now_ms(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}
int main(int argc, char **argv) {
  if (argc != 2)
    return 2;
  for (int i = 0; i < LIMIT; ++i)
    inputs[i].fd = -1;
  int last_mode = -1, ready = 0, last_seq = -1;
  struct report command;
  size_t command_bytes = 0;
  int changes = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
  if (changes >= 0 &&
      inotify_add_watch(changes, "/run", IN_CREATE | IN_MOVED_TO) < 0) {
    close(changes);
    changes = -1;
  }
  int64_t next = 0;
  for (;;) {
    if (now_ms() >= next) {
      next = now_ms() + 500;
      refresh_inputs();
      if (port < 0) {
        port = open(argv[1], O_RDWR | O_CLOEXEC | O_NONBLOCK);
        ready = 0;
        last_seq = -1;
        command_bytes = 0;
      }
      if (port >= 0 && !ready && access("/run/bt-ready", F_OK) == 0) {
        send_report(0xffff, 1, 1);
        ready = port >= 0;
      }
      FILE *f = fopen("/run/bt-mode", "r");
      if (f) {
        int seq, mode;
        if (fscanf(f, "%d %d", &seq, &mode) == 2 && ready &&
            (seq != last_seq || mode != last_mode)) {
          send_report(0xffff, 3, mode);
          send_report(0xffff, 2, mode);
          if (port >= 0) {
            last_seq = seq;
            last_mode = mode;
          }
        }
        fclose(f);
      }
    }
    struct pollfd fds[LIMIT + 2];
    for (int i = 0; i < LIMIT; ++i)
      fds[i] = (struct pollfd){inputs[i].fd, POLLIN, 0};
    fds[LIMIT] = (struct pollfd){port, POLLIN, 0};
    fds[LIMIT + 1] = (struct pollfd){changes, POLLIN, 0};
    int delay = (int)(next - now_ms());
    if (poll(fds, LIMIT + 2, delay > 0 ? delay : 0) < 0) {
      if (errno == EINTR)
        continue;
      return 1;
    }
    if (fds[LIMIT + 1].revents & POLLIN) {
      char buf[4096];
      if (read(changes, buf, sizeof buf) > 0)
        next = 0;
    }
    if (port >= 0 && (fds[LIMIT].revents & POLLIN)) {
      ssize_t n = read(port, (char *)&command + command_bytes,
                       sizeof command - command_bytes);
      if (n > 0) {
        command_bytes += (size_t)n;
        if (command_bytes == sizeof command) {
          if (command.type == 0xffff && command.code == 4 && command.value == 1)
            kill(1, SIGUSR1);
          command_bytes = 0;
        }
      }
    }
    if (port >= 0 && fds[LIMIT].revents & (POLLHUP | POLLNVAL | POLLERR)) {
      close(port);
      port = -1;
    }
    for (int i = 0; i < LIMIT; ++i) {
      if (inputs[i].fd < 0 || !fds[i].revents)
        continue;
      if (fds[i].revents & POLLIN) {
        struct input_event e[32];
        ssize_t n = read(inputs[i].fd, e, sizeof e);
        if (n > 0) {
          for (size_t j = 0; j < (size_t)n / sizeof *e; ++j) {
            if (e[j].type == EV_KEY && e[j].code < KEY_CNT)
              inputs[i].down[e[j].code] = e[j].value != 0;
            if (e[j].type == EV_KEY || e[j].type == EV_REL ||
                e[j].type == EV_SYN)
              send_report(e[j].type, e[j].code, e[j].value);
          }
        }
      }
      if (fds[i].revents & (POLLHUP | POLLERR | POLLNVAL))
        forget_input(&inputs[i]);
    }
  }
}
