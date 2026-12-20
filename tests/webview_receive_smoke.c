/* 透過真正的 Linux socketpair 分段傳送，只有完整且有效的畫格才可見。 */
#undef NDEBUG
#define _GNU_SOURCE
#include <stdlib.h>
static unsigned resize_calls;
static size_t fail_resize;
static void *count_resize(void *p, size_t n) {
  ++resize_calls;
  if (fail_resize && n==fail_resize) {
    fail_resize=0;
    return NULL;
  }
  return realloc(p,n);
}
#define realloc count_resize
#include "../linux/webview/client.c"
#undef realloc
#include <assert.h>

static uint64_t test_now = 1000;
static uint64_t now(void) { return test_now; }
const Hardware hal = {.millis = now};
uint64_t memory_pages(bool available) { (void)available; return 0; }
static unsigned changes, detached;
void linux_image_detach(const uint32_t *pixels) {
  assert(pixels && pixels == wc->front);
  ++detached;
}
void desktop_invalidate(void) { changes++; }

static int connect_peer(void) {
  int pair[2];
  assert(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);
  wc->channel = pair[0];
  wc->ready = wc->attached = true;
  return pair[1];
}
static void deliver(int peer, const void *data, size_t bytes) {
  assert(write(peer, data, bytes) == (ssize_t)bytes);
  webview_poll();
}
static void ack(int peer) {
  struct WebPacket p;
  assert(recv(peer, &p, sizeof p, MSG_DONTWAIT) == sizeof p && p.type == WEB_ACK);
}
static void visibility_packet(int peer, bool shown) {
  struct WebPacket packet;
  assert(recv(peer,&packet,sizeof packet,MSG_DONTWAIT) == sizeof packet);
  assert(packet.type == WEB_VISIBILITY && packet.x == (unsigned)shown && !packet.y && !packet.bytes);
}
static void check_visibility(void) {
  uint64_t start = test_now;
  int peer = connect_peer();
  wc->ready = wc->attached = false;
  webview_set_visible(false);
  struct WebPacket hello = {.type=WEB_READY,.x=WEB_VISIBILITY_SUPPORT}, packet;
  deliver(peer,&hello,sizeof hello);
  visibility_packet(peer,false);
  wc->attached = true;
  // 握手完成後尚未顯示的頁面不會產生首張快照，也不應因暫停而逾時。
  test_now += 610000;
  webview_set_visible(false);
  webview_poll();
  assert(!wc->failed && recv(peer,&packet,sizeof packet,MSG_DONTWAIT) < 0 && errno == EAGAIN);
  webview_set_visible(true);
  webview_poll();
  visibility_packet(peer,true);
  webview_set_visible(false);
  visibility_packet(peer,false);
  const struct WebPacket frame = {WEB_FRAME,2,1,8};
  const uint32_t pixels[2] = {0xff123456,0xff654321};
  deliver(peer,&frame,sizeof frame);
  deliver(peer,pixels,sizeof pixels);
  assert(wc->frame_ack_pending && recv(peer,&packet,sizeof packet,MSG_DONTWAIT) < 0 && errno == EAGAIN);
  webview_set_visible(true);
  webview_set_visible(true);
  webview_poll();
  visibility_packet(peer,true);
  ack(peer);
  assert(!wc->failed && recv(peer,&packet,sizeof packet,MSG_DONTWAIT) < 0 && errno == EAGAIN);
  close(peer);
  webview_close();
  // 重新連到舊引擎時不可沿用前一條通道的能力。
  test_now = start;
  peer = connect_peer();
  wc->ready = wc->attached = false;
  hello.x = 0;
  deliver(peer,&hello,sizeof hello);
  webview_set_visible(false);
  webview_set_visible(true);
  assert(!wc->failed && recv(peer,&packet,sizeof packet,MSG_DONTWAIT) < 0 && errno == EAGAIN);
  close(peer);
  webview_close();
}
static void motion_packet(int peer, bool reduced) {
  struct WebPacket packet;
  assert(recv(peer,&packet,sizeof packet,MSG_DONTWAIT) == sizeof packet);
  assert(packet.type == WEB_REDUCED_MOTION && packet.x == (unsigned)reduced && !packet.y && !packet.bytes);
}
static void check_motion_preference(void) {
  webview_set_reduced_motion(true);
  int peer = connect_peer();
  wc->ready = wc->attached = false;
  struct WebPacket hello = {.type=WEB_READY,.x=WEB_DIRECT_LOAD | WEB_REDUCED_MOTION_SUPPORT};
  deliver(peer,&hello,sizeof hello);
  motion_packet(peer,true);
  struct WebPacket packet;
  assert(recv(peer,&packet,sizeof packet,MSG_DONTWAIT) == sizeof packet);
  assert(packet.type == WEB_FEATURES && packet.x == WEB_DIRECT_LOAD && packet.y == 1);
  webview_set_reduced_motion(true);
  assert(recv(peer,&packet,sizeof packet,MSG_DONTWAIT) < 0 && errno == EAGAIN);
  webview_set_reduced_motion(false);
  motion_packet(peer,false);
  webview_set_reduced_motion(true);
  motion_packet(peer,true);
  close(peer);
  webview_close();

  peer = connect_peer();
  wc->ready = wc->attached = false;
  hello.x = WEB_DIRECT_LOAD;
  deliver(peer,&hello,sizeof hello);
  assert(recv(peer,&packet,sizeof packet,MSG_DONTWAIT) == sizeof packet);
  assert(packet.type == WEB_FEATURES && packet.x == WEB_DIRECT_LOAD && packet.y == 1);
  webview_set_reduced_motion(false);
  assert(!wc->failed && recv(peer,&packet,sizeof packet,MSG_DONTWAIT) < 0 && errno == EAGAIN);
  close(peer);
  webview_close();
}
static void pending_outer_frame(int peer, const uint32_t *previous) {
  unsigned w, h;
  assert(webview_pixels(&w, &h) == previous && w == 2 && h == 2);
  assert(previous[0] == 0x12345678 && previous[3] == 0xffffffff);
  struct WebPacket p;
  assert(recv(peer, &p, sizeof p, MSG_DONTWAIT) == -1 && errno == EAGAIN);
}
static void check_fragment(unsigned split, unsigned type) {
  int peer = connect_peer();
  const uint32_t raw[] = {0x12345678, 0x112233, 0, 0xffffffff};
  const struct WebPacket first = {WEB_FRAME, 2, 2, sizeof raw};
  deliver(peer, &first, sizeof first);
  deliver(peer, raw, sizeof raw);
  ack(peer);
  unsigned w, h;
  const uint32_t *previous = webview_pixels(&w, &h);
  const uint32_t runs[] = {12, 0xff336699, 1, 0x01020304, 11, 0};
  const struct WebPacket next = {type | WEB_RLE_FLAG, 6, 4, sizeof runs};
  const uint8_t *head = (const uint8_t *)&next, *body = (const uint8_t *)runs;
  unsigned before = changes;
  for (size_t i = 0; i < sizeof next; ++i)
    deliver(peer, head + i, 1);
  for (size_t i = 0; i < sizeof runs;) {
    size_t n = sizeof runs - i;
    if (n > split) n = split;
    deliver(peer, body + i, n);
    i += n;
    if (i < sizeof runs) {
      assert(!wc->failed && changes == before);
      pending_outer_frame(peer, previous);
    }
  }
  ack(peer);
  const uint32_t *p = webview_pixels(&w, &h);
  assert(changes == before + 1 && w == 6 && h == 4 && !wc->failed);
  for (unsigned i = 0; i < 24; ++i)
    assert(p[i] == (i < 12 ? runs[1] : i == 12 ? runs[3] : 0));
  close(peer);
  webview_close();
}
static void reject(unsigned n, int truncate_frame) {
  int peer = connect_peer();
  uint32_t pair[2] = {n, 0x1234};
  struct WebPacket p = {WEB_FRAME | WEB_RLE_FLAG, 4, 4, sizeof pair};
  deliver(peer, &p, sizeof p);
  deliver(peer, pair, truncate_frame ? 7 : sizeof pair);
  if (truncate_frame) {
    assert(!wc->failed);
    shutdown(peer, SHUT_WR);
    webview_poll();
  }
  unsigned w, h;
  assert(wc->failed && !webview_pixels(&w, &h));
  close(peer);
  webview_close();
}
static void check_large(void) {
  int peer = connect_peer();
  const unsigned w = 1024, h = 768, pairs = w * h / 4;
  const struct WebPacket packet = {WEB_FRAME | WEB_RLE_FLAG, w, h, pairs * 8};
  deliver(peer, &packet, sizeof packet);
  uint32_t *data = malloc(packet.bytes);
  assert(data);
  for (unsigned i = 0; i < pairs; i++) {
    data[2*i] = 4;
    data[2*i+1] = i * 977u;
  }
  /* 第二幀只改一個色段，跨解碼區塊分段送入時仍保留第一幀。 */
  const unsigned changed_run = pairs / 2;
  for (unsigned pass = 0; pass < 2; pass++) {
    if (pass) {
      data[changed_run*2+1] ^= 1;
      deliver(peer, &packet, sizeof packet);
    }
    unsigned before = changes;
    for (size_t offset = 0; offset < packet.bytes;) {
      size_t n = packet.bytes - offset;
      if (n > 24579) n = 24579;
      deliver(peer, (const uint8_t *)data + offset, n);
      offset += n;
      if (offset < packet.bytes) {
        assert(changes == before);
        if (pass) assert(wc->front[changed_run*4] == changed_run*977u);
      }
    }
    ack(peer);
    unsigned width, height;
    const uint32_t *pixels = webview_pixels(&width, &height);
    assert(width == w && height == h && changes == before + 1);
    for (unsigned i = 0; i < w*h; i++)
      assert(pixels[i] == data[(i/4)*2+1]);
    struct WebPixelSpan span = webview_frame_damage();
    if (pass) assert(span.start == changed_run*4 && span.count == 4);
    else assert(!span.count);
  }
  free(data);
  close(peer);
  webview_close();
}
static void check_repeated(void) {
  int peer = connect_peer();
  struct WebPacket p = {WEB_FRAME | WEB_RLE_FLAG, 8, 4, 8};
  const uint32_t run[] = {32, 123};
  deliver(peer, &p, sizeof p);
  deliver(peer, run, sizeof run);
  ack(peer);
  unsigned w, h, before = changes;
  const uint32_t *first = webview_pixels(&w, &h);
  uint32_t raw[32];
  for (unsigned i = 0; i < 32; i++) raw[i] = 123;
  p.type = WEB_FRAME_DMA;
  p.bytes = sizeof raw;
  deliver(peer, &p, sizeof p);
  deliver(peer, raw, sizeof raw);
  ack(peer);
  assert(changes == before && webview_pixels(&w, &h) == first);
  raw[31] ^= 0xff000000;
  deliver(peer, &p, sizeof p);
  deliver(peer, raw, sizeof raw);
  ack(peer);
  assert(changes == before+1 && webview_pixels(&w, &h)[31] == raw[31]);
  p.x = 4;
  p.y = 8;
  deliver(peer, &p, sizeof p);
  deliver(peer, raw, sizeof raw);
  ack(peer);
  assert(changes == before+2 && webview_pixels(&w, &h)[31] == raw[31] && w == 4 && h == 8);
  close(peer);
  webview_close();
}
/* 完整畫格同樣可以縮小圖層更新，首尾跨越向量區塊時也要精確。 */
static void check_full_frame_damage(void) {
  int peer = connect_peer();
  uint32_t raw[17*19] = {0};
  struct WebPacket packet = {WEB_FRAME, 17, 19, sizeof raw};
  deliver(peer, &packet, sizeof packet);
  deliver(peer, raw, sizeof raw);
  ack(peer);
  assert(!webview_frame_damage().count);
  const struct WebPixelSpan cases[] = {{0,1}, {63,2}, {127,65}, {322,1}, {0,323}, {64,1}, {64,1}};
  for (unsigned i=0; i<sizeof cases/sizeof *cases; ++i) {
    unsigned start=cases[i].start, end=start+cases[i].count;
    raw[start] ^= 0x01000000;
    if (end>start+1) raw[end-1] ^= 0x00000001;
    packet.type=i%2 ? WEB_FRAME : WEB_FRAME_DMA;
    unsigned before=changes;
    deliver(peer,&packet,sizeof packet);
    deliver(peer,raw,sizeof raw-1);
    assert(changes==before && !webview_frame_damage().count);
    deliver(peer,(const uint8_t *)raw+sizeof raw-1,1);
    ack(peer);
    struct WebPixelSpan span=webview_frame_damage();
    assert(changes==before+1 && !memcmp(wc->front,raw,sizeof raw));
    assert(span.start==start && span.count==cases[i].count);
    deliver(peer,&packet,sizeof packet);
    deliver(peer,raw,sizeof raw);
    ack(peer);
    assert(changes==before+1 && !webview_frame_damage().count);
  }
  unsigned before=changes;
  packet.x=19;
  packet.y=17;
  deliver(peer,&packet,sizeof packet);
  deliver(peer,raw,sizeof raw);
  ack(peer);
  assert(changes==before+1 && !webview_frame_damage().count);
  close(peer);
  webview_close();
}
/* 完整畫格分段送入，檢查原始與非緊湊色段更新均可只靠分區還原。 */
static void check_sparse_full(bool runs) {
  enum { W=512,H=128,N=W*H };
  static uint32_t raw[N],copy[N],encoded[N/2];
  struct LayerPatch parts[GFX_LAYER_PATCH_LIMIT];
  int peer=connect_peer();
  memset(raw,0,sizeof raw);
  for (unsigned frame=0;frame<5;++frame) {
    if (frame==1 || frame==4) raw[4]=raw[N-8]=frame;
    if (frame==2) for (unsigned i=0;i<=GFX_LAYER_PATCH_LIMIT;i++) raw[i*448]=2;
    if (frame==3) for (unsigned i=0;i<N;++i) raw[i]=3;
    for (unsigned i=0;i<N;i+=4) {
      raw[i+1]=raw[i+2]=raw[i+3]=raw[i];
      encoded[i/2]=4; encoded[i/2+1]=raw[i];
    }
    struct WebPacket packet={runs ? WEB_FRAME|WEB_RLE_FLAG : WEB_FRAME_DMA,W,H,runs?sizeof encoded:sizeof raw};
    const uint8_t *data=(const void *)(runs?encoded:raw);
    deliver(peer,&packet,sizeof packet);
    for (unsigned at=0;at<packet.bytes;at+=4096) {
      assert(!webview_frame_patches(parts,GFX_LAYER_PATCH_LIMIT));
      deliver(peer,data+at,4096);
    }
    ack(peer);
    assert(!wc->failed && !memcmp(wc->front,raw,sizeof raw));
    unsigned n=webview_frame_patches(parts,GFX_LAYER_PATCH_LIMIT);
    if (frame==1 || frame==4) {
      assert(n==2 && !webview_frame_patches(parts,1));
      for (unsigned i=0;i<n;++i) {
        unsigned a=parts[i].first,w=parts[i].width;
        assert(a<N && w<=N-a && w==4);
        memcpy(copy+a,wc->front+a,w*sizeof *copy);
      }
      assert(!memcmp(copy,raw,sizeof raw));
    } else {
      assert(!n);
      memcpy(copy,raw,sizeof copy);
    }
  }
  close(peer);
  webview_close();
}
static void check_compact_updates(void) {
  int peer = connect_peer();
  struct WebPacket packet = {WEB_FRAME | WEB_RLE_FLAG, 16, 16, 0};
  const uint32_t first[] = {40, 1, 80, 2, 80, 3, 56, 4};
  const uint32_t split[] = {40, 1, 23, 2, 57, 2, 80, 3, 56, 4};
  const uint32_t middle[] = {40, 1, 23, 2, 57, 9, 80, 3, 56, 4};
  const uint32_t *frames[] = {first, first, split, middle};
  const unsigned lengths[] = {sizeof first, sizeof first, sizeof split, sizeof middle};
  unsigned before = changes;
  for (unsigned i = 0; i < 4; i++) {
    packet.type = (i & 1 ? WEB_FRAME_DMA : WEB_FRAME) | WEB_RLE_FLAG;
    packet.bytes = lengths[i];
    deliver(peer, &packet, sizeof packet);
    deliver(peer, frames[i], packet.bytes - 1);
    if (i) assert(wc->front[63] == 2 && changes == before + 1);
    deliver(peer, (const uint8_t *)frames[i] + packet.bytes - 1, 1);
    ack(peer);
    assert(changes == before + (i == 3 ? 2 : 1));
    for (unsigned x = 0; x < 256; x++)
      assert(wc->front[x] == (x < 40 ? 1u : x < 63 ? 2u : x < 120 ? (i == 3 ? 9u : 2u) :
                          x < 200 ? 3u : 4u));
  }
  /* 像素總數與內容相同，畫布尺寸改變仍須重繪。 */
  packet.x = 32;
  packet.y = 8;
  deliver(peer, &packet, sizeof packet);
  deliver(peer, middle, sizeof middle);
  ack(peer);
  assert(wc->frame_width == 32 && wc->frame_height == 8 && changes == before + 3);
  /* 在已知的相同首尾之間提供錯誤長度，整張已顯示的畫面應保留。 */
  uint32_t invalid[sizeof middle / sizeof *middle];
  memcpy(invalid, middle, sizeof invalid);
  invalid[2] = UINT32_MAX;
  uint32_t saved[256];
  memcpy(saved, wc->front, sizeof saved);
  deliver(peer, &packet, sizeof packet);
  deliver(peer, invalid, sizeof invalid);
  assert(wc->failed && !memcmp(saved, wc->front, sizeof saved));
  close(peer);
  webview_close();
}

