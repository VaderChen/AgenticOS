#define _GNU_SOURCE
#include "display-kms.h"
#include "../../kernel/boot-splash.h"
#include <errno.h>
#include <fcntl.h>
#include <linux/dma-buf.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

/* 靜態桌面直接使用 Linux DRM UAPI，與 libdrm 的固定寬度介面相同。 */
struct Mode {
  uint32_t clock;
  uint16_t hdisplay, hsync_start, hsync_end, htotal, hskew;
  uint16_t vdisplay, vsync_start, vsync_end, vtotal, vscan;
  uint32_t vrefresh, flags, type;
  char name[32];
};
struct Resources {
  uint64_t framebuffers, crtcs, connectors, encoders;
  uint32_t framebuffer_count, crtc_count, connector_count, encoder_count;
  uint32_t min_width, max_width, min_height, max_height;
};
struct Crtc {
  uint64_t connectors;
  uint32_t connector_count,id,framebuffer,x,y,gamma_size,mode_valid;
  struct Mode mode;
};
struct Connector {
  uint64_t encoders,modes,properties,values;
  uint32_t mode_count,property_count,encoder_count,encoder,id,type,type_id,connection,width_mm,height_mm,subpixel,pad;
};
struct Encoder { uint32_t id,type,crtc,possible_crtcs,possible_clones; };
struct Cap { uint64_t id,value; };
struct Gem { uint32_t handle,pad; };
struct Prime { uint32_t handle,flags; int32_t fd; };
struct Framebuffer { uint32_t id,width,height,format,flags,handles[4],pitches[4],offsets[4]; uint64_t modifiers[4]; };
struct Flip { uint32_t crtc,framebuffer,flags,pad; uint64_t token; };
struct CursorRequest { uint32_t flags,crtc; int32_t x,y; uint32_t width,height,handle; };
struct CreateDumb { uint32_t height,width,bpp,flags,handle,pitch; uint64_t size; };
struct MapDumb { uint32_t handle,pad; uint64_t offset; };
struct Event { uint32_t type,length; };
struct Vblank { struct Event header; uint64_t token; uint32_t sec,usec,sequence,crtc; };
_Static_assert(sizeof(struct Mode)==68 && sizeof(struct Resources)==64 && sizeof(struct Crtc)==104 &&
               sizeof(struct Connector)==80 && sizeof(struct Framebuffer)==104 &&
               sizeof(struct Flip)==24 && sizeof(struct Vblank)==32 && sizeof(struct CursorRequest)==28 &&
               sizeof(struct CreateDumb)==32 && sizeof(struct MapDumb)==16,"DRM KMS ioctl ABI");

#define DRM_SET_MASTER _IO('d',0x1e)
#define DRM_GET_CAP _IOWR('d',0x0c,struct Cap)
#define DRM_PRIME_IMPORT _IOWR('d',0x2e,struct Prime)
#define DRM_GEM_CLOSE _IOW('d',0x09,struct Gem)
#define DRM_GET_RESOURCES _IOWR('d',0xa0,struct Resources)
#define DRM_GET_CRTC _IOWR('d',0xa1,struct Crtc)
#define DRM_SET_CRTC _IOWR('d',0xa2,struct Crtc)
#define DRM_CURSOR _IOWR('d',0xa3,struct CursorRequest)
#define DRM_GET_ENCODER _IOWR('d',0xa6,struct Encoder)
#define DRM_GET_CONNECTOR _IOWR('d',0xa7,struct Connector)
#define DRM_REMOVE_FB _IOWR('d',0xaf,uint32_t)
#define DRM_PAGE_FLIP _IOWR('d',0xb0,struct Flip)
#define DRM_CREATE_DUMB _IOWR('d',0xb2,struct CreateDumb)
#define DRM_MAP_DUMB _IOWR('d',0xb3,struct MapDumb)
#define DRM_DESTROY_DUMB _IOWR('d',0xb4,uint32_t)
#define DRM_ADD_FB _IOWR('d',0xb8,struct Framebuffer)
enum { DRM_FLIP_EVENT=1, DRM_EVENT_FLIP=2, DRM_CONNECTED=1, DRM_CAP_TIMESTAMP_MONOTONIC=6,
       DRM_CAP_FB_MODIFIERS=0x10, DRM_FB_MODIFIERS=2, DRM_PRIME_CAP=5, DRM_PRIME_CAP_IMPORT=1,
       DRM_CAP_DUMB_BUFFER=1, DRM_CAP_CURSOR_WIDTH=8, DRM_CAP_CURSOR_HEIGHT=9,
       DRM_CURSOR_BO=1, DRM_CURSOR_MOVE=2, CURSOR_DEFAULT_SIZE=64, CURSOR_MAX_SIZE=512,
       KMS_OBJECT_LIMIT=64, KMS_FLIP_TIMEOUT_MS=150 };

