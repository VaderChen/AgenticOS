#include "app-view.h"
#include "../kernel/kernel.h"
#include "graphics/client.h"
#include "strings.h"
#include "surface.h"
#include "webview/client.h"
#include "webview/protocol.h"
#include "windows.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static char title[180], next_title[180], script[12001];
static struct Vertex vertices[384];
static unsigned count, width, height;
static uint32_t *scene;
static bool is_web, shift, next_game, game_enabled;
static unsigned turn;
static uint64_t opened;
/* 保留既有 WebView 記憶體上限，讓網頁畫格與點擊共用同一組座標。 */
static void web_extent(unsigned w, unsigned h, unsigned *fw, unsigned *fh) {
  double scale = fmin(1., fmin((double)WEB_MAX_EDGE / w, (double)WEB_MAX_EDGE / h));
  scale = fmin(scale, sqrt((double)WEB_MAX_PIXELS / ((double)w * h)));
  *fw = (unsigned)fmax(1., w * scale);
  *fh = (unsigned)fmax(1., h * scale);
}
const char *app_view_title(void) { return title; }
void app_view_poll(void) {
  bool visible = is_web && window_content_visible(WIN_CONTENT);
  webview_set_visible(!is_web || visible);
  unsigned w = 0, h = 0;
  const uint32_t *previous = visible ? webview_pixels(&w, &h) : NULL;
  bool changed = webview_poll_frame();
  const char *move = webview_game_request();
  if (move && game_enabled && visible && window_focus() == WIN_CONTENT)
    send_frame(APP_GAME_FRAME,move);
  if (!changed || !visible)
    return;
  unsigned next_w, next_h;
  const uint32_t *pixels = webview_pixels(&next_w, &next_h);
  if (w != next_w || h != next_h || !linux_refresh_image_layer(previous, pixels, w * h))
    desktop_invalidate();
}
void app_view_close(void) {
  if (is_web)
    webview_close();
  free(scene);
  scene = NULL;
  count = width = height = turn = 0;
  is_web = shift = game_enabled = false;
}
void app_view_message(char kind, const char *text) {
  if (kind == 'o') {
    snprintf(next_title, sizeof next_title, "%s", text);
    script[0] = 0;
    next_game = false;
    return;
  }
  if (kind == APP_GAME_FRAME) {
    if (!strcmp(text,"+")) next_game = true;
    else if (game_enabled) webview_game_reply(text);
    return;
  }
  if (kind == 'h') {
    snprintf(script, sizeof script, "%s", text);
    return;
  }
  app_view_close();
  snprintf(title, sizeof title, "%s", next_title);
  window_open(WIN_CONTENT);
  opened = hal.millis();
  const struct Window *win = window_get(WIN_CONTENT);
  if (kind == 'b') {
    static const char *locales[] = {"en", "zh-TW", "ja", "ko"};
    is_web = true;
    game_enabled = next_game;
    unsigned fw, fh;
    web_extent(win->w - 4, win->h - 40, &fw, &fh);
    webview_open(text, script, locales[desktop_locale()], fw, fh);
  } else
    while (*text && count < 384) {
      int x, y, z, n = 0;
      unsigned rgb;
      if (sscanf(text, "%d %d %d %x%n", &x, &y, &z, &rgb, &n) != 4 || n <= 0 ||
          text[n] != '\n' || x < -32767 || x > 32767 || y < -32767 ||
          y > 32767 || z < 0 || z > 32767 || rgb > 0xffffff) {
        count = 0;
        break;
      }
      vertices[count++] =
          (struct Vertex){x / 32767.f,
                          y / 32767.f,
                          z / 32767.f,
                          {rgb >> 16, (rgb >> 8) & 255, rgb & 255, 255}};
      text += n + 1;
    }
  desktop_invalidate();
}
bool app_view_prepare_web(int w, int h) {
  if (!is_web)
    return false;
  if (w > 0 && h > 0) {
    unsigned fw, fh;
    web_extent(w, h, &fw, &fh);
    webview_resize(fw, fh);
  }
  return true;
}
void app_view_draw(int w, int h) {
  if (w <= 0 || h <= 0)
    return;
  if (app_view_prepare_web(w, h)) {
    if (webview_failed()) {
      rect(0, 0, w, h, BG);
      label(16, 20, tr(T_web_unavailable), DIM, 1, w - 10);
      return;
    }
    unsigned fw, fh;
    const uint32_t *p = webview_pixels(&fw, &fh);
    if (p) {
      if ((unsigned)w == fw && (unsigned)h == fh)
        linux_image_blit(0, 0, w, h, p, fw, false);
      else
        linux_blit_rgb(0, 0, w, h, p, fw, fh);
    } else {
      rect(0, 0, w, h, BG);
      window_draw_loading(WIN_CONTENT, tr(webview_ready() ? T_wait_first_frame : T_web_loading),
                          opened, w);
    }
    return;
  }
  if (count && (width != (unsigned)w || height != (unsigned)h)) {
    free(scene);
    scene = NULL;
    width = height = 0;
  }
  if (count && !width && graphics_device()) {
    width = w;
    height = h;
    struct Vertex transformed[384];
    float theta = turn * 0.26179939f, c = cosf(theta), s = sinf(theta);
    for (unsigned i = 0; i < count; i++) {
      transformed[i] = vertices[i];
      float z = vertices[i].z - 0.5f;
      transformed[i].x = c * vertices[i].x + s * z;
      transformed[i].z = 0.5f + 0.5f * (-s * vertices[i].x + c * z);
    }
    const uint32_t *p = graphics_scene(w, h, transformed, count);
    if (p) {
      size_t n = (size_t)w * h * 4;
      scene = malloc(n);
      if (scene)
        memcpy(scene, p, n);
    }
    /* 提交也可能讓工作程序離線，同一尺寸仍需在 GPU 恢復後重試。 */
    if (!graphics_device()) width = height = 0;
  }
  if (scene)
    linux_image_blit(0, 0, w, h, scene, w, true);
  else {
    rect(0, 0, w, h, BG);
    if (count && graphics_starting())
      window_draw_loading(WIN_CONTENT, tr(T_wait_first_frame), opened, w);
    else
      label(16, 20, tr(T_graphics_unavailable), DIM, 1, w - 10);
  }
}
void app_view_tap(int x, int y, int w, int h) {
  if (x < 0 || y < 0 || x >= w || y >= h)
    return;
  if (is_web) {
    unsigned fw, fh;
    if (webview_failed() || !webview_pixels(&fw, &fh))
      return;
    /* 即使仍顯示上一幀，也先讓客體套用目前視窗的尺寸，再送對應座標。 */
    web_extent(w, h, &fw, &fh);
    webview_resize(fw, fh);
    webview_tap((unsigned)x * fw / w, (unsigned)y * fh / h);
  } else {
    turn = (turn + (x < w / 2 ? 23 : 1)) % 24;
    width = 0;
    desktop_invalidate();
  }
}
bool app_view_key(unsigned code, bool down, bool control) {
  if (window_focus() != WIN_CONTENT)
    return false;
  if (!is_web || webview_failed()) {
    if (!is_web && down && (code == KEY_LEFT || code == KEY_RIGHT)) {
      turn = (turn + (code == KEY_LEFT ? 23 : 1)) % 24;
      width = 0;
      desktop_invalidate();
    }
    if (down && code == KEY_ESCAPE)
      window_close(WIN_CONTENT);
    return true;
  }
  if (code == KEY_LEFT_SHIFT || code == KEY_RIGHT_SHIFT) {
    shift = down;
    return true;
  }
  static const char plain[] = "\0\0331234567890-=\b\tqwertyuiop[]\n\0asdfghjkl;"
                              "'\x60\0\\zxcvbnm,./\0*\0 ";
  static const char upper[] = "\0\033!@#$%^&*()_+\b\tQWERTYUIOP{}\n\0ASDFGHJKL:"
                              "\x22~\0|ZXCVBNM<>?\0*\0 ";
  unsigned sym = code == KEY_ENTER       ? 0xff0d
                 : code == KEY_TAB       ? 0xff09
                 : code == KEY_ESCAPE    ? 0xff1b
                 : code == KEY_BACKSPACE ? 0xff08
                 : code == KEY_LEFT      ? 0xff51
                 : code == KEY_UP        ? 0xff52
                 : code == KEY_RIGHT     ? 0xff53
                 : code == KEY_DOWN      ? 0xff54
                 : code < sizeof plain - 1
                     ? (unsigned char)(shift ? upper : plain)[code]
                     : 0;
  if (sym)
    webview_key((code + 8) | (control ? WEB_KEY_CONTROL : 0), sym, down);
  return true;
}
