#define _GNU_SOURCE
#include "app-view.h"
#include "control-text.h"
#include "collection.h"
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
static bool is_web, shift, next_game, game_enabled, next_board_files, board_files;
enum AppEditor { APP_EDITOR_NONE, APP_EDITOR_TEXT, APP_EDITOR_IMAGE, APP_EDITOR_MAIL, APP_EDITOR_CALENDAR,
                 APP_EDITOR_WEATHER, APP_EDITOR_COPY, APP_EDITOR_REGEX, APP_EDITOR_SPATIAL, APP_EDITOR_TABLE, APP_EDITOR_SPREADSHEET, APP_EDITOR_OFFICE,
                 APP_EDITOR_OFFICE_SUITE, APP_EDITOR_SLIDES };
static enum AppEditor next_editor, active_editor;
static bool document_closing, mail_settings, next_mail_settings, skip_view;
static bool editor_drag;
static unsigned drag_x, drag_y;
void app_view_release_pointer(void) {
  if (!editor_drag) return;
  editor_drag=false;
  webview_editor_pointer(WEB_EDITOR_POINTER_UP,drag_x,drag_y);
}
static char *pending_view;
static char pending_kind;
static bool close_requested, pending_close_sent;
static uint64_t close_sent_at;
enum CloseChoice { CLOSE_CANCEL, CLOSE_RETRY, CLOSE_FORCE, CLOSE_CHOICES };
static bool close_dialog;
static enum CloseChoice close_choice;

