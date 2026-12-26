#define _GNU_SOURCE
#include "remote-viewer.h"
#include "../android/android-icon.h"
#include "../input/navigation-keys.h"
#include "../ui/collection.h"
#include "../input/clipboard.h"
#include "../shell/desktop-scans.h"
#include "../shell/power.h"
#include "../ui/controls.h"
#include "../ui/input-text.h"
#include "../monitor/monitor-view.h"
#include "strings.h"
#include "../ui/surface.h"
#include "yourdesk.h"
#include "../../kernel/input.h"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

/* 各連線程序與桌面共用本機畫面和輸入格式，兩種架構皆用小端序。 */
enum { SIZE=1, PIXELS, COPY, FRAME, AUTH_ERROR, NO_DESKTOP, APPLICATION_ERROR, APPLICATION_EXIT, YD_CLIPBOARD, APPLICATION_ICON, ACCOUNT_STATUS, POINTER=1, KEY=2, REFRESH_FRAME=3, SELECT_DISPLAY=4, ROTATE_DISPLAY=5, SWITCH_APPLICATION=7 };
enum { ADDRESS_BYTES=256, PASSWORD_BYTES=64, MAX_WIDTH=4096, MAX_HEIGHT=2160 };
enum Field { ADDRESS, PASSWORD, SITE_NAME, SITE_SEARCH, SITE_GROUP };
struct Packet { uint32_t kind, x, y, w, h; };
struct StreamStats {
  uint64_t since, frames, bytes;
  unsigned fps, kib, display, count, pending, decoder;
  bool measured, can_refresh,clipboard;
  unsigned codec;
};
#ifndef YOURDESK_SETTINGS_DIR
#define YOURDESK_SETTINGS_DIR "/etc/agenticos"
#endif
#define VIEW_MODE_FILE YOURDESK_SETTINGS_DIR "/yourdesk-view.conf"

#include "yourdesk-sites.h"

struct RemoteViewer {
  unsigned page, group_top;
  bool ungrouped, library;
  char filter_group[SITE_GROUP_BYTES];
  char site_name[SITE_BYTES], query[SITE_BYTES], group_address[SITE_BYTES], group_name[SITE_BYTES];
  enum WinId window;
  const char *binary, *worker_argument, *placeholder;
  unsigned title, failed, denied, lost;
  int fd;
  pid_t worker;
  uint64_t stop_by;
  unsigned status, width, height;
  enum Field field;
  bool ready, left, moved, watch;
  bool native_size, panning;
  int grab_x, grab_y;
  struct ScrollBarInput pan[2];
  size_t origin[2];
  struct StreamStats stream;
  unsigned px, py;
  uint32_t keys[DESKTOP_SCAN_COUNT], *pixels, *pending_pixels;
  unsigned dirty_first,dirty_end;
  char address[ADDRESS_BYTES], password[PASSWORD_BYTES];
  struct Packet packet;
  size_t header_read, copied;
  uint16_t source[2];
  uint64_t clip_revision;
  char clip[CLIPBOARD_CAPACITY];
};

static struct RemoteViewer viewers[] = {
  {.window=WIN_VNC_VIEWER,.binary="/opt/agenticos/agenticos",.worker_argument="--vnc-viewer-worker",
   .placeholder="192.0.2.20:5900",.title=T_vnc_view_title,.failed=T_vnc_view_failed,
   .denied=T_vnc_view_auth_failed,.lost=T_vnc_view_lost,.fd=-1},
  {.window=WIN_YOURDESK,.binary=YOURDESK_ENGINE,
   .placeholder="192.0.2.20:47823",.title=T_yourdesk_title,.failed=T_yourdesk_connect_failed,
   .denied=T_yourdesk_auth_failed,.lost=T_yourdesk_connect_lost,.fd=-1},
  {.window=WIN_ANDROID,.binary="/opt/agenticos/agenticos",.worker_argument="--android-worker",
   .failed=T_android_failed,.lost=T_android_channel_closed,.fd=-1},
};
/* 只儲存顯示比例，不把連線資料或控制權限寫入偏好檔。 */
static bool load_native_size(void) {
  int fd=open(VIEW_MODE_FILE,O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK);
  if (fd<0) return false;
  char buf[8];
  ssize_t bytes=read(fd,buf,sizeof buf);
  close(fd);
  return bytes==7 && !memcmp(buf,"native\n",7);
}

static void save_native_size(bool native) {
  char path[]=YOURDESK_SETTINGS_DIR "/.yourdesk-view.XXXXXX";
  int fd=mkstemp(path);
  if (fd<0) return;
  const char *value=native ? "native\n":"fit\n";
  bool written=write(fd,value,strlen(value))==(ssize_t)strlen(value);
  if (close(fd) || !written || rename(path,VIEW_MODE_FILE)) unlink(path);
}

const char *yourdesk_decoder(void) {
  const struct RemoteViewer *viewer=&viewers[1];
  if (!viewer->ready) return "—";
  if (viewer->stream.codec==2)
    return viewer->stream.decoder==3 ? "HEVC · VideoToolbox":viewer->stream.decoder==1 ? "HEVC · VA-API":viewer->stream.decoder==2 ? "HEVC · NVDEC":"HEVC · CPU";
  if (viewer->stream.codec==1)
    return viewer->stream.decoder==3 ? "H.264 · VideoToolbox":viewer->stream.decoder==1 ? "H.264 · VA-API":viewer->stream.decoder==2 ? "H.264 · NVDEC":"H.264 · CPU";
  return viewer->stream.decoder==1 ? "JPEG · VA-API":viewer->stream.decoder==2 ? "JPEG · NVDEC":"JPEG · CPU";
}

struct RemoteViewer *remote_viewer(enum WinId id) {
  if (id==WIN_ANDROID) return &viewers[2];
  if (id==WIN_VNC_VIEWER) return &viewers[0];
  if (id==WIN_YOURDESK) {
    static bool loaded;
    if (!loaded) {
      viewers[1].native_size=load_native_size();
      loaded=true;
    }
    return &viewers[1];
  }
  return NULL;
}

int remote_viewer_fd(struct RemoteViewer *viewer) { return viewer->fd; }
bool remote_viewer_reaping(struct RemoteViewer *viewer) { return viewer->fd<0 && viewer->worker>0; }

/* GPU 桌布佔用索引圖層時，讓前景串流直接更新已裁切的不透明內容。
   遮擋和佈局變更會令桌面的保留區失效，此時仍由原流程重畫。 */
static struct RemoteViewer *retained_viewer;
static void paint_stream(int x,int y,int w,int h) {
  struct RemoteViewer *v=retained_viewer;
  linux_blit_rgb(x,y,w,h,v->pixels,v->width,v->height);
}
static void draw_stream(struct RemoteViewer *v,struct ControlRect view) {
  if (window_focus()!=v->window)
    linux_blit_rgb(view.x,view.y,view.w,view.h,v->pixels,v->width,v->height);
  else if (linux_layer_dma()) {
    retained_viewer=v;
    paint_stream(view.x,view.y,view.w,view.h);
    linux_retain_opaque_region(view.x,view.y,view.w,view.h,paint_stream);
  } else {
    retained_viewer=NULL;
    linux_image_blit_scaled(view.x,view.y,view.w,view.h,v->pixels,v->width,v->height);
  }
}

static void free_frame(struct RemoteViewer *viewer) {
  if (retained_viewer==viewer) retained_viewer=NULL;
  if (viewer->pixels) linux_image_detach(viewer->pixels);
  free(viewer->pending_pixels);
  viewer->pending_pixels=NULL;
  viewer->dirty_first=viewer->dirty_end=0;
  free(viewer->pixels);
  viewer->pixels=NULL;
  viewer->origin[0]=viewer->origin[1]=0;
  viewer->panning=viewer->pan[0].dragging=viewer->pan[1].dragging=false;
  viewer->width=viewer->height=0;
  viewer->ready=false;
}
// Android 目前只有一個桌面通道。保留最後一次結束狀態，不保存畫面或檔名。
struct AndroidSession {
  const char *state, *reason;
  uint64_t start, elapsed, frames, check_at;
  bool notice;
};
static struct AndroidSession android_session;

static bool android_black_frame(const struct RemoteViewer *v) {
  if (!v->ready || !v->pixels) return false;
  for (size_t i=0;i<(size_t)v->width*v->height;++i)
    if (v->pixels[i]&0xffffffu) return false;
  return true;
}

size_t android_session_status(char *out,size_t capacity) {
  const struct RemoteViewer *v=remote_viewer(WIN_ANDROID);
  const char *state=android_session.state ? android_session.state : "idle";
  const char *black="null";
  uint64_t elapsed=android_session.elapsed;
  if (v->fd>=0) {
    elapsed=hal.millis()-android_session.start;
    state="starting";
    if (v->ready && v->pixels) {
      state="streaming";
      black=android_black_frame(v) ? "true":"false";
    }
  }
  char reason[40]="null";
  if (android_session.reason) snprintf(reason,sizeof reason,"\"%s\"",android_session.reason);
  int n=snprintf(out,capacity,"{\"state\":\"%s\",\"frames\":%llu,\"width\":%u,\"height\":%u,"
                 "\"black_frame\":%s,\"elapsed_ms\":%llu,\"end_reason\":%s}",state,
                 (unsigned long long)android_session.frames,v->width,v->height,black,
                 (unsigned long long)elapsed,reason);
  return n>0 && (size_t)n<capacity ? (size_t)n : 0;
}

