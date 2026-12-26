#define _GNU_SOURCE
#include "yourdesk.h"
#include "../input/clipboard.h"
#include "../ui/collection.h"
#include "../ui/controls.h"
#include "../ui/input-text.h"
#include "../monitor/monitor-view.h"
#include "screen-share.h"
#include "strings.h"
#include "../ui/surface.h"
#include "../../kernel/input.h"
#include <arpa/inet.h>
#include <errno.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

enum { YOURDESK_PORT=47823 };
static struct {
  struct ScreenShare stream;
  pid_t child;
  uint64_t stop_by;
  unsigned notice;
  bool by_id, had_peer;
  char address[28];
} host = {.stream={.channel=-1},.by_id=true};

/* 設定程序與畫面通道分離。只在開啟介面時查詢本機，不會連到訊號服務。 */
static struct {
  char uid[28], draft[64];
  int fd;
  pid_t pid;
  uint64_t until;
  bool loaded, saved, failed, editing, reveal, confirm, pending;
} pairing={.fd=-1};

// 只記錄本機使用者明確選擇的連線方式。密碼金鑰仍由一般帳號的引擎管理。
#ifndef YOURDESK_SETTINGS_DIR
#define YOURDESK_SETTINGS_DIR "/etc/agenticos"
#endif
#define YD_RESIDENT_FILE YOURDESK_SETTINGS_DIR "/yourdesk-sharing.conf"
static struct {
  bool loaded, enabled;
  uint64_t retry_at;
  unsigned delay;
} resident;

bool yourdesk_host_enabled(void) {
  if (!resident.loaded) {
    resident.loaded=true;
    int fd=open(YD_RESIDENT_FILE,O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK);
    if (fd>=0) {
      char data[4];
      struct stat st;
      if (!fstat(fd,&st) && S_ISREG(st.st_mode) && st.st_uid==geteuid() && !(st.st_mode&0077) &&
          read(fd,data,sizeof data)==3 && (!memcmp(data,"ID\n",3) || !memcmp(data,"IP\n",3))) {
        host.by_id=data[1]=='D';
        resident.enabled=true;
      }
      close(fd);
    }
  }
  return resident.enabled;
}

static bool persist_sharing(bool enabled) {
  if (enabled) {
    char path[]=YOURDESK_SETTINGS_DIR "/.yourdesk-sharing.XXXXXX";
    int fd=mkstemp(path);
    if (fd<0) return false;
    bool ok=write(fd,host.by_id ? "ID\n":"IP\n",3)==3 && !fsync(fd);
    if (close(fd) || !ok || rename(path,YD_RESIDENT_FILE)) { unlink(path); return false; }
  } else if (unlink(YD_RESIDENT_FILE) && errno!=ENOENT) return false;
  int dir=open(YOURDESK_SETTINGS_DIR,O_DIRECTORY|O_RDONLY|O_CLOEXEC);
  if (dir>=0) { fsync(dir); close(dir); }
  resident.loaded=true;
  resident.enabled=enabled;
  resident.delay=0;
  resident.retry_at=0;
  return true;
}

