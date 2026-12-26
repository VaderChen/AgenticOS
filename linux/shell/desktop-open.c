#define _GNU_SOURCE
#include "desktop-open.h"
#include "desktop-design.h"
#include "../input/keyboard.h"
#include "../apps/app-view.h"
#include "../browser/client.h"
#include "../webview/client.h"
#include "../input/clipboard.h"
#include "../input/clipboard-view.h"
#include "../clock/clock-alarm.h"
#include "../clock/clock-timer.h"
#include "../display/color-meter.h"
#include "../display/display-info.h"
#include "../monitor/gpu-clients.h"
#include "../display/display-color.h"
#include "../display/display-motion.h"
#include "../input/mouse-settings.h"
#include "../input/touchpad-settings.h"
#include "../input/key-repeat.h"
#include "../input/keyboard-filters.h"
#include "../input/sticky-keys.h"
#include "../display/magnifier.h"
#include "../files/files-view.h"
#include "../files/files-wire.h"
#include "../apps/media-view.h"
#include "../media/protocol.h"
#include "../files/file-picker.h"
#include "../monitor/monitor-view.h"
#include "notification-view.h"
#include "../apps/print-view.h"
#include "../agent/reply-question.h"
#include "../sharing/remote-viewer.h"
#include "../display/screenshot.h"
#include "screen-idle.h"
#include "startup-apps.h"
#include "shell-menu.h"
#include "quick-launch.h"
#include "strings.h"
#include "../ui/surface.h"
#include "../wallpaper/wallpaper.h"
#include "../terminal/terminal.h"
#include "../ui/theme-runtime.h"
#include "../apps/text-editor.h"
#include "windows.h"
#include "../../kernel/system.h"
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <pwd.h>
#include <signal.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

