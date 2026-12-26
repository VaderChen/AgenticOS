#pragma once
#include "../display/display-cursor.h"
enum CursorShape windows_drag_cursor(void);
enum CursorShape windows_cursor_shape(int x,int y);
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
enum WinId {
  WIN_WIFI,
  WIN_POWER,
  WIN_TIME,
  WIN_APPS,
  WIN_CONSOLE,
  WIN_INPUT,
  WIN_VOICE,
  WIN_LANGUAGE,
  WIN_ACCOUNT,
  WIN_USAGE,
  WIN_SETTINGS,
  WIN_ABOUT,
  WIN_CONTENT,
  WIN_PLANS, WIN_TERMINAL, WIN_BROWSER, WIN_MONITOR,
  WIN_VOLUME, WIN_DISPLAY, WIN_HARDWARE, WIN_BLUETOOTH,
  WIN_INSTALL, WIN_OTA, WIN_PROVIDER, WIN_DEVELOPMENT, WIN_POWER_ACTIONS, WIN_VAULT, WIN_FILES, WIN_TOOL_LOG,
  WIN_SCREENSHOT, WIN_VIDEO, WIN_FILE_PICKER, WIN_APP_REVIEW, WIN_TEXT_EDITOR, WIN_MEDIA,
  WIN_QUICK_LAUNCH, WIN_NOTIFICATIONS, WIN_CLIPBOARD_HISTORY, WIN_THREAD_OPTIONS, WIN_DOCK, WIN_REPLY_QUESTION,
  WIN_CHARACTERS, WIN_CALCULATOR, WIN_COLOR_METER, WIN_GIT_STATUS, WIN_VNC_SHARE, WIN_PRINT,
  WIN_YOURDESK, WIN_VNC_VIEWER, WIN_YOURDESK_HOST, WIN_MOUSE, WIN_MEMORY, WIN_STARTUP_APPS,
  WIN_POWER_PROFILE, WIN_FILE_TRANSFERS, WIN_AUDIO_DEVICES, WIN_MOUSE_KEYS, WIN_WIDGET_GALLERY, WIN_TOUCHPAD,
  WIN_FOLLOWUPS, WIN_SVN, WIN_CONTENT_2, WIN_CONTENT_3, WIN_CONTENT_4, WIN_ANDROID, WIN_PDF_READER, WIN_IMAGE_VIEWER, WIN_DESKTOP_NAME, WIN_COUNT,
  WIN_NONE
};
// 保留原本視窗編號，額外視窗共用桌面的可見性與工作區管理。
enum { CONTENT_LIMIT = 4 };
static inline bool window_is_content(enum WinId id) {
  return id==WIN_CONTENT || (id>=WIN_CONTENT_2 && id<=WIN_CONTENT_4);
}
static inline unsigned content_slot(enum WinId id) {
  return id==WIN_CONTENT ? 0 : (unsigned)(id-WIN_CONTENT_2)+1;
}
static inline enum WinId content_window(unsigned slot) {
  return slot ? (enum WinId)(WIN_CONTENT_2+slot-1) : WIN_CONTENT;
}
enum WindowPlacement { WINDOW_FLOATING, WINDOW_LEFT, WINDOW_RIGHT, WINDOW_MAXIMIZED,
                       WINDOW_TOP_LEFT, WINDOW_TOP_RIGHT, WINDOW_BOTTOM_LEFT, WINDOW_BOTTOM_RIGHT,
                       WINDOW_TOP, WINDOW_BOTTOM, WINDOW_CENTER,
                       WINDOW_LEFT_THIRD, WINDOW_CENTER_THIRD, WINDOW_RIGHT_THIRD,
                       WINDOW_LEFT_TWO_THIRDS, WINDOW_RIGHT_TWO_THIRDS,
                       WINDOW_TOP_THIRD, WINDOW_MIDDLE_THIRD, WINDOW_BOTTOM_THIRD,
                       WINDOW_TOP_TWO_THIRDS, WINDOW_BOTTOM_TWO_THIRDS,
                       WINDOW_PLACEMENTS };
enum WindowContext { WINDOW_CONTEXT_NONE, WINDOW_CONTEXT_CONTENT, WINDOW_CONTEXT_TITLE };
enum WindowAction { WINDOW_ACTION_MOVE, WINDOW_ACTION_RESIZE, WINDOW_ACTION_ZOOM,
                    WINDOW_ACTION_MINIMIZE, WINDOW_ACTION_PIN, WINDOW_ACTION_TILE, WINDOW_ACTION_SWAP, WINDOW_ACTION_UNDO, WINDOW_ACTION_REDO, WINDOW_ACTION_CLOSE,
                    WINDOW_ACTION_COUNT };