static void clear_draft(void) {
  explicit_bzero(pairing.draft,sizeof pairing.draft);
  pairing.editing=pairing.reveal=pairing.confirm=false;
}
static void settings_start(char *action,bool send_password) {
  if (pairing.pid>0) return;
  char *args[]={"agenticos-yourdesk",action,NULL};
  pairing.loaded=true;
  pairing.failed=false;
  pairing.pid=desktop_start_helper(YOURDESK_ENGINE,args,&pairing.fd,false);
  if (pairing.pid<=0) { pairing.failed=true; pairing.pid=0; }
  else {
    pairing.until=hal.millis()+5000;
    if (send_password && send(pairing.fd,pairing.draft,sizeof pairing.draft,MSG_NOSIGNAL|MSG_DONTWAIT)!=sizeof pairing.draft)
      shutdown(pairing.fd,SHUT_WR);
  }
  clear_draft();
  desktop_invalidate();
}
static void settings_poll(void) {
  if (pairing.pid<=0) return;
  int code=0;
  pid_t done=waitpid(pairing.pid,&code,WNOHANG);
  if (!done || (done<0 && errno==EINTR)) {
    if (hal.millis()>=pairing.until) kill(pairing.pid,SIGKILL);
    return;
  }
  char result[32]={0};
  ssize_t n=recv(pairing.fd,result,sizeof result,MSG_DONTWAIT);
  close(pairing.fd);
  pairing.fd=-1;
  pairing.pid=0;
  pairing.failed=true;
  if (done>0 && WIFEXITED(code) && !WEXITSTATUS(code) && (n==29 || n==2) && result[n-1]=='\n') {
    result[n-1]=0;
    bool valid=n==29 && !strncmp(result+1,"YD-",3);
    for (int i=3;valid && i<27;i++) {
      char c=result[i+1];
      valid=i%5==2 ? c=='-' : ((c>='A' && c<='Z') || (c>='2' && c<='7'));
    }
    if (valid) memcpy(pairing.uid,result+1,sizeof pairing.uid);
    pairing.saved=result[0]=='1';
    pairing.failed=result[0]!='0' && !pairing.saved;
  }
  desktop_invalidate();
}
const char *yourdesk_local_id(void) {
  if (!pairing.loaded) settings_start("--device-info",false);
  return *pairing.uid ? pairing.uid : pairing.pid ? "…" : "—";
}
const char *yourdesk_host_state(void) {
  if (pairing.pending) return "checking";
  if (!yourdesk_host_sharing()) return yourdesk_host_enabled() ? "retrying":"off";
  if (host.stream.connected) return "connected";
  return host.by_id && !*host.address ? "registering" : "waiting";
}
const char *yourdesk_host_mode(void) {
  if (!yourdesk_host_enabled() && !pairing.pending) return "none";
  return host.by_id ? "device_id" : "direct";
}
unsigned yourdesk_sharing_label(void) {
  if (pairing.pending) return T_wifi_connecting_notice;
  if (pairing.failed) return T_yd_settings_error;
  if (!yourdesk_host_sharing()) return yourdesk_host_enabled() ? T_yd_retry:T_yd_sharing_off;
  if (host.by_id && !*host.address) return T_wifi_connecting_notice;
  return host.stream.connected ? T_yourdesk_host_connected:T_yd_sharing_on;
}

bool yourdesk_host_sharing(void) { return host.stream.channel>=0; }
bool yourdesk_host_capturing(void) { return yourdesk_host_sharing() && (host.stream.width || host.stream.requested); }
bool yourdesk_host_reaping(void) { return pairing.pid>0 || (host.child>0 && !yourdesk_host_sharing()); }
struct pollfd yourdesk_host_waiter(void) { return screen_share_waiter(&host.stream); }
void yourdesk_host_presented(const struct DamageRegions *updates) { screen_share_presented(&host.stream,updates); }

static void clear_pairing(void) {
  host.had_peer=false;
  host.address[0]=0;
}

static void stop(unsigned notice) {
  if (host.child>0 && !host.stop_by) {
    kill(host.child,SIGTERM);
    host.stop_by=hal.millis()+750;
  }
  if (resident.enabled) {
    resident.delay=host.had_peer ? 1 : !resident.delay ? 1 : resident.delay<30 ? 2*resident.delay : 60;
    resident.retry_at=hal.millis()+1000u*resident.delay;
  }
  screen_share_close(&host.stream);
  clear_pairing();
  clear_draft();
  host.notice=notice;
  desktop_invalidate();
}
void yourdesk_host_close(void) {
  pairing.pending=false;
  clear_draft();
  if (yourdesk_host_sharing() || host.notice) stop(0);
}

void yourdesk_host_dismiss(void) {
  pairing.pending=false;
  clear_draft();
  if (!resident.enabled) yourdesk_host_close();
}

