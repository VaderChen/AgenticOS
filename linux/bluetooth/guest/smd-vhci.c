#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* SMD 將 HCI 指令/事件與 ACL 分開傳輸，兩條通道皆不含 H4 型別。 */
struct channel {
  int fd;
  uint8_t type;
  size_t used;
  unsigned char bytes[65540];
};
static int send_all(int fd, const unsigned char *p, size_t n) {
  while (n) {
    ssize_t w = write(fd, p, n);
    if (w < 0 && errno == EINTR)
      continue;
    if (w <= 0)
      return -1;
    n -= (size_t)w;
    p += w;
  }
  return 0;
}
static int controller_input(struct channel *c, int vhci) {
  unsigned header = c->type == 4 ? 2 : 4;
  c->bytes[0] = c->type;
  size_t capacity = sizeof c->bytes - 1;
  ssize_t r = read(c->fd, c->bytes + 1 + c->used, capacity - c->used);
  if (r <= 0)
    return r < 0 && errno == EINTR ? 0 : -1;
  c->used += (size_t)r;
  while (c->used >= header) {
    size_t body =
        c->type == 4 ? c->bytes[2] : c->bytes[3] | (unsigned)c->bytes[4] << 8;
    size_t size = header + body;
    if (size > capacity)
      return -1;
    if (c->used < size)
      break;
    /* VHCI 每次 write 正好一個 HCI 封包。 */
    ssize_t n;
    do
      n = write(vhci, c->bytes, size + 1);
    while (n < 0 && errno == EINTR);
    if (n != (ssize_t)size + 1)
      return -1;
    c->used -= size;
    memmove(c->bytes + 1, c->bytes + 1 + size, c->used);
  }
  return 0;
}
int main(int argc, char **argv) {
  if (argc != 3)
    return 2;
  static struct channel command = {.type = 4}, acl = {.type = 2};
  command.fd = open(argv[1], O_RDWR | O_CLOEXEC);
  acl.fd = open(argv[2], O_RDWR | O_CLOEXEC);
  int hci = open("/dev/vhci", O_RDWR | O_CLOEXEC);
  unsigned char create[] = {0xff, 0};
  if (command.fd < 0 || acl.fd < 0 || hci < 0 ||
      write(hci, create, sizeof create) != sizeof create) {
    perror("Pronto HCI");
    return 1;
  }
  struct pollfd events[] = {
      {hci, POLLIN, 0}, {command.fd, POLLIN, 0}, {acl.fd, POLLIN, 0}};
  static unsigned char data[65540];
  for (;;) {
    if (poll(events, 3, -1) < 0) {
      if (errno == EINTR)
        continue;
      break;
    }
    if (events[0].revents & POLLIN) {
      ssize_t n = read(hci, data, sizeof data);
      if (n <= 0)
        break;
      if (data[0] == 1 || data[0] == 2) {
        if (send_all(data[0] == 1 ? command.fd : acl.fd, data + 1,
                     (size_t)n - 1))
          break;
      }
    }
    if (events[1].revents & POLLIN && controller_input(&command, hci))
      break;
    if (events[2].revents & POLLIN && controller_input(&acl, hci))
      break;
    for (size_t i = 0; i < 3; ++i)
      if (events[i].revents & (POLLHUP | POLLERR | POLLNVAL))
        return 1;
  }
  perror("Pronto HCI");
  return 1;
}
