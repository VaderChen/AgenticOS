#include "screen-share.h"
#include "screenshot.h"
#include "surface.h"
#include "windows.h"
#include "../kernel/input.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

enum { LEFT=1, RIGHT=4, WHEEL_UP=8, WHEEL_DOWN=16 };
static unsigned held_keys[128], held_pointers;
static bool remote_input;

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
  release_input(share);
  int channel=share->channel;
  free(share->pixels);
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
    if (key>=sizeof share->keys/sizeof *share->keys || !key || packet[1]>1) return false;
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
  if (packet[0]=='A') {
    share->connected=true;
    desktop_invalidate();
    return true;
  }
  if ((share->connected || !reset_peer) && packet[0]=='F' && !share->replying && !share->requested) {
    share->requested=true;
    share->patches=packet[1]==1;
    share->force=reset_peer && packet[2]==1;
    return true;
  }
  if (!share->connected) return false;
  if (packet[0]=='E' && reset_peer && !share->replying && !share->requested) { reset(share); return true; }
  if (packet[0]=='R' && reset_peer) { release_input(share); return true; }
  remote_input=true;
  bool result=apply_input(share,packet);
  remote_input=false;
  return result;
}

static void receive_events(struct ScreenShare *share,bool reset_peer) {
  for (unsigned i=0; i<64; ++i) {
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

static bool capture_patches(struct ScreenShare *share) {
  size_t bytes = 0;
  for (unsigned i = 0; i < share->damage.count; ++i) {
    const struct Region area = share->damage.areas[i];
    bytes += SCREEN_SHARE_PACKET_BYTES+(size_t)area.w*area.h*3;
  }
  /* 大範圍更新直接擷取整張，避免同時配置完整的補丁及轉色暫存。 */
  if (bytes > (size_t)share->width*share->height*3/2) return false;
  uint8_t *payload = malloc(bytes);
  if (!payload) return false;
  uint8_t *part = payload;
  for (unsigned i = 0; i < share->damage.count; ++i) {
    struct Region rect;
    struct CaptureImage image = linux_capture_panel_region(share->damage.areas[i],&rect);
    if (!image.rgb || rect.x+rect.w > share->width || rect.y+rect.h > share->height) {
      free(image.rgb);
      free(payload);
      return false;
    }
    const size_t length = (size_t)image.width*image.height*3;
    write_word(part,rect.x);
    write_word(part+2,rect.y);
    write_word(part+4,rect.w);
    write_word(part+6,rect.h);
    memcpy(part+SCREEN_SHARE_PACKET_BYTES,image.rgb,length);
    free(image.rgb);
    part += SCREEN_SHARE_PACKET_BYTES+length;
  }
  share->pixels = payload;
  share->pixel_bytes = bytes;
  /* D 與完整影格共用尺寸欄位。每塊依序記錄 x、y、寬、高與 RGB 像素。 */
  share->output[0] = 'D';
  share->output[1] = (unsigned char)share->damage.count;
  return true;
}

static void prepare_frame(struct ScreenShare *share) {
  if (!share->requested || share->replying) return;
  share->requested=false;
  share->output[0]='N';
  share->output[1]=0;
  const bool changed = share->damage.count != 0;
  const bool partial = changed && share->patches && !share->force && capture_patches(share);
  if (!share->width || share->force || (changed && !partial)) {
    struct CaptureImage image = linux_capture_panel((struct Region){0,0,(unsigned)windows_width(),
                                                    (unsigned)(windows_height()+LINUX_STATUS_HEIGHT)});
    if (!image.rgb) { screen_share_close(share); return; }
    share->width=image.width;
    share->height=image.height;
    share->pixels=image.rgb;
    share->pixel_bytes=(size_t)image.width*image.height*3;
    share->output[0]='F';
  }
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
  if (share->pixels) {
    ssize_t n=send_part(share, share->pixels+share->pixels_sent,share->pixel_bytes-share->pixels_sent);
    if (n<0) { screen_share_close(share); return; }
    share->pixels_sent+=(size_t)n;
    if (share->pixels_sent<share->pixel_bytes) return;
    free(share->pixels);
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
  if (events&(POLLHUP|POLLERR|POLLNVAL)) screen_share_close(share);
  if (share->channel<0) return;
  prepare_frame(share);
  if (share->channel>=0 && ((events&POLLOUT) || !share->header_sent)) transmit_frame(share);
}
