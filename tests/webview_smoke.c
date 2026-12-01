#define _POSIX_C_SOURCE 200809L
#include "../linux/webview/protocol.h"
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static time_t elapsed(void) {
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  return now.tv_sec;
}

static int transfer(int fd, void *data, size_t bytes, int output) {
  unsigned char *next = data;
  while (bytes) {
    struct pollfd event = {fd, output ? POLLOUT : POLLIN, 0};
    int ready = poll(&event, 1, 600000);
    if (ready < 0 && errno == EINTR)
      continue;
    if (ready <= 0)
      return 0;
    ssize_t len = output ? write(fd, next, bytes) : read(fd, next, bytes);
    if (len < 0 && errno == EINTR)
      continue;
    if (len <= 0)
      return 0;
    next += len;
    bytes -= (size_t)len;
  }
  return 1;
}

static int send_packet(int fd, unsigned type, unsigned x, unsigned y,
                       const char *body) {
  struct WebPacket p = {type, x, y, body ? (unsigned)strlen(body) : 0};
  return transfer(fd, &p, sizeof p, 1) &&
         (!p.bytes || transfer(fd, (void *)body, p.bytes, 1));
}

static int verify(int fd) {
  const time_t start = elapsed();
  struct WebPacket p;
  int clicked = 0;
  if (!transfer(fd, &p, sizeof p, 0) || p.type != WEB_READY || p.bytes)
    return 0;
  printf("WebKit 已就緒，耗時 %lds\n", (long)(elapsed() - start));
  if ((p.x & WEB_RLE_SUPPORT) &&
      !send_packet(fd, WEB_FEATURES, WEB_RLE_SUPPORT, 0, NULL))
    return 0;
  if (!send_packet(fd, WEB_LANG, 0, 0, "zh-TW") ||
      !send_packet(fd, WEB_SCRIPT, 0, 0,
                   "document.querySelector('button').onclick=event=>event."
                   "target.style.background='#174ca2'") ||
      !send_packet(fd, WEB_LOAD, 320, 200,
                   "<!doctype html><meta "
                   "charset=utf-8><style>html,body,button{width:100%;height:"
                   "100%;padding:0;margin:0;border:0}button{background:#339966}"
                   "</style><button></button><script src='/app.js'></script>"))
    return 0;
  while (transfer(fd, &p, sizeof p, 0)) {
    if (!web_valid_frame(&p))
      return 0;
    uint32_t *pixels = malloc(p.x * p.y * 4), *runs = NULL;
    if (!pixels)
      return 0;
    int ok;
    if (p.type & WEB_RLE_FLAG) {
      runs = malloc(p.bytes);
      ok = runs && transfer(fd, runs, p.bytes, 0) &&
           web_unpack_runs(pixels, p.x * p.y, runs, p.bytes / 4);
      free(runs);
    } else
      ok = transfer(fd, pixels, p.bytes, 0);
    unsigned color = ok ? pixels[(p.y / 2) * p.x + p.x / 2] & 0xffffff : 0;
    free(pixels);
    if (!ok || !send_packet(fd, WEB_ACK, 0, 0, NULL))
      return 0;
    printf("%s 中心像素 #%06x，畫格 %u 位元組，耗時 %lds\n",
           (p.type & ~WEB_RLE_FLAG) == WEB_FRAME_DMA ? "DMA-BUF" : "SHM", color,
           p.bytes, (long)(elapsed() - start));
    if (!clicked && color == 0x339966) {
      clicked = 1;
      if (!send_packet(fd, WEB_TAP, p.x / 2, p.y / 2, NULL))
        return 0;
    } else if (clicked && color == 0x174ca2)
      return 1;
  }
  return 0;
}

int main(int argc, char **argv) {
  int sockets[2];
  setbuf(stdout, NULL);
  signal(SIGPIPE, SIG_IGN);
  if (argc < 2 || socketpair(AF_UNIX, SOCK_STREAM, 0, sockets))
    return 2;
  pid_t child = fork();
  if (child < 0)
    return 2;
  if (!child) {
    close(sockets[0]);
    if (dup2(sockets[1], STDIN_FILENO) < 0 ||
        dup2(sockets[1], STDOUT_FILENO) < 0)
      _exit(126);
    close(sockets[1]);
    execvp(argv[1], argv + 1);
    _exit(127);
  }
  close(sockets[1]);
  int ok = verify(sockets[0]);
  close(sockets[0]);
  kill(child, SIGTERM);
  while (waitpid(child, NULL, 0) < 0 && errno == EINTR) {
  }
  return ok ? 0 : 1;
}