static void check_delta_updates(void) {
  int peer = connect_peer();
  wc->ready = wc->attached = false;
  const struct WebPacket hello = {.type = WEB_READY, .x = WEB_RLE_SUPPORT | WEB_RLE_DELTA_SUPPORT};
  deliver(peer, &hello, sizeof hello);
  struct WebPacket response;
  assert(recv(peer, &response, sizeof response, MSG_DONTWAIT) == sizeof response);
  assert(response.type == WEB_FEATURES && response.x == hello.x);

  const uint32_t full[] = {8, 1, 8, 2, 8, 3, 8, 4};
  struct WebPacket packet = {WEB_FRAME | WEB_RLE_FLAG, 8, 4, sizeof full};
  deliver(peer, &packet, sizeof packet);
  deliver(peer, full, sizeof full);
  ack(peer);
  unsigned before = changes;
  assert(wc->front[8] == 2);

  const uint32_t update[] = {2, 4, 8, 9};
  packet.type |= WEB_RLE_DELTA_FLAG;
  packet.bytes = sizeof update;
  deliver(peer, &packet, sizeof packet);
  for (unsigned i = 0; i < sizeof update; i++) {
    deliver(peer, (const uint8_t *)update + i, 1);
    if (i + 1 < sizeof update)
      assert(wc->front[8] == 2 && changes == before);
  }
  ack(peer);
  for (unsigned i = 0; i < 32; i++)
    assert(wc->front[i] == (i / 8 == 1 ? 9u : full[i / 8 * 2 + 1]));
  assert(changes == before + 1);
  struct WebPixelSpan damage = webview_frame_damage();
  assert(damage.start == 8 && damage.count == 8);

  const uint32_t same[] = {8, 0};
  packet.bytes = sizeof same;
  deliver(peer, &packet, sizeof packet);
  deliver(peer, same, sizeof same);
  ack(peer);
  assert(changes == before + 1 && wc->front[8] == 9 && !webview_frame_damage().count);

  // 即使新封包的長度整齊，像素總數不符也不得寫入已顯示的畫布。
  const uint32_t invalid[] = {2, 4, 7, 6};
  packet.bytes = sizeof invalid;
  deliver(peer, &packet, sizeof packet);
  deliver(peer, invalid, sizeof invalid);
  assert(wc->failed && wc->front[8] == 9 && wc->front[31] == 4 && !webview_frame_damage().count);
  close(peer);
  webview_close();
}

/* 同一個畫面可以有多種合法的色段切法。用逐像素參考值檢查繪製與通知範圍。 */
static void check_run_damage(bool delta) {
  enum { N=1024, BORDER=1 };
  int peer=connect_peer();
  wc->allow_delta=true;
  uint32_t previous[N]={0}, next[N], packet[N];
  struct WebPacket p={WEB_FRAME|WEB_RLE_FLAG, 32, 32, 0};
  unsigned seed=29;
  for (unsigned frame=0;frame<512;++frame) {
    unsigned lo=delta ? BORDER : 0, hi=N-lo;
    memcpy(next,previous,sizeof next);
    seed=seed*1664525u+1013904223u;
    unsigned start=lo+(seed>>10)%(hi-lo);
    unsigned end=start+1+seed%(hi-start);
    switch (frame%8) {
      case 0: start=lo; end=hi; break;
      case 1: end=start+1; break;
      case 2: start=lo; end=lo+1; break;
      case 3: start=hi-1; end=hi; break;
      case 4: end=start; break;
    }
    for (unsigned i=start;i<end;++i) next[i]=(seed>>20)%5+1;
    unsigned words=0;
    if (delta) {
      packet[words++]=frame ? 2 : 1;
      packet[words++]=frame ? 2 : 0;
      if (frame) p.type|=WEB_RLE_DELTA_FLAG;
    }
    for (unsigned i=lo;i<hi;) {
      unsigned n=1;
      while (i+n<hi && next[i+n]==next[i] && n<37+frame%71) ++n;
      packet[words++]=n;
      packet[words++]=next[i];
      i+=n;
    }
    if (delta && !frame) { packet[words++]=1; packet[words++]=0; }
    p.bytes=words*sizeof *packet;
    assert(p.bytes<=N);
    unsigned before=changes;
    deliver(peer,&p,sizeof p);
    deliver(peer,packet,p.bytes);
    ack(peer);
    assert(!wc->failed && !memcmp(next,wc->front,sizeof next));
    unsigned left=0,right=N;
    while (left<N && previous[left]==next[left]) ++left;
    while (right>left && previous[right-1]==next[right-1]) --right;
    struct WebPixelSpan span=webview_frame_damage();
    assert(changes==before+(!frame || right>left));
    if (!frame || left==right) assert(!span.count);
    else assert(span.start==left && span.count==right-left);
    memcpy(previous,next,sizeof next);
  }
  close(peer);
  webview_close();
}

/* 壓縮畫格和增量色段都要能表示不連續的改色。超過清單上限必須退回完整區間。 */
static void check_sparse_runs(bool delta, unsigned pieces) {
  enum { W=512,H=128,N=W*H };
  int peer=connect_peer();
  wc->allow_delta=true;
  uint32_t base[]={1,4,1,5,N-4,1,1,5,1,4};
  struct WebPacket p={WEB_FRAME|WEB_RLE_FLAG,W,H,sizeof base};
  deliver(peer,&p,sizeof p);
  deliver(peer,base,sizeof base);
  ack(peer);
  uint32_t runs[4*GFX_LAYER_PATCH_LIMIT+16];
  unsigned n=0;
  if (delta) {
    p.type|=WEB_RLE_DELTA_FLAG;
    runs[n++]=4; runs[n++]=4;
  } else {
    runs[n++]=1; runs[n++]=4;
    runs[n++]=1; runs[n++]=5;
  }
  unsigned cursor=2;
  for (unsigned i=0;i<pieces;++i) {
    unsigned at=100+i*(N-200)/(pieces-1);
    runs[n++]=at-cursor; runs[n++]=1;
    runs[n++]=3; runs[n++]=2;
    cursor=at+3;
  }
  runs[n++]=N-2-cursor; runs[n++]=1;
  if (!delta) {
    runs[n++]=1; runs[n++]=5;
    runs[n++]=1; runs[n++]=4;
  }
  p.bytes=n*sizeof *runs;
  deliver(peer,&p,sizeof p);
  deliver(peer,runs,p.bytes-1);
  struct LayerPatch parts[GFX_LAYER_PATCH_LIMIT];
  assert(!webview_frame_patches(parts,GFX_LAYER_PATCH_LIMIT) && wc->front[100]==1);
  deliver(peer,(uint8_t *)runs+p.bytes-1,1);
  ack(peer);
  assert(!webview_frame_patches(parts,pieces-1));
  unsigned count=webview_frame_patches(parts,GFX_LAYER_PATCH_LIMIT);
  assert(count==(pieces<=GFX_LAYER_PATCH_LIMIT ? pieces : 0));
  struct WebPixelSpan damage=webview_frame_damage();
  assert(damage.start==100 && damage.count==N-197);
  unsigned expected=2;
  for (unsigned i=0;i<pieces;++i) {
    unsigned at=100+i*(N-200)/(pieces-1);
    if (count) assert(parts[i].first==at && parts[i].width==3 && parts[i].rows==1);
    while (expected<at) assert(wc->front[expected++]==1);
    while (expected<at+3) assert(wc->front[expected++]==2);
  }
  while (expected<N-2) assert(wc->front[expected++]==1);
  assert(!webview_poll_frame() && !webview_frame_patches(parts,GFX_LAYER_PATCH_LIMIT));
  close(peer);
  webview_close();
}

