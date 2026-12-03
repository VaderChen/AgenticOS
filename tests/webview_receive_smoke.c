/* 透過真正的 Linux socketpair 分段傳送，只有完整且有效的畫格才可見。 */
#undef NDEBUG
#include "../linux/webview/client.c"
#include <assert.h>

static uint64_t now(void) { return 1000; }
const Hardware hal = {.millis = now};
uint64_t memory_pages(bool available) { (void)available; return 0; }
static unsigned changes;
void desktop_invalidate(void) { changes++; }

static int connect_peer(void) {
  int pair[2];
  assert(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);
  channel = pair[0];
  ready = attached = true;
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
      assert(!failed && changes == before);
      pending_outer_frame(peer, previous);
    }
  }
  ack(peer);
  const uint32_t *p = webview_pixels(&w, &h);
  assert(changes == before + 1 && w == 6 && h == 4 && !failed);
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
    assert(!failed);
    shutdown(peer, SHUT_WR);
    webview_poll();
  }
  unsigned w, h;
  assert(failed && !webview_pixels(&w, &h));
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
  /* 一次送入多個解碼區塊，再刻意截在下一組色段的中間。 */
  for (size_t offset = 0; offset < packet.bytes;) {
    size_t n = packet.bytes - offset;
    if (n > 24579) n = 24579;
    deliver(peer, (const uint8_t *)data + offset, n);
    offset += n;
  }
  ack(peer);
  unsigned width, height;
  const uint32_t *pixels = webview_pixels(&width, &height);
  assert(width == w && height == h);
  for (unsigned i = 0; i < w*h; i++)
    assert(pixels[i] == i / 4 * 977u);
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
    if (i) assert(front[63] == 2 && changes == before + 1);
    deliver(peer, (const uint8_t *)frames[i] + packet.bytes - 1, 1);
    ack(peer);
    assert(changes == before + (i == 3 ? 2 : 1));
    for (unsigned x = 0; x < 256; x++)
      assert(front[x] == (x < 40 ? 1u : x < 63 ? 2u : x < 120 ? (i == 3 ? 9u : 2u) :
                          x < 200 ? 3u : 4u));
  }
  /* 像素總數與內容相同，畫布尺寸改變仍須重繪。 */
  packet.x = 32;
  packet.y = 8;
  deliver(peer, &packet, sizeof packet);
  deliver(peer, middle, sizeof middle);
  ack(peer);
  assert(frame_width == 32 && frame_height == 8 && changes == before + 3);
  /* 在已知的相同首尾之間提供錯誤長度，整張已顯示的畫面應保留。 */
  uint32_t invalid[sizeof middle / sizeof *middle];
  memcpy(invalid, middle, sizeof invalid);
  invalid[2] = UINT32_MAX;
  uint32_t saved[256];
  memcpy(saved, front, sizeof saved);
  deliver(peer, &packet, sizeof packet);
  deliver(peer, invalid, sizeof invalid);
  assert(failed && !memcmp(saved, front, sizeof saved));
  close(peer);
  webview_close();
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
  check_compact_updates();
  puts("WebView 48 組分段、最大畫格、跨格式重複幀、尺寸變更及異常封包通過");
}
