#define _GNU_SOURCE
#include "vnc-share.h"
#include "../input/clipboard.h"
#include "../ui/collection.h"
#include "../ui/controls.h"
#include "../monitor/monitor-view.h"
#include "screen-share.h"
#include "strings.h"
#include "../ui/surface.h"
#include "../../kernel/input.h"
#include <errno.h>
#include <fcntl.h>
#include <pwd.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#ifndef VNC_SHARE_RUNTIME
#define VNC_SHARE_RUNTIME "/run/agenticos-vnc-share"
#endif
#ifndef VNC_SHARE_ADMIN_FILE
#define VNC_SHARE_ADMIN_FILE "/etc/agenticos/local-admin"
#endif

static struct {
  struct ScreenShare stream;
  int listener;
  pid_t worker;
  uid_t owner;
  char directory[sizeof VNC_SHARE_RUNTIME+32], path[sizeof ((struct sockaddr_un *)0)->sun_path];
  unsigned notice;
} session = {.stream={.channel=-1},.listener=-1};

bool vnc_share_sharing(void) { return session.listener>=0; }

static bool admin_account(uid_t *owner) {
  if (geteuid()) { *owner=geteuid(); return true; }
  FILE *file = fopen(VNC_SHARE_ADMIN_FILE,"r");
  if (!file) return false;
  char account[80];
  bool read = fgets(account,sizeof account,file) != NULL;
  fclose(file);
  if (!read) return false;
  account[strcspn(account,"\r\n")] = 0;
  const struct passwd *user = getpwnam(account);
  if (!user || !user->pw_uid) return false;
  *owner = user->pw_uid;
  return true;
}

static void disconnect_viewer(void) {
  if (session.worker>0) kill(session.worker,SIGTERM);
  screen_share_close(&session.stream);
}
void vnc_share_close(void) {
  if (session.listener<0 && session.stream.channel<0 && !*session.directory) return;
  disconnect_viewer();
  if (session.listener >= 0) close(session.listener);
  session.listener = -1;
  if (*session.path) unlink(session.path);
  if (*session.directory) rmdir(session.directory);
  session.path[0] = session.directory[0] = 0;
  desktop_invalidate();
}

static bool open_listener(void) {
  struct stat directory;
  if (mkdir(VNC_SHARE_RUNTIME,0711) && errno!=EEXIST) return false;
  if (lstat(VNC_SHARE_RUNTIME,&directory) || !S_ISDIR(directory.st_mode) ||
      directory.st_uid!=geteuid() || (directory.st_mode&0022)) return false;
  char instance[] = VNC_SHARE_RUNTIME "/session.XXXXXX";
  if (!mkdtemp(instance)) return false;
  strcpy(session.directory,instance);
  struct sockaddr_un address = {.sun_family=AF_UNIX};
  int n = snprintf(address.sun_path,sizeof address.sun_path,"%s/console.sock",instance);
  if (n<0 || (size_t)n>=sizeof address.sun_path) return false;
  session.listener = socket(AF_UNIX,SOCK_STREAM|SOCK_NONBLOCK|SOCK_CLOEXEC,0);
  if (session.listener<0 || bind(session.listener,(const struct sockaddr *)&address,sizeof address)) return false;
  strcpy(session.path,address.sun_path);
  return !chmod(session.path,0600) &&
         (session.owner==geteuid() || !chown(session.path,session.owner,(gid_t)-1)) &&
         !chmod(instance,0711) && !listen(session.listener,1);
}
static void toggle_sharing(void) {
  if (session.listener>=0) { vnc_share_close(); return; }
  if (screen_share_remote_input()) return;
  session.notice = 0;
  if (!admin_account(&session.owner)) session.notice = T_vnc_share_needs_account;
  else if (!open_listener()) { vnc_share_close(); session.notice = T_vnc_share_error; }
  desktop_invalidate();
}

static bool transfer_viewer(int channel,int viewer) {
  char flag = 'V';
  struct iovec payload = {&flag,1};
  union { struct cmsghdr alignment; unsigned char bytes[CMSG_SPACE(sizeof(int))]; } ancillary = {0};
  struct msghdr message = {.msg_iov=&payload,.msg_iovlen=1,
                           .msg_control=ancillary.bytes,.msg_controllen=sizeof ancillary.bytes};
  struct cmsghdr *header = CMSG_FIRSTHDR(&message);
  header->cmsg_level=SOL_SOCKET;
  header->cmsg_type=SCM_RIGHTS;
  header->cmsg_len=CMSG_LEN(sizeof(int));
  memcpy(CMSG_DATA(header),&viewer,sizeof viewer);
  return sendmsg(channel,&message,MSG_NOSIGNAL|MSG_DONTWAIT)==1;
}