static void check_delta_splice(void) {
  int peer = connect_peer();
  wc->allow_delta = true;
  const uint32_t full[] = {32, 1, 32, 2, 32, 3, 32, 4};
  struct WebPacket packet = {WEB_FRAME | WEB_RLE_FLAG, 16, 8, sizeof full};
  deliver(peer, &packet, sizeof packet);
  deliver(peer, full, sizeof full);
  ack(peer);
  unsigned before = changes;

  const uint32_t split[] = {2, 4, 5, 2, 27, 2};
  const uint32_t right[] = {8, 0, 32, 7};
  const uint32_t merge[] = {2, 4, 32, 9};
  const uint32_t left[] = {0, 6, 32, 6};
  const uint32_t same[] = {2, 6};
  const uint32_t *patches[] = {split, right, merge, left, same};
  const unsigned sizes[] = {sizeof split, sizeof right, sizeof merge, sizeof left, sizeof same};
  const unsigned repaints[] = {0, 1, 2, 3, 3};
  const unsigned expected[][4] = {{1, 2, 3, 4}, {1, 2, 3, 7}, {1, 9, 3, 7},
                                  {6, 9, 3, 7}, {6, 9, 3, 7}};
  packet.type |= WEB_RLE_DELTA_FLAG;
  for (unsigned i = 0; i < sizeof patches / sizeof *patches; ++i) {
    packet.bytes = sizes[i];
    deliver(peer, &packet, sizeof packet);
    deliver(peer, patches[i], packet.bytes);
    ack(peer);
    assert(!wc->failed && changes == before + repaints[i]);
    assert(wc->last_run_words == (i < 2 ? 10 : 8));
    uint32_t decoded[128];
    assert(web_unpack_runs(decoded, 128, wc->last_runs, wc->last_run_words));
    assert(!memcmp(decoded, wc->front, sizeof decoded));
    for (unsigned j = 0; j < 128; ++j)
      assert(wc->front[j] == expected[i][j / 32]);
  }
  close(peer);
  webview_close();
}

static void reject_delta_without_base(bool negotiate_delta) {
  int peer = connect_peer();
  wc->allow_delta = negotiate_delta;
  const struct WebPacket packet = {WEB_FRAME | WEB_RLE_FLAG | WEB_RLE_DELTA_FLAG, 8, 4, 8};
  const uint32_t same[] = {8, 0};
  deliver(peer, &packet, sizeof packet);
  if (negotiate_delta)
    deliver(peer, same, sizeof same);
  assert(wc->failed && !wc->front);
  close(peer);
  webview_close();
}

static void check_legacy_ready(void) {
  int peer = connect_peer();
  wc->ready = wc->attached = false;
  const struct WebPacket hello = {.type = WEB_READY, .x = WEB_RLE_SUPPORT | WEB_DIRECT_LOAD};
  deliver(peer, &hello, sizeof hello);
  struct WebPacket response;
  assert(recv(peer, &response, sizeof response, MSG_DONTWAIT) == sizeof response);
  assert(response.type == WEB_FEATURES && response.x == hello.x && !wc->allow_delta);
  const struct WebPacket first = {WEB_FRAME | WEB_RLE_FLAG, 8, 4, 8};
  const uint32_t full[] = {32, 0x00123456};
  deliver(peer, &first, sizeof first);
  deliver(peer, full, sizeof full);
  ack(peer);
  assert(wc->front && wc->front[31] == full[1]);
  close(peer);
  webview_close();
}

/* 長條包含多個連續色段，寬度中途切換，不能把上一列擴大。 */
static void check_vertical_runs(void) {
  enum { W=320,H=300,N=W*H };
  uint32_t runs[H*6+2],blank[]={N,0};
  int peer=connect_peer();
  struct WebPacket p={WEB_FRAME|WEB_RLE_FLAG,W,H,sizeof blank};
  deliver(peer,&p,sizeof p);
  deliver(peer,blank,sizeof blank);
  ack(peer);
  unsigned at=0,n=0;
  for(unsigned y=0;y<H;y++) {
    unsigned left=y*W+27,w=y<150?8:12;
    runs[n++]=left-at;runs[n++]=0;
    runs[n++]=3;runs[n++]=1;
    runs[n++]=w-3;runs[n++]=2;
    at=left+w;
  }
  runs[n++]=N-at;runs[n++]=0;
  p.bytes=n*sizeof *runs;
  deliver(peer,&p,sizeof p);
  deliver(peer,runs,p.bytes);
  ack(peer);
  struct LayerPatch parts[2];
  assert(!webview_frame_patches(parts,1));
  assert(webview_frame_patches(parts,2)==2);
  for(unsigned i=0;i<2;i++) {
    assert(parts[i].first==i*150*W+27 && parts[i].rows==150);
    assert(parts[i].stride==W && parts[i].width==8+i*4);
  }
  for(unsigned i=0;i<N;i++) {
    unsigned x=i%W;
    assert(wc->front[i]==(x<27 || x>=(i/W<150?35u:39u)?0u:x<30?1u:2u));
  }
  close(peer);
  webview_close();
}

/* 完整色段、差分色段及原始像素轉色段，都要能用相同的分區重建新幀。 */
static void check_interleaved_runs(void) {
  enum { W=320,H=200,N=W*H };
  static uint32_t replay[N],expected[N];
  const uint32_t base[]={1,4,1,5,N-4,1,1,5,1,4};
  const unsigned xs[]={20,110,230};
  for (unsigned mode=0;mode<3;mode++) {
    int peer=connect_peer();
    wc->allow_delta=true;
    assert(web_unpack_runs(replay,N,base,sizeof base/sizeof *base));
    memcpy(expected,replay,sizeof replay);
    struct WebPacket p={WEB_FRAME|WEB_RLE_FLAG,W,H,sizeof base};
    if (mode==2) {
      p.type=WEB_FRAME_DMA;
      p.bytes=sizeof replay;
      deliver(peer,&p,sizeof p);
      for (unsigned i=0;i<N;i+=1000) deliver(peer,replay+i,1000*sizeof *replay);
    } else {
      deliver(peer,&p,sizeof p);
      deliver(peer,base,sizeof base);
    }
    ack(peer);
    uint32_t runs[H*18+16];
    unsigned cursor=2,n=0;
    p.type=WEB_FRAME|WEB_RLE_FLAG;
    if (mode==1) {
      p.type|=WEB_RLE_DELTA_FLAG;
      runs[n++]=4; runs[n++]=4;
    } else {
      memcpy(runs,base,4*sizeof *runs);
      n=4;
    }
    for (unsigned y=0;y<H;y++) {
      unsigned widths[]={5,y==137?0:y<100?6:8,y>=11 && y<187?4:0};
      for (unsigned j=0;j<3;j++) {
        unsigned w=widths[j],at=y*W+xs[j];
        if (!w) continue;
        runs[n++]=at-cursor; runs[n++]=1;
        runs[n++]=w-2; runs[n++]=2;
        runs[n++]=2; runs[n++]=3;
        for (unsigned x=0;x<w;x++) expected[at+x]=x<w-2?2:3;
        cursor=at+w;
      }
    }
    runs[n++]=N-2-cursor; runs[n++]=1;
    if (mode!=1) {
      memcpy(runs+n,base+6,4*sizeof *runs);
      n+=4;
    }
    p.bytes=n*sizeof *runs;
    deliver(peer,&p,sizeof p);
    deliver(peer,runs,p.bytes-1);
    assert(!memcmp(wc->front,replay,sizeof replay));
    deliver(peer,(const uint8_t *)runs+p.bytes-1,1);
    ack(peer);
    struct LayerPatch parts[5];
    assert(webview_frame_patches(parts,5)==5);
    assert(!memcmp(wc->front,expected,sizeof expected));
    unsigned covered=0;
    for (unsigned i=0;i<5;i++) {
      struct LayerPatch a=parts[i];
      assert(a.stride==W && a.rows>1);
      for (unsigned y=0;y<a.rows;y++) {
        unsigned at=a.first+y*W;
        assert(at+a.width<=N);
        memcpy(replay+at,wc->front+at,a.width*sizeof *replay);
        covered+=a.width;
      }
    }
    assert(covered==H*5+100*6+99*8+176*4);
    assert(!memcmp(replay,expected,sizeof replay));
    close(peer);
    webview_close();
  }

  /* 佇列剛好填滿後多次繞回，再多一個分區就必須保守回退。 */
  enum { STRIDE=20*(GFX_LAYER_PATCH_LIMIT+1) };
  for (unsigned extra=0;extra<=1;extra++) {
    struct RunDamage d={0};
    wc->frame_width=STRIDE;
    for (unsigned y=0;y<12;y++)
      for (unsigned j=0;j<GFX_LAYER_PATCH_LIMIT+extra;j++)
        record_run_damage(&d,y*STRIDE+j*20+5,1);
    finish_run_damage(d);
    assert(wc->frame_damage.start==5 && wc->frame_damage.count==d.last-5);
    assert(wc->damage_span_count==(extra?0:GFX_LAYER_PATCH_LIMIT));
    for (unsigned j=0;j<wc->damage_span_count;j++)
      assert(wc->damage_rows[j]==12 && wc->damage_spans[j].start==5+j*20);
    webview_close();
  }
}

static void check_mixed_updates(unsigned pieces) {
  enum { W=128,H=128,N=W*H };
  int peer=connect_peer();
  uint32_t raw[N]={0};
  for (unsigned i=0;i<pieces;++i) raw[27+i*607]=1;
  struct WebPacket p={WEB_FRAME_DMA,W,H,sizeof raw};
  deliver(peer,&p,sizeof p);
  deliver(peer,raw,sizeof raw);
  ack(peer);
  assert(!wc->last_runs);
  unsigned before=changes;
  const uint32_t blank[]={N,0};
  p.type=WEB_FRAME|WEB_RLE_FLAG;
  p.bytes=sizeof blank;
  deliver(peer,&p,sizeof p);
  deliver(peer,blank,sizeof blank-1);
  assert(changes==before && !memcmp(wc->front,raw,sizeof raw));
  deliver(peer,(const uint8_t *)blank+sizeof blank-1,1);
  ack(peer);
  assert(changes==before+(pieces!=0));
  for (unsigned i=0;i<N;++i) assert(!wc->front[i]);
  struct WebPixelSpan damage=webview_frame_damage();
  assert(damage.count==(pieces ? (pieces-1)*607+1 : 0));
  if (pieces) assert(damage.start==27);
  struct LayerPatch parts[GFX_LAYER_PATCH_LIMIT];
  unsigned count=webview_frame_patches(parts,GFX_LAYER_PATCH_LIMIT);
  if (pieces==7) {
    assert(count==pieces);
    for (unsigned i=0;i<count;++i) assert(parts[i].first==27+i*607 && parts[i].width==1);
  } else assert(!count);
  close(peer);
  webview_close();
}

