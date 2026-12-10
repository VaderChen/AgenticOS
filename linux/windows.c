#include "windows.h"
#include "quick-launch.h"
#include "clipboard-view.h"
#include "clock-timer.h"
#include "character-view.h"
#include "calculator-view.h"
#include "notification-view.h"
#include "video-view.h"
#include "media-view.h"
#include "vnc-share.h"
#include "vnc-viewer.h"
#include "remote-viewer.h"
#include "yourdesk.h"
#include "print-view.h"
#include "power-profile-view.h"
#include "audio-devices-view.h"
#include "file-picker.h"
#include "app-review.h"
#include "text-editor.h"
#include "files-view.h"
#include "git-view.h"
#include "plan-view.h"
#include "reply-question.h"
#include "tool-log.h"
#include "tool-catalog.h"
#include "installer/provider-view.h"
#include "monitor-view.h"
#include "hardware-view.h"
#include "bluetooth-view.h"
#include "app-view.h"
#include "terminal.h"
#include "vault-view.h"
#include "memory-view.h"
#include "browser/client.h"
#include "icons.h"
#include "power.h"
#include "coverage.h"
#include "collection.h"
#include "keyboard.h"
#include "strings.h"
#include "surface.h"
#include "shell-menu.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static struct Window windows[WIN_COUNT];
static enum WinId order[WIN_COUNT], drag = WIN_NONE, fullscreen = WIN_NONE;
static enum WinId visual_order[WIN_COUNT];
static bool layers_dirty = true;
static const struct { const char *key; bool pinnable; } window_specs[WIN_COUNT] = {
  [WIN_WIFI]={"wifi",false}, [WIN_POWER]={"battery",false}, [WIN_TIME]={"clock",true},
  [WIN_APPS]={"apps",true}, [WIN_CONSOLE]={"console",true}, [WIN_INPUT]={"input",false},
  [WIN_VOICE]={"voice",false}, [WIN_LANGUAGE]={"language",false}, [WIN_ACCOUNT]={"account",false},
  [WIN_USAGE]={"usage",true}, [WIN_SETTINGS]={"settings",false}, [WIN_ABOUT]={"about",false},
  [WIN_CONTENT]={"app",true}, [WIN_PLANS]={"plans",true}, [WIN_TERMINAL]={"terminal",true},
  [WIN_BROWSER]={"browser",true}, [WIN_MONITOR]={"monitor",true}, [WIN_VOLUME]={"volume",false},
  [WIN_DISPLAY]={"display",false}, [WIN_HARDWARE]={"hardware",true}, [WIN_BLUETOOTH]={"bluetooth",false},
  [WIN_INSTALL]={"installer",false}, [WIN_OTA]={"software-update",false}, [WIN_PROVIDER]={"ai-provider",false},
  [WIN_DEVELOPMENT]={"development",false}, [WIN_POWER_ACTIONS]={"power-actions",false}, [WIN_VAULT]={"vault",false},
  [WIN_FILES]={"files",true}, [WIN_TOOL_LOG]={"tool-log",true}, [WIN_SCREENSHOT]={"screenshot",false},
  [WIN_VIDEO]={"video",true}, [WIN_FILE_PICKER]={"file-picker",false}, [WIN_APP_REVIEW]={"app-review",false},
  [WIN_TEXT_EDITOR]={"text-editor",true}, [WIN_MEDIA]={"media",true}, [WIN_QUICK_LAUNCH]={"quick-launch",false},
  [WIN_NOTIFICATIONS]={"notifications",false}, [WIN_CLIPBOARD_HISTORY]={"clipboard-history",false},
  [WIN_THREAD_OPTIONS]={"thread-options",false}, [WIN_DOCK]={"dock-settings",false},
  [WIN_REPLY_QUESTION]={"reply-question",false}, [WIN_CHARACTERS]={"characters",true},
  [WIN_CALCULATOR]={"calculator",true}, [WIN_COLOR_METER]={"color-meter",true}, [WIN_GIT_STATUS]={"git-status",true},
  [WIN_VNC_SHARE]={"vnc-share",true}, [WIN_PRINT]={"print-center",true},
  [WIN_YOURDESK]={"yourdesk",true}, [WIN_VNC_VIEWER]={"vnc-viewer",true},
  [WIN_YOURDESK_HOST]={"yourdesk-sharing",true},
  [WIN_MOUSE]={"mouse",false}, [WIN_MEMORY]={"global-memory",false},
  [WIN_KEY_REPEAT]={"keyboard-repeat",false},
  [WIN_STARTUP_APPS]={"startup-apps",false},
  [WIN_POWER_PROFILE]={"power-profile",false},
  [WIN_FILE_TRANSFERS]={"file-transfers",true},
  [WIN_AUDIO_DEVICES]={"audio-devices",false},
  [WIN_MOUSE_KEYS]={"mouse-keys",false},
  [WIN_SLOW_KEYS]={"slow-keys",false},
  [WIN_BOUNCE_KEYS]={"bounce-keys",false},
  [WIN_STICKY_KEYS]={"sticky-keys",false},
};
const char *window_key(enum WinId id) {
  return (unsigned)id < WIN_COUNT ? window_specs[id].key : NULL;
}
static const char *const placement_keys[WINDOW_PLACEMENTS] = {
  [WINDOW_FLOATING]="floating", [WINDOW_LEFT]="left", [WINDOW_RIGHT]="right",
  [WINDOW_MAXIMIZED]="maximized", [WINDOW_TOP_LEFT]="top-left", [WINDOW_TOP_RIGHT]="top-right",
  [WINDOW_BOTTOM_LEFT]="bottom-left", [WINDOW_BOTTOM_RIGHT]="bottom-right",
};
static int sw, sh, dx, dy;
static struct DockWorkspace workspace;
static unsigned resize_edges;
static uint64_t next_loading_refresh;
enum { WINDOW_RADIUS = 10, EDGE_GRAB = 9, SNAP_DISTANCE = 14, SNAP_CORNER = 36, DRAG_THRESHOLD = 8,
       SNAP_BOTTOM_INSET = 68, SPLIT_GAP = 3, SPLIT_SCALE = 65536 };
enum { EDGE_LEFT = 1, EDGE_RIGHT = 2, EDGE_TOP = 4, EDGE_BOTTOM = 8 };
enum SplitAxis { SPLIT_COLUMNS, SPLIT_ROWS, SPLIT_AXES };
static const unsigned tile_edges[WINDOW_PLACEMENTS] = {
  [WINDOW_LEFT]=EDGE_LEFT, [WINDOW_RIGHT]=EDGE_RIGHT,
  [WINDOW_TOP_LEFT]=EDGE_LEFT|EDGE_TOP, [WINDOW_TOP_RIGHT]=EDGE_RIGHT|EDGE_TOP,
  [WINDOW_BOTTOM_LEFT]=EDGE_LEFT|EDGE_BOTTOM, [WINDOW_BOTTOM_RIGHT]=EDGE_RIGHT|EDGE_BOTTOM,
};
struct RectBounds { int left, top, right, bottom; };
struct SplitRange { int first, last; };
static int split_ratios[SPLIT_AXES] = {SPLIT_SCALE/2,SPLIT_SCALE/2};
static struct {
  enum SplitAxis axis;
  int start, preview;
} split_drag = {.axis=SPLIT_AXES};
static size_t split_request(const char *request,char *reply,size_t capacity);
static struct RectBounds grabbed, drag_restore;
static enum WindowPlacement snap_preview;
static bool title_dragged, showing_desktop;
static struct {
  enum WinId window;
  struct RectBounds initial, preview;
  unsigned edges;
  bool resize;
} adjust = {.window=WIN_NONE};
enum { SWITCHER_ROW = 40, SWITCHER_HEADER = 42, SWITCHER_FOOT = 10 };
static struct {
  enum WinId ids[WIN_COUNT];
  int count, selected, first;
  bool hold_alt;
  struct ScrollBarInput scroll;
} switcher;

void window_draw_loading(enum WinId id, const char *stage, uint64_t started, int width) {
  uint64_t now = hal.millis();
  uint64_t elapsed = (now - started) / 1000;
  char line[240];
  snprintf(line, sizeof line, "%s  %llu:%02u", stage,
           (unsigned long long)(elapsed / 60), (unsigned)(elapsed % 60));
  linux_activity(18, 20, ACCENT);
  label(48, 22, line, INK, 1, width - 14);
  if (elapsed >= 30)
    label(48, 51, tr(T_loading_minimize), DIM, 1, width - 14);
  if (id == window_focus() && !next_loading_refresh)
    next_loading_refresh = now + 5000;
}