static void accept_viewer(void) {
  int viewer = accept4(session.listener,NULL,NULL,SOCK_CLOEXEC);
  if (viewer<0) return;
  struct ucred peer;
  socklen_t size=sizeof peer;
  if (session.worker<=0 && session.stream.channel<0 &&
      !getsockopt(viewer,SOL_SOCKET,SO_PEERCRED,&peer,&size) &&
      size==sizeof peer && peer.uid==session.owner) {
    session.notice=0;
    char *args[] = {"agenticos","--vnc-share-worker",NULL};
    session.worker=desktop_start_helper("/opt/agenticos/agenticos",args,&session.stream.channel,false);
    if (session.worker<=0 || fcntl(session.stream.channel,F_SETFL,O_NONBLOCK)<0 ||
        !transfer_viewer(session.stream.channel,viewer)) {
      disconnect_viewer();
      session.notice=T_vnc_share_error;
    }
    desktop_invalidate();
  }
  close(viewer);
}

bool vnc_share_capturing(void) { return session.stream.channel>=0 && (session.stream.width || session.stream.requested); }
void vnc_share_presented(const struct DamageRegions *updates) { screen_share_presented(&session.stream,updates); }
void vnc_share_waiters(struct pollfd *waiters) {
  waiters[0]=(struct pollfd){session.listener,POLLIN,0};
  waiters[1]=screen_share_waiter(&session.stream);
}
void vnc_share_poll(const struct pollfd *waiters,bool available) {
  if (session.worker>0) {
    pid_t child=waitpid(session.worker,NULL,WNOHANG);
    if (child>0 || (child<0 && errno==ECHILD)) {
      session.worker=0;
      disconnect_viewer();
    }
  }
  if (!available) {
    if (session.listener>=0 || session.stream.channel>=0) vnc_share_close();
    return;
  }
  if (session.listener>=0 && (waiters[0].revents&POLLIN)) accept_viewer();
  if (session.stream.channel<0) return;
  screen_share_poll(&session.stream,waiters[1].revents,false);
  if (session.stream.channel<0) disconnect_viewer();
}

static struct ControlRect share_button(int w) { return (struct ControlRect){w-196,172,176,36}; }
static struct ControlRect copy_button(void) { return (struct ControlRect){24,172,40,36}; }
void vnc_share_draw(int w) {
  control_card(12,12,w-24,143);
  bool sharing=vnc_share_sharing(), waiting=sharing && !session.stream.connected && !session.notice;
  unsigned state=session.notice ? session.notice : session.stream.connected ? T_vnc_share_connected :
                 sharing ? T_vnc_share_waiting : T_vnc_share_off;
  if (waiting) linux_activity(23,26,ACCENT);
  else if (session.stream.connected) linux_icon(IC_MONITOR,23,26,22,ACCENT,0);
  row_label(sharing ? 49 : 24,20,w-78,34,tr(state),INK,1,false);
  if (sharing) {
    row_label(24,65,w-48,28,tr(T_vnc_share_socket),DIM,1,false);
    row_label(24,95,w-48,30,session.path,INK,1,false);
    control_icon_action(copy_button(),IC_COPY,T_clipboard_copy,false);
  } else {
    wrap(24,68,w-25,tr(T_vnc_share_help),66,145,DIM);
  }
  struct ControlRect action=share_button(w);
  control_switch_row(action,tr(T_settings_switch_sharing),sharing,false);
  control_hint(action,sharing ? T_vnc_share_stop : T_vnc_share_start);
}
void vnc_share_tap(int x,int y,int w) {
  if (control_contains(share_button(w),x,y)) toggle_sharing();
  else if (session.listener>=0 && control_contains(copy_button(),x,y)) clipboard_copy(session.path);
}
bool vnc_share_key(unsigned key,bool down) {
  if (!down) return true;
  if (key==KEY_ESCAPE) window_close(WIN_VNC_SHARE);
  else if (key==KEY_ENTER || key==KEY_KP_ENTER || key==KEY_SPACE) toggle_sharing();
  return true;
}
void vnc_share_open(void) { window_open(WIN_VNC_SHARE); }
