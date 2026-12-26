#define _POSIX_C_SOURCE 200809L
#include "windows.h"
#include "desktop_policy.h"
#include "../../kernel/messages.h"
#include "../display/host-display.h"
#include "quick-launch.h"
#include "../input/clipboard-view.h"
#include "../clock/clock-timer.h"
#include "../input/character-view.h"
#include "../apps/calculator-view.h"
#include "notification-view.h"
#include "../apps/video-view.h"
#include "../apps/media-view.h"
#include "../sharing/vnc-share.h"
#include "../sharing/vnc-viewer.h"
#include "../sharing/remote-viewer.h"
#include "../sharing/yourdesk.h"
#include "../apps/print-view.h"
#include "power-profile-view.h"
#include "../audio/audio-devices-view.h"
#include "../files/file-picker.h"
#include "../apps/app-review.h"
#include "../display/screenshot.h"
#include "../apps/text-editor.h"
#include "../installer/development.h"
#include "../files/files-view.h"
#include "../apps/svn-view.h"
#include "../apps/git-view.h"
#include "../agent/plan-view.h"
#include "../agent/reply-question.h"
#include "../agent/tool-log.h"
#include "../agent/tool-catalog.h"
#include "../installer/provider-view.h"
#include "../monitor/monitor-view.h"
#include "../monitor/hardware-view.h"
#include "../connectivity/bluetooth-view.h"
#include "../apps/app-view.h"
#include "../apps/app-document.h"
#include "../terminal/terminal.h"
#include "../apps/vault-view.h"
#include "../agent/memory-view.h"
#include "../browser/client.h"
#include "../ui/icons.h"
#include "power.h"
#include "../ui/coverage.h"
#include "../ui/font.h"
#include "../ui/collection.h"
#include "../input/keyboard.h"
#include "strings.h"
#include "../ui/surface.h"
#include "shell-menu.h"
#include "../display/display-motion.h"
#include "desktop-design.h"
#include "../ui/theme-runtime.h"
#include "../../kernel/kernel.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <limits.h>
#include <time.h>
#include <sys/stat.h>
#include <unistd.h>
static struct Window windows[WIN_COUNT];
enum { WINDOW_WORDS = (WIN_COUNT+63)/64 };
static uint64_t open_windows[WINDOW_WORDS];
static enum WinId order[WIN_COUNT], drag = WIN_NONE;
static enum WinId visual_order[WIN_COUNT];
static bool layers_dirty = true;
enum { LOCKER_ANIMATION_MS=280 };
static struct {
  bool open,animating;
  int first,selected;
  enum WinId moving;
  struct ControlRect origin;
  uint64_t started;
  struct ScrollBarInput scroll;
} locker;
static const struct { const char *key; bool pinnable; } window_specs[WIN_COUNT] = {
  [WIN_WIFI]={"wifi",false}, [WIN_POWER]={"battery",false}, [WIN_TIME]={"clock",true},
  [WIN_APPS]={"apps",true}, [WIN_CONSOLE]={"console",true}, [WIN_INPUT]={"input",false},
  [WIN_VOICE]={"voice",false}, [WIN_LANGUAGE]={"language",false}, [WIN_ACCOUNT]={"account",false},
  [WIN_USAGE]={"usage",true}, [WIN_SETTINGS]={"settings",false}, [WIN_ABOUT]={"about",false},
  [WIN_CONTENT]={"app",true}, [WIN_CONTENT_2]={"app2",true},
  [WIN_CONTENT_3]={"app3",true}, [WIN_CONTENT_4]={"app4",true}, [WIN_PLANS]={"plans",true}, [WIN_TERMINAL]={"terminal",true},
  [WIN_BROWSER]={"browser",true}, [WIN_MONITOR]={"monitor",true}, [WIN_VOLUME]={"volume",false},
  [WIN_DISPLAY]={"display",false}, [WIN_HARDWARE]={"hardware",true}, [WIN_BLUETOOTH]={"bluetooth",false},
  [WIN_INSTALL]={"installer",false}, [WIN_OTA]={"software-update",false}, [WIN_PROVIDER]={"ai-provider",false},
  [WIN_DEVELOPMENT]={"development",true}, [WIN_POWER_ACTIONS]={"power-actions",false}, [WIN_VAULT]={"vault",false},
  [WIN_PDF_READER]={"pdf-reader",true}, [WIN_IMAGE_VIEWER]={"image-viewer",true},
  [WIN_FILES]={"files",true}, [WIN_TOOL_LOG]={"tool-log",true}, [WIN_SCREENSHOT]={"screenshot",false},
  [WIN_VIDEO]={"video",true}, [WIN_FILE_PICKER]={"file-picker",false}, [WIN_APP_REVIEW]={"app-review",false},
  [WIN_TEXT_EDITOR]={"text-editor",true}, [WIN_MEDIA]={"media",true}, [WIN_QUICK_LAUNCH]={"quick-launch",false},
  [WIN_NOTIFICATIONS]={"notifications",false}, [WIN_CLIPBOARD_HISTORY]={"clipboard-history",false},
  [WIN_DESKTOP_NAME]={"desktop-name",false},
  [WIN_THREAD_OPTIONS]={"thread-options",false}, [WIN_DOCK]={"dock-settings",false},
  [WIN_REPLY_QUESTION]={"reply-question",false}, [WIN_CHARACTERS]={"characters",true},
  [WIN_CALCULATOR]={"calculator",true}, [WIN_COLOR_METER]={"color-meter",true}, [WIN_GIT_STATUS]={"git-status",true},
  [WIN_VNC_SHARE]={"vnc-share",true}, [WIN_PRINT]={"print-center",true},
  [WIN_YOURDESK]={"yourdesk",true}, [WIN_VNC_VIEWER]={"vnc-viewer",true}, [WIN_ANDROID]={"android",true},
  [WIN_YOURDESK_HOST]={"yourdesk-sharing",true},
  [WIN_MOUSE]={"mouse",false}, [WIN_MEMORY]={"global-memory",false},
  [WIN_STARTUP_APPS]={"startup-apps",false},
  [WIN_POWER_PROFILE]={"power-profile",false},
  [WIN_FILE_TRANSFERS]={"file-transfers",true},
  [WIN_AUDIO_DEVICES]={"audio-devices",false},
  [WIN_MOUSE_KEYS]={"mouse-keys",false},
  [WIN_TOUCHPAD]={"touchpad",false},
  [WIN_WIDGET_GALLERY]={"widget-gallery",false},
  [WIN_SVN]={"svn",true}, [WIN_FOLLOWUPS]={"reply-followups",false},
};
const char *window_key(enum WinId id) {
  return (unsigned)id < WIN_COUNT ? window_specs[id].key : NULL;
}
static const char *const placement_keys[WINDOW_PLACEMENTS] = {
  [WINDOW_FLOATING]="floating", [WINDOW_LEFT]="left", [WINDOW_RIGHT]="right",
  [WINDOW_MAXIMIZED]="maximized", [WINDOW_TOP_LEFT]="top-left", [WINDOW_TOP_RIGHT]="top-right",
  [WINDOW_BOTTOM_LEFT]="bottom-left", [WINDOW_BOTTOM_RIGHT]="bottom-right",
  [WINDOW_TOP]="top", [WINDOW_BOTTOM]="bottom", [WINDOW_CENTER]="center",
  [WINDOW_TOP_THIRD]="top-third", [WINDOW_MIDDLE_THIRD]="middle-third", [WINDOW_BOTTOM_THIRD]="bottom-third",
  [WINDOW_TOP_TWO_THIRDS]="top-two-thirds", [WINDOW_BOTTOM_TWO_THIRDS]="bottom-two-thirds",
  [WINDOW_LEFT_THIRD]="left-third", [WINDOW_CENTER_THIRD]="center-third", [WINDOW_RIGHT_THIRD]="right-third",
  [WINDOW_LEFT_TWO_THIRDS]="left-two-thirds", [WINDOW_RIGHT_TWO_THIRDS]="right-two-thirds",
};
static char content_keys[CONTENT_LIMIT][53] = {[0 ... CONTENT_LIMIT-1]="app"};
static int sw, sh, dx, dy;
static struct DockWorkspace workspace;
static unsigned resize_edges;
static uint64_t next_loading_refresh;
#define WINDOW_RADIUS ((int)theme_drawing_spec(theme_drawing()).window_radius)
enum { WINDOW_TITLE_DIVIDER = 34,
       EDGE_GRAB = 9, SNAP_DISTANCE = 14, SNAP_CORNER = 36, DRAG_THRESHOLD = 8,
       SNAP_BOTTOM_INSET = 68, SPLIT_GAP = 3, SPLIT_SCALE = 65536 };
enum { EDGE_LEFT = 1, EDGE_RIGHT = 2, EDGE_TOP = 4, EDGE_BOTTOM = 8 };
enum SplitAxis { SPLIT_COLUMNS, SPLIT_ROWS, SPLIT_AXES };
enum PartnerMode { PARTNER_COLUMNS, PARTNER_ROWS, PARTNER_SWAP };
static const unsigned tile_edges[WINDOW_PLACEMENTS] = {
  [WINDOW_LEFT]=EDGE_LEFT, [WINDOW_RIGHT]=EDGE_RIGHT,
  [WINDOW_TOP_LEFT]=EDGE_LEFT|EDGE_TOP, [WINDOW_TOP_RIGHT]=EDGE_RIGHT|EDGE_TOP,
  [WINDOW_BOTTOM_LEFT]=EDGE_LEFT|EDGE_BOTTOM, [WINDOW_BOTTOM_RIGHT]=EDGE_RIGHT|EDGE_BOTTOM,
  [WINDOW_TOP]=EDGE_TOP, [WINDOW_BOTTOM]=EDGE_BOTTOM,
};
static const enum WindowPlacement pair_placements[SPLIT_AXES][2] = {
  [SPLIT_COLUMNS]={WINDOW_LEFT,WINDOW_RIGHT}, [SPLIT_ROWS]={WINDOW_TOP,WINDOW_BOTTOM},
};
struct RectBounds { int left, top, right, bottom; };
struct SplitRange { int first, last; };
enum DesktopReveal { SHOW_WINDOWS, SHOW_DESKTOP, SHOW_CONVERSATION };
// 對話沿用桌面輸入焦點 WIN_NONE，不佔用應用程式視窗或最小化圖示。
struct ChatLayer {
  struct Window frame;
  bool positioned;
  bool behind[WIN_COUNT];
};
static bool chat_drag;
enum { LAYOUT_HISTORY_LIMIT = 16 };
struct LayoutHistory {
  struct LayoutStep *steps[LAYOUT_HISTORY_LIMIT];
  unsigned cursor, count;
};
struct VirtualDesktop {
  uint64_t identity;
  char name[DESKTOP_NAME_BYTES];
  struct ChatLayer chat;
  int split_ratios[SPLIT_AXES];
  struct LayoutHistory history;
  enum WinId fullscreen;
  enum DesktopReveal reveal;
};
static struct VirtualDesktop desktops[VIRTUAL_DESKTOP_LIMIT] = {
  {.split_ratios={SPLIT_SCALE/2,SPLIT_SCALE/2},.fullscreen=WIN_NONE},
};
static unsigned desktop_count = 1, current_desktop, desktop_revision;
unsigned windows_desktop_revision(void) { return desktop_revision; }
static uint8_t window_desktops[WIN_COUNT];
static bool hidden_by_group[WIN_COUNT];
static struct {
  enum SplitAxis axis;
  int start, preview;
} split_drag = {.axis=SPLIT_AXES};
static size_t split_request(const char *request,char *reply,size_t capacity);
static size_t pair_request(const char *request,char *reply,size_t capacity);
static size_t layout_request(const char *request,char *reply,size_t capacity);
static struct RectBounds grabbed, drag_restore;
static enum WindowPlacement snap_preview;
static bool title_dragged;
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
  enum WinId pair_anchor;
  enum PartnerMode partner;
  struct ScrollBarInput scroll;
} switcher = {.pair_anchor=WIN_NONE};

static bool window_on_desktop(enum WinId id,unsigned desktop) {
  return !window_specs[id].pinnable || window_desktops[id] == desktop;
}

unsigned windows_desktop_count(void) { return desktop_count; }
unsigned windows_desktop_current(void) { return current_desktop+1; }
unsigned window_desktop(enum WinId id) {
  if ((unsigned)id >= WIN_COUNT || !windows[id].open || !window_specs[id].pinnable) return 0;
  return window_desktops[id]+1;
}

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
  case WIN_PDF_READER: return tr(T_pdf_reader);
  case WIN_IMAGE_VIEWER: return tr(T_image_viewer);
  case WIN_FILES: return tr(T_files_title);
  case WIN_FILE_TRANSFERS: return tr(T_files_transfers_title);
  case WIN_SVN: return tr(T_svn_title);
  case WIN_GIT_STATUS: return tr(T_git_status);
  case WIN_PRINT: return tr(T_print_center);
  case WIN_VIDEO: return tr(T_video_title);
  case WIN_MEDIA: return tr(media_host_spotify() ? T_spotify_app : media_host_streaming() ? T_netflix_app : T_media_title);
  case WIN_VNC_SHARE: return tr(T_vnc_share_title);
  case WIN_YOURDESK: return tr(T_yourdesk_title);
  case WIN_YOURDESK_HOST: return tr(T_yd_settings_title);
  case WIN_ANDROID: return android_window_title();
  case WIN_VNC_VIEWER: return tr(T_vnc_view_title);
  case WIN_QUICK_LAUNCH: return tr(quick_launch_title());
  case WIN_DESKTOP_NAME: return tr(T_virtual_desktop_rename);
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
  case WIN_PROVIDER: return tr(T_provider_choose);
  case WIN_OTA: return tr(T_ota_title);
  case WIN_INSTALL: return tr(T_setup_title);
  case WIN_HARDWARE: return tr(T_hardware_info);
  case WIN_BLUETOOTH: return tr(T_bt_title);
  case WIN_PLANS: return tr(T_plans);
  case WIN_REPLY_QUESTION: return tr(T_reply_question_title);
  case WIN_FOLLOWUPS: return tr(T_reply_followup_manage);
  case WIN_TERMINAL: return tr(T_terminal);
  case WIN_VAULT: return tr(T_credential_vault);
  case WIN_MEMORY: return tr(T_memory_panel_title);
  case WIN_BROWSER: return tr(browser_service() == BROWSER_SPOTIFY ? T_spotify_app : browser_streaming() ? T_netflix_app : T_browser);
  case WIN_WIFI:
    return tr(T_net_title);
  case WIN_VOLUME: return tr(T_volume);
  case WIN_AUDIO_DEVICES: return tr(T_audio_devices);
  case WIN_DISPLAY: return tr(T_display_panel);
  case WIN_MOUSE: return tr(T_mouse_settings);
  case WIN_TOUCHPAD: return tr(T_touchpad_settings);
  case WIN_MOUSE_KEYS: return tr(T_mouse_keys_title);
  case WIN_STARTUP_APPS: return tr(T_startup_apps_title);
  case WIN_POWER_PROFILE: return tr(T_power_profile_title);
  case WIN_POWER_ACTIONS: return tr(T_power_actions);
  case WIN_POWER:
    return tr(T_battery);
  case WIN_TIME:
    return tr(T_date_time);
  case WIN_DOCK:
    return tr(T_dock_settings);
  case WIN_WIDGET_GALLERY: return tr(T_widget_gallery_add);
  case WIN_APPS:
    return tr(T_apps);
  case WIN_CONSOLE:
    return tr(T_console);
  case WIN_INPUT:
    return tr(T_keyboard_settings);
  case WIN_VOICE:
    return tr(T_voice_settings);
  case WIN_LANGUAGE:
    return tr(T_sys_language);
  case WIN_ACCOUNT:
    return tr(T_account_title);
  case WIN_USAGE:
    return tr(T_usage_title);
  case WIN_CONTENT: case WIN_CONTENT_2: case WIN_CONTENT_3: case WIN_CONTENT_4:
  {
    static char caption[CONTENT_LIMIT][1024];
    unsigned slot=content_slot(id);
    const char *name=app_document_basename(slot);
    char *out=caption[slot];
    snprintf(out,sizeof caption[slot],"%s%s%s",name,*name?" · ":"",app_window_title(id));
    // 檔名不可改變視窗清單的分行與欄位。
    for(unsigned char *c=(unsigned char *)out;*c;c++)if(*c<32 || *c==127)*c=' ';
    return out;
  }
  default:
    return "";
  }
}
/* 遮罩只與半徑有關。每列的部分覆蓋像素數至多為左右端點的
   整數座標差加一；各列沿單調的圓弧前進，合計不超過兩倍半徑。 */
enum { CACHED_CORNER_RADIUS = 32 };
struct CornerMask { uint64_t left, right; };
struct CornerCache {
  bool ready;
  struct { uint8_t first, solid; } rows[CACHED_CORNER_RADIUS];
  struct CornerMask pixels[2*CACHED_CORNER_RADIUS];
  bool alpha_ready;
};
static struct CornerCache corner_masks[CACHED_CORNER_RADIUS];

#define KEEP_TITLE UINT32_MAX
/* 四角共用同一塊 2r × 2r 圖集，只儲存各半徑實際使用的像素。 */
static uint8_t corner_alpha[4*CACHED_CORNER_RADIUS*(CACHED_CORNER_RADIUS+1)*(2*CACHED_CORNER_RADIUS+1)/6];

static void blend_corner(int x,int y,unsigned color,const uint8_t *mask,int r,int pitch) {
  /* 同一個圓角框可能跨過影像圖層邊界，每個角分別選擇可用的混色路徑。 */
  if (linux_try_blend_single_pass_bitmap(x,y,color,mask,r,r,pitch)) return;
  for (int row=0; row<r; ++row) linux_blend_row(x,y+row,color,mask+row*pitch,r);
}

static void blend_cached_corners(struct CornerCache *cache, int x, int y, int w, int h,
                                 int r, unsigned body, unsigned title) {
  const int pitch = 2*r;
  uint8_t *atlas = corner_alpha + 4*(r-1)*r*(2*r-1)/6;
  if (!cache->alpha_ready) {
    unsigned offset = 0;
    for (int row = 0; row < r; ++row) {
      uint8_t *upper = atlas + row*pitch;
      int first = cache->rows[row].first, solid = cache->rows[row].solid;
      for (int col = first; col < solid; ++col) {
        unsigned hits = __builtin_popcountll(cache->pixels[offset++].left);
        upper[col] = upper[pitch-1-col] = (hits*255+32)/64;
      }
      memset(upper+solid,255,pitch-2*solid);
      memcpy(atlas+(pitch-1-row)*pitch,upper,pitch);
    }
    cache->alpha_ready = true;
  }
  const uint8_t *lower = atlas + r*pitch;
  blend_corner(x,y+h-r,body,lower,r,pitch);
  blend_corner(x+w-r,y+h-r,body,lower+r,r,pitch);
  if (w > pitch) rect(x+r,y+h-r,w-pitch,r,body);
  if (title != KEEP_TITLE) {
    blend_corner(x,y,title,atlas,r,pitch);
    blend_corner(x+w-r,y,title,atlas+r,r,pitch);
    if (w > pitch) rect(x+r,y,w-pitch,r,title);
  }
}