struct ReadableScanout {
  size_t length;
  uint32_t pitch,offset;
  int fd;
  uint8_t *mapping;
};
struct KmsCursorBuffer { uint32_t handle,width,height,outline,fill; enum CursorShape shape; };
struct DisplayKms {
  int fd;
  struct Crtc original;
  uint32_t connectors[KMS_OBJECT_LIMIT],framebuffers[GFX_SCANOUT_SLOTS],active,queued;
  struct ReadableScanout readable[GFX_SCANOUT_SLOTS];
  unsigned connector_count;
  uint64_t serial,pending,deadline;
  bool monotonic,modifiers,changed;
  struct {
    struct KmsCursorBuffer image;
    unsigned x,y;
    bool visible,disabled;
  } cursor;
};

static uint64_t capability(int fd,uint64_t id) {
  struct Cap cap = {.id=id};
  return ioctl(fd,DRM_GET_CAP,&cap) < 0 ? 0 : cap.value;
}

static void destroy_cursor_buffer(int fd,uint32_t handle) {
  if (handle) (void)ioctl(fd,DRM_DESTROY_DUMB,&handle);
}

static struct KmsCursorBuffer create_cursor_buffer(int fd,const struct DesktopCursor *image) {
  const struct KmsCursorBuffer missing = {0};
  if (!capability(fd,DRM_CAP_DUMB_BUFFER)) return missing;
  uint64_t width = capability(fd,DRM_CAP_CURSOR_WIDTH), height = capability(fd,DRM_CAP_CURSOR_HEIGHT);
  if (!width) width = CURSOR_DEFAULT_SIZE;
  if (!height) height = CURSOR_DEFAULT_SIZE;
  if (width < CURSOR_WIDTH || height < CURSOR_HEIGHT || width > CURSOR_MAX_SIZE || height > CURSOR_MAX_SIZE)
    return missing;
  struct CreateDumb buffer = {.height=(uint32_t)height,.width=(uint32_t)width,.bpp=32};
  if (ioctl(fd,DRM_CREATE_DUMB,&buffer) < 0) return missing;
  struct MapDumb map = {.handle=buffer.handle};
  /* SETCURSOR 依游標寬度推導列距，採用該介面能描述的配置。 */
  if (buffer.handle && buffer.pitch == width*4 && buffer.size >= width*height*4 &&
      buffer.size <= 4u*1024*1024 && ioctl(fd,DRM_MAP_DUMB,&map) == 0 &&
      (off_t)map.offset >= 0 && (uint64_t)(off_t)map.offset == map.offset) {
    uint32_t *pixels = mmap(NULL,(size_t)buffer.size,PROT_READ|PROT_WRITE,MAP_SHARED,fd,(off_t)map.offset);
    if (pixels != MAP_FAILED) {
      memset(pixels,0,(size_t)(width*height*4));
      for (unsigned y = 0; y < CURSOR_HEIGHT; ++y) {
        for (unsigned x = 0; x<CURSOR_WIDTH; ++x) {
          unsigned pixel=cursor_pixel(image->shape,x,y);
          if (!pixel) continue;
          uint32_t rgb = pixel==1 ? image->outline : image->fill;
          pixels[y*width+x] = 0xff000000u | (rgb & 0xffffffu);
        }
      }
      munmap(pixels,(size_t)buffer.size);
      return (struct KmsCursorBuffer){buffer.handle,(uint32_t)width,(uint32_t)height,image->outline,image->fill,image->shape};
    }
  }
  destroy_cursor_buffer(fd,buffer.handle);
  return missing;
}

