#define _GNU_SOURCE
#include "screen-share.h"
#include "../display/screenshot.h"
#include "../shell/power.h"
#include "../ui/surface.h"
#include "../shell/windows.h"
#include "../../kernel/input.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include <time.h>

enum { LEFT=1, RIGHT=4, WHEEL_UP=8, WHEEL_DOWN=16 };
static unsigned held_keys[DESKTOP_SCAN_COUNT], held_pointers;
static bool remote_input;
/* 同一剪貼簿的接收工作共用進度。只計桌面實際收到的圖片與檔案位元組。 */
static uint64_t incoming_bytes,received_bytes;

bool screen_share_receiving_attachment(void) { return incoming_bytes!=0; }
unsigned screen_share_attachment_percent(void) {
  return incoming_bytes ? (unsigned)(received_bytes*100/incoming_bytes) : 0;
}

static uint64_t monotonic_seconds(void) {
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC,&now);
  return (uint64_t)now.tv_sec;
}

/* 從第一段到完整發布前，舊剪貼簿仍屬於前一次複製。完成、斷線及逾時都要扣除本次傳輸。 */
static void end_attachment(struct ScreenShare *share) {
  if (!share->clip_deadline) return;
  share->clip_deadline=0;
  incoming_bytes-=share->clip_total;
  received_bytes-=share->clip_read;
  desktop_invalidate();
}

bool screen_share_remote_input(void) { return remote_input; }
bool screen_share_key_held(unsigned key) {
  return key<sizeof held_keys/sizeof *held_keys && held_keys[key]!=0;
}

static void release_input(struct ScreenShare *share) {
  if ((share->buttons&LEFT) && --held_pointers==0) desktop_release_pointer();
  share->buttons=0;
  desktop_cancel_input_shift();
  for (unsigned key=0; key<sizeof share->keys/sizeof *share->keys; ++key) {
    if (!share->keys[key]) continue;
    share->keys[key]=false;
    if (--held_keys[key]==0 && !linux_physical_key_held(key)) on_key(key,false);
  }
}
static void reset(struct ScreenShare *share) {
  end_attachment(share);
  release_input(share);
  int channel=share->channel;
  free(share->pixels);
  free(share->spare);
  if (share->clip_data) {
    explicit_bzero(share->clip_data,share->clip_read);
    free(share->clip_data);
  }
  memset(share,0,sizeof *share);
  share->channel=channel;
  desktop_invalidate();
}
void screen_share_close(struct ScreenShare *share) {
  if (share->channel<0) return;
  close(share->channel);
  share->channel=-1;
  reset(share);
}

static unsigned word(const unsigned char *bytes) { return bytes[0]|((unsigned)bytes[1]<<8); }
static void write_word(unsigned char *bytes,unsigned value) {
  bytes[0]=(unsigned char)value;
  bytes[1]=(unsigned char)(value>>8);
}

static bool apply_input(struct ScreenShare *share,const unsigned char *packet) {
  if (packet[0]=='K') {
    unsigned key=word(packet+2);
    if (!desktop_scan_supported(key) || packet[1]>1) return false;
    bool down=packet[1]!=0;
    if (!down && !share->keys[key]) return true;
    const bool repeat=down && share->keys[key];
    if (!repeat) {
      if (down) ++held_keys[key];
      else --held_keys[key];
    }
    share->keys[key]=down;
    if (!linux_physical_key_held(key) && (repeat || (down ? held_keys[key]==1 : held_keys[key]==0)))
      on_key(key,down);
    return true;
  }
  if (packet[0]=='P' && share->width && share->height) {
    unsigned x=word(packet+2), y=word(packet+4), buttons=packet[1];
    if (x>=share->width || y>=share->height || (buttons&~(LEFT|RIGHT|WHEEL_UP|WHEEL_DOWN))) return false;
    int sx=(int)((uint64_t)x*windows_width()/share->width);
    int sy=(int)((uint64_t)y*(windows_height()+LINUX_STATUS_HEIGHT)/share->height);
    unsigned pressed=buttons&~share->buttons;
    if ((buttons^share->buttons)&LEFT) {
      if (buttons&LEFT) ++held_pointers;
      else --held_pointers;
    }
    share->buttons=buttons;
    linux_pointer(sx,sy,held_pointers!=0,true);
    if (share->channel<0) return true;
    if (pressed&RIGHT) linux_pointer_context();
    if (pressed&WHEEL_UP) linux_pointer_wheel(LINUX_WHEEL_LINES);
    if (pressed&WHEEL_DOWN) linux_pointer_wheel(-LINUX_WHEEL_LINES);
    return true;
  }
  return false;
}

