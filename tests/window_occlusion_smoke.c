/* --before 輸出各場景的完整畫面，--compare 從 stdin 逐像素對照。空參數只驗回呼。 */
#undef NDEBUG
#include "../linux/browser/client.c"
#include "../linux/app-view.h"
#include "../linux/graphics/client.h"
#include <assert.h>
#include <time.h>

enum { W = 960, H = 600, FRAMES = 40 };
static uint32_t panel[W * H], resolved[W * H], reference[W * H];
static uint32_t chrome_frame[W * H], web_frame[W * H];
static unsigned web_w, web_h, requested_w, requested_h, resize_count, scene_count;
static unsigned calls[WIN_COUNT];
static bool before, compare;
static uint64_t milliseconds(void) { return 10000; }
const Hardware hal = {.millis = milliseconds};
void occlusion_begin(uint32_t *panel, int w, int h);
void occlusion_finish(uint32_t *out);

static uint64_t nanos(void) {
  struct timespec t;
  assert(clock_gettime(CLOCK_MONOTONIC, &t) == 0);
  return (uint64_t)t.tv_sec * 1000000000 + t.tv_nsec;
}

/* 只替換客體輸出；視窗、browser_draw、app_view_draw 與所有畫素繪製均走正式程式。 */
bool webview_open(const char *html, const char *script, const char *lang, unsigned w, unsigned h) {
  (void)html; (void)script; (void)lang;
  requested_w = web_w = w;
  requested_h = web_h = h;
  return true;
}
void webview_resize(unsigned w, unsigned h) {
  if (w != requested_w || h != requested_h) ++resize_count;
  requested_w = w;
  requested_h = h;
}
const uint32_t *webview_pixels(unsigned *w, unsigned *h) {
  *w = web_w; *h = web_h;
  return web_frame;
}
bool webview_ready(void) { return true; }
bool webview_failed(void) { return false; }
void webview_close(void) {}
void webview_defer_prewarm(bool defer) { (void)defer; }
const uint32_t *graphics_scene(unsigned w, unsigned h, const struct Vertex *v, unsigned n) {
  assert(w * h <= W * H && v && n == 3);
  ++scene_count;
  return web_frame;
}
void bluetooth_close(void) {}
void monitor_close(void) {}
void hardware_close(void) {}
bool provider_close(void) { return true; }
bool power_waiting(void) { return false; }
void terminal_close(void) {}

static void draw_content(enum WinId id, int w, int h) {
  ++calls[id];
  if (id == WIN_BROWSER) browser_draw(w, h);
  else if (id == WIN_CONTENT) app_view_draw(w, h);
  else {
    assert(id == WIN_MONITOR);
    rect(4, 6, w - 8, 19, ACCENT);
  }
}

static void scene(const char *name, enum WinId subject, bool visible, unsigned frames) {
  uint64_t total = 0;
  memset(calls, 0, sizeof calls);
  for (unsigned i = 0; i < frames; ++i) {
    occlusion_begin(panel, W, H);
    uint64_t start = nanos();
    windows_draw(draw_content);
    total += nanos() - start;
  }
  assert(calls[subject] == ((visible || before) ? frames : 0));
  occlusion_finish(resolved);
  if (before) {
    assert(fwrite(resolved, sizeof resolved, 1, stdout) == 1);
  } else if (compare) {
    assert(fread(reference, sizeof reference, 1, stdin) == 1);
    for (size_t i = 0; i < W * H; ++i) {
      if (resolved[i] != reference[i])
        fprintf(stderr, "%s (%zu,%zu): %08x <> %08x\n", name, i % W, i / W, resolved[i], reference[i]);
      assert(resolved[i] == reference[i]);
    }
  }
  fprintf(stderr, "%s: %u/%u callbacks, %.3f ms/frame\n", name, calls[subject], frames,
          total / (double)frames / 1000000.);
}
static void title_press(enum WinId id, int from_right) {
  const struct Window *p = window_get(id);
  assert(windows_press(p->x + p->w - from_right, p->y + 15, NULL));
}
static void move_by(enum WinId id, int delta) {
  const struct Window *p = window_get(id);
  int x = p->x + 24, y = p->y + 16;
  assert(windows_press(x, y, NULL));
  assert(windows_move(x + delta, y, true) && windows_move(x + delta, y, false));
}

int main(int argc, char **argv) {
  before = argc == 2 && !strcmp(argv[1], "--before");
  compare = argc == 2 && !strcmp(argv[1], "--compare");
  assert(argc == 1 || before || compare);
  windows_size(W, H - LINUX_STATUS_HEIGHT);
  for (unsigned i = 0; i < W * H; ++i) {
    chrome_frame[i] = i * 87 + 0x123456;
    web_frame[i] = i * 131 + 0x876543;
  }
  pixels = chrome_frame;
  width = W; height = H; first_content = true;
  window_open(WIN_BROWSER);
  scene("Chrome exposed", WIN_BROWSER, true, 1);
  window_open(WIN_MONITOR);
  scene("Chrome covered", WIN_BROWSER, false, FRAMES);
  move_by(WIN_MONITOR, 2);
  scene("Chrome near rounded corner", WIN_BROWSER, true, 1);
  move_by(WIN_MONITOR, 30);
  scene("Chrome partially covered", WIN_BROWSER, true, 1);
  for (unsigned i = 0; i < W * H; ++i) chrome_frame[i] ^= 0x55ff33;
  title_press(WIN_MONITOR, 60);
  scene("Chrome latest frame after uncover", WIN_BROWSER, true, 1);
  title_press(WIN_BROWSER, 60);

  app_view_message('o', "WebView");
  app_view_message('b', "test");
  scene("WebView exposed", WIN_CONTENT, true, 1);
  window_open(WIN_MONITOR);
  move_by(WIN_MONITOR, -32);
  scene("WebView covered", WIN_CONTENT, false, FRAMES);
  title_press(WIN_MONITOR, 100);
  window_open(WIN_CONTENT);
  title_press(WIN_CONTENT, 100);
  window_open(WIN_MONITOR);
  scene("WebView resized under cover", WIN_CONTENT, false, 1);
  const struct Window *app = window_get(WIN_CONTENT);
  assert(resize_count == 1 && requested_w == (unsigned)(app->w - 4) &&
         requested_h == (unsigned)(app->h - 40));
  for (unsigned i = 0; i < W * H; ++i) web_frame[i] ^= 0xaa4422;
  web_w = requested_w; web_h = requested_h;
  scene("WebView new buffer under cover", WIN_CONTENT, false, 1);
  title_press(WIN_MONITOR, 60);
  scene("WebView latest frame after uncover", WIN_CONTENT, true, 1);

  app_view_message('o', "3D");
  app_view_message('v', "0 0 0 ffffff\n1 0 0 ff0000\n0 1 1 00ff00\n");
  window_open(WIN_MONITOR);
  scene("3D covered", WIN_CONTENT, true, 1);
  assert(scene_count == 1);
  if (compare) assert(getchar() == EOF && !ferror(stdin));
  return 0;
}