static int listener = -1, connection = -1;
static uid_t owner;
static uint64_t deadline;
static size_t received;
static bool can_dispatch;
enum { PLAN_WAIT_MS = 2500, PLAN_CONTROL_REQUEST_MAX = 4200, CONTROL_RESPONSE_MAX = 8192 };
enum { REPLY_STEER_WAIT_MS = 15000, REPLY_STEER_PREFIX = 38 }; // Y、36 字元識別碼及定位字元。
enum { FILE_TABS_RESPONSE_LIMIT = FILE_TABS*(2*PATH_MAX+96)+64 };
static char request[TERMINAL_LAYOUT_LIMIT+2];
static int plan_client = -1;
static bool plan_starts_reply;
static unsigned plan_serial;
static uint64_t plan_until;
static int question_client = -1;
static char question_receipt[REPLY_QUESTION_ID_BYTES];
static uint64_t question_until;
static int steer_client = -1;
static unsigned steer_ticket;
static uint64_t steer_until;
static int schedule_client = -1;
static unsigned schedule_ticket;
static uint64_t schedule_until;
static struct AwakeClient { int fd; bool held; } awake_clients[DESKTOP_AWAKE_SLOTS];
static unsigned awake_count;
static struct ReplyFollower { int fd; pid_t child; } followers[DESKTOP_REPLY_FOLLOW_SLOTS];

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
  /* 客端已關閉寫入端。只等待完整斷線，避免讀取端持續收到 EOF。 */
  for (unsigned i = 0; i < DESKTOP_AWAKE_SLOTS; ++i)
    waiters[i+2] = (struct pollfd){awake_clients[i].held ? awake_clients[i].fd : -1,0,0};
  for (unsigned i = 0; i < DESKTOP_REPLY_FOLLOW_SLOTS; ++i)
    waiters[i+2+DESKTOP_AWAKE_SLOTS] = (struct pollfd){followers[i].child ? followers[i].fd : -1,0,0};
}
unsigned desktop_open_wait(uint64_t now,unsigned wait_ms) {
  uint64_t next = now+wait_ms;
  if (connection >= 0 && deadline < next) next = deadline;
  if (plan_client >= 0 && plan_until < next) next = plan_until;
  if (question_client >= 0 && question_until < next) next = question_until;
  if (steer_client >= 0 && steer_until < next) next = steer_until;
  if (schedule_client >= 0 && schedule_until < next) next = schedule_until;
  for (unsigned i = 0; i < DESKTOP_REPLY_FOLLOW_SLOTS; ++i)
    if (followers[i].child && now+1000 < next) next = now+1000;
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

static void request_reply_follow(void) {
  request[received] = 0;
  char *run = request+sizeof "Yfollow";
  char *thread = strchr(run,'\t');
  if (!thread || thread-run != 36) { reply(4); return; }
  *thread++ = 0;
  char *timeout = strchr(thread,'\t');
  if (!timeout || timeout-thread >= 24) { reply(4); return; }
  *timeout++ = 0;
  if (!*timeout || strlen(timeout) > 3 || timeout[strspn(timeout,"0123456789")]) { reply(4); return; }
  const char *home = getenv("HOME");
  char directory[PATH_MAX];
  if (!home || *home != '/') { reply(4); return; }
  int length = snprintf(directory,sizeof directory,"%s/.local/share/agenticos",home);
  if (length < 0 || (size_t)length >= sizeof directory) { reply(4); return; }
  char *args[11] = {"agenticos","--reply-follow",run,"--timeout",timeout,"--json","--data-dir",directory};
  if (*thread) { args[8] = "--thread"; args[9] = thread; }
  for (unsigned i = 0; i < DESKTOP_REPLY_FOLLOW_SLOTS; ++i) {
    struct ReplyFollower *follow = &followers[i];
    if (follow->child) continue;
    int flags = fcntl(connection,F_GETFL);
    if (flags < 0 || fcntl(connection,F_SETFL,flags & ~O_NONBLOCK)) { reply(4); return; }
    pid_t child = desktop_start_reply_follower(args,connection);
    if (child < 0) { reply(4); return; }
    *follow = (struct ReplyFollower){connection,child};
    detach_client();
    return;
  }
  reply('b');
}

static void poll_reply_followers(const struct pollfd *waiters,bool available) {
  for (unsigned i = 0; i < DESKTOP_REPLY_FOLLOW_SLOTS; ++i) {
    struct ReplyFollower *follow = &followers[i];
    if (!follow->child) continue;
    pid_t child = waitpid(follow->child,NULL,WNOHANG);
    if (child == follow->child || (child < 0 && errno == ECHILD)) {
      if (follow->fd >= 0) close(follow->fd);
      follow->child = 0;
    } else if (follow->fd >= 0 && (!available || (waiters[i].fd == follow->fd &&
              (waiters[i].revents & (POLLHUP|POLLERR|POLLNVAL))))) {
      shutdown(follow->fd,SHUT_RDWR);
      close(follow->fd);
      follow->fd = -1;
      kill(follow->child,SIGKILL);
    }
  }
}

static void release_awake_client(struct AwakeClient *client) {
  close(client->fd);
  client->held = false;
  --awake_count;
}
void desktop_open_awake_clear(void) {
  if (!awake_count) return;
  for (unsigned i = 0; i < DESKTOP_AWAKE_SLOTS; ++i)
    if (awake_clients[i].held) release_awake_client(&awake_clients[i]);
  screen_awake_holds(0);
}
static void hold_awake(void) {
  for (unsigned i = 0; i < DESKTOP_AWAKE_SLOTS; ++i) {
    struct AwakeClient *client = &awake_clients[i];
    if (client->held) continue;
    ssize_t sent;
    do sent = send(connection,"\0",1,MSG_NOSIGNAL); while (sent < 0 && errno == EINTR);
    if (sent != 1) { reply(4); return; }
    *client = (struct AwakeClient){connection,true};
    screen_awake_holds(++awake_count);
    detach_client();
    return;
  }
  reply(4);
}
static void request_clipboard_text(void) {
  char text[1+CLIPBOARD_CAPACITY] = {0};
  if (received == 2 && request[1] == 'r') {
    if (clipboard_paste(text+1)) send_reply(text,1+strlen(text+1));
    else reply('t');
  } else if (received > 2 && received < 2+CLIPBOARD_CAPACITY && request[1] == 'w' &&
             !memchr(request+2,0,received-2)) {
    request[received] = 0;
    clipboard_append(text+1,sizeof text-1,request+2);
    if (clipboard_copy(text+1)) reply(0);
    else reply('t');
  } else {
    reply(4);
  }
  explicit_bzero(text,sizeof text);
}
static void request_reply_question(uint64_t now) {
  if (received == 1) {
    char payload[REPLY_QUESTION_STATUS_BYTES];
    size_t length = reply_question_status(payload,sizeof payload);
    if (length) send_reply(payload,length);
    else reply(4);
    return;
  }
  if (received == 5 && !memcmp(request+1,"show",4)) {
    if (reply_question_reveal()) reply('s');
    else reply(reply_question_can_reveal() ? 'u' : 't');
    return;
  }
  if (question_client >= 0) { reply('b'); return; }
  request[received] = 0;
  unsigned char status = reply_question_cli_answer(request+1,question_receipt);
  if (status != 's') { reply(status); return; }
  question_client = connection;
  question_until = now+PLAN_WAIT_MS;
  detach_client();
}

void desktop_open_question_saved(const char *id) {
  if (question_client < 0 || strcmp(id,question_receipt)) return;
  finish_client(question_client,"s",1);
  question_client = -1;
}

bool desktop_open_steer_pending(void) { return steer_client >= 0; }

static void finish_steer(const char *status) {
  finish_client(steer_client,status,1);
  steer_client = -1;
  desktop_invalidate();
}

void desktop_open_steer_saved(const char *ticket) {
  if (!desktop_open_steer_pending()) return;
  char expected[16];
  snprintf(expected,sizeof expected,"%u",steer_ticket);
  if (!strcmp(ticket,expected)) finish_steer("s");
}

static void request_reply_steer(uint64_t now) {
  if (desktop_open_steer_pending()) { reply('b'); return; }
  request[REPLY_STEER_PREFIX-1] = request[received] = 0;
  if (!++steer_ticket) ++steer_ticket;
  steer_client = connection;
  steer_until = now+REPLY_STEER_WAIT_MS;
  unsigned char status = desktop_reply_steer_run(request+1,request+REPLY_STEER_PREFIX,steer_ticket);
  if (status != 's') { steer_client = -1; reply(status); return; }
  detach_client();
  desktop_invalidate();
}

bool desktop_open_reply_start_pending(void) { return plan_client >= 0 && plan_starts_reply; }

static void request_desktop_control(uint64_t now) {
  if (plan_client >= 0) { reply('b'); return; }
  request[received] = 0;
  const char *command=request+1;
  const bool followup=!strncmp(command,"followup-add\t",sizeof "followup-add\t"-1) ||
      !strncmp(command,"followup-cancel\t",sizeof "followup-cancel\t"-1) ||
      !strncmp(command,"followup-edit\t",sizeof "followup-edit\t"-1) ||
      !strncmp(command,"followup-move\t",sizeof "followup-move\t"-1);
  const bool current=!strcmp(command,"resume-current");
  const bool start=!strncmp(command,"start-reply\t",sizeof "start-reply\t"-1) ||
      !strncmp(command,"start-effort-reply\t",sizeof "start-effort-reply\t"-1) ||
      !strncmp(command,"start-schema-reply\t",sizeof "start-schema-reply\t"-1) ||
      !strncmp(command,"start-new-reply\t",sizeof "start-new-reply\t"-1) ||
      !strncmp(command,"start-fork-reply\t",sizeof "start-fork-reply\t"-1);
  const bool reply_control=!strncmp(command,"mcp\t",4) || current || start || !strncmp(command,"resume-reply\t",sizeof "resume-reply\t"-1) ||
      !strncmp(command,"park-reply\t",sizeof "park-reply\t"-1) ||
      !strncmp(command,"restore-reply\t",sizeof "restore-reply\t"-1) ||
      !strncmp(command,"rename-thread\t",sizeof "rename-thread\t"-1) ||
      !strncmp(command,"delete-thread\t",sizeof "delete-thread\t"-1) ||
      !strncmp(command,"archive-thread\t",sizeof "archive-thread\t"-1) ||
      !strncmp(command,"restore-thread\t",sizeof "restore-thread\t"-1) ||
      !strncmp(command,"fork-thread\t",sizeof "fork-thread\t"-1) ||
      !strncmp(command,"open-thread\t",sizeof "open-thread\t"-1) ||
      !strncmp(command,"auto-context-on\t",sizeof "auto-context-on\t"-1) ||
      !strncmp(command,"auto-context-off\t",sizeof "auto-context-off\t"-1) ||
      !strncmp(command,"compact-thread\t",sizeof "compact-thread\t"-1) ||
      !strncmp(command,"reset-thread-context\t",sizeof "reset-thread-context\t"-1);
  if (reply_control && desktop_reply_busy()) { reply('b'); return; }
  char selection[64];
  if (current) {
    if (!desktop_reply_selection(selection,sizeof selection)) { reply('t'); return; }
    command=selection;
  }
  if (!++plan_serial) ++plan_serial;
  char payload[PLAN_CONTROL_REQUEST_MAX+48];
  int length = snprintf(payload,sizeof payload,"%s%u\t%" PRIu64 "\t%s%s",followup ? "cli\t" : "",
                        plan_serial,linux_retention_ms()+PLAN_WAIT_MS,current ? "resume-reply\t" : "",command);
  if (length < 0 || (size_t)length >= sizeof payload) { reply(4); return; }
  plan_client = connection;
  plan_starts_reply = start;
  plan_until = now+PLAN_WAIT_MS;
  detach_client();
  send_frame(followup ? DESKTOP_REPLY_FOLLOWUP_FRAME : DESKTOP_PLAN_CONTROL_FRAME,payload);
  explicit_bzero(payload,(size_t)length);
}
void desktop_open_plan_result(const char *text) {
  if (plan_client < 0) return;
  char prefix[16];
  size_t size = (size_t)snprintf(prefix,sizeof prefix,"%u\t",plan_serial);
  if (strncmp(text,prefix,size)) return;
  const char *result = text+size;
  size_t length = strnlen(result,CONTROL_RESPONSE_MAX);
  if (!length || length == CONTROL_RESPONSE_MAX) return;
  finish_client(plan_client,result,length);
  plan_client = -1;
}
void desktop_open_schedule_response(unsigned ticket,bool saved) {
  if (schedule_client < 0 || ticket != schedule_ticket) return;
  finish_client(schedule_client,saved ? "s" : "r",1);
  schedule_client = -1;
}

static void schedule_request(uint64_t now) {
  if (schedule_client >= 0 || notification_schedule_busy()) { reply('b'); return; }
  unsigned start,end,days;
  int size = 0;
  if (sscanf(request+3,"%u\t%u\t%u%n",&start,&end,&days,&size) != 3 ||
      (size_t)size+3 != received) { reply('r'); return; }
  unsigned ticket = notification_request_schedule(start,end,days);
  if (!ticket) { reply('r'); return; }
  schedule_client = connection;
  schedule_ticket = ticket;
  schedule_until = now+PLAN_WAIT_MS;
  detach_client();
}
static void request_terminal_pane(void) {
  if (request[1]=='n') {
    reply(terminal_open_draft(request+2,received-2));
    return;
  }
  switch (request[1]) {
  case 'z': if (received == 2) { reply(terminal_pane_action(TERMINAL_PANE_ZOOM,0)); return; } break;
  case 'u': if (received == 2) { reply(terminal_pane_action(TERMINAL_PANE_RESTORE,0)); return; } break;
  case 's': if (received == 2) { reply(terminal_pane_action(TERMINAL_PANE_SWAP,0)); return; } break;
  case '1': case '2': case '3': case '4':
  case '5': case '6': case '7': case '8':
  case 'f': case 'a': case 'b':
  case '<':
  case '>':
  case 'm': {
    if (received > 12) break;
    if ((request[1]=='f' || request[1]=='a' || request[1]=='b') &&
        received > 2 && request[2]>='a' && request[2]<='z') {
      char selector[11];
      if (memchr(request+2,0,received-2)) { reply(6); return; }
      memcpy(selector,request+2,received-2);
      selector[received-2]=0;
      reply(terminal_focus_relative(selector,request[1]=='f' ? 0 : request[1]=='a' ? 1 : 2));
      return;
    }
    uint64_t id = 0;
    for (size_t i=2; i<received; ++i) {
      if (request[i] < '0' || request[i] > '9') { reply(6); return; }
      id = id*10+(unsigned)(request[i]-'0');
    }
    if (id <= UINT32_MAX && request[1] != 'm' && id) {
      if (request[1]=='f' || request[1]=='a' || request[1]=='b')
        reply(terminal_focus_tab((unsigned)id,request[1]=='f' ? 0 : request[1]=='a' ? 1 : 2));
      else if (request[1] >= '1' && request[1] <= '8')
        reply(terminal_place_tab((unsigned)id,(unsigned)(request[1]-'0')));
      else reply(terminal_move_tab((unsigned)id,request[1] == '>'));
      return;
    }
    if (id <= UINT32_MAX && request[1] == 'm' && (id || received == 2)) {
      reply(terminal_pane_action(TERMINAL_PANE_MOVE,(unsigned)id));
      return;
    }
    reply(6);
    return;
  }
  }
  reply(4);
}
unsigned char desktop_open_file(unsigned char action,const char *path) {
  if (*path != '/') return 4;
  switch (action) {
  case 'r': return files_open_target(path,true) ? 0 : 4;
  case 'f': return files_open_target(path,false) ? 0 : 4;
  case 'v': return files_reveal(path) ? 0 : 4;
  case 'p': return files_open_preview(path) ? 0 : 4;
  case 0x1d: return android_open(path) ? 0 : 4;
  case 'H': return print_view_open_path(path) ? 0 : 4;
  case 't': return text_editor_open(path) ? 0 : 4;
  case 'd': return app_view_open_document(path) ? 0 : 4;
  case 'z': return app_view_open_archive(path) ? 0 : 4;
  case '1': return app_view_open_table(path) ? 0 : 4;
  case 'L': return app_view_open_spreadsheet(path) ? 0 : 4;
  case 'E': return app_view_open_office(path) ? 0 : 4;
  case 'a': return app_view_open_image(path) ? 0 : 4;
  case 'm':
    if (!media_view_can_open()) return 3;
    return media_view_open_file(path) ? 0 : 4;
  default: return 4;
  }
}
// 版本 1 保留原有的六個位元組。版本 2 另附暫停模式與剩餘秒數，不傳文字。
static void history_status(bool extended) {
  struct ClipboardPauseState state=clipboard_history_pause_state();
  const unsigned char summary[]={0,extended ? 2 : 1,clipboard_history_enabled(),clipboard_history_count(),
    clipboard_history_pinned_count(),CLIPBOARD_HISTORY_LIMIT,state.mode,state.seconds>>8,state.seconds&255};
  send_reply(summary,extended ? sizeof summary : 6);
}
static void history_control(void) {
  static const char *const actions[CLIP_PAUSE_COUNT]={
    [CLIP_RUNNING]="cresume", [CLIP_PAUSE_MANUAL]="cpause:manual", [CLIP_PAUSE_5]="cpause:5m",
    [CLIP_PAUSE_15]="cpause:15m", [CLIP_PAUSE_60]="cpause:60m"
  };
  for (unsigned i=0;i<CLIP_PAUSE_COUNT;++i) {
    if (received==strlen(actions[i]) && !memcmp(request,actions[i],received)) {
      if (clipboard_history_pause((enum ClipboardPause)i)) history_status(true);
      else reply(4);
      return;
    }
  }
  reply(4);
}
static unsigned char dispatch(void) {
  /* 僅接受明列的桌面操作，不轉交任意命令或連接埠。 */
  if (received == sizeof "@development.uart"-1 && !memcmp(request,"@development.uart",received)) {
    shell_launch_app("development.uart");
    return 0;
  }
  if (received == 1 && request[0] == 'C') { linux_open_panel(WIN_CALCULATOR); return 0; }
  if (received == 1 && request[0] == 'q') { color_meter_open(); return 0; }
  if (received == 1 && request[0] == 'R') return linux_open_recent_files() ? 0 : 4;
  if (received == 1 && request[0] == 'H') { linux_open_panel(WIN_PRINT); return 0; }
  if (received == 1 && request[0] == 'G') { linux_open_panel(WIN_CHARACTERS); return 0; }
  if (received == 1 && request[0] == 'l') return app_view_open_mail() ? 0 : 4;
  if (received == 1 && request[0] == 'o') return browser_open_streaming(BROWSER_NETFLIX);
  if (received == 8 && !memcmp(request,"ospotify",8)) return browser_open_streaming(BROWSER_SPOTIFY);
  if (received && request[0] == 'c') {
    if (received>1 && received<sizeof request && !memchr(request+1,0,received-1)) {
      char *tab=memchr(request+1,'\t',received-1);
      if (tab) {
        request[received]=*tab=0;
        if (!clipboard_view_prepare(request+1,tab+1)) return 4;
        linux_open_panel(WIN_CLIPBOARD_HISTORY);
        return 0;
      }
    }
    bool pinned=received==sizeof "cpinned"-1 && !memcmp(request,"cpinned",received);
    bool unpinned=received==sizeof "cunpinned"-1 && !memcmp(request,"cunpinned",received);
    if (received==1 || pinned || unpinned || (received==4 && !memcmp(request,"call",4))) {
      linux_open_panel(WIN_CLIPBOARD_HISTORY);
      if (received>1) clipboard_view_filter(pinned ? CLIP_PINNED : unpinned ? CLIP_UNPINNED : CLIP_ALL);
      return 0;
    }
    if (received == sizeof "cclear"-1 && !memcmp(request,"cclear",received))
      clipboard_history_clear();
    else if (received == sizeof "cclear-unpinned"-1 && !memcmp(request,"cclear-unpinned",received))
      clipboard_history_clear_unpinned();
    else return 4;
    desktop_invalidate();
    return 0;
  }
  char *path = request+1;
  if (received < 2 || received == sizeof request ||
      memchr(path,0,received-1)) return 4;
  request[received] = 0;
  if (request[0] == 't' && *path == '#') {
    char *separator = strchr(path+1,'\t');
    if (!separator) return 4;
    *separator = 0;
    return text_editor_open_at(separator+1,path+1) ? 0 : 4;
  }
  if (request[0] == 'l') return app_view_open_mailto(path) ? 0 : 4;
  return request[0] == 'u' ? browser_open_url(path) : desktop_open_file(request[0],path);
}
void desktop_open_poll(const struct pollfd waiters[DESKTOP_OPEN_FDS],uint64_t now,bool available) {
  poll_reply_followers(waiters+2+DESKTOP_AWAKE_SLOTS,available);
  unsigned previous_holds = awake_count;
  for (unsigned i = 0; i < DESKTOP_AWAKE_SLOTS; ++i) {
    struct AwakeClient *client = &awake_clients[i];
    if (client->held && waiters[i+2].fd == client->fd &&
        (waiters[i+2].revents & (POLLHUP|POLLERR|POLLNVAL))) release_awake_client(client);
  }
  if (awake_count != previous_holds) screen_awake_holds(awake_count);
  if (schedule_client >= 0 && now >= schedule_until) {
    finish_client(schedule_client,"u",1);
    schedule_client = -1;
  }
  if (question_client >= 0 && now >= question_until) {
    finish_client(question_client,"u",1);
    question_client = -1;
  }
  if (steer_client >= 0 && now >= steer_until) finish_steer("u");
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
      if (count==0 && can_dispatch && received>=3 && received<=PATH_MAX+2 &&
          request[0]=='m' && request[1]=='@') {
        if (received==3 && request[2]=='l') {
          unsigned char payload[4+FILE_PICKER_CHOICE_LIMIT*(NAME_MAX+1)]={0};
          size_t bytes=media_queue_snapshot(payload+1,sizeof payload-1);
          if (bytes) send_reply(payload,bytes+1);
          else reply(4);
        } else if (received==3 && (request[2]=='k' || request[2]=='z')) {
          unsigned char payload[4+17*MEDIA_TRACK_LIMIT]={0};
          size_t bytes=media_tracks_snapshot(payload+1,sizeof payload-1,request[2]=='z');
          if (bytes) send_reply(payload,bytes+1);
          else reply(4);
        } else if ((received==3 && request[2]=='V') || (received==5 && request[2]=='W')) {
          if (request[2]=='W' && media_queue_control(request+2,received-2)) {
            reply(4);
            return;
          }
          unsigned char payload[4]={0};
          media_visual_snapshot(payload+1);
          send_reply(payload,sizeof payload);
        } else if (received==5 && request[2]=='M') {
          unsigned char payload[4]={0,1};
          unsigned char error=media_queue_set_modes(request[3],request[4],payload+2);
          if (error) reply(error);
          else send_reply(payload,sizeof payload);
        } else if (received==3 && request[2]=='f') {
          unsigned char payload[4+FILE_PICKER_CHOICE_LIMIT]={0};
          size_t bytes=media_shuffle_snapshot(payload+1,sizeof payload-1);
          if (bytes) send_reply(payload,bytes+1);
          else reply(4);
        } else if (received==3 && request[2]=='d') {
          unsigned char payload[]={0,1,media_queue_repeat()};
          send_reply(payload,sizeof payload);
        } else if (received>=4 && received<=14 && request[2]=='T') {
          // 百分比定位在同一輪桌面事件內計算目標，回傳該曲目的片長供核對。
          unsigned char payload[14]={0,1};
          bool percent=request[3]=='P';
          if (percent) {
            unsigned char snapshot[12];
            media_playback_snapshot(snapshot);
            memcpy(payload+10,snapshot+8,4);
          }
          unsigned char error=media_playback_request(request+3,received-3,payload+2);
          if (error) reply(error);
          else send_reply(payload,percent ? sizeof payload : 10);
        } else if (received==11 && request[2]=='B') {
          unsigned char payload[7]={0,1}, snapshot[12], observed[2];
          if (!media_playback_observe(request+3,observed)) reply(8);
          else {
            media_playback_snapshot(snapshot);
            payload[2]=observed[0];
            if (observed[0]) memcpy(payload+3,snapshot+4,4);
            send_reply(payload,sizeof payload);
          }
        } else if (received==11 && request[2]=='I') {
          unsigned char payload[4]={0,1};
          if (media_playback_observe(request+3,payload+2)) send_reply(payload,sizeof payload);
          else reply(8);
        } else if (request[2]=='U') {
          if (received!=3 && (received!=4 || !request[3])) { reply(4); return; }
          unsigned char payload[]={0,1,0};
          unsigned char error=media_playback_volume(received==3 ? 0 : (unsigned char)request[3],payload+2);
          if (error) reply(error);
          else send_reply(payload,sizeof payload);
        } else if (request[2]=='F') {
          /* 在同一輪桌面事件中核對與切換，重送相同目標不會反向切換。 */
          if (received==4 && (request[3]=='0' || request[3]=='1')) {
            bool enabled=window_fullscreen_id()==WIN_MEDIA;
            if (enabled!=(request[3]=='1') && !media_view_toggle_fullscreen()) {
              reply(12);
              return;
            }
          } else if (received!=3) {
            reply(4);
            return;
          }
          unsigned char payload[]={0,1,window_fullscreen_id()==WIN_MEDIA};
          send_reply(payload,sizeof payload);
        } else if (received==3 && request[2]=='Q') {
          unsigned char payload[]={0,1,media_playback_speed()};
          send_reply(payload,sizeof payload);
        } else if (received==3 && request[2]=='q') {
          unsigned char payload[13]={0};
          media_playback_snapshot(payload+1);
          send_reply(payload,sizeof payload);
        } else if (received==3 && request[2]=='i') {
          struct MediaAudioInfo info=media_audio_info();
          /* 狀態、版本、來源、路徑、聲道、取樣率（小端序）。 */
          unsigned char payload[]={0,1,media_host_spotify()?3:media_host_streaming()?2:media_audio_visible()?1:0,
                                   info.route,info.channels,info.rate,info.rate>>8,info.rate>>16,info.rate>>24};
          send_reply(payload,sizeof payload);
        } else reply(media_queue_control(request+2,received-2));
        return;
      }
      if (received > PATH_MAX && request[0] != 'P' && request[0] != 'y' &&
          request[0] != 'x' && request[0] != 'X') {
        reply(4);
        return;
      }
      if (count==0 && can_dispatch && received==7 && request[0]==0x1d && !memcmp(request+1,"status",6)) {
        char payload[256];
        size_t length=android_session_status(payload,sizeof payload);
        if (length) send_reply(payload,length);
        else reply(4);
      } else if (count == 0 && can_dispatch && received == 8 && !memcmp(request,"isamples",8)) {
        char payload[3073] = {0};
        size_t length = display_sample_line(payload+1,sizeof payload-1);
        if (length) send_reply(payload,length+1);
        else reply(4);
      } else if (count == 0 && can_dispatch && request[0] == 'i' &&
          (received == 1 || (received == 3 && request[1] == 'v' && request[2] >= '2' && request[2] <= '8'))) {
        char payload[768] = {0};
        unsigned version = received == 1 ? 1 : (unsigned)(request[2]-'0');
        size_t length = display_info_line(payload+1,sizeof payload-1,version);
        if (length) send_reply(payload,length+1);
        else reply(4);
      } else if (count == 0 && can_dispatch && received == 2 && !memcmp(request,"ir",2)) {
        static const char *const retry_status[] = {
          [GFX_RETRY_UNAVAILABLE]="\0v1\tunavailable\n", [GFX_RETRY_STARTED]="\0v1\tstarted\n",
          [GFX_RETRY_STARTING]="\0v1\tstarting\n", [GFX_RETRY_ACTIVE]="\0v1\tactive\n",
        };
        const char *payload = retry_status[linux_retry_graphics()];
        send_reply(payload,1+strlen(payload+1));
      } else if (count==0 && can_dispatch && ((received==4 && !memcmp(request,"ugpu",4)) ||
                 (received==5 && !memcmp(request,"ugpu",4) && request[4]>='2' && request[4]<='6'))) {
        struct GpuClients s;
        unsigned char payload[6+GPU_NODES*(26+10*GPU_MEMORY_FIELDS)+GPU_ROLES*18]={0,2};
        if (!gpu_clients_read(&s,false)) send_reply(payload,2);
        else {
          payload[1]=1;
          payload[2]=s.active;
          payload[3]=s.partial;
          payload[4]=s.app;
          payload[5]=s.count;
          memcpy(payload+6,s.nodes,s.count*4);
          unsigned len=6+s.count*4;
          if (received==5) {
            bool buffers=request[4]=='6', rates=request[4]>='5', engines=request[4]>='4', anonymous=request[4]>='3';
            payload[1]=request[4]-'0'+1;
            for (unsigned i=0;i<GPU_ROLES;i++) {
              payload[len++]=s.sampled[i]>>8;
              payload[len++]=s.sampled[i]&255;
              for (unsigned j=0;j<8;j++) payload[len++]=(unsigned char)(s.rss[i]>>(56-8*j));
              if (anonymous)
                for (unsigned j=0;j<8;j++) payload[len++]=(unsigned char)(s.anon[i]>>(56-8*j));
            }
            if (engines) for (unsigned i=0;i<s.count;i++) {
              payload[len++]=s.reporting[i]>>8;
              payload[len++]=s.reporting[i]&255;
              for (unsigned j=0;j<8;j++) payload[len++]=(unsigned char)(s.engine_ns[i]>>(56-8*j));
              payload[len++]=s.incomplete[i];
              if (rates) {
                payload[len++]=s.interval_ms[i]>>8;
                payload[len++]=s.interval_ms[i]&255;
                for (unsigned j=0;j<8;j++) payload[len++]=(unsigned char)(s.delta_ns[i]>>(56-8*j));
              }
              if (buffers) {
                const struct GpuBuffers *b=&s.buffers[i];
                for (unsigned k=0;k<GPU_MEMORY_FIELDS;k++) {
                  payload[len++]=b->reporting[k]>>8;
                  payload[len++]=b->reporting[k]&255;
                  for (unsigned j=0;j<8;j++) payload[len++]=(unsigned char)(b->bytes[k]>>(56-8*j));
                }
                payload[len++]=b->incomplete;
              }
            }
          }
          send_reply(payload,len);
        }
      } else if (count==0 && can_dispatch && (received==8 || (received==9 && (request[8]=='2' || request[8]=='3'))) && !memcmp(request,"uwebperf",8)) {
        struct WebviewStats s=webview_stats();
        const uint64_t fields[]={(uint64_t)getpid(),hal.millis(),s.attached,s.visible,s.dma_active,
          s.buffers,s.imports,s.rejected,s.raw,s.rle,s.delta,s.unchanged,s.bytes,
          s.canvas_bytes,s.row_frames,s.row_bytes,s.hidden_canvas,s.reclaimed};
        const unsigned version=received==8 ? 1 : request[8]-'0';
        const unsigned n=version==1 ? 13 : version==2 ? 16 : sizeof fields/sizeof *fields;
        unsigned char payload[2+sizeof fields]={0,version};
        for (unsigned i=0;i<n;++i)
          for (unsigned j=0;j<8;++j) payload[2+i*8+j]=(unsigned char)(fields[i]>>(56-8*j));
        send_reply(payload,2+n*8);
      } else if (count==0 && can_dispatch && (received==5 || (received==6 && (request[5]=='2' || request[5]=='3'))) && !memcmp(request,"uperf",5)) {
        unsigned char payload[BROWSER_PERF_V3_BYTES];
        unsigned len=browser_performance(payload,received==5 ? 1 : request[5]-'0');
        if (len) send_reply(payload,len);
        else reply(4);
      } else if (count==0 && can_dispatch && received==7 && !memcmp(request,"ustatus",7)) {
        unsigned char payload[9];
        browser_status(payload);
        send_reply(payload,sizeof payload);
      } else if (count==0 && can_dispatch && (received==7 || (received==8 && request[7]=='2')) && !memcmp(request,"cstatus",7)) {
        history_status(received==8);
      } else if (count==0 && can_dispatch && received>=6 && (!memcmp(request,"cpause",6) || (received==7 && !memcmp(request,"cresume",7)))) {
        history_control();
      } else if (count == 0 && can_dispatch && received >= 2 && request[0] == 'X') {
        request_clipboard_text();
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
      } else if (count == 0 && can_dispatch && request[0] == 'T' &&
                 (received == 1 || (received == 3 && !memcmp(request,"Tv2",3)))) {
        char payload[1+TERMINAL_TABS_REPLY] = {0};
        size_t length = terminal_tabs_status(payload+1,sizeof payload-1,received == 3);
        if (length) send_reply(payload,length+1);
        else reply(4);
      } else if (count == 0 && can_dispatch && received == 2 && !memcmp(request,"Tr",2)) {
        reply(terminal_reopen_last_tab());
      } else if (count == 0 && can_dispatch && received >= 2 && request[0] == 'T') {
        request_terminal_pane();
      } else if (count == 0 && can_dispatch && received && request[0] == 'y') {
        if (received == 1) {
          unsigned char *payload = malloc(1+TERMINAL_LAYOUT_LIMIT);
          if (!payload) { reply(4); return; }
          payload[0] = 0;
          size_t length = terminal_layout_snapshot(payload+1,TERMINAL_LAYOUT_LIMIT);
          if (length) send_reply(payload,length+1);
          else reply(4);
          free(payload);
        } else reply(terminal_layout_restore((const unsigned char *)request+1,received-1));
      } else if (count == 0 && can_dispatch && received && request[0] == 'x') {
        if (received == 1) {
          unsigned char *payload = malloc(1+FILE_LAYOUT_LIMIT);
          if (!payload) { reply(4); return; }
          payload[0] = 0;
          size_t length = files_layout_snapshot(payload+1,FILE_LAYOUT_LIMIT);
          if (length) send_reply(payload,length+1);
          else reply(4);
          free(payload);
        } else reply(files_layout_restore((const unsigned char *)request+1,received-1));
      } else if (count == 0 && can_dispatch &&
                 ((received == 1 && request[0] == 'B') ||
                  (received == 2 && request[0]=='B' && (request[1]=='g' || request[1]=='p' || request[1]=='i' || request[1]=='k' || request[1]=='h')))) {
        char *payload = malloc(1+FILE_TABS_RESPONSE_LIMIT);
        if (!payload) { reply(4); return; }
        payload[0] = 0;
        size_t length = received==2 && request[1]=='h' ? files_closed_tabs_status(payload+1,FILE_TABS_RESPONSE_LIMIT) :
                        files_tabs_status(payload+1,FILE_TABS_RESPONSE_LIMIT,
                                          received==1 ? 1 : request[1]=='g' ? 2 : request[1]=='p' ? 3 : request[1]=='i' ? 4 : 5);
        if (length) send_reply(payload,length+1);
        else reply(4);
        free(payload);
      } else if (count == 0 && can_dispatch && received == 4 && !memcmp(request,"Bq",2)) {
        unsigned offset = (unsigned char)request[2]*256u + (unsigned char)request[3];
        char *payload = malloc(1+16384);
        if (!payload) { reply(4); return; }
        payload[0] = 0;
        size_t length = files_selected_page(offset,payload+1,16384);
        if (length) send_reply(payload,length+1);
        else reply(4);
        free(payload);
      } else if (count == 0 && can_dispatch && received == 4 && !memcmp(request,"Bw",2)) {
        int width=(unsigned char)request[2]*256+(unsigned char)request[3];
        reply(files_set_sidebar_width(width) ? 0 : 4);
      } else if (count==0 && can_dispatch && received>=6 && received<=10 &&
                 !memcmp(request,"Bj",2) && !memchr(request+2,0,received-2)) {
        request[received]=0;
        char payload[65]={0};
        size_t length=files_focus_relative(request+2,payload+1,sizeof payload-1);
        if (length) send_reply(payload,length+1);
        else reply(4);
      } else if (count==0 && can_dispatch && received==20 && !memcmp(request,"Bi",2) &&
                 !memchr(request+4,0,16)) {
        request[20]=0;
        char payload[65]={0};
        size_t length=files_tab_by_id(request[2],request[3]-'0',request+4,payload+1,sizeof payload-1);
        if (length) send_reply(payload,length+1);
        else reply(4);
      } else if (count == 0 && can_dispatch && received == 4 && !memcmp(request,"Bm",2)) {
        reply(files_reorder_tab(request[2]-'1',request[3]-'1') ? 0 : 4);
      } else if (count == 0 && can_dispatch && received == 3 && !memcmp(request,"Bv",2) &&
                 (request[2] == 'i' || request[2] == 'l' || request[2] == 's')) {
        reply(files_set_presentation(request[2] == 's' ? FILE_SMALL_ICONS : request[2] == 'i' ? FILE_LARGE_ICONS : FILE_LIST_VIEW) ? 0 : 4);
      } else if (count == 0 && can_dispatch && received == 2 && !memcmp(request,"Br",2)) {
        reply(files_apply_tab_action(FILE_TAB_REOPEN,-1) ? 0 : 4);
      } else if (count == 0 && can_dispatch && received == 3 && request[0] == 'B' &&
                 request[2] >= '0' && request[2] <= '0'+FILE_TABS) {
        enum FileTabAction action;
        switch (request[1]) {
        case 'd': action = FILE_TAB_DUPLICATE; break;
        case 'c': action = FILE_TAB_CLOSE; break;
        case 'o': action = FILE_TAB_CLOSE_OTHERS; break;
        case 'l': action = FILE_TAB_CLOSE_LEFT; break;
        case 't': action = FILE_TAB_CLOSE_RIGHT; break;
        default: reply(4); return;
        }
        reply((request[2] != '0' || action == FILE_TAB_DUPLICATE) &&
              files_apply_tab_action(action,request[2]-'1') ? 0 : 4);
      } else if (count == 0 && can_dispatch && received > 2 &&
                 received <= sizeof "Bsfilter:"-1+1024 &&
                 !memcmp(request,"Bs",2) && !memchr(request+2,0,received-2)) {
        char payload[32] = {0};
        request[received] = 0;
        size_t length = files_selection_request(request+2,payload+1,sizeof payload-1);
        if (length) send_reply(payload,length+1);
        else reply(4);
      } else if (count == 0 && can_dispatch && received == 1 && request[0] == 'L') {
        char payload[1+LANGUAGE_SETTINGS_REPLY_LIMIT] = {0};
        size_t length = linux_language_settings_line(payload+1,sizeof payload-1);
        if (length) send_reply(payload,length+1);
        else reply(4);
      } else if (count == 0 && can_dispatch && received > 8 && !memcmp(request,"L\tinput\t",8)) {
        for (unsigned index=0;index<desktop_input_count();++index) {
          const char *id=desktop_input_id(index);
          if (strlen(id)==received-8 && !memcmp(request+8,id,received-8)) {
            // 避免外部切換清空使用者尚未送出的組字。
            if (index != desktop_input_option() && desktop_input_composing()) {
              reply(4);
              return;
            }
            desktop_select_input(index);
            reply(0);
            return;
          }
        }
        reply(4);
      } else if (count == 0 && can_dispatch && received > 2 && !memcmp(request,"L\t",2)) {
        unsigned index;
        for (index=0;index<UI_LANGUAGE_COUNT;++index) {
          const char *tag=desktop_locale_tag(index);
          if (strlen(tag)==received-2 && !memcmp(request+2,tag,received-2)) break;
        }
        if (index<UI_LANGUAGE_COUNT) desktop_set_language(index);
        reply(index<UI_LANGUAGE_COUNT?0:4);
      } else if (count == 0 && can_dispatch && received >= 1 && received <= DOCK_ORDER_REQUEST &&
                 request[0] == 'K' && !memchr(request+1,0,received-1)) {
        char payload[1+DOCK_ORDER_REPLY] = {0};
        request[received] = 0;
        size_t length = shell_dock_order_request(request+1,payload+1,sizeof payload-1);
        if (length) send_reply(payload,length+1);
        else reply(4);
      } else if (count == 0 && can_dispatch && request[0] == 'n' &&
                 (received == 1 || (received == 2 && request[1] == 's'))) {
        char payload[80] = {0};
        size_t length = received == 1 ? notification_focus_line(payload+1,sizeof payload-1) :
                        notification_schedule_line(payload+1,sizeof payload-1);
        if (length) send_reply(payload,length+1);
        else reply(4);
      } else if (count == 0 && can_dispatch && received > 3 && received < 24 &&
                 !memcmp(request,"ns\t",3) && !memchr(request+3,0,received-3)) {
        request[received] = 0;
        schedule_request(now);
      } else if (count == 0 && can_dispatch && received == 1 && request[0] == 'k') {
        const char *manifest = system_tools();
        size_t length = strlen(manifest);
        char payload[1+SYSTEM_TOOLS_BYTES] = {0};
        memcpy(payload+1,manifest,length+1);
        send_reply(payload,length+2);
      } else if (count == 0 && can_dispatch && received > 1 && received < sizeof request &&
                 request[0] == 'z' && !memchr(request+1,0,received-1)) {
        char payload[1+CLOCK_TIMER_REPLY] = {0};
        request[received] = 0;
        size_t length = clock_timer_request(request+1,payload+1,sizeof payload-1);
        if (length) send_reply(payload,length+1);
        else reply(4);
      } else if (count == 0 && can_dispatch && received > 10 && received <= 160 &&
                 !memcmp(request,"hyourdesk\t",10) && !memchr(request+10,0,received-10)) {
        char payload[8193]={0};
        request[received]=0;
        size_t length=yourdesk_view_request(request+10,payload+1,sizeof payload-1);
        if (length) send_reply(payload,length+1);
        else reply(4);
      } else if (count == 0 && can_dispatch && received > 8 && received <= 27 &&
                 !memcmp(request,"hslides\t",8) && !memchr(request+8,0,received-8)) {
        request[received] = 0;
        reply(app_view_slide_action(request+8) ? 0 : 4);
      } else if (count == 0 && can_dispatch && ((received == 2 && !memcmp(request,"t?",2)) ||
                                               (received == 3 && (!memcmp(request,"t?2",3) || !memcmp(request,"t?3",3) || !memcmp(request,"t?4",3))))) {
        char payload[1+TEXT_EDITOR_POSITION_REPLY] = {0};
        size_t length = text_editor_position_reply(payload+1,sizeof payload-1,received == 3 ? request[2]-'0' : 1);
        if (length) send_reply(payload,length+1);
        else reply(4);
      } else if (count == 0 && can_dispatch && received > 2 && received < 64 &&
                 !memcmp(request,"t!",2) && !memchr(request+2,0,received-2)) {
        request[received] = 0;
        char payload[1+TEXT_EDITOR_POSITION_REPLY] = {0};
        size_t length = text_editor_line_request(request+2,payload+1,sizeof payload-1);
        if (length) send_reply(payload,length+1);
        else reply(4);
      } else if (count==0 && can_dispatch && received>9 && received<64 &&
                 (!memcmp(request,"hwidgets\t",9) || !memcmp(request,"hkeys-ui\t",9)) &&
                 !memchr(request+9,0,received-9)) {
        request[received]=0;
        char payload[1+WIDGET_REPLY_LIMIT]={0};
        size_t length=request[1]=='w' ? desktop_widgets_request(request+9,payload+1,sizeof payload-1) :
                                       keyboard_request(request+9,payload+1,sizeof payload-1);
        if (length) send_reply(payload,length+1);
        else reply(4);
      } else if (count == 0 && can_dispatch && received == 7 && !memcmp(request,"hreload",7)) {
        wallpaper_reload();
        reply(0);
      } else if (count == 0 && can_dispatch && received == 6 && !memcmp(request,"htheme",6)) {
        theme_reload();
        reply(0);
      } else if (count == 0 && can_dispatch && received == 5 && !window_get(WIN_INSTALL)->open &&
                 (!memcmp(request,"hshow",5) || !memcmp(request,"hopen",5))) {
        if (request[1] == 'o') reply(linux_open_wallpaper() ? 0 : 4);
        else {
          if (!windows_desktop_showing()) windows_desktop_toggle();
          reply(windows_desktop_showing() ? 0 : 4);
        }
      } else if (count == 0 && can_dispatch && received == 1 && request[0] == 'O') {
        linux_open_panel(WIN_TIME);
        clock_timer_select_world();
        reply(0);
      } else if (count == 0 && can_dispatch && received > 1 && received <= CLOCK_ALARM_REQUEST &&
                 request[0] == 'a' && request[1] != '/' && !memchr(request+1,0,received-1)) {
        char payload[1+CLOCK_ALARM_REPLY] = {0};
        request[received] = 0;
        size_t length = clock_alarm_request(request+1,payload+1,sizeof payload-1);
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
      } else if (count == 0 && can_dispatch && received > 1 && received <= 1+SETTINGS_REQUEST_LIMIT &&
                 request[0] == 'S' && !memchr(request+1,0,received-1)) {
        char payload[1+SETTINGS_REPLY_LIMIT] = {0};
        request[received] = 0;
        size_t length = shell_settings_request(request+1,payload+1,sizeof payload-1);
        if (length) send_reply(payload,length+1);
        else reply(4);
      } else if (count == 0 && can_dispatch && received > 1 && received <= 1+SHORTCUT_REQUEST_LIMIT &&
                 request[0] == 'N' && !memchr(request+1,0,received-1)) {
        char payload[1+SHORTCUT_REPLY_LIMIT] = {0};
        request[received] = 0;
        size_t length = quick_launch_shortcuts_request(request+1,payload+1,sizeof payload-1);
        if (length) send_reply(payload,length+1);
        else reply(4);
      } else if (count == 0 && can_dispatch && received > 1 && received <= 1+DEVICE_LEVEL_REQUEST_LIMIT &&
                 request[0] == 'V' && !memchr(request+1,0,received-1)) {
        char payload[1+DEVICE_LEVEL_REPLY_LIMIT] = {0};
        request[received] = 0;
        size_t length = linux_device_levels_request(request+1,payload+1,sizeof payload-1);
        if (length) send_reply(payload,length+1);
        else reply(4);
      } else if (count == 0 && can_dispatch && received > 1 && received <= 1+PLAN_CONTROL_REQUEST_MAX &&
                 request[0] == 'P' && !memchr(request+1,0,received-1)) {
        request_desktop_control(now);
      } else if (count == 0 && can_dispatch && received && received <= 1+REPLY_QUESTION_REQUEST_LIMIT &&
                 request[0] == 'A' && !memchr(request+1,0,received-1)) {
        request_reply_question(now);
      } else if (count == 0 && can_dispatch && received > 45 && received <= 72 &&
                 !memcmp(request,"Yfollow\t",sizeof "Yfollow") && !memchr(request+1,0,received-1)) {
        request_reply_follow();
      } else if (count == 0 && can_dispatch &&
                 ((received == 1 && request[0] == 'Y') || (received == 3 && !memcmp(request,"Yv2",3)))) {
        char payload[512];
        size_t length = desktop_reply_live_status(payload,sizeof payload,received == 3);
        if (length) send_reply(payload,length);
        else reply(4);
      } else if (count == 0 && can_dispatch && received == 37 && request[0] == 'Y' &&
                 !memchr(request+1,0,received-1)) {
        request[received] = 0;
        reply(desktop_reply_stop_run(request+1) ? 's' : 't');
      } else if (count == 0 && can_dispatch && request[0] == 'Y' &&
                 received > REPLY_STEER_PREFIX && received <= REPLY_STEER_PREFIX+REPLY_STEER_TEXT_LIMIT &&
                 request[REPLY_STEER_PREFIX-1] == '\t' && !memchr(request+1,0,received-1)) {
        request_reply_steer(now);
      } else if (count == 0 && can_dispatch && received >= 4 && received <= 23 &&
                 request[0] == 'g' && request[2] == '\t' && !memchr(request+1,0,received-1)) {
        request[received] = 0;
        uint64_t number;
        if (!file_wire_numbers(request+3,&number,1)) reply(4);
        else if (request[1] == 'l') {
          char payload[FILE_TRANSFERS_REPLY_LIMIT];
          size_t length = files_transfers_status(number,payload,sizeof payload);
          if (length) send_reply(payload,length);
          else reply(4);
        } else reply(files_transfers_control(number,request[1]));
      } else if (count == 0 && can_dispatch && received > 1 && received < sizeof request &&
                 request[0] == 'F' && !memchr(request+1,0,received-1)) {
        char payload[80] = {0};
        request[received] = 0;
        size_t length = display_color_request(request+1,payload+1,sizeof payload-1);
        if (length) send_reply(payload,length+1);
        else reply(4);
      } else if (count == 0 && can_dispatch && received > 1 && received <= 16 &&
                 request[0] == 'D' && !memchr(request+1,0,received-1)) {
        char payload[24] = {0};
        request[received] = 0;
        size_t length = display_motion_request(request+1,payload+1,sizeof payload-1);
        if (length) send_reply(payload,length+1);
        else reply(4);
      } else if (count == 0 && can_dispatch && received > 1 && received < sizeof request &&
                 request[0] == 'J' && !memchr(request+1,0,received-1)) {
        char payload[48] = {0};
        request[received] = 0;
        size_t length = magnifier_request(request+1,payload+1,sizeof payload-1);
        if (length) send_reply(payload,length+1);
        else reply(4);
      } else if (count == 0 && can_dispatch && received > 1 && received <= 32 &&
                 request[0] == 'M' && !memchr(request+1,0,received-1)) {
        char payload[32] = {0};
        request[received] = 0;
        const char *command = request+1;
        size_t length = !strncmp(command,"touchpad\t",9) ?
          touchpad_settings_request(command+9,payload+1,sizeof payload-1) :
          mouse_settings_request(command,payload+1,sizeof payload-1);
        if (length) send_reply(payload,length+1);
        else reply(4);
      } else if (count == 0 && can_dispatch && received > 1 && received <= 32 &&
                 request[0] == 'j' && !memchr(request+1,0,received-1)) {
        char payload[40] = {0};
        request[received] = 0;
        size_t length = key_repeat_request(request+1,payload+1,sizeof payload-1);
        if (length) send_reply(payload,length+1);
        else reply(4);
      } else if (count == 0 && can_dispatch && received > 1 && received <= 24 &&
                 request[0] == 'I' && !memchr(request+1,0,received-1)) {
        char payload[24] = {0};
        request[received] = 0;
        size_t length = received > 8 && !memcmp(request+1,"sticky\t",7)
            ? sticky_keys_request(request+8,payload+1,sizeof payload-1)
            : keyboard_filter_request(request+1,payload+1,sizeof payload-1);
        if (length) send_reply(payload,length+1);
        else reply(4);
      } else if (count == 0 && can_dispatch && received >= 1 && received <= STARTUP_APPS_REQUEST &&
                 request[0] == 'b' && !memchr(request+1,0,received-1)) {
        char payload[1+STARTUP_APPS_REPLY] = {0};
        request[received] = 0;
        size_t length = startup_apps_request(request+1,payload+1,sizeof payload-1);
        if (length) send_reply(payload,length+1);
        else reply(4);
      } else if (count == 0 && can_dispatch && received == 11 && !memcmp(request,"eawake\thold",11)) {
        hold_awake();
      } else if (count == 0 && can_dispatch && received > 7 && received < 32 &&
                 !memcmp(request,"eawake\t",7) && !memchr(request+7,0,received-7)) {
        char payload[80] = {0};
        request[received] = 0;
        size_t length = screen_awake_request(request+7,payload+1,sizeof payload-1);
        if (length) send_reply(payload,length+1);
        else reply(4);
      } else if (count == 0 && can_dispatch && received && received < sizeof request && request[0] == 'e') {
        char payload[256] = {0};
        request[received] = 0;
        if(received>7 && !memcmp(request+1,"saver\t",6) && !memchr(request+1,0,received-1)){
          size_t n=screen_saver_request(request+7,payload+1,sizeof payload-1);
          if(n)send_reply(payload,n+1);
          else reply(4);
          return;
        }
        bool valid = received == 1 || (!memchr(request+1,0,received-1) && screen_idle_set_request(request+1));
        size_t length = valid ? screen_idle_line(payload+1,sizeof payload-1) : 0;
        if (length) send_reply(payload,length+1);
        else reply(4);
      } else if (count == 0 && can_dispatch && request[0] == 's' &&
                 received > 1 && !memchr(request+1,0,received-1)) {
        request[received] = 0;
        if (strcmp(request+1,"stop-recording") == 0) reply(screenshot_stop_recording() ? 0 : 4);
        else if (screenshot_request(request+1,connection)) detach_client();
        else reply(4);
      } else reply(count == 0 && can_dispatch ? dispatch() : 4);
      return;
    }
    received += (size_t)count;
  }
  reply(4);
}
