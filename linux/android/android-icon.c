#define _GNU_SOURCE
#include "android-icon.h"
#include "../ui/font.h"
#include "../monitor/monitor-view.h"
#include "../ui/surface.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

// 桌面、檔案清單與視窗共用有上限的圖示快取。只允許一個背景程序讀取壓縮檔。
enum { MAX_ICONS=144 };
struct AndroidIcon {
  char path[PATH_MAX];
  uint64_t used, checked;
  struct stat file;
  uint8_t *pixels;
  struct RgbaSprite *sprite;
  bool queued;
};
static struct AndroidIcon icons[MAX_ICONS];
static struct {
  pid_t pid;
  int fd;
  uint64_t deadline;
  struct AndroidIcon *item;
  size_t used;
  uint8_t rgba[ANDROID_ICON_BYTES];
} loader={.fd=-1};

// 捷徑只含套件識別和可選的固定尺寸 RGBA 圖示，沒有可執行的命令。
static int read_shortcut(const char *path,char *id,uint8_t **rgba) {
  const char *ext=strrchr(path,'.');
  if (!ext || strcasecmp(ext,".android")) return 0;
  int fd=open(path,O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);
  if (fd<0) return 0;
  int length=0;
  struct stat st;
  unsigned char bytes[8+256+ANDROID_ICON_BYTES];
  if (fstat(fd,&st) || !S_ISREG(st.st_mode) || st.st_size<12 || st.st_size>(off_t)sizeof bytes) goto done;
  size_t n=0;
  while (n<(size_t)st.st_size) {
    ssize_t part=read(fd,bytes+n,(size_t)st.st_size-n);
    if (part<0 && errno==EINTR) continue;
    if (part<=0) goto done;
    n+=(size_t)part;
  }
  if (memcmp(bytes,"AOSAPP1\n",8)) goto done;
  bool start=true,dot=false;
  for (size_t i=8;i<n && i<264;i++) {
    unsigned char c=bytes[i];
    if (c=='\n') {
      size_t rest=n-i-1;
      if (start || !dot || (rest && rest!=ANDROID_ICON_BYTES)) goto done;
      length=(int)i-8;
      if (id) { memcpy(id,bytes+8,length);id[length]=0; }
      if (rgba && rest && (*rgba=malloc(rest))) memcpy(*rgba,bytes+i+1,rest);
      break;
    }
    if (c=='.' && !start) { start=dot=true;continue; }
    if ((c>='a' && c<='z') || (c>='A' && c<='Z') ||
        (!start && ((c>='0' && c<='9') || c=='_'))) start=false;
    else goto done;
  }
done:
  close(fd);
  return length;
}
int android_shortcut(const char *path,char id[256]) { return read_shortcut(path,id,NULL); }