static void reap(void) {
  if (host.child<=0) return;
  pid_t child=waitpid(host.child,NULL,WNOHANG);
  if (child>0 || (child<0 && errno==ECHILD)) {
    host.child=0;
    host.stop_by=0;
    if (yourdesk_host_sharing()) stop(host.by_id && host.had_peer ? 0 : T_yourdesk_host_failed);
  } else if (host.stop_by && hal.millis()>=host.stop_by) {
    kill(host.child,SIGKILL);
    host.stop_by=UINT64_MAX;
  }
}
static void start_sharing(void);
void yourdesk_host_poll(short events,bool available) {
  reap();
  settings_poll();
  if (!available) {
    yourdesk_host_close();
    resident.retry_at=0;
    resident.delay=0;
    return;
  }
  yourdesk_host_enabled();
  if (pairing.pending && !pairing.pid) {
    pairing.pending=false;
    if (!pairing.failed && window_focus()==WIN_YOURDESK_HOST && !screen_share_remote_input()) {
      if (!pairing.saved) host.notice=T_yd_password_required;
      else if (!persist_sharing(true)) host.notice=T_yd_settings_error;
      else start_sharing();
      desktop_invalidate();
    }
    return;
  }
  if (!yourdesk_host_sharing()) {
    if (resident.enabled && !host.child && !pairing.pid && hal.millis()>=resident.retry_at)
      start_sharing();
    return;
  }
  screen_share_poll(&host.stream,events,true);
  if (!yourdesk_host_sharing()) { stop(host.by_id && host.had_peer ? 0 : T_yourdesk_host_failed); return; }
  if (host.by_id && host.stream.pairing_bytes==sizeof host.stream.pairing_id)
    memcpy(host.address,host.stream.pairing_id,sizeof host.address);
  if (host.stream.connected) host.had_peer=true;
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
static void toggle(void) {
  if (screen_share_remote_input()) return;
  if (yourdesk_host_enabled()) {
    if (!persist_sharing(false)) { host.notice=T_yd_settings_error; desktop_invalidate(); return; }
    stop(0);
    return;
  }
  reap();
  if (host.child>0) return;
  if (access(YOURDESK_ENGINE,X_OK)) { stop(T_yourdesk_install_backend); return; }
  if (pairing.pending) { pairing.pending=false; desktop_invalidate(); return; }
  if (pairing.pid>0) return;
  if (*pairing.draft) { host.notice=T_yd_password_save; desktop_invalidate(); return; }
  // 其他本機程序可能已更新預設密碼。每次開始共享前重新讀取，不沿用舊的密碼模式。
  host.notice=0;
  settings_start("--device-info",false);
  pairing.pending=pairing.pid>0;
}
static void start_sharing(void) {
  if (!host.by_id) local_address();
  char *args[]={"agenticos-yourdesk",host.by_id ? "--host-uid-default":"--host-default",NULL};
  host.child=desktop_start_helper(YOURDESK_ENGINE,args,&host.stream.channel,false);
  if (host.child<=0) { host.child=0; stop(T_yourdesk_host_failed); return; }
  host.notice=0;
  desktop_invalidate();
}

const char *yourdesk_encoder(void) {
  static const char *const names[]={NULL,"JPEG · CPU","H.264 · CPU","H.264 · VA-API","H.264 · NVENC",
    "HEVC · CPU","HEVC · VA-API","HEVC · NVENC","H.264 · VideoToolbox","HEVC · VideoToolbox"};
  unsigned code=host.stream.encoder;
  return host.stream.connected && code<sizeof names/sizeof names[0] ? names[code]:NULL;
}
#include "yourdesk-preferences.h"
static struct ControlRect share_button(int w) {
  int width=(w-yd_side(w)-56)*2/5;
  return (struct ControlRect){w-24-width,58,width,36};
}
static struct ControlRect id_button(int w) {
  int x=24+yd_side(w);
  return (struct ControlRect){x,58,share_button(w).x-x-8,36};
}
static struct ControlRect address_button(int w) { return (struct ControlRect){w-64,12,40,36}; }
static void sharing_switch(struct ControlRect r,unsigned title,bool enabled) {
  int width=r.w-CONTROL_SWITCH_WIDTH-24;
  int px=14;
  while (px>10 && text_width_pixels(tr(title),px)>width) --px;
  control_card(r.x,r.y,r.w,r.h);
  yd_text(r.x+8,r.y,width,r.h,tr(title),YD_TEXT,px,false);
  control_switch((struct ControlRect){r.x+r.w-8-CONTROL_SWITCH_WIDTH,r.y,CONTROL_SWITCH_WIDTH,r.h},enabled,false);
}
static struct ControlRect password_field(int w) { return (struct ControlRect){24+yd_side(w),126,w-184-yd_side(w),36}; }
static struct ControlRect password_button(int w,int index) { return (struct ControlRect){w-154+46*index,126,40,36}; }
bool yourdesk_host_editing(void) { return pairing.editing && !yourdesk_host_enabled() && !pairing.pid; }
void yourdesk_host_end_edit(void) { pairing.editing=pairing.reveal=false; desktop_invalidate(); }
bool yourdesk_host_focus_input(int x,int y,int w) {
  if ((yd_side(w) && yd_tab!=YD_SECURITY) || screen_share_remote_input() || yourdesk_host_enabled() || pairing.pid || !control_contains(password_field(w),x,y)) return false;
  pairing.editing=true;
  pairing.confirm=false;
  input_caret_reset();
  desktop_invalidate();
  return true;
}
void yourdesk_host_character(char c) {
  if (!yourdesk_host_editing() || screen_share_remote_input()) return;
  size_t n=strlen(pairing.draft);
  if (c=='\b' && n) pairing.draft[n-1]=0;
  else if (c>=32 && c<127 && n<sizeof pairing.draft-1) pairing.draft[n]=c;
  host.notice=0;
  input_caret_reset();
  desktop_invalidate();
}
static void save_password(void) {
  if (strlen(pairing.draft)<6) { host.notice=T_yd_password_hint; desktop_invalidate(); return; }
  host.notice=0;
  settings_start("--save-password",true);
}
void yourdesk_host_draw(int w,int h) {
  int side=yd_side(w),left=side+24;
  if (side) {
    yourdesk_local_id();
    yd_preferences_draw(w,h);
    if (yd_tab!=YD_SECURITY) return;
  }
  const char *uid=yourdesk_local_id();
  bool sharing=yourdesk_host_enabled(), connected=host.stream.connected;
  const unsigned status=pairing.failed ? T_yd_settings_error : pairing.pid ? T_wifi_connecting_notice : host.notice==T_yd_settings_error ? host.notice : sharing && !yourdesk_host_sharing() ? T_yd_retry : host.notice ? host.notice : connected ? T_yourdesk_host_connected :
                         sharing && host.by_id && !*host.address ? T_wifi_connecting_notice : sharing ? T_yourdesk_host_waiting : T_yourdesk_host_off;
  if (!side) control_card(12,4,w-24,h-8);
  const char *address=sharing && *host.address ? host.address:uid;
  if (sharing && !host.by_id && !*host.address) address=tr(T_yourdesk_host_no_address);
  int px=16;
  while (px>10 && text_width_pixels(address,px)>w-side-96) --px;
  yd_text(left,12,w-side-96,36,address,YD_GREEN,px,true);
  if (address[0] && (address==host.address || address==pairing.uid))
    control_icon_action(address_button(w),IC_COPY,T_clipboard_copy,false);
  if (sharing) {
    yd_text(left,58,id_button(w).w,36,tr(host.by_id ? T_yd_device_id:T_yourdesk_address),YD_SUB,14,false);
  } else sharing_switch(id_button(w),T_yd_use_id,host.by_id);
  sharing_switch(share_button(w),T_yd_resident,sharing);
  control_hint(share_button(w),sharing ? T_yourdesk_host_stop : T_yourdesk_host_start);
  row_label(left,98,w-side-48,26,tr(T_yd_password),DIM,1,false);
  if (sharing) {
    row_label(left,126,w-side-48,36,tr(T_yd_password_saved),INK,1,false);
  } else {
    struct ControlRect field=password_field(w);
    bool focus=yourdesk_host_editing() && window_focus()==WIN_YOURDESK_HOST;
    control_field(field.x,field.y,field.w,field.h,focus);
    char mask[64]={0};
    memset(mask,'*',strlen(pairing.draft));
    input_draw_line(field.x+8,field.y+8,field.x+field.w-8,pairing.reveal && focus ? pairing.draft:mask,
      tr(pairing.saved ? T_yd_password_saved:T_yd_password_required),focus);
    control_icon_action(password_button(w,0),IC_VISIBILITY,T_yourdesk_host_show_password,pairing.reveal);
    control_icon_action(password_button(w,1),IC_CHECK,T_yd_password_save,false);
    control_icon_action(password_button(w,2),pairing.confirm ? IC_CHECK:IC_DELETE,T_yd_password_clear,pairing.confirm);
    row_label(left,164,w-side-48,24,tr(pairing.confirm ? T_yd_password_clear:T_yd_password_hint),DIM,1,false);
  }
  int y=sharing ? 166:190;
  if (sharing && !connected) linux_activity(left,y+3,ACCENT);
  if (connected) linux_icon(IC_LINK,left,y+3,20,ACCENT,0);
  if (sharing || host.notice || pairing.failed || pairing.pending) {
    int x=left+(sharing ? 26:0);
    yd_text(x,y,w-x-24,26,tr(status),pairing.failed?YD_RED:YD_TEXT,14,true);
    y+=28;
  }
  wrap(left,y,w-24,tr(sharing ? T_yd_resident_help:host.by_id ? T_yd_id_help:T_yourdesk_host_help),y,h-10,DIM);
}
void yourdesk_host_tap(int x,int y,int w,int h) {
  (void)h;
  if (screen_share_remote_input()) return;
  if (yd_preferences_tap(x,y,w)) return;
  if (yourdesk_host_focus_input(x,y,w)) return;
  if (!yourdesk_host_enabled() && !pairing.pid) {
    if (control_contains(password_button(w,0),x,y)) {
      pairing.editing=true; pairing.confirm=false; pairing.reveal=!pairing.reveal; desktop_invalidate(); return;
    }
    if (control_contains(password_button(w,1),x,y)) { save_password(); return; }
    if (control_contains(password_button(w,2),x,y)) {
      if (pairing.confirm) { host.notice=0; settings_start("--clear-password",false); }
      else { clear_draft(); pairing.confirm=pairing.saved; host.notice=0; desktop_invalidate(); }
      return;
    }
    pairing.confirm=false;
    yourdesk_host_end_edit();
  }
  if (control_contains(share_button(w),x,y)) toggle();
  else if (!pairing.pending && !yourdesk_host_enabled() && !screen_share_remote_input() && control_contains(id_button(w),x,y)) {
    host.by_id=!host.by_id;
    host.notice=0;
    desktop_invalidate();
  } else if (control_contains(address_button(w),x,y)) {
    if (yourdesk_host_enabled() && *host.address) clipboard_copy(host.address);
    else if ((!yourdesk_host_enabled() || host.by_id) && *pairing.uid) clipboard_copy(pairing.uid);
  }
}
bool yourdesk_host_key(unsigned key,bool down,bool shift) {
  if (!down || screen_share_remote_input()) return true;
  if (key!=KEY_ESCAPE && yd_tab!=YD_SECURITY && yd_side(window_get(WIN_YOURDESK_HOST)->w-4)) return true;
  if (key==KEY_ESCAPE) {
    if (pairing.editing || pairing.confirm) { clear_draft(); host.notice=0; desktop_invalidate(); }
    else window_close(WIN_YOURDESK_HOST);
  } else if (yourdesk_host_editing()) {
    if (key==KEY_ENTER || key==KEY_KP_ENTER) save_password();
    else yourdesk_host_character(text_key(key,shift));
  } else if (key==KEY_ENTER || key==KEY_KP_ENTER || key==KEY_SPACE) toggle();
  return true;
}
void yourdesk_host_open(void) {
  yd_set_tab(YD_SECURITY);
  if (!pairing.pid && !*pairing.draft) pairing.loaded=false;
  window_open(WIN_YOURDESK_HOST);
}

void yourdesk_preferences_open(void) {
  if (window_get(WIN_YOURDESK_HOST)->open) window_open(WIN_YOURDESK_HOST);
  else { yourdesk_host_open(); yd_set_tab(YD_GENERAL); }
}
