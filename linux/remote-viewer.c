#define _GNU_SOURCE
#include "remote-viewer.h"
#include "collection.h"
#include "controls.h"
#include "input-text.h"
#include "monitor-view.h"
#include "strings.h"
#include "surface.h"
#include "yourdesk.h"
#include "../kernel/input.h"
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

/* 各連線程序與桌面共用本機畫面和輸入格式，兩種架構皆用小端序。 */
enum { SIZE=1, PIXELS, COPY, FRAME, AUTH_ERROR, NO_DESKTOP, POINTER=1, KEY=2 };
enum { ADDRESS_BYTES=256, PASSWORD_BYTES=64, MAX_WIDTH=4096, MAX_HEIGHT=2160 };
enum Field { ADDRESS, PASSWORD };
struct Packet { uint32_t kind, x, y, w, h; };
struct RemoteViewer {
  enum WinId window;
  const char *binary, *worker_argument, *placeholder;
  unsigned title, failed, denied, lost;
  int fd;
  pid_t worker;
  uint64_t stop_by;
  unsigned status, width, height;
  enum Field field;
  bool ready, left, moved;
  unsigned px, py;
  uint32_t keys[128], *pixels;
  char address[ADDRESS_BYTES], password[PASSWORD_BYTES];
  struct Packet packet;
  size_t header_read, copied;
  uint16_t source[2];
};

static struct RemoteViewer viewers[] = {
  {.window=WIN_VNC_VIEWER,.binary="/opt/agenticos/agenticos",.worker_argument="--vnc-viewer-worker",
   .placeholder="192.0.2.20:5900",.title=T_vnc_view_title,.failed=T_vnc_view_failed,
   .denied=T_vnc_view_auth_failed,.lost=T_vnc_view_lost,.fd=-1},
  {.window=WIN_YOURDESK,.binary=YOURDESK_ENGINE,
   .placeholder="192.0.2.20:47823",.title=T_yourdesk_title,.failed=T_yourdesk_connect_failed,
   .denied=T_yourdesk_auth_failed,.lost=T_yourdesk_connect_lost,.fd=-1},
};
struct RemoteViewer *remote_viewer(enum WinId id) {
  if (id==WIN_VNC_VIEWER) return &viewers[0];
  if (id==WIN_YOURDESK) return &viewers[1];
  return NULL;
}

int remote_viewer_fd(struct RemoteViewer *viewer) { return viewer->fd; }
bool remote_viewer_reaping(struct RemoteViewer *viewer) { return viewer->fd<0 && viewer->worker>0; }

