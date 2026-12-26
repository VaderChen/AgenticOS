/* 以記憶體面板與 Unix socket 檢查螢幕共享的桌面端擷取通道。 */
#undef NDEBUG
#include "../linux/sharing/screen-share.c"
#include <assert.h>
#include <stdio.h>

enum { WIDTH = 1280, HEIGHT = 720, FULL_BYTES = WIDTH*HEIGHT*3, PACKET_BYTES = SCREEN_SHARE_PACKET_BYTES };
static unsigned full_captures, patch_captures;
static unsigned panel_reads, rotation;
static bool frame_ready=true, fail_read;
static uint8_t received[PACKET_BYTES+FULL_BYTES];
static struct ScreenShare session={.channel=-1};

struct ClipboardFiles clipboard_files;
static char text[CLIPBOARD_CAPACITY];
static bool locked,got_png;
void clipboard_begin_files(void) { assert(false); }
bool clipboard_take_image(char *data,size_t bytes) {
  assert(bytes==65536 && !data[bytes]);
  for (size_t i=0;i<bytes;++i) assert(data[i]==(i<32768?'A':'B'));
  free(data);
  got_png=true;
  return true;
}
bool screen_guard_active(void) { return locked; }
bool clipboard_copy(const char *value) {
  strcpy(text,value);
  ++clipboard_files.revision;
  return true;
}
bool clipboard_paste_versioned(char *dst,uint64_t *revision) {
  *revision=clipboard_files.revision;
  strcpy(dst,text);
  return *dst!=0;
}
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

bool linux_shared_frame_size(unsigned *width,unsigned *height) {
  *width = rotation==90 ? HEIGHT : WIDTH;
  *height = rotation==90 ? WIDTH : HEIGHT;
  return frame_ready;
}
bool linux_read_shared_panel(void (*capture)(const struct BootPanel *,void *),void *context) {
  assert(frame_ready);
  ++panel_reads;
  const struct BootPanel panel = {.width=WIDTH,.height=HEIGHT,.rotation=rotation};
  capture(&panel,context);
  return !fail_read;
}
struct CaptureImage screenshot_pixels(const struct BootPanel *panel,struct Region area) {
  assert(!area.x && !area.y && area.w == WIDTH && area.h == HEIGHT);
  uint8_t *rgb = calloc(FULL_BYTES,1);
  assert(rgb);
  ++full_captures;
  struct Region dimensions=screenshot_orient_region(area,panel->width,panel->height,panel->rotation);
  return (struct CaptureImage){rgb,dimensions.w,dimensions.h};
}
bool screenshot_copy_pixels(const struct BootPanel *panel,struct Region area,uint8_t *rgb,size_t bytes) {
  assert(panel->width==WIDTH && panel->height==HEIGHT && rgb && bytes==(size_t)area.w*area.h*3);
  memset(rgb,(int)++patch_captures,bytes);
  return true;
}

static size_t take_frame(int viewer) {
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
  assert(word(received+2) == (rotation==90 ? HEIGHT : WIDTH) &&
         word(received+4) == (rotation==90 ? WIDTH : HEIGHT));
  return size;
}
static size_t request_frame(int viewer,bool patches,bool force) {
  assert(process_packet(&session,(unsigned char[PACKET_BYTES]){'F',patches ? 1 : 0,force ? 1 : 0},force));
  return take_frame(viewer);
}
static size_t request(int viewer,bool patches) { return request_frame(viewer,patches,false); }

