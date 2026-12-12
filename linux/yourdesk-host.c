#define _GNU_SOURCE
#include "yourdesk.h"
#include "clipboard.h"
#include "collection.h"
#include "controls.h"
#include "monitor-view.h"
#include "screen-share.h"
#include "strings.h"
#include "surface.h"
#include "../kernel/input.h"
#include <arpa/inet.h>
#include <errno.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

enum { SECRET_BYTES=24, YOURDESK_PORT=47823 };
static struct {
  struct ScreenShare stream;
  pid_t child;
  uint64_t stop_by;
  unsigned notice;
  bool reveal;
  char address[INET_ADDRSTRLEN+7], secret[SECRET_BYTES+1];
} host = {.stream={.channel=-1}};

bool yourdesk_host_sharing(void) { return host.stream.channel>=0; }
bool yourdesk_host_capturing(void) { return yourdesk_host_sharing() && (host.stream.width || host.stream.requested); }
bool yourdesk_host_reaping(void) { return host.child>0 && !yourdesk_host_sharing(); }
struct pollfd yourdesk_host_waiter(void) { return screen_share_waiter(&host.stream); }
void yourdesk_host_presented(const struct DamageRegions *updates) { screen_share_presented(&host.stream,updates); }

static void clear_pairing(void) {
  host.reveal=false;
  explicit_bzero(host.secret,sizeof host.secret);
  host.address[0]=0;
}

static void stop(unsigned notice) {
  if (host.child>0 && !host.stop_by) {
    kill(host.child,SIGTERM);
    host.stop_by=hal.millis()+750;
  }
  screen_share_close(&host.stream);
  clear_pairing();
  host.notice=notice;
  desktop_invalidate();
}
void yourdesk_host_close(void) {
  if (yourdesk_host_sharing() || host.child>0 || host.notice) stop(0);
}

static void reap(void) {
  if (host.child<=0) return;
  pid_t child=waitpid(host.child,NULL,WNOHANG);
  if (child>0 || (child<0 && errno==ECHILD)) {
    host.child=0;
    host.stop_by=0;
    if (yourdesk_host_sharing()) stop(T_yourdesk_host_failed);
  } else if (host.stop_by && hal.millis()>=host.stop_by) {
    kill(host.child,SIGKILL);
    host.stop_by=UINT64_MAX;
  }
}
void yourdesk_host_poll(short events,bool available) {
  reap();
  if (!available) { yourdesk_host_close(); return; }
  if (!yourdesk_host_sharing()) return;
  screen_share_poll(&host.stream,events,true);
  if (!yourdesk_host_sharing()) stop(T_yourdesk_host_failed);
  if (host.stream.connected) host.reveal=false;
}

static void local_address(void) {
  struct ifaddrs *list;
  if (getifaddrs(&list)) return;
  for (const struct ifaddrs *net=list;net;net=net->ifa_next) {
    if (!net->ifa_addr || net->ifa_addr->sa_family!=AF_INET ||
        !(net->ifa_flags&IFF_UP) || (net->ifa_flags&IFF_LOOPBACK)) continue;
    char ip[INET_ADDRSTRLEN];
    const struct sockaddr_in *address=(const struct sockaddr_in *)net->ifa_addr;
    if (!address->sin_addr.s_addr || !inet_ntop(AF_INET,&address->sin_addr,ip,sizeof ip)) continue;
    snprintf(host.address,sizeof host.address,"%s:%u",ip,YOURDESK_PORT);
    break;
  }
  freeifaddrs(list);
}
static bool create_secret(void) {
  static const char alphabet[]="ABCDEFGHIJKLMNOPQRSTUVWXYZ234567";
  unsigned char random[SECRET_BYTES];
  ssize_t count;
  do count=getrandom(random,sizeof random,GRND_NONBLOCK); while (count<0 && errno==EINTR);
  if (count!=sizeof random) return false;
  for (unsigned i=0;i<sizeof random;++i) host.secret[i]=alphabet[random[i]&31u];
  explicit_bzero(random,sizeof random);
  return true;
}

