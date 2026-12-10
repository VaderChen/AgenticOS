#define _POSIX_C_SOURCE 200809L
#include "wallpaper.h"
#include "collection.h"
#include "controls.h"
#include "display-size.h"
#include "file-picker.h"
#include "monitor-view.h"
#include "media-view.h"
#include "media/protocol.h"
#include "strings.h"
#include "surface.h"
#include "theme-runtime.h"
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
enum Mode { DEFAULT, COLOR, FILL, FIT, VIDEO_FILL, VIDEO_FIT };
enum Action { BACK, CHOOSE, CHOOSE_VIDEO, FILL_IMAGE, FIT_IMAGE, RESET, MOTION, FIRST_SWATCH };
static const uint32_t swatches[] = {0x26384b,0x174453,0x25483a,0x5b3f66,0x75484a};
#define ACTION_COUNT (FIRST_SWATCH + sizeof swatches/sizeof swatches[0])

struct Picture {
  uint32_t *pixels, color;
  uint64_t revision;
  int w,h;
  enum Mode mode;
  char path[MEDIA_TEXT_LIMIT];
};
static struct Picture current = {.color=DEFAULT_COLOR};
static struct {
  struct Picture picture;
  pid_t child;
  int fd,w,h;
  size_t used,bytes;
  unsigned revision;
  bool header_done,invalid,motion;
  char header[64];
} job = {.fd=-1};
static struct {
  int w,h;
  unsigned revision,attempted,focus;
  bool visible,failed,motion,motion_loaded;
} view = {.revision=1,.motion=true};

static struct {
  pid_t child;
  int fd,w,h;
  uint64_t revision,deadline;
  uint32_t *front,*back;
  size_t used;
  struct MediaPacket packet;
  bool wanted,failed,header_read;
} video = {.fd=-1};