/* 變更窄長欄位，中途插入不在取樣列的單一像素，核對分段後沒有漏畫。 */
static void check_vertical_pixels(bool delta,bool pane) {
  enum { W=151,H=320,N=W*H,Y=9,ROWS=150 };
  const unsigned COLS=pane?96:7,START=Y*W+(pane?27:137),LENGTH=(ROWS-1)*W+COLS;
  static uint32_t raw[N],copy[N],payload[ROWS*W+1];
  struct LayerPatch parts[GFX_LAYER_PATCH_LIMIT];
  int peer=connect_peer();
  wc->allow_raw_delta=delta;
  for(unsigned i=0;i<N;++i) raw[i]=copy[i]=i;
  for(unsigned step=0;step<5;++step) {
    if (step) {
      for(unsigned y=0;y<ROWS;++y) for(unsigned x=0;x<COLS;++x)
        raw[START+y*W+x]^=0xabcd;
      if (step==2) raw[START+131*W-1]^=1;
      /* 相鄰列寬度交替，超過 128 個分區時須捨棄暫存結果並完整同步。 */
      if (step==4)
        for (unsigned y=1;y<ROWS;y+=2) raw[START+y*W-1]^=1;
    }
    struct WebPacket p={WEB_FRAME_DMA,W,H,sizeof raw};
    const uint32_t *data=raw;
    if (step && delta) {
      p.type|=WEB_RAW_DELTA_FLAG;
      p.bytes=(LENGTH+1)*sizeof *payload;
      payload[0]=START;
      memcpy(payload+1,raw+START,LENGTH*sizeof *raw);
      data=payload;
    }
    deliver(peer,&p,sizeof p);
    for (unsigned pos=0;pos<p.bytes;) {
      unsigned bytes=p.bytes-pos>4093?4093:p.bytes-pos;
      deliver(peer,(const uint8_t *)data+pos,bytes);
      pos+=bytes;
    }
    ack(peer);
    assert(!wc->failed && !memcmp(wc->front,raw,sizeof raw));
    if (!step) continue;
    unsigned n=webview_frame_patches(parts,GFX_LAYER_PATCH_LIMIT);
    assert(wc->frame_damage.start==START && wc->frame_damage.count==LENGTH);
    if (step==4 || (step==2 && pane)) {
      assert(!n);
      memcpy(copy+START,wc->front+START,LENGTH*sizeof *copy);
    } else if (step==2) {
      assert(n==3 && parts[0].rows==131 && parts[1].width==COLS+1 && parts[2].rows==18);
      for (unsigned i=0;i<n;i++) {
        for (unsigned y=0,at=parts[i].first;y<parts[i].rows;y++,at+=parts[i].stride)
          memcpy(copy+at,wc->front+at,parts[i].width*sizeof *copy);
      }
    } else {
      assert(n==1 && parts[0].first==START && parts[0].width==COLS);
      assert(parts[0].rows==ROWS && parts[0].stride==W);
      for(unsigned y=0,at=START;y<ROWS;++y,at+=W)
        memcpy(copy+at,wc->front+at,COLS*sizeof *copy);
    }
    assert(!memcmp(copy,raw,sizeof copy));
  }
  close(peer);
  webview_close();
}

/* 完整畫格的並排欄與單段差分的分散變更都必須能由桌面分區重建。
 * 差分首尾保留未變像素，並以非整數個像素的片段送出。 */
static void check_raw_patches(bool delta) {
  enum { W=257,H=272,N=W*H,OFFSET=359,WORDS=30001 };
  static uint32_t raw[N],history[N],payload[WORDS+1];
  struct LayerPatch parts[GFX_LAYER_PATCH_LIMIT];
  int peer=connect_peer();
  wc->allow_raw_delta=delta;
  for (unsigned i=0;i<N;i++) raw[i]=history[i]=i;
  for (unsigned step=0;step<5;step++) {
    struct WebPacket p={WEB_FRAME,W,H,sizeof raw};
    const uint32_t *pixels=raw;
    if (step && delta) {
      payload[0]=OFFSET;
      if (step<=2) {
        raw[OFFSET+9]^=7;
        raw[OFFSET+WORDS-16]^=7;
        if (step==2) raw[OFFSET+10103]^=7;
      } else if (step==3) {
        for (unsigned i=0;i<WORDS;i++) raw[OFFSET+i]^=9;
      }
      memcpy(payload+1,raw+OFFSET,WORDS*sizeof *raw);
      p.type|=WEB_RAW_DELTA_FLAG;
      p.bytes=sizeof payload;
      pixels=payload;
    } else if (step && step<4) {
      for (unsigned y=7;y<H-11;y++) {
        for (unsigned x=0;x<4;x++) {
          raw[y*W+8+x]^=3;
          raw[y*W+W-10+x]^=5;
        }
      }
      if (step==2) raw[76*W+129]^=2;
      if (step==3) raw[8*W+1]^=4;
    }
    unsigned before=changes;
    deliver(peer,&p,sizeof p);
    const uint8_t *wire=(const uint8_t *)pixels;
    for (unsigned pos=0;pos<p.bytes-1;) {
      unsigned n=p.bytes-1-pos;
      if (n>4087) n=4087;
      deliver(peer,wire+pos,n);
      pos+=n;
    }
    assert(before==changes && !webview_frame_patches(parts,GFX_LAYER_PATCH_LIMIT));
    if (step) assert(!memcmp(wc->front,history,sizeof history));
    deliver(peer,wire+p.bytes-1,1);
    ack(peer);
    assert(!wc->failed && !memcmp(raw,wc->front,sizeof raw));
    unsigned n=webview_frame_patches(parts,GFX_LAYER_PATCH_LIMIT);
    if (step==1 || step==2) {
      assert(n>=2 && !webview_frame_patches(parts,n-1));
      if (delta) {
        assert(n==step+1 && wc->frame_damage.start==OFFSET+9);
        assert(wc->frame_damage.count==WORDS-24);
      }
      unsigned copied=0;
      for (unsigned i=0;i<n;i++) {
        struct LayerPatch a=parts[i];
        for (unsigned y=0,at=a.first;y<a.rows;y++,at+=a.stride) {
          assert(at<N && a.width<=N-at);
          memcpy(history+at,wc->front+at,a.width*sizeof *history);
          copied+=a.width;
        }
      }
      assert(copied==(delta?step+1:(H-18)*8+(step==2?16:0)));
    } else {
      assert(!n);
      if (step==4) assert(before==changes && !wc->frame_damage.count);
      memcpy(history,raw,sizeof history);
    }
    assert(!memcmp(history,raw,sizeof history));
  }
  close(peer);
  webview_close();
}

static void check_raw_updates(void) {
  struct WebviewStats begin=webview_stats();
  int peer = connect_peer();
  wc->ready = wc->attached = false;
  const struct WebPacket hello = {.type = WEB_READY, .x = WEB_RAW_DELTA_SUPPORT};
  deliver(peer, &hello, sizeof hello);
  struct WebPacket response;
  assert(recv(peer, &response, sizeof response, MSG_DONTWAIT) == sizeof response);
  assert(response.type == WEB_FEATURES && response.x == hello.x);
  wc->attached = true;
  uint32_t raw[8 * 4];
  for (unsigned i = 0; i < sizeof raw / sizeof *raw; i++) raw[i] = i * 991u;
  struct WebPacket first = {WEB_FRAME_DMA, 8, 4, sizeof raw};
  deliver(peer, &first, sizeof first);
  deliver(peer, raw, sizeof raw);
  ack(peer);
  assert(webview_stats().raw==begin.raw+1 && webview_stats().buffers==sizeof raw);
  unsigned before = changes;
  const uint32_t *visible = wc->front;
  const uint32_t patch[] = {10, 0xffabbccdu, 0x00000001u, 0x33333333u};
  struct WebPacket packet = {WEB_FRAME_DMA | WEB_RAW_DELTA_FLAG, 8, 4, sizeof patch};
  deliver(peer, &packet, sizeof packet);
  for (unsigned i = 0; i < sizeof patch; ++i) {
    deliver(peer, (const uint8_t *)patch + i, 1);
    if (i + 1 < sizeof patch) {
      assert(webview_stats().delta==begin.delta);
      assert(changes == before && !memcmp(raw, wc->front, sizeof raw));
      assert(recv(peer, &response, sizeof response, MSG_DONTWAIT) == -1 && errno == EAGAIN);
    }
  }
  ack(peer);
  memcpy(raw + patch[0], patch + 1, sizeof patch - sizeof *patch);
  assert(changes == before + 1 && visible == wc->front && !memcmp(raw, wc->front, sizeof raw));
  struct WebPixelSpan damage = webview_frame_damage();
  assert(damage.start == patch[0] && damage.count == 3);

  /* 重複更新或沒有變更的畫格仍需回覆 ACK。 */
  deliver(peer, &packet, sizeof packet);
  deliver(peer, patch, sizeof patch);
  ack(peer);
  uint32_t unchanged = sizeof raw / sizeof *raw;
  packet.bytes = sizeof unchanged;
  deliver(peer, &packet, sizeof packet);
  deliver(peer, &unchanged, sizeof unchanged);
  ack(peer);
  assert(changes == before + 1 && visible == wc->front && !memcmp(raw, wc->front, sizeof raw));
  assert(!webview_frame_damage().count);
  struct WebviewStats end=webview_stats();
  assert(end.delta==begin.delta+3 && end.unchanged==begin.unchanged+2);
  assert(end.bytes-begin.bytes==sizeof raw+2*sizeof patch+sizeof unchanged);
  assert(end.attached==1 && end.buffers==sizeof raw+sizeof patch);
  webview_set_visible(false);
  assert(!webview_stats().visible);
  webview_set_visible(true);
  close(peer);
  webview_close();
}

static void reject_raw_update(bool negotiated, bool has_raw, unsigned width, unsigned start) {
  int peer = connect_peer();
  wc->allow_raw_delta = negotiated;
  uint32_t raw[32] = {0};
  const uint32_t runs[] = {32, 0};
  const struct WebPacket base = {has_raw ? WEB_FRAME : WEB_FRAME | WEB_RLE_FLAG,
                                 8, 4, has_raw ? sizeof raw : sizeof runs};
  deliver(peer, &base, sizeof base);
  deliver(peer, has_raw ? raw : runs, base.bytes);
  ack(peer);
  unsigned before = changes;
  const uint32_t patch[] = {start, 0xabcdef};
  const struct WebPacket packet = {WEB_FRAME | WEB_RAW_DELTA_FLAG, width, 4, sizeof patch};
  deliver(peer, &packet, sizeof packet);
  if (!wc->failed)
    deliver(peer, patch, sizeof patch);
  assert(wc->failed && changes == before + 1 && !memcmp(raw, wc->front, sizeof raw));
  close(peer);
  webview_close();
}

static void check_raw_spans(uint32_t features, bool base_raw, unsigned width,
                            const uint32_t patch[6], bool valid) {
  int peer = connect_peer();
  wc->ready = wc->attached = false;
  const struct WebPacket hello = {.type=WEB_READY,.x=features};
  deliver(peer,&hello,sizeof hello);
  struct WebPacket response;
  uint32_t accepted = features & WEB_RAW_DELTA_SUPPORT ? features : 0;
  if (accepted) {
    assert(recv(peer,&response,sizeof response,MSG_DONTWAIT) == sizeof response);
    assert(response.type == WEB_FEATURES && response.x == accepted);
  }
  assert(wc->allow_raw_spans == (accepted && (features & WEB_RAW_SPANS_SUPPORT)));
  uint32_t raw[128] = {0};
  const uint32_t solid[] = {128,0};
  const struct WebPacket base = {base_raw ? WEB_FRAME_DMA : WEB_FRAME | WEB_RLE_FLAG,
                                 16,8,base_raw ? sizeof raw : sizeof solid};
  deliver(peer,&base,sizeof base);
  deliver(peer,base_raw ? raw : solid,base.bytes);
  ack(peer);
  unsigned before = changes;
  const uint32_t *old = wc->front;
  const struct WebPacket packet = {WEB_FRAME_DMA | WEB_RAW_SPANS_FLAG,width,8,6*sizeof *patch};
  deliver(peer,&packet,sizeof packet);
  for (unsigned i = 0; !wc->failed && i < packet.bytes; i++) {
    deliver(peer,(const uint8_t *)patch+i,1);
    if (i + 1 < packet.bytes) {
      assert(changes == before && wc->front == old && !memcmp(raw,wc->front,sizeof raw));
      assert(recv(peer,&response,sizeof response,MSG_DONTWAIT) == -1 && errno == EAGAIN);
    }
  }
  assert(wc->failed != valid);
  if (valid) {
    ack(peer);
    assert(changes == before+1 && wc->front == old && wc->back_bytes == packet.bytes);
    struct WebPixelSpan damage = webview_frame_damage();
    assert(damage.start == patch[0] && damage.count == patch[3]+patch[4]-patch[0]);
    struct LayerPatch pieces[2];
    assert(!webview_frame_patches(pieces,1));
    assert(chat_web_driver.patches(pieces,2)==2);
    assert(pieces[0].first==patch[0] && pieces[1].first==patch[3] && pieces[1].width==1);
    raw[patch[0]] = patch[2];
    raw[patch[3]] = patch[5];
    assert(!memcmp(raw,wc->front,sizeof raw));
    deliver(peer,&packet,sizeof packet);
    deliver(peer,patch,packet.bytes);
    ack(peer);
    assert(changes == before+1 && !webview_frame_damage().count);
  } else assert(changes == before+1 && !memcmp(raw,wc->front,sizeof raw) && !webview_frame_damage().count);
  close(peer);
  webview_close();
}

