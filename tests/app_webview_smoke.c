/* 以正式視窗與收包程式測試縮放、停止回應及重新開啟，繪圖輸出以計數器觀察。 */
#undef NDEBUG
#include "../linux/webview/client.c"
#include "../linux/app-view.c"
#include <assert.h>

static struct Window content;
static unsigned images, errors, waiting_indicators, closed, invalidations;
static bool visible = true;
static const char unavailable[] = "web_unavailable";
static const uint32_t *shown;
static uint64_t now(void) { return 1000; }
const Hardware hal = {.millis = now};
uint64_t memory_pages(bool available) { (void)available; return 0; }
void desktop_invalidate(void) { invalidations++; }
unsigned desktop_locale(void) { return 0; }
enum WinId window_focus(void) { return WIN_CONTENT; }
void window_open(enum WinId id) { assert(id == WIN_CONTENT); }
const struct Window *window_get(enum WinId id) { assert(id == WIN_CONTENT); return &content; }
bool window_content_visible(enum WinId id) { assert(id == WIN_CONTENT); return visible; }
void window_close(enum WinId id) { assert(id == WIN_CONTENT); closed++; app_view_close(); }
const char *tr(unsigned id) { return id == T_web_unavailable ? unavailable : ""; }
void label(int x, int y, const char *s, uint32_t color, int scale, int right) {
  (void)x; (void)y; (void)color; (void)scale; (void)right;
  assert(s == unavailable);
  errors++;
}
void window_draw_loading(enum WinId id, const char *stage, uint64_t started, int w) {
  (void)stage; (void)started; (void)w;
  assert(id == WIN_CONTENT);
  waiting_indicators++;
}
void linux_image_blit(int x, int y, int w, int h, const unsigned *p, unsigned stride, bool rgba) {
  (void)x; (void)y; (void)w; (void)h; (void)stride;
  assert(!rgba);
  images++;
  shown = p;
}
void linux_blit_rgb(int x, int y, int w, int h, const uint32_t *p, unsigned sw, unsigned sh) {
  (void)x; (void)y; (void)w; (void)h; (void)sw; (void)sh;
  images++;
  shown = p;
}
const uint32_t *graphics_scene(unsigned w, unsigned h, const struct Vertex *v, unsigned n) {
  (void)w; (void)h; (void)v; (void)n;
  abort();
}

static void deliver(int peer, const void *data, size_t bytes) {
  assert(write(peer, data, bytes) == (ssize_t)bytes);
  app_view_poll();
}
static struct WebPacket expect(int peer, unsigned type) {
  struct WebPacket packet;
  assert(recv(peer, &packet, sizeof packet, MSG_DONTWAIT) == sizeof packet && packet.type == type);
  char payload[256];
  assert(packet.bytes <= sizeof payload);
  if (packet.bytes)
    assert(recv(peer, payload, packet.bytes, MSG_DONTWAIT) == packet.bytes);
  return packet;
}
static void expect_quiet(int peer) {
  char data;
  assert(recv(peer, &data, 1, MSG_DONTWAIT) == -1 && errno == EAGAIN);
}
static int open_app(void) {
  int sockets[2];
  assert(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) == 0);
  channel = sockets[0];
  content.w = 8;
  content.h = 44;
  app_view_message('b', "<button>OK</button>");
  struct WebPacket hello = {.type = WEB_READY};
  deliver(sockets[1], &hello, sizeof hello);
  expect(sockets[1], WEB_LANG);
  expect(sockets[1], WEB_SCRIPT);
  struct WebPacket load = expect(sockets[1], WEB_LOAD);
  assert(load.x == 4 && load.y == 4);
  return sockets[1];
}

static void check_hidden(void) {
  int peer = open_app();
  visible = false;
  const struct WebPacket packet = {WEB_FRAME_DMA | WEB_RLE_FLAG, 4, 4, 8};
  unsigned before = invalidations;
  for (uint32_t n = 1; n <= 8; n++) {
    uint32_t run[] = {16, n};
    deliver(peer, &packet, sizeof packet);
    deliver(peer, run, sizeof run);
    expect(peer, WEB_ACK);
    assert(invalidations == before && webview_descriptor() >= 0);
  }
  visible = true;
  app_view_draw(4, 4); /* 客體不送新畫格，視窗還原就繪出最後一幀。 */
  assert(shown[15] == 8);
  visible = false;
  assert(shutdown(peer, SHUT_WR) == 0);
  app_view_poll();
  assert(webview_failed() && webview_descriptor() < 0 && invalidations == before + 1);
  visible = true;
  before = errors;
  app_view_draw(4, 4);
  assert(errors == before + 1);
  app_view_close();
  close(peer);
}

