#define _GNU_SOURCE
#include "app-view.h"
#include "wallpaper.h"
#include "app-document.h"
#include "../kernel/kernel.h"
#include "file-picker.h"
#include "files-view.h"
#include "graphics/client.h"
#include "power.h"
#include "strings.h"
#include "surface.h"
#include "text-editor.h"
#include "webview/client.h"
#include "webview/protocol.h"
#include "host-display.h"
#include "windows.h"
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
static char title[180], next_title[180], script[WEB_MAX_SCRIPT + 1];
static char next_layout_id[49];
static struct Vertex vertices[384];
static unsigned count, width, height;
static uint32_t *scene;
static bool is_web, shift, next_game, game_enabled;
enum AppEditor { APP_EDITOR_NONE, APP_EDITOR_TEXT, APP_EDITOR_IMAGE, APP_EDITOR_MAIL, APP_EDITOR_CALENDAR,
                 APP_EDITOR_WEATHER, APP_EDITOR_SPATIAL, APP_EDITOR_SPREADSHEET, APP_EDITOR_OFFICE,
                 APP_EDITOR_OFFICE_SUITE, APP_EDITOR_SLIDES };
static enum AppEditor next_editor, active_editor;
static bool document_closing, mail_settings, next_mail_settings, skip_view;
static bool editor_drag;
static char *pending_view;
static char pending_kind;
static bool pending_close_sent;
static struct DocumentOpen {
  char path[PATH_MAX];
  const char *command;
  enum AppEditor editor;
  bool launching, notified;
} document_open;
static struct {
  unsigned serial, waiting;
  uint64_t started;
  char *draft;
  bool staged, notified;
} mail_open;
static unsigned turn;
static uint64_t opened;
static void close_content(void);
static bool office_editor(enum AppEditor editor) { return editor == APP_EDITOR_OFFICE || editor == APP_EDITOR_SLIDES; }