static bool cursor_request(struct DisplayKms *kms,struct CursorRequest request) {
  request.crtc = kms->original.id;
  for (unsigned attempt = 0; attempt < 8; ++attempt) {
    if (ioctl(kms->fd,DRM_CURSOR,&request) == 0) return true;
    if (errno != EINTR) break;
  }
  return false;
}

static bool hide_cursor(struct DisplayKms *kms) {
  if (!kms->cursor.visible) return true;
  if (!cursor_request(kms,(struct CursorRequest){.flags=DRM_CURSOR_BO})) return false;
  kms->cursor.visible = false;
  return true;
}

bool display_kms_cursor_visible(const struct DisplayKms *kms) {
  return kms && kms->cursor.visible;
}

enum CursorOutput display_kms_cursor(struct DisplayKms *kms,const struct DesktopCursor *image,bool defer) {
  if (kms->pending) return kms->cursor.visible ? CURSOR_HARDWARE : CURSOR_PREPARED;
  if (!image) return hide_cursor(kms) ? CURSOR_SOFTWARE : CURSOR_FAILED;
  if (kms->cursor.disabled || image->x >= kms->original.mode.hdisplay || image->y >= kms->original.mode.vdisplay)
    return hide_cursor(kms) ? CURSOR_SOFTWARE : CURSOR_FAILED;

  struct KmsCursorBuffer prior = kms->cursor.image;
  bool replacement = !prior.handle || prior.outline != image->outline || prior.fill != image->fill || prior.shape != image->shape;
  struct KmsCursorBuffer next = replacement ? create_cursor_buffer(kms->fd,image) : prior;
  if (!next.handle) goto fallback;
  if (defer && !kms->cursor.visible) {
    /* 舊游標仍在主畫面，等該區域補畫並完成翻轉後才顯示獨立圖層。 */
    if (replacement) destroy_cursor_buffer(kms->fd,prior.handle);
    kms->cursor.image = next;
    return CURSOR_PREPARED;
  }
  if (!kms->cursor.visible || prior.shape != image->shape || image->x != kms->cursor.x || image->y != kms->cursor.y) {
    struct CursorRequest move = {.flags=DRM_CURSOR_MOVE,.x=(int32_t)image->x-cursor_hot_x(image->shape),
                                 .y=(int32_t)image->y-cursor_hot_y(image->shape)};
    if (!cursor_request(kms,move)) goto fallback;
  }
  if (replacement || !kms->cursor.visible) {
    struct CursorRequest attach = {.flags=DRM_CURSOR_BO,.width=next.width,.height=next.height,.handle=next.handle};
    if (!cursor_request(kms,attach)) goto fallback;
  }
  if (replacement) destroy_cursor_buffer(kms->fd,prior.handle);
  kms->cursor.image = next;
  kms->cursor.x = image->x;
  kms->cursor.y = image->y;
  kms->cursor.visible = true;
  return CURSOR_HARDWARE;

fallback:
  if (replacement) destroy_cursor_buffer(kms->fd,next.handle);
  kms->cursor.disabled = true;
  if (!hide_cursor(kms)) return CURSOR_FAILED;
  destroy_cursor_buffer(kms->fd,prior.handle);
  kms->cursor.image = (struct KmsCursorBuffer){0};
  return CURSOR_SOFTWARE;
}