void windows_refresh_loading(uint64_t now) {
  if (next_loading_refresh && now >= next_loading_refresh) {
    next_loading_refresh = 0;
    desktop_invalidate();
  }
}
static int bound(int x, int lo, int hi) {
  return x < lo ? lo : x > hi ? hi : x;
}
const char *window_title(enum WinId id) {
  if (id == WIN_SETTINGS)
    return tr(T_sys_settings);
  if (id == WIN_ABOUT)
    return tr(T_about);
  switch (id) {
  case WIN_FILES: return tr(T_files_title);
  case WIN_FILE_TRANSFERS: return tr(T_files_transfers_title);
  case WIN_GIT_STATUS: return tr(T_git_status);
  case WIN_PRINT: return tr(T_print_center);
  case WIN_VIDEO: return tr(T_video_title);
  case WIN_MEDIA: return tr(T_media_title);
  case WIN_VNC_SHARE: return tr(T_vnc_share_title);
  case WIN_YOURDESK: return tr(T_yourdesk_title);
  case WIN_YOURDESK_HOST: return tr(T_yourdesk_host_title);
  case WIN_VNC_VIEWER: return tr(T_vnc_view_title);
  case WIN_QUICK_LAUNCH: return tr(quick_launch_title());
  case WIN_THREAD_OPTIONS: return tr(T_thread_options);
  case WIN_NOTIFICATIONS: return tr(T_notifications);
  case WIN_CLIPBOARD_HISTORY: return tr(T_clipboard_history);
  case WIN_CHARACTERS: return tr(T_characters_title);
  case WIN_CALCULATOR: return tr(T_calculator_title);
  case WIN_COLOR_METER: return tr(T_color_meter_title);
  case WIN_FILE_PICKER: return file_picker_title();
  case WIN_APP_REVIEW: return tr(T_app_review_title);
  case WIN_TEXT_EDITOR: return tr(T_text_title);
  case WIN_TOOL_LOG: return tr(tool_catalog_active() ? T_tool_catalog_title : tool_log_title());
  case WIN_SCREENSHOT: return tr(T_screenshot_title);
  case WIN_MONITOR: return tr(T_monitor);
  case WIN_DEVELOPMENT: return tr(T_dev_tools);
  case WIN_PROVIDER: return tr(T_provider_title);
  case WIN_OTA: return tr(T_ota_title);
  case WIN_INSTALL: return tr(T_setup_title);
  case WIN_HARDWARE: return tr(T_hardware_info);
  case WIN_BLUETOOTH: return tr(T_bt_title);
  case WIN_PLANS: return tr(T_plans);
  case WIN_REPLY_QUESTION: return tr(T_reply_question_title);
  case WIN_TERMINAL: return tr(T_terminal);
  case WIN_VAULT: return tr(T_credential_vault);
  case WIN_MEMORY: return tr(T_memory_panel_title);
  case WIN_BROWSER: return tr(T_browser);
  case WIN_WIFI:
    return tr(T_net_title);
  case WIN_VOLUME: return tr(T_volume);
  case WIN_AUDIO_DEVICES: return tr(T_audio_devices);
  case WIN_DISPLAY: return tr(T_display_panel);
  case WIN_MOUSE: return tr(T_mouse_settings);
  case WIN_MOUSE_KEYS: return tr(T_mouse_keys_title);
  case WIN_KEY_REPEAT: return tr(T_key_repeat_title);
  case WIN_SLOW_KEYS: return tr(T_slow_keys_title);
  case WIN_BOUNCE_KEYS: return tr(T_bounce_keys_title);
  case WIN_STICKY_KEYS: return tr(T_sticky_keys_title);
  case WIN_STARTUP_APPS: return tr(T_startup_apps_title);
  case WIN_POWER_PROFILE: return tr(T_power_profile_title);
  case WIN_POWER_ACTIONS: return tr(T_power_actions);
  case WIN_POWER:
    return tr(T_battery);
  case WIN_TIME:
    return tr(T_date_time);
  case WIN_DOCK:
    return tr(T_dock_settings);
  case WIN_APPS:
    return tr(T_apps);
  case WIN_CONSOLE:
    return tr(T_console);
  case WIN_INPUT:
    return tr(T_input_method);
  case WIN_VOICE:
    return tr(T_voice_settings);
  case WIN_LANGUAGE:
    return tr(T_sys_language);
  case WIN_ACCOUNT:
    return tr(T_account_title);
  case WIN_USAGE:
    return tr(T_usage_title);
  case WIN_CONTENT:
    return app_view_title();
  default:
    return "";
  }
}
static void draw_rounded(int x, int y, int w, int h, int r, unsigned c,
                         const struct RectBounds *cover) {
  if (r < 1 || r > w / 2 || r > h / 2) {
    rect(x, y, w, h, c);
    return;
  }
  int top = y + r, bottom = y + h - r;
  if (cover && cover->right > cover->left && cover->bottom > cover->top) {
    /* 只略過稍後會被不透明像素覆蓋的矩形，四角依原順序混色。 */
    int left = bound(cover->left, x, x + w);
    int right = bound(cover->right, x, x + w);
    int first = bound(cover->top, top, bottom);
    int last = bound(cover->bottom, top, bottom);
    if (top < first) rect(x, top, w, first - top, c);
    if (x < left && first < last) rect(x, first, left - x, last - first, c);
    if (right < x + w && first < last) rect(right, first, x + w - right, last - first, c);
    if (last < bottom) rect(x, last, w, bottom - last, c);
  } else {
    rect(x, top, w, bottom - top, c);
  }
  /* 每個像素維持 8 × 8 取樣。沿四分之一圓的邊界走，只求每條取樣列第一個落在圓內的位置。 */
  int64_t edge = (int64_t)r * 8, dx = 1, dy = 2 * edge - 1;
  /* 子像素中心以 1/16 像素為單位，餘量為 (16r)² − dx² − dy²。取樣中心每次移動 2。 */
  int64_t remaining = 2 * dy;
  for (int row = 0; row < r; ++row) {
    int64_t first[8];
    for (int j = 0; j < 8; ++j) {
      while (edge > 0 && remaining >= 0) {
        --edge;
        remaining -= 4 * (dx + 1);
        dx += 2;
      }
      first[j] = edge;
      remaining += 4 * (dy - 1);
      dy -= 2;
    }
    int solid = (int)((first[0] + 7) / 8);
    for (int col = (int)(first[7] / 8); col < solid; ++col) {
      uint64_t left = 0, right = 0;
      for (int j = 0; j < 8; ++j) {
        int skip = bound((int)(first[j] - (int64_t)col * 8), 0, 8);
        left |= (uint64_t)(uint8_t)(0xffu << skip) << (8 * j);
        right |= (uint64_t)(0xffu >> skip) << (8 * j);
      }
      linux_coverage(x + col, y + row, c, left);
      linux_coverage(x + w - 1 - col, y + row, c, right);
      linux_coverage(x + col, y + h - 1 - row, c, __builtin_bswap64(left));
      linux_coverage(x + w - 1 - col, y + h - 1 - row, c, __builtin_bswap64(right));
    }
    rect(x + solid, y + row, w - 2 * solid, 1, c);
    rect(x + solid, y + h - 1 - row, w - 2 * solid, 1, c);
  }
}
void rounded(int x, int y, int w, int h, int r, unsigned c) {
  draw_rounded(x, y, w, h, r, c, NULL);
}

static struct RectBounds window_bounds(const struct Window *p) {
  return (struct RectBounds){p->x,p->y,p->x+p->w,p->y+p->h};
}

static struct RectBounds restore_bounds(const struct Window *p) {
  return (struct RectBounds){p->old_x,p->old_y,p->old_x+p->old_w,p->old_y+p->old_h};
}

static void set_window_bounds(struct Window *p, struct RectBounds rect) {
  p->x = rect.left;
  p->y = rect.top;
  p->w = rect.right-rect.left;
  p->h = rect.bottom-rect.top;
}

static void fit_workspace(struct Window *p) {
  p->w = bound(p->w,bound(p->min_w,1,workspace.w),workspace.w);
  p->h = bound(p->h,bound(p->min_h,1,workspace.h),workspace.h);
  p->x = bound(p->x,workspace.x,workspace.x+workspace.w-p->w);
  p->y = bound(p->y,workspace.y,workspace.y+workspace.h-p->h);
}

static void restore_window(struct Window *p) {
  set_window_bounds(p,restore_bounds(p));
  fit_workspace(p);
  p->placement = WINDOW_FLOATING;
}

static struct RectBounds tile_area(void) {
  return (struct RectBounds){workspace.x+3,workspace.y+2,workspace.x+workspace.w-3,
                             workspace.y+workspace.h-SNAP_BOTTOM_INSET};
}

static struct SplitRange split_area(enum SplitAxis axis) {
  struct RectBounds r = tile_area();
  return axis == SPLIT_COLUMNS ? (struct SplitRange){r.left,r.right} :
                                 (struct SplitRange){r.top,r.bottom};
}

static int split_position(enum SplitAxis axis) {
  struct SplitRange span = split_area(axis);
  return span.first+(int)((int64_t)(span.last-span.first)*split_ratios[axis]/SPLIT_SCALE);
}

static void remember_split(enum SplitAxis axis,int position) {
  struct SplitRange span = split_area(axis);
  int extent = span.last-span.first;
  if (extent <= 0) return;
  int pixels = bound(position-span.first,0,extent);
  /* 使用範圍比例跟隨解析度。進位後換算回當前像素時保留原座標。 */
  split_ratios[axis] = pixels == extent/2 ? SPLIT_SCALE/2 :
                     (int)(((int64_t)pixels*SPLIT_SCALE+extent-1)/extent);
}

static struct SplitRange split_limits(enum SplitAxis axis) {
  struct SplitRange span = split_area(axis);
  struct SplitRange limits = {span.first+SPLIT_GAP+1,span.last-SPLIT_GAP-1};
  unsigned before = axis == SPLIT_COLUMNS ? EDGE_LEFT : EDGE_TOP;
  unsigned after = axis == SPLIT_COLUMNS ? EDGE_RIGHT : EDGE_BOTTOM;
  for (int i=0;i<WIN_COUNT;i++) {
    const struct Window *p = &windows[i];
    if (!p->open) continue;
    unsigned edges = tile_edges[p->placement];
    int minimum = axis == SPLIT_COLUMNS ? p->min_w : p->min_h;
    if (edges & before && limits.first < span.first+SPLIT_GAP+minimum)
      limits.first = span.first+SPLIT_GAP+minimum;
    if (edges & after && limits.last > span.last-SPLIT_GAP-minimum)
      limits.last = span.last-SPLIT_GAP-minimum;
  }
  return limits;
}

static bool placement_bounds(const struct Window *p, enum WindowPlacement placement,
                             struct RectBounds *result) {
  *result = tile_area();
  if (placement == WINDOW_MAXIMIZED) {
    result->bottom = workspace.y+workspace.h-4;
    return true;
  }
  unsigned edges = tile_edges[placement];
  if (edges & EDGE_LEFT) result->right = split_position(SPLIT_COLUMNS)-SPLIT_GAP;
  if (edges & EDGE_RIGHT) result->left = split_position(SPLIT_COLUMNS)+SPLIT_GAP;
  if (edges & EDGE_TOP) result->bottom = split_position(SPLIT_ROWS)-SPLIT_GAP;
  if (edges & EDGE_BOTTOM) result->top = split_position(SPLIT_ROWS)+SPLIT_GAP;
  return result->right-result->left >= p->min_w && result->bottom-result->top >= p->min_h;
}

static bool place_window(struct Window *p, enum WindowPlacement placement, struct RectBounds restore) {
  if (p->placement == placement) return false;
  if (placement == WINDOW_FLOATING) {
    restore_window(p);
    return true;
  }
  struct RectBounds rect;
  if (!placement_bounds(p,placement,&rect)) return false;
  p->old_x = restore.left;
  p->old_y = restore.top;
  p->old_w = restore.right-restore.left;
  p->old_h = restore.bottom-restore.top;
  set_window_bounds(p,rect);
  p->placement = placement;
  return true;
}