static struct AndroidIcon *lookup(const char *path,bool refresh) {
  if (!path || path[0]!='/') return NULL;
  const char *ext=strrchr(path,'.');
  if (!ext || (strcasecmp(ext,".apk") && strcasecmp(ext,".xapk") && strcasecmp(ext,".android")) || strlen(path)>=PATH_MAX) return NULL;
  struct AndroidIcon *slot=NULL;
  uint64_t now=hal.millis();
  for (int i=0;i<MAX_ICONS;i++) {
    struct AndroidIcon *e=&icons[i];
    if (!strcmp(e->path,path)) {
      e->used=now;
      if (!refresh && now-e->checked<1000) return e;
      slot=e;
      break;
    }
    if (loader.item!=e && (!slot || e->used<slot->used)) slot=e;
  }
  if (!slot) return NULL;
  struct stat s;
  if (lstat(path,&s) || !S_ISREG(s.st_mode) || s.st_size<1 || s.st_size>768*1024*1024) return NULL;
  slot->used=slot->checked=now;
  if (strcmp(path,slot->path) || s.st_dev!=slot->file.st_dev || s.st_ino!=slot->file.st_ino ||
      s.st_size!=slot->file.st_size || s.st_mtim.tv_sec!=slot->file.st_mtim.tv_sec ||
      s.st_mtim.tv_nsec!=slot->file.st_mtim.tv_nsec) {
    if (loader.item==slot) loader.item=NULL;
    free(slot->pixels);
    free(slot->sprite);
    slot->sprite=NULL;
    slot->pixels=NULL;
    strcpy(slot->path,path);
    slot->file=s;
    slot->queued=strcasecmp(ext,".android")!=0;
    if (!slot->queued) read_shortcut(path,NULL,&slot->pixels);
  }
  return slot;
}
static void store(struct AndroidIcon *slot,const uint8_t *rgba) {
  if (!slot) return;
  free(slot->sprite);
  slot->sprite=NULL;
  slot->queued=false;
  if (!slot->pixels) slot->pixels=malloc(ANDROID_ICON_BYTES);
  if (slot->pixels) memcpy(slot->pixels,rgba,ANDROID_ICON_BYTES);
  desktop_invalidate();
}
void android_icon_update(const char *path,const uint8_t *rgba) {
  store(lookup(path,true),rgba);
}
bool android_icon_pending(void) {
  if (loader.pid>0) return true;
  for (int i=0;i<MAX_ICONS;i++) if (icons[i].queued) return true;
  return false;
}
void android_icon_poll(void) {
  if (loader.pid>0) {
    if (loader.fd>=0) {
      ssize_t n=recv(loader.fd,loader.rgba+loader.used,sizeof loader.rgba-loader.used,MSG_DONTWAIT);
      if (n>0) loader.used+=(size_t)n;
      if (loader.used==sizeof loader.rgba || !n || (n<0 && errno!=EAGAIN && errno!=EINTR)) {
        close(loader.fd);
        loader.fd=-1;
        if (loader.used==sizeof loader.rgba && loader.item && !loader.item->pixels)
          store(loader.item,loader.rgba);
      }
    }
    if (hal.millis()>=loader.deadline) {
      if (loader.fd>=0) close(loader.fd);
      loader.fd=-1;
      kill(loader.pid,SIGKILL);
    }
    if (loader.fd>=0) return;
    pid_t reaped=waitpid(loader.pid,NULL,WNOHANG);
    if (reaped<=0 && !(reaped<0 && errno==ECHILD)) return;
    loader.pid=0;
    loader.item=NULL;
  }
  for (int i=0;i<MAX_ICONS;i++) {
    struct AndroidIcon *entry=&icons[i];
    if (!entry->queued) continue;
    entry->queued=false;
    char *args[]={"agenticos","--android-icon",entry->path,NULL};
    loader.pid=desktop_start_helper("/opt/agenticos/agenticos",args,&loader.fd,false);
    if (loader.pid>0) {
      loader.used=0;
      loader.item=entry;
      loader.deadline=hal.millis()+10000;
      shutdown(loader.fd,SHUT_WR);
    }
    break;
  }
}
bool android_icon_draw(const char *path,int x,int y,int size) {
  struct AndroidIcon *slot=lookup(path,false);
  if (!slot || !slot->pixels || size<1) return false;
  if (linux_draw_rgba_sprite(x,y,size,size,slot->pixels,ANDROID_ICON_EDGE,ANDROID_ICON_EDGE,
                             &slot->sprite)) return true;
  for (int dy=0;dy<size;++dy) {
    int row=(2*dy+1)*ANDROID_ICON_EDGE/(2*size);
    for (int dx=0;dx<size;++dx) {
      int col=(2*dx+1)*ANDROID_ICON_EDGE/(2*size);
      const uint8_t *p=slot->pixels+4*(row*ANDROID_ICON_EDGE+col);
      if (p[3]) linux_blend(x+dx,y+dy,((unsigned)p[0]<<16)|(p[1]<<8)|p[2],p[3]);
    }
  }
  return true;
}