/* 協商、逐位元組接收和多矩形重送。損壞的第二段不可污染第一段。 */
static void check_raw_rows(bool negotiated, bool corrupt, bool grouped) {
  int peer=connect_peer();
  wc->ready=wc->attached=false;
  uint32_t flags=WEB_RAW_DELTA_SUPPORT | (negotiated ? WEB_RAW_ROWS_SUPPORT : 0) |
                 (grouped ? WEB_ROW_GROUPS_SUPPORT : 0);
  struct WebPacket hello={WEB_READY, flags, 0, 0}, response;
  deliver(peer,&hello,sizeof hello);
  assert(recv(peer,&response,sizeof response,MSG_DONTWAIT)==sizeof response);
  if (!negotiated) flags&=~WEB_ROW_GROUPS_SUPPORT;
  assert(response.type==WEB_FEATURES && response.x==flags && wc->allow_raw_rows==negotiated);
  assert(wc->allow_row_groups==(negotiated && grouped));
  uint32_t base[128]={0}, data[]={1,2,2, 11,12,21,22, 71,1,3, 31,32,33};
  if (grouped) {
    data[7]=corrupt ? 2 : 7;
    data[9]=2;
  } else if (corrupt) data[9]=4;
  struct WebPacket frame={WEB_FRAME,16,8,sizeof base};
  deliver(peer,&frame,sizeof frame);
  deliver(peer,base,sizeof base);
  ack(peer);
  struct WebviewStats initial=webview_stats();
  const uint32_t *front=wc->front;
  unsigned before=changes;
  frame.type|=WEB_RAW_ROWS_FLAG;
  frame.bytes=sizeof data-(grouped ? sizeof *data : 0);
  deliver(peer,&frame,sizeof frame);
  for (unsigned i=0;!wc->failed && i<frame.bytes;++i) {
    assert(changes==before && front==wc->front && !memcmp(front,base,sizeof base));
    deliver(peer,(const uint8_t *)data+i,1);
  }
  assert(wc->failed==(!negotiated || corrupt));
  if (wc->failed) {
    assert(!memcmp(base,wc->front,sizeof base));
  } else {
    ack(peer);
    assert(front==wc->front && changes==before+1);
    struct LayerPatch patches[2];
    assert(webview_frame_patches(patches,2)==2);
    assert(patches[0].first==1 && patches[0].width==2 && patches[0].stride==16 && patches[0].rows==2);
    unsigned second=grouped ? 7 : 71;
    assert(patches[1].first==second && patches[1].width==1 && patches[1].stride==16 && patches[1].rows==(grouped?2:3));
    assert(wc->frame_damage.start==1 && wc->frame_damage.count==(grouped?23:103));
    base[1]=11; base[2]=12; base[17]=21; base[18]=22;
    base[second]=31; base[second+16]=32;
    if (!grouped) base[second+32]=33;
    assert(!memcmp(base,wc->front,sizeof base));
    deliver(peer,&frame,sizeof frame);
    deliver(peer,data,frame.bytes);
    ack(peer);
    assert(!wc->frame_damage.count && changes==before+1);
  }
  struct WebviewStats end=webview_stats();
  size_t accepted=wc->failed ? 0 : 2;
  assert(end.row_frames==initial.row_frames+accepted);
  assert(end.row_bytes==initial.row_bytes+accepted*frame.bytes);
  assert(end.canvas_bytes==initial.canvas_bytes+accepted*sizeof base);
  close(peer);
  webview_close();
}

/* 區段含未變的首尾及整段重送時，只需回報實際變動。 */
static void check_trimmed_spans(void) {
  enum { W=128,H=32,N=W*H };
  uint32_t raw[N]={0}, patch[4*66]={0};
  struct LayerPatch parts[4];
  int peer=connect_peer();
  wc->allow_raw_delta=wc->allow_raw_spans=true;
  struct WebPacket packet={WEB_FRAME,W,H,sizeof raw};
  deliver(peer,&packet,sizeof packet);
  deliver(peer,raw,sizeof raw);
  ack(peer);
  for (unsigned i=0;i<4;i++) {
    patch[66*i]=W*i;
    patch[66*i+1]=64;
  }
  patch[66+2+61]=raw[W+61]=1;
  patch[66+2+63]=raw[W+63]=2;
  patch[132+2+9]=raw[2*W+9]=3;
  packet.type|=WEB_RAW_SPANS_FLAG;
  packet.bytes=sizeof patch;
  for (unsigned i=0;i<3;i++) {
    if (i==1) patch[66+2+63]=raw[W+63]=4;
    deliver(peer,&packet,sizeof packet);
    deliver(peer,patch,sizeof patch-1);
    assert(!webview_frame_patches(parts,4));
    deliver(peer,(uint8_t *)patch+sizeof patch-1,1);
    ack(peer);
    assert(!memcmp(raw,wc->front,sizeof raw));
    unsigned count=webview_frame_patches(parts,4);
    struct WebPixelSpan extent=webview_frame_damage();
    if (!i) {
      assert(count==2 && parts[0].first==W+61 && parts[0].width==3);
      assert(parts[1].first==2*W+9 && parts[1].width==1);
      assert(extent.start==W+61 && extent.count==W+10-61);
    } else if (i==1) {
      assert(count==1 && parts[0].first==W+63 && parts[0].width==1);
      assert(extent.start==W+63 && extent.count==1);
    } else assert(!count && !extent.count);
  }
  close(peer);
  webview_close();
}

/* 小範圍連續變動時只配置一次，尾端舊資料不能被當成本次差分。 */
static void check_delta_scratch(void) {
  int peer = connect_peer();
  wc->allow_raw_delta = wc->allow_raw_spans = true;
  uint32_t raw[64*32] = {0}, patch[257] = {0};
  struct WebPacket packet = {WEB_FRAME,64,32,sizeof raw};
  deliver(peer,&packet,sizeof packet);
  deliver(peer,raw,sizeof raw);
  ack(peer);
  unsigned before = resize_calls;
  for (unsigned i=0; i<512; ++i) {
    unsigned length = 256 - i%256;
    packet.type = WEB_FRAME | WEB_RAW_DELTA_FLAG;
    packet.bytes = (1+length)*sizeof *patch;
    patch[0] = i;
    for (unsigned j=0; j<length; ++j) raw[i+j] = patch[1+j] = i+j+1;
    deliver(peer,&packet,sizeof packet);
    deliver(peer,patch,packet.bytes);
    ack(peer);
    assert(!memcmp(wc->front,raw,sizeof raw));
  }
  const uint32_t spans[] = {0,1,999,1000,1,77};
  packet.type = WEB_FRAME | WEB_RAW_SPANS_FLAG;
  packet.bytes = sizeof spans;
  deliver(peer,&packet,sizeof packet);
  deliver(peer,spans,sizeof spans);
  ack(peer);
  raw[0]=999; raw[1000]=77;
  struct LayerPatch parts[3];
  assert(webview_frame_patches(parts,3)==2);
  assert(!memcmp(wc->front,raw,sizeof raw));
  printf("513 張變長差分畫格，重新配置 %u 次\n",resize_calls-before);
  assert(resize_calls==before+1 && wc->back_bytes==sizeof patch);
  close(peer);
  webview_close();
}

/* 模擬文字逐字出現，再收合為短摘要。每個差分都經過通訊端和 ACK。 */
static void check_run_capacity(bool hide) {
  enum { W = 512, H = 384, STEPS = 1024 };
  int peer = connect_peer();
  wc->allow_delta = true;
  const uint32_t base[] = {1,1,1,2,W*H-2,3};
  struct WebPacket p = {WEB_FRAME | WEB_RLE_FLAG,W,H,sizeof base};
  deliver(peer,&p,sizeof p);
  deliver(peer,base,sizeof base);
  ack(peer);
  unsigned before = resize_calls;
  p.type |= WEB_RLE_DELTA_FLAG;
  for (unsigned i=0; i<STEPS; ++i) {
    const uint32_t patch[] = {4+2*i,0,1,4+i,W*H-3-i,3};
    p.bytes = sizeof patch;
    deliver(peer,&p,sizeof p);
    deliver(peer,patch,sizeof patch);
    ack(peer);
    assert(wc->front[2+i]==4+i && wc->front[3+i]==3);
  }
  unsigned allocations = resize_calls-before;
  uint64_t peak = webview_stats().buffers;
  const uint32_t collapse[] = {4,0,W*H-2,5};
  p.bytes = sizeof collapse;
  deliver(peer,&p,sizeof p);
  deliver(peer,collapse,sizeof collapse);
  ack(peer);
  unsigned delay = webview_idle_wait(test_now,30000);
  if (hide) webview_set_visible(false);
  else test_now += WEB_SCRATCH_IDLE_MS;
  unsigned after = webview_idle_wait(test_now,30000);
  uint64_t retained = webview_stats().buffers;
  printf("色段逐步增加 %u 次，重新配置 %u 次，收合前後容量 %llu / %llu B，隱藏 %d\n",
         STEPS,allocations,(unsigned long long)peak,(unsigned long long)retained,hide);
  assert(allocations < 32 && delay==WEB_SCRATCH_IDLE_MS);
  assert(after==(hide ? WEB_SCRATCH_IDLE_MS : 30000));
  assert(wc->last_run_capacity==6 && (!hide || !wc->back));
  assert(retained==W*H*4+sizeof base+(hide ? 0 : 24));
  if (hide) {
    unsigned count=detached,w,h;
    assert(webview_idle_wait(test_now+WEB_SCRATCH_IDLE_MS-1,30000)==1 && wc->front);
    test_now+=WEB_SCRATCH_IDLE_MS;
    assert(webview_idle_wait(test_now,30000)==30000 && detached==count+1);
    assert(!webview_peek_pixels(&w,&h) && w==W && h==H);
    assert(webview_stats().buffers==sizeof base);
    assert(!webview_poll_frame() && !webview_failed() && !wc->front);
    printf("背景解碼容量 %llu → %zu B\n",(unsigned long long)retained,sizeof base);
  }
  webview_set_visible(true);
  assert(wc->front[0]==1 && wc->front[1]==2 && wc->front[W*H-1]==5);
  const uint32_t resume[] = {4,0,W*H-2,6};
  deliver(peer,&p,sizeof p);
  deliver(peer,resume,sizeof resume);
  ack(peer);
  assert(wc->front[0]==1 && wc->front[1]==2);
  for (unsigned i=2; i<W*H; ++i) assert(wc->front[i]==6);
  close(peer);
  webview_close();
}

/* 使用模擬時鐘推進閒置期限，不讓測試本身阻塞桌面。 */
static void reclaim_hidden_frame(void) {
  webview_set_visible(false);
  for (unsigned i=0;i<IDLE_SLICE_COUNT+3;++i) {
    unsigned delay=webview_idle_wait(test_now,30000);
    if (delay==30000) break;
    test_now+=delay;
  }
  assert(wc->idle.released && wc->idle.next==wc->idle.count);
}

static void check_idle_raw_canvas(bool gradient) {
  enum { W=513, H=256, N=W*H };
  static uint32_t raw[N];
  for (unsigned i=0;i<N;++i) raw[i]=(i%W)*113+(gradient ? (i/W)*0x01010101u : 0);
  uint64_t start=test_now;
  int peer=connect_peer();
  wc->allow_raw_delta=true;
  struct WebPacket p={WEB_FRAME,W,H,sizeof raw};
  deliver(peer,&p,sizeof p);
  for (unsigned i=0;i<N;i+=1024)
    deliver(peer,raw+i,(N-i<1024?N-i:1024)*sizeof *raw);
  ack(peer);
  assert(wc->raw_base && !wc->last_runs && !wc->back);
  webview_set_visible(false);
  assert(webview_idle_wait(test_now,30000)==IDLE_CANVAS_DELAY_MS);
  test_now+=IDLE_CANVAS_DELAY_MS;
  assert(webview_idle_wait(test_now,1)==1 && !wc->idle.base);
  assert(webview_idle_wait(test_now,30000)==IDLE_SLICE_DELAY_MS);
  unsigned w,h;
  assert(wc->idle.released && !webview_peek_pixels(&w,&h) && w==W && h==H);
  assert(webview_stats().buffers==sizeof raw-wc->idle.released);
  assert(webview_stats().hidden_canvas==sizeof raw && webview_stats().reclaimed==wc->idle.released);
  assert(!memcmp(webview_pixels(&w,&h),raw,sizeof raw));
  assert(!wc->idle.base && webview_stats().buffers==sizeof raw);
  assert(!webview_stats().reclaimed);
  reclaim_hidden_frame();
  assert(!webview_poll_frame() && !webview_failed());
  const uint32_t patch[]={N/2,0xffdd00};
  p.type|=WEB_RAW_DELTA_FLAG;
  p.bytes=sizeof patch;
  deliver(peer,&p,sizeof p);
  assert(!wc->idle.base && !memcmp(wc->front,raw,sizeof raw));
  deliver(peer,patch,sizeof patch-1);
  test_now+=5000;
  assert(webview_idle_wait(test_now,30000)==30000 && !wc->idle.deadline);
  deliver(peer,(const uint8_t *)patch+sizeof patch-1,1);
  raw[N/2]=patch[1];
  assert(wc->frame_ack_pending && !memcmp(wc->front,raw,sizeof raw));
  reclaim_hidden_frame();
  webview_set_visible(true);
  assert(!memcmp(webview_peek_pixels(&w,&h),raw,sizeof raw));
  assert(!webview_stats().hidden_canvas && !webview_stats().reclaimed);
  webview_poll();
  ack(peer);
  reclaim_hidden_frame();
  close(peer);
  webview_close();
  assert(!wc->idle.base && !webview_stats().buffers);
  webview_set_visible(true);
  test_now=start;
}

