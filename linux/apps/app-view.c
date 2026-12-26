#define _GNU_SOURCE
#include "app-view.h"
#include "../display/display-info.h"
#include "../input/navigation-keys.h"
#include "../ui/control-text.h"
#include "../ui/collection.h"
#include "../wallpaper/wallpaper.h"
#include "app-document.h"
#include "../../kernel/kernel.h"
#include "../files/file-picker.h"
#include "../files/files-view.h"
#include "../graphics/client.h"
#include "../graphics/damage.h"
#include "../shell/power.h"
#include "strings.h"
#include "../ui/surface.h"
#include "text-editor.h"
#include "../webview/client.h"
#include "../webview/protocol.h"
#include "../display/host-display.h"
#include "../shell/windows.h"
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
enum AppEditor { APP_EDITOR_NONE, APP_EDITOR_TEXT, APP_EDITOR_IMAGE, APP_EDITOR_MAIL, APP_EDITOR_CALENDAR, APP_EDITOR_CONTACTS, APP_EDITOR_TASKS, APP_EDITOR_INVENTORY, APP_EDITOR_LENDING, APP_EDITOR_MATTER, APP_EDITOR_HABITS, APP_EDITOR_OCCASIONS, APP_EDITOR_SHOPPING, APP_EDITOR_PACKING, APP_EDITOR_DAYBOOK,
                 APP_EDITOR_WEATHER, APP_EDITOR_COPY, APP_EDITOR_LOG, APP_EDITOR_FRAME, APP_EDITOR_WORKFLOWS, APP_EDITOR_ANALYSIS, APP_EDITOR_REGEX, APP_EDITOR_ARCHIVE, APP_EDITOR_UART, APP_EDITOR_REA, APP_EDITOR_SPATIAL, APP_EDITOR_TABLE, APP_EDITOR_SPREADSHEET, APP_EDITOR_OFFICE,
                 APP_EDITOR_OFFICE_SUITE, APP_EDITOR_SLIDES };
// 只允許本機資料頁面傳送 JSON 和複製請求。未知的編輯器不能回落到其他資料來源。
static enum DailyPage workspace_page(enum AppEditor editor) {
  switch (editor) {
  case APP_EDITOR_CONTACTS: return DAILY_CONTACTS;
  case APP_EDITOR_TASKS: return DAILY_TASKS;
  case APP_EDITOR_INVENTORY: return DAILY_INVENTORY;
  case APP_EDITOR_HABITS: return DAILY_HABITS;
  case APP_EDITOR_SHOPPING: return DAILY_SHOPPING;
  case APP_EDITOR_PACKING: return DAILY_PACKING;
  case APP_EDITOR_OCCASIONS: return DAILY_OCCASIONS;
  case APP_EDITOR_LENDING: return DAILY_LENDING;
  case APP_EDITOR_DAYBOOK: return DAILY_DAYBOOK;
  default: return DAILY_NONE;
  }
}
enum CloseChoice { CLOSE_CANCEL, CLOSE_RETRY, CLOSE_FORCE, CLOSE_CHOICES };
static char next_title[180], next_layout_id[49], *script;
static bool next_game, next_board_files, next_mail_settings, skip_view;
static enum AppEditor next_editor;
static struct {
  unsigned serial, waiting;
  enum WinId owner;
  uint64_t started;
  char *draft;
  bool staged, notified;
} mail_open;
struct DocumentOpen {
  char path[PATH_MAX];
  const char *command;
  enum AppEditor editor;
  bool launching, notified;
};
static unsigned game_serial;
static struct AppView {
  unsigned game_token;
  char title[180], layout_id[49];
  size_t title_base;
  struct Vertex vertices[384];
  unsigned count, width, height, turn;
  uint32_t *scene;
  bool is_web, shift, game_enabled, board_files;
  enum AppEditor active_editor;
  bool document_closing, mail_settings, editor_drag;
  unsigned drag_x, drag_y;
  char *pending_view;
  char pending_kind;
  bool close_requested, pending_close_sent, close_dialog;
  uint64_t close_sent_at, opened;
  enum CloseChoice close_choice;
  struct DocumentOpen document_open;
} views[CONTENT_LIMIT];
static struct AppView *av=views;
enum WinId app_view_owner(void) { return content_window((unsigned)(av-views)); }
void app_view_bind(enum WinId id) {
  if (!window_is_content(id)) return;
  unsigned slot=content_slot(id);
  av=&views[slot];
  webview_bind(slot);
  app_document_bind(slot);
}
const char *app_window_title(enum WinId id) { return views[content_slot(id)].title; }
const char *app_window_id(enum WinId id) { return views[content_slot(id)].layout_id; }
void app_view_release_pointer(void) {
  if (!av->editor_drag) return;
  av->editor_drag=false;
  webview_editor_pointer(WEB_EDITOR_POINTER_UP,av->drag_x,av->drag_y);
}
static void dismiss_close_dialog(void) {
  if (!av->close_dialog) return;
  av->close_dialog = false;
  desktop_invalidate();
}
static void close_content(void);
static enum WinId vacant_window(void) {
  for (unsigned i=0;i<CONTENT_LIMIT;++i) {
    enum WinId id=content_window(i);
    if (!window_get(id)->open && !views[i].document_open.launching) return id;
  }
  return WIN_NONE;
}
static struct AppView *launching_editor(enum AppEditor editor) {
  for (unsigned i=0;i<CONTENT_LIMIT;++i)
    if (views[i].document_open.launching && (!editor || views[i].document_open.editor==editor)) return &views[i];
  return NULL;
}
static bool office_editor(enum AppEditor editor) { return editor == APP_EDITOR_OFFICE || editor == APP_EDITOR_SLIDES; }