static void check_prewarmed_preview(void) {
  int pair[2];
  assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, pair));
  channel = pair[0];
  unsigned before = invalidations;
  const unsigned features = WEB_DIRECT_LOAD | WEB_RLE_SUPPORT;
  struct WebPacket hello = {WEB_READY, features, 0, 0};
  deliver(pair[1], &hello, sizeof hello);
  struct WebPacket response = expect(pair[1], WEB_FEATURES);
  assert(response.x == features && response.y == 1 && !attached);
  struct WebPacket frame = {WEB_FRAME | WEB_RLE_FLAG, 4, 4, 8};
  uint32_t run[] = {16, 7};
  deliver(pair[1], &frame, sizeof frame);
  deliver(pair[1], run, sizeof run);
  expect(pair[1], WEB_ACK);
  assert(invalidations == before);

  app_view_message('b', "<button>Preview</button>");
  expect(pair[1], WEB_LANG);
  expect(pair[1], WEB_SCRIPT);
  expect(pair[1], WEB_LOAD);
  before = invalidations;
  run[1] = 9;
  deliver(pair[1], &frame, sizeof frame);
  deliver(pair[1], run, sizeof run);
  expect(pair[1], WEB_ACK);
  assert(invalidations == before + 1 && attached);
  app_view_draw(4, 4);
  assert(shown[15] == 9);
  app_view_close();
  close(pair[1]);
}

int main(void) {
  int peer = open_app();
  app_view_draw(4, 4);
  app_view_tap(2, 2, 4, 4);
  expect_quiet(peer);
  assert(waiting_indicators == 1);

  const uint32_t raw[16] = {1, 2, 3, 4};
  struct WebPacket frame = {WEB_FRAME, 4, 4, sizeof raw};
  deliver(peer, &frame, sizeof frame);
  deliver(peer, raw, sizeof raw);
  expect(peer, WEB_ACK);
  app_view_draw(4, 4);
  assert(images == 1 && !errors);
  const uint32_t *original = shown;

  /* 即使新畫格尚未抵達或桌面還沒重畫，點擊應對應新的客體尺寸。 */
  app_view_draw(8, 4);
  struct WebPacket resize = expect(peer, WEB_RESIZE);
  assert(resize.x == 8 && resize.y == 4 && images == 2 && shown == original);
  app_view_tap(7, 1, 8, 4);
  struct WebPacket tap = expect(peer, WEB_TAP);
  assert(tap.x == 7 && tap.y == 1);
  app_view_tap(2047, 1535, 2048, 1536);
  resize = expect(peer, WEB_RESIZE);
  tap = expect(peer, WEB_TAP);
  assert(resize.x == 1024 && resize.y == 768 && tap.x == 1023 && tap.y == 767);
  assert(app_view_key(KEY_ENTER, true));
  expect(peer, WEB_KEY_DOWN);

  /* 收到一部分下一幀後斷線。保留指標但停用舊內容，錯誤頁可按 Escape 關閉。 */
  deliver(peer, &frame, sizeof frame);
  deliver(peer, raw, 3);
  assert(shutdown(peer, SHUT_WR) == 0);
  app_view_poll();
  unsigned fw, fh;
  assert(webview_failed() && webview_pixels(&fw, &fh) == original && fw == 4 && fh == 4);
  app_view_draw(4, 4);
  assert(errors == 1 && images == 2);
  app_view_tap(1, 1, 4, 4);
  assert(app_view_key(KEY_LEFT_SHIFT, true) && !shift);
  assert(app_view_key(KEY_ENTER, true) && !closed);
  assert(app_view_key(KEY_ESCAPE, true) && closed == 1);
  assert(!webview_pixels(&fw, &fh) && !webview_failed());
  close(peer);

  peer = open_app();
  app_view_draw(4, 4);
  assert(waiting_indicators == 2);
  deliver(peer, &frame, sizeof frame);
  deliver(peer, raw, sizeof raw);
  expect(peer, WEB_ACK);
  app_view_draw(4, 4);
  assert(images == 3 && errors == 1);
  app_view_close();
  close(peer);
  check_hidden();
  check_prewarmed_preview();
  puts("WebView 點擊、鍵盤、背景逐幀 ACK、還原、隱藏時斷線、重開與預熱後預覽通過。");
  return 0;
}