static bool process_packet(struct ScreenShare *share,const unsigned char *packet,bool reset_peer) {
  if (reset_peer && packet[0]=='U' && !share->connected && share->pairing_bytes<sizeof share->pairing_id) {
    memcpy(share->pairing_id+share->pairing_bytes,packet+1,7);
    share->pairing_bytes+=7;
    if (share->pairing_bytes==sizeof share->pairing_id) {
      if (share->pairing_id[27] || strncmp(share->pairing_id,"YD-",3)) return false;
      desktop_invalidate();
    }
    return true;
  }
  if (packet[0]=='A') {
    share->connected=true;
    share->clip_revision=clipboard_files.revision;
    desktop_invalidate();
    return true;
  }
  if ((share->connected || !reset_peer) && packet[0]=='F' && !share->replying && !share->requested) {
    share->requested=true;
    share->clip_sent=share->clip_size=0;
    if (reset_peer && packet[6]==1 && share->clip_revision!=clipboard_files.revision) {
      share->clip_revision=clipboard_files.revision;
      uint64_t revision;
      if (!screen_guard_active() && clipboard_paste_versioned(share->clip,&revision) &&
          revision && revision==share->clip_revision) share->clip_size=strlen(share->clip);
    }
    write_word(share->output+6,reset_peer && packet[6]==2 ? 0x8001 : (unsigned)share->clip_size);
    share->patches=packet[1]==1;
    // 由下一次擷取請求附帶上一幀的實際編碼器。舊版與 VNC 不使用此欄位。
    if (reset_peer && share->encoder!=packet[3] && packet[3]<=9) {
      share->encoder=packet[3];
      desktop_invalidate();
    }
    share->force=reset_peer && packet[2]==1;
    if (!share->width) desktop_invalidate();
    return true;
  }
  if (!share->connected) return false;
  if (reset_peer && packet[0]=='C' && !share->replying && !share->requested) {
    // 最後兩個位元組是本段長度，舊版填零代表整筆。段與段之間允許擷取桌面。
    unsigned total=word(packet+2)|(word(packet+4)<<16),part=word(packet+6);
    if (!total || packet[1]>2 || part>total) return false;
    if (share->clip_total) {
      if (!part || total!=share->clip_total || packet[1]!=share->clip_kind ||
          part>total-share->clip_read) return false;
      share->clip_need=share->clip_read+part;
      return true;
    }
    share->clip_kind=packet[1];
    share->clip_total=total;
    share->clip_need=part ? part : total;
    if (!share->clip_kind) return !part && total<sizeof share->clip;
    if (total>(share->clip_kind==1 ? CLIPBOARD_IMAGE_LIMIT : 8*1024*1024+231)) return false;
    share->clip_data=malloc(total+1);
    if (!share->clip_data) return false;
    share->clip_deadline=monotonic_seconds()+30;
    incoming_bytes+=total;
    desktop_invalidate();
    return true;
  }
  if (packet[0]=='E' && reset_peer && !share->replying && !share->requested) { reset(share); return true; }
  if (packet[0]=='R' && reset_peer) { release_input(share); return true; }
  remote_input=true;
  bool result=apply_input(share,packet);
  remote_input=false;
  return result;
}

