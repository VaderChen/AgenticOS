#define _GNU_SOURCE
#include "wallpaper.h"
#include "../shell/screen-idle.h"
#include "../ui/collection.h"
#include "../ui/controls.h"
#include "../display/display-size.h"
#include "../display/display-gpu.h"
#include "../files/file-picker.h"
#include "../graphics/client.h"
#include "../monitor/monitor-view.h"
#include "../apps/media-view.h"
#include "../media/protocol.h"
#include "../media/video-frame.h"
#include "strings.h"
#include "../ui/surface.h"
#include "../theme.h"
#include "../ui/theme-runtime.h"
#include "../webview/dma-frame.h"
#include "../../kernel/input.h"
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
enum Action { BACK, CHOOSE, CHOOSE_VIDEO, FILL_IMAGE, FIT_IMAGE, RESET, MOTION, DECODE_BOOST, AQUARIUM, FIRST_SWATCH };
enum VideoPath { VIDEO_CPU, VIDEO_VAAPI, VIDEO_NVDEC, VIDEO_VAAPI_LINEAR, VIDEO_APPLE };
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
  bool replace_aquarium,header_done,invalid,motion,decode_power_known,decode_boost;
  char header[64];
} job = {.fd=-1};
static struct {
  int w,h;
  unsigned revision,attempted,focus;
  bool visible,failed,motion,motion_loaded,nvdec,decode_power_known,decode_boost;
} view = {.revision=1,.motion=true};

static struct {
  pid_t child;
  int fd,w,h;
  uint64_t revision,deadline;
  uint64_t frames;
  uint32_t *front,*back;
  size_t used;
  struct MediaPacket packet;
  struct VideoFrame gpu_packet;
  int gpu_fd;
  unsigned gpu_w,gpu_h,tried,effects;
  char render[DISPLAY_GPU_RENDER_PATH],pci[DISPLAY_GPU_PCI_SIZE];
  enum VideoPath backend;
  enum ThemePreset style;
  bool wanted,failed,header_read,owns_dma,webview,preview,requires_pixels,graphics_ready;
  bool patch_protocol,keyframe_received,holds_frames,procedural;
} video = {.fd=-1,.gpu_fd=-1};