void windows_size(int w, int h) {
  static bool initialized;
  if (!initialized) {
    for (int i = 0; i < WIN_COUNT; i++)
      order[i] = (enum WinId)i;
    layers_dirty = true;
    initialized = true;
  }
  struct DockWorkspace area = shell_dock_workspace(w,h);
  if (w == sw && h == sh && area.x == workspace.x && area.y == workspace.y &&
      area.w == workspace.w && area.h == workspace.h) return;
  windows_cancel_move();
  sw = w;
  sh = h;
  workspace = area;
  for (enum SplitAxis axis=SPLIT_COLUMNS;axis<SPLIT_AXES;axis++) {
    if (split_ratios[axis] == SPLIT_SCALE/2) continue;
    struct SplitRange limits = split_limits(axis);
    if (limits.first > limits.last) split_ratios[axis] = SPLIT_SCALE/2;
    else {
      int old = split_position(axis), next = bound(old,limits.first,limits.last);
      if (old != next) remember_split(axis,next);
    }
  }
  for (int i = 0; i < WIN_COUNT; ++i) {
    struct Window *p = &windows[i];
    if (!p->open) continue;
    if (p->placement == WINDOW_FLOATING) {
      fit_workspace(p);
      continue;
    }
    struct RectBounds rect;
    if (placement_bounds(p,p->placement,&rect)) set_window_bounds(p,rect);
    else restore_window(p);
  }
}
const struct Window *window_get(enum WinId id) { return &windows[id]; }
static void raise_window(enum WinId id) {
  unsigned j = 0;
  while (j < WIN_COUNT && order[j] != id)
    j++;
  while (j + 1 < WIN_COUNT) {
    order[j] = order[j + 1];
    j++;
  }
  order[WIN_COUNT - 1] = id;
  layers_dirty = true;
}
static bool window_visible(const struct Window *p) {
  return !showing_desktop && p->open && !p->minimized;
}
static bool placement_allowed(enum WinId id) {
  return (unsigned)id < WIN_COUNT && window_visible(&windows[id]) &&
         !windows[WIN_INSTALL].open && !power_waiting() && !screen_guard_active() &&
         !file_picker_belongs_to(id);
}
bool window_can_place(enum WinId id,enum WindowPlacement placement) {
  struct RectBounds rect;
  return (unsigned)placement < WINDOW_PLACEMENTS && placement_allowed(id) &&
         (placement == WINDOW_FLOATING || placement_bounds(&windows[id],placement,&rect));
}
bool window_place(enum WinId id,enum WindowPlacement placement) {
  if (!window_can_place(id,placement)) return false;
  struct Window *p = &windows[id];
  window_fullscreen_set(id,false);
  windows_cancel_move();
  struct RectBounds restore = p->placement == WINDOW_FLOATING ? window_bounds(p) : restore_bounds(p);
  if (place_window(p,placement,restore)) desktop_invalidate();
  return true;
}
enum WinId window_focus_excluding(enum WinId excluded) {
  for (int i = WIN_COUNT - 1; i >= 0; i--)
    if (order[i] != excluded && window_visible(&windows[order[i]]))
      return order[i];
  return WIN_NONE;
}
enum WinId window_focus(void) { return window_focus_excluding(WIN_NONE); }

static bool window_activate(enum WinId id) {
  if (!windows[id].open || screen_guard_active() || power_waiting()) return false;
  if (id != window_focus()) {
    desktop_discard_input();
    if (keyboard_visible()) keyboard_toggle();
  }
  window_open(id);
  return true;
}

static bool window_minimize(enum WinId id) {
  struct Window *p = &windows[id];
  if (!p->open || file_picker_belongs_to(id) || screen_guard_active() || power_waiting()) return false;
  if (p->minimized) return true;
  if (id == window_focus()) {
    desktop_discard_input();
    if (keyboard_visible()) keyboard_toggle();
  }
  if (id == drag || id == adjust.window || windows_splitting()) windows_cancel_move();
  p->minimized = true;
  layers_dirty = true;
  desktop_invalidate();
  return true;
}

bool window_can_pin(enum WinId id) {
  return (unsigned)id < WIN_COUNT && window_specs[id].pinnable && windows[id].open;
}

static bool window_set_pinned(enum WinId id,bool pinned) {
  if (!window_can_pin(id) || windows[WIN_INSTALL].open || power_waiting() || screen_guard_active())
    return false;
  if (windows[id].pinned != pinned) {
    windows[id].pinned = pinned;
    layers_dirty = true;
    desktop_invalidate();
  }
  return true;
}

/* 焦點順序供鍵盤及視窗切換器使用。視覺順序另保留置頂與系統對話框的圖層。 */
static const enum WinId *window_layers(void) {
  if (!layers_dirty) return visual_order;
  bool pinned = false;
  for (int i = 0; i < WIN_COUNT; ++i)
    if (windows[i].pinned && !windows[i].minimized) { pinned = true; break; }
  if (!pinned) memcpy(visual_order,order,sizeof visual_order);
  else {
    enum WinId focus = window_focus();
    int next = 0;
    for (int tier = 0; tier < 3; ++tier) {
      for (int i = 0; i < WIN_COUNT; ++i) {
        enum WinId id = order[i];
        bool dialog = !window_specs[id].pinnable && (id == focus || id == WIN_FILE_PICKER || id == WIN_INSTALL);
        int layer = dialog ? 2 : windows[id].pinned ? 1 : 0;
        if (layer == tier) visual_order[next++] = id;
      }
    }
  }
  layers_dirty = false;
  return visual_order;
}

size_t windows_request(const char *request,char *reply,size_t capacity) {
  if (!strncmp(request,"split\t",6)) return split_request(request+6,reply,capacity);
  bool all = !strcmp(request,"list-all");
  const char *error = NULL;
  const char *args = strchr(request,'\t');
  if (args) {
    const char *key = args+1, *tile = strchr(key,'\t');
    size_t key_length = tile ? (size_t)(tile-key) : strlen(key);
    size_t op_length = (size_t)(args-request);
    enum WinId id = WIN_NONE;
    for (int i = 0; i < WIN_COUNT; ++i) {
      const char *candidate = window_specs[i].key;
      if (candidate && strlen(candidate) == key_length && !memcmp(candidate,key,key_length)) {
        id = (enum WinId)i;
        break;
      }
    }
    bool geometry = !tile && op_length == 8 && !memcmp(request,"geometry",8);
    bool focus = !tile && op_length == 5 && !memcmp(request,"focus",5);
    bool minimize = !tile && op_length == 8 && !memcmp(request,"minimize",8);
    if (id == WIN_NONE) error = "unknown";
    else if (!windows[id].open) error = "closed";
    else if (focus || minimize) {
      if (windows[WIN_INSTALL].open || !(focus ? window_activate(id) : window_minimize(id)))
        error = "unavailable";
      else all = true;
    } else if (!geometry && !window_can_pin(id)) error = "unavailable";
    else if (geometry || (tile && op_length == 4 && !memcmp(request,"tile",4))) {
      if (tile) {
        enum WindowPlacement placement = WINDOW_PLACEMENTS;
        for (int i = 0; i < WINDOW_PLACEMENTS; ++i)
          if (!strcmp(tile+1,placement_keys[i])) { placement = (enum WindowPlacement)i; break; }
        if (placement == WINDOW_PLACEMENTS) error = "placement";
        else if (!placement_allowed(id)) error = "unavailable";
        else if (!window_place(id,placement)) error = "size";
      }
      if (!error) {
        const struct Window *p = &windows[id];
        int written = snprintf(reply,capacity,"g\t%s\t%s\t%d\t%d\t%d\t%d\n",
                               window_specs[id].key,placement_keys[p->placement],p->x,p->y,p->w,p->h);
        return written > 0 && (size_t)written < capacity ? (size_t)written : 0;
      }
    } else if (!tile && op_length == 3 && !memcmp(request,"pin",3)) {
      if (!window_set_pinned(id,true)) error = "unavailable";
    } else if (!tile && op_length == 5 && !memcmp(request,"unpin",5)) {
      if (!window_set_pinned(id,false)) error = "unavailable";
    } else error = "unknown";
  } else if (!all && strcmp(request,"list")) error = "unknown";
  int written = error ? snprintf(reply,capacity,"E\t%s\n",error) : snprintf(reply,capacity,"v1\n");
  if (written < 0 || (size_t)written >= capacity) return 0;
  size_t length = (size_t)written;
  if (error) return length;
  enum WinId focus = window_focus();
  for (int i = WIN_COUNT-1; i >= 0; --i) {
    enum WinId id = order[i];
    if (!windows[id].open || !window_specs[id].key || (!all && !window_can_pin(id))) continue;
    const struct Window *p = &windows[id];
    written = snprintf(reply+length,capacity-length,"%s\t%d\t%d\t%d\n",
                       window_specs[id].key,p->pinned,p->minimized,id == focus);
    if (written < 0 || (size_t)written >= capacity-length) return 0;
    length += (size_t)written;
  }
  return length;
}

enum WinId window_fullscreen_id(void) {
  if (fullscreen == WIN_NONE || screen_guard_active() || power_waiting()) return WIN_NONE;
  return fullscreen == window_focus() ? fullscreen : WIN_NONE;
}
bool window_fullscreen_set(enum WinId id,bool enabled) {
  if ((unsigned)id >= WIN_COUNT) return false;
  if (enabled) {
    if (id == fullscreen || id != window_focus() || screen_guard_active() || power_waiting() ||
        file_picker_belongs_to(id)) return false;
    windows_cancel_move();
    fullscreen = id;
  } else {
    if (fullscreen != id) return false;
    fullscreen = WIN_NONE;
  }
  desktop_invalidate();
  return true;
}

bool windows_desktop_showing(void) { return showing_desktop; }
bool windows_desktop_available(void) {
  return !windows[WIN_INSTALL].open;
}
void windows_desktop_toggle(void) {
  if (power_waiting() || screen_guard_active() || !windows_desktop_available()) return;
  windows_switcher_cancel();
  windows_cancel_move();
  if (!showing_desktop) {
    desktop_commit_input();
    if (keyboard_visible()) keyboard_toggle();
  }
  fullscreen = WIN_NONE;
  showing_desktop = !showing_desktop;
  layers_dirty = true;
  desktop_invalidate();
}

