#define _POSIX_C_SOURCE 200809L
#include "quick-launch.h"
#include "../ui/theme-runtime.h"
#include "../input/clipboard.h"
#include "../ui/collection.h"
#include "desktop-open.h"
#include "../files/file-wire.h"
#include "../ui/input-text.h"
#include "../monitor/monitor-view.h"
#include "shell-menu.h"
#include "strings.h"
#include "../ui/surface.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

enum { SEARCH_TOP = 70, ROW_H = 42, FOOT_H = 40, APP_RESULTS = 12, FILE_RESULTS = 16, RECENT_RESULTS = 32,
       CHAT_PAGE = 24, CHAT_LIMIT = 240, DELAY_MS = 100, REPLY_MS = 10000 };
static const struct {
  enum WinId window;
  enum Icon icon;
  const char *keywords;
} tools[] = {
  {WIN_APPS, IC_APPS, "apps applications install store 應用程式 安裝"},
  {WIN_FILES, IC_FOLDER, "files finder explorer folders 檔案總管 資料夾"},
  {WIN_SETTINGS, IC_SETTINGS, "system settings preferences 設定"},
  {WIN_BROWSER, IC_BROWSER, "web internet browser google chrome 瀏覽器"},
  {WIN_TERMINAL, IC_CONSOLE, "terminal shell cli bash 終端命令"},
  {WIN_MONITOR, IC_MONITOR, "task manager resource cpu ram gpu processes 工作管理員 程序列表"},
  {WIN_TEXT_EDITOR, IC_FILE, "text editor notepad notes 文字編輯器 記事本"},
  {WIN_WIFI, IC_WIFI, "wifi wi-fi internet network ethernet 網路 無線 有線"},
  {WIN_BLUETOOTH, IC_BLUETOOTH, "bluetooth pair 藍牙 藍芽 配對"},
  {WIN_PLANS, IC_PLAN, "plans tasks 計畫"},
  {WIN_HARDWARE, IC_INFO, "hardware devices drivers 硬體 驅動"},
  {WIN_DISPLAY, IC_DISPLAY, "display brightness resolution 螢幕 亮度 解析度"},
  {WIN_VOLUME, IC_VOLUME, "sound audio volume mute 音量 靜音"},
  {WIN_PROVIDER, IC_CHAT, "ai provider model openai claude llm 供應商 模型"},
  {WIN_VAULT, IC_LOCK, "vault credentials password 金庫 憑證"},
  {WIN_ACCOUNT, IC_ACCOUNT, "system account user 帳號"},
  {WIN_POWER, IC_BATTERY, "battery charge 電池"},
  {WIN_POWER_PROFILE, IC_POWER, "power profile energy mode governor 電源模式 省電模式 調頻策略 電源モード 전원 모드"},
  {WIN_POWER_ACTIONS, IC_POWER, "power shutdown reboot lock 電源 關機 重新啟動"},
  {WIN_LANGUAGE, IC_LANG_EN, "language locale localization 語言"},
  {WIN_VOICE, IC_VOICE, "voice speech microphone tts 語音 麥克風"},
  {WIN_INPUT, IC_KEYBOARD, "keyboard ime input 輸入法 注音"},
  {WIN_CLIPBOARD_HISTORY, IC_PASTE, "clipboard copy paste history 剪貼簿 複製 貼上 クリップボード 클립보드"},
  {WIN_CHARACTERS, IC_CHARACTERS, "unicode character map symbols math 碼位 特殊符號 數學符號 文字ビューア 문자 뷰어"},
  {WIN_PDF_READER, IC_FILE, "pdf reader PDF 閱讀器 文件 リーダー 뷰어"},
  {WIN_IMAGE_VIEWER, IC_IMAGE, "image viewer SVG 看圖軟體 圖片 画像 이미지"},
  {WIN_CALCULATOR, IC_CALCULATOR, "calculator arithmetic math 計算機 計算器 四則運算 電卓 계산기"},
  {WIN_TIME, IC_TIME, "date time clock timezone timer countdown 日期 時間 時區 計時器 倒數 タイマー 타이머"},
  {WIN_DOCK, IC_SETTINGS, "dock position icon size 工具列 圖示大小 位置 アイコンサイズ 아이콘 크기"},
  {WIN_DEVELOPMENT, IC_CONSOLE, "developer gcc rust sdk 開發工具"},
  {WIN_OTA, IC_RELOAD, "update software ota 更新"},
  {WIN_CONSOLE, IC_CONSOLE, "agent console 主控台"},
  {WIN_USAGE, IC_USAGE, "usage quota 使用量"},
  {WIN_SCREENSHOT, IC_DISPLAY, "screenshot capture screen recording 截圖 螢幕錄影 画面収録 화면 녹화"},
  {WIN_COLOR_METER, IC_COLOR_METER, "color meter color picker rgb hex 取色 測色 色碼 カラーピッカー 색상 선택"},
  {WIN_PRINT, IC_PRINTER, "printing CUPS printer print queue 列印 印表機 送印 印刷 プリンター 인쇄 프린터"},
  {WIN_ABOUT, IC_INFO, "about version operating system 關於 版本"},
};
enum { TOOL_COUNT = sizeof tools/sizeof *tools };
enum Icon quick_launch_window_icon(enum WinId id) {
  for (int i=0;i<TOOL_COUNT;++i)
    if (tools[i].window == id) return tools[i].icon;
  return IC_RESTORE;
}