static void disconnect(struct RemoteViewer *viewer, unsigned status) {
  if (viewer->window==WIN_ANDROID && viewer->fd>=0) {
    android_session.notice=false;
    android_session.check_at=0;
    android_session.elapsed=hal.millis()-android_session.start;
    android_session.reason=!status ? "window_closed" : status==T_android_system_exit ? "system_exit" :
        status==T_android_done ? "process_exit" : status==T_android_channel_closed ? "channel_closed" :
        status==T_android_incompatible ? "incompatible" : status==T_android_crash ? "runtime_abort" : NULL;
    android_session.state=!status ? "closed" : status==T_android_incompatible ? "incompatible" :
        status==T_android_crash ? "crashed" : (status==T_android_done ||
        status==T_android_system_exit || status==T_android_channel_closed) ? "exited" : "failed";
  }
  if (viewer->fd>=0) {
    close(viewer->fd);
    viewer->fd=-1;
    if (viewer->worker>0) {
      if (viewer->window!=WIN_ANDROID) kill(viewer->worker,SIGTERM);
      viewer->stop_by=hal.millis()+750;
    }
  }
  if (viewer->window==WIN_YOURDESK) window_fullscreen_set(viewer->window,false);
  free_frame(viewer);
  viewer->stream=(struct StreamStats){0};
  viewer->header_read=viewer->copied=0;
  explicit_bzero(viewer->clip,sizeof viewer->clip);
  viewer->left=viewer->moved=false;
  memset(viewer->keys,0,sizeof viewer->keys);
  explicit_bzero(viewer->password,sizeof viewer->password);
  if (viewer->library) viewer->field=ADDRESS;
  viewer->page=0;
  viewer->status=status;
  desktop_invalidate();
}
void remote_viewer_close(struct RemoteViewer *viewer) {
  disconnect(viewer, 0);
  if (viewer->window==WIN_YOURDESK) site_confirm=0;
  viewer->field=ADDRESS;
}

static bool send_message(struct RemoteViewer *viewer, const void *bytes,size_t length) {
  if (viewer->fd<0) return false;
  ssize_t n;
  do n=send(viewer->fd,bytes,length,MSG_NOSIGNAL|MSG_DONTWAIT); while (n<0 && errno==EINTR);
  if (n==(ssize_t)length) return true;
  disconnect(viewer, viewer->lost);
  return false;
}
static bool send_pointer(struct RemoteViewer *viewer, unsigned x,unsigned y,unsigned buttons) {
  const struct Packet pointer={POINTER,x,y,buttons,viewer->stream.display};
  return send_message(viewer, &pointer,sizeof pointer);
}
static bool send_clipboard(struct RemoteViewer *viewer,bool paste) {
  if (viewer->window!=WIN_YOURDESK || !viewer->ready || !viewer->stream.clipboard || viewer->watch || screen_guard_active() ||
      (!paste && viewer->clip_revision==clipboard_files.revision)) return true;
  viewer->clip_revision=clipboard_files.revision;
  struct { struct Packet header; char text[CLIPBOARD_CAPACITY]; } msg;
  uint64_t revision;
  if (!clipboard_paste_versioned(msg.text,&revision) || (!paste && !revision)) return true;
  size_t length=strlen(msg.text);
  msg.header=(struct Packet){YD_CLIPBOARD,(uint32_t)length,0,0,viewer->stream.display};
  bool ok=send_message(viewer,&msg,sizeof msg.header+length);
  explicit_bzero(msg.text,length);
  return ok;
}
static bool send_key(struct RemoteViewer *viewer, uint32_t key,bool down,unsigned scan,bool repeat) {
  uint32_t raw=0;
  if (viewer->window==WIN_YOURDESK) {
    const uint32_t *keys=viewer->keys;
    unsigned mods=(keys[KEY_LEFT_SHIFT]||keys[KEY_RIGHT_SHIFT]) |
      ((keys[KEY_LEFT_CTRL]||keys[KEY_RIGHT_CTRL])<<1) |
      ((keys[KEY_LEFT_ALT]||keys[KEY_RIGHT_ALT])<<2) |
      ((keys[KEY_LEFT_SUPER]||keys[KEY_RIGHT_SUPER])<<3);
    raw=scan|(mods<<8)|((unsigned)repeat<<16);
    if (down && !repeat && ((scan==KEY_PASTE && (mods&14)==2) || (scan==KEY_INSERT && mods==1)) &&
        !send_clipboard(viewer,true)) return false;
  }
  const struct Packet event={KEY,key,down,raw,viewer->stream.display};
  return send_message(viewer, &event,sizeof event);
}
void remote_viewer_cancel_input(struct RemoteViewer *viewer) {
  if (viewer->fd<0) return;
  viewer->panning=viewer->pan[0].dragging=viewer->pan[1].dragging=false;
  if (viewer->left) send_pointer(viewer, viewer->px,viewer->py,0);
  viewer->left=viewer->moved=false;
  for (unsigned scan=0; scan<sizeof viewer->keys/sizeof *viewer->keys; ++scan) {
    uint32_t symbol=viewer->keys[scan];
    if (!symbol) continue;
    viewer->keys[scan]=0;
    if (!send_key(viewer, symbol,false,scan,false)) break;
  }
}

static void reap(struct RemoteViewer *viewer) {
  if (viewer->worker<=0) return;
  errno=0;
  if (waitpid(viewer->worker,NULL,WNOHANG)>0 || errno==ECHILD) {
    viewer->worker=0;
    viewer->stop_by=0;
  } else if (viewer->stop_by && hal.millis()>=viewer->stop_by) {
    kill(viewer->worker,SIGKILL);
    viewer->stop_by=0;
  }
}
static void site_select(struct RemoteViewer *v,const struct SavedSite *site) {
  explicit_bzero(v->password,sizeof v->password);
  strcpy(v->address,site->address);
  strcpy(v->site_name,site->label);
  v->field=PASSWORD;
  v->status=0;
  input_caret_reset();
  desktop_invalidate();
}
static void site_save(struct RemoteViewer *v);
static void site_finish_group(struct RemoteViewer *v,bool save) {
  v->status=save ? site_set_group(v->group_address,*v->group_name ? v->group_name:NULL):0;
  if (!v->status) v->field=SITE_SEARCH;
  desktop_invalidate();
}
static void site_filter_changed(void);
#include "yourdesk-library.h"

void android_rotate(void) {
  struct RemoteViewer *v=remote_viewer(WIN_ANDROID);
  if (!v->ready || v->fd<0) return;
  remote_viewer_cancel_input(v);
  const struct Packet rotate={ROTATE_DISPLAY,0,0,0,0};
  send_message(v,&rotate,sizeof rotate);
}

static char android_path[4096];
static const char google_helper[]="/opt/agenticos/accounts/Google.apk";
static const char google_state[]="/etc/agenticos/android-google-link";
static int link_status=-1;
bool android_account_available(void) { return access(google_helper,R_OK)==0; }
void android_account_open(void) {
  if (!screen_guard_active() && android_account_available()) android_open(google_helper);
}
unsigned android_account_label(void) {
  if (link_status<0) {
    char value=0;
    int fd=open(google_state,O_RDONLY|O_CLOEXEC|O_NONBLOCK|O_NOFOLLOW);
    if (fd>=0) { if (read(fd,&value,1)!=1) value=0; close(fd); }
    link_status=value=='2' ? 2 : value=='1' ? 1:0;
  }
  return link_status==2 ? T_google_key_token:link_status==1 ? T_google_key_link:T_google_key_open;
}
// 僅保存 Android 保管項目的狀態。無法以這個狀態授權或讀出任何帳號資料。
static void update_account_status(unsigned state) {
  if (state>2 || strcmp(android_path,google_helper)) return;
  link_status=(int)state;
  char tmp[]="/etc/agenticos/.android-link-XXXXXX";
  int fd=mkstemp(tmp);
  if (fd>=0) {
    char value='0'+state;
    bool ok=write(fd,&value,1)==1 && !fsync(fd);
    if (close(fd) || !ok || rename(tmp,google_state)) unlink(tmp);
  }
  desktop_invalidate();
}
static uint8_t android_rgba[ANDROID_ICON_BYTES];
bool android_window_icon(int x,int y,int size) {
  return android_icon_draw(android_path,x,y,size);
}
const char *android_window_title(void) {
  static char title[sizeof android_path];
  const char *file=strrchr(android_path,'/');
  if (!file || !file[1]) return "Android";
  strcpy(title,file+1);
  char *dot=strrchr(title,'.');
  if (dot && dot!=title) *dot=0;
  return title;
}