void window_open(enum WinId id) {
  windows_switcher_cancel();
  windows_cancel_move();
  showing_desktop = false;
  if (id != fullscreen) fullscreen = WIN_NONE;
  struct Window *p = &windows[id];
  if (!p->open) {
    bool large = id == WIN_INSTALL || id == WIN_WIFI || id == WIN_BLUETOOTH || id == WIN_APPS || id == WIN_CONSOLE ||
                 id == WIN_CONTENT || id == WIN_PLANS || id == WIN_TERMINAL || id == WIN_VAULT ||
                 id == WIN_BROWSER || id == WIN_MONITOR || id == WIN_HARDWARE || id == WIN_FILES ||
                 id == WIN_TEXT_EDITOR;
    p->w = large ? sw - 88 : id == WIN_SETTINGS ? 512 : 340;
    p->h = large                                     ? sh - 68
           : id == WIN_SETTINGS                      ? 468
           : id == WIN_POWER_ACTIONS                 ? 280
           : id == WIN_POWER                         ? 225
           : id == WIN_VOICE                         ? 365
           : id == WIN_INPUT                         ? 272
           : id == WIN_LANGUAGE                      ? 240
                                                     : 195;
    if (id == WIN_DEVELOPMENT || id == WIN_OTA) { p->w = sw > 600 ? 540 : sw - 24; p->h = sh > 380 ? 345 : sh - 22; }
    if (id == WIN_PROVIDER) { p->w = sw > 600 ? 560 : sw - 16; p->h = sh > 414 ? 400 : sh - 14; }
    if (id == WIN_TOOL_LOG) { p->w = sw > 664 ? 640 : sw - 24; p->h = sh > 464 ? 440 : sh - 24; }
    if (id == WIN_SCREENSHOT) { p->w = 468; p->h = 412; }
    if (id == WIN_USAGE) { p->w = 456; p->h = 454; }
    if (id == WIN_MEMORY) { p->w = sw > 600 ? 576 : sw-24; p->h = sh > 460 ? 436 : sh-24; }
    if (id == WIN_ACCOUNT) { p->w = 440; p->h = 337; }
    if (id == WIN_DISPLAY) { p->w = 562; p->h = 408; }
    if (id == WIN_MOUSE) { p->w = 440; p->h = 285; }
    if (id == WIN_MOUSE_KEYS) { p->w = 444; p->h = 368; }
    if (id == WIN_KEY_REPEAT) { p->w = 446; p->h = 306; }
    if (id == WIN_SLOW_KEYS || id == WIN_BOUNCE_KEYS) { p->w = 446; p->h = 226; }
    if (id == WIN_STICKY_KEYS) { p->w = 446; p->h = 246; }
    if (id == WIN_STARTUP_APPS) { p->w = 446; p->h = 434; }
    if (id == WIN_POWER_PROFILE) { p->w = 460; p->h = 470; }
    if (id == WIN_AUDIO_DEVICES) { p->w = 484; p->h = 390; }
    if (id == WIN_TIME) { p->w = 460; p->h = 506; }
    if (id == WIN_DOCK) { p->w = 398; p->h = 324; }
    if (id == WIN_REPLY_QUESTION) { p->w = sw > 584 ? 560 : sw-24; p->h = sh > 454 ? 430 : sh-24; }
    if (id == WIN_VIDEO) { p->w = sw > 784 ? 760 : sw - 24; p->h = sh > 492 ? 468 : sh - 24; }
    if (id == WIN_MEDIA) { p->w = sw > 784 ? 760 : sw - 24; p->h = sh > 512 ? 488 : sh - 24; }
    if (id == WIN_VNC_SHARE) { p->w = 560; p->h = 275; }
    if (id == WIN_YOURDESK_HOST) { p->w = 550; p->h = 340; }
    if (remote_viewer(id)) { p->w = 768; p->h = 540; }
    if (id == WIN_QUICK_LAUNCH) { p->w = sw > 616 ? 592 : sw - 24; p->h = sh > 450 ? 426 : sh - 24; }
    if (id == WIN_NOTIFICATIONS) { p->w = sw > 454 ? 430 : sw - 24; p->h = sh > 466 ? 442 : sh - 24; }
    if (id == WIN_CLIPBOARD_HISTORY) { p->w = sw > 524 ? 500 : sw - 24; p->h = sh > 444 ? 420 : sh - 24; }
    if (id == WIN_CHARACTERS) { p->w = sw > 634 ? 610 : sw - 24; p->h = sh > 424 ? 400 : sh - 24; }
    if (id == WIN_CALCULATOR) { p->w = 380; p->h = 448; }
    if (id == WIN_COLOR_METER) { p->w = 430; p->h = 292; }
    if (id == WIN_GIT_STATUS) { p->w = 640; p->h = 454; }
    if (id == WIN_PRINT) { p->w = 580; p->h = 438; }
    if (id == WIN_THREAD_OPTIONS) { p->w = sw > 464 ? 440 : sw-24; p->h = 258; }
    if (id == WIN_FILE_PICKER) { p->w = sw > 684 ? 660 : sw-24; p->h = sh > 474 ? 450 : sh-24; }
    if (id == WIN_FILE_TRANSFERS) { p->w = sw > 544 ? 520 : sw-24; p->h = sh > 450 ? 426 : sh-24; }
    if (id == WIN_APP_REVIEW) { p->w = sw > 696 ? 672 : sw-24; p->h = 346; }
    p->w = bound(p->w, 1, workspace.w);
    p->h = bound(p->h, 1, workspace.h);
    /* 使用各視窗內容可用的最小範圍。固定配置面板保留初始內容空間。 */
    int min_w = large ? 590 : p->w, min_h = large ? 398 : p->h;
    switch (id) {
    case WIN_BROWSER: case WIN_CONTENT: case WIN_TERMINAL: min_w = 340; min_h = 240; break;
    case WIN_FILES: min_w = 540; min_h = 358; break;
    case WIN_TIME: min_w = 342; min_h = 354; break;
    case WIN_VIDEO: min_w = 510; min_h = 430; break;
    case WIN_MEDIA: min_w = 510; min_h = 340; break;
    case WIN_VNC_SHARE: min_w = 456; min_h = 260; break;
    case WIN_YOURDESK_HOST: min_w = 420; min_h = 320; break;
    case WIN_VNC_VIEWER: case WIN_YOURDESK: min_w = 400; min_h = 240; break;
    case WIN_QUICK_LAUNCH: min_w = 430; min_h = 300; break;
    case WIN_NOTIFICATIONS: min_w = 325; min_h = 225; break;
    case WIN_CLIPBOARD_HISTORY: min_w = 398; min_h = 275; break;
    case WIN_CHARACTERS: min_w = 484; min_h = 276; break;
    case WIN_CALCULATOR: min_w = 330; min_h = 406; break;
    case WIN_COLOR_METER: min_w = 365; min_h = 268; break;
    case WIN_GIT_STATUS: min_w = 480; min_h = 378; break;
    case WIN_PRINT: min_w = 420; min_h = 310; break;
    case WIN_FILE_PICKER: min_w = 496; min_h = 340; break;
    case WIN_FILE_TRANSFERS: min_w = 338; min_h = 258; break;
    case WIN_AUDIO_DEVICES: min_w = 320; min_h = 232; break;
    case WIN_APP_REVIEW: min_w = 584; min_h = 342; break;
    case WIN_TEXT_EDITOR: min_w = 423; min_h = 296; break;
    case WIN_TOOL_LOG: min_w = 460; min_h = 270; break;
    case WIN_REPLY_QUESTION: min_w = 420; min_h = 280; break;
    case WIN_INSTALL: min_w = 624; min_h = 474; break;
    case WIN_VAULT: min_w = 864; min_h = 474; break;
    case WIN_MEMORY: min_w = 400; min_h = 308; break;
    default: break;
    }
    p->min_w = bound(min_w, 1, p->w);
    p->min_h = bound(min_h, 1, p->h);
    p->x = large ? 44
                 : (id == WIN_SETTINGS || id == WIN_ABOUT ? 24
                    : id == WIN_TIME                      ? sw - p->w - 12
                                                          : sw - p->w - 72);
    p->y = large ? 24 : 12;
    if (id == WIN_OTA || id == WIN_DEVELOPMENT || id == WIN_PROVIDER || id == WIN_POWER_ACTIONS || id == WIN_TOOL_LOG || id == WIN_DOCK) {
      p->x = (sw-p->w)/2; p->y = (sh-p->h)/2;
    }
    if (id == WIN_SCREENSHOT || id == WIN_VIDEO || id == WIN_MEDIA || id == WIN_FILE_PICKER ||
        id == WIN_APP_REVIEW || id == WIN_REPLY_QUESTION) {
      p->x = (sw-p->w)/2; p->y = (sh-p->h)/2;
    }
    if (id == WIN_QUICK_LAUNCH) { p->x = (sw-p->w)/2; p->y = 12; }
    if (id == WIN_CLIPBOARD_HISTORY) { p->x = (sw-p->w)/2; p->y = 40; }
    if (id == WIN_CHARACTERS) { p->x = (sw-p->w)/2; p->y = 28; }
    if (id == WIN_CALCULATOR || id == WIN_COLOR_METER) { p->x = (sw-p->w)/2; p->y = (sh-p->h)/2; }
    if (id == WIN_THREAD_OPTIONS) { p->x = (sw-p->w)/2; p->y = 40; }
    if (id == WIN_NOTIFICATIONS) p->x = sw-p->w-12;
    p->x = bound(p->x,workspace.x,workspace.x+workspace.w-p->w);
    p->y = bound(p->y,workspace.y,workspace.y+workspace.h-p->h);
  }
  p->open = true;
  p->minimized = false;
  raise_window(id);
  if (file_picker_belongs_to(id)) {
    windows[WIN_FILE_PICKER].minimized = false;
    raise_window(WIN_FILE_PICKER);
  }
  desktop_invalidate();
}
void window_close(enum WinId id) {
  if (id == WIN_PROVIDER && !provider_close()) return;
  if (id == WIN_CONTENT && !app_view_can_close()) return;
  if (id == WIN_APP_REVIEW) app_review_close();
  if (id == WIN_TEXT_EDITOR && !text_editor_close()) return;
  if (id == WIN_WIFI && windows[id].open) linux_wifi_close();
  file_picker_window_closed(id);
  if (id == drag || id == adjust.window || windows_splitting()) windows_cancel_move();
  if ((id == WIN_QUICK_LAUNCH || id == WIN_CLIPBOARD_HISTORY || id == WIN_THREAD_OPTIONS ||
       id == WIN_CHARACTERS) && window_focus() == id)
    desktop_discard_input();
  if (id == WIN_MEMORY) {
    if (window_focus() == id && keyboard_visible()) keyboard_toggle();
    memory_view_close();
  }
  if (id == WIN_FILES) {
    if (window_focus() == id && files_editor()) desktop_discard_input();
    files_close();
  }
  if (id == WIN_FILE_TRANSFERS) files_transfers_close();
  if (id == WIN_VIDEO && window_focus() == id && video_view_editor()) video_view_end_edit();
  if (id == WIN_MEDIA) media_view_close();
  if (id == WIN_TIME) {
    if (window_focus() == id && keyboard_visible()) keyboard_toggle();
    clock_timer_close();
  }
  if (id == WIN_VNC_SHARE) vnc_share_close();
  if (id == WIN_YOURDESK_HOST) yourdesk_host_close();
  if (remote_viewer(id)) remote_viewer_close(remote_viewer(id));
  if (id == WIN_REPLY_QUESTION) {
    if (window_focus() == id) {
      if (reply_question_editor()) desktop_commit_input();
      desktop_discard_input();
      if (keyboard_visible()) keyboard_toggle();
    }
    reply_question_close();
  }
  if (id == fullscreen) fullscreen = WIN_NONE;
  windows[id].open = windows[id].minimized = false;
  windows[id].pinned = false;
  layers_dirty = true;
  windows[id].placement = WINDOW_FLOATING;
  for (int i = 0; i < switcher.count; ++i) {
    if (switcher.ids[i] != id) continue;
    --switcher.count;
    for (int j = i; j < switcher.count; ++j) switcher.ids[j] = switcher.ids[j+1];
    if (i < switcher.selected || switcher.selected == switcher.count) --switcher.selected;
    if (!switcher.count) switcher.scroll = (struct ScrollBarInput){0};
    break;
  }
  if (id == WIN_MONITOR) monitor_close();
  if (id == WIN_PLANS) plan_view_close();
  if (id == WIN_HARDWARE) hardware_close();
  if (id == WIN_GIT_STATUS) git_view_close();
  if (id == WIN_PRINT) print_view_close();
  if (id == WIN_POWER_PROFILE) power_profile_close();
  if (id == WIN_AUDIO_DEVICES) audio_devices_close();
  if (id == WIN_TOOL_LOG) tool_log_clear();
  if (id == WIN_QUICK_LAUNCH) quick_launch_close();
  if (id == WIN_CLIPBOARD_HISTORY) clipboard_view_close();
  if (id == WIN_CHARACTERS) character_view_close();
  if (id == WIN_CALCULATOR) calculator_close();
  if (id == WIN_THREAD_OPTIONS) thread_options_close();
  if (id == WIN_NOTIFICATIONS) notification_view_close();
  if (id == WIN_BLUETOOTH) bluetooth_close();
  if (id == WIN_CONTENT) app_view_close();
  if (id == WIN_TERMINAL) terminal_close(false);
  if (id == WIN_VAULT) vault_view_close();
  if (id == WIN_BROWSER) browser_close();
  desktop_invalidate();
}
static bool has(int x, int y, int a, int b, int w, int h) {
  return x >= a && x < a + w && y >= b && y < b + h;
}
enum WinId window_at(int x,int y) {
  const enum WinId *layers = window_layers();
  for (int i = WIN_COUNT-1; i >= 0; --i) {
    const struct Window *p = &windows[layers[i]];
    if (window_visible(p) && has(x,y,p->x,p->y,p->w,p->h)) return layers[i];
  }
  return WIN_NONE;
}

