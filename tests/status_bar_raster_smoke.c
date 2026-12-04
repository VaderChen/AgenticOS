/* 比對實際狀態列的預乘像素、軟體合成與 2× 反鋸齒資料，並檢查帶有列尾填補的面板。 */
#undef NDEBUG
#include "../kernel/desktop.c"
#include "../linux/shell-menu.h"
#include "../linux/bluetooth-view.h"
#include "../linux/keyboard.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

enum { MAX_BAR = 1920, PAD = 19, BAR_TEST_ROWS = LINUX_STATUS_HEIGHT + 8 };
static uint32_t framebuffer[(MAX_BAR + PAD) * 600];
static uint32_t background[MAX_BAR * 8];
static struct StatusPixel { uint32_t raw, resolved, quadrants[4]; } result[MAX_BAR * LINUX_STATUS_HEIGHT];
static struct StatusPixel previous[MAX_BAR * LINUX_STATUS_HEIGHT];
static unsigned state;
static Display screen;
bool plan_active(void) { return state == 1; }
bool keyboard_visible(void) { return false; }
enum BluetoothIndicator bluetooth_indicator(void) { return state ? BT_CONNECTED : BT_OFF; }
void linux_status_draw(int w) {
  shell_draw_bar(w, state ? "23:59" : "06:02", state != 0, state ? 3 : -1,
                 state ? 79 : 14, state ? 68 : 0);
}

static void prepare(unsigned w, unsigned stride, bool bgr) {
  width = w;
  height = 572;
  screen = (Display){.pixels = framebuffer, .width = w, .stride = stride, .height = 600, .rgb = bgr};
  display = &screen;
  windows_size(w, height);
  window_open(state ? WIN_POWER : WIN_SETTINGS);
  canvas = desktop_pixels = framebuffer + LINUX_STATUS_HEIGHT * stride;
  tile_columns = (w + EDGE_TILE - 1) / EDGE_TILE;
  tile_slots = tile_columns * ((screen.height + EDGE_TILE - 1) / EDGE_TILE);
  free(tile_index);
  tile_index = calloc(tile_slots, sizeof *tile_index);
  assert(tile_index);
  for (size_t i = 0; i < (size_t)stride * BAR_TEST_ROWS; ++i) framebuffer[i] = 0x16c0ffee;
  for (unsigned y = 0; y < 8; ++y) {
    for (unsigned x = 0; x < w; ++x) {
      unsigned i = y * w + x;
      background[i] = (i * 137) & 0xffffff;
      desktop_pixels[y * stride + x] = (x % 3 ? 0xfe000000u | i : (i * 23417) & 0xffffff);
    }
  }
  layer = background;
  layer_count = 8 * w;
  layer_rgba = state;
  canvas_viewport(0, 0, 0, 0, 0, 0);
}

static void snapshot(void) {
  uint32_t *saved = canvas;
  begin_edges();
  draw_status_bar();
  assert(!drawing_bar && canvas == saved);
  for (unsigned y = 0; y < LINUX_STATUS_HEIGHT; ++y) {
    for (int x = 0; x < width; ++x) {
      struct StatusPixel *p = result + (size_t)y * width + x;
      p->raw = display->pixels[(size_t)y * display->stride + x];
      p->resolved = linux_display_pixel(x, y);
      memset(p->quadrants, 0, sizeof p->quadrants);
      uint32_t *slot = edge_slot(x, y, false);
      const struct EdgePixel *edge = linux_edge_at(x, y);
      assert(edge == (slot && *slot && linux_edge_visible(*slot - 1) ? edges + *slot - 1 : NULL));
      if (edge) {
        memcpy(p->quadrants, edge->quad, sizeof p->quadrants);
        uint32_t resolved[4];
        linux_edge_colors(edge, resolved);
        for (unsigned q = 0; q < 4; ++q)
          assert(resolved[q] == linux_resolve_pixel(x, y, edge->quad[q]));
      }
    }
    for (unsigned x = (unsigned)width; x < display->stride; ++x)
      assert(display->pixels[y * display->stride + x] == 0x16c0ffee);
  }
}

static void check_language_icons(unsigned w, bool bgr) {
  /* 右側固定有九個狀態項目及時鐘，語言位於它們的左側。 */
  unsigned left = w - 64 - 10 * 40;
  struct StatusPixel icons[UI_LANGUAGE_COUNT][LINUX_STATUS_HEIGHT][40];
  unsigned saved_voice = voice_lang;
  voice_lang = 0;
  for (lang = 0; lang < UI_LANGUAGE_COUNT; ++lang) {
    prepare(w, w + PAD, bgr);
    snapshot();
    for (unsigned y = 0; y < LINUX_STATUS_HEIGHT; ++y) {
      const struct StatusPixel *row = result + y * w;
      memcpy(icons[lang][y], row + left, sizeof icons[lang][y]);
      if (lang) {
        const struct StatusPixel *before = previous + y * w;
        assert(!memcmp(row, before, left * sizeof *row));
        assert(!memcmp(row + left + 40, before + left + 40,
                       (w - left - 40) * sizeof *row));
      }
    }
    if (!lang) memcpy(previous, result, w * LINUX_STATUS_HEIGHT * sizeof *result);
    for (unsigned i = 0; i < lang; ++i)
      assert(memcmp(icons[i], icons[lang], sizeof icons[lang]));
  }
  lang = 0;
  voice_lang = saved_voice;
}

int main(int argc, char **argv) {
  bool export = argc == 2 && !strcmp(argv[1], "--capture");
  assert(argc == 1 || export);
  const unsigned widths[] = {800, 960, 1280, 1920};
  for (size_t i = 0; i < sizeof widths / sizeof widths[0]; ++i) {
    unsigned w = widths[i];
    size_t bytes = (size_t)w * LINUX_STATUS_HEIGHT * sizeof *result;
    for (state = 0; state < 2; ++state) {
      for (int bgr = 0; bgr <= 1; ++bgr) {
        prepare(w, w, bgr);
        snapshot();
        assert(result[100].raw == (bgr ? 0xa81c150fu : 0xa80f151cu));
        if (export) {
          assert(fwrite(result, bytes, 1, stdout) == 1);
          continue;
        }
        memcpy(previous, result, bytes);
        prepare(w, w + PAD, bgr);
        snapshot();
        assert(!memcmp(result, previous, bytes));
        check_language_icons(w, bgr);
      }
    }
  }
  if (!export) puts("四種寬度、兩種色序與兩種狀態的半透明畫素、反鋸齒、列尾及四種語言圖示均通過。");
}
