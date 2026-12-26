/* --dump 輸出各場景，--compare 從 stdin 對照，--measure 計算重複繪製的 CPU 時間。
   --before 保留與尚無遮擋判定的舊版比對的選項。 */
#undef NDEBUG
#include "../linux/browser/client.c"
#include "../linux/apps/app-view.h"
#include "../linux/graphics/client.h"
#include "../linux/shell/shell-menu.h"
#include "../linux/terminal/terminal.h"
#include "../linux/agent/tool-log.h"
#include "../linux/webview/protocol.h"
#include <assert.h>
#include <time.h>

#ifndef WINDOW_TEST_WIDTH
#define WINDOW_TEST_WIDTH 960
#endif
#ifndef WINDOW_TEST_HEIGHT
#define WINDOW_TEST_HEIGHT 600
#endif
enum { W = WINDOW_TEST_WIDTH, H = WINDOW_TEST_HEIGHT, FRAMES = 40 };
static uint32_t panel[W * H], resolved[W * H], reference[W * H];
static uint32_t chrome_frame[W * H], web_frame[W * H];
static unsigned web_w, web_h, requested_w, requested_h, resize_count, scene_count;
static unsigned calls[WIN_COUNT];
static bool before, dump, compare, measure;
static bool web_waiting, web_broken;
static uint64_t milliseconds(void) { return 10000; }
const Hardware hal = {.millis = milliseconds};
void occlusion_begin(uint32_t *panel, int w, int h);
void occlusion_finish(uint32_t *out);
struct DamageRegions occlusion_take_retained_damage(void);
uint64_t occlusion_edges_hash(void);
void check_retained_layer(uint32_t *panel, int w, int h);
void check_browser_layer(uint32_t *panel, int w, int h);

static uint64_t nanos(void) {
  struct timespec t;
  assert(clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t) == 0);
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
  return web_waiting ? NULL : web_frame;
}
bool webview_dma_extent(unsigned *w,unsigned *h) { (void)w; (void)h; return false; }
void webview_fallback_dma(void) { assert(false); }
void graphics_release_dma(void) {}
bool webview_ready(void) { return true; }
void webview_extent(unsigned w,unsigned h,unsigned *fw,unsigned *fh) {
  assert(web_size(w,h));
  *fw=w;
  *fh=h;
}
bool webview_failed(void) { return web_broken; }
void webview_close(void) {}
void webview_defer_prewarm(bool defer) { (void)defer; }
bool graphics_starting(void) { return false; }
const char *graphics_device(void) { return "測試 GPU"; }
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
void terminal_close(bool detached) { (void)detached; }
void vault_view_close(void) {}
void files_close(void) {}
bool files_image_visible(void) { return false; }
void tool_log_clear(void) {}
struct DockWorkspace shell_dock_workspace(int w,int h) { return (struct DockWorkspace){0,0,w,h}; }
bool shell_dock_restores(enum WinId id) { (void)id; return false; }
char *files_editor(void) { return NULL; }

static void draw_content(enum WinId id, int w, int h) {
  ++calls[id];
  if (id == WIN_BROWSER) browser_draw(w, h);
  else if (id == WIN_CONTENT) app_view_draw(w, h);
  else {
    assert(id == WIN_MONITOR || id == WIN_SETTINGS);
    rect(4, 6, w - 8, 19, ACCENT);
  }
}

static void scene(const char *name, enum WinId subject, bool visible, unsigned frames) {
  uint64_t total = 0;
  if (measure) frames = 200;
  memset(calls, 0, sizeof calls);
  for (unsigned i = 0; i < frames; ++i) {
    occlusion_begin(panel, W, H);
    uint64_t start = nanos();
    windows_draw(draw_content);
    total += nanos() - start;
  }
  assert(calls[subject] == ((visible || before) ? frames : 0));
  occlusion_finish(resolved);
  if (dump) {
    assert(fwrite(resolved, sizeof resolved, 1, stdout) == 1);
  } else if (compare) {
    assert(fread(reference, sizeof reference, 1, stdin) == 1);
    for (size_t i = 0; i < W * H; ++i) {
      if (resolved[i] != reference[i])
        fprintf(stderr, "%s (%zu,%zu): %08x <> %08x\n", name, i % W, i / W, resolved[i], reference[i]);
      assert(resolved[i] == reference[i]);
    }
  }
  fprintf(stderr, "%s: %u/%u callbacks, %.3f ms/frame edges=%016llx\n",
          name, calls[subject], frames, total / (double)frames / 1000000.,
          (unsigned long long)occlusion_edges_hash());
}
static void title_press(enum WinId id, int from_right) {
  const struct Window *p = window_get(id);
  assert(windows_press(p->x + p->w - from_right, p->y + 15, NULL));
}
static void move_by(enum WinId id, int dx, int dy) {
  const struct Window *p = window_get(id);
  int x = p->x + 24, y = p->y + 16;
  assert(windows_press(x, y, NULL));
  assert(windows_move(x + dx, y + dy, true) && windows_move(x + dx, y + dy, false));
}