struct SplitGrip {
  enum SplitAxis axis;
  enum WinId before, after;
  struct ControlRect hit;
};

static bool split_pair(enum SplitAxis axis,int along,struct SplitGrip *grip) {
  int middle = split_position(axis), offset = SPLIT_GAP+2;
  bool cols = axis == SPLIT_COLUMNS;
  enum WinId before = cols ? window_at(middle-offset,along) : window_at(along,middle-offset);
  enum WinId after = cols ? window_at(middle+offset,along) : window_at(along,middle+offset);
  if (!placement_allowed(before) || !placement_allowed(after) ||
      !(tile_edges[windows[before].placement] & (cols ? EDGE_LEFT : EDGE_TOP)) ||
      !(tile_edges[windows[after].placement] & (cols ? EDGE_RIGHT : EDGE_BOTTOM)) ||
      (cols ? window_at(middle,along) : window_at(along,middle)) != WIN_NONE)
    return false;
  *grip = (struct SplitGrip){axis,before,after,
    cols ? (struct ControlRect){middle-12,along-22,24,44}
         : (struct ControlRect){along-22,middle-12,44,24}};
  return true;
}

static int split_grips(struct SplitGrip out[4]) {
  if (showing_desktop || window_fullscreen_id() != WIN_NONE ||
      windows[WIN_INSTALL].open || power_waiting() || screen_guard_active()) return 0;
  int tiled = 0;
  for (int i=0;i<WIN_COUNT && tiled<2;i++)
    if (window_visible(&windows[i]) && tile_edges[windows[i].placement]) ++tiled;
  if (tiled < 2) return 0;
  int count = 0;
  for (enum SplitAxis axis=SPLIT_COLUMNS;axis<SPLIT_AXES;axis++) {
    struct SplitRange limits = split_limits(axis);
    if (limits.first >= limits.last) continue;
    enum SplitAxis along = axis == SPLIT_COLUMNS ? SPLIT_ROWS : SPLIT_COLUMNS;
    struct SplitRange span = split_area(along);
    int middle = split_position(along);
    struct SplitGrip first, second, merged;
    bool has_first = split_pair(axis,span.first+(middle-span.first)/2,&first);
    bool has_second = split_pair(axis,middle+(span.last-middle)/2,&second);
    if (has_first && has_second && first.before == second.before && first.after == second.after &&
        split_pair(axis,span.first+(span.last-span.first)/2,&merged) &&
        merged.before == first.before && merged.after == first.after) {
      out[count++] = merged;
    } else {
      if (has_first) out[count++] = first;
      if (has_second) out[count++] = second;
    }
  }
  return count;
}

static bool split_available(enum SplitAxis axis,enum WinId owner) {
  struct SplitGrip grips[4];
  int count = split_grips(grips);
  for (int i=0;i<count;i++)
    if (grips[i].axis == axis && (owner == WIN_NONE || grips[i].before == owner || grips[i].after == owner))
      return true;
  return false;
}

static void apply_split(enum SplitAxis axis,int position) {
  struct SplitRange limits = split_limits(axis);
  if (limits.first > limits.last) return;
  int next = bound(position,limits.first,limits.last);
  if (next == split_position(axis)) return;
  remember_split(axis,next);
  for (int i=0;i<WIN_COUNT;i++) {
    struct Window *p = &windows[i];
    if (!p->open || !tile_edges[p->placement]) continue;
    struct RectBounds rect;
    if (placement_bounds(p,p->placement,&rect)) set_window_bounds(p,rect);
  }
  desktop_invalidate();
}

static size_t split_request(const char *request,char *reply,size_t capacity) {
  const char *number = strchr(request,'\t');
  enum SplitAxis axis = SPLIT_AXES;
  if (number && number-request == 7 && !memcmp(request,"columns",7)) axis = SPLIT_COLUMNS;
  if (number && number-request == 4 && !memcmp(request,"rows",4)) axis = SPLIT_ROWS;
  int written;
  if (axis == SPLIT_AXES) written = snprintf(reply,capacity,"E\tsplit\n");
  else {
    size_t count = strspn(number+1,"0123456789");
    unsigned percent = count && count <= 3 && !number[1+count] ? (unsigned)atoi(number+1) : 101u;
    if (percent > 100) written = snprintf(reply,capacity,"E\tsplit\n");
    else if (!split_available(axis,WIN_NONE)) written = snprintf(reply,capacity,"E\tadjacent\n");
    else {
      struct SplitRange span = split_area(axis);
      windows_cancel_move();
      apply_split(axis,span.first+(span.last-span.first)*(int)percent/100);
      written = snprintf(reply,capacity,"s\t%s\t%d\n",
                         axis == SPLIT_COLUMNS ? "columns" : "rows",split_position(axis));
    }
  }
  return written > 0 && (size_t)written < capacity ? (size_t)written : 0;
}

static bool grab_split(int x,int y) {
  struct SplitGrip grips[4];
  int count = split_grips(grips);
  if (!count) return false;
  enum WinId above = window_at(x,y);
  for (int i=0;i<count;i++) {
    const struct SplitGrip *g = &grips[i];
    int across = g->axis == SPLIT_COLUMNS ? x : y;
    bool handle = control_contains(g->hit,x,y) &&
                  (above == WIN_NONE || above == g->before || above == g->after);
    if (!handle && (above != WIN_NONE || abs(across-split_position(g->axis)) >= SPLIT_GAP)) continue;
    struct SplitGrip point;
    int along = g->axis == SPLIT_COLUMNS ? y : x;
    if (!handle && !split_pair(g->axis,along,&point)) continue;
    split_drag.axis = g->axis;
    split_drag.start = across;
    split_drag.preview = split_position(g->axis);
    desktop_invalidate();
    return true;
  }
  return false;
}

static void draw_split_handles(void) {
  struct SplitGrip grips[4];
  int count = split_grips(grips);
  for (int i=0;i<count;i++) {
    struct ControlRect r = grips[i].hit;
    bool cols = grips[i].axis == SPLIT_COLUMNS;
    int w = cols ? 12 : 32, h = cols ? 32 : 12;
    int x = r.x+(r.w-w)/2, y = r.y+(r.h-h)/2;
    unsigned tint = split_drag.axis == grips[i].axis ? ACCENT : 0x536675;
    linux_protect_retained_rect(x,y,w,h);
    rounded(x,y,w,h,6,tint);
    for (int dot=0;dot<3;dot++)
      rounded(x+(cols ? 5 : 8+dot*7),y+(cols ? 8+dot*7 : 5),2,2,1,0xf8fafc);
  }
  if (windows_splitting()) {
    struct RectBounds r = tile_area();
    bool cols = split_drag.axis == SPLIT_COLUMNS;
    int guide = split_drag.preview;
    int x = cols ? guide-1 : r.left, y = cols ? r.top : guide-1;
    int w = cols ? 3 : r.right-r.left, h = cols ? r.bottom-r.top : 3;
    linux_protect_retained_rect(x,y,w,h);
    rect(x,y,w,h,ACCENT);
  }
}