static void check_hidden_delta(void) {
  uint64_t start=test_now;
  int peer=connect_peer();
  wc->allow_delta=true;
  enum { W=1024,H=768,N=W*H };
  const uint32_t base[]={1,4,N/2-1,1,N/2,2},patch[]={4,0,N/2,3};
  struct WebPacket p={WEB_FRAME|WEB_RLE_FLAG,W,H,sizeof base};
  deliver(peer,&p,sizeof p);
  deliver(peer,base,sizeof base);
  ack(peer);
  webview_set_visible(false);
  webview_idle_wait(test_now,30000);
  test_now+=WEB_SCRATCH_IDLE_MS;
  webview_idle_wait(test_now,30000);
  assert(!wc->front);
  unsigned w,h;
  assert(webview_pixels(&w,&h) && w==W && h==H && wc->front[N-1]==2);
  webview_idle_wait(test_now,30000);
  test_now+=WEB_SCRATCH_IDLE_MS;
  webview_idle_wait(test_now,30000);
  assert(!wc->front);
  p.type|=WEB_RLE_DELTA_FLAG; p.bytes=sizeof patch;
  deliver(peer,&p,sizeof p);
  deliver(peer,patch,sizeof patch);
  assert(wc->frame_ack_pending && !(webview_events()&POLLOUT));
  webview_idle_wait(test_now,30000);
  test_now+=610000;
  webview_idle_wait(test_now,30000);
  assert(!wc->front && !webview_poll_frame() && !webview_failed());
  webview_set_visible(true);
  for (unsigned i=0;i<N;++i) assert(wc->front[i]==(i==0 ? 4u : i<N/2 ? 1u : 3u));
  webview_poll();
  ack(peer);
  assert(!wc->frame_ack_pending);
  test_now=start;
  close(peer);
  webview_close();
  assert(!webview_stats().buffers);
}

/* 完整色段畫格的長度隨文字和捲動改變。重用兩側容量時不能讀到上次封包的尾端。 */
static void check_full_run_capacity(void) {
  enum { W=192, H=128, N=W*H, STEPS=1024 };
  uint32_t runs[2*1536], expected[N];
  int peer=connect_peer();
  wc->allow_delta=true;
  struct WebPacket p={WEB_FRAME|WEB_RLE_FLAG,W,H,0};
  unsigned before=resize_calls;
  uint64_t high=0;
  for (unsigned i=0;i<2*STEPS;++i) {
    unsigned n=i<STEPS ? 512+i : 1320+(i*37)%128;
    for (unsigned j=0;j<n;++j) {
      runs[2*j]=j+1==n?N-j:1;
      runs[2*j+1]=(i<<12)|j;
    }
    p.bytes=n*8;
    deliver(peer,&p,sizeof p);
    deliver(peer,runs,3);
    if (i) assert(wc->front[0]==(i-1)<<12);
    deliver(peer,(uint8_t *)runs+3,p.bytes-3);
    ack(peer);
    assert(web_unpack_runs(expected,N,runs,2*n));
    assert(!memcmp(expected,wc->front,sizeof expected));
    assert(wc->last_run_words==2*n && !memcmp(wc->last_runs,runs,p.bytes));
    assert(wc->last_run_capacity>=2*n && wc->last_run_capacity*4<=N && wc->back_bytes<=N);
    uint64_t bytes=webview_stats().buffers;
    assert(bytes==sizeof expected+wc->last_run_capacity*4+wc->back_bytes);
    if (bytes>high) high=bytes;
    if (i+1==STEPS) {
      assert(resize_calls-before<32);
      printf("完整色段逐步增加 %u 幀，配置 %u 次，最高 %llu B\n",STEPS,resize_calls-before,(unsigned long long)high);
      before=resize_calls;
    }
  }
  assert(resize_calls==before);
  printf("完整色段變長縮短 %u 幀，配置 %u 次\n",STEPS,resize_calls-before);
  webview_set_visible(false);
  webview_idle_wait(test_now,30000);
  assert(!wc->back && wc->last_run_words==wc->last_run_capacity);
  webview_idle_wait(test_now+WEB_SCRATCH_IDLE_MS,30000);
  assert(!wc->front && webview_stats().buffers==p.bytes);
  webview_set_visible(true);
  assert(!memcmp(expected,wc->front,sizeof expected));
  const uint32_t patch[]={0,wc->last_run_words-2,1,0x12345678};
  p.type|=WEB_RLE_DELTA_FLAG;
  p.bytes=sizeof patch;
  deliver(peer,&p,sizeof p);
  deliver(peer,patch,sizeof patch);
  ack(peer);
  expected[0]=patch[3];
  assert(!memcmp(expected,wc->front,sizeof expected));
  close(peer);
  webview_close();
  assert(!webview_stats().buffers);
}

/* 奇數像素畫布、預留容量配置失敗、重複畫格及切換回完整原始畫格。 */
static void check_full_run_limit(void) {
  enum { W=65, H=65, N=W*H, LIMIT=N/8*8 };
  int peer=connect_peer();
  uint32_t runs[LIMIT/4], raw[N];
  struct WebPacket p={WEB_FRAME_DMA|WEB_RLE_FLAG,W,H,0};
  for (unsigned i=0;i<8;++i) {
    unsigned n=512+(i?i-1:0);
    for (unsigned j=0;j<n;++j) {
      runs[2*j]=j+1==n ? N-j : 1;
      runs[2*j+1]=i*N+j;
    }
    p.bytes=n*8;
    unsigned before=resize_calls;
    if (i==2) fail_resize=LIMIT;
    deliver(peer,&p,sizeof p);
    deliver(peer,runs,p.bytes);
    ack(peer);
    assert(!fail_resize && !webview_failed());
    assert(web_unpack_runs(raw,N,runs,n*2) && !memcmp(raw,wc->front,sizeof raw));
    if (i==2) assert(resize_calls==before+2 && wc->last_run_capacity*4==p.bytes);
    if (i>=3) assert(wc->last_run_capacity*4==LIMIT);
    if (i>=5) assert(resize_calls==before);
  }
  unsigned before=resize_calls, invalidations=changes;
  deliver(peer,&p,sizeof p);
  deliver(peer,runs,p.bytes);
  ack(peer);
  assert(resize_calls==before && changes==invalidations);
  raw[N-1]^=1;
  p.type=WEB_FRAME;
  p.bytes=sizeof raw;
  deliver(peer,&p,sizeof p);
  deliver(peer,raw,sizeof raw);
  ack(peer);
  assert(!wc->last_runs && wc->back_bytes==sizeof raw && webview_stats().buffers==2*sizeof raw);
  assert(!memcmp(raw,wc->front,sizeof raw));
  close(peer);
  webview_close();
}

static void check_idle_scratch(void) {
  int peer = connect_peer();
  wc->allow_delta = true;
  enum { W = 512, H = 384, RUNS = 10000 };
  static uint32_t runs[RUNS * 2];
  for (unsigned i = 0; i < RUNS; i++) {
    runs[2 * i] = 1;
    runs[2 * i + 1] = i;
  }
  runs[RUNS * 2 - 2] = W * H - RUNS + 1;
  struct WebPacket packet = {WEB_FRAME | WEB_RLE_FLAG, W, H, sizeof runs};
  for (unsigned i = 0; i < 2; i++) {
    runs[RUNS * 2 - 1] = 500 + i;
    deliver(peer, &packet, sizeof packet);
    for (size_t j = 0; j < sizeof runs; j += 16000)
      deliver(peer, (const uint8_t *)runs + j, 16000);
    ack(peer);
  }
  assert(wc->back_bytes == sizeof runs && wc->back);
  const uint32_t *visible = wc->front;
  const uint32_t *baseline = wc->last_runs;
  test_now += WEB_SCRATCH_IDLE_MS - 1;
  assert(webview_idle_wait(test_now, 30000) == 1 && wc->back);
  assert(webview_idle_wait(++test_now, 30000) == 30000 && !wc->back && !wc->back_bytes);
  assert(visible == wc->front && baseline == wc->last_runs && wc->front[W * H - 1] == 501);

  const uint32_t delta[] = {RUNS * 2 - 2, 0, W * H - RUNS + 1, 0xabc123};
  packet.type |= WEB_RLE_DELTA_FLAG;
  packet.bytes = sizeof delta;
  deliver(peer, &packet, sizeof packet);
  deliver(peer, delta, sizeof delta);
  ack(peer);
  assert(wc->front == visible && wc->front[RUNS - 2] == RUNS - 2 && wc->front[W * H - 1] == 0xabc123);

  /* 收到一半的縮放畫格經過閒置期限，仍須保留解碼進度。 */
  enum { NEW_W = 256, NEW_H = 128 };
  static uint32_t raw[NEW_W * NEW_H];
  for (unsigned i = 0; i < NEW_W * NEW_H; i++)
    raw[i] = 0x320000 + i;
  packet = (struct WebPacket){WEB_FRAME_DMA, NEW_W, NEW_H, sizeof raw};
  deliver(peer, &packet, sizeof packet);
  for (size_t j = 0; j < sizeof raw; j += 16384) {
    deliver(peer, (const uint8_t *)raw + j, 16384);
    if (j == 16384) {
      webview_set_visible(false);
      test_now += WEB_SCRATCH_IDLE_MS;
      assert(webview_idle_wait(test_now, 80) == 80 && wc->back_bytes == sizeof raw);
      assert(wc->front == visible && wc->frame_width == W && wc->frame_height == H);
    }
  }
  assert(wc->frame_ack_pending && wc->back_bytes>WEB_RETAIN_BYTES);
  assert(!(webview_events() & POLLOUT));
  assert(webview_idle_wait(test_now,80)==80 && !wc->back && !wc->back_bytes);
  webview_set_visible(true);
  assert(webview_events() & POLLOUT);
  webview_poll();
  ack(peer);
  assert(!wc->frame_ack_pending && !(webview_events() & POLLOUT));
  assert(wc->frame_width == NEW_W && wc->frame_height == NEW_H && !memcmp(raw, wc->front, sizeof raw));
  test_now += WEB_SCRATCH_IDLE_MS;
  webview_idle_wait(test_now, 80);
  assert(!wc->back && !wc->back_bytes && !memcmp(raw, wc->front, sizeof raw));
  close(peer);
  webview_close();
  assert(!wc->front && !wc->back && !wc->last_runs);
}