enum ShortcutGroup {
  SYSTEM_KEYS, WINDOW_KEYS, EDIT_KEYS, SETTINGS_KEYS, FILE_KEYS, TERMINAL_KEYS, DOCUMENT_KEYS, OFFICE_KEYS, CHAT_KEYS
};
static const struct {
  const char *id;
  unsigned title;
  enum Icon icon;
} shortcut_groups[] = {
  [SYSTEM_KEYS] = {"system",T_settings_system,IC_SETTINGS},
  [WINDOW_KEYS] = {"windows",T_shortcuts_windows,IC_RESTORE},
  [EDIT_KEYS] = {"editing",T_shortcuts_editing,IC_PASTE},
  [SETTINGS_KEYS] = {"settings",T_sys_settings,IC_SETTINGS},
  [FILE_KEYS] = {"files",T_files_title,IC_FOLDER},
  [TERMINAL_KEYS] = {"terminal",T_terminal,IC_CONSOLE},
  [DOCUMENT_KEYS] = {"text-editor",T_text_title,IC_FILE},
  [OFFICE_KEYS] = {"office",T_shortcuts_office,IC_APPS},
  [CHAT_KEYS] = {"conversation",T_conversation,IC_CHAT},
};
static const struct Shortcut {
  enum ShortcutGroup group;
  const char *id;
  unsigned title;
  const char *keys;
} shortcuts[] = {
  {SYSTEM_KEYS,"guide",T_shortcuts_title,"Ctrl+Super+F1"},
  {SYSTEM_KEYS,"system-menu",T_hint_system_menu,"F10"},
  {SYSTEM_KEYS,"quick-launch",T_quick_launch_title,"Alt+Space, Super+Space"},
  {SYSTEM_KEYS,"quick-launch-group",T_quick_launch_group_toggle,"F6"},
  {SYSTEM_KEYS,"quick-launch-group-first",T_quick_launch_group_first,"Shift+F6"},
  {SYSTEM_KEYS,"quick-launch-rows",T_window_group_rows,"F6 × 3, Shift+F7"},
  {SYSTEM_KEYS,"quick-launch-thirds",T_window_group_thirds,"F6 × 3, F7"},
  {SYSTEM_KEYS,"quick-launch-right-stack",T_window_group_right_stack,"F6 × 3, Shift+F8"},
  {SYSTEM_KEYS,"quick-launch-top-stack",T_window_group_top_stack,"F6 × 3, F9"},
  {SYSTEM_KEYS,"quick-launch-bottom-stack",T_window_group_bottom_stack,"F6 × 3, Shift+F9"},
  {SYSTEM_KEYS,"quick-launch-stack",T_window_group_left_stack,"F6 × 3, F8"},
  {SYSTEM_KEYS,"quick-launch-grid",T_window_group_grid,"F6 × 4, F7"},
  {SYSTEM_KEYS,"quick-launch-background",T_quick_launch_background,"Shift+Enter"},
  {SYSTEM_KEYS,"app-search",T_app_search,"Ctrl+F"},
  {SYSTEM_KEYS,"monitor-processes",T_monitor_processes,"Ctrl+Shift+Esc"},
  {SYSTEM_KEYS,"process-columns",T_proc_columns,"Shift+F6"},
  {SYSTEM_KEYS,"notifications",T_notifications,"Super+Shift+N"},
  {SYSTEM_KEYS,"characters",T_characters_title,"Ctrl+Super+Space"},
  {SYSTEM_KEYS,"color-filters",T_display_color_filters,"Ctrl+Super+C"},
  {SYSTEM_KEYS,"magnifier",T_display_magnifier,"Ctrl+Super+M"},
  {SYSTEM_KEYS,"mouse-keys",T_mouse_keys_title,"Ctrl+Super+F6"},
  {SYSTEM_KEYS,"capture-screen",T_shortcuts_capture_screen,"Print Screen, Super+Shift+3"},
  {SYSTEM_KEYS,"capture-window",T_shortcuts_capture_window,"Alt+Print Screen"},
  {SYSTEM_KEYS,"capture-area",T_shortcuts_capture_area,"Super+Shift+4"},
  {SYSTEM_KEYS,"screenshot-options",T_shortcuts_screenshot_options,"Super+Shift+5"},
  {SYSTEM_KEYS,"stop-screen-recording",T_screen_record_stop,"Super+Shift+6"},
  {WINDOW_KEYS,"switch-window",T_window_switcher,"Alt+Tab, Alt+Shift+Tab"},
  {WINDOW_KEYS,"window-list",T_shortcuts_window_list,"Ctrl+Alt+Tab"},
  {WINDOW_KEYS,"switcher-page",T_shortcuts_switcher_page,"PgUp / PgDn"},
  {WINDOW_KEYS,"switcher-row",T_shortcuts_switcher_row,"1–8"},
  {WINDOW_KEYS,"minimize-others",T_minimize_others,"Ctrl+Super+Home"},
  {WINDOW_KEYS,"show-desktop",T_show_desktop,"Ctrl+Super+D"},
  {WINDOW_KEYS,"virtual-desktops",T_virtual_desktops,"Super+Tab, Ctrl+Super+G"},
  {WINDOW_KEYS,"desktop-rename",T_virtual_desktop_rename,"Super+Tab, F2"},
  {WINDOW_KEYS,"desktop-reorder",T_virtual_desktop_reorder,"Super+Tab, Shift+Up/Down"},
  {WINDOW_KEYS,"desktop-number",T_virtual_desktop_switch,"Super+Tab, 1–8"},
  {WINDOW_KEYS,"move-desktop-number",T_virtual_desktop_move,"Super+Tab, Shift+1–8"},
  {WINDOW_KEYS,"desktop-new",T_virtual_desktop_new,"Ctrl+Super+N"},
  {WINDOW_KEYS,"move-desktop-new",T_virtual_desktop_move_new,"Ctrl+Super+Shift+N"},
  {WINDOW_KEYS,"desktop-close",T_virtual_desktop_close,"Ctrl+Super+W"},
  {WINDOW_KEYS,"switch-desktop",T_virtual_desktop_switch,"Ctrl+Super+PgUp/PgDn"},
  {WINDOW_KEYS,"move-to-desktop",T_virtual_desktop_move,"Ctrl+Super+Shift+PgUp/PgDn"},
  {WINDOW_KEYS,"close-window",T_window_close,"Alt+F4"},
  {WINDOW_KEYS,"window-menu",T_shortcuts_window_menu,"Shift+F10"},
  {WINDOW_KEYS,"top-third",T_window_top_third,"Ctrl+Super+Shift+6"},
  {WINDOW_KEYS,"middle-third",T_window_middle_third,"Ctrl+Super+Shift+7"},
  {WINDOW_KEYS,"bottom-third",T_window_bottom_third,"Ctrl+Super+Shift+8"},
  {WINDOW_KEYS,"top-two-thirds",T_window_top_two_thirds,"Ctrl+Super+Shift+9"},
  {WINDOW_KEYS,"bottom-two-thirds",T_window_bottom_two_thirds,"Ctrl+Super+Shift+0"},
  {WINDOW_KEYS,"move-window",T_window_move,"Alt+F7"},
  {WINDOW_KEYS,"resize-window",T_window_resize,"Alt+F8"},
  {WINDOW_KEYS,"center-window",T_window_tile_center,"Ctrl+Super+5"},
  {WINDOW_KEYS,"left-third",T_window_left_third,"Ctrl+Super+6"},
  {WINDOW_KEYS,"center-third",T_window_center_third,"Ctrl+Super+7"},
  {WINDOW_KEYS,"right-third",T_window_right_third,"Ctrl+Super+8"},
  {WINDOW_KEYS,"left-two-thirds",T_window_left_two_thirds,"Ctrl+Super+9"},
  {WINDOW_KEYS,"right-two-thirds",T_window_right_two_thirds,"Ctrl+Super+0"},
  {WINDOW_KEYS,"undo-layout",T_window_undo_layout,"Ctrl+Super+Z"},
  {WINDOW_KEYS,"redo-layout",T_window_redo_layout,"Ctrl+Super+Y"},
  {WINDOW_KEYS,"swap-windows",T_window_swap,"Ctrl+Super+X"},
  {WINDOW_KEYS,"pin-window",T_window_pin,"Ctrl+Super+T"},
  {EDIT_KEYS,"copy",T_clipboard_copy,"Ctrl+C"},
  {EDIT_KEYS,"cut",T_clipboard_cut,"Ctrl+X"},
  {EDIT_KEYS,"paste",T_clipboard_paste,"Ctrl+V"},
  {EDIT_KEYS,"clipboard-history",T_clipboard_history,"Ctrl+Super+V"},
  {SETTINGS_KEYS,"find-setting",T_settings_search,"Ctrl+F, Ctrl+E"},
  {FILE_KEYS,"file-search",T_files_search_folder,"Ctrl+F"},
  {FILE_KEYS,"file-content",T_files_search_content,"Ctrl+Shift+F"},
  {FILE_KEYS,"file-location",T_shortcuts_file_location,"Ctrl+L, Alt+D"},
  {FILE_KEYS,"file-columns-fit",T_shortcuts_file_columns_fit,"Ctrl+Shift+=, Ctrl+Keypad+"},
  {FILE_KEYS,"file-columns-reset",T_shortcuts_file_columns_reset,"Ctrl+0"},
  {FILE_KEYS,"file-icon-view",T_files_view_icons,"Ctrl+1, Super+1"},
  {FILE_KEYS,"file-small-icons",T_files_view_small,"Ctrl+3, Super+3"},
  {FILE_KEYS,"file-list-view",T_files_view_list,"Ctrl+2, Super+2"},
  {FILE_KEYS,"file-info",T_files_info,"Ctrl+I, Alt+Enter"},
  {FILE_KEYS,"file-rename",T_files_rename,"F2"},
  {FILE_KEYS,"file-undo-rename",T_files_undo_rename,"Ctrl+Z, Super+Z"},
  {FILE_KEYS,"file-redo-rename",T_files_redo_rename,"Ctrl+Y, Ctrl+Shift+Z, Super+Shift+Z"},
  {FILE_KEYS,"file-acl",T_files_acl_show,"F8"},
  {FILE_KEYS,"file-print",T_print_send,"Ctrl+P"},
  {FILE_KEYS,"file-tab-number",T_shortcuts_tab_number,"Ctrl+Shift+1–8"},
  {FILE_KEYS,"file-tab-previous",T_shortcuts_tab_previous,"Ctrl+Page Up, Ctrl+Shift+Tab"},
  {FILE_KEYS,"file-tab-next",T_shortcuts_tab_next,"Ctrl+Page Down, Ctrl+Tab"},
  {FILE_KEYS,"file-tab-left",T_terminal_move_tab_left,"Ctrl+Shift+Page Up"},
  {FILE_KEYS,"file-tab-right",T_terminal_move_tab_right,"Ctrl+Shift+Page Down"},
  {FILE_KEYS,"file-tab-new",T_files_new_tab,"Ctrl+T"},
  {FILE_KEYS,"file-tab-pin",T_files_toggle_pin_tab,"Ctrl+Shift+P, Super+Shift+P"},
  {FILE_KEYS,"file-tab-menu",T_files_tab_menu,"Ctrl+Shift+F10"},
  {FILE_KEYS,"file-tab-restore",T_files_reopen_tab,"Ctrl+Shift+T"},
  {FILE_KEYS,"file-tab-close",T_hint_close_tab,"Ctrl+W"},
  {FILE_KEYS,"file-select-all",T_files_select_all,"Ctrl+A"},
  {FILE_KEYS,"file-select-invert",T_files_select_invert,"Ctrl+Shift+I"},
  {FILE_KEYS,"file-select-none",T_files_select_none,"Ctrl+Shift+A"},
  {TERMINAL_KEYS,"terminal-find",T_terminal_find,"Ctrl+Shift+F"},
  {TERMINAL_KEYS,"terminal-tab-number",T_shortcuts_tab_number,"Ctrl+Shift+1–8"},
  {TERMINAL_KEYS,"terminal-tab-previous",T_shortcuts_tab_previous,"Ctrl+Page Up"},
  {TERMINAL_KEYS,"terminal-tab-next",T_shortcuts_tab_next,"Ctrl+Page Down"},
  {TERMINAL_KEYS,"terminal-tab-left",T_terminal_move_tab_left,"Ctrl+Shift+Page Up"},
  {TERMINAL_KEYS,"terminal-tab-right",T_terminal_move_tab_right,"Ctrl+Shift+Page Down"},
  {TERMINAL_KEYS,"terminal-new-tab",T_files_new_tab,"Ctrl+Shift+T"},
  {TERMINAL_KEYS,"terminal-close-tab",T_hint_close_tab,"Ctrl+Shift+W"},
  {TERMINAL_KEYS,"terminal-rename-tab",T_terminal_rename_tab,"Ctrl+Shift+R"},
  {TERMINAL_KEYS,"terminal-clear-scrollback",T_terminal_clear_scrollback,"Ctrl+Shift+K"},
  {DOCUMENT_KEYS,"document-find",T_text_find,"Ctrl+F"},
  {DOCUMENT_KEYS,"document-replace",T_text_find_replace,"Ctrl+H"},
  {DOCUMENT_KEYS,"document-go-to-line",T_text_location,"Ctrl+G, Ctrl+L"},
  {DOCUMENT_KEYS,"document-save",T_shortcuts_save,"Ctrl+S"},
  {DOCUMENT_KEYS,"document-save-copy",T_picker_save_title,"Ctrl+Shift+S"},
  {DOCUMENT_KEYS,"document-print",T_print_send,"Ctrl+P"},
  {DOCUMENT_KEYS,"document-insert-above",T_shortcuts_insert_above,"Ctrl+Shift+Enter"},
  {DOCUMENT_KEYS,"document-insert-below",T_shortcuts_insert_below,"Ctrl+Enter"},
  {DOCUMENT_KEYS,"document-comment",T_shortcuts_line_comment,"Ctrl+/"},
  {DOCUMENT_KEYS,"document-natural-asc",T_shortcuts_natural_asc,"Ctrl+Shift+1"},
  {DOCUMENT_KEYS,"document-natural-desc",T_shortcuts_natural_desc,"Ctrl+Shift+2"},
  {DOCUMENT_KEYS,"document-sort-asc",T_shortcuts_sort_asc,"Ctrl+Shift+U"},
  {DOCUMENT_KEYS,"document-sort-desc",T_shortcuts_sort_desc,"Ctrl+Shift+D"},
  {DOCUMENT_KEYS,"document-reverse",T_shortcuts_reverse_lines,"Ctrl+Shift+R"},
  {DOCUMENT_KEYS,"document-unique",T_shortcuts_unique_lines,"Ctrl+Shift+B"},
  {DOCUMENT_KEYS,"document-trim-end",T_shortcuts_trim_end,"Ctrl+Shift+J"},
  {DOCUMENT_KEYS,"document-indent",T_shortcuts_indent,"Ctrl+]"},
  {DOCUMENT_KEYS,"document-outdent",T_shortcuts_outdent,"Ctrl+["},
  {DOCUMENT_KEYS,"document-join-lines",T_shortcuts_join_lines,"Ctrl+J"},
  {DOCUMENT_KEYS,"document-delete-lines",T_shortcuts_delete_lines,"Ctrl+Shift+K"},
  {DOCUMENT_KEYS,"document-undo",T_shortcuts_undo,"Ctrl+Z"},
  {DOCUMENT_KEYS,"document-redo",T_shortcuts_redo,"Ctrl+Shift+Z"},
  {OFFICE_KEYS,"office-new",T_text_new,"Ctrl+N"},
  {OFFICE_KEYS,"office-bold",T_shortcuts_office_bold,"Ctrl+B"},
  {OFFICE_KEYS,"office-italic",T_shortcuts_office_italic,"Ctrl+I"},
  {OFFICE_KEYS,"office-underline",T_shortcuts_office_underline,"Ctrl+U"},
  {OFFICE_KEYS,"office-align-left",T_shortcuts_office_left,"Ctrl+L"},
  {OFFICE_KEYS,"office-align-center",T_shortcuts_office_center,"Ctrl+E"},
  {OFFICE_KEYS,"office-align-right",T_shortcuts_office_right,"Ctrl+R"},
  {OFFICE_KEYS,"office-align-justify",T_shortcuts_office_justify,"Ctrl+J"},
  {OFFICE_KEYS,"office-strike",T_shortcuts_office_strike,"Ctrl+5"},
  {OFFICE_KEYS,"office-subscript",T_shortcuts_office_subscript,"Ctrl+="},
  {OFFICE_KEYS,"office-superscript",T_shortcuts_office_superscript,"Ctrl+Shift+="},
  {OFFICE_KEYS,"office-data-edge",T_shortcuts_sheet_edge,"Ctrl+Arrow"},
  {OFFICE_KEYS,"office-extend-edge",T_shortcuts_sheet_extend,"Ctrl+Shift+Arrow"},
  {OFFICE_KEYS,"office-sheet-bounds",T_shortcuts_sheet_bounds,"Ctrl+Home, Ctrl+End"},
  {OFFICE_KEYS,"office-select-row",T_shortcuts_sheet_row,"Shift+Space"},
  {OFFICE_KEYS,"office-select-column",T_shortcuts_sheet_column,"Ctrl+Space"},
  {OFFICE_KEYS,"office-select-sheet",T_shortcuts_sheet_all,"Ctrl+A"},
  {OFFICE_KEYS,"office-insert-name",T_shortcuts_insert_name,"F3"},
  {OFFICE_KEYS,"office-name-manager",T_shortcuts_manage_names,"Ctrl+F3"},
  {OFFICE_KEYS,"office-go-to-cell",T_shortcuts_go_to_cell,"Ctrl+G, F5"},
  {OFFICE_KEYS,"office-fill-down",T_shortcuts_fill_down,"Ctrl+D"},
  {OFFICE_KEYS,"office-fill-right",T_shortcuts_fill_right,"Ctrl+R"},
  {OFFICE_KEYS,"office-paste-values",T_shortcuts_paste_values,"Ctrl+Shift+V"},
  {OFFICE_KEYS,"office-add-sheet",T_shortcuts_add_sheet,"Shift+F11"},
  {OFFICE_KEYS,"office-rename-sheet",T_shortcuts_rename_sheet,"F2"},
  {OFFICE_KEYS,"office-new-slide",T_shortcuts_new_slide,"Ctrl+M"},
  {OFFICE_KEYS,"office-find",T_text_find,"Ctrl+F"},
  {OFFICE_KEYS,"office-replace",T_text_find_replace,"Ctrl+H"},
  {OFFICE_KEYS,"office-open",T_open,"Ctrl+O"},
  {OFFICE_KEYS,"office-save",T_shortcuts_save,"Ctrl+S"},
  {OFFICE_KEYS,"office-save-copy",T_picker_save_title,"Ctrl+Shift+S"},
  {OFFICE_KEYS,"office-undo",T_shortcuts_undo,"Ctrl+Z"},
  {OFFICE_KEYS,"office-redo",T_shortcuts_redo,"Ctrl+Y, Ctrl+Shift+Z"},
  {CHAT_KEYS,"conversation-search",T_chat_search_title,"Ctrl+K, Super+K"},
  {CHAT_KEYS,"conversation-archive",T_chat_archived_title,"F6"},
  {CHAT_KEYS,"conversation-history-older",T_chat_history_older,"Alt+Shift+Page Up"},
  {CHAT_KEYS,"conversation-history-newer",T_chat_history_newer,"Alt+Shift+Page Down"},
  {CHAT_KEYS,"conversation-history-latest",T_chat_search_latest,"Alt+Shift+End"},
  {CHAT_KEYS,"tool-result-save",T_tool_log_export,"Ctrl+S"},
  {CHAT_KEYS,"tool-output-file-save",T_tool_log_file_export,"Ctrl+Shift+S"},
  {CHAT_KEYS,"conversation-outputs",T_chat_outputs,"Alt+Shift+F"},
};
enum { SHORTCUT_COUNT = sizeof shortcuts/sizeof *shortcuts };
_Static_assert(SHORTCUT_COUNT <= UINT8_MAX, "快捷鍵索引超出範圍");

