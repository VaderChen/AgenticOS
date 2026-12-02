#define _GNU_SOURCE
#include <assert.h>
#include <sys/socket.h>
#define main smd_guest_main
#include "../linux/bluetooth/guest/smd-vhci.c"
#undef main

static void split_packets(struct channel *c, const unsigned char *packet,
                          size_t size) {
  int stream[2], vhci[2];
  assert(socketpair(AF_UNIX, SOCK_STREAM, 0, stream) == 0);
  assert(socketpair(AF_UNIX, SOCK_DGRAM, 0, vhci) == 0);
  c->fd = stream[0];
  /* 分割標頭；一次收進第一包結尾與第二包，以確認 SMD 字元串流的封包邊界。 */
  assert(write(stream[1], packet, 1) == 1);
  assert(controller_input(c, vhci[0]) == 0);
  unsigned char result[64];
  assert(recv(vhci[1], result, sizeof result, MSG_DONTWAIT) < 0 &&
         (errno == EAGAIN || errno == EWOULDBLOCK));
  assert(send_all(stream[1], packet + 1, size - 1) == 0);
  assert(send_all(stream[1], packet, size) == 0);
  assert(controller_input(c, vhci[0]) == 0);
  for (int i = 0; i < 2; ++i) {
    assert(recv(vhci[1], result, sizeof result, MSG_DONTWAIT) ==
           (ssize_t)(size + 1));
    assert(result[0] == c->type && !memcmp(packet, result + 1, size));
  }
  assert(c->used == 0);
  close(stream[0]);
  close(stream[1]);
  close(vhci[0]);
  close(vhci[1]);
}
int main(void) {
  struct channel evt = {.type = 4}, acl = {.type = 2};
  const unsigned char cmd_complete[] = {0x0e, 4, 1, 3, 12, 0};
  const unsigned char data[] = {1, 0x20, 3, 0, 0x8d, 0, 3};
  split_packets(&evt, cmd_complete, sizeof cmd_complete);
  split_packets(&acl, data, sizeof data);
  puts("Pronto SMD 事件與 ACL 封包通過");
  return 0;
}