bool android_open(const char *path) {
  if (!path || path[0]!='/' || strlen(path)>=sizeof android_path) return false;
  struct RemoteViewer *v=remote_viewer(WIN_ANDROID);
  reap(v);
  if (v->worker>0 || v->fd>=0) {
    window_open(WIN_ANDROID);
    if (!strcmp(android_path,path)) return true;
    struct { struct Packet header;char id[256]; } request;
    int n=android_shortcut(path,request.id);
    if (!n || v->fd<0 || !v->ready) return false;
    request.header=(struct Packet){SWITCH_APPLICATION,(uint32_t)n,0,0,0};
    if (!send_message(v,&request,sizeof request.header+(size_t)n)) return false;
    strcpy(android_path,path);
    desktop_invalidate();
    return true;
  }
  strcpy(android_path,path);
  char *args[]={(char *)v->binary,(char *)v->worker_argument,(char *)path,NULL};
  v->worker=desktop_start_helper(v->binary,args,&v->fd,false);
  android_session=(struct AndroidSession){.start=hal.millis(),.state=v->worker<0 ? "failed":"starting"};
  v->status=v->worker<0 ? T_android_failed : T_android_start;
  window_open(WIN_ANDROID);
  desktop_invalidate();
  return v->worker>=0;
}

bool remote_viewer_accept(struct RemoteViewer *viewer) {
  if (viewer->window==WIN_ANDROID) return false;
  if (viewer->window==WIN_YOURDESK && viewer->fd<0 && (viewer->library || viewer->page)) {
    if (viewer->page==YD_EDIT) { yd_save(viewer); desktop_invalidate(); return false; }
    if (viewer->page==YD_HOME) {
      if (viewer->field==SITE_SEARCH) {
        struct SiteResults m=yd_matches(viewer);
        if (m.count!=1) return false;
        site_select(viewer,&sites.items[m.index[0]]);
      }
      char address[SITE_BYTES];
      if (!site_address(viewer->address,address)) {
        viewer->status=T_yd_site_invalid;
      } else {
        strcpy(viewer->address,address);
        unsigned index=site_find(address);
        strcpy(viewer->site_name,index<sites.count?sites.items[index].label:"");
        viewer->status=0;
        viewer->page=YD_LOGIN;
        viewer->field=PASSWORD;
        input_caret_reset();
      }
      desktop_invalidate();
      return false;
    }
  }
  if (viewer->fd<0 && viewer->field==SITE_GROUP) { site_finish_group(viewer,true); return false; }
  if (viewer->window==WIN_YOURDESK) site_confirm=0;
  if (viewer->fd<0 && viewer->field==SITE_SEARCH) {
    sites_load();
    struct SiteResults matches=site_search(viewer->query);
    if (matches.count==1) site_select(viewer,&sites.items[matches.index[0]]);
    return false;
  }
  if (viewer->fd<0 && viewer->field==SITE_NAME) { site_save(viewer); return false; }
  if (viewer->fd>=0) { disconnect(viewer, 0); return true; }
  reap(viewer);
  if (!*viewer->address || viewer->worker>0) return false;
  if (viewer->window==WIN_YOURDESK && access(viewer->binary,X_OK)) {
    disconnect(viewer,T_yourdesk_install_backend);
    return true;
  }
  char *args[]={(char *)viewer->binary,(char *)viewer->worker_argument,NULL};
  viewer->worker=desktop_start_helper(viewer->binary,args,&viewer->fd,false);
  if (viewer->worker<0) { disconnect(viewer, viewer->failed); return true; }
  struct { char address[ADDRESS_BYTES], password[PASSWORD_BYTES]; } config;
  memcpy(config.address,viewer->address,sizeof config.address);
  memcpy(config.password,viewer->password,sizeof config.password);
  explicit_bzero(viewer->password,sizeof viewer->password);
  bool sent=send_message(viewer, &config,sizeof config);
  if (sent && viewer->window==WIN_YOURDESK) {
    const struct Packet capabilities={.kind=YD_CLIPBOARD};
    sent=send_message(viewer,&capabilities,sizeof capabilities);
  }
  explicit_bzero(config.password,sizeof config.password);
  if (sent) {
    viewer->status=T_wifi_connecting_notice;
    desktop_invalidate();
  }
  return true;
}

static bool fit(struct RemoteViewer *viewer, uint32_t x,uint32_t y,uint32_t w,uint32_t h) {
  return viewer->pixels && x<viewer->width && y<viewer->height && w && h &&
      w<=viewer->width-x && h<=viewer->height-y;
}
static bool resize(struct RemoteViewer *viewer, struct Packet p) {
  if (!p.w || p.w>MAX_WIDTH || !p.h || p.h>MAX_HEIGHT) return false;
  free_frame(viewer);
  viewer->pixels=calloc((size_t)p.w*p.h,sizeof *viewer->pixels);
  if (!viewer->pixels) return false;
  if (viewer->window==WIN_ANDROID) {
    android_session.notice=false;
    android_session.check_at=0;
    viewer->pending_pixels=calloc((size_t)p.w*p.h,sizeof *viewer->pixels);
    if (!viewer->pending_pixels) { free_frame(viewer); return false; }
    viewer->dirty_first=p.h;
  }
  viewer->width=p.w;
  viewer->height=p.h;
  if (viewer->window==WIN_ANDROID) window_android_content_size(p.w,p.h);
  return true;
}
static void copy_rect(struct RemoteViewer *viewer, struct Packet p) {
  uint32_t *buffer=viewer->pending_pixels ? viewer->pending_pixels : viewer->pixels;
  const bool back=p.y>viewer->source[1];
  for (unsigned i=0;i<p.h;++i) {
    unsigned row=back ? p.h-1-i : i;
    uint32_t *from=buffer+(size_t)(viewer->source[1]+row)*viewer->width+viewer->source[0];
    uint32_t *to=buffer+(size_t)(p.y+row)*viewer->width+p.x;
    memmove(to,from,p.w*sizeof *to);
  }
}