static bool find_output(struct DisplayKms *kms,unsigned width,unsigned height) {
  uint32_t crtcs[KMS_OBJECT_LIMIT],connectors[KMS_OBJECT_LIMIT];
  struct Resources resources = {.crtcs=(uintptr_t)crtcs,.connectors=(uintptr_t)connectors,
    .crtc_count=KMS_OBJECT_LIMIT,.connector_count=KMS_OBJECT_LIMIT};
  if (ioctl(kms->fd,DRM_GET_RESOURCES,&resources) < 0 || resources.crtc_count > KMS_OBJECT_LIMIT ||
      resources.connector_count > KMS_OBJECT_LIMIT) return false;
  for (unsigned i=0; i<resources.crtc_count; ++i) {
    struct Crtc crtc = {.id=crtcs[i]};
    if (ioctl(kms->fd,DRM_GET_CRTC,&crtc) < 0 || !crtc.mode_valid || !crtc.framebuffer ||
        crtc.x || crtc.y || crtc.mode.hdisplay != width || crtc.mode.vdisplay != height) continue;
    if (kms->original.id) return false;
    kms->original = crtc;
  }
  if (!kms->original.id) return false;
  for (unsigned i=0; i<resources.connector_count; ++i) {
    /* 提供一筆模式空間，使 GETCONNECTOR 只讀取現有資料，避免重新探測接頭。 */
    struct Mode mode;
    struct Connector connector = {.id=connectors[i],.modes=(uintptr_t)&mode,.mode_count=1};
    if (ioctl(kms->fd,DRM_GET_CONNECTOR,&connector) < 0 || connector.connection != DRM_CONNECTED ||
        !connector.encoder || connector.type == 18) continue;
    struct Encoder encoder = {.id=connector.encoder};
    if (ioctl(kms->fd,DRM_GET_ENCODER,&encoder) == 0 && encoder.crtc == kms->original.id)
      kms->connectors[kms->connector_count++] = connector.id;
  }
  return kms->connector_count != 0;
}

struct DisplayKms *display_kms_open(const char *card,unsigned width,unsigned height) {
  int fd = open(card,O_RDWR | O_CLOEXEC | O_NONBLOCK | O_NOFOLLOW);
  if (fd < 0) return NULL;
  struct DisplayKms *kms = calloc(1,sizeof *kms);
  if (!kms) { close(fd); return NULL; }
  kms->fd = fd;
  kms->monotonic = capability(fd,DRM_CAP_TIMESTAMP_MONOTONIC) != 0;
  kms->modifiers = capability(fd,DRM_CAP_FB_MODIFIERS) != 0;
  if (ioctl(fd,DRM_SET_MASTER,0) == 0 && (capability(fd,DRM_PRIME_CAP) & DRM_PRIME_CAP_IMPORT) &&
      find_output(kms,width,height)) {
    kms->active = kms->original.framebuffer;
    return kms;
  }
  close(fd);
  free(kms);
  return NULL;
}

static struct ReadableScanout retain_readable(int dma,const struct GraphicsScanout *image,
                                               unsigned width,unsigned height) {
  if (image->modifier || !width || !height) return (struct ReadableScanout){0};
  uint64_t length = (uint64_t)image->offset+(uint64_t)image->pitch*(height-1)+(uint64_t)width*4;
  off_t size = lseek(dma,0,SEEK_END);
  if (size <= 0 || length > (uint64_t)size || length > SIZE_MAX) return (struct ReadableScanout){0};
  int fd = fcntl(dma,F_DUPFD_CLOEXEC,0);
  if (fd < 0) return (struct ReadableScanout){0};
  return (struct ReadableScanout){(size_t)length,image->pitch,image->offset,fd,NULL};
}