static void receive_events(struct ScreenShare *share,bool reset_peer) {
  for (unsigned i=0; i<64; ++i) {
    if (share->clip_need) {
      char *data=share->clip_data ? share->clip_data : share->clip;
      ssize_t n=recv(share->channel,data+share->clip_read,share->clip_need-share->clip_read,MSG_DONTWAIT);
      if (n<0 && (errno==EINTR || errno==EAGAIN || errno==EWOULDBLOCK)) return;
      if (n<=0) { screen_share_close(share); return; }
      share->clip_read+=(size_t)n;
      if (share->clip_deadline) {
        share->clip_deadline=monotonic_seconds()+30;
        /* 每跨過一成才請求重繪，最後一段由完成事件更新。 */
        unsigned before=screen_share_attachment_percent()/10;
        received_bytes+=(size_t)n;
        if (share->clip_read<share->clip_total && screen_share_attachment_percent()/10!=before)
          desktop_invalidate();
      }
      if (share->clip_read==share->clip_need) {
        if (share->clip_read<share->clip_total) {
          share->clip_need=0;
          continue;
        }
        data[share->clip_read]=0;
        if (!screen_guard_active()) {
          if (!share->clip_kind && strlen(data)==share->clip_read && clipboard_copy(data))
            share->clip_revision=clipboard_files.revision;
          else if (share->clip_kind==1 && clipboard_take_image(data,share->clip_read)) {
            share->clip_data=NULL;
            share->clip_revision=clipboard_files.revision;
          } else if (share->clip_kind==2) {
            size_t len=strlen(data);
            if (len && len<=230 && len+1<share->clip_read && share->clip_read-len-1<=8*1024*1024 &&
                !strpbrk(data,"/\\\r\n\t") && strcmp(data,".") && strcmp(data,"..")) {
              clipboard_begin_files();
              clipboard_files.attachment=data;
              clipboard_files.attachment_size=share->clip_read;
              share->clip_data=NULL;
              share->clip_revision=clipboard_files.revision;
            }
          }
        }
        if (!share->clip_kind || share->clip_data) explicit_bzero(data,share->clip_read);
        free(share->clip_data);
        share->clip_data=NULL;
        end_attachment(share);
        share->clip_read=share->clip_need=share->clip_total=0;
      }
      continue;
    }
    ssize_t n=recv(share->channel,share->input+share->received,SCREEN_SHARE_PACKET_BYTES-share->received,MSG_DONTWAIT);
    if (n<0 && errno==EINTR) continue;
    if (n<0 && (errno==EAGAIN || errno==EWOULDBLOCK)) return;
    if (n<=0) { screen_share_close(share); return; }
    share->received+=(size_t)n;
    if (share->received!=SCREEN_SHARE_PACKET_BYTES) continue;
    share->received=0;
    if (!process_packet(share,share->input,reset_peer)) { screen_share_close(share); return; }
    if (share->channel<0) return;
  }
}

struct SharedCapture {
  struct ScreenShare *share;
  struct CaptureImage image;
  size_t bytes;
  unsigned patches;
};

static bool capture_patches(const struct BootPanel *panel,struct SharedCapture *capture) {
  const struct ScreenShare *share = capture->share;
  size_t bytes = 0;
  for (unsigned i = 0; i < share->damage.count; ++i) {
    const struct Region area = share->damage.areas[i];
    if (!area.w || !area.h || area.x>=panel->width || area.y>=panel->height ||
        area.w>panel->width-area.x || area.h>panel->height-area.y) return false;
    bytes += SCREEN_SHARE_PACKET_BYTES+(size_t)area.w*area.h*3;
  }
  /* 大範圍更新直接擷取整張。局部更新直接寫入送出的 RGB 緩衝區。 */
  if (bytes > (size_t)share->width*share->height*3/2) return false;
  uint8_t *payload = malloc(bytes);
  if (!payload) return false;
  uint8_t *part = payload;
  for (unsigned i = 0; i < share->damage.count; ++i) {
    const struct Region area = share->damage.areas[i];
    const struct Region rect = screenshot_orient_region(area,panel->width,panel->height,panel->rotation);
    const size_t length = (size_t)rect.w*rect.h*3;
    if (!screenshot_copy_pixels(panel,area,part+SCREEN_SHARE_PACKET_BYTES,length)) {
      free(payload);
      return false;
    }
    write_word(part,rect.x);
    write_word(part+2,rect.y);
    write_word(part+4,rect.w);
    write_word(part+6,rect.h);
    part += SCREEN_SHARE_PACKET_BYTES+length;
  }
  capture->image = (struct CaptureImage){payload,share->width,share->height};
  capture->bytes = bytes;
  capture->patches = share->damage.count;
  return true;
}

static void capture_shared(const struct BootPanel *panel,void *context) {
  struct SharedCapture *capture = context;
  const struct ScreenShare *share = capture->share;
  /* 若 DMA-BUF 同步結束未成功，回退時可能以 framebuffer 重新呼叫。 */
  free(capture->image.rgb);
  capture->image = (struct CaptureImage){0};
  capture->patches = 0;
  const struct Region full = {0,0,panel->width,panel->height};
  const struct Region size = screenshot_orient_region(full,panel->width,panel->height,panel->rotation);
  if (share->width==size.w && share->height==size.h && !share->force && share->patches &&
      share->damage.count && capture_patches(panel,capture)) return;
  /* 連續全幀串流只保留上一張已傳完的配置，重新填滿後才能送出。 */
  if (capture->share->spare) {
    uint8_t *reuse=capture->share->spare;
    capture->share->spare=NULL;
    size_t bytes=(size_t)size.w*size.h*3;
    if (size.w==share->width && size.h==share->height &&
        screenshot_copy_pixels(panel,full,reuse,bytes)) {
      capture->image=(struct CaptureImage){reuse,size.w,size.h};
      capture->bytes=bytes;
      return;
    }
    free(reuse);
  }
  capture->image = screenshot_pixels(panel,full);
  capture->bytes = (size_t)capture->image.width*capture->image.height*3;
}