/* 每輪限制拷貝量，避免大型畫格讓點擊或重畫停頓。 */
static void receive_updates(struct RemoteViewer *viewer) {
  size_t budget=256*1024;
  while (budget && viewer->fd>=0) {
    if (viewer->header_read<sizeof viewer->packet) {
      ssize_t n=recv(viewer->fd,(char *)&viewer->packet+viewer->header_read,
                     sizeof viewer->packet-viewer->header_read,MSG_DONTWAIT);
      if (n<0 && (errno==EAGAIN || errno==EINTR)) return;
      if (n<=0) break;
      viewer->header_read+=(size_t)n;
      budget=budget>(size_t)n ? budget-(size_t)n : 0;
      if (viewer->header_read<sizeof viewer->packet) continue;
    }
    struct Packet p=viewer->packet;
    if (p.kind==YD_CLIPBOARD && viewer->window==WIN_YOURDESK && p.x && p.x<sizeof viewer->clip) {
      ssize_t n=recv(viewer->fd,viewer->clip+viewer->copied,p.x-viewer->copied,MSG_DONTWAIT);
      if (n<0 && (errno==EAGAIN || errno==EINTR)) return;
      if (n<=0) break;
      viewer->copied+=(size_t)n;
      budget=budget>(size_t)n ? budget-(size_t)n : 0;
      if (viewer->copied<p.x) continue;
      viewer->clip[p.x]=0;
      if (viewer->ready && !viewer->watch && !screen_guard_active() && clipboard_copy(viewer->clip))
        viewer->clip_revision=clipboard_files.revision;
      explicit_bzero(viewer->clip,p.x);
    } else if (p.kind==ACCOUNT_STATUS && viewer->window==WIN_ANDROID) {
      update_account_status(p.x);
    } else if (p.kind==APPLICATION_ICON && viewer->window==WIN_ANDROID &&
               p.w==ANDROID_ICON_EDGE && p.h==ANDROID_ICON_EDGE) {
      ssize_t n=recv(viewer->fd,android_rgba+viewer->copied,sizeof android_rgba-viewer->copied,MSG_DONTWAIT);
      if (n<0 && (errno==EAGAIN || errno==EINTR)) return;
      if (n<=0) break;
      viewer->copied+=(size_t)n;
      budget=budget>(size_t)n ? budget-(size_t)n : 0;
      if (viewer->copied<sizeof android_rgba) continue;
      android_icon_update(android_path,android_rgba);
    } else if (p.kind==SIZE) {
      if (!resize(viewer, p)) break;
    } else if (p.kind==APPLICATION_EXIT && viewer->window==WIN_ANDROID && p.x<=1) {
      disconnect(viewer,p.x ? T_android_system_exit : T_android_done);
      return;
    } else if (p.kind==APPLICATION_ERROR && viewer->window==WIN_ANDROID) {
      disconnect(viewer,p.x==2 ? T_android_incompatible : T_android_crash);
      return;
    } else if (p.kind==AUTH_ERROR) {
      disconnect(viewer, viewer->denied);
      return;
    } else if (p.kind==NO_DESKTOP && viewer->window==WIN_YOURDESK) {
      disconnect(viewer,T_yourdesk_no_desktop);
      return;
    } else if (p.kind==FRAME) {
      if (!viewer->pixels) break;
      if (viewer->window==WIN_YOURDESK) {
        struct StreamStats *stream=&viewer->stream;
        if (p.w>p.h || p.h>65535 || (p.h && !p.w)) break;
        bool changed=stream->display!=p.w;
        if (changed) {
          remote_viewer_cancel_input(viewer);
          viewer->origin[0]=viewer->origin[1]=0;
        }
        if (viewer->fd<0) return;
        if (!viewer->ready || changed || stream->count!=p.h || stream->can_refresh!=(bool)(p.y&1) || (p.y&2) ||
            stream->decoder!=((p.y>>2)&3) || stream->codec!=((p.y>>4)&3))
          desktop_invalidate();
        stream->clipboard=(p.y&64)!=0;
        stream->can_refresh=(p.y&1)!=0;
        stream->decoder=(p.y>>2)&3;
        stream->codec=(p.y>>4)&3;
        stream->display=p.w;
        stream->count=p.h;
        if (p.y&2) stream->pending=0;
        if (!stream->since) stream->since=hal.millis();
        ++stream->frames;
        stream->bytes+=p.x;
        if (p.x) stream->measured=true;
      }
      /* 工作程序可分多輪送達同一幀，完成後才將變更列交給桌面。 */
      unsigned first=0, length=0;
      if (viewer->pending_pixels && viewer->dirty_first<viewer->dirty_end) {
        first=viewer->dirty_first*viewer->width;
        length=(viewer->dirty_end-viewer->dirty_first)*viewer->width;
        memcpy(viewer->pixels+first,viewer->pending_pixels+first,length*sizeof *viewer->pixels);
        viewer->dirty_first=viewer->height;
        viewer->dirty_end=0;
      }
      if (viewer->window==WIN_ANDROID) {
        // 僅檢查停在首幀的啟動過程，影片中的黑色過場不觸發。
        android_session.check_at=++android_session.frames==1 ? hal.millis()+12000 : 0;
        if (android_session.notice) {
          android_session.notice=false;
          desktop_invalidate();
        }
      }
      if (window_content_visible(viewer->window)) {
        /* 保留完整提交的變更列，合成器可合併同次更新。未緩衝的串流仍同步整張圖層。 */
        const bool retained=viewer->ready && window_focus()==viewer->window &&
            (linux_refresh_image_layer_range(viewer->pixels,viewer->pixels,viewer->width*viewer->height,first,length) ||
             (retained_viewer==viewer && !viewer->native_size && linux_refresh_opaque_region(paint_stream)));
        if (!retained) desktop_invalidate();
      }
      if (!viewer->ready) viewer->clip_revision=clipboard_files.revision;
      viewer->ready=true;
      viewer->status=0;
    } else if (p.kind==PIXELS || p.kind==COPY) {
      if (!fit(viewer, p.x,p.y,p.w,p.h)) break;
      uint32_t *buffer=viewer->pixels;
      if (viewer->pending_pixels) {
        buffer=viewer->pending_pixels;
        if (p.y<viewer->dirty_first) viewer->dirty_first=p.y;
        if (p.y+p.h>viewer->dirty_end) viewer->dirty_end=p.y+p.h;
      }
      const size_t row_bytes=p.w*sizeof *viewer->pixels;
      size_t count, total;
      void *out;
      if (p.kind==PIXELS) {
        const size_t row=viewer->copied/row_bytes, col=viewer->copied%row_bytes;
        out=(char *)(buffer+(p.y+row)*viewer->width+p.x)+col;
        count=row_bytes-col;
        total=row_bytes*p.h;
        if (p.w==viewer->width) count=total-viewer->copied;
      } else {
        out=(char *)viewer->source+viewer->copied;
        total=sizeof viewer->source;
        count=total-viewer->copied;
      }
      if (!budget) return;
      ssize_t n=recv(viewer->fd,out,count<budget ? count : budget,MSG_DONTWAIT);
      if (n<0 && (errno==EAGAIN || errno==EINTR)) return;
      if (n<=0) break;
      viewer->copied+=(size_t)n;
      budget-=(size_t)n;
      if (viewer->copied<total) continue;
      if (p.kind==COPY) {
        if (!fit(viewer, viewer->source[0],viewer->source[1],p.w,p.h)) break;
        copy_rect(viewer, p);
      }
    } else break;
    viewer->copied=viewer->header_read=0;
  }
  if (budget && viewer->fd>=0) disconnect(viewer, viewer->ready ? viewer->lost : viewer->failed);
}
/* 只統計接收完成的影格及壓縮影像大小，靜止時也要歸零。 */
static void sample_stream(struct RemoteViewer *viewer,uint64_t now) {
  struct StreamStats *stream=&viewer->stream;
  uint64_t elapsed=now-stream->since;
  if (!stream->since || elapsed<1000) return;
  unsigned fps=(unsigned)((stream->frames*1000+elapsed/2)/elapsed);
  unsigned kib=(unsigned)(stream->bytes*1000/elapsed/1024);
  if ((stream->fps!=fps || stream->kib!=kib) && window_content_visible(viewer->window))
    desktop_invalidate();
  stream->fps=fps;
  stream->kib=kib;
  stream->frames=stream->bytes=0;
  stream->since=now;
}

void remote_viewer_poll(struct RemoteViewer *viewer, short events,bool active) {
  reap(viewer);
  if (!active) {
    if (viewer->fd>=0 || *viewer->password) remote_viewer_close(viewer);
    return;
  }
  if (window_focus()!=viewer->window) remote_viewer_cancel_input(viewer);
  if (viewer->fd>=0 && events) receive_updates(viewer);
  if (viewer->watch || screen_guard_active()) viewer->clip_revision=clipboard_files.revision;
  else if (viewer->fd>=0 && window_focus()==viewer->window) send_clipboard(viewer,false);
  if (viewer->window==WIN_ANDROID && android_session.check_at && hal.millis()>=android_session.check_at) {
    android_session.check_at=0;
    if (android_black_frame(viewer)) {
      android_session.notice=true;
      linux_image_detach(viewer->pixels);
      desktop_invalidate();
    }
  }
  if (viewer->stream.since) sample_stream(viewer,hal.millis());
}