// 客體暫停讀取時，只合併尚未送出且連續的滑鼠位置。
static void check_hover_queue(void) {
  int peer=connect_peer();
  wc->allow_hover=wc->dma_active=true;
  wc->frame_width=wc->frame_height=512;
  int small=4096;
  assert(!setsockopt(wc->channel,SOL_SOCKET,SO_SNDBUF,&small,sizeof small));
  unsigned count=0;
  while (!wc->output_end && count<10000) {
    webview_tap(10,20);
    ++count;
  }
  assert(wc->output_end && !wc->failed);
  size_t before=wc->output_end;
  for (unsigned i=0;i<20000;i++) webview_hover(i%512,20);
  assert(!wc->failed && wc->output_end==before+sizeof(struct WebPacket));
  webview_tap(5,6);
  webview_hover(50,10);
  webview_hover(-1,-1);
  webview_hover(20,22);
  webview_hover(30,33);
  struct WebPacket packet;
  for (unsigned i=0;i<count;i++) {
    assert(flush_output());
    assert(recv(peer,&packet,sizeof packet,MSG_WAITALL)==sizeof packet && packet.type==WEB_TAP);
  }
  const unsigned expected[][3]={{WEB_POINTER_HOVER,19999%512,20},{WEB_TAP,5,6},
    {WEB_POINTER_HOVER,50,10},{WEB_POINTER_HOVER,UINT32_MAX,UINT32_MAX},{WEB_POINTER_HOVER,30,33}};
  for (unsigned i=0;i<5;i++) {
    assert(recv(peer,&packet,sizeof packet,MSG_DONTWAIT)==sizeof packet);
    assert(packet.type==expected[i][0] && packet.x==expected[i][1] && packet.y==expected[i][2]);
  }
  assert(!wc->output_end && recv(peer,&packet,sizeof packet,MSG_DONTWAIT)<0 && errno==EAGAIN);
  webview_close();
  close(peer);
}
static bool test_import_dma(const struct DmaFrame *frame,int fd) {
  assert(frame->width == 2 && frame->height == 2 && frame->format == DMA_XRGB8888);
  assert(fcntl(fd,F_GETFD) == FD_CLOEXEC);
  return frame->modifier == 0;
}
static void check_dma_offer(bool supported) {
  struct WebviewStats begin=webview_stats();
  int peer = connect_peer();
  wc->allow_dma = true;
  webview_set_dma_import(test_import_dma);
  struct WebPacket command_packet;
  assert(read(peer,&command_packet,sizeof command_packet) == sizeof command_packet);
  assert(command_packet.type == WEB_DMA_MODE && command_packet.x == 1);
  const struct WebPacket frame = {WEB_FRAME_FD,2,2,sizeof(struct DmaFrame)};
  const struct DmaFrame metadata = {.modifier=supported ? 0 : 1,.width=2,.height=2,
      .format=DMA_XRGB8888,.stride=8,.render_minor=128};
  int fd = open("/dev/null",O_RDONLY | O_CLOEXEC);
  assert(fd >= 0);
  struct iovec beginning = {(void *)&frame,1};
  assert(dma_send_fd(peer,&beginning,1,fd,0) == 1);
  close(fd);
  assert(!webview_poll_frame());
  assert(write(peer,(const uint8_t *)&frame+1,sizeof frame-1) == sizeof frame-1);
  assert(!webview_poll_frame());
  assert(write(peer,&metadata,sizeof metadata) == sizeof metadata);
  assert(webview_poll_frame() == supported);
  assert(read(peer,&command_packet,sizeof command_packet) == sizeof command_packet);
  assert(command_packet.type == (supported ? WEB_ACK : WEB_DMA_MODE) && !command_packet.x);
  unsigned w,h;
  assert(webview_dma_extent(&w,&h) == supported);
  struct WebviewStats end=webview_stats();
  assert(end.dma_active==supported && end.imports==begin.imports+supported);
  assert(end.rejected==begin.rejected+!supported && end.bytes==begin.bytes && !end.buffers);
  assert(wc->dma_fd == -1 && !webview_failed());
  wc->allow_hover = true;
  webview_hover(1,0);
  webview_hover(1,0);
  webview_hover(-1,-1);
  if (supported) {
    assert(recv(peer,&command_packet,sizeof command_packet,MSG_DONTWAIT)==sizeof command_packet);
    assert(command_packet.type==WEB_POINTER_HOVER && command_packet.x==1 && command_packet.y==0);
    assert(recv(peer,&command_packet,sizeof command_packet,MSG_DONTWAIT)==sizeof command_packet);
    assert(command_packet.type==WEB_POINTER_HOVER && command_packet.x==UINT32_MAX && command_packet.y==UINT32_MAX);
    assert(!webview_stats().buffers);
    webview_fallback_dma();
    assert(read(peer,&command_packet,sizeof command_packet) == sizeof command_packet);
    assert(command_packet.type == WEB_DMA_MODE && !command_packet.x);
  }
  // GPU 畫格只有尺寸，並無可與接收區交換的 CPU 畫布。
  const struct WebPacket raw = {WEB_FRAME,2,2,16};
  for (unsigned i=0; i<3; ++i) {
    uint32_t pixels[] = {11+i,22,33,44+i};
    deliver(peer,&raw,sizeof raw);
    deliver(peer,pixels,sizeof pixels);
    assert(!webview_failed() && !webview_dma_extent(&w,&h));
    assert((wc->back != NULL) == (i != 0));
    assert(wc->back_bytes == (i ? sizeof pixels : 0));
    assert(wc->front && !memcmp(pixels,wc->front,sizeof pixels));
    ack(peer);
  }
  assert(webview_stats().buffers==32);
  webview_close();
  webview_set_dma_import(NULL);
  close(peer);
}

/* 故意讓傳輸佇列塞滿。釋放原始檔後，未送出的腳本仍須完整可讀。 */
static void check_page_lifetime(bool warm) {
  int peer=connect_peer();
  wc->attached=false;
  wc->ready=warm;
  int small=4096;
  assert(!setsockopt(wc->channel,SOL_SOCKET,SO_SNDBUF,&small,sizeof small));
  const size_t bytes=512*1024;
  char *script=malloc(bytes+1);
  assert(script);
  memset(script,'z',bytes);
  script[bytes]=0;
  assert(webview_open("<p>test</p>",script,"zh-TW",760,480));
  memset(script,0,bytes);
  free(script);
  if (!warm) {
    assert(wc->document && wc->javascript);
    const struct WebPacket hello={.type=WEB_READY};
    deliver(peer,&hello,sizeof hello);
  }
  assert(!wc->document && !wc->javascript && wc->output_end>wc->output_start);
  const unsigned kinds[]={WEB_LANG,WEB_SCRIPT,WEB_LOAD};
  const size_t sizes[]={5,bytes,11};
  for (unsigned i=0;i<3;++i) {
    struct WebPacket header;
    assert(recv(peer,&header,sizeof header,MSG_WAITALL)==sizeof header);
    assert(header.type==kinds[i] && header.bytes==sizes[i]);
    for (size_t left=sizes[i];left;) {
      char part[4096];
      ssize_t n=recv(peer,part,left<sizeof part?left:sizeof part,0);
      assert(n>0);
      if (i==1) for (ssize_t j=0;j<n;j++) assert(part[j]=='z');
      left-=n;
      assert(flush_output());
    }
  }
  assert(!wc->output_capacity);
  close(peer);
  webview_close();
}
/* 供 Linux 站台測試。標準輸入接到獨立 WebView 的雙向通道。
 * 接受第一個有效 DMA-BUF 描述符，下一張模擬匯入失敗，檢查連續 CPU 畫格。 */
static unsigned offered;
static bool accept_first(const struct DmaFrame *frame,int fd) {
  assert(dma_frame_valid(frame) && fcntl(fd,F_GETFD)==FD_CLOEXEC);
  return ++offered == 1;
}
static void check_live_fallback(void) {
  wc->channel=STDIN_FILENO;
  webview_set_dma_import(accept_first);
  assert(webview_open("<!doctype html><script defer src='/app.js'></script><body style='margin:0'><canvas width='480' height='320'></canvas>",
    "const c=document.querySelector('canvas').getContext('2d'),d=c.createImageData(480,320);"
    "let k=0;setInterval(()=>{k++;for(let i=0;i<d.data.length;i+=4){"
    "d.data[i]=(i/4+k)&255;d.data[i+1]=k&255;d.data[i+2]=71;d.data[i+3]=255}c.putImageData(d,0,0)},60)",
    "zh-TW",480,320));
  unsigned changed=0;
  uint32_t last=0;
  while (changed<6) {
    struct pollfd fd={wc->channel,webview_events(),0};
    assert(poll(&fd,1,5000)>0);
    bool update=webview_poll_frame();
    assert(!webview_failed());
    if (!update || !wc->front || offered<2) continue;
    assert(!wc->dma_active && wc->frame_width==480 && wc->frame_height==320);
    if (last!=wc->front[0]) {
      ++changed;
      last=wc->front[0];
    }
  }
  struct WebviewStats stats=webview_stats();
  assert(stats.imports==1 && stats.rejected==1 && stats.raw>=2);
  printf("WebView 真實通道切換，DMA-BUF 接受一次、模擬拒絕一次，CPU 連續更新 %u 張\n",changed);
  webview_close();
}
/* 實際 WPE 以色段傳送兩個相距較遠的色塊。只依分區更新副本，再比對整張。 */
static void check_live_sparse(void) {
  enum { W=480,H=320,N=W*H };
  static uint32_t copy[N];
  wc->channel=STDIN_FILENO;
  /* 行內畫布會為文字基線預留空間，讓部分 WPE 額外畫出捲軸。 */
  assert(webview_open("<!doctype html><script defer src='/app.js'></script><body style='margin:0'><canvas style='display:block' width='480' height='320'></canvas>",
    "const c=document.querySelector('canvas').getContext('2d');let i=0;"
    "c.fillStyle='#fff';c.fillRect(0,0,480,320);"
    "setInterval(()=>{c.fillStyle=++i%2?'#3366cc':'#cc6633';"
    "c.fillRect(8,8,16,152);c.fillRect(456,160,16,152)},60)",
    "zh-TW",W,H));
  unsigned frames=0, total=0;
  bool ready=false;
  while (frames<12) {
    struct pollfd fd={wc->channel,webview_events(),0};
    assert(poll(&fd,1,5000)>0);
    bool update=webview_poll_frame();
    assert(!webview_failed());
    if (!update || !wc->front || wc->frame_width!=W || wc->frame_height!=H) continue;
    struct LayerPatch parts[GFX_LAYER_PATCH_LIMIT];
    unsigned n=webview_frame_patches(parts,GFX_LAYER_PATCH_LIMIT);
    if (!ready || !n || !(wc->header.type&WEB_RLE_FLAG)) {
      memcpy(copy,wc->front,sizeof copy);
      ready=true;
      continue;
    }
    for (unsigned i=0;i<n;++i) {
      unsigned a=parts[i].first,w=parts[i].width;
      assert(n==2 && parts[i].rows==152 && parts[i].stride==W && w==16);
      for(unsigned y=0;y<parts[i].rows;y++,a+=parts[i].stride) {
        assert(a<N && w<=N-a);
        memcpy(copy+a,wc->front+a,w*sizeof *copy);
        total+=w;
      }
    }
    assert(!memcmp(copy,wc->front,sizeof copy));
    assert(copy[8*W+8]==copy[296*W+456] && copy[8*W+8]!=copy[N/2]);
    if (++frames==6) {
      webview_set_visible(false);
      webview_idle_wait(test_now,30000);
      uint64_t before=webview_stats().buffers;
      test_now+=WEB_SCRATCH_IDLE_MS;
      webview_idle_wait(test_now,30000);
      uint64_t after=webview_stats().buffers;
      assert(!wc->front && before-after==sizeof copy);
      webview_set_visible(true);
      assert(wc->front && !memcmp(copy,wc->front,sizeof copy));
      printf("WPE 背景解碼容量 %llu → %llu B，恢復後逐像素一致。\n",
             (unsigned long long)before,(unsigned long long)after);
    }
  }
  assert(total==2*16*152*frames);
  printf("WebView 實際色段更新 %u 幀，每幀 %u 像素，逐像素核對通過。\n",frames,total/frames);
  webview_close();
}