static void open_native_fallback(void) {
  if (document_open.editor == APP_EDITOR_TEXT) text_editor_open(document_open.path);
  else if (document_open.editor == APP_EDITOR_IMAGE) files_open_image(document_open.path);
  document_open = (struct DocumentOpen){0};
}
static bool launch_editor(const char *path,enum AppEditor editor,const char *command) {
  size_t length = strnlen(path,sizeof document_open.path);
  if ((!command && path[0] != '/') || length >= sizeof document_open.path || document_open.notified ||
      (document_open.editor && document_open.editor != editor)) return false;
  memcpy(document_open.path,path,length+1);
  document_open.command = command;
  document_open.editor = editor;
  if (active_editor == editor) window_open(WIN_CONTENT);
  else if (!document_open.launching) {
    document_open.launching = true;
    send_frame(APP_DOCUMENT_FRAME,editor == APP_EDITOR_IMAGE ? "paint-open" :
               editor == APP_EDITOR_SPREADSHEET ? "spreadsheet-open" :
               editor == APP_EDITOR_SLIDES ? "slides-open" :
               editor == APP_EDITOR_OFFICE ? "office-open" : "open");
  }
  return true;
}
static bool open_editor_file(const char *path,enum AppEditor editor) { return launch_editor(path,editor,NULL); }
bool app_view_open_document(const char *path) { return open_editor_file(path,APP_EDITOR_TEXT); }
bool app_view_open_spreadsheet(const char *path) { return open_editor_file(path,APP_EDITOR_SPREADSHEET); }
bool app_view_open_office(const char *path) {
  const char *ext = strrchr(path,'.');
  if (ext && !strcasecmp(ext,".pptx")) return open_editor_file(path,APP_EDITOR_SLIDES);
  return ext && !strcasecmp(ext,".docx") && open_editor_file(path,APP_EDITOR_OFFICE);
}
bool app_view_open_image(const char *path) { return open_editor_file(path,APP_EDITOR_IMAGE); }
static void office_file_chosen(const char *path,void *unused) {
  (void)unused;
  if (active_editor != APP_EDITOR_OFFICE_SUITE || screen_guard_active() || power_waiting() || pending_view) return;
  const char *ext = strrchr(path,'.');
  if (ext && !strcasecmp(ext,".xlsx")) app_view_open_spreadsheet(path);
  else if (ext && (!strcasecmp(ext,".docx") || !strcasecmp(ext,".pptx"))) app_view_open_office(path);
}
static void office_suite_request(unsigned id,const char *request) {
  if (screen_guard_active() || power_waiting() || pending_view || app_document_busy() ||
      document_open.editor || file_picker_belongs_to(WIN_CONTENT)) {
    webview_editor_reply(id,"E\tunavailable");
  } else if (!strcmp(request,"status") || !strncmp(request,"clip\n",5)) {
    app_document_office_request(id,request);
  } else if (!strcmp(request,"open")) {
    file_picker_open(WIN_CONTENT,".","docx,xlsx,pptx",office_file_chosen,NULL);
    webview_editor_reply(id,"OK");
  } else if (!strcmp(request,"new-xlsx")) {
    send_frame(APP_DOCUMENT_FRAME,"spreadsheet-open");
    webview_editor_reply(id,"OK");
  } else if (!strcmp(request,"new-docx") || !strcmp(request,"new-pptx")) {
    const char *command = request[4] == 'p' ? "new-pptx" : "new-docx";
    const bool launched = launch_editor("",request[4] == 'p' ? APP_EDITOR_SLIDES : APP_EDITOR_OFFICE,command);
    webview_editor_reply(id,launched ? "OK" : "E\tunavailable");
  } else webview_editor_reply(id,"E\tinvalid");
}
bool app_view_open_mail(void) {
  if (screen_guard_active() || power_waiting() || pending_view) return false;
  if (active_editor == APP_EDITOR_MAIL && !webview_failed()) window_open(WIN_CONTENT);
  else send_frame(APP_DOCUMENT_FRAME,"mail-open");
  return true;
}
void app_view_open_mail_settings(void) {
  if (active_editor == APP_EDITOR_MAIL) {
    mail_settings = true;
    window_open(WIN_CONTENT);
  } else send_frame(APP_DOCUMENT_FRAME,"mail-settings");
}
static void clear_mail_open(void) {
  if (mail_open.draft) {
    explicit_bzero(mail_open.draft,strlen(mail_open.draft));
    free(mail_open.draft);
    mail_open.draft = NULL;
  }
  mail_open.waiting = 0;
  mail_open.staged = mail_open.notified = false;
}
bool app_view_open_mailto(const char *uri) {
  if (mail_open.waiting || mail_open.draft || pending_view ||
      screen_guard_active() || power_waiting() || strncasecmp(uri,"mailto:",7)) return false;
  size_t length = strnlen(uri,PATH_MAX);
  if (length == PATH_MAX) return false;
  for (size_t i = 0; i < length; ++i)
    if ((unsigned char)uri[i] < 33 || (unsigned char)uri[i] > 126) return false;
  if (!++mail_open.serial) ++mail_open.serial;
  mail_open.waiting = mail_open.serial;
  mail_open.started = hal.millis();
  char request[PATH_MAX+24];
  snprintf(request,sizeof request,"mailto\t%u\t%s",mail_open.waiting,uri);
  send_frame(APP_DOCUMENT_FRAME,request);
  explicit_bzero(request,strlen(request));
  return true;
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
  bool locked = screen_guard_active() || power_waiting();
  if (locked && mail_open.staged) skip_view = true;
  if (locked || (mail_open.waiting && hal.millis()-mail_open.started >= 30000) ||
      (mail_open.draft && !mail_open.staged && active_editor == APP_EDITOR_MAIL && webview_failed()))
    clear_mail_open();
  bool visible = is_web && window_content_visible(WIN_CONTENT);
  webview_set_visible(!is_web || visible);
  bool webview_dma = visible && window_focus() == WIN_CONTENT && graphics_supports_dma();
  wallpaper_video_yield_dma(webview_dma);
  webview_set_dma_import(webview_dma ?
                         graphics_import_dma : NULL);
  unsigned w = 0, h = 0;
  const uint32_t *previous = visible ? webview_pixels(&w, &h) : NULL;
  unsigned previous_dma_w = 0, previous_dma_h = 0, dma_w = 0, dma_h = 0;
  bool previous_dma = webview_dma_extent(&previous_dma_w,&previous_dma_h);
  if (previous_dma && !graphics_dma_active()) webview_fallback_dma();
  bool changed = webview_poll_frame();
  if (previous_dma && !webview_dma_extent(&dma_w,&dma_h)) graphics_release_dma();
  app_document_poll();
  if (pending_view && !pending_close_sent && !app_document_busy() && webview_editor_supported()) {
    pending_close_sent = true;
    webview_editor_check_close();
  }
  if (document_open.editor && document_open.editor == active_editor && !document_open.launching &&
      !app_document_busy() && window_focus() == WIN_CONTENT) {
    if (webview_failed()) open_native_fallback();
    else if (!document_open.notified) {
      if (webview_editor_notify_open()) document_open.notified = true;
      else if (webview_ready()) open_native_fallback();
    }
  }
  if (!locked && active_editor == APP_EDITOR_MAIL && window_focus() == WIN_CONTENT &&
      !app_document_busy() && !mail_open.staged &&
      (mail_settings || (mail_open.draft && !mail_open.notified))) {
    if (webview_editor_notify_open()) {
      mail_settings = false;
      mail_open.notified = mail_open.draft != NULL;
    } else if (webview_failed() || webview_ready()) {
      clear_mail_open();
      mail_settings = false;
    }
  }
  unsigned editor_id;
  char *request = webview_editor_request(&editor_id);
  if (request) {
    bool selected = !strcmp(request,"selected"), skipped = !strcmp(request,"skip-selected");
    if (!active_editor || window_focus() != WIN_CONTENT) {
      if (document_open.notified && (selected || skipped))
        document_open = (struct DocumentOpen){0};
      if (mail_open.notified && !strcmp(request,"mail-draft")) clear_mail_open();
      webview_editor_reply(editor_id,"E\tunavailable");
    } else if (selected || skipped) {
      if (document_open.notified && document_open.editor == active_editor) {
        if (selected && active_editor == APP_EDITOR_SPREADSHEET)
          app_document_spreadsheet_open_path(editor_id,document_open.path);
        else if (selected && office_editor(active_editor)) {
          if (document_open.command) app_document_office_request(editor_id,document_open.command);
          else app_document_office_open_path(editor_id,document_open.path);
        }
        else if (selected) app_document_open_path(editor_id,document_open.path,active_editor == APP_EDITOR_IMAGE);
        else webview_editor_reply(editor_id,"C");
        document_open = (struct DocumentOpen){0};
      } else webview_editor_reply(editor_id,"C");
    } else if (!strcmp(request,"mail-draft") && active_editor == APP_EDITOR_MAIL) {
      if (!locked && mail_open.draft && mail_open.notified) {
        webview_editor_reply(editor_id,mail_open.draft);
        clear_mail_open();
      } else webview_editor_reply(editor_id,locked ? "E\tunavailable" : "C");
    } else if (!strcmp(request,"stay")) {
      if (pending_view && !document_open.launching && document_open.editor != active_editor)
        document_open = (struct DocumentOpen){0};
      free(pending_view);
      pending_view = NULL;
      if (active_editor != APP_EDITOR_MAIL && mail_open.draft) clear_mail_open();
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
    } else if (!strcmp(request,"office-home") && (office_editor(active_editor) || active_editor == APP_EDITOR_SPREADSHEET)) {
      if (locked || pending_view || app_document_busy()) webview_editor_reply(editor_id,"E\tunavailable");
      else {
        send_frame(APP_DOCUMENT_FRAME,"office-home");
        webview_editor_reply(editor_id,"OK");
      }
    } else if (active_editor == APP_EDITOR_OFFICE_SUITE) office_suite_request(editor_id,request);
    else if (active_editor == APP_EDITOR_IMAGE) app_document_image_request(editor_id,request);
    else if (active_editor == APP_EDITOR_CALENDAR || active_editor == APP_EDITOR_WEATHER)
      app_document_daily_request(editor_id,request,active_editor == APP_EDITOR_WEATHER);
    else if (active_editor == APP_EDITOR_MAIL) app_document_mail_request(editor_id,request);
    else if (active_editor == APP_EDITOR_SPATIAL) app_document_spatial_request(editor_id,request);
    else if (active_editor == APP_EDITOR_SPREADSHEET) app_document_spreadsheet_request(editor_id,request);
    else if (office_editor(active_editor)) {
      if (!strcmp(request,"open")) app_document_office_request(editor_id,active_editor == APP_EDITOR_SLIDES ? "open-pptx" : "open-docx");
      else app_document_office_request(editor_id,request);
    }
    else app_document_request(editor_id,request);
    explicit_bzero(request,strlen(request));
    free(request);
  }
  const char *move = webview_game_request();
  if (move && game_enabled && visible && window_focus() == WIN_CONTENT)
    send_frame(APP_GAME_FRAME,move);
  if (!changed || !visible)
    return;
  if (webview_dma_extent(&dma_w,&dma_h)) {
    if (previous_dma_w != dma_w || previous_dma_h != dma_h || !linux_refresh_dma_layer(dma_w*dma_h)) {
      linux_image_detach(previous);
      desktop_invalidate();
    }
    return;
  }
  unsigned next_w, next_h;
  const uint32_t *pixels = webview_pixels(&next_w, &next_h);
  struct WebPixelSpan changed_pixels = webview_frame_damage();
  if (w != next_w || h != next_h || !linux_refresh_image_layer_range(
        previous, pixels, w * h, changed_pixels.start, changed_pixels.count)) {
    if (previous != pixels) linux_image_detach(previous);
    desktop_invalidate();
  }
}
static void close_content(void) {
  app_document_reset();
  free(pending_view);
  pending_view = NULL;
  pending_close_sent = false;
  if (is_web) {
    unsigned w, h;
    linux_image_detach(webview_pixels(&w,&h));
    webview_close();
    graphics_release_dma();
  }
  linux_image_detach(scene);
  free(scene);
  scene = NULL;
  count = width = height = turn = 0;
  is_web = shift = game_enabled = false;
  active_editor = APP_EDITOR_NONE;
  mail_settings = false;
  editor_drag = false;
}
void app_view_close(void) {
  document_open = (struct DocumentOpen){0};
  clear_mail_open();
  close_content();
}
bool app_view_can_close(void) {
  if (!active_editor || active_editor == APP_EDITOR_WEATHER || document_closing || !webview_editor_supported()) return true;
  unsigned w, h;
  if (!webview_pixels(&w,&h) && !webview_dma_extent(&w,&h)) return true;
  if (!app_document_busy()) webview_editor_check_close();
  return false;
}
void app_view_message(char kind, const char *text) {
  if (kind == 'o') {
    snprintf(next_title, sizeof next_title, "%s", text);
    next_layout_id[0] = 0;
    script[0] = 0;
    next_game = false;
    next_mail_settings = false;
    skip_view = false;
    next_editor = APP_EDITOR_NONE;
    return;
  }
  if (kind == APP_GAME_FRAME) {
    if (!strcmp(text,"+")) next_game = true;
    else if (game_enabled) webview_game_reply(text);
    return;
  }
  if (kind == APP_DOCUMENT_FRAME) {
    if (!strncmp(text,"window\t",7)) {
      size_t length = strlen(text+7);
      if (length < sizeof next_layout_id) memcpy(next_layout_id,text+7,length+1);
      return;
    }
    if (!strcmp(text,"!")) {
      if (document_open.launching) open_native_fallback();
      return;
    }
    if (!strncmp(text,"mail-draft\t",11)) {
      unsigned request;
      int read = 0;
      const bool valid = sscanf(text+11,"%u%n",&request,&read) == 1 &&
                         request && request == mail_open.waiting;
      const char *payload = text+11+read;
      if (valid) mail_open.waiting = 0;
      if (valid && *payload == '\t' && !screen_guard_active() && !power_waiting())
        mail_open.draft = strdup(payload+1);
      skip_view = !valid || !mail_open.draft;
      if (!skip_view) {
        next_editor = APP_EDITOR_MAIL;
        mail_open.staged = true;
      }
      return;
    }
    if (!strcmp(text,"mail-settings")) {
      next_mail_settings = true;
      next_editor = APP_EDITOR_MAIL;
    } else next_editor = !strcmp(text,"+") ? APP_EDITOR_TEXT : !strcmp(text,"paint") ? APP_EDITOR_IMAGE :
                         !strcmp(text,"mail") ? APP_EDITOR_MAIL : !strcmp(text,"calendar") ? APP_EDITOR_CALENDAR :
                         !strcmp(text,"weather") ? APP_EDITOR_WEATHER :
                         !strcmp(text,"spatial-audio") ? APP_EDITOR_SPATIAL :
                         !strcmp(text,"spreadsheet") ? APP_EDITOR_SPREADSHEET :
                         !strcmp(text,"office-suite") ? APP_EDITOR_OFFICE_SUITE :
                         !strcmp(text,"slides") ? APP_EDITOR_SLIDES :
                         !strcmp(text,"office") ? APP_EDITOR_OFFICE : APP_EDITOR_NONE;
    return;
  }
  if (kind == 'h') {
    if (skip_view) return;
    snprintf(script, sizeof script, "%s", text);
    return;
  }
  if (kind == 'b' && skip_view) return;
  if (kind == 'b' && document_open.editor == next_editor) document_open.launching = false;
  if (kind == 'b' && next_editor && next_editor == active_editor && !webview_failed()) {
    if (next_editor == APP_EDITOR_MAIL) mail_open.staged = false;
    mail_settings |= next_mail_settings;
    window_open(WIN_CONTENT);
    return;
  }
  if (kind == 'b' && office_editor(next_editor) && !document_open.editor) {
    document_open.editor = next_editor;
    document_open.command = next_editor == APP_EDITOR_SLIDES ? "new-pptx" : "new-docx";
  }
  if (active_editor && active_editor != APP_EDITOR_WEATHER && webview_editor_supported()) {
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
  if (kind != 'b' || next_editor != APP_EDITOR_MAIL) clear_mail_open();
  else mail_open.staged = false;
  snprintf(title, sizeof title, "%s", next_title);
  window_open_content(next_layout_id);
  opened = hal.millis();
  const struct Window *win = window_get(WIN_CONTENT);
  if (kind == 'b') {
    static const char *locales[] = {"en", "zh-TW", "ja", "ko"};
    is_web = true;
    game_enabled = next_game;
    active_editor = next_editor;
    mail_settings = next_mail_settings;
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
    if (linux_host_fullscreen_supported() && window_resizing(WIN_CONTENT))
      webview_resize_after_frame(fw, fh);
    else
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
    if (webview_dma_extent(&fw,&fh)) {
      if (!linux_image_blit_dma(0,0,w,h,fw,fh)) webview_fallback_dma();
      return;
    }
    const uint32_t *p = webview_pixels(&fw, &fh);
    if (p) {
      if (window_focus() == WIN_CONTENT)
        linux_image_blit_scaled(0, 0, w, h, p, fw, fh);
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
    linux_image_detach(scene);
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
    linux_image_blit(0, 0, w, h, scene, w, true, window_focus() == WIN_CONTENT);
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
    if (webview_failed() || (!webview_pixels(&fw, &fh) && !webview_dma_extent(&fw,&fh)))
      return;
    /* 即使仍顯示上一幀，也先讓客體套用目前視窗的尺寸，再送對應座標。 */
    web_extent(w, h, &fw, &fh);
    webview_resize(fw, fh);
    if ((active_editor || linux_host_fullscreen_supported()) && webview_editor_supported()) {
      editor_drag = true;
      webview_editor_pointer(WEB_EDITOR_POINTER_DOWN,(unsigned)x*fw/w,(unsigned)y*fh/h);
    } else webview_tap((unsigned)x * fw / w, (unsigned)y * fh / h);
  } else {
    turn = (turn + (x < w / 2 ? 23 : 1)) % 24;
    width = 0;
    desktop_invalidate();
  }
}
void app_view_hover(int x,int y,bool active) {
  if (!is_web || editor_drag) return;
  const struct Window *p = window_get(WIN_CONTENT);
  x -= p->x+2;
  y -= p->y+36;
  int w = p->w-4, h = p->h-40;
  if (!active || x < 0 || y < 0 || x >= w || y >= h) {
    webview_hover(-1,-1);
    return;
  }
  unsigned fw, fh;
  web_extent(w,h,&fw,&fh);
  webview_hover((unsigned)x*fw/w,(unsigned)y*fh/h);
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
  if ((!active_editor && !(is_web && linux_host_fullscreen_supported())) ||
      x < 0 || y < 0 || x >= w || y >= h) return;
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
  unsigned sym = (code == KEY_ENTER || code == KEY_KP_ENTER) ? 0xff0d
                 : code == KEY_TAB       ? 0xff09
                 : code == KEY_ESCAPE    ? 0xff1b
                 : code == KEY_BACKSPACE ? 0xff08
                 : code == KEY_DELETE    ? 0xffff
                 : code >= KEY_F1 && code <= KEY_F10 ? 0xffbe + (code - KEY_F1)
                 : code == KEY_F11       ? 0xffc8
                 : code == KEY_F12       ? 0xffc9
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
                     : (unsigned char)keypad_character(code);
  if (sym)
    webview_key((code + 8) | (control ? WEB_KEY_CONTROL : 0) | (shift ? WEB_KEY_SHIFT : 0), sym, down);
  return true;
}
void app_view_clear_shift(void) { shift = false; }
