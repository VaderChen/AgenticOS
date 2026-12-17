/* 透過真正的 Linux socketpair 分段傳送，只有完整且有效的畫格才可見。 */
#undef NDEBUG
#include "../linux/webview/client.c"
#include <assert.h>

static uint64_t test_now = 1000;
static uint64_t now(void) { return test_now; }
const Hardware hal = {.millis = now};
uint64_t memory_pages(bool available) { (void)available; return 0; }
static unsigned changes;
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

static void check_raw_updates(void) {
  int peer = connect_peer();
  wc->ready = wc->attached = false;
  const struct WebPacket hello = {.type = WEB_READY, .x = WEB_RAW_DELTA_SUPPORT};
  deliver(peer, &hello, sizeof hello);
  struct WebPacket response;
  assert(recv(peer, &response, sizeof response, MSG_DONTWAIT) == sizeof response);
  assert(response.type == WEB_FEATURES && response.x == hello.x);
  uint32_t raw[8 * 4];
  for (unsigned i = 0; i < sizeof raw / sizeof *raw; i++) raw[i] = i * 991u;
  struct WebPacket first = {WEB_FRAME_DMA, 8, 4, sizeof raw};
  deliver(peer, &first, sizeof first);
  deliver(peer, raw, sizeof raw);
  ack(peer);
  unsigned before = changes;
  const uint32_t *visible = wc->front;
  const uint32_t patch[] = {10, 0xffabbccdu, 0x00000001u, 0x33333333u};
  struct WebPacket packet = {WEB_FRAME_DMA | WEB_RAW_DELTA_FLAG, 8, 4, sizeof patch};
  deliver(peer, &packet, sizeof packet);
  for (unsigned i = 0; i < sizeof patch; ++i) {
    deliver(peer, (const uint8_t *)patch + i, 1);
    if (i + 1 < sizeof patch) {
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
      test_now += WEB_SCRATCH_IDLE_MS;
      assert(webview_idle_wait(test_now, 80) == 80 && wc->back_bytes == sizeof raw);
      assert(wc->front == visible && wc->frame_width == W && wc->frame_height == H);
    }
  }
  ack(peer);
  assert(wc->frame_width == NEW_W && wc->frame_height == NEW_H && !memcmp(raw, wc->front, sizeof raw));
  test_now += WEB_SCRATCH_IDLE_MS;
  webview_idle_wait(test_now, 80);
  assert(!wc->back && !wc->back_bytes && !memcmp(raw, wc->front, sizeof raw));
  close(peer);
  webview_close();
  assert(!wc->front && !wc->back && !wc->last_runs);
}

static bool test_import_dma(const struct DmaFrame *frame,int fd) {
  assert(frame->width == 2 && frame->height == 2 && frame->format == DMA_XRGB8888);
  assert(fcntl(fd,F_GETFD) == FD_CLOEXEC);
  return frame->modifier == 0;
}
static void check_dma_offer(bool supported) {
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
  assert(wc->dma_fd == -1 && !webview_failed());
  webview_close();
  webview_set_dma_import(NULL);
  close(peer);
}

int main(void) {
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
  check_compact_updates();
  check_delta_updates();
  check_delta_splice();
  check_run_damage(false);
  check_run_damage(true);
  check_legacy_ready();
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
  check_idle_scratch();
  assert(!web_delta_words((struct WebRunDelta){6, 4}, 8, 2, 16));
  reject_delta_without_base(false);
  reject_delta_without_base(true);
  check_motion_preference();
  check_dma_offer(true);
  check_dma_offer(false);
  puts("WebView 分段傳輸、重複幀、色段、單區段與多區段像素增量及異常封包通過");
  return 0;
}
