/* 以記憶體面板與 Unix socket 檢查螢幕共享的桌面端擷取通道。 */
#undef NDEBUG
#include "../linux/screen-share.c"
#include <assert.h>
#include <stdio.h>

enum { WIDTH = 1280, HEIGHT = 720, FULL_BYTES = WIDTH*HEIGHT*3, PACKET_BYTES = SCREEN_SHARE_PACKET_BYTES };
static unsigned full_captures, patch_captures;
static uint8_t received[PACKET_BYTES+FULL_BYTES];
static struct ScreenShare session={.channel=-1};

int windows_width(void) { return WIDTH; }
int windows_height(void) { return HEIGHT-LINUX_STATUS_HEIGHT; }
void desktop_invalidate(void) {}
void desktop_release_pointer(void) {}
void desktop_cancel_input_shift(void) {}
bool linux_physical_key_held(unsigned key) { (void)key; return false; }
void on_key(unsigned key,bool down) { (void)key; (void)down; }
void linux_pointer(int x,int y,bool down,bool visible) { (void)x; (void)y; (void)down; (void)visible; }
void linux_pointer_context(void) {}
void linux_pointer_wheel(int lines) { (void)lines; }

struct CaptureImage linux_capture_panel(struct Region area) {
  assert(!area.x && !area.y && area.w == WIDTH && area.h == HEIGHT);
  uint8_t *rgb = calloc(FULL_BYTES,1);
  assert(rgb);
  ++full_captures;
  return (struct CaptureImage){rgb,area.w,area.h};
}
struct CaptureImage linux_capture_panel_region(struct Region area,struct Region *oriented) {
  size_t bytes = (size_t)area.w*area.h*3;
  uint8_t *rgb = malloc(bytes);
  assert(rgb && bytes);
  memset(rgb,(int)++patch_captures,bytes);
  *oriented = area;
  return (struct CaptureImage){rgb,area.w,area.h};
}

static size_t request_frame(int viewer,bool patches,bool force) {
  assert(process_packet(&session,(unsigned char[PACKET_BYTES]){'F',patches ? 1 : 0,force ? 1 : 0},force));
  prepare_frame(&session);
  size_t size = 0;
  for (unsigned round = 0; session.replying && round < 128; ++round) {
    transmit_frame(&session);
    if (size == sizeof received) break;
    ssize_t n;
    while ((n = recv(viewer,received+size,sizeof received-size,MSG_DONTWAIT)) > 0) {
      size += (size_t)n;
      if (size == sizeof received) break;
    }
  }
  assert(!session.replying && size >= PACKET_BYTES);
  assert(word(received+2) == WIDTH && word(received+4) == HEIGHT);
  return size;
}
static size_t request(int viewer,bool patches) { return request_frame(viewer,patches,false); }

int main(void) {
  int channel[2];
  assert(socketpair(AF_UNIX,SOCK_STREAM,0,channel) == 0);
  session.channel = channel[0];
  const size_t full = request(channel[1],true);
  assert(received[0] == 'F' && full == PACKET_BYTES+FULL_BYTES && full_captures == 1);
  const struct DamageRegions before = {.count=1,.areas={{10,30,16,24}}};
  const struct DamageRegions after = {.count=1,.areas={{800,600,16,24}}};
  screen_share_presented(&session,&before);
  screen_share_presented(&session,&after);
  const size_t partial = request(channel[1],true);
  assert(received[0] == 'D' && received[1] == 2 && full_captures == 1 && patch_captures == 2);
  const size_t block = PACKET_BYTES+16*24*3;
  assert(partial == PACKET_BYTES+2*block);
  assert(word(received+PACKET_BYTES) == 10 && received[2*PACKET_BYTES] == 1);
  assert(word(received+PACKET_BYTES+block) == 800 && received[2*PACKET_BYTES+block] == 2);
  assert(request(channel[1],true) == PACKET_BYTES && received[0] == 'N');
  screen_share_presented(&session,&after);
  assert(request(channel[1],false) == full && received[0] == 'F');
  screen_share_presented(&session,&(struct DamageRegions){.count=1,.areas={{0,0,WIDTH,HEIGHT}}});
  assert(request(channel[1],true) == full && received[0] == 'F' && full_captures == 3);
  screen_share_close(&session);
  close(channel[1]);
  assert(session.channel<0 && session.width==0);
  assert(socketpair(AF_UNIX,SOCK_STREAM,0,channel) == 0);
  session.channel = channel[0];
  assert(request(channel[1],true) == full && received[0] == 'F' && full_captures == 4);
  assert(!process_packet(&session,(unsigned char[PACKET_BYTES]){'F',1},true));
  assert(process_packet(&session,(unsigned char[PACKET_BYTES]){'A'},true));
  assert(request_frame(channel[1],true,true)==full && received[0]=='F' && full_captures==5);
  assert(process_packet(&session,(unsigned char[PACKET_BYTES]){'K',1,KEY_A},true));
  assert(screen_share_key_held(KEY_A));
  assert(process_packet(&session,(unsigned char[PACKET_BYTES]){'E'},true));
  assert(!screen_share_key_held(KEY_A) && !session.connected && session.channel==channel[0]);
  screen_share_close(&session);
  close(channel[1]);
  printf("桌面擷取從 %zu 降至 %zu 位元組（兩個 16×24 區塊），並通過授權與鍵盤釋放測試。\n",full,partial);
  return 0;
}