static size_t match_shortcuts(const char *query,uint8_t found[SHORTCUT_COUNT]) {
  size_t count = 0;
  int ranks[SHORTCUT_COUNT];
  for (size_t i=0; i<SHORTCUT_COUNT; ++i) {
    const struct Shortcut *item = &shortcuts[i];
    const char *aliases[] = {item->id,item->keys,shortcut_groups[item->group].id,
                             tr(shortcut_groups[item->group].title)};
    int rank = shell_search_rank(query,tr(item->title),aliases,sizeof aliases/sizeof *aliases);
    if (rank < 0) continue;
    size_t at = count++;
    while (at && rank < ranks[at-1]) {
      found[at] = found[at-1];
      ranks[at] = ranks[at-1];
      --at;
    }
    found[at] = (uint8_t)i;
    ranks[at] = rank;
  }
  return count;
}
size_t quick_launch_shortcuts_request(const char *request,char *reply,size_t capacity) {
  const char *query = !strcmp(request,"list") ? "" : !strncmp(request,"search\t",7) ? request+7 : NULL;
  if (!query || capacity < sizeof "v1\n") return 0;
  uint8_t found[SHORTCUT_COUNT];
  size_t count = match_shortcuts(query,found), length = 3;
  memcpy(reply,"v1\n",4);
  for (size_t i=0; i<count; ++i) {
    const struct Shortcut *item = &shortcuts[found[i]];
    int n = snprintf(reply+length,capacity-length,"%s\t%s\t%s\t%s\t%s\n",
                     item->id,shortcut_groups[item->group].id,tr(shortcut_groups[item->group].title),
                     tr(item->title),item->keys);
    if (n < 0 || (size_t)n >= capacity-length) return 0;
    length += (size_t)n;
  }
  return length;
}
struct AppHit { char id[49], title[161]; };
struct FileHit { char *path; char title[769], folder[512]; bool directory; };
struct ChatHit { char id[24], title[161], snippet[241]; size_t message; };
enum LaunchScope { LAUNCH_ALL, LAUNCH_CHATS, LAUNCH_SETTINGS, LAUNCH_RECENTS };
enum ChatScope { CHAT_ACTIVE, CHAT_PENDING, CHAT_PARKED, CHAT_ARCHIVED };
static struct {
  char query[DESKTOP_EDIT_BYTES], saved_query[DESKTOP_EDIT_BYTES];
  struct AppHit apps[APP_RESULTS];
  struct FileHit *files;
  struct ChatHit *chats;
  struct SettingsMatch settings[SETTINGS_MATCH_LIMIT];
  struct ScrollBarInput scroll;
  unsigned serial, locale, restore_serial;
  uint64_t due, deadline, restore_until;
  int systems[TOOL_COUNT], n_systems, n_apps, n_files;
  size_t top, selected;
  size_t n_chats, next_chat, requested_chat, n_settings;
  // 搜尋結果會重新排序，依視窗識別碼保留跨查詢的勾選。
  enum WinId group[TOOL_COUNT];
  size_t group_count;
  bool move_group;
  char quote_target[24];
  unsigned quote_error;
  enum LaunchScope scope;
  enum ChatScope chat_scope, saved_chat_scope;
  bool restore_failed;
  bool waiting, failed;
  bool file_pending, file_partial, file_failed;
} search;
static struct {
  pid_t child;
  int fd;
  size_t used;
  uint64_t deadline;
  char line[2*PATH_MAX + sizeof search.files[0].title + sizeof search.files[0].folder + 12];
} file_worker = {.fd = -1};
static unsigned serial;

