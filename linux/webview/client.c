#define _GNU_SOURCE
#include "client.h"
#include "../../kernel/system.h"
#include "../surface.h"
#include "protocol.h"
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <unistd.h>
static int channel = -1;
static pid_t child = -1;
static uint32_t *front, *back, *packed;
static struct WebPacket header;
static size_t offset;
static unsigned frame_width, frame_height, desired_width, desired_height;
static bool failed;
static bool ready, attached;
static uint64_t next_warm;
static bool prewarm_enabled, defer_prewarm;
void webview_desktop_ready(void) {
  prewarm_enabled = access("/etc/agenticos/webview-prewarm", F_OK) == 0;
}
static char document[WEB_MAX_DOCUMENT + 1], javascript[WEB_MAX_DOCUMENT + 1],
    language[16];
static uint64_t opened;
static void disconnect(void) {
  if (channel >= 0) {
    close(channel);
    channel = -1;
  }
  if (child > 0) {
    if (waitpid(child, NULL, WNOHANG) == 0) {
      kill(child, SIGKILL);
      while (waitpid(child, NULL, 0) < 0 && errno == EINTR) {
      }
    }
    child = -1;
  }
  free(back);
  back = NULL;
  free(packed);
  packed = NULL;
  offset = 0;
  ready = false;
}
void webview_close(void) {
  disconnect();
  free(front);
  front = NULL;
  frame_width = frame_height = 0;
  failed = attached = false;
  next_warm = hal.millis() + 2000;
  opened = 0;
}
void webview_defer_prewarm(bool defer) {
  defer_prewarm=defer;
  if(defer && !attached && channel>=0) webview_close();
}
bool webview_failed(void) { return failed; }
bool webview_ready(void) { return ready; }
int webview_descriptor(void) { return channel; }
static void failure(void) {
  disconnect();
  failed = true;
  next_warm = hal.millis() + 60000;
  desktop_invalidate();
}
static bool write_bytes(const void *data, size_t size) {
  const uint8_t *p = data;
  while (size) {
    ssize_t n = send(channel, p, size, MSG_NOSIGNAL);
    if (n < 0 && errno == EINTR)
      continue;
    if (n <= 0) {
      failure();
      return false;
    }
    p += n;
    size -= n;
  }
  return true;
}
static bool command(unsigned kind, unsigned x, unsigned y, const char *data) {
  if (channel < 0 || !ready)
    return false;
  size_t bytes = data ? strlen(data) : 0;
  if (bytes > WEB_MAX_DOCUMENT)
    return false;
  struct WebPacket p = {kind, x, y, (unsigned)bytes};
  return write_bytes(&p, sizeof p) && (!bytes || write_bytes(data, bytes));
}
static void run(int socket) {
  if (prctl(PR_SET_PDEATHSIG, SIGTERM) || getppid() == 1 ||
      dup2(socket, 0) < 0 || dup2(socket, 1) < 0)
    _exit(126);
  if (socket > 2)
    close(socket);
  if (!geteuid()) {
    struct group *render = getgrnam("render");
    gid_t group = render ? render->gr_gid : 65534;
    if (setgroups(1, &group) || setgid(65534) || setuid(65534))
      _exit(126);
  }
  if (prctl(PR_SET_PDEATHSIG, SIGTERM) || getppid() == 1 ||
      prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0))
    _exit(126);
  char *const args[] = {"agenticos-webview-launch", NULL};
  char *const env[] = {"PATH=/usr/local/bin:/usr/bin:/bin", "LC_ALL=C.UTF-8",
                       NULL};
  execve("/usr/local/libexec/agenticos-webview-launch", args, env);
  perror("啟動 WebView");
  _exit(127);
}
static bool launch(void) {
  int s[2];
  if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, s)) {
    failed = true;
    return false;
  }
  child = fork();
  if (!child) {
    close(s[0]);
    run(s[1]);
  }
  close(s[1]);
  channel = s[0];
  struct timeval timeout = {.tv_usec = 300000};
  setsockopt(channel, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof timeout);
  if (child < 0) {
    failure();
    return false;
  }
  opened = hal.millis();
  failed = false;
  return true;
}
static bool load_page(void) {
  return command(WEB_LANG, 0, 0, language) &&
         command(WEB_SCRIPT, 0, 0, javascript) &&
         command(WEB_LOAD, desired_width, desired_height, document);
}
bool webview_open(const char *html, const char *script, const char *locale,
                  unsigned w, unsigned h) {
  if (!web_size(w, h))
    return false;
  if (attached)
    webview_close();
  attached = true;
  if (channel < 0 && !launch())
    return false;
  desired_width = w;
  desired_height = h;
  snprintf(document, sizeof document, "%s", html);
  snprintf(javascript, sizeof javascript, "%s", script);
  snprintf(language, sizeof language, "%s", locale);
  if (ready)
    opened = hal.millis();
  return !ready || load_page();
}
void webview_resize(unsigned w, unsigned h) {
  if (web_size(w, h) && (w != desired_width || h != desired_height)) {
    desired_width = w;
    desired_height = h;
    command(WEB_RESIZE, w, h, NULL);
  }
}
void webview_tap(unsigned x, unsigned y) { command(WEB_TAP, x, y, NULL); }
void webview_key(unsigned code, unsigned symbol, bool down) {
  command(down ? WEB_KEY_DOWN : WEB_KEY_UP, code, symbol, NULL);
}
const uint32_t *webview_pixels(unsigned *w, unsigned *h) {
  *w = frame_width;
  *h = frame_height;
  return front;
}
void webview_poll(void) {
  if (channel < 0) {
    if (!prewarm_enabled || defer_prewarm || attached)
      return;
    uint64_t t = hal.millis();
    if (t < next_warm)
      return;
    next_warm = t + 60000;
    if (access("/var/lib/agenticos-dev/webview-vm/start", X_OK) ||
        memory_pages(true) < (1024u * 1024u / 4u) || !launch())
      return;
  }
  if ((!ready || (attached && !front)) && hal.millis() - opened > 600000) {
    failure();
    return;
  }
  for (unsigned i = 0; i < 24; i++) {
    bool reading_header = offset < sizeof header;
    size_t have = reading_header ? offset : offset - sizeof header;
    uint8_t *dest =
        reading_header
            ? (uint8_t *)&header
            : (uint8_t *)((header.type & WEB_RLE_FLAG) ? packed : back);
    size_t need = reading_header ? sizeof header : header.bytes;
    ssize_t n = recv(channel, dest + have, need - have, MSG_DONTWAIT);
    if (n < 0 && errno == EINTR)
      continue;
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
      return;
    if (n <= 0) {
      failure();
      return;
    }
    offset += (size_t)n;
    if (reading_header && offset == sizeof header) {
      if (header.type == WEB_READY && !header.bytes && !ready) {
        offset = 0;
        ready = true;
        opened = hal.millis();
        unsigned features = header.x & (WEB_RLE_SUPPORT | WEB_DIRECT_LOAD);
        if (features && !command(WEB_FEATURES, features,
                                 (features & WEB_DIRECT_LOAD) && !attached, NULL))
          return;
        if (attached && !load_page())
          return;
        continue;
      }
      if (!web_valid_frame(&header)) {
        failure();
        return;
      }
      uint32_t *next = realloc(back, header.x * header.y * 4);
      if (!next) {
        failure();
        return;
      }
      back = next;
      if (header.type & WEB_RLE_FLAG) {
        next = realloc(packed, header.bytes);
        if (!next) {
          failure();
          return;
        }
        packed = next;
      }
    } else if (!reading_header && offset == sizeof header + header.bytes) {
      if ((header.type & WEB_RLE_FLAG) &&
          !web_unpack_runs(back, header.x * header.y, packed,
                           header.bytes / 4)) {
        failure();
        return;
      }
      uint32_t *old = front;
      front = back;
      back = old;
      frame_width = header.x;
      frame_height = header.y;
      offset = 0;
      if (!command(WEB_ACK, 0, 0, NULL))
        return;
      desktop_invalidate();
      return;
    }
  }
}