static struct ControlRect action(int w) { return (struct ControlRect){w-54,10,42,36}; }
static struct ControlRect local_id_copy(int w) {
  return (struct ControlRect){w<540 ? w-148:380,6,38,32};
}
static struct ControlRect share_action(int w) { return (struct ControlRect){w-102,10,42,36}; }
static struct ControlRect watch_action(int w) { return (struct ControlRect){w-150,10,42,36}; }
static struct ControlRect refresh_action(int w) { return (struct ControlRect){w-198,10,42,36}; }
/* 顯示編號從 1 開始，0 保留給尚未提供螢幕資訊的主機。 */
static unsigned display_number(const struct StreamStats *stream,unsigned slot) {
  if (stream->count<=4) return slot+1;
  unsigned first=stream->display>1 ? stream->display-1 : 1;
  if (first>stream->count-3) first=stream->count-3;
  return first+slot;
}
static struct ControlRect display_action(const struct StreamStats *stream,int w,unsigned slot) {
  int right=stream->can_refresh ? refresh_action(w).x : watch_action(w).x;
  int slots=stream->count>4 ? 4 : (int)stream->count;
  int step=40;
  if (slots>0 && right-40*slots<52) {
    step=(right-52)/slots;
    if (step<26) step=26;
  }
  return (struct ControlRect){right-step*(slots-(int)slot),10,step-4,36};
}
static struct ControlRect zoom_action(const struct StreamStats *stream,int w) {
  int right=stream->count>1 ? display_action(stream,w,0).x :
            stream->can_refresh ? refresh_action(w).x : watch_action(w).x;
  return (struct ControlRect){right-48,10,42,36};
}
static struct ControlRect fullscreen_action(const struct StreamStats *stream,int w) {
  struct ControlRect button=zoom_action(stream,w);
  button.x-=48;
  return button;
}
/* 水平軸交換座標，共用桌面的捲軸位置和拖曳計算。 */
static struct ScrollBar pan_bar(struct RemoteViewer *v,struct ControlRect box,int axis) {
  if (axis==0) return scroll_bar((struct ControlRect){box.y+box.h,box.x,14,box.w},
                                 v->width,box.w,v->origin[0]);
  return scroll_bar((struct ControlRect){box.x+box.w,box.y,14,box.h},
                     v->height,box.h,v->origin[1]);
}
static struct ControlRect field_box(enum Field field,int w,bool yourdesk) {
  if (field==SITE_GROUP) return (struct ControlRect){16,176,w-128,32};
  if (field==SITE_SEARCH) return (struct ControlRect){16,176,w-246,32};
  int half=(w-92)/2;
  if (field==SITE_NAME) return (struct ControlRect){28+half,130,w-92-half,36};
  return (struct ControlRect){16,58+72*(int)field,yourdesk && field==PASSWORD ? half:w-32,36};
}
static struct ControlRect site_save_button(int w) { return (struct ControlRect){w-58,130,42,36}; }
static struct ControlRect site_arrow(int w,bool next) {
  return (struct ControlRect){w-(next?58:106),176,42,32};
}
static struct ControlRect site_clear(int w) { return (struct ControlRect){w-224,176,34,32}; }
static void site_filter_changed(void) {
  site_page=site_confirm=0;
  input_caret_reset();
  desktop_invalidate();
}
static struct ListView site_list(int w,int h,unsigned count) {
  struct ListView list=list_view((struct ControlRect){16,214,w-32,h-218},40);
  if (list.rows && site_page*(unsigned)list.rows>=count) site_page=0;
  return list;
}
static struct ControlRect site_row_button(struct ControlRect row,bool secondary) {
  return (struct ControlRect){row.x+row.w-(secondary?86:42),row.y+4,38,32};
}
static struct ControlRect site_group_button(struct ControlRect row) {
  return (struct ControlRect){row.x+row.w-130,row.y+4,38,32};
}
static void site_draw(struct RemoteViewer *v,int w,int h) {
  sites_load();
  control_icon_action(site_save_button(w),IC_BOOKMARK,T_yd_site_save,false);
  if (h<210) return;
  if (v->field==SITE_GROUP) {
    struct ControlRect box=field_box(SITE_GROUP,w,true);
    bool active=window_focus()==v->window;
    control_field(box.x,box.y,box.w,box.h,active);
    input_draw_line(box.x+8,box.y+7,box.x+box.w-8,v->group_name,tr(T_yd_group_empty),active);
    control_icon_action(site_arrow(w,false),IC_CLOSE,T_cancel_action,false);
    control_icon_action(site_arrow(w,true),IC_CHECK,T_yd_group_save,true);
    unsigned i=site_find(v->group_address);
    if (h>=250) row_label(16,214,w-32,32,i<sites.count ? sites.items[i].label:v->group_address,INK,1,false);
    if (h>=282) row_label(16,246,w-32,32,v->group_address,DIM,1,false);
    return;
  }
  struct SiteResults matches=site_search(v->query);
  struct ListView list=site_list(w,h,matches.count);
  struct ControlRect search=field_box(SITE_SEARCH,w,true);
  bool focus=v->field==SITE_SEARCH && window_focus()==v->window;
  control_field(search.x,search.y,search.w,search.h,focus);
  input_draw_line(search.x+8,search.y+7,search.x+search.w-8,v->query,tr(T_yd_site_search),focus);
  if (*v->query) control_icon_action(site_clear(w),IC_CLOSE,T_hint_clear_search,false);
  if (list.rows && !matches.count)
    row_label(16,214,w-32,40,tr(sites_failed ? T_yd_site_io:*v->query ? T_yd_site_empty:T_yd_site_list),DIM,1,false);
  if (!list.rows) return;
  unsigned first=site_page*list.rows;
  if (matches.count>(unsigned)list.rows) {
    char page[24];
    snprintf(page,sizeof page,"%u / %u",site_page+1,1+(matches.count-1)/list.rows);
    row_label(w-182,176,72,32,page,DIM,1,false);
    if (first) control_icon_action(site_arrow(w,false),IC_BACK,T_previous,false);
    if (first+list.rows<matches.count) control_icon_action(site_arrow(w,true),IC_FORWARD,T_next,false);
  }
  for (int n=0;n<list.rows && first+n<matches.count;++n) {
    unsigned i=matches.index[first+n];
    const struct SavedSite *site=&sites.items[i];
    struct ControlRect row=list_view_row(list,n);
    bool confirm=site_confirm==i+1;
    list_view_row_draw(row,confirm || !strcmp(v->address,site->address),n%2);
    int span=row.w-(confirm ? 100:144), name=span*2/5;
    if (!confirm) control_icon_action(site_group_button(row),IC_FOLDER,T_yd_group,*site->group!=0);
    if (!confirm && *site->group) {
      int split=span>=400 ? span/3:span/2;
      row_label(row.x+8,row.y,split-6,row.h,site->label,INK,1,false);
      row_label(row.x+8+split,row.y,split-6,row.h,site->group,DIM,1,false);
      if (span>=400) row_label(row.x+8+2*split,row.y,span-2*split,row.h,site->address,DIM,1,false);
    } else {
      row_label(row.x+8,row.y,name-6,row.h,site->label,INK,1,false);
      row_label(row.x+8+name,row.y,span-name,row.h,confirm ? tr(T_yd_site_confirm):site->address,DIM,1,false);
    }
    if (confirm) control_icon_action(site_row_button(row,true),IC_CLOSE,T_cancel_action,false);
    else if (i) control_icon_action(site_row_button(row,true),IC_UP,T_yd_site_first,false);
    control_icon_action(site_row_button(row,false),confirm ? IC_CHECK:IC_DELETE,
                        confirm ? T_yd_site_confirm:T_delete_action,confirm);
  }
}
static void site_save(struct RemoteViewer *v) {
  v->status=site_change(v->address,v->site_name);
  if (!v->status) {
    v->status=T_yd_site_saved;
    char address[SITE_BYTES];
    if (site_address(v->address,address)) strcpy(v->address,address);
  }
  desktop_invalidate();
}
static bool site_tap(struct RemoteViewer *v,int x,int y,int w,int h) {
  sites_load();
  if (v->field==SITE_GROUP) {
    if (control_contains(site_arrow(w,true),x,y)) site_finish_group(v,true);
    else if (control_contains(site_arrow(w,false),x,y)) site_finish_group(v,false);
    else if (y<176) { site_finish_group(v,false); return false; }
    return true;
  }
  unsigned confirming=site_confirm;
  site_confirm=0;
  if (confirming) desktop_invalidate();
  if (*v->query && control_contains(site_clear(w),x,y)) {
    v->query[0]=0;
    v->field=SITE_SEARCH;
    site_filter_changed();
    return true;
  }
  if (control_contains(site_save_button(w),x,y)) { site_save(v); return true; }
  struct SiteResults matches=site_search(v->query);
  struct ListView list=site_list(w,h,matches.count);
  if (!list.rows) return false;
  unsigned first=site_page*list.rows;
  int hit=list_view_hit(list,x,y);
  if (first && control_contains(site_arrow(w,false),x,y)) --site_page;
  else if (first+list.rows<matches.count && control_contains(site_arrow(w,true),x,y)) ++site_page;
  else if (hit>=0 && first+hit<matches.count) {
    unsigned i=matches.index[first+hit];
    struct ControlRect row=list_view_row(list,hit);
    const struct SavedSite *site=&sites.items[i];
    if (control_contains(site_row_button(row,false),x,y)) {
      if (confirming==i+1) v->status=site_change(site->address,NULL);
      else site_confirm=i+1;
    } else if ((confirming==i+1 || i) && control_contains(site_row_button(row,true),x,y)) {
      if (confirming!=i+1) v->status=site_first(site->address);
    } else if (confirming!=i+1 && control_contains(site_group_button(row),x,y)) {
      strcpy(v->group_address,site->address);
      strcpy(v->group_name,site->group);
      v->field=SITE_GROUP;
      v->status=0;
      input_caret_reset();
    } else {
      site_select(v,site);
    }
  } else return false;
  desktop_invalidate();
  return true;
}
static struct ControlRect viewport(struct RemoteViewer *viewer, int w,int h) {
  if (!viewer->ready || w<=8 || h<=54) return (struct ControlRect){0};
  int top=viewer->window==WIN_ANDROID ? 0 : 50;
  int width=viewer->window==WIN_ANDROID ? w:w-8;
  int height=viewer->window==WIN_ANDROID ? h:h-top-4;
  if (viewer->native_size) {
    if (width<=42 || height<=42) return (struct ControlRect){0};
    int sw=(int)viewer->width, sh=(int)viewer->height;
    bool vertical=sh>height, horizontal=sw>width;
    if (vertical && sw>width-14) horizontal=true;
    if (horizontal && sh>height-14) vertical=true;
    if (vertical) width-=14;
    if (horizontal) height-=14;
    if (width>sw) width=sw;
    if (height>sh) height=sh;
    viewer->origin[0]=scroll_step(viewer->origin[0],sw-width,0);
    viewer->origin[1]=scroll_step(viewer->origin[1],sh-height,0);
    return (struct ControlRect){(w-width-(vertical?14:0))/2,
        50+(h-50-height-(horizontal?14:0))/2,width,height};
  }
  if ((uint64_t)width*viewer->height>(uint64_t)height*viewer->width)
    width=(int)((uint64_t)height*viewer->width/viewer->height);
  else height=(int)((uint64_t)width*viewer->height/viewer->width);
  return (struct ControlRect){(w-width)/2,top+(h-top-height)/2,width,height};
}
static struct ControlRect android_notice_box(int w,int h) {
  if (!android_session.notice || w<220 || h<104) return (struct ControlRect){0};
  int span=w<464 ? w-24 : 440;
  return (struct ControlRect){(w-span)/2,h-92,span,76};
}
static struct ControlRect android_notice_close(struct ControlRect box) {
  return (struct ControlRect){box.x+box.w-46,box.y+20,36,36};
}