static bool whitespace(char c) {
  return c == ' ' || c == '\r' || c == '\n' || c == '\t';
}
static int tool_rank(int index) {
  const char *aliases[] = {tools[index].keywords};
  return shell_search_rank(search.query,window_title(tools[index].window),aliases,1);
}
static void match_systems(void) {
  int ranks[TOOL_COUNT];
  search.n_systems = 0;
  for (int i = 0; i < TOOL_COUNT; ++i) {
    int rank = tool_rank(i);
    if (rank < 0) continue;
    int j = search.n_systems++;
    while (j && ranks[j-1] > rank) {
      ranks[j] = ranks[j-1];
      search.systems[j] = search.systems[j-1];
      --j;
    }
    ranks[j] = rank;
    search.systems[j] = i;
  }
}
static void close_file_stream(void) {
  if (file_worker.fd >= 0) close(file_worker.fd);
  file_worker.fd = -1;
  file_worker.used = 0;
}
static void cancel_file_query(void) {
  close_file_stream();
  if (file_worker.child > 0) kill(file_worker.child,SIGKILL);
  search.file_pending = false;
}
static void clear_files(void) {
  cancel_file_query();
  for (int i = 0; i < search.n_files; ++i) free(search.files[i].path);
  free(search.files);
  search.files = NULL;
  search.n_files = 0;
  search.file_partial = search.file_failed = false;
}
static void clear_chats(void) {
  free(search.chats);
  search.chats = NULL;
  search.n_chats = search.next_chat = search.requested_chat = 0;
}
static bool update_query(uint64_t now) {
  unsigned locale = desktop_locale();
  if ((search.chat_scope == CHAT_PENDING && !desktop_pending_reply_search()) ||
      (search.chat_scope == CHAT_PARKED && !desktop_parked_reply_search()) ||
      (search.chat_scope == CHAT_ARCHIVED && !desktop_archived_conversation_search()))
    search.chat_scope = CHAT_ACTIVE;
  if (search.locale == locale && search.saved_chat_scope == search.chat_scope &&
      !strcmp(search.saved_query,search.query)) return false;
  search.locale = locale;
  search.saved_chat_scope = search.chat_scope;
  memcpy(search.saved_query,search.query,sizeof search.saved_query);
  clear_files();
  clear_chats();
  search.n_apps = 0;
  search.top = search.selected = 0;
  search.scroll = (struct ScrollBarInput){0};
  search.failed = search.waiting = search.restore_failed = false;
  search.quote_error = 0;
  if (search.scope == LAUNCH_SETTINGS) {
    search.n_settings = shell_settings_find(search.query,search.settings,SETTINGS_MATCH_LIMIT);
  } else {
    search.due = now+DELAY_MS;
    if (search.scope == LAUNCH_ALL) match_systems();
  }
  return true;
}
static void request(uint64_t now) {
  search.due = 0;
  if (search.scope == LAUNCH_RECENTS) {
    clear_files();
    search.top = search.selected = 0;
    search.file_pending = true;
    desktop_invalidate();
    return;
  }
  if (++serial == 0) ++serial;
  search.serial = serial;
  search.waiting = true;
  search.failed = search.restore_failed = false;
  search.deadline = now+REPLY_MS;
  char message[sizeof search.saved_query+64];
  if (search.scope == LAUNCH_CHATS) {
    static const char *const modes[] = {"chats","pending-chats","parked-chats","archived-chats"};
    search.requested_chat = search.next_chat;
    snprintf(message,sizeof message,"%s\t%u\t%zu\t%s",
             modes[search.chat_scope],serial,search.requested_chat,search.saved_query);
    send_frame(APP_LAUNCHER_FRAME,message);
    desktop_invalidate();
    return;
  }
  clear_files();
  if (search.selected >= (size_t)(search.n_systems+search.n_apps)) {
    search.selected = 0;
    search.top = 0;
  }
  const char *word = search.saved_query;
  while (whitespace(*word)) ++word;
  search.file_pending = *word != 0;
  snprintf(message,sizeof message,"%u\t%s",serial,search.saved_query);
  send_frame(APP_LAUNCHER_FRAME,message);
  desktop_invalidate();
}
static bool file_label(const char *text,size_t capacity) {
  size_t length = strlen(text);
  if (!length || length >= capacity) return false;
  for (const unsigned char *p = (const unsigned char *)text; *p; ++p)
    if (*p < 32 || *p == 127) return false;
  return true;
}
static bool file_record(char *line) {
  if (!strncmp(line,"S\t",2)) {
    size_t skipped;
    unsigned limited, timed_out;
    char extra;
    if (sscanf(line+2,"%zu\t%u\t%u%c",&skipped,&limited,&timed_out,&extra) != 3 ||
        limited > 1 || timed_out > 1) return false;
    search.file_partial = skipped || limited || timed_out;
    close_file_stream();
    return true;
  }
  int limit = search.scope == LAUNCH_RECENTS ? RECENT_RESULTS : FILE_RESULTS;
  if (search.n_files == limit || strncmp(line,"R\t",2) || !line[2] ||
      !strchr("dfl",line[2]) || line[3] != '\t') return false;
  char *encoded = line+4, *title = strchr(encoded,'\t');
  if (!title) return false;
  *title++ = 0;
  char *folder = strchr(title,'\t');
  if (!folder) return false;
  *folder++ = 0;
  char path[PATH_MAX];
  if (!file_wire_decode_path(encoded,path,sizeof path) || path[0] != '/' ||
      !file_label(title,sizeof search.files[0].title) ||
      !file_label(folder,sizeof search.files[0].folder)) return false;
  if (!search.files) {
    search.files = calloc((size_t)limit,sizeof *search.files);
    if (!search.files) return false;
  }
  char *copy = strdup(path);
  if (!copy) return false;
  struct FileHit *hit = &search.files[search.n_files];
  hit->path = copy;
  hit->directory = line[2] == 'd';
  strcpy(hit->title,title);
  strcpy(hit->folder,folder);
  ++search.n_files;
  return true;
}
static bool poll_files(uint64_t now) {
  bool changed = false;
  for (int batch = 0; batch < 4 && file_worker.fd >= 0; ++batch) {
    char bytes[4096];
    ssize_t count = read(file_worker.fd,bytes,sizeof bytes);
    if (count < 0 && errno == EINTR) continue;
    if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
    if (count <= 0) { search.file_failed = true; cancel_file_query(); changed = true; break; }
    for (ssize_t i = 0; i < count && file_worker.fd >= 0; ++i) {
      if (bytes[i] == '\n') {
        file_worker.line[file_worker.used] = 0;
        file_worker.used = 0;
        changed = true;
        if (file_record(file_worker.line)) continue;
      } else if (bytes[i] && file_worker.used+1 < sizeof file_worker.line) {
        file_worker.line[file_worker.used++] = bytes[i];
        continue;
      }
      search.file_failed = true;
      cancel_file_query();
      changed = true;
    }
  }
  if (file_worker.fd >= 0 && now >= file_worker.deadline) {
    cancel_file_query();
    search.file_partial = true;
    changed = true;
  }
  if (file_worker.child > 0) {
    pid_t waited = waitpid(file_worker.child,NULL,WNOHANG);
    if (waited > 0 || (waited < 0 && errno == ECHILD)) file_worker.child = 0;
  }
  return changed;
}
static void start_files(uint64_t now) {
  if (!search.file_pending || file_worker.child > 0 || file_worker.fd >= 0) return;
  search.file_pending = false;
  char *operation = search.scope == LAUNCH_RECENTS ? "recent-launch" : "search-home";
  char *args[] = {"agenticos","--files","--ui",operation,search.saved_query,NULL};
  file_worker.child = desktop_start_helper("/opt/agenticos/agenticos",args,&file_worker.fd,false);
  if (file_worker.child <= 0 || shutdown(file_worker.fd,SHUT_WR) < 0 ||
      fcntl(file_worker.fd,F_SETFL,O_NONBLOCK) < 0) {
    cancel_file_query();
    search.file_failed = true;
  }
  file_worker.deadline = now+REPLY_MS;
  desktop_invalidate();
}
static bool app_id(const char *id,const char *end) {
  if (id == end || *id < 'a' || *id > 'z') return false;
  for (; id < end; ++id) {
    char c = *id;
    if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.'))
      return false;
  }
  return true;
}

static bool chat_field(char *out,size_t capacity,const char *begin,const char *end) {
  size_t bytes = (size_t)(end-begin);
  if (bytes >= capacity) return false;
  for (const char *p = begin; p < end; ++p)
    if ((unsigned char)*p < 32 || *p == 127) return false;
  memcpy(out,begin,bytes);
  out[bytes] = 0;
  return true;
}

static bool chat_row(const char *line,const char *end,struct ChatHit *hit) {
  const char *id_end = memchr(line,'\t',(size_t)(end-line));
  if (!id_end || id_end == line || !chat_field(hit->id,sizeof hit->id,line,id_end)) return false;
  const char *number = id_end+1;
  if (*number < '0' || *number > '9') return false;
  char *tail;
  errno = 0;
  unsigned long message = strtoul(number,&tail,10);
  if (errno || tail >= end || *tail != '\t') return false;
  const char *title = tail+1;
  const char *title_end = memchr(title,'\t',(size_t)(end-title));
  if (!title_end || !chat_field(hit->title,sizeof hit->title,title,title_end) ||
      !chat_field(hit->snippet,sizeof hit->snippet,title_end+1,end)) return false;
  hit->message = (size_t)message;
  return true;
}

static void chat_frame(const char *text) {
  unsigned reply;
  size_t next;
  int used = 0;
  if (sscanf(text,"chat-results\t%u\t%zu%n",&reply,&next,&used) != 2 || !used ||
      text[used] != '\n' || reply != search.serial || (next && next <= search.requested_chat)) return;
  struct ChatHit page[CHAT_PAGE];
  size_t count = 0;
  for (text += used+1; *text; ++count) {
    const char *end = strchr(text,'\n');
    if (!end || count >= CHAT_PAGE || !chat_row(text,end,&page[count])) return;
    text = end+1;
  }
  if (count) {
    size_t total = search.n_chats+count;
    if (total > CHAT_LIMIT) return;
    struct ChatHit *rows = realloc(search.chats,total*sizeof *rows);
    if (!rows) {
      search.failed = true;
      search.waiting = false;
      desktop_invalidate();
      return;
    }
    search.chats = rows;
    memcpy(rows+search.n_chats,page,count*sizeof *rows);
    search.n_chats = total;
  }
  search.next_chat = next;
  search.waiting = false;
  desktop_invalidate();
}

void quick_launch_frame(const char *text) {
  if (!window_get(WIN_QUICK_LAUNCH)->open) return;
  unsigned receipt;
  int used = 0;
  if (search.restore_serial && sscanf(text,"restore-result\t%u%n",&receipt,&used) == 1 &&
      receipt == search.restore_serial && text[used] == '\t') {
    search.restore_serial = 0;
    if (!strcmp(text+used+1,"ok")) {
      search.locale = UINT_MAX;
      update_query(hal.millis());
    } else {
      search.restore_failed = true;
    }
    desktop_invalidate();
    return;
  }
  if (!search.waiting || update_query(hal.millis())) return;
  if (search.scope == LAUNCH_CHATS) { chat_frame(text); return; }
  char prefix[16];
  int length = snprintf(prefix,sizeof prefix,"%u\n",search.serial);
  if (strncmp(text,prefix,(size_t)length)) return;
  text += length;
  struct AppHit apps[APP_RESULTS] = {0};
  int count = 0;
  while (*text && count < APP_RESULTS) {
    const char *end = strchr(text,'\n');
    if (!end) return;
    const char *tab = memchr(text,'\t',(size_t)(end-text));
    if (!tab || tab-text >= (int)sizeof apps[0].id || end-tab <= 1 ||
        end-tab-1 >= (int)sizeof apps[0].title || !app_id(text,tab)) return;
    for (const char *p = tab+1; p < end; ++p)
      if ((unsigned char)*p < 32 || *p == 127) return;
    memcpy(apps[count].id,text,(size_t)(tab-text));
    memcpy(apps[count].title,tab+1,(size_t)(end-tab-1));
    text = end+1;
    ++count;
  }
  if (*text) return;
  size_t boundary = (size_t)(search.n_systems+search.n_apps);
  if (search.n_files && search.selected >= boundary)
    search.selected = search.selected-(size_t)search.n_apps+(size_t)count;
  if (search.n_files && search.top >= boundary)
    search.top = search.top-(size_t)search.n_apps+(size_t)count;
  memcpy(search.apps,apps,sizeof apps);
  search.n_apps = count;
  search.waiting = false;
  desktop_invalidate();
}
void quick_launch_close(void) {
  clear_files();
  clear_chats();
  memset(&search,0,sizeof search);
}
static void open_search(enum LaunchScope scope,bool pending) {
  quick_launch_close();
  search.scope = scope;
  search.chat_scope = pending ? CHAT_PENDING : CHAT_ACTIVE;
  if (scope == LAUNCH_CHATS) {
    const char *target = desktop_quote_target();
    if (target) snprintf(search.quote_target,sizeof search.quote_target,"%s",target);
  }
  search.locale = UINT_MAX;
  window_open(WIN_QUICK_LAUNCH);
  update_query(hal.millis());
}
void quick_launch_open(void) { open_search(LAUNCH_ALL,false); }
void quick_launch_open_conversations(bool pending) { open_search(LAUNCH_CHATS,pending); }
void quick_launch_open_settings(void) { open_search(LAUNCH_SETTINGS,false); }
void quick_launch_open_recents(void) { open_search(LAUNCH_RECENTS,false); }
bool quick_launch_conversations(void) { return search.scope == LAUNCH_CHATS; }
unsigned quick_launch_title(void) {
  if (search.scope == LAUNCH_RECENTS) return T_files_recent;
  if (search.scope == LAUNCH_CHATS) {
    static const unsigned titles[] = {T_chat_search_title,T_chat_pending_title,T_chat_parked_title,T_chat_archived_title};
    return titles[search.chat_scope];
  }
  return search.scope == LAUNCH_SETTINGS ? T_settings_search :
         T_quick_launch_title;
}
char *quick_launch_editor(void) { return search.query; }