static bool video_mode(enum Mode mode) { return mode == VIDEO_FILL || mode == VIDEO_FIT; }
bool wallpaper_has_video(void) { return video_mode(current.mode); }
bool wallpaper_motion_requested(void) {
  return view.motion_loaded && view.motion && (current.mode == DEFAULT || wallpaper_has_video());
}
static bool native_video(void) {
  return getenv("AGENTICOS_NATIVE_WALLPAPER") != NULL;
}
static bool can_play_video(void) { return native_video() || media_view_available(); }
static void free_frame(uint32_t **frame) {
  if (*frame) linux_image_detach(*frame);
  free(*frame);
  *frame = NULL;
}
static void stop_video(bool keep_frame) {
  if (video.fd >= 0) {
    close(video.fd);
    video.fd = -1;
    if (video.child > 0) kill(video.child,SIGTERM);
  }
  video.used = 0;
  video.header_read = false;
  video.deadline = 0;
  video.packet = (struct MediaPacket){0};
  free_frame(&video.back);
  if (!keep_frame) free_frame(&video.front);
}
static void start_video(int w,int h) {
  if (video.child > 0 || video.failed || !can_play_video()) return;
  char width[8],height[8];
  snprintf(width,sizeof width,"%d",w);
  snprintf(height,sizeof height,"%d",h);
  char *args[] = {"agenticos-media","--wallpaper",current.path,width,height,
                  current.mode == VIDEO_FIT ? "fit" : "fill",NULL};
  video.w = w;
  video.h = h;
  const char *engine = native_video() ? "/usr/local/libexec/agenticos-wallpaper-native" :
                                      "/usr/local/libexec/agenticos-media";
  video.child = desktop_start_helper(engine,args,&video.fd,false);
  if (video.child <= 0 || fcntl(video.fd,F_SETFL,O_NONBLOCK) < 0) {
    if (video.child < 0) video.child = 0;
    stop_video(false);
    video.failed = true;
  } else video.deadline = hal.millis()+10000;
}
int wallpaper_video_fd(void) { return video.fd; }
unsigned wallpaper_video_wait(uint64_t now,unsigned wait) {
  wait = theme_wallpaper_wait(now,wait);
  if (video.fd < 0 && video.child > 0) return wait < 40 ? wait : 40;
  if (!video.deadline) return wait;
  uint64_t time = video.deadline > now ? video.deadline-now : 0;
  return time < wait ? (unsigned)time : wait;
}
void wallpaper_video_poll(short events,uint64_t now) {
  theme_wallpaper_poll(now);
  if (video.fd < 0) {
    if (video.child > 0) {
      pid_t result = waitpid(video.child,NULL,WNOHANG);
      if (result == 0 || (result < 0 && errno == EINTR)) return;
      video.child = 0;
      if (video.wanted) desktop_invalidate();
    }
    return;
  }
  bool timeout = video.deadline && now >= video.deadline;
  if (!events && !timeout) return;
  size_t budget = 256*1024;
  while (!timeout && budget) {
    bool frame = video.header_read;
    size_t total = frame ? (size_t)video.w*video.h*sizeof(uint32_t) : sizeof video.packet;
    uint8_t *part = frame ? (uint8_t *)video.back : (uint8_t *)&video.packet;
    size_t size = total-video.used;
    ssize_t got = read(video.fd,part+video.used,size < budget ? size : budget);
    if (got < 0 && (errno == EAGAIN || errno == EINTR)) return;
    if (got <= 0) break;
    video.used += (size_t)got;
    budget -= (size_t)got;
    if (video.used != total) continue;
    video.used = 0;
    if (frame) {
      linux_image_detach(video.front);
      uint32_t *previous = video.front;
      video.front = video.back;
      video.back = previous;
      video.revision = video.deadline = 0;
      video.header_read = false;
      video.packet = (struct MediaPacket){0};
      desktop_invalidate();
      continue;
    }
    if (video.packet.type != MEDIA_FRAME || video.packet.first != (unsigned)video.w ||
        video.packet.second != (unsigned)video.h) goto failed;
    if (!video.back && !(video.back = malloc((size_t)video.w*video.h*sizeof(uint32_t)))) goto failed;
    video.header_read = true;
  }
  if (!budget && !timeout) return;
failed:
  stop_video(true);
  video.failed = true;
  desktop_invalidate();
}
void wallpaper_set_active(bool active,int width,int height) {
  theme_wallpaper_active(active && current.mode == DEFAULT,hal.millis());
  int w = width, h = height;
  if (w > MEDIA_WIDTH) { h = h*MEDIA_WIDTH/w; w = MEDIA_WIDTH; }
  if (h > MEDIA_HEIGHT) { w = w*MEDIA_HEIGHT/h; h = MEDIA_HEIGHT; }
  if (w < 1) w = 1;
  if (h < 1) h = 1;
  if (video.w != w || video.h != h) stop_video(false);
  video.wanted = active && wallpaper_has_video();
  if (video.wanted) start_video(w,h);
  else stop_video(true);
}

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
  video.failed = false;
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
      stop_video(false);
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
  char mode[12];
  unsigned color;
  int w,h,end=0;
  if (sscanf(job.header,"W\t%11[^\t]\t%6x\t%d\t%d%n",mode,&color,&w,&h,&end) != 4 ||
      (job.header[end] && strcmp(job.header+end,"\t0")))
    return false;
  job.motion = !job.header[end];
  static const char *const names[] = {"default","color","fill","fit","video-fill","video-fit"};
  unsigned kind = 0;
  while (kind < sizeof names/sizeof names[0] && strcmp(mode,names[kind])) ++kind;
  if (kind == sizeof names/sizeof names[0]) return false;
  bool image = kind == FILL || kind == FIT;
  const bool dynamic = video_mode(kind);
  if (image ? w != job.w || h != job.h :
      dynamic ? w < 1 || w >= MEDIA_TEXT_LIMIT || h : w || h) return false;
  job.picture = (struct Picture){.color=color,.mode=kind,.w=image ? w : 0,.h=image ? h : 0};
  if (dynamic) {
    job.bytes = (size_t)w;
    job.used = 0;
    return true;
  }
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
    char *payload = video_mode(job.picture.mode) ? job.picture.path : (char *)job.picture.pixels;
    void *destination = pixels ? payload+job.used : &byte;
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
    if (!view.failed && video_mode(job.picture.mode))
      view.failed = job.picture.path[0] != '/' || memchr(job.picture.path,0,job.bytes) != NULL;
    if (!view.failed) {
      bool same = video_mode(job.picture.mode) && job.picture.mode == current.mode &&
                  !strcmp(job.picture.path,current.path);
      if (!same) stop_video(false);
      video.failed = false;
      dispose(&current);
      current = job.picture;
      job.picture.pixels = NULL;
      view.motion = job.motion;
      view.motion_loaded = true;
    }
  }
  dispose(&job.picture);
  if (view.visible) desktop_invalidate();
}

void wallpaper_draw(int width,int height) {
  if (wallpaper_has_video() && video.front) {
    linux_image_blit_scaled(0,0,width,height,video.front,video.w,video.h);
    linux_image_keep_revision(video.front,&video.revision);
    return;
  }
  if (current.mode == DEFAULT || wallpaper_has_video()) {
    theme_background(width,height);
    return;
  }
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
  if (action == MOTION) return view.motion_loaded;
  return (action != FILL_IMAGE && action != FIT_IMAGE) || current.pixels || wallpaper_has_video();
}

static struct ControlRect button_rect(unsigned action,int w) {
  if (action == BACK) return control_detail_back(14);
  if (action == MOTION) return (struct ControlRect){14,232,w-28,32};
  if (action < MOTION) return (struct ControlRect){14+(int)(action-1)*43,190,36,34};
  return (struct ControlRect){14+(int)(action-FIRST_SWATCH)*43,285,32,32};
}