void remote_viewer_draw(struct RemoteViewer *viewer, int w,int h) {
  if (viewer->window==WIN_ANDROID) {
    if (!viewer->ready) {
      if (viewer->fd>=0) linux_activity(12,h/2-8,ACCENT);
      bool ended=viewer->fd<0 && viewer->status && h>=96;
      int y=h/2-(ended ? 30:16);
      row_label(38,y,w-48,32,tr(viewer->status ? viewer->status:T_android_done),DIM,1,false);
      if (ended) {
        char line[128];
        snprintf(line,sizeof line,tr(T_android_ended),(unsigned long long)android_session.frames,
                 (unsigned long long)(android_session.elapsed/1000));
        row_label(38,y+32,w-48,26,line,DIM,1,false);
      }
      return;
    }
    struct ControlRect view=viewport(viewer,w,h);
    if (!view.w || !view.h) return;
    struct ControlRect box=android_notice_box(w,h);
    if (box.w) {
      rounded(view.x,view.y,view.w,view.h,0,0xff000000u);
      control_card(box.x,box.y,box.w,box.h);
      row_label(box.x+14,box.y+7,box.w-66,30,tr(T_android_black),INK,1,false);
      row_label(box.x+14,box.y+37,box.w-66,30,tr(T_android_first_frame),DIM,1,false);
      control_icon_action(android_notice_close(box),IC_CLOSE,T_android_dismiss,false);
    } else draw_stream(viewer,view);
    return;
  }
  if (viewer->window==WIN_YOURDESK && !viewer->ready) {
    viewer->library=w>=600;
    if (viewer->library || viewer->page) { yd_library(viewer,w,h); return; }
  }
  const struct ControlRect button=action(w);
  const bool yourdesk=viewer->window==WIN_YOURDESK;
  const int right=yourdesk ? share_action(w).x : button.x;
  if (yourdesk) control_icon_action(share_action(w),viewer->fd<0 ? IC_SETTINGS:IC_DISPLAY,T_yourdesk_host_title,yourdesk_host_enabled());
  control_icon_action(button,viewer->fd<0 ? IC_LINK : IC_CLOSE,
                      viewer->fd<0 ? T_connect : viewer->ready ? T_vnc_view_disconnect : T_cancel_action,false);
  if (viewer->ready) {
    int limit=right;
    if (yourdesk) {
      const struct StreamStats *stream=&viewer->stream;
      control_icon_action(watch_action(w),IC_LOCK,T_yourdesk_watch,viewer->watch);
      limit=watch_action(w).x;
      if (stream->can_refresh) {
        control_icon_action(refresh_action(w),IC_RELOAD,T_yourdesk_refresh,false);
        limit=refresh_action(w).x;
      }
      if (stream->count>1) {
        for (unsigned i=0;i<stream->count && i<4;++i) {
          struct ControlRect box=display_action(stream,w,i);
          unsigned number=display_number(stream,i);
          bool selected=number==stream->display;
          control_face(box.x,box.y,box.w,box.h,selected);
          if (number==stream->pending) linux_activity(box.x+9,box.y+9,ACCENT);
          else {
            char caption[12];
            snprintf(caption,sizeof caption,"%u",number);
            control_fit_caption(box,caption,selected ? ON_ACCENT : INK,linux_font_pixels(15),true);
          }
        }
        limit=display_action(stream,w,0).x;
      }
      struct ControlRect zoom=zoom_action(stream,w);
      if (zoom.x>=4) {
        control_face(zoom.x,zoom.y,zoom.w,zoom.h,viewer->native_size);
        control_fit_caption(zoom,"1:1",viewer->native_size ? ON_ACCENT : INK,linux_font_pixels(15),true);
        limit=zoom.x;
      }
      struct ControlRect expand=fullscreen_action(stream,w);
      if (expand.x>=4) {
        bool full=window_fullscreen_id()==viewer->window;
        control_icon_action(expand,full ? IC_EXIT_FULLSCREEN:IC_FULLSCREEN,
                            full ? T_exit_fullscreen:T_hint_fullscreen,false);
        limit=expand.x;
      }
      char info[80];
      if (stream->measured)
        snprintf(info,sizeof info,"%u FPS · %u KiB/s",stream->fps,stream->kib);
      else snprintf(info,sizeof info,"%u FPS",stream->fps);
      int span=text_width_pixels(info,16)+22;
      if (limit<90) limit=0;
      else if (limit-span<120) {
        if (viewer->watch) row_label(14,10,limit-22,36,tr(T_yourdesk_watch),ACCENT,1,false);
        else row_label(14,10,limit-22,36,info,DIM,1,false);
        limit=0;
      } else {
        limit-=span;
        row_label(limit,10,span-6,36,info,DIM,1,false);
      }
    }
    if (limit>24) row_label(14,10,limit-24,36,viewer->watch ? tr(T_yourdesk_watch) : viewer->address,
                            viewer->watch ? ACCENT : INK,1,false);
    const struct ControlRect view=viewport(viewer, w,h);
    /* 桌面的保留影像圖層由前景視窗使用。背景畫面直接合成到畫布。 */
    if (viewer->native_size) {
      if (!view.w || !view.h) return;
      linux_image_blit_region(view.x,view.y,view.w,view.h,viewer->pixels,viewer->width*viewer->height,
          viewer->origin[1]*viewer->width+viewer->origin[0],viewer->width,window_focus()==viewer->window);
      for (int axis=0;axis<2;++axis) {
        struct ScrollBar bar=pan_bar(viewer,view,axis);
        if (!bar.last) continue;
        struct ControlRect t=bar.thumb;
        unsigned color=viewer->pan[axis].dragging ? ACCENT : DIM;
        if (axis) rounded(t.x+4,t.y,6,t.h,3,color);
        else rounded(t.y,t.x+4,t.h,6,3,color);
      }
    } else draw_stream(viewer,view);
    return;
  }
  if (viewer->fd>=0) linux_activity(13,16,ACCENT);
  if (yourdesk && viewer->fd<0) {
    const char *uid=yourdesk_local_id();
    struct ControlRect copy=local_id_copy(w);
    row_label(16,6,76,32,tr(T_yd_my_id),DIM,1,false);
    row_label(94,6,copy.x-96,32,uid,INK,1,false);
    if (strlen(uid)==27) control_icon_action(copy,IC_COPY,T_clipboard_copy,false);
    if (right>475) row_label(copy.x+46,6,right-copy.x-50,32,
      tr(viewer->status ? viewer->status:yourdesk_sharing_label()),yourdesk_host_enabled()?ACCENT:DIM,1,false);
  } else row_label(viewer->fd>=0 ? 40 : 14,10,right-49,36,
            tr(viewer->status ? viewer->status : viewer->title),DIM,1,false);
  for (enum Field field=ADDRESS; field<=(yourdesk && viewer->fd<0 ? SITE_NAME:PASSWORD); ++field) {
    const struct ControlRect box=field_box(field,w,yourdesk);
    bool focused=viewer->fd<0 && viewer->field==field && window_focus()==viewer->window;
    const unsigned address=viewer->window==WIN_YOURDESK ? T_yourdesk_address : T_vnc_view_address;
    label(box.x,box.y-21,tr(field==ADDRESS ? address : field==SITE_NAME ? T_yd_site_name:T_password),DIM,1,box.x+box.w);
    control_field(box.x,box.y,box.w,box.h,focused);
    char mask[PASSWORD_BYTES];
    size_t length=strlen(viewer->password);
    memset(mask,'*',length);
    mask[length]=0;
    input_draw_line(box.x+9,box.y+9,box.x+box.w-9,field==ADDRESS ? viewer->address : field==SITE_NAME ? viewer->site_name:mask,
      field==ADDRESS ? viewer->placeholder : NULL,focused);
  }
  if (yourdesk && viewer->fd<0) site_draw(viewer,w,h);
}
bool remote_viewer_focus_input(struct RemoteViewer *viewer, int x,int y,int w) {
  if (viewer->fd>=0) return false;
  bool yourdesk=viewer->window==WIN_YOURDESK;
  if (yourdesk && (w>=600 || viewer->page)) return yd_focus(viewer,x,y,w);
  if (viewer->field==SITE_GROUP && y>=176) return control_contains(field_box(SITE_GROUP,w,true),x,y);
  for (enum Field field=ADDRESS;field<=(yourdesk ? SITE_SEARCH:PASSWORD);++field) {
    if (!control_contains(field_box(field,w,yourdesk),x,y)) continue;
    viewer->field=field;
    input_caret_reset();
    return true;
  }
  return false;
}
bool remote_viewer_editing(struct RemoteViewer *viewer) { return viewer->window!=WIN_ANDROID && viewer->fd<0; }
const char *remote_viewer_copy_text(struct RemoteViewer *viewer) {
  if (!remote_viewer_editing(viewer) || viewer->field==PASSWORD) return NULL;
  if (viewer->field==SITE_GROUP) return viewer->group_name;
  if (viewer->field==SITE_SEARCH) return viewer->query;
  return viewer->field==SITE_NAME ? viewer->site_name : viewer->address;
}
unsigned remote_viewer_caption(struct RemoteViewer *viewer) {
  if (viewer->field==SITE_GROUP) return T_yd_group;
  if (viewer->field==SITE_SEARCH) return T_yd_site_search;
  if (viewer->field==SITE_NAME) return T_yd_site_name;
  if (viewer->field==PASSWORD) return T_password;
  return viewer->window==WIN_YOURDESK ? T_yourdesk_address : T_vnc_view_address;
}
void remote_viewer_character(struct RemoteViewer *viewer, char c) {
  if (!remote_viewer_editing(viewer)) return;
  if (viewer->field>=SITE_NAME) {
    char *field=viewer->field==SITE_GROUP ? viewer->group_name:viewer->field==SITE_NAME ? viewer->site_name:viewer->query;
    size_t n=strlen(field);
    if (c=='\b' && n) {
      do --n; while (n && (field[n]&0xc0)==0x80);
      field[n]=0;
    } else if (c>=32 && c<127 && n+1<(viewer->field==SITE_GROUP ? SITE_GROUP_BYTES:SITE_BYTES)) {
      field[n]=c;
      field[n+1]=0;
    }
    viewer->status=0;
    if (viewer->field==SITE_SEARCH) { site_filter_changed(); return; }
    input_caret_reset();
    desktop_invalidate();
    return;
  }
  const bool secret=viewer->field==PASSWORD;
  if (!secret && viewer->window==WIN_YOURDESK && (c=='\b' || (c>=32 && c<127))) {
    explicit_bzero(viewer->password,sizeof viewer->password);
    viewer->status=0;
  }
  char *text=secret ? viewer->password : viewer->address;
  size_t length=strlen(text), capacity=secret ? sizeof viewer->password : sizeof viewer->address;
  if (c=='\b' && length) text[length-1]=0;
  else if (c>=32 && c<127 && length+1<capacity) { text[length]=c; text[length+1]=0; }
  input_caret_reset();
  desktop_invalidate();
}