static void draw_rounded(int x, int y, int w, int h, int r, unsigned c,
                         const struct RectBounds *cover, unsigned top_color, int top_height) {
  if (r < 1 || r > w / 2 || r > h / 2) {
    int title = bound(top_height, 0, h);
    if (title > 0 && top_color != KEEP_TITLE) rect(x, y, w, title, top_color);
    rect(x, y + title, w, h - title, c);
    return;
  }
  int top = y + r, bottom = y + h - r;
  int title_end = bound(y + top_height, top, bottom);
  if (title_end > top && top_color != KEEP_TITLE) rect(x, top, w, title_end - top, top_color);
  top = title_end;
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
  struct CornerCache *cache = r <= CACHED_CORNER_RADIUS && linux_host_fullscreen_supported()
                                ? &corner_masks[r-1] : NULL;
  bool cached = cache && cache->ready;
  if (cached && linux_coverage_uses_average()) {
    blend_cached_corners(cache,x,y,w,h,r,c,top_color);
    return;
  }
  int offset = 0;
  for (int row = 0; row < r; ++row) {
    int64_t first[8];
    int start, solid;
    if (cached) {
      start = cache->rows[row].first;
      solid = cache->rows[row].solid;
    } else {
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
      start = (int)(first[7] / 8);
      solid = (int)((first[0] + 7) / 8);
      if (cache) {
        cache->rows[row].first = start;
        cache->rows[row].solid = solid;
      }
    }
    for (int col = start; col < solid; ++col) {
      uint64_t left = 0, right = 0;
      if (cached) {
        left = cache->pixels[offset].left;
        right = cache->pixels[offset].right;
      } else {
        for (int j = 0; j < 8; ++j) {
          int skip = bound((int)(first[j] - (int64_t)col * 8), 0, 8);
          left |= (uint64_t)(uint8_t)(0xffu << skip) << (8 * j);
          right |= (uint64_t)(uint8_t)(0xffu >> skip) << (8 * j);
        }
        if (cache) cache->pixels[offset] = (struct CornerMask){ left, right };
      }
      if (cache) ++offset;
      if (top_color != KEEP_TITLE) {
        linux_coverage(x + col, y + row, top_color, left);
        linux_coverage(x + w - 1 - col, y + row, top_color, right);
      }
      linux_coverage(x + col, y + h - 1 - row, c, __builtin_bswap64(left));
      linux_coverage(x + w - 1 - col, y + h - 1 - row, c, __builtin_bswap64(right));
    }
    if (top_color != KEEP_TITLE) rect(x + solid, y + row, w - 2 * solid, 1, top_color);
    rect(x + solid, y + h - 1 - row, w - 2 * solid, 1, c);
  }
  if (cache) cache->ready = true;
}
void rounded(int x, int y, int w, int h, int r, unsigned c) {
  draw_rounded(x, y, w, h, r, c, NULL, c, 0);
}

void rounded_behind(int x, int y, int w, int h, int radius, unsigned color,
                    const struct ControlRect *opaque) {
  struct RectBounds cover = {opaque->x, opaque->y, opaque->x+opaque->w, opaque->y+opaque->h};
  draw_rounded(x,y,w,h,radius,color,&cover,color,0);
}

static struct RectBounds window_bounds(const struct Window *p) {
  return (struct RectBounds){p->x,p->y,p->x+p->w,p->y+p->h};
}

static struct RectBounds restore_bounds(const struct Window *p) {
  return (struct RectBounds){p->old_x,p->old_y,p->old_x+p->old_w,p->old_y+p->old_h};
}

// Android 傳來的尺寸只描述內容。標題列和框線固定佔 4 × 40 像素。
static int android_width=540,android_height=960;
static struct RectBounds android_fit(struct RectBounds box,unsigned edges) {
  int w=box.right-box.left-4,h=box.bottom-box.top-40;
  if (w<1 || h<1) return box;
  if (w*android_height>h*android_width) w=(h*android_width+android_height/2)/android_height;
  else h=(w*android_height+android_width/2)/android_width;
  int spare_x=box.right-box.left-w-4,spare_y=box.bottom-box.top-h-40;
  box.left+=edges&EDGE_LEFT ? spare_x : edges&EDGE_RIGHT ? 0 : spare_x/2;
  box.top+=edges&EDGE_TOP ? spare_y : edges&EDGE_BOTTOM ? 0 : spare_y/2;
  box.right=box.left+w+4; box.bottom=box.top+h+40;
  return box;
}
void window_android_content_size(unsigned width,unsigned height) {
  if (!width || !height || width>4096 || height>2160) return;
  bool rotated=(android_width>android_height)!=(width>height);
  android_width=(int)width; android_height=(int)height;
  struct Window *p=&windows[WIN_ANDROID];
  if (!p->open) return;
  struct RectBounds box=window_bounds(p);
  if (rotated) {
    int w=p->h-40+4, h=p->w-4+40;
    if (p->placement==WINDOW_MAXIMIZED) { w=workspace.w; h=workspace.h; }
    w=bound(w,1,workspace.w); h=bound(h,1,workspace.h);
    box.left=bound(p->x+(p->w-w)/2,workspace.x,workspace.x+workspace.w-w);
    box.top=bound(p->y+(p->h-h)/2,workspace.y,workspace.y+workspace.h-h);
    box.right=box.left+w; box.bottom=box.top+h;
    if (p->placement!=WINDOW_MAXIMIZED) p->placement=WINDOW_FLOATING;
    else {
      int old=p->old_w;
      p->old_w=p->old_h-36; p->old_h=old+36;
    }
  }
  p->min_w=width>height ? 324:184;
  p->min_h=width>height ? 220:360;
  struct RectBounds r=android_fit(box,0);
  p->x=r.left; p->y=r.top; p->w=r.right-r.left; p->h=r.bottom-r.top;
  desktop_invalidate();
}

static void set_window_bounds(struct Window *p, struct RectBounds rect) {
  if (p==&windows[WIN_ANDROID]) rect=android_fit(rect,0);
  p->x = rect.left;
  p->y = rect.top;
  p->w = rect.right-rect.left;
  p->h = rect.bottom-rect.top;
}

