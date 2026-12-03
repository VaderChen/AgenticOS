/* 模擬客體在宿主暫時不收命令時，仍能讀取反方向的繪圖回覆。 */
#undef NDEBUG
#define main relay_main
#include "relay.c"
#undef main
#include <assert.h>
#include <pthread.h>
#include <sys/time.h>
#include <sys/wait.h>

static uint8_t source[512 * 1024], received[sizeof source];

static void *upload(void *context) {
  const int fd = *(int *)context;
  assert(!transfer(fd, source, sizeof source, 1));
  return NULL;
}

static void exercise(bool reverse) {
  int guest[2], host[2];
  assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, guest));
  assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, host));
  int source_fd = reverse ? host[0] : guest[0];
  int destination = reverse ? guest[0] : host[0];
  int congested = reverse ? guest[1] : host[1];
  int send_size = 4096;
  assert(!setsockopt(congested, SOL_SOCKET, SO_SNDBUF, &send_size, sizeof send_size));
  assert(!setsockopt(source_fd, SOL_SOCKET, SO_SNDBUF, &send_size, sizeof send_size));
  const struct timeval limit = {.tv_sec = 3};
  assert(!setsockopt(source_fd, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof limit));
  assert(!setsockopt(destination, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof limit));
  pid_t child = fork();
  assert(child >= 0);
  if (!child) {
    close(guest[0]);
    close(host[0]);
    forward(guest[1], host[1]);
    _exit(0);
  }
  close(guest[1]);
  close(host[1]);

  uint32_t request[] = {1, VTEST_PROTOCOL_VERSION, 4}, selected[3];
  assert(!transfer(guest[0], request, sizeof request, 1));
  assert(!transfer(host[0], selected, sizeof selected, 0));
  assert(selected[0] == 1 && selected[1] == VTEST_PROTOCOL_VERSION && selected[2] == 0);

  pthread_t sender;
  assert(!pthread_create(&sender, NULL, upload, &source_fd));
  struct pollfd waiting = {source_fd, POLLOUT, 0};
  for (unsigned i = 0; i < 300 && poll(&waiting, 1, 0) > 0; i++)
    usleep(1000);
  assert(poll(&waiting, 1, 0) == 0);
  const char response[] = "繪圖回覆";
  char reply[sizeof response];
  assert(write(destination, response, sizeof response) == sizeof response);
  assert(!transfer(source_fd, reply, sizeof reply, 0));
  assert(!memcmp(response, reply, sizeof reply));
  assert(!transfer(destination, received, sizeof received, 0));
  assert(!memcmp(source, received, sizeof source));
  assert(!pthread_join(sender, NULL));
  close(guest[0]);
  close(host[0]);
  int status;
  assert(waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status));
}

int main(void) {
  for (size_t i = 0; i < sizeof source; i++)
    source[i] = (uint8_t)(i ^ (i >> 9));
  signal(SIGPIPE, SIG_IGN);
  exercise(false);
  exercise(true);
  puts("VirGL 雙向背壓測試通過，兩個方向各 512 KiB 內容與回覆皆一致。");
}