struct Window {
  int x, y, w, h;
  int old_x, old_y, old_w, old_h;
  int min_w, min_h;
  enum WindowPlacement placement;
  bool open, minimized, pinned;
};
struct ControlRect;
enum { WINDOWS_REPLY_LIMIT = 8192 };
enum { VIRTUAL_DESKTOP_LIMIT = 8, DESKTOP_NAME_BYTES = 97, DESKTOP_LABEL_BYTES = DESKTOP_NAME_BYTES + 12 };
const char *windows_desktop_name(unsigned number);
void windows_desktop_label(unsigned number,char out[DESKTOP_LABEL_BYTES]);
bool windows_desktop_rename(unsigned number,const char *name,unsigned revision);
unsigned windows_desktop_count(void);
unsigned windows_desktop_current(void);
unsigned window_desktop(enum WinId id);
bool windows_desktop_switch_available(void);
bool windows_desktop_switch(unsigned number);
bool windows_desktop_reorder(unsigned source,unsigned target);
unsigned windows_desktop_revision(void);
void windows_desktop_icons(unsigned number,int x,int y,int width,int height,uint32_t ink);
bool windows_desktop_create(void);
bool windows_desktop_create_background(void);
bool window_background_supported(enum WinId id);
bool windows_move_new_background(const enum WinId *ids,size_t count);
bool windows_open_new_background(const enum WinId *ids,size_t count);
bool window_move_to_new_desktop(enum WinId id);
bool windows_desktop_close(unsigned number);
bool window_move_to_desktop(enum WinId id,unsigned number);
bool window_can_move_to_desktop(enum WinId id,unsigned number);
void windows_receive_message(uint32_t topic,uint64_t changed);
void windows_size(int width, int height);
int windows_width(void);
int windows_height(void);
void window_prepare_panel(enum WinId id);
void window_open(enum WinId id);
void window_open_content(const char *app_id);
void window_close(enum WinId id);
enum WinId window_focus(void);
enum WinId window_focus_excluding(enum WinId excluded);
void window_android_content_size(unsigned width,unsigned height);
const struct Window *window_get(enum WinId id);
bool window_can_pin(enum WinId id);
enum WinId window_at(int x,int y);
enum WinId windows_minimized_at(int x,int y,struct ControlRect *target);
size_t windows_request(const char *request,char *reply,size_t capacity);
bool window_can_place(enum WinId id,enum WindowPlacement placement);
bool window_place(enum WinId id,enum WindowPlacement placement);
bool windows_background_place(enum WinId id,enum WindowPlacement placement,bool commit);
enum WindowGroupLayout { GROUP_THIRDS, GROUP_LEFT_STACK, GROUP_RIGHT_STACK, GROUP_TOP_STACK, GROUP_BOTTOM_STACK, GROUP_ROWS, GROUP_GRID,
                         GROUP_LEFT_MAIN, GROUP_RIGHT_MAIN, GROUP_TOP_MAIN, GROUP_BOTTOM_MAIN, GROUP_LAYOUT_COUNT };
bool windows_background_layout(const enum WinId *ids,size_t count,enum WindowGroupLayout mode,bool commit);
bool windows_background_pair(enum WinId first,enum WinId second,bool vertical,bool commit);
bool windows_can_undo_layout(enum WinId id);
bool windows_can_redo_layout(enum WinId id);
bool windows_swap_available(enum WinId first);
bool windows_pair_available(enum WinId first,bool vertical);
bool windows_pair_pick(enum WinId first,bool vertical);
size_t windows_above(enum WinId id,const struct Window **front);
bool window_content_visible(enum WinId id);
enum WinId window_fullscreen_id(void);
bool window_fullscreen_set(enum WinId id,bool enabled);
const char *window_title(enum WinId id);
const char *window_key(enum WinId id);
void window_draw_loading(enum WinId id, const char *stage, uint64_t started, int width);
void windows_refresh_loading(uint64_t now);
struct DockWorkspace;
enum { CHAT_CAPTION_HEIGHT=32 };
struct DockWorkspace windows_chat_area(struct DockWorkspace initial);
void windows_chat_controls(void);
void windows_draw_behind_chat(void (*content)(enum WinId, int, int));
void windows_draw(void (*content)(enum WinId, int, int));
void windows_draw_power_wait(int width, int height);
bool windows_press(int x, int y,
                   void (*content)(enum WinId, int, int, int, int));
bool windows_title_hold_at(int x,int y);
enum WindowContext windows_context(int x, int y, bool (*content)(enum WinId, int, int, int, int));
void windows_title_action(enum WinId id, enum WindowAction action);
bool windows_translating(void);
bool windows_move(int x, int y, bool down);
bool window_resizing(enum WinId id);
void windows_cancel_move(void);
bool windows_adjusting(void);
void windows_adjust_key(unsigned key, bool down, bool fine);
bool windows_place_key(unsigned key, bool down);
bool windows_splitting(void);
bool windows_split_key(unsigned key,bool down,bool fine);
bool windows_desktop_showing(void);
bool windows_chat_covered(int x,int y,int w,int h);
bool windows_cover_half(int width,int height);
void windows_locker_close(void);
bool windows_locker_overlay(int x,int y);
unsigned windows_locker_hint(int x,int y,struct ControlRect *target);
bool windows_locker_tap(int x,int y);
bool windows_locker_scroll(int x,int y,int lines);
bool windows_locker_motion(int y,bool down);
bool windows_locker_key(unsigned key,bool down,bool reverse);
bool windows_locker_animating(void);
void windows_locker_tick(uint64_t now);
bool windows_desktop_available(void);
void windows_desktop_toggle(void);
enum OtherWindowsAction { OTHERS_NONE, OTHERS_MINIMIZE, OTHERS_RESTORE };
enum OtherWindowsAction windows_other_action(bool apply);
void windows_desktop_restore(void);
void windows_reveal_conversation(void);
bool windows_switcher_available(void);
bool windows_switcher_active(void);
void windows_switcher_open(bool hold_alt, bool reverse);
void windows_switcher_cancel(void);
void windows_switcher_draw(void);
bool windows_switcher_close_hit(int x, int y, struct ControlRect *target);
bool windows_switcher_key(unsigned key, bool down, bool alt, bool reverse);
void windows_switcher_tap(int x, int y);
void windows_switcher_scroll(int x, int y, int lines);
void windows_switcher_hover(int x, int y);
bool windows_switcher_motion(int y, bool down);
void windows_switcher_tick(uint64_t now);
void rounded(int x, int y, int w, int h, int radius, unsigned color);
/* opaque 指定稍後會被不透明內容覆蓋的區域，座標與圓角矩形相同。 */
void rounded_behind(int x, int y, int w, int h, int radius, unsigned color, const struct ControlRect *opaque);
