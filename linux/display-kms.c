#define _GNU_SOURCE
#include "display-kms.h"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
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
struct Event { uint32_t type,length; };
struct Vblank { struct Event header; uint64_t token; uint32_t sec,usec,sequence,crtc; };
_Static_assert(sizeof(struct Mode)==68 && sizeof(struct Resources)==64 && sizeof(struct Crtc)==104 &&
               sizeof(struct Connector)==80 && sizeof(struct Framebuffer)==104 &&
               sizeof(struct Flip)==24 && sizeof(struct Vblank)==32,"DRM KMS ioctl ABI");

#define DRM_SET_MASTER _IO('d',0x1e)
#define DRM_GET_CAP _IOWR('d',0x0c,struct Cap)
#define DRM_PRIME_IMPORT _IOWR('d',0x2e,struct Prime)
#define DRM_GEM_CLOSE _IOW('d',0x09,struct Gem)
#define DRM_GET_RESOURCES _IOWR('d',0xa0,struct Resources)
#define DRM_GET_CRTC _IOWR('d',0xa1,struct Crtc)
#define DRM_SET_CRTC _IOWR('d',0xa2,struct Crtc)
#define DRM_GET_ENCODER _IOWR('d',0xa6,struct Encoder)
#define DRM_GET_CONNECTOR _IOWR('d',0xa7,struct Connector)
#define DRM_REMOVE_FB _IOWR('d',0xaf,uint32_t)
#define DRM_PAGE_FLIP _IOWR('d',0xb0,struct Flip)
#define DRM_ADD_FB _IOWR('d',0xb8,struct Framebuffer)
enum { DRM_FLIP_EVENT=1, DRM_EVENT_FLIP=2, DRM_CONNECTED=1, DRM_CAP_TIMESTAMP_MONOTONIC=6,
       DRM_CAP_FB_MODIFIERS=0x10, DRM_FB_MODIFIERS=2, DRM_PRIME_CAP=5, DRM_PRIME_CAP_IMPORT=1,
       KMS_OBJECT_LIMIT=64, KMS_FLIP_TIMEOUT_MS=150 };

struct DisplayKms {
  int fd;
  struct Crtc original;
  uint32_t connectors[KMS_OBJECT_LIMIT],framebuffers[GFX_SCANOUT_SLOTS],active;
  unsigned connector_count;
  uint64_t serial,pending;
  bool monotonic,modifiers,changed;
};

static uint64_t capability(int fd,uint64_t id) {
  struct Cap cap = {.id=id};
  return ioctl(fd,DRM_GET_CAP,&cap) < 0 ? 0 : cap.value;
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
  if (added) kms->framebuffers[slot] = frame.id;
  return added;
}

static bool wait_flip(struct DisplayKms *kms,struct KmsVblank *when) {
  struct timespec time;
  if (clock_gettime(CLOCK_MONOTONIC,&time)) return false;
  uint64_t end=(uint64_t)time.tv_sec*1000+time.tv_nsec/1000000+KMS_FLIP_TIMEOUT_MS;
  while (kms->pending) {
    if (clock_gettime(CLOCK_MONOTONIC,&time)) return false;
    uint64_t now=(uint64_t)time.tv_sec*1000+time.tv_nsec/1000000;
    if (now >= end) return false;
    struct pollfd wait = {kms->fd,POLLIN,0};
    int ready = poll(&wait,1,(int)(end-now));
    if (ready < 0 && errno == EINTR) continue;
    if (ready <= 0 || !(wait.revents & POLLIN)) return false;
    uint8_t events[256];
    ssize_t bytes = read(kms->fd,events,sizeof events);
    if (bytes < 0 && (errno == EAGAIN || errno == EINTR)) continue;
    if (bytes <= 0) return false;
    for (size_t at=0; at+sizeof(struct Event)<=(size_t)bytes;) {
      struct Event entry;
      memcpy(&entry,events+at,sizeof entry);
      if (entry.length < sizeof entry || entry.length > (size_t)bytes-at) return false;
      if (entry.type == DRM_EVENT_FLIP && entry.length >= sizeof(struct Vblank)) {
        struct Vblank flip;
        memcpy(&flip,events+at,sizeof flip);
        if (flip.token == kms->pending && (!flip.crtc || flip.crtc == kms->original.id)) {
          kms->pending=0;
          if (when) *when=(struct KmsVblank){kms->monotonic ? (uint64_t)flip.sec*1000000000+flip.usec*1000ULL : 0,
                                           flip.sequence};
          return true;
        }
      }
      at += entry.length;
    }
  }
  return true;
}

static bool flip_buffer(struct DisplayKms *kms,uint32_t fb,struct KmsVblank *when) {
  if (kms->pending && !wait_flip(kms,NULL)) return false;
  struct Flip flip = {.crtc=kms->original.id,.framebuffer=fb,.flags=DRM_FLIP_EVENT,.token=++kms->serial};
  if (ioctl(kms->fd,DRM_PAGE_FLIP,&flip) < 0) return false;
  kms->changed = true;
  kms->pending = flip.token;
  if (!wait_flip(kms,when)) return false;
  kms->active = fb;
  return true;
}

bool display_kms_flip(struct DisplayKms *kms,unsigned slot,struct KmsVblank *when) {
  return slot < GFX_SCANOUT_SLOTS && kms->framebuffers[slot] &&
         kms->framebuffers[slot] != kms->active && flip_buffer(kms,kms->framebuffers[slot],when);
}

void display_kms_close(struct DisplayKms *kms) {
  if (!kms) return;
  if (kms->changed && !flip_buffer(kms,kms->original.framebuffer,NULL)) {
    /* 驅動拒絕翻回原面板或熱插拔時，沿用初始 CRTC 組態交還給 fbdev。 */
    kms->original.connectors=(uintptr_t)kms->connectors;
    kms->original.connector_count=kms->connector_count;
    if (ioctl(kms->fd,DRM_SET_CRTC,&kms->original) < 0) perror("DRM 還原 framebuffer");
  }
  for (unsigned i=0; i<GFX_SCANOUT_SLOTS; ++i)
    if (kms->framebuffers[i]) (void)ioctl(kms->fd,DRM_REMOVE_FB,&kms->framebuffers[i]);
  close(kms->fd);
  free(kms);
}