static void free_frame(struct RemoteViewer *viewer) {
  if (viewer->pixels) linux_image_detach(viewer->pixels);
  free(viewer->pixels);
  viewer->pixels=NULL;
  viewer->width=viewer->height=0;
  viewer->ready=false;
}
static void disconnect(struct RemoteViewer *viewer, unsigned status) {
  if (viewer->fd>=0) {
    close(viewer->fd);
    viewer->fd=-1;
    if (viewer->worker>0) {
      kill(viewer->worker,SIGTERM);
      viewer->stop_by=hal.millis()+750;
    }
  }
  free_frame(viewer);
  viewer->header_read=viewer->copied=0;
  viewer->left=viewer->moved=false;
  memset(viewer->keys,0,sizeof viewer->keys);
  explicit_bzero(viewer->password,sizeof viewer->password);
  viewer->status=status;
  desktop_invalidate();
}
void remote_viewer_close(struct RemoteViewer *viewer) {
  disconnect(viewer, 0);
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
  const struct Packet pointer={POINTER,x,y,buttons,0};
  return send_message(viewer, &pointer,sizeof pointer);
}
static bool send_key(struct RemoteViewer *viewer, uint32_t key,bool down) {
  const struct Packet event={KEY,key,down,0,0};
  return send_message(viewer, &event,sizeof event);
}
void remote_viewer_cancel_input(struct RemoteViewer *viewer) {
  if (viewer->fd<0) return;
  if (viewer->left) send_pointer(viewer, viewer->px,viewer->py,0);
  viewer->left=viewer->moved=false;
  for (unsigned scan=0; scan<sizeof viewer->keys/sizeof *viewer->keys; ++scan) {
    uint32_t symbol=viewer->keys[scan];
    if (!symbol) continue;
    viewer->keys[scan]=0;
    if (!send_key(viewer, symbol,false)) break;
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
bool remote_viewer_accept(struct RemoteViewer *viewer) {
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
  viewer->width=p.w;
  viewer->height=p.h;
  return true;
}
static void copy_rect(struct RemoteViewer *viewer, struct Packet p) {
  const bool back=p.y>viewer->source[1];
  for (unsigned i=0;i<p.h;++i) {
    unsigned row=back ? p.h-1-i : i;
    uint32_t *from=viewer->pixels+(size_t)(viewer->source[1]+row)*viewer->width+viewer->source[0];
    uint32_t *to=viewer->pixels+(size_t)(p.y+row)*viewer->width+p.x;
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
    if (p.kind==SIZE) {
      if (!resize(viewer, p)) break;
    } else if (p.kind==AUTH_ERROR) {
      disconnect(viewer, viewer->denied);
      return;
    } else if (p.kind==NO_DESKTOP && viewer->window==WIN_YOURDESK) {
      disconnect(viewer,T_yourdesk_no_desktop);
      return;
    } else if (p.kind==FRAME) {
      if (!viewer->pixels) break;
      if (window_content_visible(viewer->window)) {
        const bool retained=viewer->ready && window_focus()==viewer->window &&
            linux_refresh_image_layer(viewer->pixels,viewer->pixels,viewer->width*viewer->height);
        if (!retained) desktop_invalidate();
      }
      viewer->ready=true;
      viewer->status=0;
    } else if (p.kind==PIXELS || p.kind==COPY) {
      if (!fit(viewer, p.x,p.y,p.w,p.h)) break;
      const size_t row_bytes=p.w*sizeof *viewer->pixels;
      size_t count, total;
      void *out;
      if (p.kind==PIXELS) {
        const size_t row=viewer->copied/row_bytes, col=viewer->copied%row_bytes;
        out=(char *)(viewer->pixels+(p.y+row)*viewer->width+p.x)+col;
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
void remote_viewer_poll(struct RemoteViewer *viewer, short events,bool active) {
  reap(viewer);
  if (!active) {
    if (viewer->fd>=0 || *viewer->password) remote_viewer_close(viewer);
    return;
  }
  if (window_focus()!=viewer->window) remote_viewer_cancel_input(viewer);
  if (viewer->fd>=0 && events) receive_updates(viewer);
}

static struct ControlRect action(int w) { return (struct ControlRect){w-54,10,42,36}; }
static struct ControlRect share_action(int w) { return (struct ControlRect){w-102,10,42,36}; }
static struct ControlRect field_box(enum Field field,int w) {
  return (struct ControlRect){16,58+72*(int)field,w-32,36};
}
static struct ControlRect viewport(struct RemoteViewer *viewer, int w,int h) {
  if (!viewer->ready || w<=8 || h<=54) return (struct ControlRect){0};
  int width=w-8, height=h-54;
  if ((uint64_t)width*viewer->height>(uint64_t)height*viewer->width)
    width=(int)((uint64_t)height*viewer->width/viewer->height);
  else height=(int)((uint64_t)width*viewer->height/viewer->width);
  return (struct ControlRect){(w-width)/2,50+(h-50-height)/2,width,height};
}
void remote_viewer_draw(struct RemoteViewer *viewer, int w,int h) {
  const struct ControlRect button=action(w);
  const bool yourdesk=viewer->window==WIN_YOURDESK;
  const int right=yourdesk ? share_action(w).x : button.x;
  if (yourdesk) control_icon_action(share_action(w),IC_DISPLAY,T_yourdesk_host_title,yourdesk_host_sharing());
  control_icon_action(button,viewer->fd<0 ? IC_LINK : IC_CLOSE,
                      viewer->fd<0 ? T_connect : viewer->ready ? T_vnc_view_disconnect : T_cancel_action,false);
  if (viewer->ready) {
    row_label(14,10,right-24,36,viewer->address,INK,1,false);
    const struct ControlRect view=viewport(viewer, w,h);
    /* 桌面的保留影像圖層由前景視窗使用。背景畫面直接合成到畫布。 */
    if (window_focus()==viewer->window)
      linux_image_blit_scaled(view.x,view.y,view.w,view.h,viewer->pixels,viewer->width,viewer->height);
    else linux_blit_rgb(view.x,view.y,view.w,view.h,viewer->pixels,viewer->width,viewer->height);
    return;
  }
  if (viewer->fd>=0) linux_activity(13,16,ACCENT);
  row_label(viewer->fd>=0 ? 40 : 14,10,right-49,36,
            tr(viewer->status ? viewer->status : viewer->title),DIM,1,false);
  for (enum Field field=ADDRESS; field<=PASSWORD; ++field) {
    const struct ControlRect box=field_box(field,w);
    bool focused=viewer->fd<0 && viewer->field==field && window_focus()==viewer->window;
    const unsigned address=viewer->window==WIN_YOURDESK ? T_yourdesk_address : T_vnc_view_address;
    label(box.x,box.y-21,tr(field==ADDRESS ? address : T_password),DIM,1,w-16);
    control_field(box.x,box.y,box.w,box.h,focused);
    char mask[PASSWORD_BYTES];
    size_t length=strlen(viewer->password);
    memset(mask,'*',length);
    mask[length]=0;
    input_draw_line(box.x+9,box.y+9,box.x+box.w-9,field==ADDRESS ? viewer->address : mask,
      field==ADDRESS ? viewer->placeholder : NULL,focused);
  }
}
bool remote_viewer_focus_input(struct RemoteViewer *viewer, int x,int y,int w) {
  if (viewer->fd>=0) return false;
  for (enum Field field=ADDRESS;field<=PASSWORD;++field) {
    if (!control_contains(field_box(field,w),x,y)) continue;
    viewer->field=field;
    input_caret_reset();
    return true;
  }
  return false;
}
bool remote_viewer_editing(struct RemoteViewer *viewer) { return viewer->fd<0; }
const char *remote_viewer_copy_text(struct RemoteViewer *viewer) {
  return remote_viewer_editing(viewer) && viewer->field==ADDRESS ? viewer->address : NULL;
}
unsigned remote_viewer_caption(struct RemoteViewer *viewer) {
  if (viewer->field==PASSWORD) return T_password;
  return viewer->window==WIN_YOURDESK ? T_yourdesk_address : T_vnc_view_address;
}
void remote_viewer_character(struct RemoteViewer *viewer, char c) {
  if (!remote_viewer_editing(viewer)) return;
  const bool secret=viewer->field==PASSWORD;
  char *text=secret ? viewer->password : viewer->address;
  size_t length=strlen(text), capacity=secret ? sizeof viewer->password : sizeof viewer->address;
  if (c=='\b' && length) text[length-1]=0;
  else if (c>=32 && c<127 && length+1<capacity) { text[length]=c; text[length+1]=0; }
  input_caret_reset();
  desktop_invalidate();
}

static bool locate(struct RemoteViewer *viewer, int x,int y,int w,int h,bool clamp) {
  const struct ControlRect box=viewport(viewer, w,h);
  if (!box.w || !box.h || (!clamp && !control_contains(box,x,y))) return false;
  x-=box.x;
  y-=box.y;
  x=x<0 ? 0 : x>=box.w ? box.w-1 : x;
  y=y<0 ? 0 : y>=box.h ? box.h-1 : y;
  unsigned px=(unsigned)((uint64_t)x*viewer->width/(unsigned)box.w);
  unsigned py=(unsigned)((uint64_t)y*viewer->height/(unsigned)box.h);
  const bool move=!viewer->moved || viewer->px!=px || viewer->py!=py;
  viewer->px=px;
  viewer->py=py;
  viewer->moved=true;
  return move || !clamp;
}
void remote_viewer_tap(struct RemoteViewer *viewer, int x,int y,int w,int h) {
  if (viewer->window==WIN_YOURDESK && control_contains(share_action(w),x,y)) { yourdesk_host_open(); return; }
  if (control_contains(action(w),x,y)) { remote_viewer_accept(viewer); return; }
  if (remote_viewer_focus_input(viewer, x,y,w)) return;
  if (locate(viewer, x,y,w,h,false)) viewer->left=send_pointer(viewer, viewer->px,viewer->py,1);
}
bool remote_viewer_drag(struct RemoteViewer *viewer, int x,int y,int w,int h,bool down) {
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
  if (!locate(viewer, x,y,w,h,false) || !lines) return;
  const unsigned held=viewer->left ? 1u : 0u;
  const unsigned direction=lines>0 ? 16u : 8u;
  const unsigned count=(unsigned)(abs(lines)+LINUX_WHEEL_LINES-1)/LINUX_WHEEL_LINES;
  for (unsigned i=0;i<count && i<LINUX_WHEEL_STEPS_MAX;++i)
    if (!send_pointer(viewer, viewer->px,viewer->py,held|direction) || !send_pointer(viewer, viewer->px,viewer->py,held)) break;
}

static uint32_t keysym(unsigned scan,bool shift) {
  if (scan>=KEY_F1 && scan<=KEY_F10) return 0xffbeu+scan-KEY_F1;
  if (scan==KEY_F11 || scan==KEY_F12) return 0xffc8u+scan-KEY_F11;
  switch (scan) {
  case KEY_ESCAPE: return 0xff1b;
  case KEY_BACKSPACE: return 0xff08;
  case KEY_TAB: return 0xff09;
  case KEY_ENTER: case KEY_KP_ENTER: return 0xff0d;
  case KEY_HOME: return 0xff50;
  case KEY_LEFT: return 0xff51;
  case KEY_UP: return 0xff52;
  case KEY_RIGHT: return 0xff53;
  case KEY_DOWN: return 0xff54;
  case KEY_PAGEUP: return 0xff55;
  case KEY_PAGEDOWN: return 0xff56;
  case KEY_END: return 0xff57;
  case KEY_INSERT: return 0xff63;
  case KEY_DELETE: return 0xffff;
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
bool remote_viewer_key(struct RemoteViewer *viewer, unsigned key,bool down,bool shift,bool modified) {
  if (viewer->ready) {
    if (key>=sizeof viewer->keys/sizeof *viewer->keys) return true;
    uint32_t symbol=viewer->keys[key];
    if (down && !symbol) symbol=keysym(key,shift && viewer->window==WIN_VNC_VIEWER);
    viewer->keys[key]=down ? symbol : 0;
    if (symbol) send_key(viewer, symbol,down);
    return true;
  }
  if (!down || modified) return true;
  if (key==KEY_ESCAPE) {
    if (viewer->fd>=0) disconnect(viewer, 0);
    else window_close(viewer->window);
  } else if (viewer->fd<0) {
    if (key==KEY_ENTER || key==KEY_KP_ENTER) remote_viewer_accept(viewer);
    else if (key==KEY_TAB) { viewer->field=viewer->field==ADDRESS ? PASSWORD : ADDRESS; input_caret_reset(); desktop_invalidate(); }
    else remote_viewer_character(viewer, text_key(key,shift));
  }
  return true;
}