static bool pending_filter_available(void) {
  return search.scope == LAUNCH_CHATS && desktop_pending_reply_search();
}
static bool parked_filter_available(void) {
  return search.scope == LAUNCH_CHATS && desktop_parked_reply_search();
}
static bool archive_filter_available(void) {
  return search.scope == LAUNCH_CHATS && desktop_archived_conversation_search();
}
static struct ControlRect chat_filter_box(int w,enum ChatScope scope) {
  int after = (scope < CHAT_ARCHIVED && archive_filter_available()) +
              (scope < CHAT_PARKED && parked_filter_available());
  int gap = after*(CONTROL_QUICK_WIDTH+CONTROL_QUICK_GAP);
  return (struct ControlRect){w-12-CONTROL_QUICK_WIDTH-gap,9,CONTROL_QUICK_WIDTH,CONTROL_QUICK_HEIGHT};
}
static struct ControlRect input_box(int w) {
  int reserved = (pending_filter_available()+parked_filter_available()+archive_filter_available())*(CONTROL_QUICK_WIDTH+CONTROL_QUICK_GAP);
  return (struct ControlRect){12,8,w-24-reserved,38};
}
static void toggle_chat_filter(enum ChatScope scope) {
  search.chat_scope = search.chat_scope == scope ? CHAT_ACTIVE : scope;
  update_query(hal.millis());
  desktop_invalidate();
}
bool quick_launch_input_hit(int x,int y,int w) { return control_contains(input_box(w),x,y); }
static struct ListView results_view(int w,int h) {
  return list_view((struct ControlRect){12,SEARCH_TOP,w-42,h-SEARCH_TOP-FOOT_H},ROW_H);
}
static size_t count_results(void) {
  if (search.scope == LAUNCH_SETTINGS) return search.n_settings;
  return search.scope == LAUNCH_CHATS ? search.n_chats : (size_t)(search.n_systems+search.n_apps+search.n_files);
}

static bool more_chats(void) {
  return search.scope == LAUNCH_CHATS && search.next_chat && search.n_chats < CHAT_LIMIT;
}
static struct ScrollBar results_bar(int w,int h) {
  struct ListView list = results_view(w,h);
  return scroll_bar((struct ControlRect){w-27,SEARCH_TOP,20,list.area.h},
                    count_results(),(size_t)list.rows,search.top);
}
static void select_item(size_t index,int h) {
  int rows = results_view(0,h).rows;
  if (!count_results() || !rows) return;
  search.selected = index;
  if (index < search.top) search.top = index;
  if (index-search.top >= (size_t)rows) search.top = index-(size_t)rows+1;
  scroll_bar_show(&search.scroll,hal.millis());
  desktop_invalidate();
}
static bool file_result(size_t index) {
  return search.scope == LAUNCH_RECENTS ||
         (search.scope == LAUNCH_ALL && index >= (size_t)(search.n_systems+search.n_apps));
}
static unsigned background_status(enum WinId id) {
  if (!window_background_supported(id)) return 0;
  if (window_get(id)->open) return T_quick_launch_already_open;
  if (windows_desktop_count() >= VIRTUAL_DESKTOP_LIMIT) return T_quick_launch_desktop_limit;
  return windows_desktop_switch_available() ? T_quick_launch_background : T_quick_launch_background_busy;
}
static unsigned background_action(size_t index) {
  if (search.scope != LAUNCH_ALL || index >= (size_t)search.n_systems) return 0;
  return background_status(tools[search.systems[index]].window);
}
static size_t group_position(enum WinId id) {
  for (size_t i=0;i<search.group_count;i++) if (search.group[i]==id) return i;
  return search.group_count;
}
static unsigned group_status(enum WinId id) {
  bool moving = window_get(id)->open;
  if (search.group_count && moving != search.move_group) return T_quick_launch_group_mixed;
  if (windows_desktop_count() >= VIRTUAL_DESKTOP_LIMIT) {
    // 桌面已滿時仍可直接排列同一背景桌面的最多四個視窗。
    if (!moving || window_desktop(id) == windows_desktop_current() ||
        (search.group_count && window_desktop(id) != window_desktop(search.group[0])) ||
        (search.group_count >= 4 && group_position(id) == search.group_count))
      return T_quick_launch_desktop_limit;
  }
  if (!windows_desktop_switch_available()) return T_quick_launch_background_busy;
  return T_quick_launch_group_toggle;
}
static void toggle_group(size_t index) {
  unsigned status = background_action(index);
  if (!status) return;
  enum WinId id = tools[search.systems[index]].window;
  size_t pos = group_position(id);
  if (pos < search.group_count) {
    --search.group_count;
    memmove(search.group+pos,search.group+pos+1,(search.group_count-pos)*sizeof *search.group);
  } else if (group_status(id) == T_quick_launch_group_toggle && search.group_count < TOOL_COUNT) {
    search.move_group = window_get(id)->open;
    search.group[search.group_count++] = id;
  }
  desktop_invalidate();
}
// 群組順序與搜尋結果的排序分開，切換關鍵字後仍以視窗 ID 定位。
static void group_first(size_t index) {
  if (!background_action(index)) return;
  enum WinId id = tools[search.systems[index]].window;
  size_t pos = group_position(id);
  if (!pos || pos >= search.group_count) return;
  memmove(search.group+1,search.group,pos*sizeof *search.group);
  search.group[0] = id;
  desktop_invalidate();
}
static void launch_group(void) {
  bool done = search.move_group ? windows_move_new_background(search.group,search.group_count)
                                : windows_open_new_background(search.group,search.group_count);
  if (done) window_close(WIN_QUICK_LAUNCH);
  else desktop_invalidate();
}
static struct ControlRect background_button(struct ControlRect row) {
  return (struct ControlRect){row.x+row.w-64,row.y+(row.h-36)/2,36,36};
}
static struct ControlRect group_button(struct ControlRect row) {
  struct ControlRect box = background_button(row);
  box.x -= 40;
  return box;
}
static struct ControlRect group_first_button(struct ControlRect row) {
  struct ControlRect box = group_button(row);
  box.x -= 40;
  return box;
}
static struct ControlRect file_reveal_button(struct ControlRect row) {
  return (struct ControlRect){row.x+row.w-40,row.y+(row.h-36)/2,36,36};
}
static struct ControlRect chat_quote_button(struct ControlRect row) {
  return (struct ControlRect){row.x+row.w-58,row.y+(row.h-36)/2,36,36};
}
static struct ControlRect shortcut_copy_button(struct ControlRect row) {
  return (struct ControlRect){row.x+row.w-36,row.y+4,32,34};
}

static struct {
  char query[DESKTOP_EDIT_BYTES], previous[DESKTOP_EDIT_BYTES];
  uint8_t results[SHORTCUT_COUNT];
  unsigned locale;
  size_t count, top, selected;
  struct ScrollBarInput scroll;
} shortcut_view;

static void shortcut_settings_update(void) {
  unsigned locale = desktop_locale();
  if (shortcut_view.locale == locale && !strcmp(shortcut_view.query,shortcut_view.previous)) return;
  shortcut_view.locale = locale;
  memcpy(shortcut_view.previous,shortcut_view.query,sizeof shortcut_view.previous);
  shortcut_view.count = match_shortcuts(shortcut_view.query,shortcut_view.results);
  shortcut_view.top = shortcut_view.selected = 0;
  shortcut_view.scroll = (struct ScrollBarInput){0};
}

void shortcut_settings_open(void) {
  memset(&shortcut_view,0,sizeof shortcut_view);
  shortcut_view.locale = UINT_MAX;
}
char *shortcut_settings_editor(void) { return shortcut_view.query; }

static struct ControlRect shortcut_input(int width) {
  return (struct ControlRect){12,8,width-24,38};
}
bool shortcut_settings_input_hit(int x,int y,int width) {
  return control_contains(shortcut_input(width),x,y);
}

static struct ScrollBar shortcut_bar(int w,int h) {
  struct ListView list = results_view(w,h);
  return scroll_bar((struct ControlRect){w-27,SEARCH_TOP,20,list.area.h},
                    shortcut_view.count,(size_t)list.rows,shortcut_view.top);
}

static void select_shortcut(size_t index,int h) {
  int rows = results_view(0,h).rows;
  if (index >= shortcut_view.count || !rows) return;
  shortcut_view.selected = index;
  if (index < shortcut_view.top) shortcut_view.top = index;
  if (index-shortcut_view.top >= (size_t)rows) shortcut_view.top = index-(size_t)rows+1;
  scroll_bar_show(&shortcut_view.scroll,hal.millis());
  desktop_invalidate();
}