static bool video_mode(enum Mode mode) { return mode == VIDEO_FILL || mode == VIDEO_FIT; }
bool wallpaper_animation_enabled(void){return !view.motion_loaded || view.motion;}
bool wallpaper_has_video(void) { return video_mode(current.mode); }
static bool native_video(void) {
  return getenv("AGENTICOS_NATIVE_WALLPAPER") != NULL;
}
enum AppleWallpaper { APPLE_NO_SHARE, APPLE_VIDEO, APPLE_IMAGE };
static enum AppleWallpaper apple_shared_wallpaper(void) {
  if (!wallpaper_has_video() || !native_video() || !graphics_supports_wallpaper_share()) return APPLE_NO_SHARE;
  const char *suffix = strrchr(current.path,'.');
  if (!suffix) return APPLE_NO_SHARE;
  if (!strcasecmp(suffix,".mp4") || !strcasecmp(suffix,".mov") || !strcasecmp(suffix,".m4v")) return APPLE_VIDEO;
  if ((!strcasecmp(suffix,".gif") && getenv("AGENTICOS_METAL_GIF")) ||
      (!strcasecmp(suffix,".svg") && getenv("AGENTICOS_METAL_SVG"))) return APPLE_IMAGE;
  return APPLE_NO_SHARE;
}
static bool can_play_video(void) { return native_video() || media_view_available(); }
static void free_frame(uint32_t **frame) {
  if (*frame) linux_image_detach(*frame);
  free(*frame);
  *frame = NULL;
}
static void stop_player(void) {
  if (video.fd >= 0) {
    close(video.fd);
    video.fd = -1;
    if (video.child > 0) kill(video.child,SIGTERM);
  }
  video.used = 0;
  video.header_read = false;
  video.keyframe_received = false;
  video.deadline = 0;
  video.procedural = false;
  video.packet = (struct MediaPacket){0};
}
static void stop_video(bool keep_frame) {
  stop_player();
  if (video.gpu_fd >= 0) close(video.gpu_fd);
  video.gpu_fd = -1;
  video.gpu_packet = (struct VideoFrame){0};
  video.gpu_w = video.gpu_h = 0;
  if (video.owns_dma) graphics_release_dma();
  video.owns_dma = false;
  video.backend = VIDEO_CPU;
  free_frame(&video.back);
  if (!keep_frame) free_frame(&video.front);
}
void wallpaper_video_set_gpu(const char *render,const char *pci) {
  stop_video(false);
  snprintf(video.render,sizeof video.render,"%s",render);
  snprintf(video.pci,sizeof video.pci,"%s",pci);
  video.tried = 0;
  video.failed = video.requires_pixels = false;
}
void wallpaper_video_yield_dma(bool webview) {
  if (video.webview == webview) return;
  video.webview = webview;
  if (video.backend != VIDEO_CPU || video.owns_dma || (!webview && !video.requires_pixels)) stop_video(true);
  desktop_invalidate();
}
bool wallpaper_video_owns_dma(void) { return video.owns_dma; }
uint64_t wallpaper_video_frame(void) { return video.frames; }
void wallpaper_video_fallback(void) {
  if (video.backend == VIDEO_CPU) {
    if (!video.owns_dma) return;
    graphics_release_dma();
    video.gpu_w = video.gpu_h = 0;
    video.owns_dma = false;
  } else stop_video(true);
  video.requires_pixels = true;
  desktop_invalidate();
}
static enum VideoPath choose_video(char node[DISPLAY_GPU_RENDER_PATH]) {
  if (native_video() || video.webview || (video.preview && !graphics_supports_video_effects()) ||
      video.requires_pixels || graphics_dma_active() ||
      !graphics_supports_video() || !*video.render ||
      !display_gpu_valid_pci(video.pci)) return VIDEO_CPU;
  size_t length = strlen(current.path);
  if (length < 4 || strcasecmp(current.path+length-4,".mp4")) return VIDEO_CPU;
  struct DisplayGpu cards[DISPLAY_GPU_MAX];
  const unsigned count = display_gpu_list(cards,DISPLAY_GPU_MAX);
  unsigned vendor = 0;
  for (unsigned i = 0; i < count; ++i) if (!strcmp(cards[i].pci,video.pci)) vendor = cards[i].vendor;
  if (vendor == 0x1002) {
    snprintf(node,DISPLAY_GPU_RENDER_PATH,"%s",video.render);
    return !(video.tried & (1u<<VIDEO_VAAPI)) ? VIDEO_VAAPI :
           !(video.tried & (1u<<VIDEO_VAAPI_LINEAR)) ? VIDEO_VAAPI_LINEAR : VIDEO_CPU;
  }
  if (vendor != 0x10de) return VIDEO_CPU;
  if (!(video.tried & (1u<<VIDEO_NVDEC)) && !access("/usr/local/libexec/agenticos-wallpaper-nvidia",X_OK)) {
    snprintf(node,DISPLAY_GPU_RENDER_PATH,"%s",video.render);
    return VIDEO_NVDEC;
  }
  if (!(video.tried & (1u<<VIDEO_VAAPI_LINEAR))) {
    for (unsigned i = 0; i < count; ++i) {
      if (cards[i].vendor != 0x1002) continue;
      display_gpu_render_node(cards[i].pci,node);
      if (*node) return VIDEO_VAAPI_LINEAR;
    }
  }
  return VIDEO_CPU;
}
static void start_video(int w,int h,enum AppleWallpaper apple) {
  if (video.child > 0 || video.failed || !can_play_video()) return;
  char width[8],height[8];
  snprintf(width,sizeof width,"%d",w);
  snprintf(height,sizeof height,"%d",h);
  const char *native = getenv("AGENTICOS_NATIVE_WALLPAPER");
  video.patch_protocol = native && !strcmp(native,"delta-v1");
  bool resume = video.backend == VIDEO_APPLE && video.owns_dma;
  bool share = video.patch_protocol && !video.requires_pixels && !video.webview && !(video.tried & (1u<<VIDEO_APPLE)) &&
               (resume || !graphics_dma_active()) && apple != APPLE_NO_SHARE;
  if (resume && !share) stop_video(true);
  video.holds_frames = share && apple == APPLE_IMAGE;
  char *args[] = {"agenticos-media","--wallpaper",current.path,width,height,
                  current.mode == VIDEO_FIT ? "fit" : "fill",
                  share ? "metal-v1" : video.patch_protocol ? "delta-v1" : NULL,NULL};
  video.w = w;
  video.h = h;
  const char *engine = native_video() ? "/usr/local/libexec/agenticos-wallpaper-native" :
                                      "/usr/local/libexec/agenticos-media";
  char node[DISPLAY_GPU_RENDER_PATH] = {0};
  enum VideoPath backend = choose_video(node);
  const char *helper = backend == VIDEO_NVDEC ? "/usr/local/libexec/agenticos-wallpaper-nvidia" :
                                               "/usr/local/libexec/agenticos-wallpaper-vaapi";
  if (backend != VIDEO_CPU && !access(helper,X_OK)) {
    char *direct[] = {(char *)helper,current.path,node,
                     backend == VIDEO_NVDEC ? video.pci : backend == VIDEO_VAAPI_LINEAR ? "linear" : "tiled",
                     backend == VIDEO_NVDEC && view.decode_boost ? "auto" : NULL,NULL};
    video.child = backend == VIDEO_NVDEC ? desktop_start_wallpaper_nvdec(direct,&video.fd) :
                                           desktop_start_helper(helper,direct,&video.fd,false);
    video.backend = backend;
    if (video.child > 0 && backend == VIDEO_NVDEC) {
      struct VideoMemory memory;
      int fd = graphics_allocate_video(&memory);
      video.owns_dma = fd >= 0;
      struct iovec part = {&memory,sizeof memory};
      bool sent = fd >= 0 && dma_send_fd(video.fd,&part,1,fd,MSG_DONTWAIT) == sizeof memory;
      if (fd >= 0) close(fd);
      if (!sent) {
        video.tried |= 1u<<backend;
        stop_video(true);
        return;
      }
    }
  } else {
    video.backend = share ? VIDEO_APPLE : VIDEO_CPU;
    video.child = desktop_start_helper(engine,args,&video.fd,false);
  }
  if (video.child <= 0 || fcntl(video.fd,F_SETFL,O_NONBLOCK) < 0) {
    if (video.child < 0) video.child = 0;
    if (video.backend != VIDEO_CPU) video.tried |= 1u<<video.backend;
    else video.failed = true;
    stop_video(false);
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
static bool update_apple_wallpaper(unsigned pixels,bool patch) {
  bool partial = patch && video.owns_dma;
  unsigned first = partial ? video.packet.first : 0;
  unsigned length = partial ? video.packet.second : pixels;
  if (!graphics_upload_wallpaper(video.front+first,video.w,video.h,first,length)) {
    wallpaper_video_fallback();
    video.requires_pixels = true;
    return false;
  }
  video.owns_dma = true;
  video.gpu_w = video.w;
  video.gpu_h = video.h;
  ++video.frames;
  return linux_refresh_dma_layer(pixels);
}
static bool refresh_theme(uint64_t now,bool animate) {
  if (!theme_share_wallpaper(video.w,video.h,animate ? now : 0,&video.gpu_w,&video.gpu_h)) {
    stop_video(false);
    video.requires_pixels = true;
    theme_wallpaper_active(animate,now);
    return false;
  }
  video.owns_dma = true;
  video.style = theme_assets();
  ++video.frames;
  video.deadline = animate ? linux_ui_next_frame(now) : 0;
  return true;
}
void wallpaper_video_poll(short events,uint64_t now,bool input_ready) {
  theme_wallpaper_poll(now,input_ready);
  if (video.procedural && video.deadline && now >= video.deadline) {
    if (!refresh_theme(now,true) || !linux_refresh_dma_layer(video.gpu_w*video.gpu_h)) desktop_invalidate();
  }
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
  if (video.backend == VIDEO_APPLE && !timeout) {
    ssize_t got = read(video.fd,(uint8_t *)&video.packet+video.used,sizeof video.packet-video.used);
    if (got < 0 && (errno == EAGAIN || errno == EINTR)) return;
    if (got <= 0) goto failed;
    video.used += (size_t)got;
    if (video.used < sizeof video.packet) return;
    const struct MediaPacket frame = video.packet;
    video.used = 0;
    if (frame.type != MEDIA_WALLPAPER_SHARE || frame.first != (unsigned)video.w ||
        frame.second != (unsigned)video.h || !frame.third ||
        !graphics_share_wallpaper(frame.first,frame.second,frame.third)) goto failed;
    if (video.front) free_frame(&video.front);
    video.owns_dma = true;
    video.gpu_w = frame.first;
    video.gpu_h = frame.second;
    ++video.frames;
    unsigned char ack = MEDIA_WALLPAPER_ACK;
    if (send(video.fd,&ack,1,MSG_NOSIGNAL) != 1) goto failed;
    /* GIF 或 SVG 可長時間停在同一畫格，首格後由 socket EOF 偵測播放器結束。 */
    video.deadline = video.holds_frames ? 0 : now+10000;
    if (!linux_refresh_dma_layer(frame.first*frame.second)) desktop_invalidate();
    return;
  }
  if (video.backend != VIDEO_CPU && !timeout) {
    size_t left = sizeof video.gpu_packet-video.used;
    ssize_t got = dma_recv_fd(video.fd,(uint8_t *)&video.gpu_packet+video.used,left,MSG_DONTWAIT,&video.gpu_fd);
    if (got < 0 && (errno == EAGAIN || errno == EINTR)) return;
    if (got <= 0) goto failed;
    video.used += (size_t)got;
    if (video.used < sizeof video.gpu_packet) return;
    struct VideoFrame *frame = &video.gpu_packet;
    bool cuda = video.backend == VIDEO_NVDEC;
    bool imported = cuda == (frame->modifier == VIDEO_SHARED_CUDA) &&
                    cuda == (video.gpu_fd < 0) && graphics_import_video(frame,video.gpu_fd);
    if (!imported) goto failed;
    ++video.frames;
    video.owns_dma = true;
    if (video.gpu_fd >= 0) close(video.gpu_fd);
    video.gpu_fd = -1;
    unsigned char ack = VIDEO_FRAME_ACK;
    if (send(video.fd,&ack,1,MSG_NOSIGNAL) != 1) goto failed;
    bool refresh = video.gpu_w == frame->width && video.gpu_h == frame->height &&
                   linux_refresh_dma_layer(frame->width*frame->height);
    video.gpu_w = frame->width;
    video.gpu_h = frame->height;
    video.used = 0;
    video.deadline = now+10000;
    if (!refresh) desktop_invalidate();
    return;
  }
  size_t budget = 256*1024;
  while (!timeout && budget) {
    bool frame = video.header_read;
    bool patch = video.packet.type == MEDIA_WALLPAPER_PATCH;
    unsigned pixels = (unsigned)video.w*video.h;
    size_t total = frame ? (size_t)(patch ? video.packet.second : pixels)*sizeof(uint32_t) : sizeof video.packet;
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
      bool metal = video.patch_protocol && !video.requires_pixels && !video.webview &&
                   (video.owns_dma || !graphics_dma_active()) && graphics_supports_wallpaper_upload();
      bool refresh = !metal && video.patch_protocol && linux_refresh_wallpaper_frame(video.front,video.back,pixels,
                          patch ? video.packet.first : 0,patch ? video.packet.second : pixels,patch);
      if (!refresh) linux_image_detach(video.front);
      if (patch) {
        /* 收到完整區段才更新目前影像，中途停止仍能保留上一張。 */
        memcpy(video.front+video.packet.first,video.back,total);
      } else {
        uint32_t *previous = video.front;
        video.front = video.back;
        video.back = previous;
        video.keyframe_received = true;
      }
      if (metal) refresh = update_apple_wallpaper(pixels,patch);
      else if (video.owns_dma) wallpaper_video_fallback();
      video.revision = video.deadline = 0;
      video.header_read = false;
      video.packet = (struct MediaPacket){0};
      if (!refresh) desktop_invalidate();
      continue;
    }
    if (video.packet.type == MEDIA_WALLPAPER_PATCH) {
      if (!video.patch_protocol || !video.keyframe_received || video.packet.third ||
          video.packet.first >= pixels || !video.packet.second ||
          video.packet.second > pixels-video.packet.first) goto failed;
    } else if (video.packet.type != MEDIA_FRAME || video.packet.first != (unsigned)video.w ||
               video.packet.second != (unsigned)video.h) goto failed;
    if (!video.back && !(video.back = malloc((size_t)pixels*sizeof(uint32_t)))) goto failed;
    video.header_read = true;
  }
  if (!budget && !timeout) return;
failed:
  if (video.backend != VIDEO_CPU) video.tried |= 1u<<video.backend;
  else video.failed = true;
  stop_video(true);
  desktop_invalidate();
}
void wallpaper_set_active(bool visible,int width,int height) {
  uint64_t now = hal.millis();
  bool active = visible && view.motion_loaded && view.motion && (current.mode == DEFAULT || wallpaper_has_video());
  bool animate = active && current.mode == DEFAULT;
  int w = width, h = height;
  if (w > MEDIA_WIDTH) { h = h*MEDIA_WIDTH/w; w = MEDIA_WIDTH; }
  if (h > MEDIA_HEIGHT) { w = w*MEDIA_HEIGHT/h; h = MEDIA_HEIGHT; }
  if (w < 1) w = 1;
  if (h < 1) h = 1;
  unsigned effects = (theme_effect(THEME_GLASS) ? THEME_GLASS : 0) |
                     (theme_effect(THEME_TRANSLUCENCY) ? THEME_TRANSLUCENCY : 0) |
                     (theme_effect(THEME_SHADOW) ? THEME_SHADOW : 0);
  enum AppleWallpaper apple = apple_shared_wallpaper();
  bool graphics = graphics_supports_video() || apple;
  bool retry = effects != video.effects || (graphics && !video.graphics_ready);
  video.effects = effects;
  video.graphics_ready = graphics;
  if (retry) {
    video.requires_pixels = false;
    if (video.wanted && video.backend == VIDEO_CPU && !video.webview &&
        (!video.preview || graphics_supports_video_effects()) &&
        graphics && (*video.render || apple)) stop_video(true);
  }
  /* 靜態桌布也可保留共享圖層。只有動畫需要排程，避免前景每次更新都重畫背景。 */
  bool procedural = visible && view.motion_loaded && current.mode == DEFAULT &&
                    graphics_supports_theme_share() && !video.webview &&
                    !video.requires_pixels && (video.procedural || !graphics_dma_active());
  theme_wallpaper_active(animate && !procedural,now);
  if (procedural) {
    if (!video.procedural || video.w != width || video.h != height) {
      stop_video(false);
      video.wanted = false;
      video.procedural = true;
      video.backend = VIDEO_APPLE;
      video.w = width;
      video.h = height;
      refresh_theme(now,animate);
    } else if (video.style != theme_assets() || animate != (video.deadline != 0)) {
      refresh_theme(now,animate);
    }
    return;
  }
  if (video.procedural || video.w != w || video.h != h) stop_video(false);
  if (!active && video.wanted) video.requires_pixels = false;
  video.wanted = active && wallpaper_has_video();
  if (video.wanted) start_video(w,h,apple);
  /* 暫停時只關閉播放器。共享畫格由合成器持有，恢復播放後再由首格替換。 */
  else if (video.backend == VIDEO_APPLE && video.owns_dma && graphics_dma_active()) stop_player();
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
  char *args[] = {"agenticos-wallpaper-render-v2","--wallpaper-render",size,
                 (char *)action,(char *)value,(char *)extra,NULL};
  job.replace_aquarium=action && (!strcmp(action,"video") || !strcmp(action,"image") || !strcmp(action,"color") || !strcmp(action,"default"));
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
  video.tried = 0;
  video.requires_pixels = false;
  desktop_invalidate();
}

void wallpaper_prepare(int width,int height,bool desktop,bool preview) {
  if (video.preview != preview) {
    video.preview = preview;
    if (!graphics_supports_video_effects() &&
        (video.backend != VIDEO_CPU || (!preview && !video.requires_pixels && wallpaper_has_video())))
      stop_video(true);
  }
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
  if (sscanf(job.header,"W\t%11[^\t]\t%6x\t%d\t%d%n",mode,&color,&w,&h,&end) != 4)
    return false;
  const char *flags = job.header+end;
  job.decode_power_known = false;
  job.decode_boost = false;
  if (!*flags || !strcmp(flags,"\t0")) {
    job.motion = !*flags;
  } else if (strlen(flags) == 4 && flags[0] == '\t' && flags[2] == '\t' &&
             (flags[1] == '0' || flags[1] == '1') && (flags[3] == '0' || flags[3] == '1')) {
    job.motion = flags[1] == '1';
    job.decode_power_known = true;
    job.decode_boost = flags[3] == '1';
  } else return false;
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
      if (!same || (video.backend == VIDEO_NVDEC && view.decode_boost != job.decode_boost)) {
        stop_video(false);
        video.requires_pixels = false;
        video.tried = 0;
      }
      video.failed = false;
      dispose(&current);
      if(job.replace_aquarium)screen_saver_clear_wallpaper();
      current = job.picture;
      job.picture.pixels = NULL;
      view.motion = job.motion;
      view.motion_loaded = true;
      view.decode_power_known = job.decode_power_known;
      view.decode_boost = job.decode_boost;
    }
  }
  dispose(&job.picture);
  if (view.visible) desktop_invalidate();
}

