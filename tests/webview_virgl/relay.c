#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

enum { VTEST_CREATE_RENDERER = 8, VTEST_PROTOCOL_VERSION = 11 };

static int transfer(int fd, void *data, size_t remaining, int writing) {
  unsigned char *p = data;
  while (remaining) {
    ssize_t count = writing ? write(fd, p, remaining) : read(fd, p, remaining);
    if (count < 0 && errno == EINTR)
      continue;
    if (count <= 0)
      return -1;
    p += count;
    remaining -= (size_t)count;
  }
  return 0;
}

/* 只有 v0 使用位元組串流傳回所有資源。跨核心的 virtio 通道無法傳遞 SCM_RIGHTS。
 */
static int handshake(int client, int port, int *negotiated) {
  uint32_t header[2], data[256];
  if (transfer(client, header, sizeof header, 0) || header[0] > 256)
    return -1;
  size_t len = header[1] == VTEST_CREATE_RENDERER ? header[0] : header[0] * 4u;
  if (transfer(client, data, len, 0))
    return -1;
  if (header[1] == VTEST_PROTOCOL_VERSION) {
    if (len != sizeof(uint32_t))
      return -1;
    printf("VTEST_NEGOTIATE offered=%u selected=0\n", data[0]);
    data[0] = 0;
    *negotiated = 1;
  }
  return transfer(port, header, sizeof header, 1) ||
                 transfer(port, data, len, 1)
             ? -1
             : 0;
}

static bool negotiate(int client, int port) {
  struct pollfd fds[] = {{client, POLLIN, 0}, {port, POLLIN, 0}};
  unsigned char block[8192];
  int negotiated = 0;
  while (!negotiated) {
    int ready = poll(fds, 2, -1);
    if (ready < 0 && errno == EINTR)
      continue;
    if (ready < 0 || (fds[0].revents && handshake(client, port, &negotiated)))
      return false;
    if (fds[1].revents) {
      ssize_t n = read(port, block, sizeof block);
      if (n < 0 && errno == EINTR) continue;
      if (n <= 0 || transfer(client, block, (size_t)n, 1)) return false;
    }
  }
  return true;
}

static bool nonblocking(int fd) {
  int flags = fcntl(fd, F_GETFL);
  return flags >= 0 && !fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}

static bool would_retry(void) {
  return errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK;
}

/* 各方向獨立緩衝。宿主正在回傳畫素時，客體仍可繼續交付命令，反之亦然。 */
static void relay_streams(int client, int port) {
  struct Pipe {
    uint8_t block[8192];
    size_t used, sent, total;
  } stream[2] = {0};
  struct pollfd fds[] = {{.fd = client}, {.fd = port}};
  if (!nonblocking(client) || !nonblocking(port)) return;
  for (;;) {
    for (unsigned i = 0; i < 2; i++) {
      fds[i].events = (stream[i].used ? 0 : POLLIN) |
                      (stream[1 - i].used ? POLLOUT : 0);
    }
    if (poll(fds, 2, -1) < 0) {
      if (errno == EINTR) continue;
      return;
    }
    for (unsigned i = 0; i < 2; i++) {
      if (fds[i].revents & (POLLERR | POLLNVAL)) return;
      struct Pipe *out = &stream[1 - i];
      if ((fds[i].revents & POLLOUT) && out->used) {
        ssize_t n = write(fds[i].fd, out->block + out->sent, out->used - out->sent);
        if (n <= 0) {
          if (n == 0 || !would_retry()) return;
        } else if ((out->sent += (size_t)n) == out->used) {
          out->used = out->sent = 0;
        }
      }
      struct Pipe *in = &stream[i];
      if ((fds[i].revents & (POLLIN | POLLHUP)) && !in->used) {
        ssize_t n = read(fds[i].fd, in->block, sizeof in->block);
        if (n <= 0) {
          if (n == 0 || !would_retry()) return;
        } else {
          in->used = (size_t)n;
          if (in->total < 4096) {
            in->total += in->used;
            if (in->total >= 4096)
              printf("VTEST_TRAFFIC direction=%s bytes>=4096\n",
                     i ? "host-to-guest" : "guest-to-host");
          }
        }
      } else if ((fds[i].revents & POLLHUP) && out->used) {
        return;
      }
    }
  }
}

static void forward(int client, int port) {
  if (negotiate(client, port)) relay_streams(client, port);
}

int main(int argc, char **argv) {
  if (argc < 3 || !getuid())
    return 2;
  struct sockaddr_un address = {.sun_family = AF_UNIX};
  if (strlen(argv[1]) >= sizeof address.sun_path)
    return 2;
  strcpy(address.sun_path, argv[1]);
  int listener = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
  if (listener < 0 ||
      bind(listener, (struct sockaddr *)&address, sizeof address) ||
      listen(listener, argc - 2))
    return 3;
  signal(SIGCHLD, SIG_IGN);
  signal(SIGPIPE, SIG_IGN);
  setvbuf(stdout, NULL, _IONBF, 0);
  for (int slot = 2; slot < argc;) {
    int client = accept(listener, NULL, NULL);
    if (client < 0 && errno == EINTR)
      continue;
    if (client < 0)
      return 4;
    struct ucred peer;
    socklen_t length = sizeof peer;
    if (getsockopt(client, SOL_SOCKET, SO_PEERCRED, &peer, &length) ||
        peer.uid != getuid()) {
      close(client);
      continue;
    }
    printf("VTEST_OPEN port=%d pid=%ld uid=%ld\n", slot - 1, (long)peer.pid,
           (long)peer.uid);
    pid_t child = fork();
    if (child < 0)
      return 5;
    if (!child) {
      close(listener);
      int port = open(argv[slot], O_RDWR | O_CLOEXEC);
      if (port < 0)
        _exit(6);
      forward(client, port);
      _exit(0);
    }
    close(client);
    ++slot;
  }
  close(listener);
  return 0;
}