static unsigned edge_at(const struct Window *p, int x, int y) {
  if (p->placement == WINDOW_MAXIMIZED) return 0;
  unsigned edges = x < EDGE_GRAB ? EDGE_LEFT : x >= p->w - EDGE_GRAB ? EDGE_RIGHT : 0;
  if (y < EDGE_GRAB) edges |= EDGE_TOP;
  if (y >= p->h - EDGE_GRAB) edges |= EDGE_BOTTOM;
  return edges;
}
static void grab_window(enum WinId id, const struct Window *p, int x, int y, unsigned edges) {
  drag = id;
  dx = x;
  dy = y;
  resize_edges = edges;
  grabbed = window_bounds(p);
  drag_restore = p->placement == WINDOW_FLOATING ? grabbed : restore_bounds(p);
  title_dragged = false;
}
/* 內容矩形的四角都須落在同一個上層視窗完全不透明的視窗底色內。 */
static bool content_covered(const enum WinId *layers,int index) {
  const struct Window *p = &windows[layers[index]];
  int x = p->x + 2, y = p->y + 36, w = p->w - 4, h = p->h - 40;
  if (w <= 0 || h <= 0)
    return false;
  for (int i = index + 1; i < WIN_COUNT; ++i) {
    const struct Window *front = &windows[layers[i]];
    if (!front->open || front->minimized)
      continue;
    int left = x - front->x, right = front->x + front->w - (x + w);
    int top = y - front->y, bottom = front->y + front->h - (y + h);
    if (left < 0 || right < 0 || top < 0 || bottom < 0)
      continue;
    int dx = bound(WINDOW_RADIUS - (left < right ? left : right), 0, WINDOW_RADIUS);
    int dy = bound(WINDOW_RADIUS - (top < bottom ? top : bottom), 0, WINDOW_RADIUS);
    if (dx * dx + dy * dy <= WINDOW_RADIUS * WINDOW_RADIUS)
      return true;
  }
  return false;
}
bool window_content_visible(enum WinId id) {
  if ((unsigned)id >= WIN_COUNT || !window_visible(&windows[id]))
    return false;
  if (fullscreen != WIN_NONE && fullscreen == window_focus()) return id == fullscreen;
  const enum WinId *layers = window_layers();
  for (int i = WIN_COUNT - 1; i >= 0; i--)
    if (layers[i] == id)
      return !content_covered(layers,i);
  return false;
}
int windows_width(void) { return sw; }
int windows_height(void) { return sh; }
static void cover_window_image(const enum WinId *layers,int index,int x,int y,int w,int h) {
  struct RectBounds largest = {0};
  int largest_area = 0;
  for (int i = index + 1; i < WIN_COUNT; ++i) {
    const struct Window *front = &windows[layers[i]];
    if (!front->open || front->minimized)
      continue;
    /* 窗框上下緣可能會混入下層色彩。只取實心視窗底色的中央帶。 */
    struct RectBounds cover = {bound(front->x, x, x + w),
      bound(front->y + WINDOW_RADIUS, y, y + h),
      bound(front->x + front->w, x, x + w),
      bound(front->y + front->h - WINDOW_RADIUS, y, y + h)};
    if (cover.left >= cover.right || cover.top >= cover.bottom)
      continue;
    int area = (cover.right - cover.left) * (cover.bottom - cover.top);
    if (area > largest_area) {
      largest = cover;
      largest_area = area;
    }
  }
  linux_image_occlusion(largest.left, largest.top, largest.right, largest.bottom);
}
static struct ControlRect pin_button(const struct Window *p) {
  return (struct ControlRect){p->w-150,4,32,27};
}
static struct ControlRect title_button(const struct Window *p,enum WindowAction action) {
  if (action == WINDOW_ACTION_ZOOM) return (struct ControlRect){p->w-117,4,37,27};
  if (action == WINDOW_ACTION_MINIMIZE) return (struct ControlRect){p->w-80,4,38,27};
  return (struct ControlRect){p->w-42,4,36,27};
}
static void title_hint(const struct Window *p,enum WindowAction action,unsigned hint) {
  struct ControlRect box = title_button(p,action);
  box.x += p->x;
  box.y += p->y;
  control_hint(box,hint);
}
static void draw_frame(enum WinId id, const struct Window *p, unsigned title_fill, bool controls) {
  struct RectBounds body = {p->x, p->y + WINDOW_RADIUS, p->x + p->w,
                            p->y + p->h - WINDOW_RADIUS};
  struct RectBounds content = {p->x + 2, p->y + 36, p->x + p->w - 2,
                               p->y + p->h - 4};
  /* Chrome 與 App 自行填滿內容區，包含載入中或失敗時的底色。 */
  bool fills_content = id == WIN_BROWSER || id == WIN_CONTENT;
  draw_rounded(p->x - 1, p->y - 1, p->w + 2, p->h + 2, 11, LINE, &body);
  draw_rounded(p->x, p->y, p->w, p->h, WINDOW_RADIUS, BG, fills_content ? &content : NULL);
  rounded(p->x, p->y, p->w, 35, 10, title_fill);
  rect(p->x, p->y + 23, p->w, 12, title_fill);
  rect(p->x, p->y + 34, p->w, 1, LINE);
  bool modal_child = file_picker_belongs_to(id);
  bool pin_icon = controls && window_can_pin(id) && !modal_child;
  int title_inset = pin_icon ? 154 : !controls ? 14 : modal_child ? 48 : 120;
  row_label(p->x+14,p->y,p->w-title_inset-14,34,window_title(id),INK,1,false);
  if (!controls) return;
  if (pin_icon) {
    struct ControlRect button = pin_button(p);
    int x = p->x+button.x, y = p->y+button.y;
    rounded(x,y,button.w,button.h,7,p->pinned ? TINT : PAPER);
    linux_icon(IC_PIN,x+8,y+5,16,p->pinned ? ACCENT : DIM,0);
    control_hint((struct ControlRect){x,y,button.w,button.h},p->pinned ? T_window_unpin : T_window_pin);
  }
  if (!modal_child) {
    title_hint(p,WINDOW_ACTION_ZOOM,p->placement != WINDOW_FLOATING ? T_window_restore : T_window_maximize);
    title_hint(p,WINDOW_ACTION_MINIMIZE,T_window_minimize);
    rounded(p->x + p->w - 113, p->y + 4, 32, 27, 7, 0xaacfb4);
    linux_icon(p->placement != WINDOW_FLOATING ? IC_RESTORE : IC_MAXIMIZE, p->x + p->w - 106,
               p->y + 8, 18, 0x31553b, 0);
    rounded(p->x + p->w - 76, p->y + 4, 32, 27, 7, 0xf1ce76);
    linux_icon(IC_MINIMIZE, p->x + p->w - 69, p->y + 8, 18, 0x594b2a, 0);
  }
  title_hint(p,WINDOW_ACTION_CLOSE,T_window_close);
  rounded(p->x + p->w - 39, p->y + 4, 32, 27, 7, 0xef9d96);
  linux_icon(IC_CLOSE, p->x + p->w - 32, p->y + 8, 18, 0x603532, 0);
  if (drag == id && resize_edges) {
    if (resize_edges & EDGE_LEFT) rect(p->x, p->y + 10, 2, p->h - 20, ACCENT);
    if (resize_edges & EDGE_RIGHT) rect(p->x + p->w - 2, p->y + 10, 2, p->h - 20, ACCENT);
    if (resize_edges & EDGE_TOP) rect(p->x + 10, p->y, p->w - 20, 2, ACCENT);
    if (resize_edges & EDGE_BOTTOM) rect(p->x + 10, p->y + p->h - 2, p->w - 20, 2, ACCENT);
  }
}
void windows_draw_power_wait(int width, int height) {
  struct Window p = {.w = 340, .h = 168};
  p.x = (width - p.w) / 2;
  p.y = (height - p.h) / 2;
  draw_frame(WIN_POWER_ACTIONS, &p, NAV, false);
  linux_viewport(p.x + 2, p.y + 36, p.x + 2, p.y + 36, p.w - 4, p.h - 40);
  power_wait_draw(p.w - 4);
  linux_viewport(0, 0, 0, 0, 0, 0);
}
static bool minimized_tile_visible(enum WinId id) {
  return windows[id].open && windows[id].minimized &&
         ((sw == workspace.w && sh == workspace.h) || !shell_dock_restores(id));
}

static struct ControlRect minimized_tile(int index) {
  int columns = (workspace.w-22+4)/116;
  if (columns < 1) columns = 1;
  int left = workspace.x+14+(index%columns)*116;
  int y = workspace.y+workspace.h-36-(index/columns)*35;
  return (struct ControlRect){left,y,112,32};
}
enum WinId windows_minimized_at(int x,int y,struct ControlRect *target) {
  int index = 0;
  for (enum WinId id = 0; id < WIN_COUNT; ++id) {
    if (!minimized_tile_visible(id)) continue;
    struct ControlRect box = minimized_tile(index++);
    if (!control_contains(box,x,y)) continue;
    if (target) *target = box;
    return id;
  }
  return WIN_NONE;
}

static void draw_geometry_outline(struct RectBounds r) {
  linux_protect_retained_regions();
  int w = r.right-r.left, h = r.bottom-r.top;
  rect(r.left,r.top,w,3,ACCENT);
  rect(r.left,r.bottom-3,w,3,ACCENT);
  rect(r.left,r.top+3,3,h-6,ACCENT);
  rect(r.right-3,r.top+3,3,h-6,ACCENT);
}

static void draw_keyboard_adjustment(void) {
  draw_geometry_outline(adjust.preview);
  if (sw < 36 || sh < 88) return;
  char summary[128];
  snprintf(summary,sizeof summary,"%s   %d × %d",tr(adjust.resize ? T_window_resize : T_window_move),
           adjust.preview.right-adjust.preview.left,adjust.preview.bottom-adjust.preview.top);
  const char *arrows = tr(T_window_adjust_arrows), *confirm = tr(T_window_adjust_confirm);
  int width = text_width(summary);
  if (text_width(arrows) > width) width = text_width(arrows);
  if (text_width(confirm) > width) width = text_width(confirm);
  width = bound(width+24,36,sw-12);
  int x = (sw-width)/2;
  control_card(x,8,width,77);
  row_label(x+12,12,width-24,26,summary,INK,1,false);
  row_label(x+12,37,width-24,21,arrows,DIM,1,false);
  row_label(x+12,58,width-24,21,confirm,DIM,1,false);
}

void windows_draw(void (*content)(enum WinId, int, int)) {
  enum WinId focus = window_focus();
  const enum WinId *layers = window_layers();
  for (int i = 0; i < WIN_COUNT; i++) {
    enum WinId id = layers[i];
    const struct Window *p = &windows[id];
    if (!window_visible(p))
      continue;
    control_hint_owner(id);
    linux_protect_retained_rect(p->x-1,p->y-1,p->w+2,p->h+2);
    draw_frame(id, p, id == focus ? NAV : ROW_SURFACE, true);
    int x = p->x + 2, y = p->y + 36, w = p->w - 4, h = p->h - 40;
    bool draws_image = id == WIN_BROWSER || id == WIN_CONTENT || (id == WIN_FILES && files_image_visible());
    if (draws_image && content_covered(layers,i)) {
      /* 客體仍接收新尺寸與畫格。3D 場景則保留原本的渲染回呼。 */
      if (id != WIN_CONTENT || app_view_prepare_web(w, h))
        continue;
    }
    linux_viewport(x, y, x, y, w, h);
    if (draws_image && i < WIN_COUNT - 1)
      cover_window_image(layers,i,x,y,w,h);
    content(id, w, h);
    if (draws_image && i < WIN_COUNT - 1)
      linux_image_occlusion(0, 0, 0, 0);
    linux_viewport(0, 0, 0, 0, 0, 0);
  }
  control_hint_owner(WIN_NONE);
  int index = 0;
  for (int i = 0; i < WIN_COUNT; i++)
    if (minimized_tile_visible(i)) {
      struct ControlRect r = minimized_tile(index++);
      linux_protect_retained_regions();
      rounded(r.x,r.y,r.w,r.h,8,0xd2d9d5);
      label(r.x+8,r.y+8,window_title(i),INK,1,r.x+r.w-4);
    }
  draw_split_handles();
  if (windows_adjusting()) draw_keyboard_adjustment();
  else if (drag != WIN_NONE && snap_preview != WINDOW_FLOATING) {
    struct RectBounds preview;
    if (placement_bounds(&windows[drag],snap_preview,&preview)) draw_geometry_outline(preview);
  }
}
bool windows_press(int x, int y,
                   void (*content)(enum WinId, int, int, int, int)) {
  enum WinId minimized = windows_minimized_at(x,y,NULL);
  if (minimized != WIN_NONE) {
    window_activate(minimized);
    return true;
  }
  if (grab_split(x,y)) return true;
  enum WinId id = window_at(x,y);
  if (id != WIN_NONE) {
    const struct Window *p = &windows[id];
    int xx = x - p->x, yy = y - p->y;
    if (file_picker_belongs_to(id)) {
      if (control_contains(title_button(p,WINDOW_ACTION_CLOSE),xx,yy)) window_close(id);
      else window_open(WIN_FILE_PICKER);
      return true;
    }
    raise_window(id);
    if (window_can_pin(id) && control_contains(pin_button(p),xx,yy)) {
      windows_title_action(id,WINDOW_ACTION_PIN);
      return true;
    }
    const enum WindowAction actions[] = {WINDOW_ACTION_CLOSE,WINDOW_ACTION_MINIMIZE,WINDOW_ACTION_ZOOM};
    for (size_t i=0; i<sizeof actions/sizeof *actions; ++i) {
      if (!control_contains(title_button(p,actions[i]),xx,yy)) continue;
      windows_title_action(id,actions[i]);
      return true;
    }
    unsigned edges = edge_at(p, xx, yy);
    if (edges) {
      grab_window(id, p, x, y, edges);
    } else if (yy < 35) grab_window(id,p,x,y,0);
    else
      content(id, xx - 2, yy - 36, p->w - 4, p->h - 40);
    return true;
  }
  return false;
}
bool windows_title_hold_at(int x,int y) {
  if (drag == WIN_NONE || resize_edges || title_dragged || window_focus() != drag ||
      abs(x-dx) >= DRAG_THRESHOLD || abs(y-dy) >= DRAG_THRESHOLD) return false;
  const struct Window *p = &windows[drag];
  return y >= p->y && y < p->y+35 && window_at(x,y) == drag;
}
enum WindowContext windows_context(int x, int y, bool (*content)(enum WinId, int, int, int, int)) {
  enum WinId id = window_at(x,y);
  if (id != WIN_NONE) {
    const struct Window *p = &windows[id];
    if (file_picker_belongs_to(id)) { window_open(WIN_FILE_PICKER); return WINDOW_CONTEXT_CONTENT; }
    if (y-p->y < 35) {
      raise_window(id);
      return WINDOW_CONTEXT_TITLE;
    }
    if (has(x, y, p->x + 2, p->y + 36, p->w - 4, p->h - 40) &&
        content(id, x - p->x - 2, y - p->y - 36, p->w - 4, p->h - 40))
      raise_window(id);
    return WINDOW_CONTEXT_CONTENT;
  }
  return WINDOW_CONTEXT_NONE;
}