bool display_kms_buffer(struct DisplayKms *kms,unsigned slot,int dma,const struct GraphicsScanout *image) {
  unsigned width=kms->original.mode.hdisplay,height=kms->original.mode.vdisplay;
  if (slot >= GFX_SCANOUT_SLOTS || kms->framebuffers[slot] || image->format != GFX_SCANOUT_XRGB ||
      image->pitch < width*4 || (image->modifier && !kms->modifiers)) return false;
  struct Prime prime = {.fd=dma};
  if (ioctl(kms->fd,DRM_PRIME_IMPORT,&prime) < 0) return false;
  struct Framebuffer frame = {.width=width,.height=height,.format=image->format,
    .flags=kms->modifiers ? DRM_FB_MODIFIERS : 0,.handles={prime.handle},.pitches={image->pitch},
    .offsets={image->offset},.modifiers={image->modifier}};
  bool added = ioctl(kms->fd,DRM_ADD_FB,&frame) == 0;
  if (!added && !image->modifier && frame.flags) {
    frame.flags=0;
    added = ioctl(kms->fd,DRM_ADD_FB,&frame) == 0;
  }
  struct Gem gem = {.handle=prime.handle};
  (void)ioctl(kms->fd,DRM_GEM_CLOSE,&gem);
  if (added) {
    kms->framebuffers[slot] = frame.id;
    kms->readable[slot] = retain_readable(dma,image,width,height);
  }
  return added;
}

static bool monotonic_ms(uint64_t *now) {
  struct timespec time;
  if (clock_gettime(CLOCK_MONOTONIC,&time)) return false;
  *now=(uint64_t)time.tv_sec*1000+time.tv_nsec/1000000;
  return true;
}

int display_kms_pending_fd(const struct DisplayKms *kms) {
  return kms && kms->pending ? kms->fd : -1;
}

unsigned display_kms_wait_ms(const struct DisplayKms *kms,uint64_t now,unsigned wait_ms) {
  if (display_kms_pending_fd(kms) < 0) return wait_ms;
  uint64_t left=kms->deadline > now ? kms->deadline-now : 0;
  return left < wait_ms ? (unsigned)left : wait_ms;
}

enum KmsFlipStatus display_kms_process(struct DisplayKms *kms,short events,uint64_t now,struct KmsVblank *when) {
  if (!kms->pending || (events & (POLLERR|POLLHUP|POLLNVAL))) return KMS_FLIP_ERROR;
  if (events & POLLIN) {
    uint8_t packet[256];
    ssize_t bytes = read(kms->fd,packet,sizeof packet);
    if (bytes < 0 && (errno == EAGAIN || errno == EINTR))
      return now >= kms->deadline ? KMS_FLIP_ERROR : KMS_FLIP_WAITING;
    if (bytes <= 0) return KMS_FLIP_ERROR;
    for (size_t at=0; at<(size_t)bytes;) {
      struct Event entry;
      if ((size_t)bytes-at < sizeof entry) return KMS_FLIP_ERROR;
      memcpy(&entry,packet+at,sizeof entry);
      if (entry.length < sizeof entry || entry.length > (size_t)bytes-at) return KMS_FLIP_ERROR;
      if (entry.type == DRM_EVENT_FLIP && entry.length >= sizeof(struct Vblank)) {
        struct Vblank flip;
        memcpy(&flip,packet+at,sizeof flip);
        if (flip.token == kms->pending && (!flip.crtc || flip.crtc == kms->original.id)) {
          kms->pending=0;
          kms->active=kms->queued;
          kms->queued=0;
          if (when) *when=(struct KmsVblank){kms->monotonic ? (uint64_t)flip.sec*1000000000+flip.usec*1000ULL : 0,
                                           flip.sequence};
          return KMS_FLIP_DONE;
        }
      }
      at += entry.length;
    }
  }
  return now >= kms->deadline ? KMS_FLIP_ERROR : KMS_FLIP_WAITING;
}

bool display_kms_finish(struct DisplayKms *kms,struct KmsVblank *when) {
  while (kms->pending) {
    uint64_t now;
    if (!monotonic_ms(&now)) return false;
    struct pollfd wait = {kms->fd,POLLIN,0};
    int ready=poll(&wait,1,(int)display_kms_wait_ms(kms,now,KMS_FLIP_TIMEOUT_MS));
    if (ready < 0 && errno == EINTR && now < kms->deadline) continue;
    if (ready < 0 || !monotonic_ms(&now)) return false;
    enum KmsFlipStatus status=display_kms_process(kms,wait.revents,now,when);
    if (status == KMS_FLIP_ERROR) return false;
  }
  return true;
}