int main(void) {
  int channel[2];
  assert(socketpair(AF_UNIX,SOCK_STREAM,0,channel) == 0);
  session.channel = channel[0];
  const size_t full = request(channel[1],true);
  assert(received[0] == 'F' && full == PACKET_BYTES+FULL_BYTES && full_captures == 1 && panel_reads==1);
  const struct DamageRegions before = {.count=1,.areas={{10,30,16,24}}};
  const struct DamageRegions after = {.count=1,.areas={{800,600,16,24}}};
  assert(process_packet(&session,(unsigned char[PACKET_BYTES]){'F',1},false));
  frame_ready = false;
  screen_share_presented(&session,&before);
  prepare_frame(&session);
  assert(session.requested && !session.replying && session.damage.count==1 && panel_reads==1);
  screen_share_presented(&session,&after);
  frame_ready = true;
  fail_read = true;
  prepare_frame(&session);
  assert(session.requested && !session.replying && !session.pixels && session.damage.count==2 && panel_reads==2);
  fail_read = false;
  const size_t partial = take_frame(channel[1]);
  assert(received[0] == 'D' && received[1] == 2 && full_captures == 1 && patch_captures == 4 && panel_reads==3);
  const size_t block = PACKET_BYTES+16*24*3;
  assert(partial == PACKET_BYTES+2*block);
  assert(word(received+PACKET_BYTES) == 10 && received[2*PACKET_BYTES] == 3);
  assert(word(received+PACKET_BYTES+block) == 800 && received[2*PACKET_BYTES+block] == 4);
  assert(request(channel[1],true) == PACKET_BYTES && received[0] == 'N' && panel_reads==3);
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
  const unsigned char clip_request[8]={'F',1,0,0,0,0,1};
  assert(process_packet(&session,(unsigned char[8]){'C',0,3},true));
  assert(write(channel[1],"abc",1)==1);
  receive_events(&session,true);
  assert(!*text);
  assert(write(channel[1],"bc",2)==2);
  receive_events(&session,true);
  assert(!strcmp(text,"abc"));
  assert(process_packet(&session,clip_request,true) && take_frame(channel[1])==8);
  assert(clipboard_copy("桌面"));
  assert(process_packet(&session,clip_request,true) && take_frame(channel[1])==14);
  assert(word(received+6)==6 && !memcmp(received+8,"桌面",6));
  locked=true;
  assert(clipboard_copy("lock"));
  assert(process_packet(&session,clip_request,true) && take_frame(channel[1])==8);
  locked=false;
  // 兩段圖片之間穿插一次完整的畫面擷取，不可以提前覆蓋剪貼簿或中斷串流。
  unsigned char piece[32768];
  for (int i=0;i<2;i++) {
    memset(piece,'A'+i,sizeof piece);
    assert(process_packet(&session,(unsigned char[8]){'C',1,0,0,1,0,0,128},true));
    assert(write(channel[1],piece,sizeof piece)==sizeof piece);
    receive_events(&session,true);
    assert(got_png==(i==1) && session.connected);
    assert(screen_share_receiving_attachment()==(i==0));
    assert(request_frame(channel[1],true,true)==full && received[0]=='F');
  }
  assert(!apply_input(&session,(unsigned char[PACKET_BYTES]){'K',1,150}));
  assert(apply_input(&session,(unsigned char[PACKET_BYTES]){'K',1,194}));
  assert(screen_share_key_held(194));
  assert(process_packet(&session,(unsigned char[PACKET_BYTES]){'E'},true));
  assert(!screen_share_key_held(KEY_A) && !screen_share_key_held(194) && !session.connected && session.channel==channel[0]);
  assert(request(channel[1],true)==full && received[0]=='F');
  // 串流全幀沿用緩衝區，但閒置後釋放記憶體。
  assert(process_packet(&session,(unsigned char[PACKET_BYTES]){'A'},true));
  assert(request_frame(channel[1],false,true)==full && session.spare);
  uint8_t *old=session.spare;
  unsigned allocations=full_captures;
  assert(request_frame(channel[1],false,true)==full && session.spare==old);
  assert(full_captures==allocations && received[PACKET_BYTES]!=0);
  for (int i=0;i<15;i++) assert(request(channel[1],false)==PACKET_BYTES && received[0]=='N');
  assert(!session.spare);
  rotation = 90;
  assert(request(channel[1],true)==full && received[0]=='F');
  screen_share_presented(&session,&before);
  assert(request(channel[1],true)==PACKET_BYTES+block && received[0]=='D');
  assert(word(received+PACKET_BYTES)==30 && word(received+PACKET_BYTES+2)==WIDTH-10-16);
  assert(word(received+PACKET_BYTES+4)==24 && word(received+PACKET_BYTES+6)==16);
  screen_share_close(&session);
  close(channel[1]);
  printf("桌面擷取從 %zu 降至 %zu 位元組（兩個 16×24 區塊），並通過授權與鍵盤釋放測試。\n",full,partial);
  return 0;
}