void shortcut_settings_draw(int w,int h,bool focused) {
  shortcut_settings_update();
  struct ControlRect input = shortcut_input(w);
  control_field(input.x,input.y,input.w,input.h,focused);
  linux_icon(IC_SEARCH,22,17,20,ACCENT,0);
  input_draw_line(49,19,input.x+input.w-10,shortcut_view.query,tr(T_shortcuts_search),focused);
  if (focused) {
    char composition[160] = "";
    desktop_input_preview(composition,sizeof composition);
    label(16,49,composition,ACCENT,1,w-16);
  }
  struct ListView list = results_view(w,h);
  size_t last = scroll_last(shortcut_view.count,(size_t)list.rows);
  if (shortcut_view.top > last) shortcut_view.top = last;
  for (int i = 0; i < list.rows && shortcut_view.top+(size_t)i < shortcut_view.count; ++i) {
    size_t n = shortcut_view.top+(size_t)i;
    struct ControlRect row = list_view_row(list,i), copy = shortcut_copy_button(row);
    const struct Shortcut *item = &shortcuts[shortcut_view.results[n]];
    list_view_row_draw(row,n == shortcut_view.selected,(n&1) != 0);
    int keys_width = text_width(item->keys)+16;
    if (keys_width > row.w*3/5) keys_width = row.w*3/5;
    int keys_x = copy.x-8-keys_width;
    linux_icon(shortcut_groups[item->group].icon,row.x+8,row.y+10,19,ACCENT,0);
    row_label(row.x+37,row.y+3,keys_x-row.x-41,18,tr(item->title),INK,1,false);
    row_label(row.x+37,row.y+21,keys_x-row.x-41,18,tr(shortcut_groups[item->group].title),DIM,1,false);
    control_row(keys_x,row.y+7,keys_width,28,false);
    row_label(keys_x+4,row.y+7,keys_width-8,28,item->keys,INK,1,true);
    control_icon_action(copy,IC_COPY,T_clipboard_copy,false);
  }
  scroll_bar_draw(shortcut_bar(w,h),&shortcut_view.scroll);
  if (h < SEARCH_TOP+FOOT_H) return;
  if (!shortcut_view.count && list.rows)
    row_label(18,SEARCH_TOP,w-32,36,tr(T_quick_launch_empty),DIM,1,false);
  else row_label(18,h-37,w-32,34,tr(T_shortcuts_super),DIM,1,false);
}

void shortcut_settings_tap(int x,int y,int w,int h) {
  shortcut_settings_update();
  if (scroll_bar_press(shortcut_bar(w,h),&shortcut_view.scroll,x,y,hal.millis(),&shortcut_view.top)) {
    desktop_invalidate();
    return;
  }
  struct ListView list = results_view(w,h);
  int row = list_view_hit(list,x,y);
  if (row < 0 || shortcut_view.top+(size_t)row >= shortcut_view.count) return;
  select_shortcut(shortcut_view.top+(size_t)row,h);
  if (control_contains(shortcut_copy_button(list_view_row(list,row)),x,y))
    clipboard_copy(shortcuts[shortcut_view.results[shortcut_view.selected]].keys);
}