static void open_native_fallback(void) {
  if (av->document_open.editor == APP_EDITOR_TABLE || av->document_open.editor == APP_EDITOR_TEXT) text_editor_open(av->document_open.path);
  else if (av->document_open.editor == APP_EDITOR_ARCHIVE) files_open_preview(av->document_open.path);
  else if (av->document_open.editor == APP_EDITOR_IMAGE) files_open_image(av->document_open.path);
  av->document_open = (struct DocumentOpen){0};
}
static bool launch_editor(const char *path,enum AppEditor editor,const char *command) {
  // 檔案管理員的開檔請求保留給新視窗。等待服務回覆時，原視窗仍可完成自己的橋接。
  if (window_get(app_view_owner())->open || *av->layout_id) {
    if (launching_editor(APP_EDITOR_NONE)) return false;
    enum WinId id=vacant_window();
    if (id==WIN_NONE) { set_status("app_window_limit"); return false; }
    size_t n=strnlen(path,PATH_MAX);
    if ((!command && path[0]!='/') || n>=PATH_MAX) return false;
    struct DocumentOpen *target=&views[content_slot(id)].document_open;
    *target=(struct DocumentOpen){.editor=editor,.command=command,.launching=true};
    memcpy(target->path,path,n+1);
    send_frame(APP_DOCUMENT_FRAME,editor==APP_EDITOR_ARCHIVE ? "archive-open" : editor==APP_EDITOR_IMAGE ? "paint-open" :
               editor==APP_EDITOR_TABLE ? "table-open" : editor==APP_EDITOR_SPREADSHEET ? "spreadsheet-open" :
               editor==APP_EDITOR_SLIDES ? "slides-open" : editor==APP_EDITOR_OFFICE ? "office-open" : "open");
    return true;
  }
  size_t length = strnlen(path,sizeof av->document_open.path);
  if ((!command && path[0] != '/') || length >= sizeof av->document_open.path || av->document_open.notified ||
      (av->document_open.editor && av->document_open.editor != editor)) return false;
  memcpy(av->document_open.path,path,length+1);
  av->document_open.command = command;
  av->document_open.editor = editor;
  if (av->active_editor == editor) window_open(app_view_owner());
  else if (!av->document_open.launching) {
    av->document_open.launching = true;
    send_frame(APP_DOCUMENT_FRAME,editor == APP_EDITOR_ARCHIVE ? "archive-open" : editor == APP_EDITOR_IMAGE ? "paint-open" :
               editor == APP_EDITOR_TABLE ? "table-open" :
               editor == APP_EDITOR_SPREADSHEET ? "spreadsheet-open" :
               editor == APP_EDITOR_SLIDES ? "slides-open" :
               editor == APP_EDITOR_OFFICE ? "office-open" : "open");
  }
  return true;
}
static bool open_editor_file(const char *path,enum AppEditor editor) { return launch_editor(path,editor,NULL); }
bool app_view_open_archive(const char *path) { return open_editor_file(path,APP_EDITOR_ARCHIVE); }
bool app_view_open_document(const char *path) { return open_editor_file(path,APP_EDITOR_TEXT); }
bool app_view_open_table(const char *path) {
  const char *ext = strrchr(path,'.');
  return ext && (!strcasecmp(ext,".csv") || !strcasecmp(ext,".tsv") || !strcasecmp(ext,".json") ||
                 !strcasecmp(ext,".jsonl") || !strcasecmp(ext,".ndjson")) &&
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
  if (av->active_editor != APP_EDITOR_OFFICE_SUITE || screen_guard_active() || power_waiting() || av->pending_view) return;
  const char *ext = strrchr(path,'.');
  if (ext && !strcasecmp(ext,".xlsx")) app_view_open_spreadsheet(path);
  else if (ext && (!strcasecmp(ext,".docx") || !strcasecmp(ext,".pptx"))) app_view_open_office(path);
}
static void office_suite_request(unsigned id,const char *request) {
  if (screen_guard_active() || power_waiting() || av->pending_view || app_document_busy() ||
      av->document_open.editor || file_picker_belongs_to(app_view_owner())) {
    webview_editor_reply(id,"E\tunavailable");
  } else if (!strcmp(request,"status") || !strcmp(request,"install-office") || !strncmp(request,"clip\n",5)) {
    app_document_office_request(id,request);
  } else if (!strcmp(request,"open")) {
    file_picker_open(app_view_owner(),".","docx,xlsx,pptx",office_file_chosen,NULL);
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
  if (screen_guard_active() || power_waiting() || av->pending_view) return false;
  if (av->active_editor == APP_EDITOR_MAIL && !webview_failed()) window_open(app_view_owner());
  else send_frame(APP_DOCUMENT_FRAME,"mail-open");
  return true;
}
void app_view_open_mail_settings(void) {
  if (av->active_editor == APP_EDITOR_MAIL) {
    av->mail_settings = true;
    window_open(app_view_owner());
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
  if (mail_open.waiting || mail_open.draft || av->pending_view ||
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
const char *app_view_title(void) { return av->title; }
/* 文件仍在讀寫時保留關閉意圖，交由原編輯器詢問未儲存的變更。 */
static void request_editor_close(void) {
  if (av->pending_close_sent || app_document_busy() || !webview_editor_supported() ||
      screen_guard_active() || power_waiting() || window_focus() != app_view_owner()) return;
  av->pending_close_sent = true;
  av->close_sent_at = hal.millis();
  webview_editor_check_close();
}
void app_view_poll(void) {
  bool locked = screen_guard_active() || power_waiting();
  if (locked && mail_open.staged) skip_view = true;
  if (locked || (mail_open.waiting && hal.millis()-mail_open.started >= 30000) ||
      (mail_open.draft && mail_open.owner==app_view_owner() && !mail_open.staged && av->active_editor == APP_EDITOR_MAIL && webview_failed()))
    clear_mail_open();
  /* 鎖屏時仍處理文件及通道事件，但不要求被遮住的視窗連續送圖。 */
  bool visible = av->is_web && !locked && window_content_visible(app_view_owner());
  if (locked || !visible || window_focus()!=app_view_owner()) {
    app_view_release_pointer();
    av->shift=false;
  }
  webview_set_visible(!av->is_web || visible);
  bool webview_dma = visible && window_focus() == app_view_owner() && graphics_supports_dma();
  if (webview_dma || !window_is_content(window_focus())) wallpaper_video_yield_dma(webview_dma);
  unsigned w = 0, h = 0;
  const uint32_t *previous = webview_peek_pixels(&w, &h);
  /* 最後一張在途畫格可能交換並回收舊畫布，先解除桌面的引用。 */
  if (!visible && previous) linux_image_detach(previous);
  unsigned previous_dma_w = 0, previous_dma_h = 0, dma_w = 0, dma_h = 0;
  bool previous_dma = webview_dma_extent(&previous_dma_w,&previous_dma_h);
  webview_set_dma_import(webview_dma ?
                         graphics_import_dma : NULL);
  if (previous_dma && !graphics_dma_active()) webview_fallback_dma();
  bool changed = webview_poll_frame();
  if (previous_dma && !webview_dma_extent(&dma_w,&dma_h)) graphics_release_dma();
  app_document_poll();
  if (webview_failed() || locked || app_document_busy()) dismiss_close_dialog();
  if (av->pending_view || av->close_requested) request_editor_close();
  if (av->document_open.editor && av->document_open.editor == av->active_editor && !av->document_open.launching &&
      !app_document_busy() && window_focus() == app_view_owner()) {
    if (webview_failed()) open_native_fallback();
    else if (!av->document_open.notified) {
      if (webview_editor_notify_open()) av->document_open.notified = true;
      else if (webview_ready()) open_native_fallback();
    }
  }
  if (!locked && av->active_editor == APP_EDITOR_MAIL && window_focus() == app_view_owner() &&
      !app_document_busy() && !mail_open.staged &&
      (av->mail_settings || (mail_open.draft && mail_open.owner==app_view_owner() && !mail_open.notified))) {
    if (webview_editor_notify_open()) {
      av->mail_settings = false;
      if (mail_open.owner==app_view_owner()) mail_open.notified = mail_open.draft != NULL;
    } else if (webview_failed() || webview_ready()) {
      if(mail_open.owner==app_view_owner()) clear_mail_open();
      av->mail_settings = false;
    }
  }
  unsigned editor_id;
  char *request = webview_editor_request(&editor_id);
  if (request) {
    bool selected = !strcmp(request,"selected"), skipped = !strcmp(request,"skip-selected");
    /* 只接受本視窗已要求的關閉回覆，切換焦點不應遺失這筆回覆。 */
    bool cancelled = av->pending_close_sent && !strcmp(request,"stay");
    bool accepted = av->pending_close_sent && !strcmp(request,"close");
    if (cancelled || accepted) {
      av->pending_close_sent = false;
      dismiss_close_dialog();
    }
    bool in_background = window_focus() != app_view_owner();
    if (av->board_files) {
      /* 棋譜只能經選檔器開啟或另存文字副本，不能直接覆寫來源。 */
      if (!locked && !in_background && !av->pending_view && !app_document_busy() &&
          (!strcmp(request,"open") || (!strncmp(request,"copy\ntxt\n",9) && strlen(request+9)<=24576)))
        app_document_request(editor_id,request);
      else webview_editor_reply(editor_id,"E\tunavailable");
    } else if (!av->active_editor || (in_background && !cancelled && !(accepted && !av->pending_view)) ||
        (accepted && (locked || app_document_busy()))) {
      if (av->document_open.notified && (selected || skipped))
        av->document_open = (struct DocumentOpen){0};
      if (mail_open.owner==app_view_owner() && mail_open.notified && !strcmp(request,"mail-draft")) clear_mail_open();
      webview_editor_reply(editor_id,"E\tunavailable");
    } else if (av->active_editor == APP_EDITOR_UART) {
      if (!locked && !av->pending_view) app_document_uart_request(editor_id,request);
      else webview_editor_reply(editor_id,"E\tunavailable");
    } else if (av->active_editor == APP_EDITOR_REA) {
      if (!locked && !av->pending_view) app_document_rea_request(editor_id,request);
      else webview_editor_reply(editor_id,"E\tunavailable");
    } else if (av->active_editor == APP_EDITOR_REGEX && !strncmp(request,"regex\n",6)) {
      if (!locked && !av->pending_view) app_document_regex_request(editor_id,request+6);
      else webview_editor_reply(editor_id,"E\tunavailable");
    } else if (av->active_editor == APP_EDITOR_LOG &&
               (!strcmp(request,"log-open") || !strcmp(request,"log-refresh") || !strcmp(request,"log-system"))) {
      if (visible && !av->pending_view && !app_document_busy()) app_document_log_request(editor_id,request);
      else webview_editor_reply(editor_id,"E\tunavailable");
    } else if (av->active_editor == APP_EDITOR_ANALYSIS &&
               (!strncmp(request,"table-copy\n",11) ||
                (!strcmp(av->layout_id,"office.table-stack") && !strcmp(request,"table-open")) ||
                (!strcmp(av->layout_id,"development.test-stability") && !strcmp(request,"report-open")))) {
      /* 僅經前景選檔器匯入或另存，報表不得指定來源及目的路徑。 */
      if (visible && !locked && !av->pending_view && !app_document_busy())
        app_document_request(editor_id,request);
      else webview_editor_reply(editor_id,"E\tunavailable");
    } else if (av->active_editor == APP_EDITOR_ANALYSIS &&
               !strcmp(av->layout_id,"utilities.storage-report") && !strcmp(request,"storage-pick")) {
      if (visible && !locked && !av->pending_view && !app_document_busy())
        app_document_storage_request(editor_id);
      else webview_editor_reply(editor_id,"E\tunavailable");
    } else if ((av->active_editor == APP_EDITOR_WORKFLOWS && !strncmp(request,"prompt\n",7)) ||
               (av->active_editor == APP_EDITOR_ANALYSIS && !strncmp(request,"analysis\n",9))) {
      bool analysis = av->active_editor == APP_EDITOR_ANALYSIS;
      if (visible && !locked && !av->pending_view && !app_document_busy())
        app_document_local_request(editor_id,request+(analysis ? 9 : 7),analysis);
      else webview_editor_reply(editor_id,"E\tunavailable");
    } else if (av->active_editor == APP_EDITOR_FRAME && !strcmp(request,"frame-transfer")) {
      if (visible && !av->pending_view && !app_document_busy()) app_document_frame_request(editor_id);
      else webview_editor_reply(editor_id,"E\tunavailable");
    } else if (av->active_editor == APP_EDITOR_FRAME && !strcmp(request,"frame-samples")) {
      /* 與 CLI 共用唯讀快照，只回傳更新率與取樣，不開放其他桌面命令。 */
      char samples[3072];
      if (visible && !av->pending_view && display_sample_line(samples,sizeof samples))
        webview_editor_reply(editor_id,samples);
      else webview_editor_reply(editor_id,"E\tunavailable");
    } else if (av->active_editor == APP_EDITOR_COPY && !strncmp(request,"page\n",5)) {
      /* 受信任工具只能補上本視窗的子頁名稱，保留套件標題與視窗識別碼。 */
      const char *label=request+5;
      size_t n=strlen(label), base=av->title_base;
      bool valid=!locked && !av->pending_view && base && n && base+sizeof(" · ")+n<=sizeof av->title;
      for (size_t i=0;valid && i<n;++i)
        if ((unsigned char)label[i]<32 || label[i]==127) valid=false;
      if (valid && (!av->title[base] || strcmp(av->title+base+sizeof(" · ")-1,label))) {
        memcpy(av->title+base," · ",sizeof(" · ")-1);
        memcpy(av->title+base+sizeof(" · ")-1,label,n+1);
        desktop_invalidate();
      }
      webview_editor_reply(editor_id,valid ? "OK" : "E\tunavailable");
    } else if (av->active_editor == APP_EDITOR_COPY || av->active_editor == APP_EDITOR_LOG || av->active_editor == APP_EDITOR_FRAME || av->active_editor == APP_EDITOR_WORKFLOWS || av->active_editor == APP_EDITOR_ANALYSIS || av->active_editor == APP_EDITOR_REGEX) {
      if (!locked && !av->pending_view && !app_document_busy() && !strncmp(request,"clip\n",5))
        app_document_request(editor_id,request);
      else webview_editor_reply(editor_id,"E\tunavailable");
    } else if (selected || skipped) {
      if (av->document_open.notified && av->document_open.editor == av->active_editor) {
        if (selected && av->active_editor == APP_EDITOR_ARCHIVE)
          app_document_archive_request(editor_id,request,av->document_open.path);
        else if (selected && av->active_editor == APP_EDITOR_SPREADSHEET)
          app_document_spreadsheet_open_path(editor_id,av->document_open.path);
        else if (selected && office_editor(av->active_editor)) {
          if (av->document_open.command) app_document_office_request(editor_id,av->document_open.command);
          else app_document_office_open_path(editor_id,av->document_open.path);
        }
        else if (selected) app_document_open_path(editor_id,av->document_open.path,
            av->active_editor == APP_EDITOR_IMAGE ? DOCUMENT_IMAGE :
            av->active_editor == APP_EDITOR_TABLE ? DOCUMENT_TABLE : DOCUMENT_TEXT);
        else webview_editor_reply(editor_id,"C");
        av->document_open = (struct DocumentOpen){0};
      } else webview_editor_reply(editor_id,"C");
    } else if (!strcmp(request,"mail-draft") && av->active_editor == APP_EDITOR_MAIL) {
      if (!locked && mail_open.owner==app_view_owner() && mail_open.draft && mail_open.notified) {
        webview_editor_reply(editor_id,mail_open.draft);
        clear_mail_open();
      } else webview_editor_reply(editor_id,locked ? "E\tunavailable" : "C");
    } else if (!strcmp(request,"stay")) {
      av->close_requested = false;
      if (av->pending_view && !av->document_open.launching && av->document_open.editor != av->active_editor)
        av->document_open = (struct DocumentOpen){0};
      free(av->pending_view);
      av->pending_view = NULL;
      if (mail_open.owner==app_view_owner() && av->active_editor != APP_EDITOR_MAIL && mail_open.draft) clear_mail_open();
      webview_editor_reply(editor_id,"OK");
    } else if (!strcmp(request,"close") && !app_document_busy()) {
      char *pending = av->pending_view;
      char kind = av->pending_kind;
      av->pending_view = NULL;
      av->document_closing = true;
      if (pending) {
        close_content();
        app_view_message(kind,pending);
        free(pending);
      } else window_close(app_view_owner());
      av->document_closing = false;
    } else if (!strcmp(request,"office-home") && (office_editor(av->active_editor) || av->active_editor == APP_EDITOR_SPREADSHEET)) {
      if (locked || av->pending_view || app_document_busy()) webview_editor_reply(editor_id,"E\tunavailable");
      else {
        send_frame(APP_DOCUMENT_FRAME,"office-home");
        webview_editor_reply(editor_id,"OK");
      }
    } else if (av->active_editor == APP_EDITOR_OFFICE_SUITE) office_suite_request(editor_id,request);
    else if (av->active_editor == APP_EDITOR_ARCHIVE) app_document_archive_request(editor_id,request,NULL);
    else if (av->active_editor == APP_EDITOR_IMAGE) app_document_image_request(editor_id,request);
    else if (av->active_editor == APP_EDITOR_MATTER) {
      if (locked || av->pending_view || app_document_busy()) webview_editor_reply(editor_id,"E\tunavailable");
      // Mac App 留存實際要求，只有目前的內建視窗能通過桌面授權。
      else if (!strcmp(request,"matter-authorize")) webview_editor_reply(editor_id,"matter-ready");
      else if (!strncmp(request,"matter\n{",8) && strlen(request)<=1031)
        app_document_daily_request(editor_id,request+7,DAILY_MATTER);
      else webview_editor_reply(editor_id,"E\tinvalid");
    }
    else if (workspace_page(av->active_editor) != DAILY_NONE) {
      if (locked || av->pending_view || app_document_busy()) webview_editor_reply(editor_id,"E\tunavailable");
      else if (!strncmp(request,"clip\n",5)) app_document_request(editor_id,request);
      else if (av->active_editor == APP_EDITOR_DAYBOOK &&
               (!strcmp(request,"daily-calendar") || !strcmp(request,"daily-tasks") ||
                !strcmp(request,"daily-inventory") || !strcmp(request,"daily-occasions") || !strcmp(request,"daily-habits") || !strcmp(request,"daily-lending"))) {
        send_frame(APP_DOCUMENT_FRAME,request);
        webview_editor_reply(editor_id,"OK");
      }
      else if (av->active_editor == APP_EDITOR_CONTACTS && !strncmp(request,"mailto:",7))
        webview_editor_reply(editor_id,app_view_open_mailto(request) ? "OK" : "E\tunavailable");
      else if (*request=='{') {
        app_document_daily_request(editor_id,request,workspace_page(av->active_editor));
      }
      else webview_editor_reply(editor_id,"E\tinvalid");
    }
    else if (av->active_editor == APP_EDITOR_CALENDAR && !strncmp(request,"clip\n",5)) {
      if (locked || av->pending_view) webview_editor_reply(editor_id,"E\tunavailable");
      else app_document_request(editor_id,request);
    }
    else if (av->active_editor == APP_EDITOR_CALENDAR || av->active_editor == APP_EDITOR_WEATHER)
      app_document_daily_request(editor_id,request,av->active_editor == APP_EDITOR_WEATHER ? DAILY_WEATHER : DAILY_CALENDAR);
    else if (av->active_editor == APP_EDITOR_MAIL) app_document_mail_request(editor_id,request);
    else if (av->active_editor == APP_EDITOR_TABLE) {
      if (locked || av->pending_view || app_document_busy()) webview_editor_reply(editor_id,"E\tunavailable");
      else if (!strcmp(request,"open")) app_document_request(editor_id,"table-open");
      else if (!strcmp(request,"query-open")) app_document_request(editor_id,"query-open");
      else if (!strncmp(request,"clip\n",5) || !strncmp(request,"table-copy\n",11))
        app_document_request(editor_id,request);
      else webview_editor_reply(editor_id,"E\tinvalid");
    }
    else if (av->active_editor == APP_EDITOR_SPATIAL) app_document_spatial_request(editor_id,request);
    else if (av->active_editor == APP_EDITOR_SPREADSHEET) app_document_spreadsheet_request(editor_id,request);
    else if (office_editor(av->active_editor)) {
      if (!strcmp(request,"open")) app_document_office_request(editor_id,av->active_editor == APP_EDITOR_SLIDES ? "open-pptx" : "open-docx");
      else app_document_office_request(editor_id,request);
    }
    else app_document_request(editor_id,request);
    explicit_bzero(request,strlen(request));
    free(request);
  }
  const char *move = webview_game_request();
  if (move && av->game_enabled && visible && window_focus() == app_view_owner()) {
    if (*av->layout_id) {
      char tagged[WEB_GAME_LIMIT+80];
      snprintf(tagged,sizeof tagged,"@%u\t%s\t%s",av->game_token,av->layout_id,move);
      send_frame(APP_GAME_FRAME,tagged);
    } else send_frame(APP_GAME_FRAME,move);
  } else if (move && av->game_enabled) {
    /* 切換視窗時不啟動背景推論，立即讓棋盤採用已算好的本機走法。 */
    size_t digits = strspn(move,"0123456789");
    if (digits && digits <= 10 && move[digits] == '|') {
      char reply[16];
      snprintf(reply,sizeof reply,"%.*s|-2",(int)digits,move);
      webview_game_reply(reply);
    }
  }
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
  struct LayerPatch patches[GFX_LAYER_PATCH_LIMIT];
  unsigned n=webview_frame_patches(patches,GFX_LAYER_PATCH_LIMIT);
  if (w != next_w || h != next_h || !linux_refresh_image_patches(
        previous, pixels, w * h, changed_pixels.start, changed_pixels.count,patches,n)) {
    if (previous != pixels) linux_image_detach(previous);
    desktop_invalidate();
  }
}
static void close_content(void) {
  app_document_reset();
  free(av->pending_view);
  av->pending_view = NULL;
  av->close_dialog = av->close_requested = av->pending_close_sent = false;
  if (av->is_web) {
    unsigned w, h;
    linux_image_detach(webview_peek_pixels(&w,&h));
    bool dma=webview_dma_extent(&w,&h);
    webview_close();
    if (dma) graphics_release_dma();
  }
  linux_image_detach(av->scene);
  free(av->scene);
  av->scene = NULL;
  av->count = av->width = av->height = av->turn = 0;
  av->is_web = av->shift = av->game_enabled = av->board_files = false;
  av->active_editor = APP_EDITOR_NONE;
  av->mail_settings = false;
  av->editor_drag = false;
}
void app_view_close(void) {
  av->document_open = (struct DocumentOpen){0};
  if (av->active_editor==APP_EDITOR_MAIL && mail_open.owner==app_view_owner()) clear_mail_open();
  av->layout_id[0]=0;
  close_content();
}
bool app_view_can_close(void) {
  app_view_release_pointer();
  if (!av->active_editor || av->active_editor == APP_EDITOR_WEATHER || av->active_editor == APP_EDITOR_COPY || av->active_editor == APP_EDITOR_LOG || av->active_editor == APP_EDITOR_FRAME || av->active_editor == APP_EDITOR_WORKFLOWS || av->active_editor == APP_EDITOR_ANALYSIS || av->active_editor == APP_EDITOR_REGEX || av->active_editor == APP_EDITOR_REA || av->active_editor == APP_EDITOR_UART || av->active_editor == APP_EDITOR_ARCHIVE || av->active_editor == APP_EDITOR_OFFICE_SUITE || av->document_closing || !webview_editor_supported()) return true;
  unsigned w, h;
  if (!webview_pixels(&w,&h) && !webview_dma_extent(&w,&h)) return true;
  av->close_requested = true;
  /* 逾時可能是使用者還在決定是否存檔，只有再次要求關閉才顯示原生選項。 */
  if (av->pending_close_sent && hal.millis() - av->close_sent_at >= 3000 &&
      !app_document_busy() && !power_waiting() && !screen_guard_active()) {
    av->close_choice = CLOSE_CANCEL;
    av->close_dialog = true;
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
    free(script);
    script = NULL;
    next_game = next_board_files = false;
    next_mail_settings = false;
    skip_view = false;
    next_editor = APP_EDITOR_NONE;
    return;
  }
  if (kind == APP_GAME_FRAME) {
    if (!strcmp(text,"+")) next_game = true;
    else if (*text=='@') {
      unsigned token;
      int offset=0;
      if (sscanf(text,"@%u%n",&token,&offset)!=1 || !token || text[offset]!='\t') return;
      enum WinId saved=app_view_owner();
      for (unsigned i=0;i<CONTENT_LIMIT;i++) {
        if (views[i].game_enabled && views[i].game_token==token) {
          app_view_bind(content_window(i));
          webview_game_reply(text+offset+1);
          app_view_bind(saved);
          break;
        }
      }
    } else if (av->game_enabled) webview_game_reply(text);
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
      struct AppView *target=launching_editor(APP_EDITOR_NONE);
      if (target) { app_view_bind(content_window((unsigned)(target-views))); open_native_fallback(); }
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
                         !strcmp(text,"daybook") ? APP_EDITOR_DAYBOOK :
                         !strcmp(text,"matter") ? APP_EDITOR_MATTER :
                         !strcmp(text,"occasions") ? APP_EDITOR_OCCASIONS :
                         !strcmp(text,"shopping") ? APP_EDITOR_SHOPPING :
                         !strcmp(text,"packing") ? APP_EDITOR_PACKING :
                         !strcmp(text,"habits") ? APP_EDITOR_HABITS :
                         !strcmp(text,"lending") ? APP_EDITOR_LENDING :
                         !strcmp(text,"inventory") ? APP_EDITOR_INVENTORY :
                         !strcmp(text,"tasks") ? APP_EDITOR_TASKS :
                         !strcmp(text,"contacts") ? APP_EDITOR_CONTACTS :
                         !strcmp(text,"weather") ? APP_EDITOR_WEATHER :
                         !strcmp(text,"spatial-audio") ? APP_EDITOR_SPATIAL :
                         !strcmp(text,"archive") ? APP_EDITOR_ARCHIVE :
                         !strcmp(text,"uart") ? APP_EDITOR_UART :
                         !strcmp(text,"rea") ? APP_EDITOR_REA :
                         !strcmp(text,"regex") ? APP_EDITOR_REGEX :
                         !strcmp(text,"log-viewer") ? APP_EDITOR_LOG :
                         !strcmp(text,"analysis") ? APP_EDITOR_ANALYSIS :
                         !strcmp(text,"agent-workflows") ? APP_EDITOR_WORKFLOWS :
                         !strcmp(text,"frame-report") ? APP_EDITOR_FRAME :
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
    free(script);
    script = strdup(text);
    if (!script) skip_view = true;
    return;
  }
  if (kind == 'b' && skip_view) return;
  if ((*next_layout_id || window_get(app_view_owner())->open) && (kind=='b' || kind=='v')) {
    struct AppView *target=next_editor ? launching_editor(next_editor) : NULL;
    enum WinId id=target ? content_window((unsigned)(target-views)) : vacant_window();
    if (id==WIN_NONE) {
      free(script);
      script=NULL;
      if(mail_open.staged) clear_mail_open();
      set_status("app_window_limit");
      desktop_invalidate();
      return;
    }
    app_view_bind(id);
  }
  if (kind=='b' && mail_open.staged) mail_open.owner=app_view_owner();
  if (kind == 'b' && av->document_open.editor == next_editor) av->document_open.launching = false;
  if (kind == 'b' && next_editor && next_editor == av->active_editor && !webview_failed()) {
    free(script);
    script = NULL;
    if (next_editor == APP_EDITOR_MAIL) mail_open.staged = false;
    av->mail_settings |= next_mail_settings;
    window_open(app_view_owner());
    return;
  }
  if (kind == 'b' && office_editor(next_editor) && !av->document_open.editor) {
    av->document_open.editor = next_editor;
    av->document_open.command = next_editor == APP_EDITOR_SLIDES ? "new-pptx" : "new-docx";
  }
  if (av->active_editor && av->active_editor != APP_EDITOR_WEATHER && av->active_editor != APP_EDITOR_COPY && av->active_editor != APP_EDITOR_LOG && av->active_editor != APP_EDITOR_FRAME && av->active_editor != APP_EDITOR_WORKFLOWS && av->active_editor != APP_EDITOR_ANALYSIS && av->active_editor != APP_EDITOR_REGEX && av->active_editor != APP_EDITOR_REA && av->active_editor != APP_EDITOR_UART && av->active_editor != APP_EDITOR_ARCHIVE && av->active_editor != APP_EDITOR_OFFICE_SUITE && webview_editor_supported()) {
    char *pending = strdup(text);
    if (!pending) return;
    free(av->pending_view);
    av->pending_view = pending;
    av->pending_kind = kind;
    window_open(app_view_owner());
    request_editor_close();
    return;
  }
  close_content();
  if (kind=='b' && next_editor==APP_EDITOR_MAIL) mail_open.staged=false;
  snprintf(av->title, sizeof av->title, "%s", next_title);
  av->title_base=strlen(av->title);
  strcpy(av->layout_id,next_layout_id);
  window_open_content(next_layout_id);
  av->opened = hal.millis();
  const struct Window *win = window_get(app_view_owner());
  if (kind == 'b') {
    static const char *locales[] = {"en", "zh-TW", "ja", "ko"};
    av->is_web = true;
    av->game_enabled = next_game;
    if (!++game_serial) ++game_serial;
    av->game_token=game_serial;
    av->board_files = next_game && next_board_files;
    av->active_editor = next_editor;
    av->mail_settings = next_mail_settings;
    unsigned fw, fh;
    webview_extent(win->w - 4, win->h - 40, &fw, &fh);
    webview_open(text, script ? script : "", locales[desktop_locale()], fw, fh);
    free(script);
    script = NULL;
  } else
    while (*text && av->count < 384) {
      int x, y, z, n = 0;
      unsigned rgb;
      if (sscanf(text, "%d %d %d %x%n", &x, &y, &z, &rgb, &n) != 4 || n <= 0 ||
          text[n] != '\n' || x < -32767 || x > 32767 || y < -32767 ||
          y > 32767 || z < 0 || z > 32767 || rgb > 0xffffff) {
        av->count = 0;
        break;
      }
      av->vertices[av->count++] =
          (struct Vertex){x / 32767.f,
                          y / 32767.f,
                          z / 32767.f,
                          {rgb >> 16, (rgb >> 8) & 255, rgb & 255, 255}};
      text += n + 1;
    }
  desktop_invalidate();
}
bool app_view_prepare_web(int w, int h) {
  if (!av->is_web)
    return false;
  if (w > 0 && h > 0) {
    unsigned fw, fh;
    webview_extent(w, h, &fw, &fh);
    if (linux_host_fullscreen_supported() && window_resizing(app_view_owner()))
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
  control_fit_caption((struct ControlRect){card.x+12,card.y+6,card.w-24,32},av->title,INK,19,true);
  struct ControlRect hint = {card.x+12,card.y+38,card.w-24,card.h-88};
  if (text_width_pixels(tr(T_proc_signal_warning),14) > hint.w && hint.h >= 40)
    control_hint_lines(hint,tr(T_proc_signal_warning),true);
  else control_fit_caption(hint,tr(T_proc_signal_warning),DIM,16,true);
  for (enum CloseChoice i=CLOSE_CANCEL;i<CLOSE_CHOICES;++i) {
    struct ControlRect r = close_button(card,i);
    control_face(r.x,r.y,r.w,r.h,i==av->close_choice);
    control_fit_caption(r,tr(labels[i]),i==av->close_choice ? ON_ACCENT : INK,15,true);
  }
}
static void choose_close(enum CloseChoice choice) {
  dismiss_close_dialog();
  if (choice == CLOSE_CANCEL || app_document_busy() || screen_guard_active() ||
      power_waiting() || window_focus() != app_view_owner()) return;
  if (choice == CLOSE_RETRY) {
    av->pending_close_sent = false;
    request_editor_close();
  } else if (choice == CLOSE_FORCE) {
    av->document_closing = true;
    window_close(app_view_owner());
    av->document_closing = false;
  }
}
void app_view_draw(int w, int h) {
  if (w <= 0 || h <= 0)
    return;
  if (av->close_dialog) { draw_close_dialog(w,h); return; }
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
      if (window_focus() == app_view_owner())
        linux_image_blit_scaled(0, 0, w, h, p, fw, fh);
      else
        linux_blit_rgb(0, 0, w, h, p, fw, fh);
    } else {
      rect(0, 0, w, h, BG);
      window_draw_loading(app_view_owner(), tr(webview_ready() ? T_wait_first_frame : T_web_loading),
                          av->opened, w);
    }
    return;
  }
  if (av->count && (av->width != (unsigned)w || av->height != (unsigned)h)) {
    linux_image_detach(av->scene);
    free(av->scene);
    av->scene = NULL;
    av->width = av->height = 0;
  }
  if (av->count && !av->width && graphics_device()) {
    av->width = w;
    av->height = h;
    struct Vertex transformed[384];
    float theta = av->turn * 0.26179939f, c = cosf(theta), s = sinf(theta);
    for (unsigned i = 0; i < av->count; i++) {
      transformed[i] = av->vertices[i];
      float z = av->vertices[i].z - 0.5f;
      transformed[i].x = c * av->vertices[i].x + s * z;
      transformed[i].z = 0.5f + 0.5f * (-s * av->vertices[i].x + c * z);
    }
    const uint32_t *p = graphics_scene(w, h, transformed, av->count);
    if (p) {
      size_t n = (size_t)w * h * 4;
      av->scene = malloc(n);
      if (av->scene)
        memcpy(av->scene, p, n);
    }
    /* 提交也可能讓工作程序離線，同一尺寸仍需在 GPU 恢復後重試。 */
    if (!graphics_device()) av->width = av->height = 0;
  }
  if (av->scene)
    linux_image_blit(0, 0, w, h, av->scene, w, true, window_focus() == app_view_owner());
  else {
    rect(0, 0, w, h, BG);
    if (av->count && graphics_starting())
      window_draw_loading(app_view_owner(), tr(T_wait_first_frame), av->opened, w);
    else
      label(16, 20, tr(T_graphics_unavailable), DIM, 1, w - 10);
  }
}
static bool web_tap(int x, int y, int w, int h, bool secondary) {
  unsigned fw, fh;
  if (!av->is_web || av->close_dialog || x < 0 || y < 0 || x >= w || y >= h ||
      (secondary && av->editor_drag) || webview_failed() ||
      (!webview_pixels(&fw, &fh) && !webview_dma_extent(&fw,&fh))) return false;
  /* 即使仍顯示上一幀，也先讓客體套用目前視窗的尺寸，再送對應座標。 */
  webview_extent(w, h, &fw, &fh);
  webview_resize(fw, fh);
  unsigned px = (unsigned)x * fw / w, py = (unsigned)y * fh / h;
  if (secondary) return webview_secondary_tap(px, py);
  if ((av->active_editor || linux_host_fullscreen_supported()) && webview_editor_supported()) {
    av->editor_drag = true;
    av->drag_x = px;
    av->drag_y = py;
    webview_editor_pointer(WEB_EDITOR_POINTER_DOWN,px,py);
  } else webview_tap(px, py);
  return true;
}
bool app_view_secondary_tap(int x, int y, int w, int h) {
  return web_tap(x, y, w, h, true);
}
void app_view_tap(int x, int y, int w, int h) {
  if (x < 0 || y < 0 || x >= w || y >= h)
    return;
  if (av->close_dialog) {
    struct ControlRect card = close_card(w,h);
    if (card.w >= 100 && card.h >= 96)
      for (enum CloseChoice i=CLOSE_CANCEL;i<CLOSE_CHOICES;++i)
        if (control_contains(close_button(card,i),x,y)) { choose_close(i); break; }
    return;
  }
  if (av->is_web) {
    web_tap(x, y, w, h, false);
  } else {
    av->turn = (av->turn + (x < w / 2 ? 23 : 1)) % 24;
    av->width = 0;
    desktop_invalidate();
  }
}
void app_view_hover(int x,int y,bool active) {
  if (!av->is_web || av->editor_drag || av->close_dialog) return;
  const struct Window *p = window_get(app_view_owner());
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
  if (!av->editor_drag) return false;
  down = down && window_focus() == app_view_owner();
  if (w > 0 && h > 0) {
    unsigned fw, fh;
    webview_extent(w,h,&fw,&fh);
    x = x < 0 ? 0 : x < w ? x : w-1;
    y = y < 0 ? 0 : y < h ? y : h-1;
    av->drag_x=(unsigned)x*fw/w;
    av->drag_y=(unsigned)y*fh/h;
    if (down) webview_editor_pointer(WEB_EDITOR_POINTER_MOVE,av->drag_x,av->drag_y);
  }
  if (!down || w<=0 || h<=0) app_view_release_pointer();
  return true;
}
void app_view_scroll(int x,int y,int w,int h,int lines) {
  if (av->close_dialog || (!av->active_editor && !(av->is_web && linux_host_fullscreen_supported())) ||
      x < 0 || y < 0 || x >= w || y >= h) return;
  unsigned fw, fh;
  webview_extent(w,h,&fw,&fh);
  for (int i = 0, steps = lines < 0 ? -lines : lines; i < steps && i < 8; ++i)
    webview_editor_pointer(lines < 0 ? WEB_EDITOR_WHEEL_UP : WEB_EDITOR_WHEEL_DOWN,
                           (unsigned)x*fw/w,(unsigned)y*fh/h);
}
bool app_view_slide_action(const char *action) {
  app_view_bind(window_focus());
  return av->active_editor == APP_EDITOR_SLIDES && av->is_web && window_focus() == app_view_owner() &&
         window_content_visible(app_view_owner()) && !screen_guard_active() && !power_waiting() &&
         !av->pending_view && !av->close_requested && !av->close_dialog && !av->document_open.editor &&
         webview_slide_action(action);
}
bool app_view_key(unsigned code, bool down, bool control) {
  if (window_focus() != app_view_owner())
    return false;
  if (av->close_dialog) {
    if (!down) return true;
    if (code == KEY_ESCAPE) choose_close(CLOSE_CANCEL);
    else if (code == KEY_ENTER || code == KEY_KP_ENTER || code == KEY_SPACE) choose_close(av->close_choice);
    else if (code == KEY_LEFT || code == KEY_RIGHT || code == KEY_TAB) {
      av->close_choice = (av->close_choice + (code == KEY_LEFT ? CLOSE_CHOICES-1 : 1)) % CLOSE_CHOICES;
      desktop_invalidate();
    }
    return true;
  }
  if (!av->is_web || webview_failed()) {
    if (!av->is_web && down && (code == KEY_LEFT || code == KEY_RIGHT)) {
      av->turn = (av->turn + (code == KEY_LEFT ? 23 : 1)) % 24;
      av->width = 0;
      desktop_invalidate();
    }
    if (down && code == KEY_ESCAPE)
      window_close(app_view_owner());
    return true;
  }
  if (code == KEY_LEFT_SHIFT || code == KEY_RIGHT_SHIFT) {
    av->shift = down;
    return true;
  }
  static const char plain[] = "\0\0331234567890-=\b\tqwertyuiop[]\n\0asdfghjkl;"
                              "'\x60\0\\zxcvbnm,./\0*\0 ";
  static const char upper[] = "\0\033!@#$%^&*()_+\b\tQWERTYUIOP{}\n\0ASDFGHJKL:"
                              "\x22~\0|ZXCVBNM<>?\0*\0 ";
  unsigned sym = navigation_keysym(code);
  if (!sym)
    sym = code < sizeof plain - 1 ? (unsigned char)(av->shift ? upper : plain)[code]
                                  : (unsigned char)keypad_character(code);
  if (sym)
    webview_key((code + 8) | (control ? WEB_KEY_CONTROL : 0) | (av->shift ? WEB_KEY_SHIFT : 0), sym, down);
  return true;
}
void app_view_clear_shift(void) { av->shift = false; }

#include "../sharing/share-event.h"
bool app_view_share_text(enum WinId id,int x,int y,const char *text,bool drop) {
  if (!window_is_content(id)) return false;
  const struct Window *win=window_get(id);
  int w=win->w-4,h=win->h-40;
  if (x<0 || y<0 || x>=w || y>=h) return false;
  struct AppView *target=&views[content_slot(id)];
  if (!target->is_web || target->game_enabled || target->close_requested || target->pending_view ||
      target->document_open.editor || target->close_dialog || file_picker_belongs_to(id)) return false;
  enum WinId previous=app_view_owner();
  app_view_bind(id);
  unsigned fw,fh;
  bool ok=!app_document_busy() && (webview_pixels(&fw,&fh) || webview_dma_extent(&fw,&fh)) &&
          webview_drop_text((unsigned)x*fw/w,(unsigned)y*fh/h,text,drop);
  if (ok && drop) window_open(id);
  else app_view_bind(previous);
  return ok;
}
bool app_view_share_files(enum WinId id,const char *const *paths,size_t count,bool drop) {
  if (!window_is_content(id) || !count) return false;
  const char *path=paths[0];
  struct AppView *target=&views[content_slot(id)];
  if (target->close_requested || target->pending_view || target->document_open.editor ||
      target->close_dialog || strlen(path)>=sizeof target->document_open.path) return false;
  enum ShareKind kind=share_kind(path);
  enum AppEditor editor=target->active_editor;
  bool adding=editor==APP_EDITOR_ARCHIVE && (count>1 || kind!=SHARE_ARCHIVE);
  if (!adding && count!=1) return false;
  switch (editor) {
    case APP_EDITOR_IMAGE: if (kind!=SHARE_IMAGE) return false; break;
    case APP_EDITOR_ARCHIVE:
      if (adding && !app_document_archive_drop(content_slot(id),paths,count,false)) return false;
      break;
    case APP_EDITOR_TEXT: if (kind!=SHARE_TEXT && kind!=SHARE_TABLE) return false; break;
    case APP_EDITOR_TABLE: if (kind!=SHARE_TABLE) return false; break;
    case APP_EDITOR_OFFICE: if (kind!=SHARE_DOCUMENT) return false; break;
    case APP_EDITOR_SLIDES: if (kind!=SHARE_SLIDES) return false; break;
    case APP_EDITOR_SPREADSHEET: if (kind!=SHARE_SHEET) return false; break;
    default: return false;
  }
  if (drop) {
    window_open(id);
    app_view_bind(id);
    if (app_document_busy() || webview_failed() || file_picker_belongs_to(id)) return false;
    target->document_open=(struct DocumentOpen){.editor=editor};
    if (adding) {
      if (!app_document_archive_drop(content_slot(id),paths,count,true)) {
        target->document_open=(struct DocumentOpen){0};
        return false;
      }
    } else strcpy(target->document_open.path,path);
    desktop_invalidate();
  }
  return true;
}
