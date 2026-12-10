#define _POSIX_C_SOURCE 200809L
#include "wallpaper.h"
#include "collection.h"
#include "controls.h"
#include "display-size.h"
#include "file-picker.h"
#include "monitor-view.h"
#include "strings.h"
#include "surface.h"
#include "../kernel/input.h"
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

enum { DEFAULT_COLOR = 0x26384b, PREVIEW_WIDTH = 320, PREVIEW_HEIGHT = 180 };
enum Mode { DEFAULT, COLOR, FILL, FIT };
enum Action { BACK, CHOOSE, FILL_IMAGE, FIT_IMAGE, RESET, FIRST_SWATCH };
static const uint32_t swatches[] = {0x26384b,0x174453,0x25483a,0x5b3f66,0x75484a};
#define ACTION_COUNT (FIRST_SWATCH + sizeof swatches/sizeof swatches[0])

struct Picture {
  uint32_t *pixels, color;
  uint64_t revision;
  int w,h;
  enum Mode mode;
};
static struct Picture current = {.color=DEFAULT_COLOR};
static struct {
  struct Picture picture;
  pid_t child;
  int fd,w,h;
  size_t used,bytes;
  unsigned revision;
  bool header_done,invalid;
  char header[64];
} job = {.fd=-1};
static struct {
  int w,h;
  unsigned revision,attempted,focus;
  bool visible,failed;
} view = {.revision=1};

static void dispose(struct Picture *picture) {
  if (picture->pixels) linux_image_detach(picture->pixels);
  free(picture->pixels);
  *picture = (struct Picture){.color=DEFAULT_COLOR};
}

static void begin(const char *action,const char *value,const char *extra) {
  if (job.child || !view.visible) return;
  char size[24];
  snprintf(size,sizeof size,"%dx%d",view.w,view.h);
  char *args[] = {"agenticos","--wallpaper-render",size,(char *)action,(char *)value,(char *)extra,NULL};
  job.w = view.w;
  job.h = view.h;
  view.attempted = job.revision = view.revision;
  view.failed = false;
  job.used = job.bytes = 0;
  job.header_done = job.invalid = false;
  job.child = desktop_start_helper("/opt/agenticos/agenticos",args,&job.fd,false);
  if (job.child <= 0) {
    job.child = 0;
    job.fd = -1;
    view.failed = true;
  } else {
    shutdown(job.fd,SHUT_WR);
    if (fcntl(job.fd,F_SETFL,O_NONBLOCK) < 0) {
      close(job.fd);
      job.fd = -1;
      kill(job.child,SIGTERM);
    }
  }
  desktop_invalidate();
}

void wallpaper_reload(void) {
  ++view.revision;
  desktop_invalidate();
}

void wallpaper_prepare(int width,int height,bool desktop,bool preview) {
  bool visible = desktop || preview;
  int w = width, h = height;
  if (preview && !desktop && width > 0 && height > 0) {
    w = PREVIEW_WIDTH;
    h = height*w/width;
    if (h > PREVIEW_HEIGHT) {
      h = PREVIEW_HEIGHT;
      w = width*h/height;
    }
    if (w < 1) w = 1;
    if (h < 1) h = 1;
  }
  if (!visible) {
    if (view.visible) {
      dispose(&current);
      ++view.revision;
    }
  } else if (!view.visible || view.w != w || view.h != h) {
    ++view.revision;
  }
  view.visible = visible;
  view.w = w;
  view.h = h;
  if (visible && view.attempted != view.revision && w > 0 && h > 0 &&
      w <= DESKTOP_MAX_WIDTH && h <= DESKTOP_MAX_HEIGHT)
    begin(NULL,NULL,NULL);
}