static void check_window_resize(void) {
  for (int vertical = -1; vertical <= 1; vertical++) {
    for (int horizontal = -1; horizontal <= 1; horizontal++) {
      if (!horizontal && !vertical) continue;
      window_open(WIN_FILES);
      const struct Window *p = window_get(WIN_FILES);
      struct Window initial = *p;
      int x = p->x + (horizontal < 0 ? 3 : horizontal > 0 ? p->w-3 : p->w/2);
      int y = p->y + (vertical < 0 ? 3 : vertical > 0 ? p->h-3 : p->h/2);
      assert(windows_press(x,y,NULL));
      assert(window_resizing(WIN_FILES) && !window_resizing(WIN_BROWSER));
      assert(windows_move(x-horizontal*47,y-vertical*29,true));
      assert(p->x == initial.x+(horizontal < 0 ? 47 : 0));
      assert(p->y == initial.y+(vertical < 0 ? 29 : 0));
      assert(p->w == initial.w-(horizontal ? 47 : 0));
      assert(p->h == initial.h-(vertical ? 29 : 0));
      assert(windows_move(x-horizontal*W,y-vertical*H,false));
      assert(!window_resizing(WIN_FILES));
      assert(p->w == (horizontal ? p->min_w : initial.w));
      assert(p->h == (vertical ? p->min_h : initial.h));
      assert(!windows_move(x,y,false));
      struct Window resized = *p;
      title_press(WIN_FILES,100);
      assert(p->placement == WINDOW_MAXIMIZED);
      title_press(WIN_FILES,100);
      assert(p->placement == WINDOW_FLOATING && p->x == resized.x && p->y == resized.y &&
             p->w == resized.w && p->h == resized.h);
      window_close(WIN_FILES);
    }
  }
}

static void check_browser_damage(void) {
  const struct Region updates[] = {{0, 0, 1, 1}, {13, 51, 5, 6}, {42, 68, 100, 32},
                                   {W / 2, H / 2, 7, 16}, {W - 11, H - 21, 11, 21}};
  for (unsigned mode = 0; mode < 2; mode++) {
    width = mode ? W / 2 : W;
    height = mode ? H / 2 : H;
    occlusion_begin(panel, W, H);
    windows_draw(draw_content);
    occlusion_finish(reference);
    struct DamageRegions source = {0};
    for (unsigned i = 0; i < sizeof updates / sizeof *updates; i++) {
      struct Region a = updates[i];
      a.x = a.x * width / W;
      a.y = a.y * height / H;
      if (a.w > width - a.x) a.w = width - a.x;
      if (a.h > height - a.y) a.h = height - a.y;
      for (unsigned y = a.y; y < a.y + a.h; y++)
        for (unsigned x = a.x; x < a.x + a.w; x++)
          chrome_frame[(size_t)y * width + x] ^= 0xa63fff;
      graphics_add_region(&source, a);
    }
    assert(linux_refresh_browser_frame(chrome_frame, width, height, &source));
    occlusion_finish(resolved);
    struct DamageRegions damage = occlusion_take_retained_damage();
    assert(damage.count >= 2);
    for (unsigned y = 0; y < H; y++)
      for (unsigned x = 0; x < W; x++)
        if (resolved[(size_t)y * W + x] != reference[(size_t)y * W + x]) {
          bool covered = false;
          for (unsigned i = 0; i < damage.count; i++) {
            struct Region r = damage.areas[i];
            covered |= x >= r.x && x - r.x < r.w && y >= r.y && y - r.y < r.h;
          }
          assert(covered);
        }
    uint64_t edges = occlusion_edges_hash();
    occlusion_begin(panel, W, H);
    windows_draw(draw_content);
    occlusion_finish(reference);
    assert(memcmp(resolved, reference, sizeof reference) == 0 && edges == occlusion_edges_hash());
    assert(!linux_refresh_browser_frame(chrome_frame, width + 1, height, &source));
    linux_protect_retained_regions();
    assert(!linux_refresh_browser_frame(chrome_frame, width, height, &source));
    title_press(WIN_BROWSER, 100);
  }
  width = W;
  height = H;
  for (unsigned i = 0; i < W * H; ++i) chrome_frame[i] = i * 87 + 0x123456;
}

