#define _GNU_SOURCE
#include "client.h"
#include "../icons.h"
#include "../surface.h"
#include "../webview/client.h"
#include "../windows.h"
#include "strings.h"
#include "tiles.h"
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <poll.h>
#include <pthread.h>
#include <pwd.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

/* 私有 RFB 3.8 連線，僅接受已啟動之本機程序在 socketpair 傳回的原色矩形。 */
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_t reader;
static int linkfd = -1;
static int update_fd = -1;
static pid_t child;
static uint64_t close_time, opened;
static bool closing, reopen;
static bool joined = true, failed, changed, shift;
static bool first_content;
static unsigned width, height;
static uint32_t *pixels;
static uint8_t incoming[16384];
static size_t input_start, input_end;
static void key_event(unsigned key, bool down);
int browser_update_fd(void) { return update_fd; }
/* 呼叫端持有 lock。同一批尚未顯示的更新只需喚醒桌面一次。 */
static void notify_display(void) {
  if (!changed && update_fd >= 0) {
    while (eventfd_write(update_fd, 1) < 0 && errno == EINTR) {}
  }
  changed = true;
}
static bool readall(void *ptr, size_t n) {
  char *s = ptr;
  while (n) {
    if (input_start == input_end) {
      ssize_t r = recv(linkfd, incoming, sizeof incoming, 0);
      if (r < 0 && errno == EINTR)
        continue;
      if (r <= 0)
        return false;
      input_start = 0;
      input_end = (size_t)r;
    }
    size_t take = input_end - input_start < n ? input_end - input_start : n;
    memcpy(s, incoming + input_start, take);
    s += take;
    n -= take;
    input_start += take;
  }
  return true;
}
static bool sendall(const void *buf, size_t n) {
  const char *p = buf;
  while (n) {
    ssize_t r = send(linkfd, p, n, MSG_NOSIGNAL);
    if (r < 0 && errno == EINTR)
      continue;
    if (r <= 0)
      return false;
    p += r;
    n -= r;
  }
  return true;
}
static unsigned be16(const unsigned char *p) {
  return ((unsigned)p[0] << 8) | p[1];
}
static unsigned be32(const unsigned char *p) {
  return (be16(p) << 16) | be16(p + 2);
}
static bool skip(unsigned n) {
  unsigned char buf[512];
  if (n > 1024 * 1024)
    return false;
  while (n) {
    unsigned part = n > sizeof buf ? sizeof buf : n;
    if (!readall(buf, part))
      return false;
    n -= part;
  }
  return true;
}
static bool session(void) {
  input_start = input_end = 0;
  unsigned char b[32];
  if (!readall(b, 12) || memcmp(b, "RFB 003.008\n", 12) || !sendall(b, 12) ||
      !readall(b, 1))
    return false;
  unsigned count = b[0];
  bool none = false;
  for (unsigned i = 0; i < count; i++) {
    if (!readall(b, 1))
      return false;
    if (b[0] == 1)
      none = true;
  }
  unsigned char one = 1;
  if (!none || !sendall(&one, 1) || !readall(b, 4) || be32(b) ||
      !sendall(&one, 1) || !readall(b, 24))
    return false;
  unsigned w = be16(b), h = be16(b + 2);
  if (!w || !h || w > 1920 || h > 1200 || !skip(be32(b + 20)))
    return false;
  unsigned char format[20] = {0, 0,   0, 0,   32, 24, 0, 1, 0, 255,
                              0, 255, 0, 255, 16, 8,  0, 0, 0, 0};
  unsigned char enc[12] = {2, 0, 0, 2, 0, 0, 0, 5, 0, 0, 0, 0},
                update[10] = {3, 0, 0, 0, 0, 0, w >> 8, w, h >> 8, h};
  if (!sendall(format, sizeof format) || !sendall(enc, sizeof enc) ||
      !sendall(update, sizeof update))
    return false;
  uint32_t *display = calloc((size_t)w * h, 4),
           *rectangle = malloc((size_t)w * h * 4);
  if (!rectangle || !display) {
    free(rectangle);
    free(display);
    return false;
  }
  pthread_mutex_lock(&lock);
  pixels = display;
  width = w;
  height = h;
  notify_display();
  pthread_mutex_unlock(&lock);
  while (readall(b, 1)) {
    if (b[0] == 2)
      continue;
    if (b[0] == 3) {
      if (!readall(b, 7) || !skip(be32(b + 3)))
        break;
      continue;
    }
    if (b[0] || !readall(b, 3))
      break;
    unsigned rects = be16(b + 1);
    if (rects > 8192)
      break;
    for (unsigned i = 0; i < rects; i++) {
      if (!readall(b, 12))
        goto stop;
      unsigned x = be16(b), y = be16(b + 2), rw = be16(b + 4), rh = be16(b + 6);
      if (x + rw > w || y + rh > h ||
          !rfb_rectangle(be32(b + 8), rectangle, rw, rh, readall))
        goto stop;
      pthread_mutex_lock(&lock);
      for (unsigned j = 0; j < rh; j++)
        memcpy(display + (y + j) * w + x, rectangle + (size_t)j * rw, rw * 4);
      pthread_mutex_unlock(&lock);
    }
    pthread_mutex_lock(&lock);
    if (!first_content) {
      uint32_t background = display[0] & 0xffffff;
      unsigned different = 0;
      for (unsigned y = 0; y < h && !first_content; y += 5)
        for (unsigned x = 0; x < w; x += 5)
          if ((display[(size_t)y * w + x] & 0xffffff) != background &&
              ++different >= 64) {
            first_content = true;
            break;
          }
    }
    notify_display();
    pthread_mutex_unlock(&lock);
    update[1] = 1;
    if (!sendall(update, sizeof update))
      break;
  }
stop:
  free(rectangle);
  return false;
}
static void *receive(void *unused) {
  (void)unused;
  session();
  pthread_mutex_lock(&lock);
  failed = true;
  notify_display();
  pthread_mutex_unlock(&lock);
  return NULL;
}
static void disconnect_display(void) {
  if (linkfd >= 0)
    shutdown(linkfd, SHUT_RDWR);
  if (!joined) {
    pthread_join(reader, NULL);
    joined = true;
  }
  if (update_fd >= 0) {
    close(update_fd);
    update_fd = -1;
  }
  if (linkfd >= 0) {
    close(linkfd);
    linkfd = -1;
  }
  free(pixels);
  pixels = NULL;
  width = height = 0;
  first_content = false;
  shift = false;
  failed = changed = false;
}
void browser_close(void) {
  webview_defer_prewarm(false);
  reopen = false;
  if (closing)
    return;
  if (child <= 0) {
    disconnect_display();
    return;
  }
  closing = true;
  close_time = hal.millis();
  pthread_mutex_lock(&lock);
  bool ready = first_content && !failed;
  pthread_mutex_unlock(&lock);
  if (!ready) {
    disconnect_display();
    return;
  }
  // 先讓 Chrome 關閉彈出視窗與主視窗，保持 RFB 可用直到設定磁碟寫完。
  key_event(0xff1b, true);
  key_event(0xff1b, false);
  key_event(0xffe3, true);
  key_event(0xffe1, true);
  key_event('W', true);
  key_event('W', false);
  key_event(0xffe1, false);
  key_event(0xffe3, false);
}
void browser_open(void) {
  webview_defer_prewarm(true);
  if (closing) {
    reopen = true;
    opened = hal.millis();
    return;
  }
  if (linkfd >= 0)
    return;
  opened = hal.millis();
  int s[2];
  if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, s)) {
    failed = true;
    return;
  }
  child = fork();
  if (!child) {
    close(s[0]);
    if (setsid() < 0 || dup2(s[1], 0) < 0 || dup2(s[1], 1) < 0)
      _exit(126);
    if (s[1] > 2)
      close(s[1]);
    const struct passwd *u =
        geteuid() ? getpwuid(geteuid()) : getpwnam("agenticos-browser");
    if (!u || !u->pw_uid)
      _exit(126);
    if (geteuid() == 0 && (initgroups(u->pw_name, u->pw_gid) ||
                           setgid(u->pw_gid) || setuid(u->pw_uid)))
      _exit(126);
    if (prctl(PR_SET_PDEATHSIG, SIGTERM) || getppid() == 1 || chdir(u->pw_dir))
      _exit(126);
    char home[512];
    snprintf(home, sizeof home, "HOME=%s", u->pw_dir);
    char *env[] = {home, "LANG=C.UTF-8", "PATH=/usr/local/bin:/usr/bin:/bin",
                   NULL};
    execle("/usr/local/libexec/agenticos-chrome", "agenticos-chrome",
           (char *)NULL, env);
    _exit(127);
  }
  close(s[1]);
  linkfd = s[0];
  failed = false;
  update_fd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
  struct timeval timeout = {.tv_sec = 1};
  setsockopt(linkfd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof timeout);
  if (child < 0 || pthread_create(&reader, NULL, receive, NULL)) {
    browser_close();
    failed = true;
    return;
  }
  joined = false;
}
void browser_poll(void) {
  if (closing) {
    if (waitpid(child, NULL, WNOHANG) == child) {
      disconnect_display();
      child = 0;
      closing = false;
      if (reopen) {
        reopen = false;
        browser_open();
      }
    } else {
      uint64_t age = hal.millis() - close_time;
      if (linkfd >= 0 && age > 45000)
        disconnect_display();
      if (age > 100000) {
        int sig = age > 110000 ? SIGKILL : SIGTERM;
        kill(-child, sig);
        kill(child, sig);
      }
    }
  }
  pthread_mutex_lock(&lock);
  bool repaint = changed;
  if (repaint && update_fd >= 0) {
    eventfd_t count;
    while (eventfd_read(update_fd, &count) < 0 && errno == EINTR) {}
  }
  changed = false;
  pthread_mutex_unlock(&lock);
  if (repaint)
    desktop_invalidate();
}
void browser_draw(int w, int h) {
  pthread_mutex_lock(&lock);
  if (closing)
    window_draw_loading(WIN_BROWSER, tr(T_browser_starting), opened, w);
  else if (pixels && first_content && !failed)
    linux_blit_rgb(0, 0, w, h - 38, pixels, width, height);
  else if (failed)
    label(20, 30, tr(T_browser_unavailable), DIM, 1, w - 15);
  else
    window_draw_loading(WIN_BROWSER, tr(width ? T_wait_first_frame : T_browser_starting),
                        opened, w);
  pthread_mutex_unlock(&lock);
  rect(0, h - 38, w, 38, 0xe9edf2);
  linux_icon(IC_BACK, 12, h - 30, 22, INK, 0);
  linux_icon(IC_RELOAD, 62, h - 30, 22, INK, 0);
  linux_icon(IC_LANGUAGE, 115, h - 30, 22, INK, 0);
  linux_icon(IC_KEYBOARD, w - 53, h - 32, 25, INK, 0);
}
static void key_event(unsigned key, bool down) {
  pthread_mutex_lock(&lock);
  bool ready = width && !failed;
  pthread_mutex_unlock(&lock);
  if (linkfd < 0 || !ready)
    return;
  unsigned char b[8] = {4, down, 0, 0, key >> 24, key >> 16, key >> 8, key};
  sendall(b, sizeof b);
}
void browser_enter(void) {
  key_event(0xff0d, true);
  key_event(0xff0d, false);
}
bool browser_tap(int x, int y, int w, int h) {
  if (closing)
    return false;
  pthread_mutex_lock(&lock);
  unsigned fw = width, fh = height;
  bool broken = failed;
  pthread_mutex_unlock(&lock);
  if (broken) {
    browser_close();
    browser_open();
    return false;
  }
  if (y >= h - 38) {
    if (x >= w - 70)
      return true;
    unsigned mod = x < 50                ? 0xffe9
                   : x >= 100 && x < 164 ? 0xffe3
                                         : 0,
             k = x < 50    ? 0xff51
                 : x < 100 ? 0xffc2
                           : 'l';
    if (x >= 164)
      return false;
    if (mod)
      key_event(mod, true);
    key_event(k, true);
    key_event(k, false);
    if (mod)
      key_event(mod, false);
    return k == 'l';
  }
  if (fw && fh && x >= 0 && y >= 0 && h > 38 && w > 0) {
    unsigned px = (unsigned)x * fw / w, py = (unsigned)y * fh / (h - 38);
    unsigned char b[6] = {5, 1, px >> 8, px, py >> 8, py};
    sendall(b, 6);
    b[1] = 0;
    sendall(b, 6);
  }
  return false;
}
bool browser_key(unsigned key, bool down) {
  if (closing)
    return true;
  static const char lower[] =
      "\0\0"
      "1234567890-=\0\0qwertyuiop[]\0\0asdfghjkl;'`\0\\zxcvbnm,./\0*\0 ";
  static const char upper[] =
      "\0\0!@#$%^&*()_+\0\0QWERTYUIOP{}\0\0ASDFGHJKL:\"~\0|ZXCVBNM<>?\0*\0 ";
  unsigned sym = 0;
  switch (key) {
  case 1:
    sym = 0xff1b;
    break;
  case 14:
    sym = 0xff08;
    break;
  case 15:
    sym = 0xff09;
    break;
  case 28:
  case 96:
    sym = 0xff0d;
    break;
  case 29:
  case 97:
    sym = 0xffe3;
    break;
  case 42:
  case 54:
    shift = down;
    sym = 0xffe1;
    break;
  case 56:
    sym = 0xffe9;
    break;
  case 103:
    sym = 0xff52;
    break;
  case 105:
    sym = 0xff51;
    break;
  case 106:
    sym = 0xff53;
    break;
  case 108:
    sym = 0xff54;
    break;
  default:
    if (key < sizeof lower - 1)
      sym = (unsigned char)(shift ? upper : lower)[key];
  }
  if (sym)
    key_event(sym, down);
  return true;
}