static void choose(const char *path,void *context) {
  begin(context ? "video" : "image",path,current.mode == FIT || current.mode == VIDEO_FIT ? "fit" : "fill");
}

static bool activate(unsigned action) {
  if (!enabled(action)) return true;
  view.focus = action;
  switch (action) {
    case BACK: return false;
    case CHOOSE: file_picker_open(WIN_DISPLAY,NULL,"png,jpg,jpeg,webp,bmp,gif",choose,NULL); break;
    case CHOOSE_VIDEO:
      if (can_play_video())
        file_picker_open(WIN_DISPLAY,NULL,native_video() ? "mp4,mov,m4v,gif" : "mp4,mov,m4v,webm,mkv,gif",choose,&video);
      else {
        media_view_open();
        window_open(WIN_MEDIA);
      }
      break;
    case FILL_IMAGE: begin("layout","fill",NULL); break;
    case FIT_IMAGE: begin("layout","fit",NULL); break;
    case RESET: begin("default",NULL,NULL); break;
    case MOTION: begin("motion",view.motion ? "off" : "on",NULL); break;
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
  if (focused && view.focus == BACK) control_focus_outline(button_rect(BACK,w));
  rect(14,52,w-28,130,LINE);
  rect(15,53,w-30,128,NAV);
  const bool animated = wallpaper_has_video() && video.front;
  const uint32_t *pixels = animated ? video.front : current.pixels;
  int source_w = animated ? video.w : current.pixels ? current.w : view.w;
  int source_h = animated ? video.h : current.pixels ? current.h : view.h;
  if (source_w > 0 && source_h > 0) {
    int image_w = w-30, image_h = image_w*source_h/source_w;
    if (image_h > 128) { image_h = 128; image_w = image_h*source_w/source_h; }
    int x = (w-image_w)/2, y = 53+(128-image_h)/2;
    if (pixels) {
      linux_image_blit_scaled(x,y,image_w,image_h,pixels,source_w,source_h);
      linux_image_keep_revision(pixels,animated ? &video.revision : &current.revision);
    } else if (current.mode == DEFAULT) theme_wallpaper_preview(x,y,image_w,image_h);
    else rect(x,y,image_w,image_h,current.color);
  }
  static const enum Icon icons[] = {IC_BACK,IC_IMAGE,IC_PLAY,IC_FULLSCREEN,IC_DISPLAY,IC_RESTORE};
  const unsigned titles[] = {T_back,T_wallpaper_choose,
    can_play_video() ? T_wallpaper_video : T_wallpaper_needs_media,
    T_wallpaper_fill,T_wallpaper_fit,T_wallpaper_reset};
  for (unsigned i = CHOOSE; i < MOTION; ++i) {
    struct ControlRect r = button_rect(i,w);
    bool selected = (i == CHOOSE_VIDEO && wallpaper_has_video()) ||
      (i == FILL_IMAGE && (current.mode == FILL || current.mode == VIDEO_FILL)) ||
      (i == FIT_IMAGE && (current.mode == FIT || current.mode == VIDEO_FIT));
    control_draw_icon(r,icons[i],selected,enabled(i));
    control_hint(r,titles[i]);
  }
  control_switch_row(button_rect(MOTION,w),tr(T_wallpaper_motion),view.motion,
                     focused && view.focus == MOTION);
  label(14,268,tr(T_wallpaper_solid),DIM,1,w-14);
  for (unsigned i = FIRST_SWATCH; i < ACTION_COUNT; ++i) {
    struct ControlRect r = button_rect(i,w);
    rounded(r.x,r.y,r.w,r.h,CONTROL_RADIUS,swatches[i-FIRST_SWATCH]);
    if (current.mode == COLOR && current.color == swatches[i-FIRST_SWATCH])
      linux_icon(IC_CHECK,r.x+7,r.y+7,18,0xffffff,0);
    control_hint(r,T_wallpaper_solid);
  }
  if (focused && view.focus != BACK && view.focus != MOTION) control_focus_outline(button_rect(view.focus,w));
  if (job.child || (video.deadline && !video.front)) {
    linux_activity(15,330,ACCENT);
    label(39,327,tr(T_wallpaper_loading),DIM,1,w-15);
  }
  else if (view.failed || video.failed) label(15,327,tr(T_wallpaper_failed),INK,1,w-15);
  else if (wallpaper_has_video()) {
    unsigned state = !can_play_video() ? T_wallpaper_needs_media :
                     video.wanted ? T_wallpaper_video : T_wallpaper_paused;
    label(15,327,tr(state),DIM,1,w-15);
  }
}

bool wallpaper_panel_tap(int x,int y,int w) {
  for (unsigned i = 0; i < ACTION_COUNT; ++i)
    if (control_contains(button_rect(i,w),x,y)) return activate(i);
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