static bool read_header(void) {
  char mode[8], extra;
  unsigned color;
  int w,h;
  if (sscanf(job.header,"W\t%7[^\t]\t%6x\t%d\t%d%c",mode,&color,&w,&h,&extra) != 4)
    return false;
  static const char *const names[] = {"default","color","fill","fit"};
  unsigned kind = 0;
  while (kind < sizeof names/sizeof names[0] && strcmp(mode,names[kind])) ++kind;
  if (kind == sizeof names/sizeof names[0]) return false;
  bool image = kind == FILL || kind == FIT;
  if (image ? w != job.w || h != job.h : w || h) return false;
  job.picture = (struct Picture){.color=color,.mode=kind,.w=w,.h=h};
  job.bytes = (size_t)w*h*sizeof(uint32_t);
  job.used = 0;
  if (!job.bytes) return true;
  job.picture.pixels = malloc(job.bytes);
  return job.picture.pixels != NULL;
}

static void read_result(void) {
  // 單輪限制讀取量，讓桌布載入期間的鍵鼠及動畫仍能即時處理。
  size_t budget = 256*1024;
  while (budget > 0) {
    char byte;
    bool header = !job.header_done;
    bool pixels = !header && job.used < job.bytes;
    size_t remaining = pixels ? job.bytes-job.used : 1;
    if (remaining > budget) remaining = budget;
    void *destination = pixels ? (char *)job.picture.pixels+job.used : &byte;
    ssize_t n = read(job.fd,destination,remaining);
    if (n < 0 && (errno == EAGAIN || errno == EINTR)) return;
    if (n <= 0) {
      job.invalid = n < 0 || header || pixels;
      break;
    }
    budget -= (size_t)n;
    if (pixels) {
      job.used += (size_t)n;
    } else if (header && byte == '\n') {
      job.header[job.used] = 0;
      if (!(job.header_done = read_header())) { job.invalid = true; break; }
    } else if (header && byte && job.used < sizeof job.header-1) {
      job.header[job.used++] = byte;
    } else {
      job.invalid = true;
      break;
    }
  }
  if (!budget && !job.invalid) return;
  close(job.fd);
  job.fd = -1;
  if (job.invalid) kill(job.child,SIGTERM);
}

int wallpaper_fd(void) { return job.fd; }
bool wallpaper_reap_pending(void) { return job.child > 0 && job.fd < 0; }
void wallpaper_poll(void) {
  if (!job.child) return;
  if (job.fd >= 0) read_result();
  if (job.fd >= 0) return;
  int status;
  pid_t child = waitpid(job.child,&status,WNOHANG);
  if (!child || (child < 0 && errno == EINTR)) return;
  job.child = 0;
  if (view.visible && job.revision == view.revision) {
    view.failed = child < 0 || !WIFEXITED(status) || WEXITSTATUS(status) ||
                  job.invalid || !job.header_done || job.used != job.bytes;
    if (!view.failed) {
      dispose(&current);
      current = job.picture;
      job.picture.pixels = NULL;
    }
  }
  dispose(&job.picture);
  if (view.visible) desktop_invalidate();
}

void wallpaper_draw(int width,int height) {
  if (!current.pixels) {
    rect(0,0,width,height,current.color);
  } else if (current.w == width && current.h == height) {
    linux_image_blit(0,0,width,height,current.pixels,width,false,true);
  } else {
    linux_image_blit_scaled(0,0,width,height,current.pixels,current.w,current.h);
  }
  linux_image_keep_revision(current.pixels,&current.revision);
}

static bool enabled(unsigned action) {
  if (action == BACK) return true;
  if (job.child) return false;
  return (action != FILL_IMAGE && action != FIT_IMAGE) || current.pixels;
}

static struct ControlRect button_rect(unsigned action) {
  if (action == BACK) return control_detail_back(14);
  if (action < FIRST_SWATCH) return (struct ControlRect){14+(int)(action-1)*43,218,36,34};
  return (struct ControlRect){14+(int)(action-FIRST_SWATCH)*43,282,32,32};
}

static void choose(const char *path,void *context) {
  (void)context;
  begin("image",path,current.mode == FIT ? "fit" : "fill");
}