static void toggle(void) {
  if (yourdesk_host_sharing()) { stop(0); return; }
  /* 只接受本機使用者開始新的分享。進入 Host 視窗本身不會啟動服務。 */
  if (screen_share_remote_input()) return;
  reap();
  if (host.child>0) return;
  if (access(YOURDESK_ENGINE,X_OK)) { stop(T_yourdesk_install_backend); return; }
  if (!create_secret()) { stop(T_yourdesk_host_failed); return; }
  local_address();
  char *args[]={"agenticos-yourdesk","--host",NULL};
  host.child=desktop_start_helper(YOURDESK_ENGINE,args,&host.stream.channel,false);
  if (host.child<=0) { stop(T_yourdesk_host_failed); return; }
  ssize_t written;
  do written=send(host.stream.channel,host.secret,sizeof host.secret,MSG_DONTWAIT|MSG_NOSIGNAL);
  while (written<0 && errno==EINTR);
  if (written!=sizeof host.secret) { stop(T_yourdesk_host_failed); return; }
  host.notice=0;
  desktop_invalidate();
}

static struct ControlRect share_button(int w,int h) { return (struct ControlRect){w-194,h-48,176,36}; }
static struct ControlRect address_button(int w) { return (struct ControlRect){w-62,74,40,36}; }
static struct ControlRect secret_button(int w) { return (struct ControlRect){w-62,125,40,36}; }
void yourdesk_host_draw(int w,int h) {
  bool sharing=yourdesk_host_sharing(), connected=host.stream.connected;
  const unsigned status=host.notice ? host.notice : connected ? T_yourdesk_host_connected :
                         sharing ? T_yourdesk_host_waiting : T_yourdesk_host_off;
  control_card(12,12,w-24,h-72);
  if (sharing && !connected) linux_activity(22,21,ACCENT);
  if (connected) linux_icon(IC_LINK,23,21,22,ACCENT,0);
  row_label(sharing ? 49 : 24,16,w-76,35,tr(status),INK,1,false);
  if (sharing) {
    row_label(24,52,w-72,26,tr(T_yourdesk_address),DIM,1,false);
    row_label(24,74,w-98,36,*host.address ? host.address : tr(T_yourdesk_host_no_address),INK,1,false);
    if (*host.address) control_icon_action(address_button(w),IC_COPY,T_clipboard_copy,false);
    row_label(24,103,w-72,26,tr(T_password),DIM,1,false);
    const char *mask="************************";
    row_label(24,125,w-98,36,host.reveal ? host.secret : mask,INK,1,false);
    if (!connected) control_icon_action(secret_button(w),IC_VISIBILITY,T_yourdesk_host_show_password,host.reveal);
    wrap(24,175,w-24,tr(T_yourdesk_host_help),173,h-67,DIM);
  } else wrap(24,62,w-24,tr(T_yourdesk_host_help),62,h-67,DIM);
  const struct ControlRect button=share_button(w,h);
  control_switch_row(button,tr(T_settings_switch_sharing),sharing,false);
  control_hint(button,sharing ? T_yourdesk_host_stop : T_yourdesk_host_start);
}
void yourdesk_host_tap(int x,int y,int w,int h) {
  if (control_contains(share_button(w,h),x,y)) toggle();
  else if (yourdesk_host_sharing() && !screen_share_remote_input()) {
    if (*host.address && control_contains(address_button(w),x,y)) clipboard_copy(host.address);
    if (!host.stream.connected && control_contains(secret_button(w),x,y)) {
      host.reveal=!host.reveal;
      desktop_invalidate();
    }
  }
}
bool yourdesk_host_key(unsigned key,bool down) {
  if (down && key==KEY_ESCAPE) window_close(WIN_YOURDESK_HOST);
  if (down && (key==KEY_ENTER || key==KEY_KP_ENTER || key==KEY_SPACE)) toggle();
  return true;
}
void yourdesk_host_open(void) { window_open(WIN_YOURDESK_HOST); }
