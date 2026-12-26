#define _GNU_SOURCE
#include "svn-view.h"
#include "../input/clipboard.h"
#include "../ui/collection.h"
#include "../ui/control-text.h"
#include "../files/file-picker.h"
#include "../monitor/monitor-view.h"
#include "strings.h"
#include "../ui/surface.h"
#include <fcntl.h>
#include <errno.h>
#include <stdlib.h>
#include <limits.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

// 目錄與操作分開傳入。讀取工作副本時不阻塞桌面事件迴圈。
enum { SVN_LIMIT=1024*1024, SVN_ROW=27 };
static const char *const modes[]={"status","diff","info"};
static struct {
  char path[PATH_MAX], *text;
  size_t used,cap,first,count,*offset;
  struct ScrollBarInput scroll;
  int fd,mode;
  pid_t worker;
  bool queued,failed;
} view={.fd=-1};
static void disconnect(void) {
  if (view.fd>=0) close(view.fd);
  view.fd=-1;
}
static void reset(void) {
  disconnect();
  if (view.worker>0) kill(view.worker,SIGTERM);
  free(view.text); free(view.offset);
  view.text=NULL; view.offset=NULL;
  view.used=view.cap=view.first=view.count=0;
  view.failed=view.queued=false;
  view.scroll=(struct ScrollBarInput){0};
}
void svn_close(void) { reset(); view.path[0]=0; view.mode=0; }
int svn_fd(void) { return view.fd; }
bool svn_reaping(void) { return view.fd<0 && view.worker>0; }
static void refresh(void) {
  reset();
  if (*view.path) {
    if (view.worker>0) view.queued=true;
    else {
      char *args[]={"agenticos","--svn-ui",(char *)modes[view.mode],view.path,NULL};
      view.worker=desktop_start_helper("/opt/agenticos/agenticos",args,&view.fd,false);
      if (view.worker<=0 || fcntl(view.fd,F_SETFL,O_NONBLOCK)<0) {
        reset(); view.failed=true;
      } else shutdown(view.fd,SHUT_WR);
    }
  }
  desktop_invalidate();
}
static void chosen(const char *path,void *unused) {
  (void)unused;
  if (!path || path[0]!='/' || strlen(path)>=sizeof view.path) return;
  strcpy(view.path,path);
  view.mode=0;
  refresh();
}
static void pick(void) { file_picker_open(WIN_SVN,*view.path?view.path:".",NULL,chosen,NULL); }
void svn_open(const char *path) {
  window_open(WIN_SVN);
  if (path) chosen(path,NULL);
  else if (!*view.path) pick();
}
static bool index_lines(void) {
  if (!view.used) return true;
  size_t n=1;
  for (size_t i=0;i+1<view.used;i++) n+=view.text[i]=='\n';
  view.offset=calloc(n,sizeof(size_t));
  if (!view.offset) return false;
  view.count=1;
  for (size_t i=0;i<view.used;i++) if (view.text[i]=='\n') {
    view.text[i]=0;
    if (i+1<view.used) view.offset[view.count++]=i+1;
  }
  view.text[view.used]=0;
  return true;
}
void svn_poll(void) {
  if (view.worker<=0) return;
  while (view.fd>=0) {
    char chunk[16384];
    ssize_t n=read(view.fd,chunk,sizeof chunk);
    if (n<0 && (errno==EAGAIN || errno==EINTR)) return;
    if (!n) { disconnect(); break; }
    if (n<0 || view.used+(size_t)n>SVN_LIMIT) { reset();view.failed=true;break; }
    if (view.used+(size_t)n+1>view.cap) {
      size_t cap=view.cap ? view.cap*2 : 32768;
      char *p=realloc(view.text,cap);
      if (!p) { reset();view.failed=true;break; }
      view.text=p; view.cap=cap;
    }
    memcpy(view.text+view.used,chunk,(size_t)n);
    view.used+=(size_t)n;
  }
  int status;
  pid_t done=waitpid(view.worker,&status,WNOHANG);
  if (!done || (done<0 && errno==EINTR)) return;
  view.worker=0;
  if (view.queued) { refresh();return; }
  if (!*view.path) return;
  if (done<0 || !WIFEXITED(status) || WEXITSTATUS(status) || !index_lines()) view.failed=true;
  desktop_invalidate();
}
static struct ControlRect action(int w,int i) { return (struct ControlRect){w-132+38*i,15,34,32}; }
static struct ControlRect tabs(int w) { return (struct ControlRect){16,56,w-32,33}; }
static struct ListView list(int w,int h) { return list_view((struct ControlRect){12,100,w-44,h-112},SVN_ROW); }
static struct ScrollBar bar(int w,int h) {
  struct ListView l=list(w,h);
  return scroll_bar((struct ControlRect){w-32,100,20,l.area.h},view.count,(size_t)l.rows,view.first);
}
static void copy_text(void) {
  if (!view.count || view.used>=CLIPBOARD_CAPACITY) return;
  char *copy=malloc(view.used+1);
  if (!copy) return;
  memcpy(copy,view.text,view.used+1);
  for (size_t i=0;i<view.used;i++) if (!copy[i]) copy[i]='\n';
  clipboard_copy(copy);
  free(copy);
}
void svn_draw(int w,int h) {
  control_card(12,8,w-24,87);
  control_ellipsis((struct ControlRect){22,15,w-160,32},*view.path?view.path:tr(T_svn_pick),INK,15);
  control_icon_action(action(w,0),IC_FOLDER,T_svn_pick,false);
  if (*view.path) control_icon_action(action(w,1),IC_RELOAD,T_hardware_refresh,false);
  if (view.count && view.used<CLIPBOARD_CAPACITY) control_icon_action(action(w,2),IC_COPY,T_svn_copy,false);
  static const unsigned labels[]={T_svn_status,T_svn_diff,T_svn_info};
  control_segments(tabs(w),labels,3,view.mode);
  if (!view.count) {
    unsigned message=!view.path[0]?T_svn_pick:view.failed?T_svn_error:view.worker>0?T_svn_loading:T_svn_clean;
    control_status_card((struct ControlRect){12,105,w-24,h-120},IC_BRANCH,message,0,false);
    return;
  }
  struct ListView l=list(w,h);
  for(int i=0;i<l.rows && view.first+(size_t)i<view.count;i++) {
    const char *s=view.text+view.offset[view.first+(size_t)i];
    struct ControlRect r=list_view_row(l,i);
    list_view_row_draw(r,false,i&1);
    unsigned color=(*s=='+' || *s=='A')?ACCENT:(*s=='-' || *s=='D' || *s=='C')?DANGER_INK:INK;
    control_ellipsis((struct ControlRect){r.x+8,r.y,r.w-16,r.h},s,color,14);
  }
  scroll_bar_draw(bar(w,h),&view.scroll);
}
void svn_tap(int x,int y,int w,int h) {
  if (control_contains(action(w,0),x,y)) { pick();return; }
  if (control_contains(action(w,1),x,y)) { refresh();return; }
  if (control_contains(action(w,2),x,y)) { copy_text();return; }
  for(int i=0;i<3;i++) if (control_contains(control_segment(tabs(w),i,3),x,y)) {
    view.mode=i; refresh();return;
  }
  if (scroll_bar_press(bar(w,h),&view.scroll,x,y,hal.millis(),&view.first)) desktop_invalidate();
}
void svn_scroll(int w,int h,int lines) {
  view.first=scroll_step(view.first,bar(w,h).last,lines);
  scroll_bar_show(&view.scroll,hal.millis());
  desktop_invalidate();
}
bool svn_key(unsigned key,bool down,bool shortcut) {
  if (!down) return true;
  const struct Window *p=window_get(WIN_SVN);
  int w=p->w-4,h=p->h-40,page=list(w,h).rows;
  if (shortcut && key==KEY_COPY) copy_text();
  else if (key==KEY_ESCAPE) window_close(WIN_SVN);
  else if (key==KEY_ENTER) refresh();
  else if (key==KEY_TAB) { view.mode=(view.mode+1)%3;refresh(); }
  else if (key==KEY_UP || key==KEY_DOWN) svn_scroll(w,h,key==KEY_UP?-1:1);
  else if (key==KEY_PAGEUP || key==KEY_PAGEDOWN) svn_scroll(w,h,key==KEY_PAGEUP?-page:page);
  else if (key==KEY_HOME || key==KEY_END) svn_scroll(w,h,key==KEY_HOME?-SVN_LIMIT:SVN_LIMIT);
  else return false;
  return true;
}
bool svn_motion(int y,bool down,int w,int h) {
  if (!view.scroll.dragging) return false;
  if (scroll_bar_motion(bar(w,h),&view.scroll,y,down,hal.millis(),&view.first) || !down) desktop_invalidate();
  return true;
}
void svn_hover(int x,int y,int w,int h) {
  if (scroll_bar_hover(bar(w,h),&view.scroll,x,y,hal.millis())) desktop_invalidate();
}
void svn_tick(uint64_t now) {
  if (scroll_bar_tick(&view.scroll,now) && window_content_visible(WIN_SVN)) desktop_invalidate();
}