static bool activate(unsigned action) {
  if (!enabled(action)) return true;
  view.focus = action;
  switch (action) {
    case BACK: return false;
    case CHOOSE: file_picker_open(WIN_DISPLAY,NULL,"png,jpg,jpeg,webp,bmp,gif",choose,NULL); break;
    case FILL_IMAGE: begin("layout","fill",NULL); break;
    case FIT_IMAGE: begin("layout","fit",NULL); break;
    case RESET: begin("default",NULL,NULL); break;
    default: {
      char color[7];
      snprintf(color,sizeof color,"%06x",swatches[action-FIRST_SWATCH]);
      begin("color",color,NULL);
      break;
    }
  }
  return true;
}

void wallpaper_panel_open(void) {
  view.focus = BACK;
  wallpaper_reload();
}

void wallpaper_panel_draw(int w,bool focused) {
  control_detail_title(14,w-14,tr(T_wallpaper_title),T_back);
  if (focused && view.focus == BACK) control_focus_outline(button_rect(BACK));
  rect(14,52,w-28,154,LINE);
  rect(15,53,w-30,152,NAV);
  int source_w = current.pixels ? current.w : view.w, source_h = current.pixels ? current.h : view.h;
  if (source_w > 0 && source_h > 0) {
    int image_w = w-30, image_h = image_w*source_h/source_w;
    if (image_h > 152) { image_h = 152; image_w = image_h*source_w/source_h; }
    int x = (w-image_w)/2, y = 53+(152-image_h)/2;
    if (current.pixels) {
      linux_image_blit_scaled(x,y,image_w,image_h,current.pixels,source_w,source_h);
      linux_image_keep_revision(current.pixels,&current.revision);
    } else rect(x,y,image_w,image_h,current.color);
  }
  static const enum Icon icons[] = {IC_BACK,IC_IMAGE,IC_FULLSCREEN,IC_DISPLAY,IC_RESTORE};
  static const unsigned titles[] = {T_back,T_wallpaper_choose,T_wallpaper_fill,T_wallpaper_fit,T_wallpaper_reset};
  for (unsigned i = CHOOSE; i < FIRST_SWATCH; ++i) {
    struct ControlRect r = button_rect(i);
    bool selected = (i == FILL_IMAGE && current.mode == FILL) || (i == FIT_IMAGE && current.mode == FIT);
    control_draw_icon(r,icons[i],selected,enabled(i));
    control_hint(r,titles[i]);
  }
  label(14,265,tr(T_wallpaper_solid),DIM,1,w-14);
  for (unsigned i = FIRST_SWATCH; i < ACTION_COUNT; ++i) {
    struct ControlRect r = button_rect(i);
    rounded(r.x,r.y,r.w,r.h,CONTROL_RADIUS,swatches[i-FIRST_SWATCH]);
    if (current.mode == COLOR && current.color == swatches[i-FIRST_SWATCH])
      linux_icon(IC_CHECK,r.x+7,r.y+7,18,0xffffff,0);
    control_hint(r,T_wallpaper_solid);
  }
  if (focused && view.focus != BACK) control_focus_outline(button_rect(view.focus));
  if (job.child) {
    linux_activity(15,330,ACCENT);
    label(39,327,tr(T_wallpaper_loading),DIM,1,w-15);
  }
  else if (view.failed) label(15,327,tr(T_wallpaper_failed),INK,1,w-15);
}

bool wallpaper_panel_tap(int x,int y) {
  for (unsigned i = 0; i < ACTION_COUNT; ++i)
    if (control_contains(button_rect(i),x,y)) return activate(i);
  return true;
}

bool wallpaper_panel_key(unsigned key,bool reverse) {
  if (key == KEY_ESCAPE) return false;
  if (key == KEY_TAB || key == KEY_LEFT || key == KEY_RIGHT) {
    unsigned step = reverse || key == KEY_LEFT ? ACTION_COUNT-1 : 1;
    do { view.focus = (view.focus+step)%ACTION_COUNT; } while (!enabled(view.focus));
  } else if (key == KEY_ENTER || key == KEY_KP_ENTER || key == KEY_SPACE) {
    return activate(view.focus);
  }
  return true;
}