static void fit_workspace(struct Window *p) {
  p->w = bound(p->w,bound(p->min_w,1,workspace.w),workspace.w);
  p->h = bound(p->h,bound(p->min_h,1,workspace.h),workspace.h);
  if (p==&windows[WIN_ANDROID]) set_window_bounds(p,window_bounds(p));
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

static int split_position_on(enum SplitAxis axis,unsigned desktop) {
  struct SplitRange span = split_area(axis);
  return span.first+(int)((int64_t)(span.last-span.first)*desktops[desktop].split_ratios[axis]/SPLIT_SCALE);
}
static int split_position(enum SplitAxis axis) { return split_position_on(axis,current_desktop); }

static void remember_split(enum SplitAxis axis,int position,unsigned desktop) {
  struct SplitRange span = split_area(axis);
  int extent = span.last-span.first;
  if (extent <= 0) return;
  int pixels = bound(position-span.first,0,extent);
  /* 使用範圍比例跟隨解析度。進位後換算回當前像素時保留原座標。 */
  desktops[desktop].split_ratios[axis] = pixels == extent/2 ? SPLIT_SCALE/2 :
                     (int)(((int64_t)pixels*SPLIT_SCALE+extent-1)/extent);
}

static struct SplitRange split_limits_with(enum SplitAxis axis,unsigned desktop,enum WinId first,enum WinId second) {
  struct SplitRange span = split_area(axis);
  struct SplitRange limits = {span.first+SPLIT_GAP+1,span.last-SPLIT_GAP-1};
  unsigned before = axis == SPLIT_COLUMNS ? EDGE_LEFT : EDGE_TOP;
  unsigned after = axis == SPLIT_COLUMNS ? EDGE_RIGHT : EDGE_BOTTOM;
  for (int i=0;i<WIN_COUNT;i++) {
    const struct Window *p = &windows[i];
    if (!p->open || !window_on_desktop((enum WinId)i,desktop)) continue;
    enum WindowPlacement placement = i == (int)first ? pair_placements[axis][0] :
                                     i == (int)second ? pair_placements[axis][1] : p->placement;
    unsigned edges = tile_edges[placement];
    int minimum = axis == SPLIT_COLUMNS ? p->min_w : p->min_h;
    if (edges & before && limits.first < span.first+SPLIT_GAP+minimum)
      limits.first = span.first+SPLIT_GAP+minimum;
    if (edges & after && limits.last > span.last-SPLIT_GAP-minimum)
      limits.last = span.last-SPLIT_GAP-minimum;
  }
  return limits;
}
static struct SplitRange split_limits_on(enum SplitAxis axis,unsigned desktop) {
  return split_limits_with(axis,desktop,WIN_NONE,WIN_NONE);
}
static struct SplitRange split_limits(enum SplitAxis axis) { return split_limits_on(axis,current_desktop); }

static bool placement_bounds_at(const struct Window *p,enum WindowPlacement placement,
                                struct RectBounds *result,int columns,int rows) {
  *result = tile_area();
  if (placement == WINDOW_CENTER) {
    // 從貼齊或最大化切換時沿用浮動尺寸，保留原始座標供還原。
    int width = p->placement == WINDOW_FLOATING ? p->w : p->old_w;
    int height = p->placement == WINDOW_FLOATING ? p->h : p->old_h;
    width = bound(width,bound(p->min_w,1,workspace.w),workspace.w);
    height = bound(height,bound(p->min_h,1,workspace.h),workspace.h);
    result->left = workspace.x+(workspace.w-width)/2;
    result->top = workspace.y+(workspace.h-height)/2;
    result->right = result->left+width;
    result->bottom = result->top+height;
    return true;
  }
  if (placement == WINDOW_MAXIMIZED) {
    result->bottom = workspace.y+workspace.h-4;
    return true;
  }
  // 兩軸共用相同的整數分界，跨兩格時合併內側間距，不移動雙窗分隔線。
  if (placement >= WINDOW_LEFT_THIRD && placement <= WINDOW_BOTTOM_TWO_THIRDS) {
    bool vertical = placement >= WINDOW_TOP_THIRD;
    int *start = vertical ? &result->top : &result->left;
    int *end = vertical ? &result->bottom : &result->right;
    int slot = placement - (vertical ? WINDOW_TOP_THIRD : WINDOW_LEFT_THIRD);
    bool span = slot >= 3;
    int first = span ? slot-3 : slot;
    int last = first + span;
    int gap = 2*SPLIT_GAP;
    int available = *end-*start-2*gap;
    if (available < 3) return false;
    int origin = *start;
    *start = origin+first*gap+available*first/3;
    *end = origin+last*gap+available*(last+1)/3;
  }
  unsigned edges = tile_edges[placement];
  if (edges & EDGE_LEFT) result->right = columns-SPLIT_GAP;
  if (edges & EDGE_RIGHT) result->left = columns+SPLIT_GAP;
  if (edges & EDGE_TOP) result->bottom = rows-SPLIT_GAP;
  if (edges & EDGE_BOTTOM) result->top = rows+SPLIT_GAP;
  return result->right-result->left >= p->min_w && result->bottom-result->top >= p->min_h;
}
static bool placement_bounds_on(const struct Window *p,enum WindowPlacement placement,
                                struct RectBounds *result,unsigned desktop) {
  return placement_bounds_at(p,placement,result,split_position_on(SPLIT_COLUMNS,desktop),
                             split_position_on(SPLIT_ROWS,desktop));
}
static bool placement_bounds(const struct Window *p,enum WindowPlacement placement,struct RectBounds *result) {
  return placement_bounds_on(p,placement,result,current_desktop);
}

static bool place_window_on(struct Window *p, enum WindowPlacement placement, struct RectBounds restore,unsigned desktop) {
  if (p->placement == placement) return false;
  if (placement == WINDOW_FLOATING) {
    restore_window(p);
    return true;
  }
  struct RectBounds rect;
  if (!placement_bounds_on(p,placement,&rect,desktop)) return false;
  p->old_x = restore.left;
  p->old_y = restore.top;
  p->old_w = restore.right-restore.left;
  p->old_h = restore.bottom-restore.top;
  set_window_bounds(p,rect);
  p->placement = placement;
  return true;
}

static bool place_window(struct Window *p,enum WindowPlacement placement,struct RectBounds restore) {
  return place_window_on(p,placement,restore,current_desktop);
}

/* 每個程式有獨立的設定檔，套件程式沿用清單 ID。 */
static int layout_directory(bool create) {
  const char *home = getenv("HOME");
  char path[PATH_MAX];
  if (!home || home[0] != '/') return -1;
  int length = snprintf(path,sizeof path,"%s/.agenticos-windows",home);
  if (length < 0 || length >= (int)sizeof path) return -1;
  if (create) mkdir(path,0700);
  return open(path,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
}
static bool read_layout(const char *key,char *record,size_t size) {
  int dir = layout_directory(false);
  if (dir < 0) return false;
  int fd = openat(dir,key,O_RDONLY|O_NONBLOCK|O_NOFOLLOW|O_CLOEXEC);
  close(dir);
  if (fd < 0) return false;
  struct stat file;
  bool regular = !fstat(fd,&file) && S_ISREG(file.st_mode) && file.st_size > 0 &&
                 file.st_size < (off_t)size;
  ssize_t length = regular ? read(fd,record,size-1) : -1;
  close(fd);
  if (length <= 0 || length != file.st_size || record[length-1] != '\n' ||
      memchr(record,0,(size_t)length)) return false;
  record[length-1] = 0;
  return true;
}
static void write_layout(const char *key,const char *record) {
  char saved[128];
  if (read_layout(key,saved,sizeof saved) && !strcmp(saved,record)) return;
  int dir = layout_directory(true);
  if (dir < 0) return;
  static unsigned serial;
  char temporary[64];
  snprintf(temporary,sizeof temporary,".write-%ld-%u",(long)getpid(),++serial);
  int fd = openat(dir,temporary,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);
  if (fd >= 0) {
    bool ok = dprintf(fd,"%s\n",record) > 0 && !fsync(fd);
    if (!close(fd) && ok && !renameat(dir,temporary,dir,key)) fsync(dir);
    else unlinkat(dir,temporary,0);
  }
  close(dir);
}
static const char *layout_key(enum WinId id) {
  return window_is_content(id) ? content_keys[content_slot(id)] : window_key(id);
}
static void save_window_layout(enum WinId id) {
  const struct Window *p = &windows[id];
  struct RectBounds floating = p->placement == WINDOW_FLOATING ? window_bounds(p) : restore_bounds(p);
  char record[128];
  snprintf(record,sizeof record,"v1 %s %d %d %d %d",placement_keys[p->placement],
           floating.left,floating.top,floating.right-floating.left,floating.bottom-floating.top);
  write_layout(layout_key(id),record);
}
// 只保存每次操作涉及的視窗及分隔線，不複製內容或畫素。
struct LayoutSlot {
  int x,y,w,h,old_x,old_y,old_w,old_h;
  enum WindowPlacement placement;
};
struct LayoutChange {
  enum WinId id;
  struct LayoutSlot before,after;
};
struct LayoutStep {
  int before[SPLIT_AXES], after[SPLIT_AXES];
  unsigned count;
  struct LayoutChange changes[];
};
struct LayoutSnapshot {
  struct LayoutSlot slots[WIN_COUNT];
  int ratios[SPLIT_AXES];
};
static struct LayoutSlot drag_origin;

static struct LayoutSlot layout_slot(const struct Window *p) {
  return (struct LayoutSlot){p->x,p->y,p->w,p->h,p->old_x,p->old_y,p->old_w,p->old_h,p->placement};
}
static bool same_slot(struct LayoutSlot a,struct LayoutSlot b) {
  return a.x==b.x && a.y==b.y && a.w==b.w && a.h==b.h && a.placement==b.placement &&
         a.old_x==b.old_x && a.old_y==b.old_y && a.old_w==b.old_w && a.old_h==b.old_h;
}
static void layout_snapshot(unsigned desktop,struct LayoutSnapshot *start) {
  for (int i=0;i<WIN_COUNT;++i) start->slots[i]=layout_slot(&windows[i]);
  memcpy(start->ratios,desktops[desktop].split_ratios,sizeof start->ratios);
}
static void trim_history(struct LayoutHistory *history,unsigned first,unsigned end) {
  for (unsigned i=0;i<first;++i) free(history->steps[i]);
  for (unsigned i=end;i<history->count;++i) free(history->steps[i]);
  unsigned keep=end-first;
  if (first) memmove(history->steps,history->steps+first,keep*sizeof history->steps[0]);
  memset(history->steps+keep,0,(history->count-keep)*sizeof history->steps[0]);
  history->count=keep;
  history->cursor=bound((int)history->cursor-(int)first,0,(int)keep);
}
static void forget_layout(unsigned desktop) {
  trim_history(&desktops[desktop].history,0,0);
}
static bool layout_includes(const struct LayoutStep *step,enum WinId id) {
  for (unsigned i=0;i<step->count;++i) if (step->changes[i].id==id) return true;
  return false;
}
// 關閉、替換或移動視窗時，不能越過已失效的一步。保留與目前位置連續的其他操作。
static void forget_window_history(enum WinId id) {
  struct LayoutHistory *h=&desktops[window_desktops[id]].history;
  unsigned first=h->cursor,end=h->cursor;
  while (first && !layout_includes(h->steps[first-1],id)) --first;
  while (end<h->count && !layout_includes(h->steps[end],id)) ++end;
  if (first || end!=h->count) trim_history(h,first,end);
}
static struct LayoutStep *begin_layout_step(unsigned desktop,const int *ratios,unsigned count) {
  struct VirtualDesktop *desk=&desktops[desktop];
  struct LayoutHistory *h=&desk->history;
  trim_history(h,h->cursor==LAYOUT_HISTORY_LIMIT ? 1 : 0,h->cursor);
  struct LayoutStep *step=malloc(sizeof *step+count*sizeof step->changes[0]);
  // 畫面已改變。若無法記錄此步，舊位置不再能當作連續歷史。
  if (!step) { forget_layout(desktop); return NULL; }
  memcpy(step->before,ratios,sizeof step->before);
  memcpy(step->after,desk->split_ratios,sizeof step->after);
  step->count=0;
  h->steps[h->count++]=step;
  h->cursor=h->count;
  return step;
}
static void record_member(struct LayoutStep *step,enum WinId id,struct LayoutSlot previous) {
  step->changes[step->count++]=(struct LayoutChange){id,previous,layout_slot(&windows[id])};
}
static void record_layout(unsigned desktop,const struct LayoutSnapshot *start,const enum WinId *ids,size_t count) {
  // 並排可能一併移動共用分隔線的其他視窗，包含最小化中的視窗。
  bool participants[WIN_COUNT]={0}, changed=false;
  unsigned members=0;
  for (size_t n=0;n<count;++n) participants[ids[n]]=true;
  for (enum WinId i=0;i<WIN_COUNT;++i) {
    if (!window_can_pin(i) || window_desktops[i]!=desktop) { participants[i]=false; continue; }
    if (!same_slot(start->slots[i],layout_slot(&windows[i]))) participants[i]=changed=true;
    members+=participants[i];
  }
  if (!changed) return;
  struct LayoutStep *step=begin_layout_step(desktop,start->ratios,members);
  if (!step) return;
  for (enum WinId i=0;i<WIN_COUNT;++i)
    if (participants[i]) record_member(step,i,start->slots[i]);
}
static void record_placement(enum WinId id,struct LayoutSlot previous) {
  if (!window_can_pin(id) || same_slot(previous,layout_slot(&windows[id]))) return;
  unsigned desktop=window_desktops[id];
  struct LayoutStep *step=begin_layout_step(desktop,desktops[desktop].split_ratios,1);
  if (step) record_member(step,id,previous);
}
static void save_split_ratios(unsigned desktop) {
  if (desktop) return;
  char record[40];
  snprintf(record,sizeof record,"v1 %d %d",desktops[0].split_ratios[SPLIT_COLUMNS],desktops[0].split_ratios[SPLIT_ROWS]);
  write_layout("splits",record);
}
static const struct LayoutStep *layout_step(const struct LayoutHistory *h,bool redo) {
  if (redo) return h->cursor==h->count ? NULL : h->steps[h->cursor];
  return h->cursor ? h->steps[h->cursor-1] : NULL;
}
static bool layout_ready(unsigned desktop,const struct LayoutStep *step,bool redo) {
  if (!step || !windows_desktop_switch_available()) return false;
  const struct VirtualDesktop *desk=&desktops[desktop];
  if (desk->fullscreen!=WIN_NONE || desk->reveal ||
      (desktop==current_desktop && (drag!=WIN_NONE || windows_adjusting() || windows_splitting()))) return false;
  unsigned affected=0;
  for (int a=0;a<SPLIT_AXES;++a) {
    if ((redo ? step->before : step->after)[a]!=desk->split_ratios[a]) return false;
    if (step->before[a]!=step->after[a])
      affected |= a==SPLIT_COLUMNS ? EDGE_LEFT|EDGE_RIGHT : EDGE_TOP|EDGE_BOTTOM;
  }
  bool participants[WIN_COUNT]={0};
  for (unsigned n=0;n<step->count;++n) {
    const struct LayoutChange *item=&step->changes[n];
    const struct Window *p=&windows[item->id];
    const struct LayoutSlot target=redo ? item->after : item->before;
    if (!window_can_pin(item->id) || !window_on_desktop(item->id,desktop) ||
        !same_slot(layout_slot(p),redo ? item->before : item->after) ||
        target.w<bound(p->min_w,1,workspace.w) || target.h<bound(p->min_h,1,workspace.h)) return false;
    participants[item->id]=true;
  }
  if (affected) for (enum WinId i=0;i<WIN_COUNT;++i)
    if (!participants[i] && windows[i].open && window_on_desktop(i,desktop) &&
        (tile_edges[windows[i].placement]&affected)) return false;
  return true;
}
static const struct LayoutStep *checked_layout_step(enum WinId id,bool redo) {
  if (!window_can_pin(id)) return NULL;
  unsigned desktop=window_desktops[id];
  const struct LayoutStep *step=layout_step(&desktops[desktop].history,redo);
  return step && layout_includes(step,id) && layout_ready(desktop,step,redo) ? step : NULL;
}
bool windows_can_undo_layout(enum WinId id) { return checked_layout_step(id,false)!=NULL; }
bool windows_can_redo_layout(enum WinId id) { return checked_layout_step(id,true)!=NULL; }

// 查詢整個桌面的相鄰兩步，讓呼叫端能先核對成員。僅回傳代號，不讀取視窗標題。
static size_t layout_status(enum WinId id,char *reply,size_t capacity) {
  unsigned desktop=window_desktops[id];
  const struct LayoutHistory *h=&desktops[desktop].history;
  int n=snprintf(reply,capacity,"history\t%u\t%d\n",desktop+1,LAYOUT_HISTORY_LIMIT);
  if (n<0 || (size_t)n>=capacity) return 0;
  size_t length=(size_t)n;
  for (int redo=0;redo<=1;++redo) {
    const struct LayoutStep *step=layout_step(h,redo);
    n=snprintf(reply+length,capacity-length,"%s\t%u\t%d",redo ? "redo" : "undo",
               redo ? h->count-h->cursor : h->cursor,layout_ready(desktop,step,redo));
    if (n<0 || (size_t)n>=capacity-length) return 0;
    length+=(size_t)n;
    if (step) for (unsigned i=0;i<step->count;++i) {
      n=snprintf(reply+length,capacity-length,"\t%s",window_key(step->changes[i].id));
      if (n<0 || (size_t)n>=capacity-length) return 0;
      length+=(size_t)n;
    }
    if (capacity-length<2) return 0;
    reply[length++]='\n';
    reply[length]=0;
  }
  return length;
}

// 先核對整組和回覆容量，避免只有部分視窗移動。保留目前焦點、置頂、堆疊和最小化狀態。
static size_t replay_layout(enum WinId id,bool redo,char *reply,size_t capacity) {
  const struct LayoutStep *step=checked_layout_step(id,redo);
  if (!step) {
    int n=reply ? snprintf(reply,capacity,"E\thistory\n") : 0;
    return n>0 && (size_t)n<capacity ? (size_t)n : 0;
  }
  unsigned desktop=window_desktops[id];
  struct VirtualDesktop *desk=&desktops[desktop];
  size_t length=0;
  if (reply) {
    int n=snprintf(reply,capacity,"%s\t%u\t%u\n",redo ? "redo" : "undo",desktop+1,step->count);
    if (n<0 || (size_t)n>=capacity) return 0;
    length=(size_t)n;
    for (unsigned i=0;i<step->count;++i) {
      const struct LayoutChange *item=&step->changes[i];
      struct LayoutSlot b=redo ? item->after : item->before;
      n=snprintf(reply+length,capacity-length,"%s\t%s\t%d\t%d\t%d\t%d\n",
                 window_key(item->id),placement_keys[b.placement],b.x,b.y,b.w,b.h);
      if (n<0 || (size_t)n>=capacity-length) return 0;
      length+=(size_t)n;
    }
  }
  const int *ratios=redo ? step->after : step->before;
  if (memcmp(desk->split_ratios,ratios,sizeof desk->split_ratios)) {
    memcpy(desk->split_ratios,ratios,sizeof desk->split_ratios);
    save_split_ratios(desktop);
  }
  for (unsigned i=0;i<step->count;++i) {
    const struct LayoutChange *item=&step->changes[i];
    struct Window *p=&windows[item->id];
    struct LayoutSlot b=redo ? item->after : item->before;
    p->x=b.x; p->y=b.y; p->w=b.w; p->h=b.h;
    p->old_x=b.old_x; p->old_y=b.old_y; p->old_w=b.old_w; p->old_h=b.old_h;
    p->placement=b.placement;
    save_window_layout(item->id);
  }
  if (redo) ++desk->history.cursor;
  else --desk->history.cursor;
  desktop_message_publish(DESKTOP_WINDOW_CHANGED,UINT64_MAX);
  desktop_invalidate();
  return length;
}

static void reset_window_layout(enum WinId id) {
  struct Window *p = &windows[id];
  // 每個新通道從直式開始，不能沿用上一個 App 關閉時的顯示器方向。
  if (id==WIN_ANDROID) { android_width=540; android_height=960; }
  struct ControlRect area = {workspace.x,workspace.y,workspace.w,workspace.h};
  struct DesktopWindowGeometry g = desktop_window_geometry(layout_key(id),area);
  p->x = g.frame.x; p->y = g.frame.y;
  p->w = g.frame.w; p->h = g.frame.h;
  p->min_w = g.min_w; p->min_h = g.min_h;
  p->placement = WINDOW_FLOATING;
  char record[128], placement[18], extra;
  long x,y,w,h;
  if (!read_layout(layout_key(id),record,sizeof record) ||
      sscanf(record,"v1 %17s %10ld %10ld %10ld %10ld%c",placement,&x,&y,&w,&h,&extra) != 5 ||
      x < -100000 || x > 100000 || y < -100000 || y > 100000 ||
      w < 1 || w > 100000 || h < 1 || h > 100000) return;
  enum WindowPlacement mode = WINDOW_FLOATING;
  while (mode < WINDOW_PLACEMENTS && strcmp(placement,placement_keys[mode])) ++mode;
  if (mode == WINDOW_PLACEMENTS) return;
  if (id==WIN_ANDROID && w-4>h-40 && h>40) {
    // 已儲存的橫式浮動範圍轉回直式，保留內容尺寸和中心。
    long new_w=h-40+4, new_h=w-4+40;
    x+=(w-new_w)/2; y+=(h-new_h)/2;
    w=new_w; h=new_h;
  }
  p->x = (int)x; p->y = (int)y; p->w = (int)w; p->h = (int)h;
  /* 貼齊使用當前工作區，還原則使用設定檔原有的浮動範圍。 */
  struct RectBounds floating = window_bounds(p);
  fit_workspace(p);
  place_window(p,mode,floating);
}

static void fit_desktop_windows(unsigned desktop) {
  struct VirtualDesktop *state = &desktops[desktop];
  for (enum SplitAxis axis=SPLIT_COLUMNS;axis<SPLIT_AXES;axis++) {
    if (state->split_ratios[axis] == SPLIT_SCALE/2) continue;
    struct SplitRange limits = split_limits_on(axis,desktop);
    if (limits.first > limits.last) state->split_ratios[axis] = SPLIT_SCALE/2;
    else {
      int old = split_position_on(axis,desktop), next = bound(old,limits.first,limits.last);
      if (old != next) remember_split(axis,next,desktop);
    }
  }
  for (enum WinId id=0;id<WIN_COUNT;++id) {
    struct Window *p = &windows[id];
    if (!p->open || !window_on_desktop(id,desktop) ||
        (!window_specs[id].pinnable && desktop != current_desktop)) continue;
    if (p->placement == WINDOW_FLOATING) {
      fit_workspace(p);
      continue;
    }
    struct RectBounds rect;
    if (placement_bounds_on(p,p->placement,&rect,desktop)) set_window_bounds(p,rect);
    else restore_window(p);
  }
}

void windows_size(int w, int h) {
  static bool initialized;
  if (!initialized) {
    for (int i = 0; i < WIN_COUNT; i++)
      order[i] = (enum WinId)i;
    char record[128], extra;
    int columns, rows;
    if (read_layout("splits",record,sizeof record) &&
        sscanf(record,"v1 %6d %6d%c",&columns,&rows,&extra) == 2 &&
        columns > 0 && columns < SPLIT_SCALE && rows > 0 && rows < SPLIT_SCALE) {
      desktops[0].split_ratios[SPLIT_COLUMNS] = columns;
      desktops[0].split_ratios[SPLIT_ROWS] = rows;
    }
    layers_dirty = true;
    initialized = true;
  }
  struct DockWorkspace area = shell_dock_workspace(w,h);
  if (w == sw && h == sh && area.x == workspace.x && area.y == workspace.y &&
      area.w == workspace.w && area.h == workspace.h) return;
  if (switcher.pair_anchor != WIN_NONE) windows_switcher_cancel();
  /* Dock 換邊或調整大小只影響可用範圍，不改變指標的座標系。
     解析度改變、調整邊框與分隔線等操作仍依原規則取消。 */
  bool translating = w==sw && h==sh && windows_translating() &&
                     windows[drag].open && !windows[drag].minimized &&
                     windows[drag].placement==WINDOW_FLOATING;
  if (!translating) windows_cancel_move();
  sw = w;
  sh = h;
  workspace = area;
  for (unsigned i=0;i<desktop_count;++i) forget_layout(i);
  if (area.w<720 || area.h<440) {
    for (unsigned n=0;n<desktop_count;++n) desktops[n].chat=(struct ChatLayer){0};
  }
  for (unsigned desktop=0;desktop<desktop_count;++desktop) fit_desktop_windows(desktop);
  if (translating) {
    /* 保留抓取點，讓下次移動繼續跟隨指標。貼齊還原與復原紀錄從新工作區開始。 */
    const struct Window *p=&windows[drag];
    drag_origin=layout_slot(p);
    drag_restore=window_bounds(p);
    snap_preview=WINDOW_FLOATING;
    desktop_invalidate();
  }
}
const struct Window *window_get(enum WinId id) { return &windows[id]; }
static void window_changed(enum WinId id) {
  /* 舊版通知只帶 64 位元，超出範圍時通知所有訂閱者重新查詢。 */
  desktop_message_publish(DESKTOP_WINDOW_CHANGED,id<64 ? UINT64_C(1) << id : UINT64_MAX);
}

void windows_receive_message(uint32_t topic,uint64_t changed) {
  (void)changed;
  if (topic == DESKTOP_THEME_CHANGED) windows_size(sw,sh);
  if (topic == DESKTOP_MODE_CHANGED && !desktop_agent()) {
    if (windows[WIN_TOOL_LOG].open) window_close(WIN_TOOL_LOG);
    if (windows[WIN_THREAD_OPTIONS].open) window_close(WIN_THREAD_OPTIONS);
    if (windows[WIN_FOLLOWUPS].open) window_close(WIN_FOLLOWUPS);
  }
}

static struct ChatLayer *chat_layer(void) { return &desktops[current_desktop].chat; }

static bool chat_visible(void) {
  return chat_layer()->frame.open && !windows_desktop_showing() && desktop_chat_framed();
}

static bool behind_chat(enum WinId id) {
  return chat_visible() && !windows[id].pinned && chat_layer()->behind[id];
}

struct DockWorkspace windows_chat_area(struct DockWorkspace initial) {
  struct Window *p=&chat_layer()->frame;
  if (!p->open || !chat_layer()->positioned) {
    *p=(struct Window){.x=initial.x,.y=initial.y,.w=initial.w,.h=initial.h,
                       .min_w=680,.min_h=412,.pinned=true,.open=true};
  } else if (p->placement==WINDOW_MAXIMIZED) {
    p->x=workspace.x; p->y=workspace.y; p->w=workspace.w; p->h=workspace.h;
  } else if (workspace.w && workspace.h) fit_workspace(p);
  return (struct DockWorkspace){p->x+2,p->y+CHAT_CAPTION_HEIGHT,p->w-4,p->h-CHAT_CAPTION_HEIGHT-4};
}

static void raise_window(enum WinId id) {
  chat_layer()->behind[id]=false;
  unsigned j = 0;
  while (j < WIN_COUNT && order[j] != id)
    j++;
  while (j + 1 < WIN_COUNT) {
    order[j] = order[j + 1];
    j++;
  }
  order[WIN_COUNT - 1] = id;
  layers_dirty = true;
  window_changed(id);
}
static bool window_visible(enum WinId id) {
  return !desktops[current_desktop].reveal && windows[id].open && !windows[id].minimized &&
         window_on_desktop(id,current_desktop);
}

static int coordinate_order(const void *a,const void *b) {
  int left = *(const int *)a,right = *(const int *)b;
  return (left > right)-(left < right);
}

bool windows_cover_half(int width,int height) {
  struct RectBounds boxes[WIN_COUNT];
  int edges[2*WIN_COUNT], count = 0;
  int64_t covered = 0, half = (int64_t)width*height/2;
  if (desktops[current_desktop].reveal || width <= 0 || height <= 0) return false;
  for (enum WinId id=0; id<WIN_COUNT; ++id) {
    const struct Window *window = &windows[id];
    if (!window_visible(id)) continue;
    struct RectBounds box = {
      .left=bound(window->x,0,width), .top=bound(window->y,0,height),
      .right=bound(window->x+window->w,0,width), .bottom=bound(window->y+window->h,0,height),
    };
    if (box.left >= box.right || box.top >= box.bottom) continue;
    if ((int64_t)(box.right-box.left)*(box.bottom-box.top) > half) return true;
    edges[2*count] = box.left;
    edges[2*count+1] = box.right;
    // 依頂邊排序。掃過每條直帶時就能合併互相重疊的高度。
    int index = count++;
    while (index && boxes[index-1].top > box.top) {
      boxes[index] = boxes[index-1];
      --index;
    }
    boxes[index] = box;
  }
  qsort(edges,2*count,sizeof edges[0],coordinate_order);
  for (int i=1; i<2*count; ++i) {
    int left = edges[i-1], right = edges[i], bottom = 0, rows = 0;
    if (left == right) continue;
    for (int j=0; j<count; ++j) {
      struct RectBounds box = boxes[j];
      if (box.left > left || box.right < right || box.bottom <= bottom) continue;
      rows += box.bottom-(box.top > bottom ? box.top : bottom);
      bottom = box.bottom;
    }
    covered += (int64_t)(right-left)*rows;
    if (covered > half) return true;
  }
  return false;
}
static bool placement_allowed(enum WinId id) {
  return (unsigned)id < WIN_COUNT && window_visible(id) &&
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
  struct LayoutSlot previous=layout_slot(p);
  if (place_window(p,placement,restore)) {
    record_placement(id,previous);
    save_window_layout(id);
    window_changed(id);
  }
  return true;
}
static bool background_place_allowed(enum WinId id) {
  unsigned target = window_desktop(id);
  return target && target <= desktop_count && target != current_desktop+1 &&
         windows_desktop_switch_available() && desktops[target-1].fullscreen == WIN_NONE;
}

// 不觸碰前景拖曳、組字、堆疊和焦點。已最小化的視窗只更新還原後的位置。
bool windows_background_place(enum WinId id,enum WindowPlacement placement,bool commit) {
  if ((unsigned)placement >= WINDOW_PLACEMENTS || !background_place_allowed(id)) return false;
  unsigned desktop = window_desktops[id];
  struct Window *p = &windows[id];
  if (p->placement == placement) return true;
  if (!commit) {
    struct RectBounds rect;
    return placement == WINDOW_FLOATING || placement_bounds_on(p,placement,&rect,desktop);
  }
  struct RectBounds restore = p->placement == WINDOW_FLOATING ? window_bounds(p) : restore_bounds(p);
  struct LayoutSlot previous=layout_slot(p);
  if (!place_window_on(p,placement,restore,desktop)) return false;
  record_placement(id,previous);
  save_window_layout(id);
  window_changed(id);
  return true;
}

enum WinId window_focus_excluding(enum WinId excluded) {
  if (desktops[current_desktop].reveal) return WIN_NONE;
  enum WinId only=WIN_NONE;
  for (unsigned i=0;i<WINDOW_WORDS;++i) {
    uint64_t bits=open_windows[i];
    if (!bits) continue;
    if (only!=WIN_NONE || (bits & (bits-1))) goto multiple;
    only=(enum WinId)(i*64+__builtin_ctzll(bits));
  }
  return only!=WIN_NONE && only!=excluded && window_visible(only) && !behind_chat(only) ? only : WIN_NONE;
multiple:
  for (int i = WIN_COUNT - 1; i >= 0; i--)
    if (order[i] != excluded && window_visible(order[i]) && !behind_chat(order[i]))
      return order[i];
  return WIN_NONE;
}
enum WinId window_focus(void) { return window_focus_excluding(WIN_NONE); }

static bool window_activate(enum WinId id) {
  if (!windows[id].open || screen_guard_active() || power_waiting()) return false;
  if (!window_on_desktop(id,current_desktop) && !windows_desktop_switch_available()) return false;
  if (id != window_focus() && window_on_desktop(id,current_desktop)) {
    desktop_discard_input();
    if (keyboard_visible()) keyboard_toggle();
  }
  window_open(id);
  return true;
}

static bool window_minimize(enum WinId id) {
  struct Window *p = &windows[id];
  if (!p->open || file_picker_belongs_to(id) || screen_guard_active() || power_waiting()) return false;
  hidden_by_group[id]=false;
  if (p->minimized) return true;
  if (id == window_focus()) {
    desktop_discard_input();
    if (keyboard_visible()) keyboard_toggle();
  }
  if (id == drag || id == adjust.window || windows_splitting()) windows_cancel_move();
  p->minimized = true;
  if (window_on_desktop(id,current_desktop) && desktop_mode() == HOME_DESKTOP && !display_motion_reduced()) {
    locker.origin = (struct ControlRect){p->x,p->y,p->w,p->h};
    locker.moving = id;
    locker.started = 0;
    locker.animating = true;
  }
  layers_dirty = true;
  window_changed(id);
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
    window_changed(id);
  }
  return true;
}

/* 焦點順序供鍵盤及視窗切換器使用。視覺順序另保留置頂與系統對話框的圖層。 */
static const enum WinId *window_layers(void) {
  if (!layers_dirty) return visual_order;
  bool pinned = false;
  for (int i = 0; i < WIN_COUNT; ++i)
    if (windows[i].pinned && window_visible((enum WinId)i)) { pinned = true; break; }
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

static enum WinId window_id(const char *key,size_t length) {
  for (int i = 0; i < WIN_COUNT; ++i) {
    const char *candidate = window_specs[i].key;
    if (candidate && strlen(candidate) == length && !memcmp(candidate,key,length)) return (enum WinId)i;
  }
  return WIN_NONE;
}

static unsigned desktop_number(const char *value) {
  if (!*value || value[1] || value[0] < '1' || value[0] > '0'+VIRTUAL_DESKTOP_LIMIT) return 0;
  return (unsigned)(value[0]-'0');
}

static const char *open_background(const enum WinId *ids,size_t count,unsigned number,bool create);

static const char *move_windows(const enum WinId *ids,size_t count,unsigned number,bool create);

static const char *parse_window_ids(const char *keys,size_t length,enum WinId *ids,size_t *number) {
  size_t count = 0;
  const char *end = keys+length;
  for (;;) {
    const char *comma = memchr(keys,',',(size_t)(end-keys));
    enum WinId id = window_id(keys,(size_t)((comma ? comma : end)-keys));
    if (id == WIN_NONE || count == WIN_COUNT) return "unknown";
    for (size_t i=0;i<count;i++) if (ids[i] == id) return "duplicate";
    ids[count++] = id;
    if (!comma) break;
    keys = comma+1;
  }
  *number = count;
  return NULL;
}

static const char *desktop_window_keys(bool moving,const char *keys,size_t length,unsigned number,bool create) {
  enum WinId ids[WIN_COUNT];
  size_t count = 0;
  const char *error = parse_window_ids(keys,length,ids,&count);
  if (error) return error;
  return moving ? move_windows(ids,count,number,create) : open_background(ids,count,number,create);
}

// 識別碼僅表示本次桌面工作階段裡的物件。空桌面也能區分，關閉後不會重用編號。
enum { ORDER_BYTES = VIRTUAL_DESKTOP_LIMIT * 17 };
static void desktop_order(char out[ORDER_BYTES]) {
  static uint64_t serial;
  if (!serial) {
    struct timespec now = {0};
    clock_gettime(CLOCK_REALTIME,&now);
    serial = (uint64_t)now.tv_sec*1000000000u + (uint64_t)now.tv_nsec;
  }
  for (unsigned i=0;i<desktop_count;++i) {
    if (!desktops[i].identity) desktops[i].identity = ++serial;
    if (i) out[17*i-1] = ',';
    snprintf(out+17*i,17,"%016llx",(unsigned long long)desktops[i].identity);
  }
}

const char *windows_desktop_name(unsigned number) {
  return number && number<=desktop_count ? desktops[number-1].name : "";
}

void windows_desktop_label(unsigned number,char out[DESKTOP_LABEL_BYTES]) {
  const char *name=windows_desktop_name(number);
  if (*name) snprintf(out,DESKTOP_LABEL_BYTES,"%u · %s",number,name);
  else snprintf(out,DESKTOP_LABEL_BYTES,"%s %u",tr(T_virtual_desktop),number);
}

// 改名只影響選單和工具清單，保持視窗層及對話焦點不變。
bool windows_desktop_rename(unsigned number,const char *name,unsigned revision) {
  if (!number || number>desktop_count || revision!=desktop_revision || !windows_desktop_switch_available() ||
      !name || strlen(name)>=DESKTOP_NAME_BYTES || !desktop_valid_workspace_name(name,strlen(name))) return false;
  char *stored=desktops[number-1].name;
  if (strcmp(stored,name)) {
    strcpy(stored,name);
    ++desktop_revision;
    desktop_invalidate();
  }
  return true;
}

enum { DESKTOP_STAMP_BYTES=25 };
// 桌面順序和名稱在同一個事件內核對。首次建立身分後，重啟產生新的版本範圍。
static void desktop_stamp(char out[DESKTOP_STAMP_BYTES]) {
  snprintf(out,DESKTOP_STAMP_BYTES,"%016llx%08x",(unsigned long long)desktops[0].identity,desktop_revision);
}

static size_t desktop_request(const char *request,char *reply,size_t capacity) {
  const char *error = NULL;
  // 舊版 d1 用戶端仍可讀取原有命令。排序核對與異動在同一次事件完成。
  bool named = !strncmp(request,"v3\t",3);
  bool ordered = named || !strncmp(request,"v2\t",3);
  if (ordered) request+=3;
  if (named && !strncmp(request,"rename\t",7)) {
    char sequence[ORDER_BYTES], stamp[DESKTOP_STAMP_BYTES];
    desktop_order(sequence);
    desktop_stamp(stamp);
    const char *p=request+7;
    if (*p<'1' || *p>'0'+VIRTUAL_DESKTOP_LIMIT || p[1]!='\t') error="desktop-number";
    else if (strncmp(p+2,stamp,DESKTOP_STAMP_BYTES-1) || p[DESKTOP_STAMP_BYTES+1]!='\t') error="desktop-changed";
    else {
      const char *name=p+DESKTOP_STAMP_BYTES+2;
      unsigned number=(unsigned)(*p-'0');
      if (number>desktop_count) error="desktop-number";
      else if (!desktop_valid_workspace_name(name,strlen(name))) error="desktop-name";
      else if (!windows_desktop_rename(number,name,desktop_revision)) error="unavailable";
    }
  } else if (ordered && !strncmp(request,"reorder\t",8)) {
    char sequence[ORDER_BYTES];
    desktop_order(sequence);
    const char *p = request+8;
    if (strlen(p)<5 || p[1]!='\t' || p[3]!='\t' || p[0]<'1' || p[0]>'0'+VIRTUAL_DESKTOP_LIMIT ||
        p[2]<'1' || p[2]>'0'+VIRTUAL_DESKTOP_LIMIT) error = "desktop-number";
    else if (strcmp(p+4,sequence)) error = "desktop-order";
    else if (!windows_desktop_reorder((unsigned)(p[0]-'0'),(unsigned)(p[2]-'0'))) error = "unavailable";
  } else if (!strcmp(request,"new") || !strcmp(request,"new-background")) {
    if (desktop_count >= VIRTUAL_DESKTOP_LIMIT) error = "desktop-limit";
    else if (!(request[3] ? windows_desktop_create_background() : windows_desktop_create())) error = "unavailable";
  } else if (!strncmp(request,"switch\t",7) || !strncmp(request,"close\t",6)) {
    bool closing = *request == 'c';
    unsigned number = desktop_number(request+(closing ? 6 : 7));
    if (!number || number > desktop_count) error = "desktop-number";
    else if (closing && desktop_count == 1) error = "last-desktop";
    else if (!(closing ? windows_desktop_close(number) : windows_desktop_switch(number))) error = "unavailable";
  } else if (!strncmp(request,"move\t",5) || !strncmp(request,"open\t",5)) {
    const char *key = request+5, *number_text = strchr(key,'\t');
    bool create = number_text && !strcmp(number_text+1,"new");
    unsigned number = number_text ? desktop_number(number_text+1) : 0;
    size_t length = number_text ? (size_t)(number_text-key) : 0;
    if (!create && (!number || number > desktop_count)) error = "desktop-number";
    else if (*request == 'm' && length == 7 && !memcmp(key,"focused",7)) {
      enum WinId id = window_focus();
      error = id == WIN_NONE ? "unknown" : move_windows(&id,1,number,create);
    } else error = desktop_window_keys(*request == 'm',key,length,number,create);
  } else if (strcmp(request,"list")) error = "desktop-command";

  char sequence[ORDER_BYTES];
  char stamp[DESKTOP_STAMP_BYTES];
  if (ordered && !error) desktop_order(sequence);
  if (named && !error) desktop_stamp(stamp);
  int written = error ? snprintf(reply,capacity,"E\t%s\n",error) :
    named ? snprintf(reply,capacity,"d3\t%u\t%u\t%s\t%s",current_desktop+1,desktop_count,sequence,stamp) :
    ordered ? snprintf(reply,capacity,"d2\t%u\t%u\t%s\n",current_desktop+1,desktop_count,sequence) :
    snprintf(reply,capacity,"d1\t%u\t%u\n",current_desktop+1,desktop_count);
  if (written < 0 || (size_t)written >= capacity) return 0;
  size_t length = (size_t)written;
  if (error) return length;
  if (named) {
    for (unsigned i=0;i<desktop_count;++i) {
      written=snprintf(reply+length,capacity-length,"\t%s%s",desktops[i].name,i+1==desktop_count ? "\n" : "");
      if (written<0 || (size_t)written>=capacity-length) return 0;
      length+=(size_t)written;
    }
  }
  for (int i=WIN_COUNT-1;i>=0;--i) {
    enum WinId id = order[i];
    unsigned desktop = window_desktop(id);
    if (!desktop) continue;
    written = snprintf(reply+length,capacity-length,"%u\t%s\t%d\n",desktop,window_key(id),windows[id].minimized);
    if (written < 0 || (size_t)written >= capacity-length) return 0;
    length += (size_t)written;
  }
  return length;
}

// 只追蹤這次批次最小化的視窗。手動開啟、移動或關閉會取消其還原資格。
static int other_windows(enum WinId keep,bool restore,enum WinId *ids) {
  if (!windows_desktop_switch_available() || !window_can_pin(keep) || window_focus()!=keep ||
      desktops[current_desktop].fullscreen!=WIN_NONE) return -1;
  int count=0;
  for (enum WinId id=0;id<WIN_COUNT;++id) {
    if (id==keep || window_desktop(id)!=current_desktop+1) continue;
    if (restore ? hidden_by_group[id] && windows[id].minimized : !windows[id].minimized)
      ids[count++]=id;
  }
  return count;
}

static void apply_other_windows(enum WinId keep,bool restore,const enum WinId *ids,int count) {
  if (!count) return;
  windows_switcher_cancel();
  windows_cancel_move();
  locker.animating=false;
  for (int i=0;i<count;++i) {
    enum WinId id=ids[i];
    hidden_by_group[id]=windows[id].minimized=!restore;
  }
  layers_dirty=true;
  if (restore && window_focus()!=keep) raise_window(keep);
  desktop_message_publish(DESKTOP_WINDOW_CHANGED,UINT64_MAX);
  desktop_invalidate();
}

enum OtherWindowsAction windows_other_action(bool apply) {
  enum WinId keep=window_focus(), ids[WIN_COUNT];
  int count=other_windows(keep,true,ids);
  bool restore=count>0;
  if (!count) count=other_windows(keep,false,ids);
  if (count<=0) return OTHERS_NONE;
  if (apply) apply_other_windows(keep,restore,ids,count);
  return restore ? OTHERS_RESTORE : OTHERS_MINIMIZE;
}

static size_t other_request(const char *request,enum WinId keep,bool restore,char *reply,size_t capacity) {
  enum WinId ids[WIN_COUNT];
  int count=other_windows(keep,restore,ids);
  int n=count<0 ? snprintf(reply,capacity,"E\tunavailable\n") :
                  snprintf(reply,capacity,"others\t%s\n",request);
  if (n<0 || (size_t)n>=capacity) return 0;
  size_t length=n;
  if (count<0) return length;
  for (int i=0;i<count;++i) {
    n=snprintf(reply+length,capacity-length,"%s\n",window_key(ids[i]));
    if (n<0 || (size_t)n>=capacity-length) return 0;
    length+=n;
  }
  apply_other_windows(keep,restore,ids,count);
  return length;
}

static const char *swap_problem(enum WinId first,enum WinId second) {
  if ((unsigned)first >= WIN_COUNT || (unsigned)second >= WIN_COUNT) return "unknown";
  if (first == second) return "pair";
  const struct Window *a = &windows[first], *b = &windows[second];
  if (!a->open || !b->open) return "closed";
  unsigned desktop = window_desktops[first];
  if (!window_can_pin(first) || !window_can_pin(second) || desktop >= desktop_count ||
      desktop != window_desktops[second] || desktops[desktop].fullscreen != WIN_NONE ||
      desktops[desktop].reveal || a->minimized || b->minimized ||
      !windows_desktop_switch_available()) return "unavailable";
  if (a->w < bound(b->min_w,1,workspace.w) || a->h < bound(b->min_h,1,workspace.h) ||
      b->w < bound(a->min_w,1,workspace.w) || b->h < bound(a->min_h,1,workspace.h)) return "size";
  return NULL;
}

static void apply_layout_slot(enum WinId id,enum WindowPlacement placement,struct RectBounds bounds) {
  struct Window *p = &windows[id];
  if (p->placement == WINDOW_FLOATING) {
    p->old_x = p->x;
    p->old_y = p->y;
    p->old_w = p->w;
    p->old_h = p->h;
  }
  p->placement = placement;
  set_window_bounds(p,bounds);
  // 置中重排依還原尺寸計算，保留視窗自己的還原座標。
  if (p->placement == WINDOW_CENTER) {
    p->old_w = p->w;
    p->old_h = p->h;
  }
  save_window_layout(id);
}

static void commit_swap(enum WinId first,enum WinId second) {
  const enum WinId ids[] = {first,second};
  const struct RectBounds slots[] = {window_bounds(&windows[second]),window_bounds(&windows[first])};
  const enum WindowPlacement modes[] = {windows[second].placement,windows[first].placement};
  if (window_desktops[first] == current_desktop) windows_cancel_move();
  struct LayoutSnapshot start;
  layout_snapshot(window_desktops[first],&start);
  for (int i=0;i<2;++i) {
    apply_layout_slot(ids[i],modes[i],slots[i]);
  }
  record_layout(window_desktops[first],&start,ids,2);
  desktop_message_publish(DESKTOP_WINDOW_CHANGED,UINT64_MAX);
  desktop_invalidate();
}

static size_t swap_request(const char *request,char *reply,size_t capacity) {
  const char *sep = strchr(request,'\t');
  enum WinId first = sep ? window_id(request,(size_t)(sep-request)) : WIN_NONE;
  enum WinId second = sep ? window_id(sep+1,strlen(sep+1)) : WIN_NONE;
  const char *error = swap_problem(first,second);
  int n = error ? snprintf(reply,capacity,"E\t%s\n",error) :
                  snprintf(reply,capacity,"swap\t%u\n",window_desktop(first));
  if (n < 0 || (size_t)n >= capacity) return 0;
  if (error) return n;
  size_t header = n, length = header;
  for (int pass=0;pass<2;++pass) {
    if (pass) {
      // 位置對調後兩列總長度不變。先確認整份回覆放得下才修改視窗。
      if (length-header >= capacity-length) return 0;
      commit_swap(first,second);
    }
    for (int i=0;i<2;++i) {
      enum WinId id = i ? second : first;
      const struct Window *p = &windows[id];
      n = snprintf(reply+length,capacity-length,"%s\t%s\t%d\t%d\t%d\t%d\n",
                   window_key(id),placement_keys[p->placement],p->x,p->y,p->w,p->h);
      if (n < 0 || (size_t)n >= capacity-length) return 0;
      length += n;
    }
  }
  return length;
}

size_t windows_request(const char *request,char *reply,size_t capacity) {
  if (!strncmp(request,"swap\t",5)) return swap_request(request+5,reply,capacity);
  if (!strncmp(request,"desktop\t",8)) return desktop_request(request+8,reply,capacity);
  if (!strncmp(request,"split\t",6)) return split_request(request+6,reply,capacity);
  if (!strncmp(request,"arrange\t",8)) return layout_request(request+8,reply,capacity);
  if (!strncmp(request,"pair\t",5)) return pair_request(request+5,reply,capacity);
  bool details = !strcmp(request,"list-details");
  bool all = details || !strcmp(request,"list-all");
  const char *error = NULL;
  const char *args = strchr(request,'\t');
  if (args) {
    const char *key = args+1, *tile = strchr(key,'\t');
    size_t key_length = tile ? (size_t)(tile-key) : strlen(key);
    size_t op_length = (size_t)(args-request);
    enum WinId id = window_id(key,key_length);
    bool geometry = !tile && op_length == 8 && !memcmp(request,"geometry",8);
    bool focus = !tile && op_length == 5 && !memcmp(request,"focus",5);
    bool minimize = !tile && op_length == 8 && !memcmp(request,"minimize",8);
    if (id == WIN_NONE) error = "unknown";
    else if (!windows[id].open) error = "closed";
    else if (!tile && !strncmp(request,"layout-history\t",15)) {
      if (window_can_pin(id)) return layout_status(id,reply,capacity);
      error = "unavailable";
    }
    else if (!tile && (!strncmp(request,"undo-layout\t",12) || !strncmp(request,"redo-layout\t",12)))
      return replay_layout(id,request[0]=='r',reply,capacity);
    else if (!tile && !strncmp(request,"minimize-others\t",16))
      return other_request(request,id,false,reply,capacity);
    else if (!tile && !strncmp(request,"restore-others\t",15))
      return other_request(request,id,true,reply,capacity);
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
        else if (window_desktops[id] != current_desktop) {
          if (!background_place_allowed(id)) error = "unavailable";
          else if (!windows_background_place(id,placement,true)) error = "size";
        } else if (!placement_allowed(id)) error = "unavailable";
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
    if(details) {
      const char *app=window_is_content(id)?app_window_id(id):"";
      if(app[strspn(app,"abcdefghijklmnopqrstuvwxyz0123456789-_.")])app="";
      written=snprintf(reply+length,capacity-length,"%s\t%d\t%d\t%d\t%u\t%s\t%s\n",
                       window_specs[id].key,p->pinned,p->minimized,id==focus,window_desktop(id),
                       app,window_is_content(id)?window_title(id):"");
    } else {
      written=snprintf(reply+length,capacity-length,"%s\t%d\t%d\t%d\n",
                       window_specs[id].key,p->pinned,p->minimized,id==focus);
    }
    if (written < 0 || (size_t)written >= capacity-length) return 0;
    length += (size_t)written;
  }
  return length;
}

enum WinId window_fullscreen_id(void) {
  if (desktops[current_desktop].fullscreen == WIN_NONE || screen_guard_active() || power_waiting()) return WIN_NONE;
  return desktops[current_desktop].fullscreen == window_focus() ? desktops[current_desktop].fullscreen : WIN_NONE;
}
bool window_fullscreen_set(enum WinId id,bool enabled) {
  if ((unsigned)id >= WIN_COUNT) return false;
  if (enabled) {
    if (id == desktops[current_desktop].fullscreen || id != window_focus() || screen_guard_active() || power_waiting() ||
        file_picker_belongs_to(id)) return false;
    windows_cancel_move();
    desktops[current_desktop].fullscreen = id;
  } else {
    bool found = false;
    for (unsigned desktop=0;desktop<desktop_count;++desktop) {
      if (desktops[desktop].fullscreen != id) continue;
      desktops[desktop].fullscreen = WIN_NONE;
      found = true;
    }
    if (!found) return false;
  }
  desktop_invalidate();
  return true;
}

bool windows_desktop_showing(void) { return desktops[current_desktop].reveal == SHOW_DESKTOP; }
void windows_reveal_conversation(void) {
  if (!windows_desktop_available() || power_waiting() || screen_guard_active()) return;
  desktop_commit_input();
  if (keyboard_visible()) keyboard_toggle();
  windows_switcher_cancel();
  windows_cancel_move();
  desktops[current_desktop].fullscreen = WIN_NONE;
  desktops[current_desktop].reveal = SHOW_CONVERSATION;
  layers_dirty = true;
  desktop_invalidate();
}
void windows_desktop_restore(void) {
  if (!desktops[current_desktop].reveal) return;
  desktops[current_desktop].reveal = SHOW_WINDOWS;
  layers_dirty = true;
  desktop_invalidate();
}
bool windows_desktop_available(void) {
  return !windows[WIN_INSTALL].open;
}

bool windows_desktop_switch_available(void) {
  return windows_desktop_available() && !screen_guard_active() && !power_waiting() &&
         !windows[WIN_FILE_PICKER].open && !windows[WIN_APP_REVIEW].open && !screenshot_selecting();
}

static void prepare_desktop_change(void) {
  desktop_commit_input();
  keyboard_hide();
  linux_context_dismiss();
  shell_menu_close();
  windows_switcher_cancel();
  windows_cancel_move();
  windows_locker_close();
  locker.animating = false;
}

static void desktops_changed(void) {
  layers_dirty = true;
  desktop_message_publish(DESKTOP_WINDOW_CHANGED,UINT64_MAX);
  desktop_invalidate();
}

bool windows_desktop_switch(unsigned number) {
  if (!number || number > desktop_count) return false;
  if (current_desktop == number-1) return true;
  if (!windows_desktop_switch_available()) return false;
  prepare_desktop_change();
  current_desktop = number-1;
  fit_desktop_windows(current_desktop);
  desktops_changed();
  return true;
}

static unsigned moved_index(unsigned index,unsigned from,unsigned to) {
  if (index == from) return to;
  if (from < index && index <= to) return index-1;
  if (to <= index && index < from) return index+1;
  return index;
}

bool windows_desktop_reorder(unsigned source,unsigned target) {
  if (!source || source>desktop_count || !target || target>desktop_count ||
      !windows_desktop_switch_available() || drag!=WIN_NONE || windows_adjusting() || windows_splitting()) return false;
  if (source==target) return true;
  // 只改編號，切換畫面或重排視窗會中斷輸入、動畫與復原紀錄。
  unsigned from=source-1, to=target-1;
  struct VirtualDesktop moving=desktops[from];
  if (from<to) memmove(desktops+from,desktops+from+1,(to-from)*sizeof moving);
  else memmove(desktops+to+1,desktops+to,(from-to)*sizeof moving);
  desktops[to]=moving;
  current_desktop=moved_index(current_desktop,from,to);
  for (enum WinId id=0;id<WIN_COUNT;++id)
    window_desktops[id]=(uint8_t)moved_index(window_desktops[id],from,to);
  ++desktop_revision;
  desktops_changed();
  return true;
}

static bool append_desktop(void) {
  if (desktop_count >= VIRTUAL_DESKTOP_LIMIT || !windows_desktop_switch_available()) return false;
  ++desktop_revision;
  desktops[desktop_count++] = (struct VirtualDesktop){
    .split_ratios={SPLIT_SCALE/2,SPLIT_SCALE/2},.fullscreen=WIN_NONE,
  };
  return true;
}

bool windows_desktop_create_background(void) {
  if (!append_desktop()) return false;
  desktops_changed();
  return true;
}

bool windows_desktop_create(void) {
  return append_desktop() && windows_desktop_switch(desktop_count);
}

// 先驗證可移動的視窗，再建立桌面。全程不切換目前桌面。
bool windows_move_new_background(const enum WinId *ids,size_t count) {
  return ids && count && count <= WIN_COUNT && !move_windows(ids,count,0,true);
}

bool window_move_to_new_desktop(enum WinId id) {
  return windows_move_new_background(&id,1);
}

bool window_can_move_to_desktop(enum WinId id,unsigned number) {
  unsigned origin = window_desktop(id);
  return origin && number && number <= desktop_count && number != origin && windows_desktop_switch_available();
}

// 同一輪桌面事件先驗證整組，再一次更新歸屬、配置及畫面。
static const char *move_windows(const enum WinId *ids,size_t count,unsigned number,bool create) {
  bool pending = false, moving_focus = false;
  enum WinId focus = window_focus();
  for (size_t i=0;i<count;i++) {
    unsigned origin = window_desktop(ids[i]);
    if (!origin) return "closed";
    if (!create && origin == number) continue;
    pending = true;
    if (origin == current_desktop+1 && ids[i] == focus) moving_focus = true;
  }
  if (!pending) return NULL;
  if (create) {
    if (desktop_count >= VIRTUAL_DESKTOP_LIMIT) return "desktop-limit";
    if (!append_desktop()) return "unavailable";
    number = desktop_count;
  } else if (!windows_desktop_switch_available()) return "unavailable";
  if (moving_focus) prepare_desktop_change();
  for (size_t i=0;i<count;i++) {
    enum WinId id = ids[i];
    unsigned origin = window_desktops[id];
    if (origin == number-1) continue;
    forget_window_history(id);
    if (desktops[origin].fullscreen == id) desktops[origin].fullscreen = WIN_NONE;
    hidden_by_group[id]=false;
    window_desktops[id] = (uint8_t)(number-1);
  }
  fit_desktop_windows(number-1);
  desktops_changed();
  return NULL;
}

bool window_move_to_desktop(enum WinId id,unsigned number) {
  return window_can_move_to_desktop(id,number) && !move_windows(&id,1,number,false);
}

bool windows_desktop_close(unsigned number) {
  if (desktop_count <= 1 || !number || number > desktop_count || !windows_desktop_switch_available()) return false;
  unsigned removed = number-1, neighbor = removed ? removed-1 : 1;
  if (current_desktop == removed) {
    prepare_desktop_change();
  } else {
    // 背景桌面併回時保留使用者的輸入狀態，併入視窗排在既有視窗後方。
    enum WinId merged[WIN_COUNT];
    int next = 0;
    for (int i=0;i<WIN_COUNT;++i)
      if (window_desktop(order[i]) == number) merged[next++] = order[i];
    for (int i=0;i<WIN_COUNT;++i)
      if (window_desktop(order[i]) != number) merged[next++] = order[i];
    memcpy(order,merged,sizeof order);
  }
  unsigned destination = neighbor - (neighbor > removed);
  forget_layout(removed);
  forget_layout(neighbor);
  for (enum WinId id=0;id<WIN_COUNT;++id) {
    if (window_desktops[id] == removed) {
      hidden_by_group[id]=false;
      window_desktops[id] = (uint8_t)destination;
    }
    else if (window_desktops[id] > removed) --window_desktops[id];
  }
  ++desktop_revision;
  --desktop_count;
  memmove(desktops+removed,desktops+removed+1,(desktop_count-removed)*sizeof desktops[0]);
  desktops[desktop_count]=(struct VirtualDesktop){0};
  if (current_desktop == removed) {
    current_desktop = destination;
    desktops[current_desktop].reveal = SHOW_WINDOWS;
  } else if (current_desktop > removed) --current_desktop;
  fit_desktop_windows(destination);
  if (current_desktop != destination) fit_desktop_windows(current_desktop);
  desktops_changed();
  return true;
}

void windows_desktop_toggle(void) {
  if (power_waiting() || screen_guard_active() || !windows_desktop_available()) return;
  windows_switcher_cancel();
  windows_cancel_move();
  if (!desktops[current_desktop].reveal) {
    desktop_commit_input();
    if (keyboard_visible()) keyboard_toggle();
  }
  desktops[current_desktop].fullscreen = WIN_NONE;
  desktops[current_desktop].reveal = windows_desktop_showing() ? SHOW_WINDOWS : SHOW_DESKTOP;
  layers_dirty = true;
  desktop_invalidate();
}

// 前景與背景共用程式初始化，鍵盤、焦點及桌面切換由呼叫端處理。
void window_prepare_panel(enum WinId id) {
  switch (id) {
    case WIN_TERMINAL: terminal_open(false,NULL); break;
    case WIN_MONITOR: monitor_open(); break;
    case WIN_HARDWARE: hardware_open(); break;
    case WIN_FILES: files_open(); break;
    case WIN_DEVELOPMENT: development_open(); break;
    default: break;
  }
}

bool window_background_supported(enum WinId id) {
  // 全域面板會出現在所有桌面，不能在背景啟動。
  if ((unsigned)id >= WIN_COUNT || !window_specs[id].pinnable) return false;
  return id == WIN_TERMINAL || id == WIN_MONITOR || id == WIN_HARDWARE ||
         id == WIN_FILES || id == WIN_TIME || id == WIN_CALCULATOR ||
         id == WIN_TEXT_EDITOR || id == WIN_DEVELOPMENT;
}

bool windows_open_new_background(const enum WinId *ids,size_t count) {
  return ids && count && count <= WIN_COUNT && !open_background(ids,count,0,true);
}

static void prepare_background_window(enum WinId id,unsigned number) {
  if (id == WIN_TEXT_EDITOR) text_editor_prepare_background();
  else window_prepare_panel(id);
  window_desktops[id] = (uint8_t)(number-1);
  reset_window_layout(id);
  windows[id].open = true;
  windows[id].minimized = false;
  open_windows[id/64] |= UINT64_C(1) << (id%64);
  raise_window(id);
}

static const char *open_background(const enum WinId *ids,size_t count,unsigned number,bool create) {
  // 在同一個事件內先核對所有視窗，避免部分開啟或留下空桌面。
  bool pending = false;
  for (size_t i=0;i<count;i++) {
    enum WinId id = ids[i];
    if (!window_background_supported(id)) return "unsupported";
    if (!create && number == current_desktop+1) return "foreground";
    if (!windows[id].open) pending = true;
    else if (create || window_desktop(id) != number) return "already-open";
  }
  if (!pending) return NULL;
  if (create && desktop_count >= VIRTUAL_DESKTOP_LIMIT) return "desktop-limit";
  if (create ? !append_desktop() : !windows_desktop_switch_available()) return "unavailable";
  if (create) number = desktop_count;
  for (size_t i=0;i<count;i++)
    if (!windows[ids[i]].open) prepare_background_window(ids[i],number);
  desktops_changed();
  return NULL;
}

void window_open(enum WinId id) {
  if ((unsigned)id >= WIN_COUNT) return;
  struct Window *p = &windows[id];
  if (p->open && !window_on_desktop(id,current_desktop) &&
      !windows_desktop_switch(window_desktops[id]+1)) return;
  windows_locker_close();
  if (locker.animating && locker.moving == id) locker.animating = false;
  windows_switcher_cancel();
  windows_cancel_move();
  desktops[current_desktop].reveal = SHOW_WINDOWS;
  if (id != desktops[current_desktop].fullscreen) desktops[current_desktop].fullscreen = WIN_NONE;
  if (!p->open) {
    window_desktops[id] = (uint8_t)current_desktop;
    reset_window_layout(id);
    if (id==WIN_YOURDESK_HOST && p->placement==WINDOW_FLOATING && window_on_desktop(WIN_YOURDESK,current_desktop)) {
      const struct Window *owner=&windows[WIN_YOURDESK];
      if (owner->open && !owner->minimized) {
        int right=workspace.x+workspace.w-owner->x-owner->w-10;
        int left=owner->x-workspace.x-10;
        int room=right>=left ? right:left;
        if (room>=p->min_w) {
          if (p->w>room) p->w=room;
          p->x=right>=left ? owner->x+owner->w+10:owner->x-p->w-10;
        }
      }
    }
  }
  if (window_is_content(id)) app_view_bind(id);
  p->open = true;
  open_windows[id/64] |= UINT64_C(1) << (id%64);
  hidden_by_group[id]=false;
  p->minimized = false;
  raise_window(id);
  if (file_picker_belongs_to(id)) {
    windows[WIN_FILE_PICKER].minimized = false;
    raise_window(WIN_FILE_PICKER);
  }
}
void window_open_content(const char *app_id) {
  enum WinId id=app_view_owner();
  // 同一個內容視窗可直接換成另一個應用程式，舊排列不能套到新內容。
  forget_window_history(id);
  char *key=content_keys[content_slot(id)];
  size_t length=strspn(app_id,"abcdefghijklmnopqrstuvwxyz0123456789-_.");
  if (length && length<=48 && !app_id[length] && app_id[0]>='a' && app_id[0]<='z')
    snprintf(key,sizeof content_keys[0],"app.%s",app_id);
  else strcpy(key,"app");
  window_open(id);
  struct Window *p=&windows[id];
  if (p->placement==WINDOW_FLOATING) {
    int dx=p->x+28*(int)content_slot(id), dy=p->y+28*(int)content_slot(id);
    if (dx+p->w<=workspace.x+workspace.w) p->x=dx;
    if (dy+p->h<=workspace.y+workspace.h) p->y=dy;
  }
}
void window_close(enum WinId id) {
  if (locker.animating && locker.moving == id) locker.animating = false;
  if (id == WIN_PROVIDER && !provider_close()) return;
  if (window_is_content(id)) {
    app_view_bind(id);
    if (!app_view_can_close()) return;
  }
  if (id == WIN_APP_REVIEW) app_review_close();
  if (id == WIN_TEXT_EDITOR && !text_editor_close()) return;
  if (id == WIN_WIFI && windows[id].open) linux_wifi_close();
  file_picker_window_closed(id);
  if (id == drag || id == adjust.window || windows_splitting()) windows_cancel_move();
  if ((id == WIN_INPUT || id == WIN_QUICK_LAUNCH || id == WIN_CLIPBOARD_HISTORY || id == WIN_THREAD_OPTIONS || id == WIN_DESKTOP_NAME ||
       id == WIN_CHARACTERS) && window_focus() == id)
    desktop_discard_input();
  if (id == WIN_INPUT && window_focus() == id && keyboard_visible()) keyboard_toggle();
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
  if (id == WIN_YOURDESK_HOST) yourdesk_host_dismiss();
  if (remote_viewer(id)) remote_viewer_close(remote_viewer(id));
  if (id == WIN_REPLY_QUESTION) {
    if (window_focus() == id) {
      if (reply_question_editor()) desktop_commit_input();
      desktop_discard_input();
      if (keyboard_visible()) keyboard_toggle();
    }
    reply_question_close();
  }
  if (id == WIN_FOLLOWUPS) desktop_followup_close();
  for (unsigned desktop=0;desktop<desktop_count;++desktop)
    if (desktops[desktop].fullscreen == id) desktops[desktop].fullscreen = WIN_NONE;
  hidden_by_group[id]=false;
  forget_window_history(id);
  windows[id].open = windows[id].minimized = false;
  open_windows[id/64] &= ~(UINT64_C(1) << (id%64));
  windows[id].pinned = false;
  layers_dirty = true;
  windows[id].placement = WINDOW_FLOATING;
  if (switcher.pair_anchor == id) windows_switcher_cancel();
  for (int i = 0; i < switcher.count; ++i) {
    if (switcher.ids[i] != id) continue;
    --switcher.count;
    for (int j = i; j < switcher.count; ++j) switcher.ids[j] = switcher.ids[j+1];
    if (i < switcher.selected || switcher.selected == switcher.count) --switcher.selected;
    if (!switcher.count) {
      switcher.pair_anchor = WIN_NONE;
      switcher.scroll = (struct ScrollBarInput){0};
    }
    break;
  }
  if (id == WIN_MONITOR) monitor_close();
  if (id == WIN_PLANS) plan_view_close();
  if (id == WIN_HARDWARE) hardware_close();
  if (id == WIN_SVN) svn_close();
  if (id == WIN_GIT_STATUS) git_view_close();
  if (id == WIN_PRINT) print_view_close();
  if (id == WIN_POWER_PROFILE) power_profile_close();
  if (id == WIN_AUDIO_DEVICES) audio_devices_close();
  if (id == WIN_TOOL_LOG) tool_log_clear();
  if (id == WIN_QUICK_LAUNCH) quick_launch_close();
  if (id == WIN_CLIPBOARD_HISTORY) clipboard_view_close();
  if (id == WIN_CHARACTERS) character_view_close();
  if (id == WIN_PDF_READER || id == WIN_IMAGE_VIEWER) files_reader_close(id);
  if (id == WIN_CALCULATOR) calculator_close();
  if (id == WIN_DESKTOP_NAME) shell_desktop_name_close();
  if (id == WIN_THREAD_OPTIONS) thread_options_close();
  if (id == WIN_NOTIFICATIONS) notification_view_close();
  if (id == WIN_BLUETOOTH) bluetooth_close();
  if (window_is_content(id)) { app_view_bind(id); app_view_close(); }
  if (id == WIN_TERMINAL) terminal_close(false);
  if (id == WIN_VAULT) vault_view_close();
  if (id == WIN_BROWSER) browser_close();
  window_changed(id);
}
static bool has(int x, int y, int a, int b, int w, int h) {
  return x >= a && x < a + w && y >= b && y < b + h;
}
enum WinId window_at(int x,int y) {
  const enum WinId *layers = window_layers();
  for (int i = WIN_COUNT-1; i >= 0; --i) {
    const struct Window *p = &windows[layers[i]];
    if (!window_visible(layers[i]) || !has(x,y,p->x,p->y,p->w,p->h)) continue;
    const struct Window *chat=&chat_layer()->frame;
    if (behind_chat(layers[i]) && has(x,y,chat->x,chat->y,chat->w,chat->h)) continue;
    return layers[i];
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
  if (desktops[current_desktop].reveal || window_fullscreen_id() != WIN_NONE ||
      windows[WIN_INSTALL].open || power_waiting() || screen_guard_active()) return 0;
  int tiled = 0;
  for (int i=0;i<WIN_COUNT && tiled<2;i++)
    if (window_visible((enum WinId)i) && tile_edges[windows[i].placement]) ++tiled;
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

static void apply_split_on(enum SplitAxis axis,int position,unsigned desktop) {
  struct SplitRange limits = split_limits_on(axis,desktop);
  if (limits.first > limits.last) return;
  int next = bound(position,limits.first,limits.last);
  if (next == split_position_on(axis,desktop)) return;
  remember_split(axis,next,desktop);
  save_split_ratios(desktop);
  for (int i=0;i<WIN_COUNT;i++) {
    struct Window *p = &windows[i];
    if (!p->open || (!window_specs[i].pinnable && desktop != current_desktop) || !window_on_desktop((enum WinId)i,desktop) || !tile_edges[p->placement]) continue;
    struct RectBounds rect;
    if (placement_bounds_on(p,p->placement,&rect,desktop)) set_window_bounds(p,rect);
  }
  if (desktop == current_desktop) desktop_invalidate();
}

static void apply_split(enum SplitAxis axis,int position) {
  struct LayoutSnapshot start;
  layout_snapshot(current_desktop,&start);
  apply_split_on(axis,position,current_desktop);
  record_layout(current_desktop,&start,NULL,0);
}

enum PairResult { PAIR_OK, PAIR_UNAVAILABLE, PAIR_SIZE };
struct PairLayout {
  struct RectBounds bounds[2];
  int divider;
};

static int split_percent_position(enum SplitAxis axis,int percent) {
  struct SplitRange span = split_area(axis);
  return span.first+(span.last-span.first)*percent/100;
}

static int parse_split_percent(const char *text) {
  size_t digits = strspn(text,"0123456789");
  if (!digits || digits > 3 || text[digits]) return -1;
  int percent = atoi(text);
  return percent <= 100 ? percent : -1;
}

static enum PairResult pair_layout(unsigned desktop,int percent,enum SplitAxis axis,enum WinId first,enum WinId second,struct PairLayout *layout) {
  if (desktop >= desktop_count || first == second || !window_can_pin(first) || !window_can_pin(second) ||
      !window_on_desktop(first,desktop) || !window_on_desktop(second,desktop) ||
      windows[WIN_INSTALL].open || windows[WIN_FILE_PICKER].open || screen_guard_active() ||
      power_waiting() || desktops[desktop].fullscreen != WIN_NONE) return PAIR_UNAVAILABLE;
  struct SplitRange limits = split_limits_with(axis,desktop,first,second);
  if (limits.first > limits.last) return PAIR_SIZE;
  int position = percent < 0 ? split_position_on(axis,desktop) : split_percent_position(axis,percent);
  layout->divider = bound(position,limits.first,limits.last);
  int columns = axis == SPLIT_COLUMNS ? layout->divider : split_position_on(SPLIT_COLUMNS,desktop);
  int rows = axis == SPLIT_ROWS ? layout->divider : split_position_on(SPLIT_ROWS,desktop);
  if (!placement_bounds_at(&windows[first],pair_placements[axis][0],&layout->bounds[0],columns,rows) ||
      !placement_bounds_at(&windows[second],pair_placements[axis][1],&layout->bounds[1],columns,rows))
    return PAIR_SIZE;
  return PAIR_OK;
}

// 呼叫端在提交前完成整組檢查，雙窗與多窗共用浮動位置、前景焦點及背景堆疊規則。
static void commit_layout(unsigned desktop,const enum WinId *ids,size_t count,
                          const enum WindowPlacement *placements,const struct RectBounds *bounds,
                          enum SplitAxis axis,int divider) {
  if (desktop == current_desktop) {
    if (window_focus() != ids[0]) {
      desktop_discard_input();
      if (keyboard_visible()) keyboard_toggle();
    }
    windows_cancel_move();
  }
  struct LayoutSnapshot start;
  layout_snapshot(desktop,&start);
  for (size_t i=0;i<count;++i) {
    apply_layout_slot(ids[i],placements[i],bounds[i]);
  }
  if (axis != SPLIT_AXES) apply_split_on(axis,divider,desktop);
  record_layout(desktop,&start,ids,count);
  if (desktop == current_desktop) {
    for (size_t i=count;i>0;--i) window_open(ids[i-1]);
  } else {
    // 只調整目標桌面的堆疊，保留前景組字、拖曳及鍵盤狀態。
    desktops[desktop].reveal = SHOW_WINDOWS;
    for (size_t i=count;i>0;--i) {
      hidden_by_group[ids[i-1]]=false;
      windows[ids[i-1]].minimized = false;
      raise_window(ids[i-1]);
    }
    desktops_changed();
  }
}

static enum PairResult arrange_pair(enum SplitAxis axis,enum WinId first,enum WinId second,int percent) {
  struct PairLayout layout;
  if (!window_can_pin(first)) return PAIR_UNAVAILABLE;
  unsigned desktop = window_desktops[first];
  enum PairResult result = pair_layout(desktop,percent,axis,first,second,&layout);
  if (result != PAIR_OK) return result;
  const enum WinId ids[] = {first,second};
  commit_layout(desktop,ids,2,pair_placements[axis],layout.bounds,axis,layout.divider);
  return PAIR_OK;
}

bool windows_background_pair(enum WinId first,enum WinId second,bool vertical,bool commit) {
  if (!window_can_pin(first) || window_desktops[first] == current_desktop) return false;
  enum SplitAxis axis = vertical ? SPLIT_ROWS : SPLIT_COLUMNS;
  if (commit) return arrange_pair(axis,first,second,-1) == PAIR_OK;
  struct PairLayout layout;
  return pair_layout(window_desktops[first],-1,axis,first,second,&layout) == PAIR_OK;
}

static const struct {
  const char *key;
  size_t count;
  enum WindowPlacement slots[4];
} group_layouts[GROUP_LAYOUT_COUNT] = {
  [GROUP_LEFT_MAIN]={"left-main",2,{WINDOW_LEFT_TWO_THIRDS,WINDOW_RIGHT_THIRD}},
  [GROUP_RIGHT_MAIN]={"right-main",2,{WINDOW_RIGHT_TWO_THIRDS,WINDOW_LEFT_THIRD}},
  [GROUP_TOP_MAIN]={"top-main",2,{WINDOW_TOP_TWO_THIRDS,WINDOW_BOTTOM_THIRD}},
  [GROUP_BOTTOM_MAIN]={"bottom-main",2,{WINDOW_BOTTOM_TWO_THIRDS,WINDOW_TOP_THIRD}},
  [GROUP_ROWS]={"rows",3,{WINDOW_TOP_THIRD,WINDOW_MIDDLE_THIRD,WINDOW_BOTTOM_THIRD}},
  [GROUP_THIRDS]={"thirds",3,{WINDOW_LEFT_THIRD,WINDOW_CENTER_THIRD,WINDOW_RIGHT_THIRD}},
  [GROUP_LEFT_STACK]={"left-stack",3,{WINDOW_LEFT,WINDOW_TOP_RIGHT,WINDOW_BOTTOM_RIGHT}},
  [GROUP_RIGHT_STACK]={"right-stack",3,{WINDOW_RIGHT,WINDOW_TOP_LEFT,WINDOW_BOTTOM_LEFT}},
  [GROUP_TOP_STACK]={"top-stack",3,{WINDOW_TOP,WINDOW_BOTTOM_LEFT,WINDOW_BOTTOM_RIGHT}},
  [GROUP_BOTTOM_STACK]={"bottom-stack",3,{WINDOW_BOTTOM,WINDOW_TOP_LEFT,WINDOW_TOP_RIGHT}},
  [GROUP_GRID]={"grid",4,{WINDOW_TOP_LEFT,WINDOW_TOP_RIGHT,WINDOW_BOTTOM_LEFT,WINDOW_BOTTOM_RIGHT}},
};

static const char *arrange_group(const enum WinId *ids,size_t count,enum WindowGroupLayout mode,
                                 bool background_only,bool commit) {
  if (!ids || (unsigned)mode>=GROUP_LAYOUT_COUNT || count!=group_layouts[mode].count) return "layout";
  if (!windows_desktop_switch_available() || !window_can_pin(ids[0])) return "unavailable";
  unsigned desktop=window_desktops[ids[0]];
  if (desktop>=desktop_count || (background_only && desktop==current_desktop) ||
      desktops[desktop].fullscreen!=WIN_NONE) return "unavailable";
  struct RectBounds bounds[4];
  const enum WindowPlacement *slots=group_layouts[mode].slots;
  for (size_t i=0;i<count;++i) {
    enum WinId id=ids[i];
    if (!window_can_pin(id) || !window_on_desktop(id,desktop)) return "unavailable";
    for (size_t j=0;j<i;++j) if (ids[j]==id) return "layout";
    if (!placement_bounds_on(&windows[id],slots[i],&bounds[i],desktop)) return "size";
  }
  if (commit) commit_layout(desktop,ids,count,slots,bounds,SPLIT_AXES,0);
  return NULL;
}

bool windows_background_layout(const enum WinId *ids,size_t count,enum WindowGroupLayout mode,bool commit) {
  return !arrange_group(ids,count,mode,true,commit);
}

static size_t layout_request(const char *request,char *reply,size_t capacity) {
  const char *keys=strchr(request,'\t');
  enum WindowGroupLayout mode=GROUP_LAYOUT_COUNT;
  if (keys) for (int i=0;i<GROUP_LAYOUT_COUNT;++i) {
    const char *key=group_layouts[i].key;
    if (strlen(key)==(size_t)(keys-request) && !memcmp(request,key,strlen(key))) mode=i;
  }
  enum WinId ids[WIN_COUNT];
  size_t count=0;
  const char *error=mode==GROUP_LAYOUT_COUNT ? "layout" :
    parse_window_ids(keys+1,strlen(keys+1),ids,&count);
  if (!error) error=arrange_group(ids,count,mode,false,true);
  if (error && !strcmp(error,"duplicate")) error="layout";
  int n=error ? snprintf(reply,capacity,"E\t%s\n",error) :
                snprintf(reply,capacity,"layout\t%u\n",window_desktop(ids[0]));
  if (n<0 || (size_t)n>=capacity) return 0;
  size_t length=(size_t)n;
  if (error) return length;
  for (size_t i=0;i<count;++i) {
    const struct Window *p=&windows[ids[i]];
    n=snprintf(reply+length,capacity-length,"%s\t%s\t%d\t%d\t%d\t%d\n",
               window_key(ids[i]),placement_keys[p->placement],p->x,p->y,p->w,p->h);
    if (n<0 || (size_t)n>=capacity-length) return 0;
    length+=(size_t)n;
  }
  return length;
}

static enum SplitAxis parse_split_axis(const char *name,size_t length) {
  if (length == 7 && !memcmp(name,"columns",7)) return SPLIT_COLUMNS;
  if (length == 4 && !memcmp(name,"rows",4)) return SPLIT_ROWS;
  return SPLIT_AXES;
}

static size_t pair_request(const char *request,char *reply,size_t capacity) {
  const char *names = strchr(request,'\t');
  const char *second_name = names ? strchr(names+1,'\t') : NULL;
  const char *error = NULL;
  enum SplitAxis axis = names ? parse_split_axis(request,(size_t)(names-request)) : SPLIT_AXES;
  enum WinId first = WIN_NONE, second = WIN_NONE;
  if (axis == SPLIT_AXES || !second_name) error = "pair";
  else {
    first = window_id(names+1,(size_t)(second_name-names-1));
    const char *ratio = strchr(second_name+1,'\t');
    int percent = ratio ? parse_split_percent(ratio+1) : -1;
    second = window_id(second_name+1,ratio ? (size_t)(ratio-second_name-1) : strlen(second_name+1));
    if (ratio && percent < 0) error = "split";
    else if (first == WIN_NONE || second == WIN_NONE) error = "unknown";
    else if (first == second) error = "pair";
    else if (!windows[first].open || !windows[second].open) error = "closed";
    else {
      enum PairResult result = arrange_pair(axis,first,second,percent);
      if (result == PAIR_SIZE) error = "size";
      else if (result != PAIR_OK) error = "unavailable";
    }
  }
  int written = error ? snprintf(reply,capacity,"E\t%s\n",error) :
    snprintf(reply,capacity,"a\t%s\t%s\t%s\t%d\n",
             axis == SPLIT_COLUMNS ? "columns" : "rows",window_key(first),window_key(second),split_position_on(axis,window_desktops[first]));
  return written > 0 && (size_t)written < capacity ? (size_t)written : 0;
}

static size_t split_request(const char *request,char *reply,size_t capacity) {
  const char *number = strchr(request,'\t');
  enum SplitAxis axis = number ? parse_split_axis(request,(size_t)(number-request)) : SPLIT_AXES;
  int written;
  if (axis == SPLIT_AXES) written = snprintf(reply,capacity,"E\tsplit\n");
  else {
    int percent = parse_split_percent(number+1);
    if (percent < 0) written = snprintf(reply,capacity,"E\tsplit\n");
    else if (!split_available(axis,WIN_NONE)) written = snprintf(reply,capacity,"E\tadjacent\n");
    else {
      windows_cancel_move();
      apply_split(axis,split_percent_position(axis,percent));
      written = snprintf(reply,capacity,"s\t%s\t%d\n",
                         axis == SPLIT_COLUMNS ? "columns" : "rows",split_position(axis));
    }
  }
  return written > 0 && (size_t)written < capacity ? (size_t)written : 0;
}

static enum SplitAxis split_hit(int x,int y) {
  // 分隔線握把在兩側各延伸 12 像素。其餘位置不需掃描所有可見視窗。
  if (abs(x-split_position(SPLIT_COLUMNS))>12 && abs(y-split_position(SPLIT_ROWS))>12)
    return SPLIT_AXES;
  struct SplitGrip grips[4];
  int count = split_grips(grips);
  if (!count) return SPLIT_AXES;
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
    return g->axis;
  }
  return SPLIT_AXES;
}
static bool grab_split(int x,int y) {
  enum SplitAxis axis=split_hit(x,y);
  if (axis==SPLIT_AXES) return false;
  split_drag.axis=axis;
  split_drag.start=axis==SPLIT_COLUMNS ? x : y;
  split_drag.preview=split_position(axis);
  desktop_invalidate();
  return true;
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
  drag_origin = layout_slot(p);
  drag_restore = p->placement == WINDOW_FLOATING ? grabbed : restore_bounds(p);
  title_dragged = false;
}
/* 內容矩形的四角都須落在同一個上層視窗完全不透明的視窗底色內。 */
static bool region_covered(const enum WinId *layers,int first,int x,int y,int w,int h,bool chat) {
  if (w <= 0 || h <= 0)
    return false;
  for (int i = first; i < WIN_COUNT; ++i) {
    const struct Window *front = &windows[layers[i]];
    if (!window_visible(layers[i]) || (chat && behind_chat(layers[i])))
      continue;
    int left = x - front->x, right = front->x + front->w - (x + w);
    int top = y - front->y, bottom = front->y + front->h - (y + h);
    if (left < 0 || right < 0 || top < 0 || bottom < 0)
      continue;
    if (theme_effect(THEME_TRANSLUCENCY) && top <= WINDOW_TITLE_DIVIDER)
      continue;
    int dx = bound(WINDOW_RADIUS - (left < right ? left : right), 0, WINDOW_RADIUS);
    int dy = bound(WINDOW_RADIUS - (top < bottom ? top : bottom), 0, WINDOW_RADIUS);
    if (dx * dx + dy * dy <= WINDOW_RADIUS * WINDOW_RADIUS)
      return true;
  }
  return false;
}
static bool content_covered(const enum WinId *layers,int index) {
  const struct Window *p = &windows[layers[index]];
  return region_covered(layers,index+1,p->x+2,p->y+36,p->w-4,p->h-40,false);
}
bool windows_chat_covered(int x,int y,int w,int h) {
  return region_covered(window_layers(),0,x,y,w,h,true);
}
size_t windows_above(enum WinId id,const struct Window **front) {
  const enum WinId *layers = window_layers();
  size_t n = 0;
  for (int i = WIN_COUNT-1; i >= 0 && layers[i] != id; --i)
    if (window_visible(layers[i])) front[n++] = &windows[layers[i]];
  return n;
}

bool window_content_visible(enum WinId id) {
  if ((unsigned)id >= WIN_COUNT || !window_visible(id))
    return false;
  if (desktops[current_desktop].fullscreen != WIN_NONE && desktops[current_desktop].fullscreen == window_focus()) return id == desktops[current_desktop].fullscreen;
  const enum WinId *layers = window_layers();
  for (int i = WIN_COUNT - 1; i >= 0; i--)
    if (layers[i] == id)
      return !content_covered(layers,i);
  return false;
}
int windows_width(void) { return sw; }
int windows_height(void) { return sh; }
static void cover_window_image(const enum WinId *layers,int index,int x,int y,int w,int h) {
  linux_image_occlusion(0,0,0,0);
  int solid_top = theme_effect(THEME_TRANSLUCENCY) ? WINDOW_TITLE_DIVIDER+1 : WINDOW_RADIUS;
  for (int i = index + 1; i < WIN_COUNT; ++i) {
    const struct Window *front = &windows[layers[i]];
    if (!window_visible(layers[i]))
      continue;
    /* 窗框上下緣可能會混入下層色彩。只取實心視窗底色的中央帶。 */
    struct RectBounds cover = {bound(front->x, x, x + w),
      bound(front->y + solid_top, y, y + h),
      bound(front->x + front->w, x, x + w),
      bound(front->y + front->h - WINDOW_RADIUS, y, y + h)};
    linux_image_add_occlusion(cover.left,cover.top,cover.right,cover.bottom);
  }
}
static struct ControlRect rotate_button(const struct Window *p) {
  return (struct ControlRect){p->w-(p->w<232 ? 150:187),4,32,27};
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
static void frame_button(int x,int y,enum ThemePreset style,enum Icon icon,
                         unsigned surface,unsigned ink) {
  if (style == THEME_CLASSIC) {
    rounded(x,y+1,32,25,12,LINE);
    rounded(x+1,y+2,30,23,11,surface);
  } else if (style == THEME_WORKBENCH) {
    rounded(x,y+1,32,25,6,LINE);
    rounded(x+1,y+2,30,23,5,surface);
  } else if (style == THEME_MIDNIGHT) {
    rounded(x,y+1,32,25,3,ACCENT);
    rounded(x+1,y+2,30,23,2,surface);
  } else {
    unsigned dot = icon == IC_CLOSE ? 0xef776b : icon == IC_MINIMIZE ? 0xf2c15a : 0x68c47e;
    ds_aa_circle((float)(x+16),(float)(y+13),8.5f,dot,255);
    linux_icon(icon,x+10,y+7,12,0x2e2521,0);
    return;
  }
  linux_icon(icon,x+7,y+4,18,ink,0);
}
static void draw_frame_surface(const struct Window *p,unsigned title_fill,bool clear,bool fills_content) {
  struct RectBounds body = {p->x, p->y + WINDOW_RADIUS, p->x + p->w,
                            p->y + p->h - WINDOW_RADIUS};
  struct RectBounds content = {p->x + 2, p->y + 36, p->x + p->w - 2,
                               p->y + p->h - 4};
  if (clear) {
    bool glass = theme_effect(THEME_GLASS);
    linux_protect_retained_rect(p->x-9,p->y-9,p->w+18,WINDOW_TITLE_DIVIDER+19);
    linux_backdrop_title(p->x-1,p->y-1,p->w+2,WINDOW_TITLE_DIVIDER+2,WINDOW_RADIUS+1,
                        LINE,title_fill,glass ? 150 : 189,glass);
  }
  draw_rounded(p->x - 1, p->y - 1, p->w + 2, p->h + 2, WINDOW_RADIUS + 1, LINE, &body,
               clear ? KEEP_TITLE : LINE, clear ? WINDOW_TITLE_DIVIDER+1 : 0);
  /* 標題色直接填入上方圓角，共用同一組覆蓋樣本。 */
  draw_rounded(p->x, p->y, p->w, p->h, WINDOW_RADIUS, BG, fills_content ? &content : NULL,
               clear ? KEEP_TITLE : title_fill, WINDOW_TITLE_DIVIDER);
  rect(p->x, p->y + WINDOW_TITLE_DIVIDER, p->w, 1, LINE);
}
static void draw_frame(enum WinId id, const struct Window *p, unsigned title_fill, bool controls) {
  /* Chrome 與 App 自行填滿內容區，包含載入中或失敗時的底色。 */
  bool fills_content = id == WIN_BROWSER || window_is_content(id);
  bool moving = id == drag && title_dragged && linux_host_fullscreen_supported();
  theme_window_shadow(p->x-1,p->y-1,p->w+2,p->h+2,WINDOW_RADIUS+1,moving);
  draw_frame_surface(p,title_fill,theme_effect(THEME_TRANSLUCENCY),fills_content);
  control_panel_rim(p->x,p->y,p->w,WINDOW_RADIUS);
  enum ThemePreset style = theme_drawing();
  bool modal_child = file_picker_belongs_to(id);
  bool pin_icon = controls && window_can_pin(id) && !modal_child;
  bool rotate=controls && id==WIN_ANDROID && !modal_child && p->w>=154;
  if (rotate && p->w<232) pin_icon=false;
  int title_inset = rotate ? p->w-rotate_button(p).x+4 : pin_icon ? 154 : !controls ? 14 : modal_child ? 48 : 120;
  const char *title = window_title(id);
  bool icon=id==WIN_ANDROID && p->w-title_inset>=60 && android_window_icon(p->x+14,p->y+6,22);
  if (style == THEME_STUDIO && p->w-2*title_inset >= text_width(title)+12)
    row_label(p->x+title_inset,p->y,p->w-2*title_inset,34,title,INK,1,true);
  else {
    int left = style == THEME_MIDNIGHT ? 22 : style == THEME_WORKBENCH ? 18 : 14;
    if (icon) left=40;
    int available=p->w-title_inset-left;
    if (icon && text_width(title)>available) row_label_pixels(p->x+left,p->y,available,34,title,INK,13,false);
    else row_label(p->x+left,p->y,available,34,title,INK,1,false);
  }
  if (style == THEME_WORKBENCH && id == window_focus()) {
    rect(p->x+WINDOW_RADIUS,p->y,p->w-2*WINDOW_RADIUS,2,ACCENT);
  } else if (style == THEME_MIDNIGHT) {
    ds_hud_corners(p->x-1,p->y-1,p->w+2,p->h+2,11,ACCENT);
    rounded(p->x+8,p->y+9,3,16,1,ACCENT);
    if (p->w >= 260) ds_hud_slashes(p->x+p->w-196,p->y+11,5,11,ACCENT,120);
    rect(p->x+2,p->y+35,p->w-4,1,WINDOW_CONTROL);
  }
  if (!controls) return;
  if (rotate) {
    struct ControlRect button=rotate_button(p);
    button.x+=p->x; button.y+=p->y;
    rounded(button.x,button.y,button.w,button.h,8,WINDOW_CONTROL);
    linux_icon(android_width>android_height ? IC_TURN_LEFT:IC_TURN_RIGHT,button.x+6,button.y+3,20,ACCENT,0);
    control_hint(button,T_android_rotate);
  }
  if (pin_icon) {
    struct ControlRect button = pin_button(p);
    int x = p->x+button.x, y = p->y+button.y;
    rounded(x,y,button.w,button.h,8,p->pinned ? TINT : WINDOW_CONTROL);
    linux_icon(IC_PIN,x+8,y+5,16,p->pinned ? ACCENT : DIM,0);
    control_hint((struct ControlRect){x,y,button.w,button.h},p->pinned ? T_window_unpin : T_window_pin);
  }
  if (!modal_child) {
    title_hint(p,WINDOW_ACTION_ZOOM,p->placement != WINDOW_FLOATING ? T_window_restore : T_window_maximize);
    title_hint(p,WINDOW_ACTION_MINIMIZE,T_window_minimize);
    frame_button(p->x+p->w-113,p->y+4,style,p->placement != WINDOW_FLOATING ? IC_RESTORE : IC_MAXIMIZE,
                 WINDOW_CONTROL,WINDOW_CONTROL_TEXT);
    frame_button(p->x+p->w-76,p->y+4,style,IC_MINIMIZE,WINDOW_CONTROL,WINDOW_CONTROL_TEXT);
  }
  title_hint(p,WINDOW_ACTION_CLOSE,T_window_close);
  frame_button(p->x+p->w-39,p->y+4,style,IC_CLOSE,DANGER_SURFACE,DANGER_INK);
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
  return desktop_mode() != HOME_DESKTOP && !desktops[current_desktop].reveal && windows[id].open && windows[id].minimized &&
         window_on_desktop(id,current_desktop) &&
         (window_specs[id].pinnable || !shell_bar_restores(id,sw)) &&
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

enum { LOCKER_INSET=10, LOCKER_HEADER=40, LOCKER_ROW=40, LOCKER_MAX_ROWS=7 };
struct LockerList {
  enum WinId ids[WIN_COUNT];
  struct ControlRect button,panel;
  struct ListView list;
  struct ScrollBar bar;
  int count;
};
static enum Icon switcher_icon(enum WinId id);
static void window_app_icon(enum WinId id,int x,int y,int size) {
  if (id==WIN_ANDROID && android_window_icon(x,y,size)) return;
  const char *app = shell_window_app_id(id);
  if (*app) theme_app_icon(x,y,size,app,window_title(id));
  else theme_symbol_icon(x,y,size,switcher_icon(id),0x426981);
}

// 僅繪製能容納的應用圖示與其餘數量，不建立桌面快照或保留額外圖層。
void windows_desktop_icons(unsigned number,int x,int y,int width,int height,uint32_t ink) {
  if (!number || number>desktop_count || width<24) return;
  enum WinId first[3];
  unsigned count=0;
  for (int i=WIN_COUNT-1;i>=0;--i) {
    enum WinId id=order[i];
    if (window_desktop(id)!=number) continue;
    if (count<3) first[count]=id;
    ++count;
  }
  unsigned slots=(unsigned)width/24;
  if (slots>3) slots=3;
  unsigned shown=count<=slots ? count : (unsigned)(width-24)/24;
  if (shown>3) shown=3;
  for (unsigned i=0;i<shown;++i) {
    window_app_icon(first[i],x,y+(height-20)/2,20);
    x+=24;
  }
  if (count>shown) {
    char more[12];
    snprintf(more,sizeof more,"+%u",count-shown);
    row_label(x,y,width-(int)shown*24,height,more,ink,1,false);
  }
}

static struct LockerList locker_layout(void) {
  struct LockerList shelf = {0};
  if ((desktop_mode() != HOME_DESKTOP && !desktops[current_desktop].reveal) ||
      !windows_desktop_available() || window_fullscreen_id() != WIN_NONE || screen_guard_active() ||
      power_waiting() || keyboard_visible() || windows[WIN_FILE_PICKER].open) return shelf;
  if (workspace.w < 96 || workspace.h < LOCKER_HEADER+LOCKER_ROW+86) return shelf;
  for (int i=WIN_COUNT-1; i>=0; --i) {
    enum WinId id = order[i];
    if (windows[id].open && windows[id].minimized && window_on_desktop(id,current_desktop)) shelf.ids[shelf.count++] = id;
  }
  if (!shelf.count) return shelf;
  const int right = workspace.x+workspace.w-LOCKER_INSET;
  const int bottom = workspace.y+workspace.h-LOCKER_INSET;
  shelf.button = control_quick_button(right-CONTROL_QUICK_WIDTH,bottom-CONTROL_QUICK_HEIGHT);
  int width = workspace.w-2*LOCKER_INSET;
  if (width > 320) width = 320;
  int limit = bound((shelf.button.y-workspace.y-LOCKER_HEADER-24)/LOCKER_ROW,1,LOCKER_MAX_ROWS);
  int rows = shelf.count < limit ? shelf.count : limit;
  int height = LOCKER_HEADER+rows*LOCKER_ROW+8;
  shelf.panel = (struct ControlRect){right-width,shelf.button.y-height-8,width,height};
  locker.first = bound(locker.first,0,shelf.count-rows);
  locker.selected = bound(locker.selected,0,shelf.count-1);
  int padding = shelf.count > rows ? 22 : 12;
  struct ControlRect list = {shelf.panel.x+6,shelf.panel.y+LOCKER_HEADER,width-padding,rows*LOCKER_ROW};
  shelf.list = list_view(list,LOCKER_ROW);
  shelf.bar = scroll_bar((struct ControlRect){list.x+list.w+2,list.y+1,10,list.h-2},
                         (size_t)shelf.count,(size_t)rows,(size_t)locker.first);
  return shelf;
}

void windows_locker_close(void) {
  if (!locker.open) return;
  locker.open = false;
  locker.scroll = (struct ScrollBarInput){0};
  desktop_invalidate();
}

bool windows_locker_overlay(int x,int y) {
  struct LockerList shelf = locker_layout();
  return shelf.count && (control_contains(shelf.button,x,y) ||
                         (locker.open && control_contains(shelf.panel,x,y)));
}

unsigned windows_locker_hint(int x,int y,struct ControlRect *target) {
  struct LockerList shelf = locker_layout();
  if (!locker.open && shelf.count && control_contains(shelf.button,x,y)) {
    *target = shelf.button;
    return T_window_locker;
  }
  return 0;
}

static void locker_restore(enum WinId id) {
  windows_locker_close();
  window_activate(id);
}

bool windows_locker_tap(int x,int y) {
  struct LockerList shelf = locker_layout();
  if (shelf.count && control_contains(shelf.button,x,y)) {
    if (locker.open) windows_locker_close();
    else {
      locker.first = locker.selected = 0;
      locker.open = true;
      desktop_invalidate();
    }
    return true;
  }
  if (!locker.open) return false;
  if (!shelf.count || !control_contains(shelf.panel,x,y)) {
    windows_locker_close();
    return false;
  }
  size_t position = (size_t)locker.first;
  if (scroll_bar_press(shelf.bar,&locker.scroll,x,y,hal.millis(),&position)) {
    locker.first = (int)position;
    desktop_invalidate();
  } else {
    int row = list_view_hit(shelf.list,x,y);
    if (row >= 0) locker_restore(shelf.ids[locker.first+row]);
  }
  return true;
}

bool windows_locker_scroll(int x,int y,int lines) {
  if (!locker.open) return false;
  struct LockerList shelf = locker_layout();
  if (!shelf.count || !control_contains(shelf.panel,x,y)) return false;
  locker.first = (int)scroll_step((size_t)locker.first,shelf.bar.last,lines);
  scroll_bar_show(&locker.scroll,hal.millis());
  desktop_invalidate();
  return true;
}

bool windows_locker_motion(int y,bool down) {
  if (!locker.scroll.dragging) return false;
  struct LockerList shelf = locker_layout();
  size_t position = (size_t)locker.first;
  if (scroll_bar_motion(shelf.bar,&locker.scroll,y,down && shelf.count,hal.millis(),&position)) {
    locker.first = (int)position;
    desktop_invalidate();
  }
  return true;
}

bool windows_locker_key(unsigned key,bool down,bool reverse) {
  if (!locker.open) return false;
  struct LockerList shelf = locker_layout();
  if (!shelf.count) { windows_locker_close(); return false; }
  int step;
  switch (key) {
  case KEY_ESCAPE: if (down) windows_locker_close(); return true;
  case KEY_ENTER: case KEY_KP_ENTER: case KEY_SPACE:
    if (down) locker_restore(shelf.ids[locker.selected]);
    return true;
  case KEY_UP: step = -1; break;
  case KEY_DOWN: step = 1; break;
  case KEY_TAB: step = reverse ? -1 : 1; break;
  default: return false;
  }
  if (down) {
    locker.selected = (locker.selected+step+shelf.count)%shelf.count;
    if (locker.selected < locker.first) locker.first = locker.selected;
    if (locker.selected >= locker.first+shelf.list.rows)
      locker.first = locker.selected-shelf.list.rows+1;
    scroll_bar_show(&locker.scroll,hal.millis());
    desktop_invalidate();
  }
  return true;
}

bool windows_locker_animating(void) { return locker.animating; }

void windows_locker_tick(uint64_t now) {
  if (scroll_bar_tick(&locker.scroll,now)) desktop_invalidate();
  if (!locker.animating) return;
  if ((locker.started && now-locker.started >= LOCKER_ANIMATION_MS) || display_motion_reduced() ||
      desktop_mode() != HOME_DESKTOP || window_fullscreen_id() != WIN_NONE || screen_guard_active())
    locker.animating = false;
  desktop_invalidate();
}

static void draw_locker(void) {
  struct LockerList shelf = locker_layout();
  if (!shelf.count) {
    windows_locker_close();
    return;
  }
  linux_protect_retained_rect(shelf.button.x,shelf.button.y,shelf.button.w,shelf.button.h);
  control_icon_face(shelf.button,IC_ARCHIVE,locker.open);
  if (locker.animating) {
    struct ControlRect from = locker.origin, to = shelf.button;
    uint64_t now = hal.millis();
    if (!locker.started) locker.started = now;
    float t = (float)(now-locker.started)/LOCKER_ANIMATION_MS;
    t = t < 1 ? t*t*(3-2*t) : 1;
    struct ControlRect ghost = {from.x+(int)((to.x-from.x)*t),from.y+(int)((to.y-from.y)*t),
                                from.w+(int)((to.w-from.w)*t),from.h+(int)((to.h-from.h)*t)};
    if (t < 0.995f) {
      linux_protect_retained_rect(ghost.x,ghost.y,ghost.w,ghost.h);
      control_card(ghost.x,ghost.y,ghost.w,ghost.h);
      int title_height = ghost.h > 64 ? 36 : 24;
      linux_icon(switcher_icon(locker.moving),ghost.x+10,ghost.y+(title_height-18)/2,18,ACCENT,0);
      if (ghost.w > 100)
        row_label(ghost.x+36,ghost.y,ghost.w-48,title_height,window_title(locker.moving),INK,1,false);
    }
  }
  if (!locker.open) return;
  struct ControlRect box = shelf.panel;
  linux_protect_retained_rect(box.x,box.y,box.w,box.h);
  theme_panel_surface(box.x,box.y,box.w,box.h,(int)theme_drawing_spec(theme_drawing()).radius,LINE,MENU_SURFACE);
  row_label(box.x+14,box.y,box.w-28,LOCKER_HEADER,tr(T_window_locker),INK,1,false);
  for (int i=0; i<shelf.list.rows; ++i) {
    const int index = locker.first+i;
    enum WinId id = shelf.ids[index];
    struct ControlRect row = list_view_row(shelf.list,i);
    list_view_row_draw(row,index == locker.selected,i%2);
    window_app_icon(id,row.x+7,row.y+7,26);
    row_label(row.x+39,row.y,row.w-50,row.h,window_title(id),INK,1,false);
  }
  scroll_bar_draw(shelf.bar,&locker.scroll);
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

static void draw_layer(void (*content)(enum WinId, int, int),bool below) {
  enum WinId focus = window_focus();
  const enum WinId *layers = window_layers();
  for (int i = 0; i < WIN_COUNT; i++) {
    enum WinId id = layers[i];
    const struct Window *p = &windows[id];
    if (!window_visible(id) || behind_chat(id)!=below)
      continue;
    if (window_is_content(id)) app_view_bind(id);
    control_hint_owner(id);
    linux_protect_retained_rect(p->x-1,p->y-1,p->w+2,p->h+2);
    draw_frame(id,p,id == focus ? TITLE_SURFACE : ROW_SURFACE,true);
    int x = p->x + 2, y = p->y + 36, w = p->w - 4, h = p->h - 40;
    bool draws_image = id == WIN_PDF_READER || id == WIN_IMAGE_VIEWER || id == WIN_BROWSER || window_is_content(id) || (id == WIN_FILES && files_image_visible());
    if (draws_image && content_covered(layers,i)) {
      /* 客體仍接收新尺寸與畫格。3D 場景則保留原本的渲染回呼。 */
      if (!window_is_content(id) || app_view_prepare_web(w, h))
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
}
void windows_draw_behind_chat(void (*content)(enum WinId, int, int)) {
  if (!chat_layer()->frame.pinned) draw_layer(content,true);
}
void windows_draw(void (*content)(enum WinId, int, int)) {
  draw_layer(content,false);
  int index = 0;
  for (int i = 0; i < WIN_COUNT; i++)
    if (minimized_tile_visible(i)) {
      struct ControlRect r = minimized_tile(index++);
      linux_protect_retained_regions();
      control_face(r.x,r.y,r.w,r.h,false);
      label(r.x+8,r.y+8,window_title(i),INK,1,r.x+r.w-4);
    }
  draw_split_handles();
  if (windows_adjusting()) draw_keyboard_adjustment();
  else if (drag != WIN_NONE && snap_preview != WINDOW_FLOATING) {
    struct RectBounds preview;
    if (placement_bounds(&windows[drag],snap_preview,&preview)) draw_geometry_outline(preview);
  }
  draw_locker();
}
static struct ControlRect chat_button(const struct Window *p,bool zoom) {
  return (struct ControlRect){p->x+p->w-(zoom ? 40 : p->pinned ? 40 : 78),3+p->y,33,26};
}
void windows_chat_controls(void) {
  const struct Window *p=&chat_layer()->frame;
  struct ControlRect pin=chat_button(p,false);
  rounded(pin.x,pin.y,pin.w,pin.h,8,p->pinned ? TINT : WINDOW_CONTROL);
  linux_icon(IC_PIN,pin.x+8,pin.y+5,16,p->pinned ? ACCENT : DIM,0);
  control_hint(pin,p->pinned ? T_chat_float : T_chat_fix);
  if (!p->pinned) {
    struct ControlRect zoom=chat_button(p,true);
    bool full=p->placement==WINDOW_MAXIMIZED;
    frame_button(zoom.x,zoom.y,theme_drawing(),full ? IC_RESTORE : IC_MAXIMIZE,WINDOW_CONTROL,DIM);
    control_hint(zoom,full ? T_window_restore : T_window_maximize);
  }
}

static bool chat_at(int x,int y) {
  const struct Window *p=&chat_layer()->frame;
  return chat_visible() && has(x,y,p->x,p->y,p->w,p->h);
}
static bool press_chat(int x,int y) {
  struct ChatLayer *layer=chat_layer();
  struct Window *p=&layer->frame;
  if (control_contains(chat_button(p,false),x,y)) {
    p->pinned=!p->pinned;
    if (p->pinned) memset(layer->behind,0,sizeof layer->behind);
    else layer->positioned=true;
    desktop_invalidate();
    return true;
  }
  if (p->pinned) return false;
  if (window_focus()!=WIN_NONE) desktop_commit_input();
  for (enum WinId i=0;i<WIN_COUNT;++i)
    layer->behind[i]=window_visible(i) && !windows[i].pinned && i!=WIN_FILE_PICKER && i!=WIN_INSTALL && !file_picker_belongs_to(i);
  layers_dirty=true;
  desktop_invalidate();
  if (control_contains(chat_button(p,true),x,y)) {
    place_window(p,p->placement==WINDOW_MAXIMIZED ? WINDOW_FLOATING : WINDOW_MAXIMIZED,window_bounds(p));
    return true;
  }
  unsigned edges=edge_at(p,x-p->x,y-p->y);
  if (!edges && y-p->y>=CHAT_CAPTION_HEIGHT) return false;
  grab_window(WIN_NONE,p,x,y,edges);
  chat_drag=true;
  return true;
}
static enum CursorShape edge_cursor(unsigned edges) {
  return cursor_for_edges(edges&EDGE_LEFT,edges&EDGE_RIGHT,edges&EDGE_TOP,edges&EDGE_BOTTOM);
}
enum CursorShape windows_drag_cursor(void) {
  if (chat_drag || drag!=WIN_NONE) return edge_cursor(resize_edges);
  if (windows_splitting()) return split_drag.axis==SPLIT_COLUMNS ? POINTER_HORIZONTAL : POINTER_VERTICAL;
  enum CursorShape widget=desktop_design_drag_cursor();
  return widget!=POINTER_ARROW ? widget : files_drag_cursor();
}
enum CursorShape windows_cursor_shape(int x,int y) {
  enum CursorShape active=windows_drag_cursor();
  if (active!=POINTER_ARROW) return active;
  enum SplitAxis axis=split_hit(x,y);
  if (axis!=SPLIT_AXES) return axis==SPLIT_COLUMNS ? POINTER_HORIZONTAL : POINTER_VERTICAL;
  enum WinId id=window_at(x,y);
  if (id==WIN_NONE && chat_at(x,y)) {
    const struct Window *p=&chat_layer()->frame;
    if (control_contains(chat_button(p,false),x,y) ||
        (!p->pinned && control_contains(chat_button(p,true),x,y))) return POINTER_HAND;
    if (!p->pinned) return edge_cursor(edge_at(p,x-p->x,y-p->y));
  }
  if (id==WIN_NONE) return desktop_design_cursor(x,y);
  if (file_picker_belongs_to(id)) return POINTER_ARROW;
  const struct Window *p=&windows[id];
  x-=p->x;
  y-=p->y;
  if ((id==WIN_ANDROID && p->w>=154 && control_contains(rotate_button(p),x,y)) ||
      (window_can_pin(id) && control_contains(pin_button(p),x,y)) ||
      control_contains(title_button(p,WINDOW_ACTION_CLOSE),x,y) ||
      control_contains(title_button(p,WINDOW_ACTION_MINIMIZE),x,y) ||
      control_contains(title_button(p,WINDOW_ACTION_ZOOM),x,y)) return POINTER_HAND;
  unsigned edges=edge_at(p,x,y);
  if (edges) return edge_cursor(edges);
  if (id==WIN_FILES) return files_cursor_at(x-2,y-36,p->w-4,p->h-40);
  if (id==WIN_CALCULATOR && calculator_input_hit(x-2,y-36,p->w-4)) return POINTER_TEXT;
  if (id==WIN_TEXT_EDITOR && text_editor_pointer_field(x-2,y-36,p->w-4,p->h-40)) return POINTER_TEXT;
  return POINTER_ARROW;
}
bool windows_press(int x, int y,
                   void (*content)(enum WinId, int, int, int, int)) {
  enum WinId minimized = windows_minimized_at(x,y,NULL);
  if (minimized != WIN_NONE) {
    window_activate(minimized);
    return true;
  }
  // 與游標及繪製順序一致，先處理覆蓋在對話視窗上方的分隔線。
  if (grab_split(x,y)) return true;
  enum WinId id = window_at(x,y);
  if (id==WIN_NONE && chat_at(x,y)) return press_chat(x,y);
  if (id != WIN_NONE) {
    const struct Window *p = &windows[id];
    int xx = x - p->x, yy = y - p->y;
    if (file_picker_belongs_to(id)) {
      if (control_contains(title_button(p,WINDOW_ACTION_CLOSE),xx,yy)) window_close(id);
      else window_open(WIN_FILE_PICKER);
      return true;
    }
    raise_window(id);
    if (id==WIN_ANDROID && p->w>=154 && control_contains(rotate_button(p),xx,yy)) {
      android_rotate();
      return true;
    }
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
  if (!chat_drag && drag == WIN_NONE && !windows_adjusting() && !windows_splitting()) return;
  chat_drag=false;
  adjust.window = WIN_NONE;
  drag = WIN_NONE;
  snap_preview = WINDOW_FLOATING;
  split_drag.axis = SPLIT_AXES;
  desktop_invalidate();
}

bool windows_adjusting(void) { return adjust.window != WIN_NONE; }
bool windows_splitting(void) { return split_drag.axis != SPLIT_AXES; }

static bool choose_partner(enum WinId first,enum PartnerMode mode,bool pick);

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
  case WINDOW_ACTION_UNDO: case WINDOW_ACTION_REDO:
    replay_layout(id,action==WINDOW_ACTION_REDO,NULL,0);
    break;
  case WINDOW_ACTION_ZOOM: {
    struct LayoutSlot previous=layout_slot(p);
    if (place_window(p,p->placement == WINDOW_FLOATING ? WINDOW_MAXIMIZED : WINDOW_FLOATING,window_bounds(p))) {
      record_placement(id,previous);
      save_window_layout(id);
      desktop_invalidate();
    }
    break;
  }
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
  case WINDOW_ACTION_SWAP:
    if (choose_partner(id,PARTNER_SWAP,true)) keyboard_hide();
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
      struct LayoutSlot previous=layout_slot(p);
      set_window_bounds(p,after);
      p->placement = WINDOW_FLOATING;
      record_placement(adjust.window,previous);
      save_window_layout(adjust.window);
      window_changed(adjust.window);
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
    case KEY_5: placement = WINDOW_CENTER; break;
    case KEY_6: placement = WINDOW_LEFT_THIRD; break;
    case KEY_7: placement = WINDOW_CENTER_THIRD; break;
    case KEY_8: placement = WINDOW_RIGHT_THIRD; break;
    case KEY_9: placement = WINDOW_LEFT_TWO_THIRDS; break;
    case KEY_0: placement = WINDOW_RIGHT_TWO_THIRDS; break;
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

bool windows_translating(void) {
  return drag != WIN_NONE && title_dragged && !resize_edges && !chat_drag;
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
  if (!chat_drag && drag == WIN_NONE) return false;
  struct Window *p = chat_drag ? &chat_layer()->frame : &windows[drag];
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
      struct RectBounds rect={left,top,right,bottom};
      if (p==&windows[WIN_ANDROID]) {
        if (!(resize_edges&(EDGE_TOP|EDGE_BOTTOM))) {
          rect.bottom=bound(top+40+(right-left-4)*android_height/android_width,top+1,workspace.y+workspace.h);
        } else if (!(resize_edges&(EDGE_LEFT|EDGE_RIGHT))) {
          rect.right=bound(left+4+(bottom-top-40)*android_width/android_height,left+1,workspace.x+workspace.w);
        }
        rect=android_fit(rect,resize_edges);
      }
      set_window_bounds(p,rect);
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
    if (!chat_drag) snap_preview = placement_at(p,x,y);
  } else if (!chat_drag && title_dragged) {
    enum WindowPlacement placement = placement_at(p,x,y);
    if (placement != WINDOW_FLOATING) place_window(p,placement,drag_restore);
  }
  if (!down) {
    if (!chat_drag && (title_dragged || resize_edges)) {
      record_placement(drag,drag_origin);
      save_window_layout(drag);
      window_changed(drag);
    }
    windows_cancel_move();
  }
  return true;
}

bool windows_switcher_active(void) { return switcher.count > 0; }

bool windows_switcher_available(void) {
  for (int id = 0; id < WIN_COUNT; ++id)
    if (windows[id].open && window_on_desktop((enum WinId)id,current_desktop)) return true;
  return false;
}

static void switcher_show(bool hold_alt,int selected) {
  windows_locker_close();
  windows_cancel_move();
  switcher.hold_alt = hold_alt;
  switcher.first = 0;
  switcher.selected = selected;
  switcher.scroll = (struct ScrollBarInput){0};
  desktop_invalidate();
}

static bool choose_partner(enum WinId first,enum PartnerMode mode,bool pick) {
  if (!window_can_pin(first) || window_desktops[first] != current_desktop ||
      sh < SWITCHER_HEADER+SWITCHER_ROW+30 || (pick && windows_switcher_active())) return false;
  enum SplitAxis axis = mode == PARTNER_ROWS ? SPLIT_ROWS : SPLIT_COLUMNS;
  struct PairLayout layout;
  for (int i=WIN_COUNT-1;i>=0;--i) {
    enum WinId id = order[i];
    if (mode == PARTNER_SWAP ? swap_problem(first,id) != NULL :
                               pair_layout(current_desktop,-1,axis,first,id,&layout) != PAIR_OK) continue;
    if (!pick) return true;
    switcher.ids[switcher.count++] = id;
  }
  if (!switcher.count) return false;
  switcher.pair_anchor = first;
  switcher.partner = mode;
  switcher_show(false,0);
  return true;
}

bool windows_swap_available(enum WinId first) {
  return choose_partner(first,PARTNER_SWAP,false);
}

bool windows_pair_available(enum WinId first,bool vertical) {
  return choose_partner(first,vertical ? PARTNER_ROWS : PARTNER_COLUMNS,false);
}

bool windows_pair_pick(enum WinId first,bool vertical) {
  return choose_partner(first,vertical ? PARTNER_ROWS : PARTNER_COLUMNS,true);
}

void windows_switcher_open(bool hold_alt,bool reverse) {
  if (power_waiting() || screen_guard_active() || sh < SWITCHER_HEADER+SWITCHER_ROW+30) return;
  if (windows_switcher_active()) return;
  enum WinId focus = window_focus();
  if (focus != WIN_NONE) switcher.ids[switcher.count++] = focus;
  for (int i = WIN_COUNT-1; i >= 0; --i) {
    enum WinId id = order[i];
    if (id != focus && windows[id].open && window_on_desktop(id,current_desktop)) switcher.ids[switcher.count++] = id;
  }
  if (!switcher.count) return;
  switcher.pair_anchor = WIN_NONE;
  int selected = hold_alt && focus != WIN_NONE && switcher.count > 1 ?
                 (reverse ? switcher.count-1 : 1) : 0;
  switcher_show(hold_alt,selected);
}

void windows_switcher_cancel(void) {
  if (!windows_switcher_active()) return;
  switcher.count = 0;
  switcher.pair_anchor = WIN_NONE;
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
  const enum WinId first = switcher.pair_anchor;
  const enum PartnerMode mode = switcher.partner;
  windows_switcher_cancel();
  if (first == WIN_NONE) window_activate(id);
  else if (mode == PARTNER_SWAP) {
    if (first == window_focus() && !swap_problem(first,id)) commit_swap(first,id);
  } else arrange_pair(mode == PARTNER_ROWS ? SPLIT_ROWS : SPLIT_COLUMNS,first,id,-1);
}

static enum Icon switcher_icon(enum WinId id) {
  switch (id) {
  case WIN_QUICK_LAUNCH: return IC_SEARCH;
  case WIN_TOOL_LOG: return tool_catalog_active() ? IC_GRID_VIEW : IC_LIST_VIEW;
  case WIN_INSTALL: return IC_APPS;
  case WIN_FILE_PICKER: return IC_FOLDER;
  case WIN_FILE_TRANSFERS: return IC_COPY;
  case WIN_VIDEO: return IC_PLAY;
  case WIN_MEDIA: return media_host_spotify() ? IC_VOLUME : media_host_streaming() ? IC_FILM : IC_PLAY;
  case WIN_VNC_SHARE: case WIN_YOURDESK: return IC_MONITOR;
  case WIN_PDF_READER: return IC_FILE;
  case WIN_IMAGE_VIEWER: return IC_IMAGE;
  case WIN_YOURDESK_HOST: case WIN_VNC_VIEWER: return IC_LINK;
  case WIN_CONTENT: case WIN_CONTENT_2: case WIN_CONTENT_3: case WIN_CONTENT_4: case WIN_ANDROID: case WIN_APP_REVIEW: case WIN_STARTUP_APPS: return IC_APPS;
  case WIN_BROWSER: return browser_service() == BROWSER_SPOTIFY ? IC_VOLUME : browser_streaming() ? IC_FILM : IC_BROWSER;
  case WIN_NOTIFICATIONS: return IC_BELL;
  case WIN_DESKTOP_NAME: return IC_PATH_EDIT;
  case WIN_THREAD_OPTIONS: case WIN_REPLY_QUESTION: return IC_CHAT;
  case WIN_FOLLOWUPS: return IC_TIME;
  case WIN_WIDGET_GALLERY: return IC_SMALL_GRID;
  case WIN_MOUSE: case WIN_TOUCHPAD: return IC_MOUSE;
  case WIN_MOUSE_KEYS: return IC_KEYBOARD;
  case WIN_AUDIO_DEVICES: return IC_VOICE;
  case WIN_SVN: case WIN_GIT_STATUS: return IC_BRANCH;
  case WIN_MEMORY: return IC_BOOKMARK;
  default: return quick_launch_window_icon(id);
  }
}

void windows_switcher_draw(void) {
  if (!windows_switcher_active()) return;
  struct SwitcherLayout layout = switcher_layout();
  struct ControlRect box = layout.panel;
  linux_protect_retained_regions();
  theme_panel_surface(box.x,box.y,box.w,box.h,(int)theme_drawing_spec(theme_drawing()).radius,LINE,MENU_SURFACE);
  unsigned title = switcher.pair_anchor == WIN_NONE ? T_window_switcher :
                   switcher.partner == PARTNER_SWAP ? T_window_swap_pick :
                   switcher.partner == PARTNER_ROWS ? T_window_pair_pick_bottom : T_window_pair_pick_right;
  int title_width = box.w-58;
  if (switcher.count > layout.list.rows && box.w >= 260) {
    char position[32];
    snprintf(position,sizeof position,"%d / %d",switcher.selected+1,switcher.count);
    int width = text_width(position);
    title_width -= width+10;
    row_label(layout.close.x-8-width,box.y,width,SWITCHER_HEADER,position,DIM,1,false);
  }
  row_label(box.x+14,box.y,title_width,SWITCHER_HEADER,tr(title),INK,1,false);
  control_icon_face(layout.close,IC_CLOSE,false);
  for (int i = 0; i < layout.list.rows; ++i) {
    int index = switcher.first+i;
    enum WinId id = switcher.ids[index];
    struct ControlRect row = list_view_row(layout.list,i);
    list_view_row_draw(row,index == switcher.selected,index%2 != 0);
    window_app_icon(id,row.x+7,row.y+7,26);
    int end = row.x+row.w-10;
    if (row.w >= 200) {
      char digit[] = {(char)('1'+i),0};
      end -= 22;
      row_label(end,row.y,22,row.h,digit,index == switcher.selected ? ACCENT : DIM,1,true);
      end -= 6;
    }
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

static int switcher_number_row(unsigned key) {
  static const unsigned keypad[] = {KEY_KP_1,KEY_KP_2,KEY_KP_3,KEY_KP_4,KEY_KP_5,KEY_KP_6,KEY_KP_7,KEY_KP_8};
  if (key >= KEY_1 && key <= KEY_8) return (int)(key-KEY_1);
  for (size_t i=0;i<sizeof keypad/sizeof *keypad;++i)
    if (key == keypad[i]) return (int)i;
  return -1;
}

bool windows_switcher_key(unsigned key,bool down,bool alt,bool reverse) {
  if (!windows_switcher_active()) return false;
  if (!down) {
    if (switcher.hold_alt && !alt && (key == KEY_LEFT_ALT || key == KEY_RIGHT_ALT))
      switcher_activate(switcher.selected);
    return true;
  }
  int row = switcher_number_row(key);
  if (key == KEY_ESCAPE) windows_switcher_cancel();
  else if (key == KEY_ENTER || key == KEY_KP_ENTER) switcher_activate(switcher.selected);
  else if (key == KEY_PAGEUP || key == KEY_PAGEDOWN) {
    int rows = switcher_layout().list.rows;
    int delta = key == KEY_PAGEUP ? -rows : rows;
    int first = switcher.first;
    switcher_choose(switcher.selected+delta);
    switcher.first = bound(first+delta,0,switcher.count-rows);
  } else if (row >= 0) {
    int rows = switcher_layout().list.rows;
    if (row < rows) {
      if (switcher.hold_alt) switcher_choose(switcher.first+row);
      else switcher_activate(switcher.first+row);
    }
  } else if (key == KEY_HOME || key == KEY_END)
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