static bool queue_buffer(struct DisplayKms *kms,uint32_t fb) {
  uint64_t now;
  if (kms->pending || !monotonic_ms(&now)) return false;
  if (!++kms->serial) ++kms->serial;
  struct Flip flip = {.crtc=kms->original.id,.framebuffer=fb,.flags=DRM_FLIP_EVENT,.token=kms->serial};
  if (ioctl(kms->fd,DRM_PAGE_FLIP,&flip) < 0) return false;
  kms->changed = true;
  kms->pending = flip.token;
  kms->queued = fb;
  kms->deadline = now+KMS_FLIP_TIMEOUT_MS;
  return true;
}

bool display_kms_queue(struct DisplayKms *kms,unsigned slot) {
  return slot < GFX_SCANOUT_SLOTS && kms->framebuffers[slot] &&
         kms->framebuffers[slot] != kms->active && queue_buffer(kms,kms->framebuffers[slot]);
}

static bool sync_read(int fd,uint64_t flags) {
  struct dma_buf_sync sync = {.flags=DMA_BUF_SYNC_READ|flags};
  for (unsigned attempt=0; attempt<8; ++attempt) {
    if (ioctl(fd,DMA_BUF_IOCTL_SYNC,&sync) == 0) return true;
    if (errno != EINTR && errno != EAGAIN) break;
  }
  return false;
}

bool display_kms_read(struct DisplayKms *kms,unsigned rotation,
                      void (*read_panel)(const struct BootPanel *,void *),void *context) {
  if (kms->pending) return false;
  for (unsigned i=0; i<GFX_SCANOUT_SLOTS; ++i) {
    struct ReadableScanout *buffer = &kms->readable[i];
    if (!buffer->length || kms->framebuffers[i] != kms->active) continue;
    /* 映射跟著這個掃描輸出緩衝區存活，每次取樣仍須同步 CPU 與 GPU。 */
    if (!buffer->mapping) {
      void *pixels=mmap(NULL,buffer->length,PROT_READ,MAP_SHARED,buffer->fd,0);
      if (pixels==MAP_FAILED) return false;
      buffer->mapping=pixels;
    }
    if (sync_read(buffer->fd,DMA_BUF_SYNC_START)) {
      struct BootPanel panel = {buffer->mapping+buffer->offset,buffer->pitch,
        kms->original.mode.hdisplay,kms->original.mode.vdisplay,4,rotation,{16,8},{8,8},{0,8},{0,0},NULL};
      read_panel(&panel,context);
      if (sync_read(buffer->fd,DMA_BUF_SYNC_END)) return true;
    }
    munmap(buffer->mapping,buffer->length);
    buffer->mapping=NULL;
    return false;
  }
  return false;
}

void display_kms_close(struct DisplayKms *kms) {
  if (!kms) return;
  bool completed = display_kms_finish(kms,NULL);
  bool cursor_hidden = completed && hide_cursor(kms);
  if (kms->changed && (!completed || !cursor_hidden ||
      (kms->active != kms->original.framebuffer &&
       (!queue_buffer(kms,kms->original.framebuffer) || !display_kms_finish(kms,NULL))))) {
    /* 驅動拒絕翻回原面板或熱插拔時，沿用初始 CRTC 組態交還給 fbdev。 */
    kms->original.connectors=(uintptr_t)kms->connectors;
    kms->original.connector_count=kms->connector_count;
    if (ioctl(kms->fd,DRM_SET_CRTC,&kms->original) < 0) perror("DRM 還原 framebuffer");
  }
  if (!cursor_hidden) (void)hide_cursor(kms);
  destroy_cursor_buffer(kms->fd,kms->cursor.image.handle);
  for (unsigned i=0; i<GFX_SCANOUT_SLOTS; ++i) {
    if (kms->readable[i].mapping) munmap(kms->readable[i].mapping,kms->readable[i].length);
    if (kms->readable[i].length) close(kms->readable[i].fd);
    if (kms->framebuffers[i]) (void)ioctl(kms->fd,DRM_REMOVE_FB,&kms->framebuffers[i]);
  }
  close(kms->fd);
  free(kms);
}