static enum WindowPlacement placement_at(const struct Window *p, int x, int y) {
  enum WindowPlacement placement = WINDOW_FLOATING;
  bool left = x < SNAP_DISTANCE, right = x >= sw-SNAP_DISTANCE;
  bool top = y < SNAP_DISTANCE, bottom = y >= sh-SNAP_DISTANCE;
  bool near_left = x < SNAP_CORNER, near_right = x >= sw-SNAP_CORNER;
  bool near_top = y < SNAP_CORNER, near_bottom = y >= sh-SNAP_CORNER;
  enum WindowPlacement corner = WINDOW_FLOATING;
  if ((left && near_top) || (top && near_left)) corner = WINDOW_TOP_LEFT;
  else if ((right && near_top) || (top && near_right)) corner = WINDOW_TOP_RIGHT;
  else if ((left && near_bottom) || (bottom && near_left)) corner = WINDOW_BOTTOM_LEFT;
  else if ((right && near_bottom) || (bottom && near_right)) corner = WINDOW_BOTTOM_RIGHT;
  struct RectBounds rect;
  if (corner != WINDOW_FLOATING && placement_bounds(p,corner,&rect)) return corner;
  if (y < SNAP_DISTANCE) placement = WINDOW_MAXIMIZED;
  else if (left) placement = WINDOW_LEFT;
  else if (right) placement = WINDOW_RIGHT;
  if (placement != WINDOW_FLOATING && placement_bounds(p,placement,&rect)) return placement;
  return WINDOW_FLOATING;
}

bool window_resizing(enum WinId id) { return id != WIN_NONE && drag == id && resize_edges; }

void windows_cancel_move(void) {
  if (drag == WIN_NONE && !windows_adjusting() && !windows_splitting()) return;
  adjust.window = WIN_NONE;
  drag = WIN_NONE;
  snap_preview = WINDOW_FLOATING;
  split_drag.axis = SPLIT_AXES;
  desktop_invalidate();
}

bool windows_adjusting(void) { return adjust.window != WIN_NONE; }
bool windows_splitting(void) { return split_drag.axis != SPLIT_AXES; }

void windows_title_action(enum WinId id, enum WindowAction action) {
  if (id == WIN_NONE || id != window_focus() || power_waiting() || screen_guard_active()) return;
  struct Window *p = &windows[id];
  switch (action) {
  case WINDOW_ACTION_MOVE: case WINDOW_ACTION_RESIZE: {
    if (window_fullscreen_id() != WIN_NONE) return;
    windows_cancel_move();
    struct Window preview = *p;
    if (p->placement != WINDOW_FLOATING) restore_window(&preview);
    fit_workspace(&preview);
    adjust.window = id;
    adjust.initial = adjust.preview = window_bounds(&preview);
    adjust.edges = 0;
    adjust.resize = action == WINDOW_ACTION_RESIZE;
    desktop_invalidate();
    break;
  }
  case WINDOW_ACTION_ZOOM:
    if (place_window(p,p->placement == WINDOW_FLOATING ? WINDOW_MAXIMIZED : WINDOW_FLOATING,window_bounds(p)))
      desktop_invalidate();
    break;
  case WINDOW_ACTION_MINIMIZE:
    window_minimize(id);
    break;
  case WINDOW_ACTION_PIN: window_set_pinned(id,!p->pinned); break;
  case WINDOW_ACTION_CLOSE:
    window_close(id);
    if (!p->open) {
      desktop_discard_input();
      if (keyboard_visible()) keyboard_toggle();
    }
    break;
  case WINDOW_ACTION_TILE:
  case WINDOW_ACTION_COUNT: break;
  }
}

static void adjust_axis(int *start, int *end, int lower, int size, int minimum, int delta,
                        unsigned near, unsigned far) {
  int upper = lower+size;
  if (!adjust.resize) {
    int width = *end-*start;
    *start = bound(*start+delta,lower,upper-width);
    *end = *start+width;
    return;
  }
  if (!(adjust.edges & (near|far))) adjust.edges |= delta < 0 ? near : far;
  if (minimum > size) minimum = size;
  if (adjust.edges & near) *start = bound(*start+delta,lower,*end-minimum);
  else *end = bound(*end+delta,*start+minimum,upper);
}

void windows_adjust_key(unsigned key, bool down, bool fine) {
  if (!windows_adjusting() || !down) return;
  struct Window *p = &windows[adjust.window];
  if (key == KEY_ESCAPE || key == KEY_ENTER || key == KEY_KP_ENTER) {
    struct RectBounds before = adjust.initial, after = adjust.preview;
    if (key != KEY_ESCAPE && (before.left != after.left || before.top != after.top ||
        before.right != after.right || before.bottom != after.bottom)) {
      set_window_bounds(p,after);
      p->placement = WINDOW_FLOATING;
    }
    windows_cancel_move();
    return;
  }
  int step = fine ? 1 : 16;
  if (key == KEY_LEFT || key == KEY_RIGHT)
    adjust_axis(&adjust.preview.left,&adjust.preview.right,workspace.x,workspace.w,p->min_w,
                key == KEY_LEFT ? -step : step,EDGE_LEFT,EDGE_RIGHT);
  else if (key == KEY_UP || key == KEY_DOWN)
    adjust_axis(&adjust.preview.top,&adjust.preview.bottom,workspace.y,workspace.h,p->min_h,
                key == KEY_UP ? -step : step,EDGE_TOP,EDGE_BOTTOM);
  else return;
  desktop_invalidate();
}

bool windows_place_key(unsigned key, bool down) {
  enum WinId id = window_focus();
  if (id == WIN_NONE) return false;
  enum WindowPlacement placement;
  switch (key) {
    case KEY_LEFT: placement = WINDOW_LEFT; break;
    case KEY_RIGHT: placement = WINDOW_RIGHT; break;
    case KEY_UP: placement = WINDOW_MAXIMIZED; break;
    case KEY_DOWN: placement = WINDOW_FLOATING; break;
    case KEY_1: placement = WINDOW_TOP_LEFT; break;
    case KEY_2: placement = WINDOW_TOP_RIGHT; break;
    case KEY_3: placement = WINDOW_BOTTOM_LEFT; break;
    case KEY_4: placement = WINDOW_BOTTOM_RIGHT; break;
    default: return false;
  }
  if (down) window_place(id,placement);
  return true;
}

bool windows_split_key(unsigned key,bool down,bool fine) {
  enum SplitAxis axis;
  int sign;
  switch (key) {
  case KEY_LEFT: axis = SPLIT_COLUMNS; sign = -1; break;
  case KEY_RIGHT: axis = SPLIT_COLUMNS; sign = 1; break;
  case KEY_UP: axis = SPLIT_ROWS; sign = -1; break;
  case KEY_DOWN: axis = SPLIT_ROWS; sign = 1; break;
  default: return false;
  }
  enum WinId owner = window_focus();
  if (owner == WIN_NONE || !split_available(axis,owner)) return false;
  if (down) apply_split(axis,split_position(axis)+sign*(fine ? 1 : 16));
  return true;
}

bool windows_move(int x, int y, bool down) {
  if (windows_splitting()) {
    enum SplitAxis axis = split_drag.axis;
    struct SplitRange limits = split_limits(axis);
    if (limits.first > limits.last || !split_available(axis,WIN_NONE)) {
      windows_cancel_move();
      return true;
    }
    int across = axis == SPLIT_COLUMNS ? x : y;
    int next = bound(split_position(axis)+across-split_drag.start,limits.first,limits.last);
    if (down) {
      if (next != split_drag.preview) {
        split_drag.preview = next;
        desktop_invalidate();
      }
    } else {
      apply_split(axis,next);
      windows_cancel_move();
    }
    return true;
  }
  if (drag == WIN_NONE)
    return false;
  struct Window *p = &windows[drag];
  if (!p->open || p->minimized) {
    windows_cancel_move();
    return true;
  }
  int delta_x = x - dx, delta_y = y - dy;
  if (resize_edges) {
    int left = grabbed.left, top = grabbed.top, right = grabbed.right, bottom = grabbed.bottom;
    int min_w = bound(p->min_w,1,right-left), min_h = bound(p->min_h,1,bottom-top);
    if (resize_edges & EDGE_LEFT) left = bound(left + delta_x, workspace.x, right - min_w);
    if (resize_edges & EDGE_TOP) top = bound(top + delta_y, workspace.y, bottom - min_h);
    if (resize_edges & EDGE_RIGHT)
      right = bound(right + delta_x, left + min_w, workspace.x+workspace.w);
    if (resize_edges & EDGE_BOTTOM)
      bottom = bound(bottom + delta_y, top + min_h, workspace.y+workspace.h);
    struct RectBounds current = window_bounds(p);
    if (left != current.left || top != current.top || right != current.right || bottom != current.bottom) {
      p->placement = WINDOW_FLOATING;
      set_window_bounds(p,(struct RectBounds){left,top,right,bottom});
    }
  } else if (down) {
    if (abs(delta_x) >= DRAG_THRESHOLD || abs(delta_y) >= DRAG_THRESHOLD) title_dragged = true;
    if (!title_dragged) return true;
    if (p->placement != WINDOW_FLOATING) {
      restore_window(p);
      int anchor = (dx-grabbed.left)*p->w/(grabbed.right-grabbed.left);
      p->x = x-anchor;
      p->y = y-(dy-grabbed.top);
      fit_workspace(p);
      dx = x;
      dy = y;
      grabbed = window_bounds(p);
      delta_x = delta_y = 0;
    }
    p->x = bound(grabbed.left+delta_x,workspace.x,workspace.x+workspace.w-p->w);
    p->y = bound(grabbed.top+delta_y,workspace.y,workspace.y+workspace.h-p->h);
    snap_preview = placement_at(p,x,y);
  } else if (title_dragged) {
    enum WindowPlacement placement = placement_at(p,x,y);
    if (placement != WINDOW_FLOATING) place_window(p,placement,drag_restore);
  }
  if (!down) windows_cancel_move();
  return true;
}

