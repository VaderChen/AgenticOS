#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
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

static void forward(int client, int port) {
  struct pollfd fds[] = {{client, POLLIN, 0}, {port, POLLIN, 0}};
  unsigned char block[8192];
  size_t bytes[2] = {0, 0};
  int negotiated = 0;
  for (;;) {
    int ready = poll(fds, 2, 60000);
    if (ready < 0 && errno == EINTR)
      continue;
    if (ready <= 0)
      break;
    for (size_t i = 0; i < 2; ++i) {
      if (!fds[i].revents)
        continue;
      if (i == 0 && !negotiated) {
        if (handshake(client, port, &negotiated))
          return;
        continue;
      }
      ssize_t n = read(fds[i].fd, block, sizeof block);
      if (n < 0 && errno == EINTR)
        continue;
      if (n <= 0 || transfer(fds[1 - i].fd, block, (size_t)n, 1))
        return;
      if (bytes[i] < 4096 && bytes[i] + (size_t)n >= 4096)
        printf("VTEST_TRAFFIC direction=%s bytes>=%d\n",
               i ? "host-to-guest" : "guest-to-host", 4096);
      bytes[i] += (size_t)n;
    }
  }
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