static void prepare_frame(struct ScreenShare *share) {
  if (!share->requested || share->replying) return;
  unsigned width,height;
  if (!linux_shared_frame_size(&width,&height)) return;
  if (!width || !height || width>UINT16_MAX || height>UINT16_MAX) { screen_share_close(share); return; }
  struct SharedCapture capture = {.share=share};
  bool update = share->width!=width || share->height!=height || share->force || share->damage.count;
  if (share->spare && (share->patches || width!=share->width || height!=share->height ||
                       (!update && ++share->idle_requests>=15))) {
    free(share->spare);
    share->spare=NULL;
  }
  if (update) {
    share->idle_requests=0;
    if (!linux_read_shared_panel(capture_shared,&capture)) { free(capture.image.rgb); return; }
    if (!capture.image.rgb) { screen_share_close(share); return; }
    share->width = capture.image.width;
    share->height = capture.image.height;
    share->pixels = capture.image.rgb;
    share->pixel_bytes = capture.bytes;
  }
  share->requested=false;
  /* D 與完整影格共用尺寸欄位。每塊依序記錄 x、y、寬、高與 RGB 像素。 */
  share->output[0] = capture.patches ? 'D' : update ? 'F' : 'N';
  share->output[1] = (unsigned char)capture.patches;
  share->damage.count=0;
  share->force=false;
  write_word(share->output+2,share->width);
  write_word(share->output+4,share->height);
  share->header_sent=share->pixels_sent=0;
  share->replying=true;
}

static ssize_t send_part(struct ScreenShare *share, const void *bytes,size_t available) {
  size_t count=available<256*1024 ? available : 256*1024;
  ssize_t n=send(share->channel,bytes,count,MSG_NOSIGNAL|MSG_DONTWAIT);
  if (n<0 && (errno==EINTR || errno==EAGAIN || errno==EWOULDBLOCK)) return 0;
  return n;
}
static void transmit_frame(struct ScreenShare *share) {
  if (!share->replying) return;
  if (share->header_sent<SCREEN_SHARE_PACKET_BYTES) {
    ssize_t n=send_part(share, share->output+share->header_sent,SCREEN_SHARE_PACKET_BYTES-share->header_sent);
    if (n<0) { screen_share_close(share); return; }
    share->header_sent+=(size_t)n;
    if (share->header_sent<SCREEN_SHARE_PACKET_BYTES) return;
  }
  if (share->clip_sent<share->clip_size) {
    ssize_t n=send_part(share,share->clip+share->clip_sent,share->clip_size-share->clip_sent);
    if (n<0) { screen_share_close(share); return; }
    share->clip_sent+=(size_t)n;
    if (share->clip_sent<share->clip_size) return;
    explicit_bzero(share->clip,share->clip_size);
  }
  if (share->pixels) {
    /* 接收端持續讀取時合併傳送，遇到背壓立即讓出，避免大畫面佔滿事件迴圈。 */
    for (unsigned i=0;i<8 && share->pixels_sent<share->pixel_bytes;++i) {
      ssize_t n=send_part(share, share->pixels+share->pixels_sent,share->pixel_bytes-share->pixels_sent);
      if (n<0) { screen_share_close(share); return; }
      if (!n) return;
      share->pixels_sent+=(size_t)n;
    }
    if (share->pixels_sent<share->pixel_bytes) return;
    if (!share->patches && share->output[0]=='F' && share->pixel_bytes<=16u*1024*1024)
      share->spare=share->pixels;
    else free(share->pixels);
    share->pixels=NULL;
    share->pixel_bytes=0;
  }
  share->replying=false;
}
void screen_share_presented(struct ScreenShare *share,const struct DamageRegions *updates) {
  if (share->channel<0 || !share->width) return;
  for (unsigned i=0;i<updates->count;++i) graphics_add_region(&share->damage,updates->areas[i]);
}
struct pollfd screen_share_waiter(const struct ScreenShare *share) {
  return (struct pollfd){share->channel,POLLIN|(share->replying ? POLLOUT : 0),0};
}
void screen_share_poll(struct ScreenShare *share,short events,bool reset_peer) {
  if (share->channel<0) return;
  if (events&POLLIN) receive_events(share,reset_peer);
  // 半包中斷無法安全辨認下一個封包，沿用原本斷線復原流程。
  if ((events&(POLLHUP|POLLERR|POLLNVAL)) ||
      (share->clip_deadline && monotonic_seconds()>=share->clip_deadline)) screen_share_close(share);
  if (share->channel<0) return;
  prepare_frame(share);
  if (share->channel>=0 && ((events&POLLOUT) || !share->header_sent)) transmit_frame(share);
}