int main(int argc, char **argv) {
  before = argc == 2 && !strcmp(argv[1], "--before");
  dump = before || (argc == 2 && !strcmp(argv[1], "--dump"));
  compare = argc == 2 && !strcmp(argv[1], "--compare");
  measure = argc == 2 && !strcmp(argv[1], "--measure");
  assert(argc == 1 || dump || compare || measure);
  check_retained_layer(panel, W, H);
  windows_size(W, H - LINUX_STATUS_HEIGHT);
  check_window_resize();
  for (unsigned i = 0; i < W * H; ++i) {
    chrome_frame[i] = i * 87 + 0x123456;
    web_frame[i] = i * 131 + 0x876543;
  }
  pixels = chrome_frame;
  width = W; height = H; first_content = true;
  window_open(WIN_BROWSER);
  check_browser_layer(panel,W,H);
  first_content = false;
  scene("Chrome loading", WIN_BROWSER, true, 1);
  failed = true;
  scene("Chrome failure", WIN_BROWSER, true, 1);
  failed = false;
  first_content = true;
  closing = true;
  scene("Chrome closing", WIN_BROWSER, true, 1);
  closing = false;
  scene("Chrome exposed", WIN_BROWSER, true, 1);
  check_browser_damage();
  window_open(WIN_SETTINGS);
  move_by(WIN_SETTINGS, 142, 65);
  scene("Chrome four visible regions", WIN_BROWSER, true, 1);
  const struct DamageRegions covered = {.count = 1, .areas = {{20, 30, 1, 1}}};
  assert(!linux_refresh_browser_frame(chrome_frame, width, height, &covered));
  window_close(WIN_SETTINGS);
  window_open(WIN_MONITOR);
  scene("Chrome covered", WIN_BROWSER, false, FRAMES);
  move_by(WIN_MONITOR, 2, 0);
  scene("Chrome near rounded corner", WIN_BROWSER, true, 1);
  move_by(WIN_MONITOR, 30, 0);
  scene("Chrome partially covered", WIN_BROWSER, true, 1);
  for (unsigned i = 0; i < W * H; ++i) chrome_frame[i] ^= 0x55ff33;
  title_press(WIN_MONITOR, 60);
  scene("Chrome latest frame after uncover", WIN_BROWSER, true, 1);
  title_press(WIN_BROWSER, 60);

  app_view_message('o', "WebView");
  app_view_message('b', "test");
  web_waiting = true;
  scene("WebView loading", WIN_CONTENT, true, 1);
  web_broken = true;
  scene("WebView failure", WIN_CONTENT, true, 1);
  web_broken = web_waiting = false;
  scene("WebView exposed", WIN_CONTENT, true, 1);
  window_open(WIN_SETTINGS);
  move_by(WIN_SETTINGS, 142, 65);
  scene("WebView four visible regions", WIN_CONTENT, true, 1);
  window_close(WIN_SETTINGS);
  window_open(WIN_BROWSER);
  move_by(WIN_BROWSER, 120, 0);
  scene("Chrome over WebView", WIN_CONTENT, true, 1);
  title_press(WIN_BROWSER, 60);
  window_open(WIN_MONITOR);
  move_by(WIN_MONITOR, -32, 0);
  scene("WebView covered", WIN_CONTENT, false, FRAMES);
  title_press(WIN_MONITOR, 100);
  window_open(WIN_CONTENT);
  title_press(WIN_CONTENT, 100);
  window_open(WIN_MONITOR);
  scene("WebView resized under cover", WIN_CONTENT, false, 1);
  const struct Window *app = window_get(WIN_CONTENT);
  unsigned view_w = app->w - 4, view_h = app->h - 40;
  assert(resize_count == 1 && web_size(requested_w, requested_h));
  if (web_size(view_w, view_h)) {
    assert(requested_w == view_w && requested_h == view_h);
  } else {
    assert(requested_w <= view_w && requested_h <= view_h);
    assert(llabs((long long)requested_w * view_h - (long long)requested_h * view_w) <=
           (long long)view_w + view_h);
  }
  for (unsigned i = 0; i < W * H; ++i) web_frame[i] ^= 0xaa4422;
  web_w = requested_w; web_h = requested_h;
  scene("WebView new buffer under cover", WIN_CONTENT, false, 1);
  title_press(WIN_MONITOR, 60);
  scene("WebView latest frame after uncover", WIN_CONTENT, true, 1);
  web_w /= 2;
  web_h /= 2;
  scene("WebView scaled frame", WIN_CONTENT, true, 1);
  window_open(WIN_SETTINGS);
  scene("WebView scaled frame under window", WIN_CONTENT, true, 1);
  window_close(WIN_SETTINGS);

  app_view_message('o', "3D");
  app_view_message('v', "0 0 0 ffffff\n1 0 0 ff0000\n0 1 1 00ff00\n");
  window_open(WIN_MONITOR);
  scene("3D covered", WIN_CONTENT, true, 1);
  assert(scene_count == 1);
  if (compare) assert(getchar() == EOF && !ferror(stdin));
  return 0;
}