bool windows_switcher_active(void) { return switcher.count > 0; }

bool windows_switcher_available(void) {
  for (int id = 0; id < WIN_COUNT; ++id)
    if (windows[id].open) return true;
  return false;
}

void windows_switcher_open(bool hold_alt,bool reverse) {
  if (power_waiting() || screen_guard_active() || sh < SWITCHER_HEADER+SWITCHER_ROW+30) return;
  if (windows_switcher_active()) return;
  enum WinId focus = window_focus();
  if (focus != WIN_NONE) switcher.ids[switcher.count++] = focus;
  for (int i = WIN_COUNT-1; i >= 0; --i) {
    enum WinId id = order[i];
    if (id != focus && windows[id].open) switcher.ids[switcher.count++] = id;
  }
  if (!switcher.count) return;
  windows_cancel_move();
  switcher.hold_alt = hold_alt;
  switcher.first = 0;
  switcher.selected = hold_alt && focus != WIN_NONE && switcher.count > 1 ?
                      (reverse ? switcher.count-1 : 1) : 0;
  switcher.scroll = (struct ScrollBarInput){0};
  desktop_invalidate();
}

void windows_switcher_cancel(void) {
  if (!windows_switcher_active()) return;
  switcher.count = 0;
  switcher.scroll = (struct ScrollBarInput){0};
  desktop_invalidate();
}

struct SwitcherLayout {
  struct ControlRect panel, close;
  struct ListView list;
  struct ScrollBar bar;
};

static struct SwitcherLayout switcher_layout(void) {
  int width = bound(sw-24,1,470);
  int rows = bound((sh-SWITCHER_HEADER-SWITCHER_FOOT-24)/SWITCHER_ROW,1,8);
  if (rows > switcher.count) rows = switcher.count;
  int height = SWITCHER_HEADER+rows*SWITCHER_ROW+SWITCHER_FOOT;
  struct ControlRect box = {(sw-width)/2,(sh-height)/2,width,height};
  int gutter = switcher.count > rows ? 24 : 0;
  struct ListView list = list_view((struct ControlRect){box.x+10,box.y+SWITCHER_HEADER,
                                   box.w-20-gutter,rows*SWITCHER_ROW},SWITCHER_ROW);
  int last = (int)scroll_last((size_t)switcher.count,(size_t)rows);
  switcher.first = bound(switcher.first,0,last);
  switcher.first = bound(switcher.first,switcher.selected-rows+1,switcher.selected);
  return (struct SwitcherLayout){
    box,
    {box.x+box.w-37,box.y+7,28,28},
    list,
    scroll_bar((struct ControlRect){box.x+box.w-29,list.area.y,20,list.area.h},
               (size_t)switcher.count,(size_t)rows,(size_t)switcher.first)
  };
}

bool windows_switcher_close_hit(int x,int y,struct ControlRect *target) {
  if (!windows_switcher_active()) return false;
  struct ControlRect close = switcher_layout().close;
  if (!control_contains(close,x,y)) return false;
  *target = close;
  return true;
}

static void switcher_choose(int index) {
  int previous = switcher.first;
  switcher.selected = bound(index,0,switcher.count-1);
  switcher_layout();
  if (previous != switcher.first) scroll_bar_show(&switcher.scroll,hal.millis());
  desktop_invalidate();
}

static void switcher_activate(int index) {
  const enum WinId id = switcher.ids[index];
  windows_switcher_cancel();
  window_activate(id);
}

static enum Icon switcher_icon(enum WinId id) {
  switch (id) {
  case WIN_FILES: case WIN_FILE_PICKER: return IC_FOLDER;
  case WIN_FILE_TRANSFERS: return IC_COPY;
  case WIN_VIDEO: case WIN_MEDIA: return IC_PLAY;
  case WIN_VNC_SHARE: return IC_MONITOR;
  case WIN_YOURDESK: return IC_MONITOR;
  case WIN_YOURDESK_HOST: return IC_LINK;
  case WIN_VNC_VIEWER: return IC_LINK;
  case WIN_APPS: case WIN_CONTENT: case WIN_APP_REVIEW: return IC_APPS;
  case WIN_TEXT_EDITOR: return IC_FILE;
  case WIN_TERMINAL: case WIN_CONSOLE: return IC_CONSOLE;
  case WIN_BROWSER: return IC_BROWSER;
  case WIN_MONITOR: return IC_MONITOR;
  case WIN_PLANS: return IC_PLAN;
  case WIN_NOTIFICATIONS: return IC_BELL;
  case WIN_THREAD_OPTIONS: case WIN_REPLY_QUESTION: return IC_CHAT;
  case WIN_DOCK: return IC_SETTINGS;
  case WIN_MOUSE: return IC_MOUSE;
  case WIN_MOUSE_KEYS: return IC_KEYBOARD;
  case WIN_KEY_REPEAT: case WIN_SLOW_KEYS: case WIN_BOUNCE_KEYS: case WIN_STICKY_KEYS: return IC_KEYBOARD;
  case WIN_STARTUP_APPS: return IC_APPS;
  case WIN_POWER_PROFILE: return IC_POWER;
  case WIN_AUDIO_DEVICES: return IC_VOICE;
  case WIN_CLIPBOARD_HISTORY: return IC_PASTE;
  case WIN_CHARACTERS: return IC_CHARACTERS;
  case WIN_CALCULATOR: return IC_CALCULATOR;
  case WIN_COLOR_METER: return IC_COLOR_METER;
  case WIN_GIT_STATUS: return IC_BRANCH;
  case WIN_PRINT: return IC_PRINTER;
  case WIN_SETTINGS: return IC_SETTINGS;
  case WIN_VAULT: return IC_LOCK;
  case WIN_MEMORY: return IC_BOOKMARK;
  default: return IC_RESTORE;
  }
}

void windows_switcher_draw(void) {
  if (!windows_switcher_active()) return;
  struct SwitcherLayout layout = switcher_layout();
  struct ControlRect box = layout.panel;
  linux_protect_retained_regions();
  rounded(box.x,box.y+3,box.w,box.h,10,CONTROL_EDGE);
  control_card(box.x,box.y,box.w,box.h);
  row_label(box.x+14,box.y,box.w-58,SWITCHER_HEADER,tr(T_window_switcher),INK,1,false);
  control_icon_face(layout.close,IC_CLOSE,false);
  for (int i = 0; i < layout.list.rows; ++i) {
    int index = switcher.first+i;
    enum WinId id = switcher.ids[index];
    struct ControlRect row = list_view_row(layout.list,i);
    list_view_row_draw(row,index == switcher.selected,index%2 != 0);
    linux_icon(switcher_icon(id),row.x+10,row.y+10,20,ACCENT,0);
    int end = row.x+row.w-10;
    if (windows[id].pinned) {
      end -= 18;
      linux_icon(IC_PIN,end,row.y+12,16,ACCENT,0);
      end -= 6;
    }
    if (windows[id].minimized) {
      const char *state = tr(T_window_minimized);
      int width = text_width(state);
      row_label(end-width,row.y,width,row.h,state,DIM,1,false);
      end -= width+10;
    }
    row_label(row.x+42,row.y,end-row.x-42,row.h,window_title(id),INK,1,false);
  }
  scroll_bar_draw(layout.bar,&switcher.scroll);
}

bool windows_switcher_key(unsigned key,bool down,bool alt,bool reverse) {
  if (!windows_switcher_active()) return false;
  if (!down) {
    if (switcher.hold_alt && !alt && (key == KEY_LEFT_ALT || key == KEY_RIGHT_ALT))
      switcher_activate(switcher.selected);
    return true;
  }
  if (key == KEY_ESCAPE) windows_switcher_cancel();
  else if (key == KEY_ENTER || key == KEY_KP_ENTER) switcher_activate(switcher.selected);
  else if (key == KEY_HOME || key == KEY_END)
    switcher_choose(key == KEY_HOME ? 0 : switcher.count-1);
  else if (key == KEY_TAB || key == KEY_LEFT || key == KEY_RIGHT || key == KEY_UP || key == KEY_DOWN) {
    bool backward = key == KEY_UP || key == KEY_LEFT || (key == KEY_TAB && reverse);
    switcher_choose((switcher.selected+switcher.count+(backward ? -1 : 1))%switcher.count);
  }
  return true;
}

static void switcher_scroll_to(size_t first,int rows) {
  switcher.first = (int)first;
  switcher.selected = bound(switcher.selected,switcher.first,switcher.first+rows-1);
  desktop_invalidate();
}

void windows_switcher_tap(int x,int y) {
  struct SwitcherLayout layout = switcher_layout();
  if (!control_contains(layout.panel,x,y) || control_contains(layout.close,x,y)) {
    windows_switcher_cancel();
    return;
  }
  size_t first = (size_t)switcher.first;
  if (scroll_bar_press(layout.bar,&switcher.scroll,x,y,hal.millis(),&first)) {
    switcher_scroll_to(first,layout.list.rows);
    return;
  }
  int row = list_view_hit(layout.list,x,y);
  if (row >= 0) switcher_activate(switcher.first+row);
}

void windows_switcher_scroll(int x,int y,int lines) {
  struct SwitcherLayout layout = switcher_layout();
  if (!layout.bar.last || !control_contains(layout.panel,x,y)) return;
  scroll_bar_show(&switcher.scroll,hal.millis());
  switcher_scroll_to(scroll_step((size_t)switcher.first,layout.bar.last,lines),layout.list.rows);
}

void windows_switcher_hover(int x,int y) {
  struct SwitcherLayout layout = switcher_layout();
  if (scroll_bar_hover(layout.bar,&switcher.scroll,x,y,hal.millis())) desktop_invalidate();
}

bool windows_switcher_motion(int y,bool down) {
  if (!switcher.scroll.dragging) return false;
  struct SwitcherLayout layout = switcher_layout();
  size_t first = (size_t)switcher.first;
  if (scroll_bar_motion(layout.bar,&switcher.scroll,y,down,hal.millis(),&first))
    switcher_scroll_to(first,layout.list.rows);
  return true;
}

void windows_switcher_tick(uint64_t now) {
  if (windows_switcher_active() && scroll_bar_tick(&switcher.scroll,now)) desktop_invalidate();
}