void wallpaper_draw(int width,int height) {
  if ((video.procedural || wallpaper_has_video()) && video.gpu_w && video.gpu_h && graphics_dma_active()) {
    int w = width, h = height;
    /* Apple 播放器已依客體尺寸完成符合或填滿。Linux 解碼端保留來源的比例。 */
    if (video.backend != VIDEO_CPU && video.backend != VIDEO_APPLE) {
      bool fit = current.mode == VIDEO_FIT;
      if (((uint64_t)width*video.gpu_h <= (uint64_t)height*video.gpu_w) == fit)
        h = (int)((uint64_t)width*video.gpu_h/video.gpu_w);
      else w = (int)((uint64_t)height*video.gpu_w/video.gpu_h);
      if (fit) rect(0,0,width,height,0);
    }
    if (linux_image_blit_dma((width-w)/2,(height-h)/2,w,h,video.gpu_w,video.gpu_h)) return;
    wallpaper_video_fallback();
  }
  if (wallpaper_has_video() && video.front) {
    linux_image_blit_scaled(0,0,width,height,video.front,video.w,video.h);
    linux_image_keep_revision(video.front,&video.revision);
    if (video.patch_protocol) linux_track_wallpaper_samples(video.front);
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
  if (action == BACK || action == AQUARIUM) return true;
  if (job.child) return false;
  if (action == MOTION) return view.motion_loaded;
  if (action == DECODE_BOOST) return view.nvdec && view.decode_power_known;
  return (action != FILL_IMAGE && action != FIT_IMAGE) || current.pixels || wallpaper_has_video();
}

static struct ControlRect button_rect(unsigned action,int w) {
  if (action == BACK) return control_detail_back(14);
  if (action == AQUARIUM) return (struct ControlRect){229,190,36,34};
  if (action == MOTION || action == DECODE_BOOST) {
    int width = view.nvdec && view.decode_power_known ? (w-36)/2 : w-28;
    int x = action == DECODE_BOOST ? 22+width : 14;
    return (struct ControlRect){x,232,width,32};
  }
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
    case AQUARIUM: screen_saver_panel(0); break;
    case CHOOSE: file_picker_open(WIN_DISPLAY,NULL,"png,jpg,jpeg,webp,bmp,gif",choose,NULL); break;
    case CHOOSE_VIDEO:
      if (can_play_video())
        file_picker_open(WIN_DISPLAY,NULL,native_video() ? "mp4,mov,m4v,gif,svg" : "mp4,mov,m4v,webm,mkv,gif",choose,&video);
      else {
        media_view_open();
        window_open(WIN_MEDIA);
      }
      break;
    case FILL_IMAGE: begin("layout","fill",NULL); break;
    case FIT_IMAGE: begin("layout","fit",NULL); break;
    case RESET: begin("default",NULL,NULL); break;
    case MOTION: begin("motion",view.motion ? "off" : "on",NULL); break;
    case DECODE_BOOST: begin("decode-power",view.decode_boost ? "low" : "auto",NULL); break;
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
  view.nvdec = false;
  if (!native_video() && !access("/usr/local/libexec/agenticos-wallpaper-nvidia",X_OK)) {
    struct DisplayGpu cards[DISPLAY_GPU_MAX];
    unsigned count = display_gpu_list(cards,DISPLAY_GPU_MAX);
    for (unsigned i = 0; i < count; ++i) view.nvdec |= cards[i].vendor == 0x10de;
  }
  wallpaper_reload();
}

void wallpaper_panel_draw(int w,bool focused) {
  control_detail_title(14,w-14,tr(T_wallpaper_title),T_back);
  if (focused && view.focus == BACK) control_focus_outline(button_rect(BACK,w));
  rect(14,52,w-28,130,LINE);
  rect(15,53,w-30,128,NAV);
  const bool animated = wallpaper_has_video() && video.front;
  const bool gpu = wallpaper_has_video() && video.gpu_w && video.gpu_h && graphics_dma_active() &&
                   graphics_supports_video_effects();
  const uint32_t *pixels = animated ? video.front : current.pixels;
  int source_w = gpu ? (int)video.gpu_w : animated ? video.w : current.pixels ? current.w : view.w;
  int source_h = gpu ? (int)video.gpu_h : animated ? video.h : current.pixels ? current.h : view.h;
  if (screen_saver_wallpaper()) {
    int width=w-30<228?w-30:228;
    screen_saver_thumbnail((w-width)/2,53+(128-width*9/16)/2,width,width*9/16);
  } else if (source_w > 0 && source_h > 0) {
    int image_w = w-30, image_h = image_w*source_h/source_w;
    if (image_h > 128) { image_h = 128; image_w = image_h*source_w/source_h; }
    int x = (w-image_w)/2, y = 53+(128-image_h)/2;
    if (gpu) {
      if (linux_image_blit_dma(x,y,image_w,image_h,video.gpu_w,video.gpu_h)) linux_video_preview_drawn();
      else wallpaper_video_fallback();
    } else if (pixels) {
      linux_image_blit_scaled(x,y,image_w,image_h,pixels,source_w,source_h);
      linux_image_keep_revision(pixels,animated ? &video.revision : &current.revision);
      if (animated && video.patch_protocol) linux_track_wallpaper_samples(pixels);
    } else if (current.mode == DEFAULT) theme_wallpaper_preview(x,y,image_w,image_h);
    else rect(x,y,image_w,image_h,current.color);
  }
  static const enum Icon icons[] = {IC_BACK,IC_IMAGE,IC_PLAY,IC_FULLSCREEN,IC_DISPLAY,IC_RESTORE};
  const unsigned titles[] = {T_back,T_wallpaper_choose,
    can_play_video() ? T_wallpaper_video : T_wallpaper_needs_media,
    T_wallpaper_fill,T_wallpaper_fit,T_wallpaper_reset};
  for (unsigned i = CHOOSE; i < MOTION; ++i) {
    struct ControlRect r = button_rect(i,w);
    bool selected = !screen_saver_wallpaper() && ((i == CHOOSE_VIDEO && wallpaper_has_video()) ||
      (i == FILL_IMAGE && (current.mode == FILL || current.mode == VIDEO_FILL)) ||
      (i == FIT_IMAGE && (current.mode == FIT || current.mode == VIDEO_FIT)));
    control_draw_icon(r,icons[i],selected,enabled(i));
    control_hint(r,titles[i]);
  }
  struct ControlRect aquarium=button_rect(AQUARIUM,w);
  control_draw_icon(aquarium,IC_NIGHT_LIGHT,screen_saver_wallpaper(),true);
  control_hint(aquarium,T_aquarium_title);
  control_switch_row(button_rect(MOTION,w),tr(T_wallpaper_motion),view.motion,
                     focused && view.focus == MOTION);
  if (view.nvdec && view.decode_power_known)
    control_switch_row(button_rect(DECODE_BOOST,w),tr(T_wallpaper_decode_boost),view.decode_boost,
                       focused && view.focus == DECODE_BOOST);
  label(14,268,tr(T_wallpaper_solid),DIM,1,w-14);
  for (unsigned i = FIRST_SWATCH; i < ACTION_COUNT; ++i) {
    struct ControlRect r = button_rect(i,w);
    rounded(r.x,r.y,r.w,r.h,CONTROL_RADIUS,swatches[i-FIRST_SWATCH]);
    if (!screen_saver_wallpaper() && current.mode == COLOR && current.color == swatches[i-FIRST_SWATCH])
      linux_icon(IC_CHECK,r.x+7,r.y+7,18,0xffffff,0);
    control_hint(r,T_wallpaper_solid);
  }
  if (focused && view.focus != BACK && view.focus != MOTION && view.focus != DECODE_BOOST)
    control_focus_outline(button_rect(view.focus,w));
  if (job.child || (video.deadline && !video.front && !video.gpu_w)) {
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
    if ((i != DECODE_BOOST || (view.nvdec && view.decode_power_known)) &&
        control_contains(button_rect(i,w),x,y)) return activate(i);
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