static void dismiss_close_dialog(void) {
  if (!close_dialog) return;
  close_dialog = false;
  desktop_invalidate();
}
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
  if (document_open.editor == APP_EDITOR_TABLE || document_open.editor == APP_EDITOR_TEXT) text_editor_open(document_open.path);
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
               editor == APP_EDITOR_TABLE ? "table-open" :
               editor == APP_EDITOR_SPREADSHEET ? "spreadsheet-open" :
               editor == APP_EDITOR_SLIDES ? "slides-open" :
               editor == APP_EDITOR_OFFICE ? "office-open" : "open");
  }
  return true;
}
static bool open_editor_file(const char *path,enum AppEditor editor) { return launch_editor(path,editor,NULL); }
bool app_view_open_document(const char *path) { return open_editor_file(path,APP_EDITOR_TEXT); }
bool app_view_open_table(const char *path) {
  const char *ext = strrchr(path,'.');
  return ext && (!strcasecmp(ext,".csv") || !strcasecmp(ext,".tsv") || !strcasecmp(ext,".json")) &&
         open_editor_file(path,APP_EDITOR_TABLE);
}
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
const char *app_view_title(void) { return title; }
/* 文件仍在讀寫時保留關閉意圖，交由原編輯器詢問未儲存的變更。 */
static void request_editor_close(void) {
  if (pending_close_sent || app_document_busy() || !webview_editor_supported() ||
      screen_guard_active() || power_waiting() || window_focus() != WIN_CONTENT) return;
  pending_close_sent = true;
  close_sent_at = hal.millis();
  webview_editor_check_close();
}
void app_view_poll(void) {
  bool locked = screen_guard_active() || power_waiting();
  if (locked && mail_open.staged) skip_view = true;
  if (locked || (mail_open.waiting && hal.millis()-mail_open.started >= 30000) ||
      (mail_open.draft && !mail_open.staged && active_editor == APP_EDITOR_MAIL && webview_failed()))
    clear_mail_open();
  bool visible = is_web && window_content_visible(WIN_CONTENT);
  if (locked || !visible || window_focus()!=WIN_CONTENT) app_view_release_pointer();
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
  if (webview_failed() || locked || app_document_busy()) dismiss_close_dialog();
  if (pending_view || close_requested) request_editor_close();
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
    /* 只接受本視窗已要求的關閉回覆，切換焦點不應遺失這筆回覆。 */
    bool cancelled = pending_close_sent && !strcmp(request,"stay");
    bool accepted = pending_close_sent && !strcmp(request,"close");
    if (cancelled || accepted) {
      pending_close_sent = false;
      dismiss_close_dialog();
    }
    bool in_background = window_focus() != WIN_CONTENT;
    if (board_files) {
      /* 棋譜只能經選檔器開啟或另存文字副本，不能直接覆寫來源。 */
      if (!locked && !in_background && !pending_view && !app_document_busy() &&
          (!strcmp(request,"open") || (!strncmp(request,"copy\ntxt\n",9) && strlen(request+9)<=24576)))
        app_document_request(editor_id,request);
      else webview_editor_reply(editor_id,"E\tunavailable");
    } else if (!active_editor || (in_background && !cancelled && !(accepted && !pending_view)) ||
        (accepted && (locked || app_document_busy()))) {
      if (document_open.notified && (selected || skipped))
        document_open = (struct DocumentOpen){0};
      if (mail_open.notified && !strcmp(request,"mail-draft")) clear_mail_open();
      webview_editor_reply(editor_id,"E\tunavailable");
    } else if (active_editor == APP_EDITOR_REGEX && !strncmp(request,"regex\n",6)) {
      if (!locked && !pending_view) app_document_regex_request(editor_id,request+6);
      else webview_editor_reply(editor_id,"E\tunavailable");
    } else if (active_editor == APP_EDITOR_COPY || active_editor == APP_EDITOR_REGEX) {
      if (!locked && !pending_view && !app_document_busy() && !strncmp(request,"clip\n",5))
        app_document_request(editor_id,request);
      else webview_editor_reply(editor_id,"E\tunavailable");
    } else if (selected || skipped) {
      if (document_open.notified && document_open.editor == active_editor) {
        if (selected && active_editor == APP_EDITOR_SPREADSHEET)
          app_document_spreadsheet_open_path(editor_id,document_open.path);
        else if (selected && office_editor(active_editor)) {
          if (document_open.command) app_document_office_request(editor_id,document_open.command);
          else app_document_office_open_path(editor_id,document_open.path);
        }
        else if (selected) app_document_open_path(editor_id,document_open.path,
            active_editor == APP_EDITOR_IMAGE ? DOCUMENT_IMAGE :
            active_editor == APP_EDITOR_TABLE ? DOCUMENT_TABLE : DOCUMENT_TEXT);
        else webview_editor_reply(editor_id,"C");
        document_open = (struct DocumentOpen){0};
      } else webview_editor_reply(editor_id,"C");
    } else if (!strcmp(request,"mail-draft") && active_editor == APP_EDITOR_MAIL) {
      if (!locked && mail_open.draft && mail_open.notified) {
        webview_editor_reply(editor_id,mail_open.draft);
        clear_mail_open();
      } else webview_editor_reply(editor_id,locked ? "E\tunavailable" : "C");
    } else if (!strcmp(request,"stay")) {
      close_requested = false;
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
    else if (active_editor == APP_EDITOR_CALENDAR && !strncmp(request,"clip\n",5)) {
      if (locked || pending_view) webview_editor_reply(editor_id,"E\tunavailable");
      else app_document_request(editor_id,request);
    }
    else if (active_editor == APP_EDITOR_CALENDAR || active_editor == APP_EDITOR_WEATHER)
      app_document_daily_request(editor_id,request,active_editor == APP_EDITOR_WEATHER);
    else if (active_editor == APP_EDITOR_MAIL) app_document_mail_request(editor_id,request);
    else if (active_editor == APP_EDITOR_TABLE) {
      if (locked || pending_view || app_document_busy()) webview_editor_reply(editor_id,"E\tunavailable");
      else if (!strcmp(request,"open")) app_document_request(editor_id,"table-open");
      else if (!strcmp(request,"query-open")) app_document_request(editor_id,"query-open");
      else if (!strncmp(request,"clip\n",5) || !strncmp(request,"table-copy\n",11))
        app_document_request(editor_id,request);
      else webview_editor_reply(editor_id,"E\tinvalid");
    }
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
  close_dialog = close_requested = pending_close_sent = false;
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
  is_web = shift = game_enabled = board_files = false;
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
  app_view_release_pointer();
  if (!active_editor || active_editor == APP_EDITOR_WEATHER || active_editor == APP_EDITOR_COPY || active_editor == APP_EDITOR_REGEX || active_editor == APP_EDITOR_OFFICE_SUITE || document_closing || !webview_editor_supported()) return true;
  unsigned w, h;
  if (!webview_pixels(&w,&h) && !webview_dma_extent(&w,&h)) return true;
  close_requested = true;
  /* 逾時可能是使用者還在決定是否存檔，只有再次要求關閉才顯示原生選項。 */
  if (pending_close_sent && hal.millis() - close_sent_at >= 3000 &&
      !app_document_busy() && !power_waiting() && !screen_guard_active()) {
    close_choice = CLOSE_CANCEL;
    close_dialog = true;
    desktop_invalidate();
    return false;
  }
  request_editor_close();
  return false;
}
void app_view_message(char kind, const char *text) {
  if (kind == 'o') {
    snprintf(next_title, sizeof next_title, "%s", text);
    next_layout_id[0] = 0;
    script[0] = 0;
    next_game = next_board_files = false;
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
    if (!strcmp(text,"board-record")) { next_board_files = next_game; return; }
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
                         !strcmp(text,"regex") ? APP_EDITOR_REGEX :
                         !strcmp(text,"copy-only") ? APP_EDITOR_COPY :
                         !strcmp(text,"table") ? APP_EDITOR_TABLE :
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
  if (active_editor && active_editor != APP_EDITOR_WEATHER && active_editor != APP_EDITOR_COPY && active_editor != APP_EDITOR_REGEX && active_editor != APP_EDITOR_OFFICE_SUITE && webview_editor_supported()) {
    char *pending = strdup(text);
    if (!pending) return;
    free(pending_view);
    pending_view = pending;
    pending_kind = kind;
    window_open(WIN_CONTENT);
    request_editor_close();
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
    board_files = next_game && next_board_files;
    active_editor = next_editor;
    mail_settings = next_mail_settings;
    unsigned fw, fh;
    webview_extent(win->w - 4, win->h - 40, &fw, &fh);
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
    webview_extent(w, h, &fw, &fh);
    if (linux_host_fullscreen_supported() && window_resizing(WIN_CONTENT))
      webview_resize_after_frame(fw, fh);
    else
      webview_resize(fw, fh);
  }
  return true;
}
static struct ControlRect close_card(int w,int h) {
  int width = w < 500 ? w-12 : 488;
  int height = h < 160 ? h-8 : 152;
  return (struct ControlRect){(w-width)/2,(h-height)/2,width,height};
}
static struct ControlRect close_button(struct ControlRect card,enum CloseChoice choice) {
  struct ControlRect bar = {card.x+8,card.y+card.h-48,card.w-16,36};
  struct ControlRect r = control_segment(bar,choice,CLOSE_CHOICES);
  r.x += 3;
  r.w -= 6;
  return r;
}
static void draw_close_dialog(int w,int h) {
  static const unsigned labels[] = {T_cancel_action,T_notification_retry,T_proc_signal_kill};
  struct ControlRect card = close_card(w,h);
  rect(0,0,w,h,BG);
  if (card.w < 100 || card.h < 96) return;
  control_card(card.x,card.y,card.w,card.h);
  control_fit_caption((struct ControlRect){card.x+12,card.y+6,card.w-24,32},title,INK,19,true);
  struct ControlRect hint = {card.x+12,card.y+38,card.w-24,card.h-88};
  if (text_width_pixels(tr(T_proc_signal_warning),14) > hint.w && hint.h >= 40)
    control_hint_lines(hint,tr(T_proc_signal_warning),true);
  else control_fit_caption(hint,tr(T_proc_signal_warning),DIM,16,true);
  for (enum CloseChoice i=CLOSE_CANCEL;i<CLOSE_CHOICES;++i) {
    struct ControlRect r = close_button(card,i);
    control_face(r.x,r.y,r.w,r.h,i==close_choice);
    control_fit_caption(r,tr(labels[i]),i==close_choice ? ON_ACCENT : INK,15,true);
  }
}
static void choose_close(enum CloseChoice choice) {
  dismiss_close_dialog();
  if (choice == CLOSE_CANCEL || app_document_busy() || screen_guard_active() ||
      power_waiting() || window_focus() != WIN_CONTENT) return;
  if (choice == CLOSE_RETRY) {
    pending_close_sent = false;
    request_editor_close();
  } else if (choice == CLOSE_FORCE) {
    document_closing = true;
    window_close(WIN_CONTENT);
    document_closing = false;
  }
}
void app_view_draw(int w, int h) {
  if (w <= 0 || h <= 0)
    return;
  if (close_dialog) { draw_close_dialog(w,h); return; }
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
  if (close_dialog) {
    struct ControlRect card = close_card(w,h);
    if (card.w >= 100 && card.h >= 96)
      for (enum CloseChoice i=CLOSE_CANCEL;i<CLOSE_CHOICES;++i)
        if (control_contains(close_button(card,i),x,y)) { choose_close(i); break; }
    return;
  }
  if (is_web) {
    unsigned fw, fh;
    if (webview_failed() || (!webview_pixels(&fw, &fh) && !webview_dma_extent(&fw,&fh)))
      return;
    /* 即使仍顯示上一幀，也先讓客體套用目前視窗的尺寸，再送對應座標。 */
    webview_extent(w, h, &fw, &fh);
    webview_resize(fw, fh);
    if ((active_editor || linux_host_fullscreen_supported()) && webview_editor_supported()) {
      editor_drag = true;
      drag_x=(unsigned)x*fw/w;
      drag_y=(unsigned)y*fh/h;
      webview_editor_pointer(WEB_EDITOR_POINTER_DOWN,drag_x,drag_y);
    } else webview_tap((unsigned)x * fw / w, (unsigned)y * fh / h);
  } else {
    turn = (turn + (x < w / 2 ? 23 : 1)) % 24;
    width = 0;
    desktop_invalidate();
  }
}
void app_view_hover(int x,int y,bool active) {
  if (!is_web || editor_drag || close_dialog) return;
  const struct Window *p = window_get(WIN_CONTENT);
  x -= p->x+2;
  y -= p->y+36;
  int w = p->w-4, h = p->h-40;
  if (!active || x < 0 || y < 0 || x >= w || y >= h) {
    webview_hover(-1,-1);
    return;
  }
  unsigned fw, fh;
  webview_extent(w,h,&fw,&fh);
  webview_hover((unsigned)x*fw/w,(unsigned)y*fh/h);
}
bool app_view_motion(int x,int y,int w,int h,bool down) {
  if (!editor_drag) return false;
  down = down && window_focus() == WIN_CONTENT;
  if (w > 0 && h > 0) {
    unsigned fw, fh;
    webview_extent(w,h,&fw,&fh);
    x = x < 0 ? 0 : x < w ? x : w-1;
    y = y < 0 ? 0 : y < h ? y : h-1;
    drag_x=(unsigned)x*fw/w;
    drag_y=(unsigned)y*fh/h;
    if (down) webview_editor_pointer(WEB_EDITOR_POINTER_MOVE,drag_x,drag_y);
  }
  if (!down || w<=0 || h<=0) app_view_release_pointer();
  return true;
}
void app_view_scroll(int x,int y,int w,int h,int lines) {
  if (close_dialog || (!active_editor && !(is_web && linux_host_fullscreen_supported())) ||
      x < 0 || y < 0 || x >= w || y >= h) return;
  unsigned fw, fh;
  webview_extent(w,h,&fw,&fh);
  for (int i = 0, count = lines < 0 ? -lines : lines; i < count && i < 8; ++i)
    webview_editor_pointer(lines < 0 ? WEB_EDITOR_WHEEL_UP : WEB_EDITOR_WHEEL_DOWN,
                           (unsigned)x*fw/w,(unsigned)y*fh/h);
}
bool app_view_slide_action(const char *action) {
  return active_editor == APP_EDITOR_SLIDES && is_web && window_focus() == WIN_CONTENT &&
         window_content_visible(WIN_CONTENT) && !screen_guard_active() && !power_waiting() &&
         !pending_view && !close_requested && !close_dialog && !document_open.editor &&
         webview_slide_action(action);
}
bool app_view_key(unsigned code, bool down, bool control) {
  if (window_focus() != WIN_CONTENT)
    return false;
  if (close_dialog) {
    if (!down) return true;
    if (code == KEY_ESCAPE) choose_close(CLOSE_CANCEL);
    else if (code == KEY_ENTER || code == KEY_KP_ENTER || code == KEY_SPACE) choose_close(close_choice);
    else if (code == KEY_LEFT || code == KEY_RIGHT || code == KEY_TAB) {
      close_choice = (close_choice + (code == KEY_LEFT ? CLOSE_CHOICES-1 : 1)) % CLOSE_CHOICES;
      desktop_invalidate();
    }
    return true;
  }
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
