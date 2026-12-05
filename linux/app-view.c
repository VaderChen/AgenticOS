#define _GNU_SOURCE
#include "app-view.h"
#include "app-document.h"
#include "../kernel/kernel.h"
#include "graphics/client.h"
#include "strings.h"
#include "surface.h"
#include "text-editor.h"
#include "webview/client.h"
#include "webview/protocol.h"
#include "windows.h"
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static char title[180], next_title[180], script[12001];
static struct Vertex vertices[384];
static unsigned count, width, height;
static uint32_t *scene;
static bool is_web, shift, next_game, game_enabled;
enum AppEditor { APP_EDITOR_NONE, APP_EDITOR_TEXT, APP_EDITOR_IMAGE, APP_EDITOR_MAIL };
static enum AppEditor next_editor, active_editor;
static bool document_closing, mail_settings;
static bool editor_drag;
static char *pending_view;
static char pending_kind;
static bool pending_close_sent;
static struct DocumentOpen {
  char path[PATH_MAX];
  bool launching, notified;
} document_open;
static unsigned turn;
static uint64_t opened;
static void close_content(void);

static void open_native_document(void) {
  if (*document_open.path) text_editor_open(document_open.path);
  document_open = (struct DocumentOpen){0};
}
bool app_view_open_document(const char *path) {
  size_t length = strnlen(path,sizeof document_open.path);
  if (path[0] != '/' || length >= sizeof document_open.path || document_open.notified) return false;
  memcpy(document_open.path,path,length+1);
  if (active_editor == APP_EDITOR_TEXT) window_open(WIN_CONTENT);
  else if (!document_open.launching) {
    document_open.launching = true;
    send_frame(APP_DOCUMENT_FRAME,"open");
  }
  return true;
}
void app_view_open_mail_settings(void) {
  mail_settings = true;
  if (active_editor == APP_EDITOR_MAIL) window_open(WIN_CONTENT);
  else send_frame(APP_DOCUMENT_FRAME,"mail-settings");
}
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
  app_document_poll();
  if (pending_view && !pending_close_sent && !app_document_busy() && webview_editor_supported()) {
    pending_close_sent = true;
    webview_editor_check_close();
  }
  if (active_editor == APP_EDITOR_TEXT && *document_open.path && !document_open.launching &&
      !document_open.notified && !app_document_busy() && window_focus() == WIN_CONTENT) {
    if (webview_editor_notify_open()) document_open.notified = true;
    else if (webview_ready() || webview_failed()) open_native_document();
  }
  if (mail_settings && active_editor == APP_EDITOR_MAIL && window_focus() == WIN_CONTENT &&
      webview_editor_notify_open()) mail_settings = false;
  unsigned editor_id;
  char *request = webview_editor_request(&editor_id);
  if (request) {
    if (!active_editor || window_focus() != WIN_CONTENT) {
      if (document_open.notified &&
          (!strcmp(request,"selected") || !strcmp(request,"skip-selected")))
        document_open = (struct DocumentOpen){0};
      webview_editor_reply(editor_id,"E\tunavailable");
    } else if (active_editor == APP_EDITOR_TEXT &&
               (!strcmp(request,"selected") || !strcmp(request,"skip-selected"))) {
      if (document_open.notified && !strcmp(request,"selected"))
        app_document_open_path(editor_id,document_open.path);
      else webview_editor_reply(editor_id,"C");
      document_open = (struct DocumentOpen){0};
    } else if (!strcmp(request,"stay")) {
      free(pending_view);
      pending_view = NULL;
      webview_editor_reply(editor_id,"OK");
    } else if (!strcmp(request,"close") && !app_document_busy()) {
      char *pending = pending_view;
      char kind = pending_kind;
      pending_view = NULL;
      document_closing = true;
      if (pending) {
        close_content();
        app_view_message(kind,pending);
        free(pending);
      } else window_close(WIN_CONTENT);
      document_closing = false;
    } else if (active_editor == APP_EDITOR_IMAGE) app_document_image_request(editor_id,request);
    else if (active_editor == APP_EDITOR_MAIL) app_document_mail_request(editor_id,request);
    else app_document_request(editor_id,request);
    explicit_bzero(request,strlen(request));
    free(request);
  }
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
static void close_content(void) {
  app_document_reset();
  free(pending_view);
  pending_view = NULL;
  pending_close_sent = false;
  if (is_web)
    webview_close();
  free(scene);
  scene = NULL;
  count = width = height = turn = 0;
  is_web = shift = game_enabled = false;
  active_editor = APP_EDITOR_NONE;
  editor_drag = false;
}
void app_view_close(void) {
  document_open = (struct DocumentOpen){0};
  close_content();
}
bool app_view_can_close(void) {
  if (!active_editor || document_closing || !webview_editor_supported()) return true;
  unsigned w, h;
  if (!webview_pixels(&w,&h)) return true;
  if (!app_document_busy()) webview_editor_check_close();
  return false;
}
void app_view_message(char kind, const char *text) {
  if (kind == 'o') {
    snprintf(next_title, sizeof next_title, "%s", text);
    script[0] = 0;
    next_game = false;
    next_editor = APP_EDITOR_NONE;
    return;
  }
  if (kind == APP_GAME_FRAME) {
    if (!strcmp(text,"+")) next_game = true;
    else if (game_enabled) webview_game_reply(text);
    return;
  }
  if (kind == APP_DOCUMENT_FRAME) {
    if (!strcmp(text,"!")) {
      if (document_open.launching) open_native_document();
      return;
    }
    if (!strcmp(text,"mail-settings")) {
      mail_settings = true;
      next_editor = APP_EDITOR_MAIL;
    } else next_editor = !strcmp(text,"+") ? APP_EDITOR_TEXT : !strcmp(text,"paint") ? APP_EDITOR_IMAGE :
                         !strcmp(text,"mail") ? APP_EDITOR_MAIL : APP_EDITOR_NONE;
    return;
  }
  if (kind == 'h') {
    snprintf(script, sizeof script, "%s", text);
    return;
  }
  if (kind == 'b' && next_editor == APP_EDITOR_TEXT) document_open.launching = false;
  if (kind == 'b' && next_editor && next_editor == active_editor) {
    window_open(WIN_CONTENT);
    return;
  }
  if (active_editor && webview_editor_supported()) {
    char *pending = strdup(text);
    if (!pending) return;
    free(pending_view);
    pending_view = pending;
    pending_kind = kind;
    pending_close_sent = !app_document_busy();
    window_open(WIN_CONTENT);
    if (pending_close_sent) webview_editor_check_close();
    return;
  }
  close_content();
  snprintf(title, sizeof title, "%s", next_title);
  window_open(WIN_CONTENT);
  opened = hal.millis();
  const struct Window *win = window_get(WIN_CONTENT);
  if (kind == 'b') {
    static const char *locales[] = {"en", "zh-TW", "ja", "ko"};
    is_web = true;
    game_enabled = next_game;
    active_editor = next_editor;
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
    if (active_editor && webview_editor_supported()) {
      editor_drag = true;
      webview_editor_pointer(WEB_EDITOR_POINTER_DOWN,(unsigned)x*fw/w,(unsigned)y*fh/h);
    } else webview_tap((unsigned)x * fw / w, (unsigned)y * fh / h);
  } else {
    turn = (turn + (x < w / 2 ? 23 : 1)) % 24;
    width = 0;
    desktop_invalidate();
  }
}
bool app_view_motion(int x,int y,int w,int h,bool down) {
  if (!editor_drag) return false;
  editor_drag = down && window_focus() == WIN_CONTENT;
  if (w > 0 && h > 0) {
    unsigned fw, fh;
    web_extent(w,h,&fw,&fh);
    x = x < 0 ? 0 : x < w ? x : w-1;
    y = y < 0 ? 0 : y < h ? y : h-1;
    webview_editor_pointer(editor_drag ? WEB_EDITOR_POINTER_MOVE : WEB_EDITOR_POINTER_UP,
                           (unsigned)x*fw/w,(unsigned)y*fh/h);
  }
  return true;
}
void app_view_scroll(int x,int y,int w,int h,int lines) {
  if (!active_editor || x < 0 || y < 0 || x >= w || y >= h) return;
  unsigned fw, fh;
  web_extent(w,h,&fw,&fh);
  for (int i = 0, count = lines < 0 ? -lines : lines; i < count && i < 8; ++i)
    webview_editor_pointer(lines < 0 ? WEB_EDITOR_WHEEL_UP : WEB_EDITOR_WHEEL_DOWN,
                           (unsigned)x*fw/w,(unsigned)y*fh/h);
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
                 : code == KEY_DELETE    ? 0xffff
                 : code == KEY_HOME      ? 0xff50
                 : code == KEY_END       ? 0xff57
                 : code == KEY_PAGEUP    ? 0xff55
                 : code == KEY_PAGEDOWN  ? 0xff56
                 : code == KEY_LEFT      ? 0xff51
                 : code == KEY_UP        ? 0xff52
                 : code == KEY_RIGHT     ? 0xff53
                 : code == KEY_DOWN      ? 0xff54
                 : code < sizeof plain - 1
                     ? (unsigned char)(shift ? upper : plain)[code]
                     : 0;
  if (sym)
    webview_key((code + 8) | (control ? WEB_KEY_CONTROL : 0) | (shift ? WEB_KEY_SHIFT : 0), sym, down);
  return true;
}