bool remote_viewer_paste_name(struct RemoteViewer *v,const char *text) {
  if (v->fd>=0 || v->field<SITE_NAME) return false;
  char *field=v->field==SITE_GROUP ? v->group_name:v->field==SITE_NAME ? v->site_name:v->query;
  if (!site_label_valid(text) || strlen(text)+strlen(field)>=(v->field==SITE_GROUP ? SITE_GROUP_BYTES:SITE_BYTES))
    v->status=T_yd_site_invalid;
  else {
    strcat(field,text);
    if (v->field==SITE_SEARCH) site_filter_changed();
    v->status=0;
    input_caret_reset();
  }
  desktop_invalidate();
  return true;
}

static bool locate(struct RemoteViewer *viewer, int x,int y,int w,int h,bool clamp) {
  if (viewer->watch || viewer->stream.pending || viewer->pan[0].dragging || viewer->pan[1].dragging) return false;
  const struct ControlRect box=viewport(viewer, w,h);
  if (!box.w || !box.h || (!clamp && !control_contains(box,x,y))) return false;
  x-=box.x;
  y-=box.y;
  x=x<0 ? 0 : x>=box.w ? box.w-1 : x;
  y=y<0 ? 0 : y>=box.h ? box.h-1 : y;
  unsigned px=viewer->native_size ? viewer->origin[0]+x : (unsigned)((uint64_t)x*viewer->width/(unsigned)box.w);
  unsigned py=viewer->native_size ? viewer->origin[1]+y : (unsigned)((uint64_t)y*viewer->height/(unsigned)box.h);
  const bool move=!viewer->moved || viewer->px!=px || viewer->py!=py;
  viewer->px=px;
  viewer->py=py;
  viewer->moved=true;
  return move || !clamp;
}
static bool set_native_size(struct RemoteViewer *v,bool native) {
  if (v->native_size==native) return true;
  remote_viewer_cancel_input(v);
  if (!v->ready) return false;
  v->native_size=native;
  if (v->window==WIN_YOURDESK) save_native_size(native);
  desktop_invalidate();
  return true;
}

static bool set_view_fullscreen(struct RemoteViewer *v,bool enabled) {
  if ((window_fullscreen_id()==v->window)==enabled) return true;
  if (windows_switcher_active() || window_focus()!=v->window) return false;
  remote_viewer_cancel_input(v);
  return v->ready && window_fullscreen_set(v->window,enabled);
}

static bool select_display(struct RemoteViewer *v,unsigned target) {
  struct StreamStats *s=&v->stream;
  if (!target || target>s->count || s->pending) return false;
  if (target==s->display) return true;
  remote_viewer_cancel_input(v);
  const struct Packet request={.kind=SELECT_DISPLAY,.x=target,.h=s->display};
  if (!send_message(v,&request,sizeof request)) return false;
  s->pending=target;
  desktop_invalidate();
  return true;
}

static bool refresh_frame(struct RemoteViewer *v) {
  const struct Packet request={.kind=REFRESH_FRAME};
  return v->stream.can_refresh && send_message(v,&request,sizeof request);
}

size_t yourdesk_view_request(const char *action,char *out,size_t capacity) {
  struct RemoteViewer *v=remote_viewer(WIN_YOURDESK);
  if (!strcmp(action,"sites") || !strncmp(action,"sites\t",6) || !strncmp(action,"save\t",5) || !strncmp(action,"group\t",6) || !strncmp(action,"ungroup\t",8)
      || !strncmp(action,"first\t",6) || !strncmp(action,"remove\t",7))
    return site_request(action,out,capacity);
  if (strcmp(action,"status")) {
    if (!v->ready) return 0;
    if (!strcmp(action,"fit") || !strcmp(action,"native")) {
      if (!set_native_size(v,action[0]=='n')) return 0;
    } else if (!strcmp(action,"fullscreen") || !strcmp(action,"windowed")) {
      if (!set_view_fullscreen(v,action[0]=='f')) return 0;
    } else if (!strcmp(action,"refresh")) {
      if (!refresh_frame(v)) return 0;
    } else if (!strncmp(action,"display:",8)) {
      const char *id=action+8;
      if (*id<'1' || *id>'9' || strlen(id)>5 || id[strspn(id,"0123456789")]) return 0;
      if (!select_display(v,(unsigned)strtoul(id,NULL,10))) return 0;
    } else return 0;
  }
  const struct StreamStats *s=&v->stream;
  char rate[16]="null";
  char encoder[48]="null";
  if (yourdesk_encoder()) snprintf(encoder,sizeof encoder,"\"%s\"",yourdesk_encoder());
  if (s->measured) snprintf(rate,sizeof rate,"%u",s->kib);
  int n=snprintf(out,capacity,
      "{\"state\":\"%s\",\"mode\":\"%s\",\"view_only\":%s,\"width\":%u,\"height\":%u,"
      "\"display\":%u,\"display_count\":%u,\"pending\":%u,\"fps\":%u,\"kib_per_second\":%s,"
      "\"fullscreen\":%s,\"can_refresh\":%s,\"refresh_requested\":%s,\"host_state\":\"%s\",\"host_mode\":\"%s\",\"decoder\":%s,\"codec\":%s,\"host_encoder\":%s}",
      v->ready ? "connected" : v->fd>=0 ? "connecting" : "disconnected",
      v->native_size ? "native":"fit",v->watch ? "true":"false",v->width,v->height,
      s->display,s->count,s->pending,s->fps,rate,window_fullscreen_id()==v->window ? "true":"false",s->can_refresh ? "true":"false",
      !strcmp(action,"refresh") ? "true":"false",yourdesk_host_state(),yourdesk_host_mode(),
      !v->ready ? "null":s->decoder==3 && s->codec ? "\"VideoToolbox\"":s->decoder==1 ? "\"VA-API\"":s->decoder==2 ? "\"NVDEC\"":"\"CPU\"", !v->ready ? "null":s->codec==2 ? "\"HEVC\"":s->codec==1 ? "\"H.264\"":"\"JPEG\"",encoder);
  return n>0 && (size_t)n<capacity ? (size_t)n : 0;
}