/* 高彩度背景讓 WPE 傳回原始像素。兩區合計 144 KiB，超過舊差分封包上限。 */
static void check_live_raw(bool narrow,bool vertical,bool bands,bool pane) {
  vertical|=pane;
  enum { W=960,H=600,N=W*H };
  static uint32_t copy[N];
  wc->channel=STDIN_FILENO;
  const char *html="<!doctype html><script defer src='/app.js'></script><body style='margin:0'><canvas width='960' height='600'></canvas>";
  unsigned width=pane ? 640 : vertical || bands ? 8 : narrow ? 3 : 384;
  char script[640];
  int len=snprintf(script,sizeof script,
    "const c=document.querySelector('canvas').getContext('2d'),d=c.createImageData(960,600);"
    "for(let i=0;i<d.data.length;i+=4){d.data[i]=(i/4)&255;d.data[i+1]=70;d.data[i+2]=42;d.data[i+3]=255}"
    "c.putImageData(d,0,0);let k=0;setInterval(()=>{c.fillStyle=++k%%2?'#3366cc':'#cc6633';"
    "c.fillRect(81,8,%u,%u);c.fillRect(529,%u,%u,%u)},80)",width,vertical?584:bands?230:48,
    bands?336:544,vertical?0:width,bands?256:48);
  assert(len>0 && (size_t)len<sizeof script);
  assert(webview_open(html,script,"zh-TW",W,H));
  unsigned frames=0,total=0,bytes=0;
  bool ready=false;
  while (frames<12) {
    struct pollfd fd={wc->channel,webview_events(),0};
    assert(poll(&fd,1,5000)>0);
    bool update=webview_poll_frame();
    assert(!webview_failed());
    if (!update || !wc->front || wc->frame_width!=W || wc->frame_height!=H) continue;
    struct LayerPatch parts[GFX_LAYER_PATCH_LIMIT];
    unsigned n=webview_frame_patches(parts,GFX_LAYER_PATCH_LIMIT);
    if (!ready || !n) {
      memcpy(copy,wc->front,sizeof copy);
      ready=true;
      continue;
    }
    bool packed=wc->allow_raw_rows && !pane;
    if (packed) {
      assert(wc->header.type&WEB_RAW_ROWS_FLAG);
      assert(wc->header.bytes==4*((vertical?584:bands?486:96)*width+(vertical?3:6)));
    } else if (narrow) assert(wc->header.type&WEB_RAW_SPANS_FLAG);
    else assert(wc->header.type==WEB_FRAME_DMA || wc->header.type==WEB_FRAME);
    assert(n==(vertical?1u:bands||packed?2u:96u));
    for (unsigned i=0;i<n;++i) {
      unsigned a=parts[i].first,w=parts[i].width;
      assert(a<N && w<=N-a && w==width);
      assert(parts[i].rows==(vertical?584u:bands?(i?256u:230u):packed?48u:1u));
      for(unsigned y=0;y<parts[i].rows;++y,a+=parts[i].stride) {
        assert(a<N && w<=N-a);
        total+=w;
        memcpy(copy+a,wc->front+a,w*sizeof *copy);
      }
    }
    assert(!memcmp(copy,wc->front,sizeof copy));
    bytes+=wc->header.bytes;
    ++frames;
  }
  printf("每幀圖像資料 %u B，",bytes/frames);
  printf("WebView 實際原始畫格 %u 幀，變更 %u 像素，分區 %u 像素，逐像素核對通過。\n",frames,(vertical?584:bands?486:96)*width,total/frames);
  webview_close();
}
/* 高彩度底圖上兩側同時更新，並在第二種情境移動斜線。
   預期畫面由座標與顏色獨立推算，確認分區足以還原整張畫格。 */
static void check_live_columns(bool angled, bool inset, bool solid, bool idle, unsigned height) {
  enum { W=960, H=600, N=W*H, TOP=8 };
  static uint32_t copy[N];
  const unsigned bottom=TOP+height;
  const unsigned right=inset ? 418 : 881;
  char script[1024];
  int len=snprintf(script,sizeof script,
    "const c=document.querySelector('canvas').getContext('2d'),d=c.createImageData(960,600);"
    "for(let i=0;i<d.data.length;i+=4){d.data[i]=(i/4%%%u)&%u;d.data[i+1]=70;d.data[i+2]=42;d.data[i+3]=255}"
    "c.putImageData(d,0,0);let k=0;setInterval(()=>{c.fillStyle=++k%%2?'#3366cc':'#cc6633';"
    "for(let y=8;y<%u;y++){const dx=%u?y>>1:0;c.fillRect(41+dx,y,8,1);c.fillRect(%u-dx,y,6,1)}},80)",
    (unsigned)(idle?W:N),solid?0u:255u,bottom,(unsigned)angled,right);
  assert(len>0 && (size_t)len<sizeof script);
  wc->channel=STDIN_FILENO;
  assert(webview_open("<!doctype html><script defer src='/app.js'></script><body style='margin:0;overflow:hidden'><canvas style='display:block' width='960' height='600'></canvas>",
                      script,"zh-TW",W,H));
  unsigned frames=0,bytes=0,area=0,packets=0,ready=0;
  while (frames<12) {
    struct pollfd fd={wc->channel,webview_events(),0};
    assert(poll(&fd,1,5000)>0);
    bool update=webview_poll_frame();
    assert(!webview_failed());
    if (!update || !wc->front || wc->frame_width!=W || wc->frame_height!=H) continue;
    uint32_t color=wc->front[TOP*W+41+(angled?TOP/2:0)] & 0xffffff;
    if (!ready || (color!=0x3366cc && color!=0xcc6633)) {
      memcpy(copy,wc->front,sizeof copy);
      ready=(copy[0]&0xffffff)==0x00462a;
      continue;
    }
    struct LayerPatch parts[GFX_LAYER_PATCH_LIMIT];
    unsigned n=webview_frame_patches(parts,GFX_LAYER_PATCH_LIMIT);
    if (solid) {
      assert(wc->header.type & WEB_RLE_FLAG);
      assert(n==2 && parts[0].rows==height && parts[1].rows==height);
    }
    if (!n) {
      memcpy(copy,wc->front,sizeof copy);
      area+=N;
    } else {
      for (unsigned i=0;i<n;i++) {
        unsigned a=parts[i].first,w=parts[i].width;
        for (unsigned y=0;y<parts[i].rows;y++,a+=parts[i].stride) {
          assert(a<N && w<=N-a);
          area+=w;
          memcpy(copy+a,wc->front+a,w*sizeof *copy);
        }
      }
    }
    assert(!memcmp(copy,wc->front,sizeof copy));
    for (unsigned y=0;y<H;y++) {
      unsigned dx=angled ? y/2 : 0;
      for (unsigned x=0;x<W;x++) {
        bool ink=y>=TOP && y<bottom && (x-(41+dx)<8 || x-(right-dx)<6);
        unsigned expected=ink ? color : (solid?0:(idle?x:y*W+x)%256<<16) | 0x462a;
        if ((copy[y*W+x]&0xffffff)!=expected) { fprintf(stderr,"%u,%u %x expected %x\n",x,y,copy[y*W+x],expected); abort(); }
      }
    }
    if (idle && frames==3) {
      assert(wc->raw_base && !wc->last_runs);
      reclaim_hidden_frame();
      printf("WebView 隱藏後歸還 %u / %zu 位元組。\n",wc->idle.released,sizeof copy);
      webview_set_visible(true);
      assert(!memcmp(copy,wc->front,sizeof copy));
    }
    packets+=!!(wc->header.type & WEB_RAW_ROWS_FLAG);
    bytes+=wc->header.bytes;
    ++frames;
  }
  if (solid) {
    assert(area==frames*14*height);
  } else if (wc->allow_row_groups) {
    assert(packets==frames && bytes<frames*N/4 && area<frames*N/16);
    if (!angled) assert(bytes==frames*(14*height+6)*4 && area==frames*14*height);
  }
  printf("WebView 雙區更新 %u 幀，每幀 %u B，分區 %u 像素，跨列 %u 幀，逐像素核對通過。\n",frames,bytes/frames,area/frames,packets);
  webview_close();
}
int main(int argc,char **argv) {
  if (argc==2 && (!strcmp(argv[1],"--live-idle") || !strcmp(argv[1],"--live-columns") || !strcmp(argv[1],"--live-angled") || !strcmp(argv[1],"--live-inset") ||
                  !strcmp(argv[1],"--live-short") || !strcmp(argv[1],"--live-limit") || !strcmp(argv[1],"--live-solid"))) {
    check_live_columns(!strcmp(argv[1],"--live-angled"),!strcmp(argv[1],"--live-inset"),!strcmp(argv[1],"--live-solid"),
                       !strcmp(argv[1],"--live-idle"),!strcmp(argv[1],"--live-short") ? 72 : !strcmp(argv[1],"--live-limit") ? 128 : 584);
    return 0;
  }
  if (argc==2 && (!strcmp(argv[1],"--live-raw") || !strcmp(argv[1],"--live-thin") || !strcmp(argv[1],"--live-column") || !strcmp(argv[1],"--live-bands") || !strcmp(argv[1],"--live-pane"))) {
    check_live_raw(!strcmp(argv[1],"--live-thin"),!strcmp(argv[1],"--live-column"),!strcmp(argv[1],"--live-bands"),!strcmp(argv[1],"--live-pane"));
    return 0;
  }
  if (argc==2 && !strcmp(argv[1],"--live-sparse")) {
    check_live_sparse();
    return 0;
  }
  if (argc==2 && !strcmp(argv[1],"--live-fallback")) {
    check_live_fallback();
    return 0;
  }
  assert(argc==1);
  check_visibility();
  check_page_lifetime(false);
  check_page_lifetime(true);
  for (unsigned split = 1; split <= 24; ++split) {
    check_fragment(split, WEB_FRAME);
    check_fragment(split, WEB_FRAME_DMA);
  }
  reject(0, 0);
  reject(15, 0);
  reject(17, 0);
  reject(16, 1);
  check_large();
  check_repeated();
  check_full_frame_damage();
  check_sparse_full(false);
  check_sparse_full(true);
  check_compact_updates();
  check_delta_updates();
  check_delta_splice();
  for (unsigned i=0;i<2;++i) {
    check_sparse_runs(i,2);
    check_sparse_runs(i,GFX_LAYER_PATCH_LIMIT);
    check_sparse_runs(i,GFX_LAYER_PATCH_LIMIT+1);
  }
  puts("WebView 分散色段、分段接收與超出分區上限回退通過。");
  check_run_damage(false);
  check_run_damage(true);
  check_legacy_ready();
  check_vertical_runs();
  check_interleaved_runs();
  check_mixed_updates(0);
  check_mixed_updates(1);
  check_mixed_updates(7);
  for (int i=0;i<2;i++) {
    check_vertical_pixels(false,i);
    check_vertical_pixels(true,i);
  }
  check_raw_patches(false);
  check_raw_patches(true);
  check_raw_updates();
  reject_raw_update(false, true, 8, 1);
  reject_raw_update(true, false, 8, 1);
  reject_raw_update(true, true, 7, 1);
  reject_raw_update(true, true, 8, 32);
  reject_raw_update(true, true, 8, UINT32_MAX);
  const uint32_t valid_spans[] = {5,1,0xffaabbcc,100,1,0x22334455};
  const uint32_t overlapping[] = {5,1,0xffaabbcc,5,1,0x22334455};
  const uint32_t out_of_bounds[] = {5,1,0xffaabbcc,UINT32_MAX,1,0x22334455};
  const uint32_t truncated[] = {5,1,0xffaabbcc,100,2,0x22334455};
  const uint32_t both = WEB_RAW_DELTA_SUPPORT | WEB_RAW_SPANS_SUPPORT;
  check_raw_spans(both,true,16,valid_spans,true);
  check_raw_spans(WEB_RAW_DELTA_SUPPORT,true,16,valid_spans,false);
  check_raw_spans(WEB_RAW_SPANS_SUPPORT,true,16,valid_spans,false);
  check_raw_spans(both,false,16,valid_spans,false);
  check_raw_spans(both,true,15,valid_spans,false);
  check_raw_spans(both,true,16,overlapping,false);
  check_raw_spans(both,true,16,out_of_bounds,false);
  check_raw_spans(both,true,16,truncated,false);
  check_trimmed_spans();
  for (int grouped=0;grouped<=1;++grouped) {
    check_raw_rows(true,false,grouped);
    check_raw_rows(true,true,grouped);
    check_raw_rows(false,false,grouped);
  }
  check_delta_scratch();
  check_run_capacity(false);
  check_run_capacity(true);
  check_full_run_capacity();
  check_full_run_limit();
  check_idle_scratch();
  check_idle_raw_canvas(false);
  check_idle_raw_canvas(true);
  check_hidden_delta();
  assert(!web_delta_words((struct WebRunDelta){6, 4}, 8, 2, 16));
  reject_delta_without_base(false);
  reject_delta_without_base(true);
  check_motion_preference();
  check_dma_offer(true);
  check_dma_offer(false);
  check_hover_queue();
  assert(!webview_stats().attached && !webview_stats().buffers);
  puts("WebView 分段與重複畫格、解碼容量、DMA-BUF 成功與拒絕計數通過。");
  puts("WebView 分段傳輸、重複幀、色段、單區段與多區段像素增量及異常封包通過");
  return 0;
}