bool shortcut_settings_key(unsigned key,bool reverse,int h) {
  shortcut_settings_update();
  size_t last = shortcut_view.count ? shortcut_view.count-1 : 0;
  switch (key) {
  case KEY_ENTER: case KEY_KP_ENTER:
    if (!desktop_commit_input() && shortcut_view.count)
      clipboard_copy(shortcuts[shortcut_view.results[shortcut_view.selected]].keys);
    return true;
  case KEY_UP: case KEY_DOWN: case KEY_TAB:
    select_shortcut(scroll_step(shortcut_view.selected,last,(key == KEY_UP || (key == KEY_TAB && reverse)) ? -1 : 1),h);
    return true;
  case KEY_HOME: case KEY_END:
    select_shortcut(key == KEY_HOME ? 0 : last,h);
    return true;
  case KEY_PAGEUP: case KEY_PAGEDOWN: {
    int rows = results_view(0,h).rows;
    select_shortcut(scroll_step(shortcut_view.selected,last,key == KEY_PAGEUP ? -rows : rows),h);
    return true;
  }
  default: return !(key == KEY_BACKSPACE || key == KEY_F2 || key == KEY_CAPSLOCK || text_key(key,reverse) >= 32);
  }
}
void shortcut_settings_scroll(int lines,int h) {
  shortcut_view.top = scroll_step(shortcut_view.top,scroll_last(shortcut_view.count,(size_t)results_view(0,h).rows),lines);
  scroll_bar_show(&shortcut_view.scroll,hal.millis());
  desktop_invalidate();
}
bool shortcut_settings_motion(int y,bool down,int w,int h) {
  if (!shortcut_view.scroll.dragging) return false;
  if (scroll_bar_motion(shortcut_bar(w,h),&shortcut_view.scroll,y,down,hal.millis(),&shortcut_view.top))
    desktop_invalidate();
  return true;
}
void shortcut_settings_hover(int x,int y,int w,int h) {
  if (scroll_bar_hover(shortcut_bar(w,h),&shortcut_view.scroll,x,y,hal.millis())) desktop_invalidate();
}
void shortcut_settings_tick(uint64_t now) {
  if (scroll_bar_tick(&shortcut_view.scroll,now)) desktop_invalidate();
}
static void activate(size_t index,bool reveal) {
  if (index >= count_results()) return;
  if (search.scope == LAUNCH_SETTINGS) {
    if (shell_settings_open_page(search.settings[index].id)) {
      if (search.scope == LAUNCH_SETTINGS) window_close(WIN_QUICK_LAUNCH);
    }
    else { search.failed = true; desktop_invalidate(); }
  } else if (search.scope == LAUNCH_CHATS) {
    const struct ChatHit *chat = &search.chats[index];
    if (search.chat_scope == CHAT_ARCHIVED) {
      if (search.restore_serial || desktop_reply_busy()) return;
      if (++serial == 0) ++serial;
      search.restore_serial = serial;
      search.restore_until = hal.millis()+REPLY_MS;
      search.restore_failed = false;
      char command[64];
      snprintf(command,sizeof command,"restore-chat\t%u\t%s",search.restore_serial,chat->id);
      send_frame(APP_LAUNCHER_FRAME,command);
      desktop_invalidate();
      return;
    }
    if (reveal && *search.quote_target && chat->message && *chat->snippet) {
      const char *target = desktop_quote_target();
      if (!target || strcmp(target,search.quote_target)) search.quote_error = T_chat_quote_target;
      else if (!desktop_quote_excerpt(target,*chat->title ? chat->title : tr(T_newchat),chat->message,chat->snippet))
        search.quote_error = T_chat_quote_capacity;
      else { window_close(WIN_QUICK_LAUNCH); return; }
      desktop_invalidate();
      return;
    }
    char selection[64];
    snprintf(selection,sizeof selection,"open-chat\t%s\t%zu",chat->id,chat->message);
    window_close(WIN_QUICK_LAUNCH);
    send_frame(APP_LAUNCHER_FRAME,selection);
  } else if (index < (size_t)search.n_systems) {
    enum WinId target = tools[search.systems[index]].window;
    if (reveal && window_background_supported(target)) {
      if (windows_open_new_background(&target,1)) window_close(WIN_QUICK_LAUNCH);
      else desktop_invalidate();
      return;
    }
    window_close(WIN_QUICK_LAUNCH);
    linux_open_panel(target);
  } else if (!file_result(index)) {
    char id[sizeof search.apps[0].id];
    memcpy(id,search.apps[index-search.n_systems].id,sizeof id);
    window_close(WIN_QUICK_LAUNCH);
    shell_launch_app(id);
  } else {
    const struct FileHit *hit = &search.files[index-search.n_systems-search.n_apps];
    char path[PATH_MAX];
    strcpy(path,hit->path);
    unsigned char action = reveal ? 'v' : hit->directory ? 'r' : 'f';
    window_close(WIN_QUICK_LAUNCH);
    desktop_open_file(action,path);
  }
}
static struct ControlRect footer_action_box(int w,int h) {
  return (struct ControlRect){w-54,h-38,40,34};
}
static struct ControlRect group_clear_box(int w,int h) {
  struct ControlRect box = footer_action_box(w,h);
  box.x -= 44;
  return box;
}
static int group_layout_count(void) {
  if (search.group_count==2) return 6;
  return search.group_count==3 ? GROUP_GRID : search.group_count==4 ? 1 : 2;
}
static enum WindowGroupLayout group_mode(int index) {
  if (search.group_count==4) return GROUP_GRID;
  if (search.group_count==2) return (enum WindowGroupLayout)(GROUP_LEFT_MAIN+index-2);
  return (enum WindowGroupLayout)index;
}
static struct ControlRect group_layout_box(int w,int h,int index) {
  struct ControlRect box = group_clear_box(w,h);
  int count=group_layout_count(), step=(box.x-12)/count;
  if (step>44) step=44;
  box.x -= (count-index)*step;
  box.w=step-4;
  return box;
}
// 一個視窗時兩鍵分別置中和最大化，重按同一鍵還原。兩個視窗時沿用並排。
static enum WindowPlacement single_placement(bool second) {
  enum WindowPlacement mode = second ? WINDOW_MAXIMIZED : WINDOW_CENTER;
  return window_get(search.group[0])->placement == mode ? WINDOW_FLOATING : mode;
}
static bool group_layout(int index,bool commit) {
  if (index<0 || index>=group_layout_count()) return false;
  bool second=index==1;
  if (!search.move_group || !windows_desktop_switch_available()) return false;
  if (search.group_count == 1) {
    if (!windows_background_place(search.group[0],single_placement(second),commit)) return false;
  } else if (search.group_count == 2 && index < 2) {
    if (!windows_background_pair(search.group[0],search.group[1],second,commit)) return false;
  } else {
    enum WindowGroupLayout mode = group_mode(index);
    if (!windows_background_layout(search.group,search.group_count,mode,commit)) return false;
  }
  if (commit) window_close(WIN_QUICK_LAUNCH);
  return true;
}
static void draw_group(int w,int h) {
  struct ControlRect clear = group_clear_box(w,h), open = footer_action_box(w,h);
  unsigned status = T_quick_launch_group_toggle;
  for (size_t i=0;i<search.group_count;i++) {
    status = group_status(search.group[i]);
    if (status == T_quick_launch_group_mixed) status = T_quick_launch_group_changed;
    if (status != T_quick_launch_group_toggle) break;
  }
  int limit = clear.x;
  static const unsigned hints[GROUP_LAYOUT_COUNT]={
    [GROUP_LEFT_MAIN]=T_window_group_left_main, [GROUP_RIGHT_MAIN]=T_window_group_right_main,
    [GROUP_TOP_MAIN]=T_window_group_top_main, [GROUP_BOTTOM_MAIN]=T_window_group_bottom_main,
    [GROUP_ROWS]=T_window_group_rows, [GROUP_THIRDS]=T_window_group_thirds, [GROUP_LEFT_STACK]=T_window_group_left_stack,
    [GROUP_RIGHT_STACK]=T_window_group_right_stack, [GROUP_TOP_STACK]=T_window_group_top_stack,
    [GROUP_BOTTOM_STACK]=T_window_group_bottom_stack, [GROUP_GRID]=T_window_group_grid
  };
  bool actions[GROUP_LAYOUT_COUNT]={0},layout=false;
  for (int i=0;i<group_layout_count();i++) {
    actions[i]=group_layout(i,false);
    layout |= actions[i];
  }
  for (int index=0;layout && index<group_layout_count();++index) {
    struct ControlRect box = group_layout_box(w,h,index);
    if (!index) limit = box.x;
    bool second=index==1;
    enum Icon icon = second ? IC_SPLIT_ROWS : IC_SPLIT_COLUMNS;
    unsigned hint = second ? T_window_pair_rows : T_window_pair_columns;
    if (search.group_count==1) {
      bool restore = single_placement(second)==WINDOW_FLOATING;
      icon = restore ? IC_RESTORE : second ? IC_MAXIMIZE : IC_PANE_FOCUS;
      hint = restore ? (second ? T_quick_background_restore_max : T_quick_background_restore_center)
                     : (second ? T_quick_background_maximize : T_quick_background_center);
    }
    if (search.group_count>=3 || (search.group_count==2 && index>=2)) {
      enum WindowGroupLayout mode=group_mode(index);
      hint=hints[mode];
      int x=box.x+(box.w-18)/2,y=box.y+(box.h-16)/2;
      unsigned ink=actions[index] ? INK : DIM;
      control_face(box.x,box.y,box.w,box.h,false);
      if (mode==GROUP_LEFT_MAIN || mode==GROUP_RIGHT_MAIN) {
        int first=mode==GROUP_LEFT_MAIN ? 11 : 5;
        rect(x,y,first,16,ink);
        rect(x+first+2,y,16-first,16,ink);
      } else if (mode==GROUP_TOP_MAIN || mode==GROUP_BOTTOM_MAIN) {
        int first=mode==GROUP_TOP_MAIN ? 9 : 5;
        rect(x,y,18,first,ink);
        rect(x,y+first+2,18,14-first,ink);
      } else if (mode==GROUP_THIRDS) {
        for (int i=0;i<3;i++) rect(x+7*i,y,4,16,ink);
      } else if (mode==GROUP_ROWS) {
        for (int i=0;i<3;i++) rect(x,y+6*i,18,4,ink);
      } else if (mode==GROUP_TOP_STACK || mode==GROUP_BOTTOM_STACK) {
        int main_y=mode==GROUP_TOP_STACK ? 0 : 9;
        rect(x,y+main_y,18,7,ink);
        for (int i=0;i<2;i++) rect(x+10*i,y+9-main_y,8,7,ink);
      } else {
        for (int i=0;i<2;i++) {
          if (mode!=GROUP_LEFT_STACK) rect(x,y+9*i,8,7,ink);
          if (mode!=GROUP_RIGHT_STACK) rect(x+10,y+9*i,8,7,ink);
        }
        if (mode!=GROUP_GRID) rect(x+(mode==GROUP_RIGHT_STACK?10:0),y,8,16,ink);
      }
    } else control_draw_icon(box,icon,false,actions[index]);
    control_hint(box,hint);
  }
  if (status == T_quick_launch_group_toggle && windows_desktop_count() >= VIRTUAL_DESKTOP_LIMIT)
    status = T_quick_launch_desktop_limit;
  bool enabled = status == T_quick_launch_group_toggle;
  char title[128];
  snprintf(title,sizeof title,"%s %zu",tr(search.move_group ? T_quick_launch_group_moving : T_quick_launch_group_opening),search.group_count);
  static const char *keys[]={"F7","F8","Shift+F8","F9","Shift+F9","Shift+F7"};
  static const char *pair_keys[]={"F7","F8","Shift+F7","Shift+F8","F9","Shift+F9"};
  char shortcuts[64]={0};
  for (int i=0;i<group_layout_count();i++) if (actions[i]) {
    size_t len=strlen(shortcuts);
    snprintf(shortcuts+len,sizeof shortcuts-len,"%s%s",len?" / ":"",search.group_count==2 ? pair_keys[i] : keys[i]);
  }
  const char *caption = enabled ? title : layout ? shortcuts : tr(status);
  if (limit>24) row_label(18,open.y,limit-24,34,caption,enabled || layout ? ACCENT : DIM,1,false);
  if (enabled) {
    int x = 30+text_width(title);
    for (size_t i=0;i<search.group_count && x+24<=limit;i++,x+=24)
      for (size_t j=0;j<TOOL_COUNT;j++) if (tools[j].window == search.group[i]) {
        linux_icon(tools[j].icon,x,open.y+7,20,ACCENT,0);
        break;
      }
    if (x+12+text_width("Shift+Enter")<=limit) row_label(x+6,open.y,limit-x-8,34,"Shift+Enter",DIM,1,false);
  }
  control_icon_action(clear,IC_CLOSE,T_quick_launch_group_clear,false);
  control_draw_icon(open,IC_PLAY,enabled,enabled);
  control_hint(open,enabled ? (search.move_group ? T_quick_launch_group_move : T_quick_launch_group_open) : status);
}
static unsigned footer_action_title(int h) {
  if (search.scope == LAUNCH_SETTINGS ||
      h < SEARCH_TOP+FOOT_H || search.waiting || search.due || search.restore_serial ||
      search.file_pending || file_worker.fd >= 0) return 0;
  if (search.failed || search.file_failed || search.restore_failed) return T_hardware_refresh;
  if (!search.file_partial && more_chats()) return T_chat_search_more;
  return 0;
}
void quick_launch_draw(int w,int h) {
  update_query(hal.millis());
  bool focused = window_focus() == WIN_QUICK_LAUNCH;
  struct ControlRect input = input_box(w);
  control_field(input.x,input.y,input.w,input.h,focused);
  linux_icon(IC_SEARCH,22,17,20,ACCENT,0);
  unsigned placeholder = search.scope == LAUNCH_RECENTS ? T_recent_search :
                         search.scope == LAUNCH_SETTINGS ? T_settings_search :
                         (search.chat_scope == CHAT_PENDING || search.chat_scope == CHAT_PARKED) ? T_chat_pending_placeholder :
                         search.scope == LAUNCH_CHATS ? T_chat_search_placeholder : T_quick_launch_placeholder;
  input_draw_line(49,19,input.x+input.w-10,search.query,tr(placeholder),focused);
  if (pending_filter_available())
    control_icon_action(chat_filter_box(w,CHAT_PENDING),IC_RESTORE,T_chat_pending_filter,search.chat_scope == CHAT_PENDING);
  if (parked_filter_available())
    control_icon_action(chat_filter_box(w,CHAT_PARKED),IC_PAUSE,T_chat_parked_filter,search.chat_scope == CHAT_PARKED);
  if (archive_filter_available())
    control_icon_action(chat_filter_box(w,CHAT_ARCHIVED),IC_ARCHIVE,T_chat_archived_filter,search.chat_scope == CHAT_ARCHIVED);
  if (focused) {
    char composition[160] = "";
    desktop_input_preview(composition,sizeof composition);
    label(16,49,composition,ACCENT,1,w-16);
  }
  struct ListView list = results_view(w,h);
  size_t last = scroll_last(count_results(),(size_t)list.rows);
  if (search.top > last) search.top = last;
  for (int i = 0; i < list.rows && search.top+(size_t)i < count_results(); ++i) {
    size_t n = search.top+(size_t)i;
    struct ControlRect row = list_view_row(list,i);
    list_view_row_draw(row,n == search.selected,(n&1) != 0);
    if (search.scope == LAUNCH_SETTINGS) {
      const struct SettingsMatch *setting = &search.settings[n];
      linux_icon(setting->icon,row.x+8,row.y+10,19,ACCENT,setting->icon == IC_WIFI ? 3 : 0);
      row_label(row.x+37,row.y+3,row.w-62,18,setting->title,INK,1,false);
      row_label(row.x+37,row.y+21,row.w-62,18,setting->category,DIM,1,false);
      linux_icon(IC_FORWARD,row.x+row.w-19,row.y+11,16,ACCENT,0);
      continue;
    }
    if (search.scope == LAUNCH_CHATS) {
      const struct ChatHit *chat = &search.chats[n];
      linux_icon(search.chat_scope == CHAT_ARCHIVED ? IC_ARCHIVE : search.chat_scope == CHAT_PARKED ? IC_PAUSE : search.chat_scope == CHAT_PENDING ? IC_RESTORE : IC_CHAT,
                 row.x+8,row.y+10,19,ACCENT,0);
      const char *title = *chat->title ? chat->title : tr(T_newchat);
      struct ControlRect action = search.chat_scope == CHAT_ARCHIVED ? file_reveal_button(row) : chat_quote_button(row);
      int width = search.chat_scope == CHAT_ARCHIVED ? action.x-row.x-42 : row.w-64;
      if (chat->snippet[0]) {
        if (search.chat_scope != CHAT_ARCHIVED && *search.quote_target && chat->message) {
          width = action.x-row.x-42;
          control_icon_action(action,IC_PASTE,T_chat_quote_excerpt,false);
        }
        row_label(row.x+37,row.y+3,width,18,title,INK,1,false);
        row_label(row.x+37,row.y+21,width,18,chat->snippet,DIM,1,false);
      } else row_label(row.x+37,row.y,width,row.h,title,INK,1,false);
      if (search.chat_scope == CHAT_ARCHIVED) {
        if (!search.restore_serial && !desktop_reply_busy())
          control_icon_action(action,IC_BACK,T_thread_restore,false);
      } else {
        linux_icon(IC_FORWARD,row.x+row.w-19,row.y+11,16,ACCENT,0);
      }
      continue;
    }
    if (file_result(n)) {
      const struct FileHit *hit = &search.files[n-search.n_systems-search.n_apps];
      struct ControlRect reveal = file_reveal_button(row);
      int text_x = row.x+37, available = reveal.x-text_x-7;
      linux_icon(hit->directory ? IC_FOLDER : IC_FILE,row.x+8,row.y+10,19,ACCENT,0);
      row_label(text_x,row.y+3,available,18,hit->title,INK,1,false);
      row_label(text_x,row.y+21,available,18,hit->folder,DIM,1,false);
      control_icon_action(reveal,IC_FOLDER,T_files_search_locate,false);
      continue;
    }
    bool system = n < (size_t)search.n_systems;
    int index = system ? search.systems[n] : (int)n-search.n_systems;
    const char *title = system ? window_title(tools[index].window) : search.apps[index].title;
    if (system) {
      enum Icon icon = tools[index].icon;
      linux_icon(icon,row.x+8,row.y+10,19,ACCENT,icon == IC_WIFI ? 3 : 0);
    } else theme_app_icon(row.x+6,row.y+7,26,search.apps[index].id,title);
    unsigned action = background_action(n);
    if (action) {
      struct ControlRect button = background_button(row);
      struct ControlRect pick = group_button(row);
      size_t position = group_position(tools[index].window);
      bool marked = position < search.group_count;
      struct ControlRect first = group_first_button(row);
      bool promote = marked && position && first.x >= row.x+64;
      row_label(row.x+37,row.y,(promote ? first.x : pick.x)-row.x-44,row.h,title,INK,1,false);
      unsigned choice = marked ? T_quick_launch_group_remove : group_status(tools[index].window);
      if (promote) control_icon_action(first,IC_UP,T_quick_launch_group_first,false);
      if (marked && search.group_count>1) {
        char number[24];
        snprintf(number,sizeof number,"%zu",position+1);
        control_face(pick.x,pick.y,pick.w,pick.h,true);
        control_fit_caption(pick,number,ON_ACCENT,linux_font_pixels(15),true);
      } else control_draw_icon(pick,marked ? IC_CHECK : IC_SELECT_FILES,marked,marked || choice == T_quick_launch_group_toggle);
      if (marked || choice == T_quick_launch_group_toggle || choice == T_quick_launch_group_mixed)
        control_hint(pick,choice);
      control_draw_icon(button,IC_ADD,false,action == T_quick_launch_background);
      control_hint(button,action);
    } else {
      row_label(row.x+37,row.y,row.w-159,row.h,title,INK,1,false);
      row_label(row.x+row.w-119,row.y,96,row.h,tr(system ? T_quick_launch_system : T_quick_launch_app),DIM,1,true);
    }
    linux_icon(IC_FORWARD,row.x+row.w-19,row.y+11,16,ACCENT,0);
  }
  scroll_bar_draw(results_bar(w,h),&search.scroll);
  if (h < SEARCH_TOP+FOOT_H) return;
  if (search.group_count) { draw_group(w,h); return; }
  int y = h-37;
  unsigned action = footer_action_title(h);
  unsigned background = background_action(search.selected);
  struct ControlRect shortcut = footer_action_box(w,h);
  if (search.quote_error) {
    row_label(18,y,w-32,34,tr(search.quote_error),DIM,1,false);
  } else if (search.waiting || search.due || search.file_pending || file_worker.fd >= 0 || search.restore_serial) {
    linux_activity(17,y+8,ACCENT);
    row_label(43,y,w-60,34,tr(search.restore_serial ? T_thread_saving : T_quick_launch_loading),DIM,1,false);
  } else if (action == T_hardware_refresh) {
    row_label(18,y,shortcut.x-26,34,tr(search.restore_failed ? T_thread_restore_failed : T_quick_launch_failed),DIM,1,false);
    control_icon_action(shortcut,IC_RELOAD,action,false);
  } else if (background) {
    row_label(18,y,w-32,34,tr(background == T_quick_launch_background ?
              T_quick_launch_background_hint : background),DIM,1,false);
  } else if (search.file_partial) {
    row_label(18,y,w-32,34,tr(T_quick_launch_file_partial),DIM,1,false);
  } else if (action == T_chat_search_more) {
    control_icon_action(shortcut,IC_DOWN,action,false);
  } else if (search.scope == LAUNCH_CHATS && search.next_chat) {
    row_label(18,y,w-32,34,tr(T_chat_search_limited),DIM,1,false);
  } else if (!count_results() && list.rows) {
    unsigned empty = search.chat_scope == CHAT_PENDING && !*search.query ? T_chat_pending_empty :
      search.chat_scope == CHAT_PARKED && !*search.query ? T_chat_parked_empty :
      search.chat_scope == CHAT_ARCHIVED && !*search.query ? T_chat_archived_empty :
      search.scope == LAUNCH_RECENTS && !*search.query ? T_files_recent_empty : T_quick_launch_empty;
    row_label(18,SEARCH_TOP,w-32,36,tr(empty),DIM,1,false);
  } else if (search.selected < count_results() && file_result(search.selected)) {
    row_label(18,y,w-32,34,tr(T_quick_launch_file_hint),DIM,1,false);
  } else if (search.scope == LAUNCH_SETTINGS && search.failed) {
    row_label(18,y,w-32,34,tr(T_settings_open_failed),DIM,1,false);
  }
}
void quick_launch_tap(int x,int y,int w,int h) {
  update_query(hal.millis());
  if (archive_filter_available() && control_contains(chat_filter_box(w,CHAT_ARCHIVED),x,y)) {
    toggle_chat_filter(CHAT_ARCHIVED);
    return;
  }
  if (parked_filter_available() && control_contains(chat_filter_box(w,CHAT_PARKED),x,y)) {
    toggle_chat_filter(CHAT_PARKED);
    return;
  }
  if (pending_filter_available() && control_contains(chat_filter_box(w,CHAT_PENDING),x,y)) {
    toggle_chat_filter(CHAT_PENDING);
    return;
  }
  if (search.group_count && h >= SEARCH_TOP+FOOT_H) {
    for (int i=0;i<group_layout_count();i++)
      if (control_contains(group_layout_box(w,h,i),x,y) && group_layout(i,true)) return;
    if (control_contains(group_clear_box(w,h),x,y)) {
      search.group_count = 0;
      desktop_invalidate();
      return;
    }
    if (control_contains(footer_action_box(w,h),x,y)) { launch_group(); return; }
  }
  if (!search.group_count && !search.quote_error && footer_action_title(h) && control_contains(footer_action_box(w,h),x,y)) {
    if (search.restore_failed) {
      search.locale = UINT_MAX;
      update_query(hal.millis());
    }
    request(hal.millis());
    return;
  }
  if (scroll_bar_press(results_bar(w,h),&search.scroll,x,y,hal.millis(),&search.top)) {
    desktop_invalidate();
    return;
  }
  struct ListView list = results_view(w,h);
  int row = list_view_hit(list,x,y);
  if (row >= 0) {
    size_t index = search.top+(size_t)row;
    struct ControlRect reveal = file_reveal_button(list_view_row(list,row));
    if (search.chat_scope == CHAT_ARCHIVED) {
      select_item(index,h);
      if (control_contains(reveal,x,y)) activate(index,false);
      return;
    }
    if (search.scope == LAUNCH_CHATS && *search.quote_target && index < search.n_chats &&
        search.chats[index].message && *search.chats[index].snippet) {
      activate(index,control_contains(chat_quote_button(list_view_row(list,row)),x,y));
      return;
    }
    if (background_action(index)) {
      struct ControlRect item = list_view_row(list,row), first = group_first_button(item);
      size_t pos = group_position(tools[search.systems[index]].window);
      if (pos && pos < search.group_count && first.x >= item.x+64 && control_contains(first,x,y)) {
        select_item(index,h);
        group_first(index);
        return;
      }
    }
    if (background_action(index) && control_contains(group_button(list_view_row(list,row)),x,y)) {
      select_item(index,h);
      toggle_group(index);
      return;
    }
    if (background_action(index) && control_contains(background_button(list_view_row(list,row)),x,y)) {
      select_item(index,h);
      activate(index,true);
      return;
    }
    activate(index,file_result(index) && control_contains(reveal,x,y));
  }
}
bool quick_launch_key(unsigned key,bool down,bool shift,int h) {
  if (!down) return true;
  update_query(hal.millis());
  size_t last = count_results() ? count_results()-1 : 0;
  switch (key) {
  case KEY_F3:
    if (shift ? !parked_filter_available() : !pending_filter_available()) return false;
    toggle_chat_filter(shift ? CHAT_PARKED : CHAT_PENDING);
    break;
  case KEY_F7:
    if (search.group_count==2 && shift) return group_layout(2,true);
    return group_layout(search.group_count==3 && shift ? GROUP_ROWS : 0,true);
  case KEY_F8:
    if (search.group_count==2 && shift) return group_layout(3,true);
    return group_layout(search.group_count==3 && shift ? GROUP_RIGHT_STACK : 1,true);
  case KEY_F9:
    if (search.group_count==2) return group_layout(shift ? 5 : 4,true);
    return search.group_count==3 && group_layout(shift ? GROUP_BOTTOM_STACK : GROUP_TOP_STACK,true);
  case KEY_F6:
    if (search.scope == LAUNCH_ALL) {
      if (shift) group_first(search.selected);
      else toggle_group(search.selected);
      break;
    }
    if (!archive_filter_available()) return false;
    toggle_chat_filter(CHAT_ARCHIVED);
    break;
  case KEY_ESCAPE: window_close(WIN_QUICK_LAUNCH); break;
  case KEY_ENTER: case KEY_KP_ENTER:
    if (!desktop_commit_input()) {
      if (shift && search.group_count) launch_group();
      else if (search.selected < count_results()) activate(search.selected,shift);
      else if (search.failed || search.file_failed) request(hal.millis());
    }
    break;
  case KEY_UP: select_item(scroll_step(search.selected,last,-1),h); break;
  case KEY_DOWN: select_item(scroll_step(search.selected,last,1),h); break;
  case KEY_TAB: select_item(scroll_step(search.selected,last,shift ? -1 : 1),h); break;
  case KEY_HOME: select_item(0,h); break;
  case KEY_END: select_item(last,h); break;
  case KEY_PAGEUP: case KEY_PAGEDOWN: {
    int rows = results_view(0,h).rows;
    if (key == KEY_PAGEDOWN && search.selected == last && more_chats() && !search.waiting) {
      request(hal.millis());
      break;
    }
    select_item(scroll_step(search.selected,last,key == KEY_PAGEUP ? -rows : rows),h);
    break;
  }
  default: return !(key == KEY_BACKSPACE || key == KEY_F2 || key == KEY_CAPSLOCK || text_key(key,shift) >= 32);
  }
  return true;
}
void quick_launch_scroll(int lines,int h) {
  search.top = scroll_step(search.top,scroll_last(count_results(),(size_t)results_view(0,h).rows),lines);
  scroll_bar_show(&search.scroll,hal.millis());
  desktop_invalidate();
}
bool quick_launch_motion(int y,bool down,int w,int h) {
  if (!search.scroll.dragging) return false;
  if (scroll_bar_motion(results_bar(w,h),&search.scroll,y,down,hal.millis(),&search.top))
    desktop_invalidate();
  return true;
}
void quick_launch_hover(int x,int y,int w,int h) {
  if (scroll_bar_hover(results_bar(w,h),&search.scroll,x,y,hal.millis()))
    desktop_invalidate();
}
void quick_launch_tick(uint64_t now) {
  const struct Window *window = window_get(WIN_QUICK_LAUNCH);
  bool changed = window->open && update_query(now);
  if (poll_files(now)) changed = true;
  if (!window->open || window->minimized) return;
  if (changed || scroll_bar_tick(&search.scroll,now)) desktop_invalidate();
  if (search.due && now >= search.due) request(now);
  start_files(now);
  if (search.waiting && now >= search.deadline) {
    search.waiting = false;
    search.failed = true;
    desktop_invalidate();
  }
  if (search.restore_serial && now >= search.restore_until) {
    search.restore_serial = 0;
    search.restore_failed = true;
    desktop_invalidate();
  }
}