void remote_viewer_tap(struct RemoteViewer *viewer, int x,int y,int w,int h) {
  if (viewer->window==WIN_ANDROID) {
    struct ControlRect box=android_notice_box(w,h);
    if (box.w && control_contains(box,x,y)) {
      if (control_contains(android_notice_close(box),x,y)) {
        android_session.notice=false;
        desktop_invalidate();
      }
      return;
    }
    if (locate(viewer,x,y,w,h,false)) viewer->left=send_pointer(viewer,viewer->px,viewer->py,1);
    return;
  }
  if (viewer->window==WIN_YOURDESK && viewer->fd>=0 && !viewer->ready && (w>=600 || viewer->page)) {
    if (control_contains((struct ControlRect){w/2-60,(h-222)/2+171,120,34},x,y)) disconnect(viewer,0);
    return;
  }
  if (viewer->window==WIN_YOURDESK && viewer->fd<0 && (w>=600 || viewer->page)) {
    viewer->library=w>=600;
    yd_tap(viewer,x,y,w,h);
    return;
  }
  if (viewer->window==WIN_YOURDESK && viewer->fd<0 && control_contains(local_id_copy(w),x,y)) {
    const char *uid=yourdesk_local_id();
    if (strlen(uid)==27) clipboard_copy(uid);
    return;
  }
  if (viewer->window==WIN_YOURDESK && control_contains(share_action(w),x,y)) { site_confirm=0; yourdesk_host_open(); return; }
  if (control_contains(action(w),x,y)) {
    if (viewer->field>=SITE_NAME) viewer->field=PASSWORD;
    remote_viewer_accept(viewer);
    return;
  }
  if (viewer->fd<0 && viewer->window==WIN_YOURDESK && site_tap(viewer,x,y,w,h)) return;
  if (viewer->ready && viewer->window==WIN_YOURDESK) {
    struct StreamStats *stream=&viewer->stream;
    struct ControlRect zoom=zoom_action(stream,w);
    struct ControlRect expand=fullscreen_action(stream,w);
    if (expand.x>=4 && control_contains(expand,x,y)) {
      set_view_fullscreen(viewer,window_fullscreen_id()!=viewer->window);
      return;
    }
    if (zoom.x>=4 && control_contains(zoom,x,y)) {
      set_native_size(viewer,!viewer->native_size);
      return;
    }
    if (viewer->native_size) {
      struct ControlRect box=viewport(viewer,w,h);
      if (viewer->watch && !stream->pending && control_contains(box,x,y)) {
        viewer->panning=true;
        viewer->grab_x=x;
        viewer->grab_y=y;
        return;
      }
      for (int axis=0;axis<2;++axis) {
        if (scroll_bar_press(pan_bar(viewer,box,axis),&viewer->pan[axis],
                             axis ? x:y,axis ? y:x,hal.millis(),&viewer->origin[axis])) {
          desktop_invalidate();
          return;
        }
      }
    }
    if (stream->count>1) {
      for (unsigned i=0;i<stream->count && i<4;++i) {
        if (!control_contains(display_action(stream,w,i),x,y)) continue;
        select_display(viewer,display_number(stream,i));
        return;
      }
    }
    if (control_contains(watch_action(w),x,y)) {
      remote_viewer_cancel_input(viewer);
      viewer->watch=!viewer->watch;
      desktop_invalidate();
      return;
    }
    if (viewer->stream.can_refresh && control_contains(refresh_action(w),x,y)) {
      refresh_frame(viewer);
      return;
    }
  }
  if (remote_viewer_focus_input(viewer, x,y,w)) return;
  if (locate(viewer, x,y,w,h,false)) viewer->left=send_pointer(viewer, viewer->px,viewer->py,1);
}
static void pan_view(struct RemoteViewer *v,struct ControlRect box,int dx,int dy) {
  if (!box.w || !box.h) return;
  size_t x=scroll_step(v->origin[0],scroll_last(v->width,box.w),dx);
  size_t y=scroll_step(v->origin[1],scroll_last(v->height,box.h),dy);
  if (x==v->origin[0] && y==v->origin[1]) return;
  v->origin[0]=x;
  v->origin[1]=y;
  desktop_invalidate();
}

bool remote_viewer_drag(struct RemoteViewer *viewer, int x,int y,int w,int h,bool down) {
  if (viewer->panning) {
    pan_view(viewer,viewport(viewer,w,h),viewer->grab_x-x,viewer->grab_y-y);
    viewer->grab_x=x;
    viewer->grab_y=y;
    viewer->panning=down;
    return true;
  }
  for (int axis=0;axis<2;++axis) {
    if (!viewer->pan[axis].dragging) continue;
    scroll_bar_motion(pan_bar(viewer,viewport(viewer,w,h),axis),&viewer->pan[axis],
                      axis ? y:x,down,hal.millis(),&viewer->origin[axis]);
    desktop_invalidate();
    return true;
  }
  if (!viewer->left) return false;
  bool move=locate(viewer, x,y,w,h,true);
  if (move || !down) viewer->left=send_pointer(viewer, viewer->px,viewer->py,down ? 1u : 0u) && down;
  return true;
}
void remote_viewer_hover(struct RemoteViewer *viewer, int x,int y,int w,int h) {
  const unsigned px=viewer->px, py=viewer->py;
  const bool moved=viewer->moved;
  if (!viewer->left && locate(viewer, x,y,w,h,false) && (!moved || px!=viewer->px || py!=viewer->py))
    send_pointer(viewer, viewer->px,viewer->py,0);
}
bool remote_viewer_context(struct RemoteViewer *viewer, int x,int y,int w,int h) {
  if (viewer->left || !locate(viewer, x,y,w,h,false)) return false;
  return send_pointer(viewer, viewer->px,viewer->py,4) && send_pointer(viewer, viewer->px,viewer->py,0);
}
void remote_viewer_wheel(struct RemoteViewer *viewer, int x,int y,int w,int h,int lines) {
  if (viewer->library && viewer->fd<0 && !viewer->page && y>=144) {
    if (x<yd_left(w)) {
      if (lines>0 && viewer->group_top) viewer->group_top--;
      if (lines<0 && viewer->group_top+((unsigned)h-176)/34<yd_groups().n) viewer->group_top++;
    } else {
      if (lines>0 && site_page) site_page--;
      if (lines<0 && (site_page+1)*yd_rows(h)<yd_matches(viewer).count) site_page++;
    }
    site_confirm=0; desktop_invalidate(); return;
  }
  if (viewer->watch && viewer->native_size && !viewer->stream.pending) {
    struct ControlRect box=viewport(viewer,w,h);
    if (control_contains(box,x,y) && !viewer->panning) {
      int limit=LINUX_WHEEL_STEPS_MAX*LINUX_WHEEL_LINES;
      int delta=lines>limit ? limit : lines < -limit ? -limit : lines;
      pan_view(viewer,box,0,delta*24);
    }
    return;
  }
  if (!locate(viewer, x,y,w,h,false) || !lines) return;
  const unsigned held=viewer->left ? 1u : 0u;
  const unsigned direction=lines>0 ? 16u : 8u;
  const unsigned count=(unsigned)(abs(lines)+LINUX_WHEEL_LINES-1)/LINUX_WHEEL_LINES;
  for (unsigned i=0;i<count && i<LINUX_WHEEL_STEPS_MAX;++i)
    if (!send_pointer(viewer, viewer->px,viewer->py,held|direction) || !send_pointer(viewer, viewer->px,viewer->py,held)) break;
}

static uint32_t keysym(unsigned scan,bool shift) {
  unsigned navigation = navigation_keysym(scan);
  if (navigation) return navigation;
  switch (scan) {
  case KEY_LEFT_SHIFT: return 0xffe1;
  case KEY_RIGHT_SHIFT: return 0xffe2;
  case KEY_LEFT_CTRL: return 0xffe3;
  case KEY_RIGHT_CTRL: return 0xffe4;
  case KEY_CAPSLOCK: return 0xffe5;
  case KEY_LEFT_ALT: return 0xffe9;
  case KEY_RIGHT_ALT: return 0xffea;
  case KEY_LEFT_SUPER: return 0xffeb;
  case KEY_RIGHT_SUPER: return 0xffec;
  default: return (unsigned char)text_key(scan,shift);
  }
}
bool yourdesk_keyboard_active(void) {
  struct RemoteViewer *viewer=remote_viewer(WIN_YOURDESK);
  return viewer->ready && !viewer->watch && viewer->fd>=0;
}
bool remote_viewer_key(struct RemoteViewer *viewer, unsigned key,bool down,bool shift,bool modified) {
  if (viewer->ready) {
    if (viewer->watch || viewer->stream.pending || !desktop_scan_supported(key)) return true;
    uint32_t symbol=viewer->keys[key];
    bool repeat=down && symbol;
    if (down && !symbol) {
      symbol=keysym(key,shift && viewer->window!=WIN_YOURDESK);
      if (!symbol && viewer->window==WIN_YOURDESK) symbol=0x10000u+key;
    }
    viewer->keys[key]=down ? symbol : 0;
    if (symbol) send_key(viewer, symbol,down,key,repeat);
    return true;
  }
  if (viewer->window==WIN_ANDROID || !down || modified) return true;
  if (key==KEY_ESCAPE) {
    if (viewer->fd<0 && viewer->page) { yd_close_sheet(viewer); return true; }
    if (viewer->fd<0 && viewer->field==SITE_GROUP) { site_finish_group(viewer,false); return true; }
    if (viewer->window==WIN_YOURDESK && site_confirm) {
      site_confirm=0;
      desktop_invalidate();
      return true;
    }
    if (viewer->fd<0 && viewer->field==SITE_SEARCH && *viewer->query) {
      viewer->query[0]=0;
      site_filter_changed();
      return true;
    }
    if (viewer->fd>=0) disconnect(viewer, 0);
    else window_close(viewer->window);
  } else if (viewer->fd<0) {
    if (key==KEY_ENTER || key==KEY_KP_ENTER) remote_viewer_accept(viewer);
    else if (key==KEY_TAB && (viewer->library || viewer->page)) {
      if (viewer->page==YD_EDIT)
        viewer->field=viewer->field==ADDRESS ? SITE_NAME:viewer->field==SITE_NAME ? SITE_GROUP:ADDRESS;
      else if (viewer->page==YD_HOME) viewer->field=viewer->field==ADDRESS?SITE_SEARCH:ADDRESS;
      input_caret_reset(); desktop_invalidate();
    }
    else if (key==KEY_TAB) { viewer->field=(viewer->field+1)%(viewer->window==WIN_YOURDESK ? 4:2); input_caret_reset(); desktop_invalidate(); }
    else remote_viewer_character(viewer, text_key(key,shift));
  }
  return true;
}

bool yourdesk_original_size(void) { return remote_viewer(WIN_YOURDESK)->native_size; }
void yourdesk_toggle_size(void) {
  struct RemoteViewer *v=remote_viewer(WIN_YOURDESK);
  if (v->ready) set_native_size(v,!v->native_size);
  else { v->native_size=!v->native_size; save_native_size(v->native_size); }
  desktop_invalidate();
}
