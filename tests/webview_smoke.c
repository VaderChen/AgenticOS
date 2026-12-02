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

static uint64_t monotonic_ms(void) {
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  return (uint64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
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

#include "webview_shader_capture.h"
#include "webview_shader_scene.h"

static int send_packet(int fd, unsigned type, unsigned x, unsigned y,
                       const char *body) {
  struct WebPacket p = {type, x, y, body ? (unsigned)strlen(body) : 0};
  return transfer(fd, &p, sizeof p, 1) &&
         (!p.bytes || transfer(fd, (void *)body, p.bytes, 1));
}

static int verify(int fd, int train, int theme) {
  const uint64_t start = monotonic_ms();
  uint64_t tap_at = 0;
  struct WebPacket p;
  int clicked = 0;
  if (!transfer(fd, &p, sizeof p, 0) || p.type != WEB_READY || p.bytes)
    return 0;
  printf("WebKit 已就緒，耗時 %llu ms\n", (unsigned long long)(monotonic_ms() - start));
  unsigned features = p.x & (WEB_RLE_SUPPORT | WEB_DIRECT_LOAD);
  if (features && !send_packet(fd, WEB_FEATURES, features, 0, NULL))
    return 0;
  const unsigned width = train ? 480 : 320, height = train ? 280 : 200;
  const unsigned sample_x = train ? 72 : width / 2, sample_y = train ? 184 : height / 2;
  const char *tap_script = "const b=document.querySelector('button');"
      "b.onclick=()=>{b.style.background='#174ca2'};b.style.background='#339966'";
  const char *theme_script =
      "const b=document.querySelector('button'),p=document.querySelector('progress');"
      "const s=getComputedStyle(p),button=getComputedStyle(b);"
      "const card=document.querySelector('article'),d=card.querySelector('details'),summary=d.firstElementChild;"
      "const box=card.getBoundingClientRect(),r=summary.getBoundingClientRect();"
      "const inset=box.right-r.right;summary.click();const expanded=d.open;summary.click();"
      "const cardOK=getComputedStyle(card).borderRadius==='8px'&&inset>=12&&inset<=14&&expanded&&!d.open;"
      "const ok=cardOK&&s.animationName==='aos-wait'&&s.width==='20px'&&"
      "button.borderRadius==='8px'&&button.backgroundColor==='rgb(9, 101, 206)';"
      "p.value=.5;const complete=getComputedStyle(p).animationName!=='aos-wait';"
      "b.onclick=()=>{b.style.background='#174ca2'};"
      "b.style.background=ok&&complete?'#339966':'#ff0000';";
  const char *theme_page = "<!doctype html><meta charset=utf-8><style>"
      "body{margin:0}button{width:100vw;height:100vh}progress{position:absolute}"
      "</style><progress aria-label='載入中'></progress><button class=aos-primary></button>"
      "<article class=aos-card><h2>網路</h2><details><summary>詳細內容</summary>IPv6</details></article>"
      "<script src='/app.js'></script>";
  if (!send_packet(fd, WEB_LANG, 0, 0, "zh-TW") ||
      !send_packet(fd, WEB_SCRIPT, 0, 0,
                   train ? shader_script : theme ? theme_script : tap_script) ||
      !send_packet(fd, WEB_LOAD, width, height, train ? shader_scene : theme ? theme_page :
                   "<!doctype html><meta "
                   "charset=utf-8><style>html,body,button{width:100%;height:"
                   "100%;padding:0;margin:0;border:0}button{background:#676767}"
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
    unsigned color = ok && sample_x < p.x && sample_y < p.y ? pixels[sample_y * p.x + sample_x] & 0xffffff : 0;
    free(pixels);
    if (!ok || !send_packet(fd, WEB_ACK, 0, 0, NULL))
      return 0;
    if (theme && color == 0xff0000) {
      fprintf(stderr, "WebView 系統樣式未套用到控制項或等待動畫。\n");
      return 0;
    }
    uint64_t frame_at = monotonic_ms();
    printf("%s 取樣像素 #%06x，畫格 %u 位元組，耗時 %llu ms\n",
           (p.type & ~WEB_RLE_FLAG) == WEB_FRAME_DMA ? "DMA-BUF" : "SHM", color,
           p.bytes, (unsigned long long)(frame_at - start));
    if (!clicked && color == (train ? 0x21736a : 0x339966)) {
      clicked = 1;
      tap_at = monotonic_ms();
      printf("可操作首幀 %llu ms\n", (unsigned long long)(frame_at - start));
      if (!send_packet(fd, WEB_TAP, sample_x, sample_y, NULL))
        return 0;
    } else if (clicked && color == (train ? 0x6536c1 : 0x174ca2)) {
      printf("單次點擊到畫面更新 %llu ms\n", (unsigned long long)(frame_at - tap_at));
      return 1;
    }
  }
  return 0;
}

int main(int argc, char **argv) {
  int sockets[2];
  const char *output = NULL;
  int theme = argc > 2 && !strcmp(argv[1], "--theme");
  if (theme) { argc--; argv++; }
  if (argc > 3 && !strcmp(argv[1],"--train-cache")) {
    output = argv[2]; argc -= 2; argv += 2;
    if (socketpair(AF_UNIX,SOCK_STREAM,0,cache_channel)) return 2;
  }
  setbuf(stdout, NULL);
  signal(SIGPIPE, SIG_IGN);
  if (argc < 2 || socketpair(AF_UNIX, SOCK_STREAM, 0, sockets))
    return 2;
  pid_t child = fork();
  if (child < 0)
    return 2;
  if (!child) {
    if (output) {
      close(cache_channel[0]);
      if (dup2(cache_channel[1],8) < 0) _exit(126);
      if (cache_channel[1] != 8) close(cache_channel[1]);
    }
    close(sockets[0]);
    if (dup2(sockets[1], STDIN_FILENO) < 0 ||
        dup2(sockets[1], STDOUT_FILENO) < 0)
      _exit(126);
    close(sockets[1]);
    execvp(argv[1], argv + 1);
    _exit(127);
  }
  close(sockets[1]);
  if (output) close(cache_channel[1]);
  int ok = verify(sockets[0], output != NULL, theme);
  if (output) {
    if (ok) ok = capture_cache(cache_channel[0], output);
    close(cache_channel[0]);
  }
  close(sockets[0]);
  kill(child, SIGTERM);
  while (waitpid(child, NULL, 0) < 0 && errno == EINTR) {
  }
  return ok ? 0 : 1;
}
