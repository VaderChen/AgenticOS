#pragma once
#include <errno.h>
#include <linux/netlink.h>
#include <stdbool.h>
#include <stddef.h>
#include <sys/socket.h>
#include <unistd.h>

static inline int linux_hotplug_open(void) {
  int fd = socket(AF_NETLINK,SOCK_DGRAM|SOCK_CLOEXEC|SOCK_NONBLOCK,NETLINK_KOBJECT_UEVENT);
  if (fd < 0) return -1;
  struct sockaddr_nl address = {.nl_family=AF_NETLINK,.nl_groups=1};
  if (!bind(fd,(const struct sockaddr *)&address,sizeof address)) return fd;
  close(fd);
  return -1;
}

static inline bool linux_hotplug_changed(int fd, bool (*matches)(const char *,size_t)) {
  bool changed = false;
  for (int attempt = 0; attempt < 32; ++attempt) {
    char message[4096];
    struct sockaddr_nl source = {0};
    socklen_t length = sizeof source;
    ssize_t bytes = recvfrom(fd,message,sizeof message,MSG_DONTWAIT|MSG_TRUNC,
                             (struct sockaddr *)&source,&length);
    if (bytes < 0 && errno == EINTR) continue;
    if (bytes < 0) return changed || errno == ENOBUFS;
    if (!bytes || length != sizeof source || source.nl_family != AF_NETLINK || source.nl_pid) continue;
    if ((size_t)bytes > sizeof message || matches(message,(size_t)bytes)) changed = true;
  }
  return changed;
}
