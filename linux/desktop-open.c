#define _GNU_SOURCE
#include "desktop-open.h"
#include "app-view.h"
#include "browser/client.h"
#include "clock-timer.h"
#include "color-meter.h"
#include "display-info.h"
#include "display-color.h"
#include "magnifier.h"
#include "files-view.h"
#include "media-view.h"
#include "notification-view.h"
#include "screenshot.h"
#include "screen-idle.h"
#include "shell-menu.h"
#include "surface.h"
#include "terminal.h"
#include "text-editor.h"
#include "windows.h"
#include <errno.h>
#include <inttypes.h>
#include <limits.h>
#include <pwd.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

static int listener = -1, connection = -1;
static uid_t owner;
static uint64_t deadline;
static size_t received;
static bool can_dispatch;
enum { PLAN_WAIT_MS = 2500, PLAN_CONTROL_REQUEST_MAX = 4200 };
static char request[PLAN_CONTROL_REQUEST_MAX+2];
static int plan_client = -1;
static unsigned plan_serial;
static uint64_t plan_until;

void desktop_open_start(void) {
  const uid_t euid = geteuid();
  const struct passwd *user = euid ? getpwuid(euid) : getpwnam("agenticos");
  if (!user || !user->pw_uid || listener >= 0) return;
  owner = user->pw_uid;
  struct sockaddr_un address = {.sun_family=AF_UNIX};
  int length = snprintf(address.sun_path+1,sizeof address.sun_path-1,
                        "agenticos-open-v1-%lu",(unsigned long)owner);
  if (length < 1 || (size_t)length >= sizeof address.sun_path-1) return;
  socklen_t size = (socklen_t)(offsetof(struct sockaddr_un,sun_path)+1+(size_t)length);
  int fd = socket(AF_UNIX,SOCK_STREAM|SOCK_NONBLOCK|SOCK_CLOEXEC,0);
  if (fd < 0) return;
  if (bind(fd,(struct sockaddr *)&address,size) || listen(fd,8)) {
    close(fd);
    return;
  }
  listener = fd;
}
void desktop_open_waiters(struct pollfd waiters[DESKTOP_OPEN_FDS]) {
  waiters[0] = (struct pollfd){connection < 0 ? listener : -1,POLLIN,0};
  waiters[1] = (struct pollfd){connection,POLLIN,0};
}
unsigned desktop_open_wait(uint64_t now,unsigned wait_ms) {
  uint64_t next = now+wait_ms;
  if (connection >= 0 && deadline < next) next = deadline;
  if (plan_client >= 0 && plan_until < next) next = plan_until;
  return next > now ? (unsigned)(next-now) : 0;
}
static void finish_client(int fd,const void *bytes,size_t length) {
  ssize_t sent;
  do sent = send(fd,bytes,length,MSG_NOSIGNAL); while (sent < 0 && errno == EINTR);
  close(fd);
}
static void detach_client(void) {
  connection = -1;
  explicit_bzero(request,received);
  received = 0;
}
static void send_reply(const void *bytes,size_t length) {
  finish_client(connection,bytes,length);
  detach_client();
}
static void reply(unsigned char status) { send_reply(&status,1); }
static void request_plan_control(uint64_t now) {
  if (plan_client >= 0) { reply('b'); return; }
  if (!++plan_serial) ++plan_serial;
  char payload[PLAN_CONTROL_REQUEST_MAX+48];
  request[received] = 0;
  int length = snprintf(payload,sizeof payload,"%u\t%" PRIu64 "\t%s",
                        plan_serial,linux_retention_ms()+PLAN_WAIT_MS,request+1);
  if (length < 0 || (size_t)length >= sizeof payload) { reply(4); return; }
  plan_client = connection;
  plan_until = now+PLAN_WAIT_MS;
  detach_client();
  send_frame(DESKTOP_PLAN_CONTROL_FRAME,payload);
  explicit_bzero(payload,(size_t)length);
}
void desktop_open_plan_result(const char *text) {
  if (plan_client < 0) return;
  char prefix[16];
  size_t size = (size_t)snprintf(prefix,sizeof prefix,"%u\t",plan_serial);
  if (strncmp(text,prefix,size)) return;
  const char *result = text+size;
  size_t length = strnlen(result,32);
  if (!length || length == 32) return;
  finish_client(plan_client,result,length);
  plan_client = -1;
}
unsigned char desktop_open_file(unsigned char action,const char *path) {
  if (*path != '/') return 4;
  switch (action) {
  case 'r': return files_open_target(path,true) ? 0 : 4;
  case 'f': return files_open_target(path,false) ? 0 : 4;
  case 'p': return files_open_preview(path) ? 0 : 4;
  case 't': return text_editor_open(path) ? 0 : 4;
  case 'd': return app_view_open_document(path) ? 0 : 4;
  case 'm':
    if (!media_view_available() && !media_view_can_install()) return 3;
    return media_view_open_file(path) ? 0 : 4;
  default: return 4;
  }
}
static unsigned char dispatch(void) {
  if (received == 1 && request[0] == 'C') { linux_open_panel(WIN_CALCULATOR); return 0; }
  if (received == 1 && request[0] == 'q') { color_meter_open(); return 0; }
  if (received == 1 && (request[0] == 'c' || request[0] == 'G')) {
    linux_open_panel(request[0] == 'c' ? WIN_CLIPBOARD_HISTORY : WIN_CHARACTERS);
    return 0;
  }
  const char *path = request+1;
  if (received < 2 || received == sizeof request ||
      memchr(path,0,received-1)) return 4;
  request[received] = 0;
  return request[0] == 'u' ? browser_open_url(path) : desktop_open_file(request[0],path);
}
void desktop_open_poll(const struct pollfd waiters[DESKTOP_OPEN_FDS],uint64_t now,bool available) {
  if (plan_client >= 0 && now >= plan_until) {
    finish_client(plan_client,"u",1);
    plan_client = -1;
  }
  if (connection < 0 && (waiters[0].revents & POLLIN)) {
    connection = accept4(listener,NULL,NULL,SOCK_NONBLOCK|SOCK_CLOEXEC);
    if (connection < 0) return;
    struct ucred user;
    socklen_t size = sizeof user;
    if (getsockopt(connection,SOL_SOCKET,SO_PEERCRED,&user,&size) ||
        size != sizeof user || user.uid != owner) {
      reply(4);
      return;
    }
    deadline = now+1500;
    can_dispatch = available;
  } else if (connection < 0 || (!waiters[1].revents && deadline > now)) return;
  if (deadline <= now) {
    reply(4);
    return;
  }
  can_dispatch = can_dispatch && available;
  /* 客端以關閉寫入端表示一筆完整要求。保留原始檔名字元。 */
  while (received < sizeof request) {
    ssize_t count = recv(connection,request+received,sizeof request-received,0);
    if (count < 0 && errno == EINTR) continue;
    if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return;
    if (count <= 0) {
      if (received > PATH_MAX && request[0] != 'P') { reply(4); return; }
      if (count == 0 && can_dispatch && received == 1 && request[0] == 'i') {
        char payload[640] = {0};
        size_t length = display_info_line(payload+1,sizeof payload-1);
        if (length) send_reply(payload,length+1);
        else reply(4);
      } else if (count == 0 && can_dispatch && received == 1 && request[0] == 'Q') {
        char payload[72] = {0};
        size_t length = color_meter_reading(payload+1,sizeof payload-1);
        if (length) send_reply(payload,length+1);
        else reply(4);
      } else if (count == 0 && can_dispatch && received == 1 && request[0] == 'w') {
        char payload[1+PATH_MAX] = {0};
        if (terminal_working_directory(payload+1,sizeof payload-1))
          send_reply(payload,strlen(payload+1)+2);
        else reply(4);
      } else if (count == 0 && can_dispatch && received == 1 && request[0] == 'T') {
        char payload[1+TERMINAL_TABS_REPLY] = {0};
        size_t length = terminal_tabs_status(payload+1,sizeof payload-1);
        if (length) send_reply(payload,length+1);
        else reply(4);
      } else if (count == 0 && can_dispatch && received == 1 && request[0] == 'n') {
        char payload[80] = {0};
        size_t length = notification_focus_line(payload+1,sizeof payload-1);
        if (length) send_reply(payload,length+1);
        else reply(4);
      } else if (count == 0 && can_dispatch && received > 1 && received < sizeof request &&
                 request[0] == 'z' && !memchr(request+1,0,received-1)) {
        char payload[1+CLOCK_TIMER_REPLY] = {0};
        request[received] = 0;
        size_t length = clock_timer_request(request+1,payload+1,sizeof payload-1);
        if (length) send_reply(payload,length+1);
        else reply(4);
      } else if (count == 0 && can_dispatch && received > 1 && received <= 7 &&
                 request[0] == 'Z' && !memchr(request+1,0,received-1)) {
        char payload[1+STOPWATCH_REPLY] = {0};
        request[received] = 0;
        size_t length = stopwatch_request(request+1,payload+1,sizeof payload-1);
        if (length) send_reply(payload,length+1);
        else reply(4);
      } else if (count == 0 && can_dispatch && received > 1 && received < sizeof request &&
                 request[0] == 'W' && !memchr(request+1,0,received-1)) {
        char payload[1+WINDOWS_REPLY_LIMIT] = {0};
        request[received] = 0;
        size_t length = windows_request(request+1,payload+1,sizeof payload-1);
        if (length) send_reply(payload,length+1);
        else reply(4);
      } else if (count == 0 && can_dispatch && received > 1 && received <= 1+PLAN_CONTROL_REQUEST_MAX &&
                 request[0] == 'P' && !memchr(request+1,0,received-1)) {
        request_plan_control(now);
      } else if (count == 0 && can_dispatch && received > 1 && received < sizeof request &&
                 request[0] == 'F' && !memchr(request+1,0,received-1)) {
        char payload[80] = {0};
        request[received] = 0;
        size_t length = display_color_request(request+1,payload+1,sizeof payload-1);
        if (length) send_reply(payload,length+1);
        else reply(4);
      } else if (count == 0 && can_dispatch && received > 1 && received < sizeof request &&
                 request[0] == 'J' && !memchr(request+1,0,received-1)) {
        char payload[48] = {0};
        request[received] = 0;
        size_t length = magnifier_request(request+1,payload+1,sizeof payload-1);
        if (length) send_reply(payload,length+1);
        else reply(4);
      } else if (count == 0 && can_dispatch && received && received < sizeof request && request[0] == 'e') {
        char payload[80] = {0};
        request[received] = 0;
        bool valid = received == 1 || (!memchr(request+1,0,received-1) && screen_idle_set_request(request+1));
        size_t length = valid ? screen_idle_line(payload+1,sizeof payload-1) : 0;
        if (length) send_reply(payload,length+1);
        else reply(4);
      } else if (count == 0 && can_dispatch && request[0] == 's' &&
                 received > 1 && !memchr(request+1,0,received-1)) {
        request[received] = 0;
        if (screenshot_request(request+1,connection)) detach_client();
        else reply(4);
      } else reply(count == 0 && can_dispatch ? dispatch() : 4);
      return;
    }
    received += (size_t)count;
  }
  reply(4);
}
