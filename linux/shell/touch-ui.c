#define _GNU_SOURCE
#include "../input/keyboard.h"
#include "../input/keyboard-layout.h"
#include "../input/clipboard.h"
#include "../display/host-display.h"
#include "../input/clipboard-view.h"
#include "desktop-folder.h"
#include "desktop-design.h"
#include "../ui/theme-runtime.h"
#include "../apps/calculator-view.h"
#include "../display/color-meter.h"
#include "../display/display-info.h"
#include "../ui/collection.h"
#include "../ui/controls.h"
#include "../ui/control-text.h"
#include "power.h"
#include "power-profile-view.h"
#include "../audio/audio-devices-view.h"
#include "../audio/volume-layout.h"
#include "screen-idle.h"
#include "startup-apps.h"
#include "../display/display-color.h"
#include "../display/display-motion.h"
#include "../input/mouse-settings.h"
#include "../input/touchpad-settings.h"
#include "../input/touchpad.h"
#include "../input/key-repeat.h"
#include "../input/keyboard-filters.h"
#include "../input/sticky-keys.h"
#include "../input/mouse-keys.h"
#include "../display/magnifier.h"
#include "../clock/clock-timer.h"
#include "../ui/input-text.h"
#include "strings.h"
#include "../apps/app-view.h"
#include "../apps/app-review.h"
#include "../apps/text-editor.h"
#include "../apps/video-view.h"
#include "../apps/media-view.h"
#include "../sharing/vnc-share.h"
#include "../sharing/vnc-viewer.h"
#include "../sharing/remote-viewer.h"
#include "../sharing/yourdesk.h"
#include "../files/file-picker.h"
#include "../ui/font.h"
#include "../monitor/hardware-status.h"
#include "../audio/audio-control.h"
#include "../ui/icons.h"
#include "shell-menu.h"
#include "../terminal/terminal.h"
#include "../apps/vault-view.h"
#include "../agent/memory-view.h"
#include "../monitor/monitor-view.h"
#include "../monitor/hardware-view.h"
#include "../connectivity/bluetooth-view.h"
#include "../connectivity/wifi-query.h"
#include "../connectivity/wifi-nearby.h"
#include "../connectivity/wifi-saved.h"
#include "../installer/view.h"
#include "../installer/development.h"
#include "../installer/provider-view.h"
#include "../installer/ota-view.h"
#include "../connectivity/network-status.h"
#include "desktop_policy.h"
#include "../../kernel/messages.h"
#include "../connectivity/network-lookup.h"
#include "../connectivity/firewall-view.h"
#include "../agent/plan-view.h"
#include "../agent/reply-question.h"
#include "../files/files-view.h"
#include "../apps/svn-view.h"
#include "../apps/git-view.h"
#include "../apps/print-view.h"
#include "../agent/tool-log.h"
#include "quick-launch.h"
#include "../input/character-view.h"
#include "notification-view.h"
#include "../browser/client.h"
#include "../ui/surface.h"
#include "../wallpaper/wallpaper.h"
#include "../display/screenshot.h"
#include "windows.h"
#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
enum WifiControl { WIFI_MODE, WIFI_SSID, WIFI_PASSWORD, WIFI_CONNECT, WIFI_NEARBY, WIFI_REVEAL, WIFI_AUTO, WIFI_CANCEL, WIFI_TEST, WIFI_REFRESH, WIFI_DIAGNOSTICS, WIFI_CONTROLS };
static enum WifiControl wifi_focus;
static bool wifi_editing(void) { return wifi_focus==WIFI_SSID || wifi_focus==WIFI_PASSWORD; }
static char local_account[33];
static bool local_administrator;
static struct ControlRect mail_account_button(int w) { return (struct ControlRect){22,149,w-44,36}; }
static struct ControlRect local_accounts_button(int w) { return control_quick_button(w-59,24); }
static bool local_accounts_focused;
static char ssid[WIFI_NAME_BYTES], pass[65], notice[100];
enum KeyboardPopup { KEYBOARD_CLOSED, KEYBOARD_METHODS, KEYBOARD_REACTIONS };
static enum KeyboardPopup keyboard_popup;
static bool keyboard_shown, shifted, symbols, touch_ctrl;
enum { MOD_CTRL = 3, MOD_COMMAND = 12, MOD_SHIFT = 48, MOD_ALT = 192 };
static unsigned key_modifiers;
static unsigned media_fullscreen_key;
static bool show_desktop_key_held, other_windows_key_held;
static bool desktop_new_held, desktop_close_held;
static bool launch_shortcut_held;
static bool chat_search_shortcut_held;
static bool clipboard_shortcut_held;
static bool characters_shortcut_held;
static unsigned panel_activation_key;
void input_paste_line(const char *text, void (*put)(char)) {
  for (const unsigned char *p = (const unsigned char *)text; *p && *p != '\r' && *p != '\n'; ++p)
    if (*p >= 32 && *p < 127) put((char)*p);
}

struct ContextPanel {
  struct ControlRect box;
  int selected, first, visible;
  struct ScrollBarInput scroll;
};
static struct {
  bool network_menu;
  enum FileAction file_rows[2][FILE_ACTIONS+1];
  int file_count[2];
  struct ChatChoices choices;
  bool open, thread, title, files, folder, favorite, trash, open_with, terminal_font, git_status, print;
  unsigned terminal_tab;
  bool terminal_pane_menu, file_tab, group_selection, link_target, folder_transfer, paste_link, create_manifest, desktop;
  enum WinId target;
  struct ContextPanel root, child;
  struct FolderMenu menu;
  struct ChatMessageTarget chat;
  unsigned group;
  int parent, folder_edge, width, height;
} context;
static bool context_layout(struct ContextPanel *panel,int x,int y);
static void open_terminal_menu(int x,int y,int w,int h,bool panes);
static void clipboard_action(bool paste);
enum { CONTEXT_WIDTH = 204, CONTEXT_ROW = 36, CONTEXT_PAD = 6,
       FOLDER_MENU_ROW = 36, FOLDER_MENU_HEADER = 29, CONTEXT_SCROLL_WIDTH = 20,
       WINDOW_TILE_SUBMENU = FOLDER_MENU_GROUPS, TERMINAL_MARK_SUBMENU, BROWSER_TOOLS_SUBMENU,
       TERMINAL_CLEAR_SUBMENU, FILE_MORE_SUBMENU, NETWORK_ADVANCED_SUBMENU, WINDOW_DESKTOP_SUBMENU };
static const struct { enum WindowPlacement placement; unsigned title; const char *shortcut; bool pair; } window_tiles[] = {
  {WINDOW_LEFT,T_window_tile_left,"Ctrl+Super+←",false}, {WINDOW_RIGHT,T_window_tile_right,"Ctrl+Super+→",false},
  {WINDOW_TOP_LEFT,T_window_tile_top_left,"Ctrl+Super+1",false}, {WINDOW_TOP_RIGHT,T_window_tile_top_right,"Ctrl+Super+2",false},
  {WINDOW_BOTTOM_LEFT,T_window_tile_bottom_left,"Ctrl+Super+3",false},
  {WINDOW_BOTTOM_RIGHT,T_window_tile_bottom_right,"Ctrl+Super+4",false},
  {WINDOW_TOP,T_window_tile_top,"Ctrl+Super+Shift+↑",false},
  {WINDOW_BOTTOM,T_window_tile_bottom,"Ctrl+Super+Shift+↓",false},
  {WINDOW_LEFT,T_window_pair_columns,"",true},
  {WINDOW_TOP,T_window_pair_rows,"",true},
  {WINDOW_LEFT_TWO_THIRDS,T_window_left_two_thirds,"Ctrl+Super+9",false},
  {WINDOW_RIGHT_TWO_THIRDS,T_window_right_two_thirds,"Ctrl+Super+0",false},
  {WINDOW_LEFT_THIRD,T_window_left_third,"Ctrl+Super+6",false},
  {WINDOW_CENTER_THIRD,T_window_center_third,"Ctrl+Super+7",false},
  {WINDOW_RIGHT_THIRD,T_window_right_third,"Ctrl+Super+8",false},
  {WINDOW_TOP_THIRD,T_window_top_third,"Ctrl+Super+Shift+6",false},
  {WINDOW_MIDDLE_THIRD,T_window_middle_third,"Ctrl+Super+Shift+7",false},
  {WINDOW_BOTTOM_THIRD,T_window_bottom_third,"Ctrl+Super+Shift+8",false},
  {WINDOW_TOP_TWO_THIRDS,T_window_top_two_thirds,"Ctrl+Super+Shift+9",false},
  {WINDOW_BOTTOM_TWO_THIRDS,T_window_bottom_two_thirds,"Ctrl+Super+Shift+0",false},
  {WINDOW_CENTER,T_window_tile_center,"Ctrl+Super+5",false},
};
enum { TERMINAL_CONTEXT_CLEAR = 4, TERMINAL_CONTEXT_MARKS, TERMINAL_CONTEXT_FONT, TERMINAL_CONTEXT_EXPORT,
       TERMINAL_CONTEXT_EXPORT_SELECTION, TERMINAL_CONTEXT_LAYOUT_SAVE,
       TERMINAL_CONTEXT_LAYOUT_OPEN, TERMINAL_CONTEXT_MOVE_LEFT, TERMINAL_CONTEXT_MOVE_RIGHT,
       TERMINAL_CONTEXT_RENAME_TAB };
static const unsigned folder_captions[FOLDER_ACTIONS] = {
  [FOLDER_OPEN]=T_open,[FOLDER_TAB]=T_files_open_tab,[FOLDER_PARENT]=T_files_open_parent,[FOLDER_NEW]=T_files_new,
  [FOLDER_TERMINAL]=T_files_open_terminal,[FOLDER_SEARCH]=T_files_search_folder,[FOLDER_REFRESH]=T_hardware_refresh,
  [FOLDER_NEW_FILE]=T_files_new_file,
  [FOLDER_COPY_PATH]=T_files_copy_path,[FOLDER_COPY]=T_clipboard_copy,[FOLDER_CUT]=T_clipboard_cut,
  [FOLDER_COPY_TO]=T_files_copy_to,[FOLDER_MOVE_TO]=T_files_move_to,
  [FOLDER_PASTE]=T_clipboard_paste,[FOLDER_DUPLICATE]=T_files_duplicate,[FOLDER_RENAME]=T_files_rename,[FOLDER_INFO]=T_files_info,
  [FOLDER_PASTE_KEEP_BOTH]=T_files_paste_keep_both,
  [FOLDER_PASTE_LINK]=T_files_paste_link,
  [FOLDER_SVN]=T_svn_title, [FOLDER_GIT_STATUS]=T_git_status,
  [FOLDER_SYMLINK]=T_files_create_symlink,
  [FOLDER_ZIP_PACK]=T_files_zip_pack,
  [FOLDER_TRASH]=T_files_send_to_trash,[FOLDER_EMPTY_TRASH]=T_files_empty_trash,[FOLDER_UNMOUNT]=T_files_unmount,
  [FOLDER_VOLUME_USERS]=T_files_volume_users_title,
};
static const enum Icon folder_icons[FOLDER_ACTIONS] = {
  [FOLDER_OPEN]=IC_OPEN,[FOLDER_TAB]=IC_ADD,[FOLDER_PARENT]=IC_UP,[FOLDER_NEW]=IC_FOLDER,[FOLDER_COPY_PATH]=IC_COPY,
  [FOLDER_TERMINAL]=IC_CONSOLE,[FOLDER_SEARCH]=IC_SEARCH,[FOLDER_REFRESH]=IC_RELOAD,[FOLDER_NEW_FILE]=IC_FILE,
  [FOLDER_COPY]=IC_COPY,[FOLDER_CUT]=IC_CUT,[FOLDER_PASTE]=IC_PASTE,[FOLDER_DUPLICATE]=IC_COPY,
  [FOLDER_COPY_TO]=IC_COPY,[FOLDER_MOVE_TO]=IC_CUT,
  [FOLDER_PASTE_KEEP_BOTH]=IC_PASTE,
  [FOLDER_PASTE_LINK]=IC_LINK,
  [FOLDER_SYMLINK]=IC_LINK,
  [FOLDER_RENAME]=IC_NEW,[FOLDER_INFO]=IC_INFO,[FOLDER_ZIP_PACK]=IC_FILE,[FOLDER_TRASH]=IC_DELETE,
  [FOLDER_SVN]=IC_BRANCH, [FOLDER_GIT_STATUS]=IC_BRANCH,
  [FOLDER_EMPTY_TRASH]=IC_DELETE,[FOLDER_UNMOUNT]=IC_EJECT,
  [FOLDER_VOLUME_USERS]=IC_MONITOR,
};
static const unsigned group_captions[FOLDER_MENU_GROUPS] = {
  [FOLDER_MENU_NAVIGATE]=T_files_menu_navigate,[FOLDER_MENU_CREATE]=T_files_menu_create,
  [FOLDER_MENU_CLIPBOARD]=T_files_menu_clipboard,[FOLDER_MENU_MORE]=T_files_menu_more,
  [FOLDER_MENU_TRANSFER]=T_files_menu_transfer,
};
static const enum Icon group_icons[FOLDER_MENU_GROUPS] = {
  [FOLDER_MENU_NAVIGATE]=IC_OPEN,[FOLDER_MENU_CREATE]=IC_ADD,
  [FOLDER_MENU_CLIPBOARD]=IC_PASTE,[FOLDER_MENU_MORE]=IC_APPS,
  [FOLDER_MENU_TRANSFER]=IC_FOLDER,
};
static unsigned folder_caption(enum FolderAction action) {
  if (action == FOLDER_TOGGLE) return files_folder_expanded() ? T_files_collapse_folder : T_files_expand_folder;
  if (action == FOLDER_FAVORITE) return files_favorite_caption(true);
  return folder_captions[action];
}
static int folder_action_group(enum FolderAction action) {
  if (action < FOLDER_NEW) return 0;
  if (action < FOLDER_INFO) return 1;
  if (action < FOLDER_FAVORITE) return 2;
  return 3;
}
static const unsigned file_captions[FILE_ACTIONS] = {
  [FILE_COPY]=T_clipboard_copy,[FILE_CUT]=T_clipboard_cut,[FILE_PASTE]=T_clipboard_paste,
  [FILE_PASTE_KEEP_BOTH]=T_files_paste_keep_both,
  [FILE_PASTE_LINK]=T_files_paste_link,
  [FILE_INFO]=T_files_info,[FILE_ZIP_PACK]=T_files_zip_pack,[FILE_ZIP_UNPACK]=T_files_zip_unpack,
  [FILE_TRASH]=T_files_send_to_trash,[FILE_SYMLINK]=T_files_create_symlink,
  [FILE_SELECT_DAY]=T_files_select_day,
  [FILE_SELECT_NEWER]=T_files_select_newer,
  [FILE_SELECT_OLDER]=T_files_select_older,
  [FILE_OPEN_FOLDER_TAB]=T_files_open_tab,
  [FILE_SELECT_LARGER]=T_files_select_larger,
  [FILE_SELECT_SMALLER]=T_files_select_smaller,
  [FILE_SELECT_SIZE]=T_files_select_size,
  [FILE_SELECT_CATEGORY]=T_files_select_category,
  [FILE_SELECT_STEM]=T_files_select_stem,[FILE_SELECT_EXTENSION]=T_files_select_extension,
  [FILE_SELECT_FILES]=T_files_select_files_only,[FILE_SELECT_FOLDERS]=T_files_select_folders_only,
  [FILE_SELECT_TODAY]=T_files_select_today,
  [FILE_SELECT_YESTERDAY]=T_files_select_yesterday,
  [FILE_SELECT_THIS_WEEK]=T_files_select_this_week,
  [FILE_SELECT_LAST_WEEK]=T_files_select_last_week,
  [FILE_SELECT_THIS_MONTH]=T_files_select_this_month,
  [FILE_SELECT_LAST_MONTH]=T_files_select_last_month,
  [FILE_SELECT_EMPTY]=T_files_select_empty_only,
  [FILE_SELECT_HIDDEN]=T_files_select_hidden_only,
  [FILE_SELECT_NOEXT]=T_files_select_noext_only,
  [FILE_SELECT_LINKS]=T_files_select_links_only,
  [FILE_SELECT_ALL]=T_files_select_all,[FILE_SELECT_INVERT]=T_files_select_invert,[FILE_SELECT_NONE]=T_files_select_none,
  [FILE_DUPLICATE]=T_files_duplicate,[FILE_RENAME]=T_files_rename,
  [FILE_NEW_FILE]=T_files_new_file,[FILE_TAGS]=T_files_tags,[FILE_UNDO_RENAME]=T_files_undo_rename,
  [FILE_REDO_RENAME]=T_files_redo_rename,
  [FILE_RESTORE]=T_files_restore,[FILE_OPEN_WITH]=T_files_open_with,
  [FILE_SVN]=T_svn_title,[FILE_GIT_STATUS]=T_git_status,[FILE_PRINT]=T_print_send,[FILE_GROUP_SELECTION]=T_files_group_selection,
  [FILE_SHOW_LINK_TARGET]=T_files_show_link_target,
  [FILE_RESTORE_TO]=T_files_restore_to,
  [FILE_COPY_TO]=T_files_copy_to,[FILE_MOVE_TO]=T_files_move_to,
  [FILE_CREATE_MANIFEST]=T_files_create_manifest,
};
static const enum FileAction trash_actions[] = {FILE_RESTORE, FILE_RESTORE_TO, FILE_INFO, FILE_SELECT_ALL, FILE_SELECT_INVERT, FILE_SELECT_NONE};
static int file_context_rows(void) {
  return FILE_RESTORE-!context.favorite+context.open_with+context.print+context.group_selection+context.link_target+
         2*context.folder_transfer+context.paste_link+context.create_manifest;
}
static enum FileAction available_file_action(int row) {
  if (context.trash) return trash_actions[row];
  if (context.git_status && row == file_context_rows()) return FILE_GIT_STATUS;
  if (context.link_target) {
    if (!row) return FILE_SHOW_LINK_TARGET;
    --row;
  }
  if (context.create_manifest) {
    if (!row) return FILE_CREATE_MANIFEST;
    --row;
  }
  if (context.group_selection) {
    if (!row) return FILE_GROUP_SELECTION;
    --row;
  }
  if (context.open_with) {
    if (!row) return FILE_OPEN_WITH;
    --row;
  }
  if (context.print) {
    if (!row) return FILE_PRINT;
    --row;
  }
  if (context.folder_transfer && row >= FILE_PASTE) {
    if (row == FILE_PASTE) return FILE_COPY_TO;
    if (row == FILE_PASTE+1) return FILE_MOVE_TO;
    row -= 2;
  }
  if (context.paste_link && row > FILE_PASTE_KEEP_BOTH) {
    if (row == FILE_PASTE_KEEP_BOTH+1) return FILE_PASTE_LINK;
    --row;
  }
  return (enum FileAction)row;
}
/* 以同一份動作表排列主選單與子選單，保留選取項目、垃圾桶及搜尋各自的能力。 */
static const struct { enum Icon icon; const char *key; } file_menu_style[FILE_ACTIONS+1] = {
  [FILE_OPEN_FOLDER_TAB]={IC_ADD,"Ctrl+Enter"},
  [FILE_OPEN_ENTRY]={IC_FILE,"Enter"}, [FILE_PREVIEW_ENTRY]={IC_VISIBILITY,"Space"},
  [FILE_COPY]={IC_COPY,"Ctrl+C"}, [FILE_CUT]={IC_CUT,"Ctrl+X"}, [FILE_PASTE]={IC_PASTE,"Ctrl+V"},
  [FILE_PASTE_KEEP_BOTH]={IC_PASTE,NULL}, [FILE_DUPLICATE]={IC_COPY,"Ctrl+D"}, [FILE_SYMLINK]={IC_LINK,NULL},
  [FILE_INFO]={IC_INFO,"Ctrl+I"}, [FILE_ZIP_PACK]={IC_ARCHIVE,NULL}, [FILE_ZIP_UNPACK]={IC_ARCHIVE,NULL},
  [FILE_TRASH]={IC_DELETE,"Delete"}, [FILE_SELECT_ALL]={IC_SELECT_FILES,"Ctrl+A"},
  [FILE_SELECT_DAY]={IC_SELECT_FILES,"Ctrl+Shift+D"},
  [FILE_SELECT_NEWER]={IC_SELECT_FILES,NULL},
  [FILE_SELECT_OLDER]={IC_SELECT_FILES,NULL},
  [FILE_SELECT_LARGER]={IC_SELECT_FILES,NULL},
  [FILE_SELECT_SMALLER]={IC_SELECT_FILES,NULL},
  [FILE_SELECT_SIZE]={IC_SELECT_FILES,NULL},
  [FILE_SELECT_CATEGORY]={IC_SELECT_FILES,"Ctrl+Shift+J"},
  [FILE_SELECT_EXTENSION]={IC_SELECT_FILES,"Ctrl+Shift+E"}, [FILE_SELECT_STEM]={IC_SELECT_FILES,"Ctrl+Shift+B"},
  [FILE_SELECT_FILES]={IC_FILE,NULL}, [FILE_SELECT_FOLDERS]={IC_FOLDER,NULL},
  [FILE_SELECT_TODAY]={IC_SELECT_FILES,NULL},
  [FILE_SELECT_YESTERDAY]={IC_SELECT_FILES,NULL},
  [FILE_SELECT_THIS_WEEK]={IC_SELECT_FILES,NULL},
  [FILE_SELECT_LAST_WEEK]={IC_SELECT_FILES,NULL},
  [FILE_SELECT_THIS_MONTH]={IC_SELECT_FILES,NULL},
  [FILE_SELECT_LAST_MONTH]={IC_SELECT_FILES,NULL},
  [FILE_SELECT_EMPTY]={IC_FILE,NULL},
  [FILE_SELECT_HIDDEN]={IC_SELECT_FILES,"Ctrl+Shift+H"},
  [FILE_SELECT_NOEXT]={IC_FILE,NULL},
  [FILE_SELECT_LINKS]={IC_LINK,NULL},
  [FILE_SELECT_INVERT]={IC_SELECT_FILES,"Ctrl+Shift+I"}, [FILE_SELECT_NONE]={IC_SELECT_FILES,"Ctrl+Shift+A"},
  [FILE_RENAME]={IC_PATH_EDIT,"F2"}, [FILE_NEW_FILE]={IC_FILE_PLUS,NULL}, [FILE_TAGS]={IC_TAG,NULL},
  [FILE_UNDO_RENAME]={IC_RESTORE,"Ctrl+Z"}, [FILE_REDO_RENAME]={IC_RELOAD,"Ctrl+Shift+Z"}, [FILE_FAVORITE]={IC_BOOKMARK,NULL}, [FILE_RESTORE]={IC_RESTORE,NULL},
  [FILE_OPEN_WITH]={IC_OPEN,NULL}, [FILE_SVN]={IC_BRANCH,NULL}, [FILE_GIT_STATUS]={IC_BRANCH,NULL}, [FILE_PRINT]={IC_PRINTER,"Ctrl+P"},
  [FILE_GROUP_SELECTION]={IC_FOLDER_PLUS,"Ctrl+Alt+N"}, [FILE_SHOW_LINK_TARGET]={IC_LINK,"Ctrl+R"},
  [FILE_RESTORE_TO]={IC_FOLDER,NULL}, [FILE_COPY_TO]={IC_COPY,NULL}, [FILE_MOVE_TO]={IC_FOLDER,NULL},
  [FILE_PASTE_LINK]={IC_LINK,NULL}, [FILE_CREATE_MANIFEST]={IC_CHECK,NULL}, [FILE_ACTIONS]={IC_MORE,NULL},
};
static void prepare_file_menu(void) {
  bool available[FILE_ACTIONS]={0};
  int n=context.trash ? (int)(sizeof trash_actions/sizeof *trash_actions) : file_context_rows()+context.git_status;
  for (int i=0;i<n;i++) available[available_file_action(i)]=true;
  available[FILE_SVN]=available[FILE_GIT_STATUS];
  available[FILE_SELECT_EXTENSION]=files_can_transfer(FILE_SELECT_EXTENSION);
  available[FILE_SELECT_DAY]=files_can_transfer(FILE_SELECT_DAY);
  available[FILE_SELECT_NEWER]=files_can_transfer(FILE_SELECT_NEWER);
  available[FILE_SELECT_OLDER]=files_can_transfer(FILE_SELECT_OLDER);
  available[FILE_SELECT_LARGER]=files_can_transfer(FILE_SELECT_LARGER);
  available[FILE_SELECT_SMALLER]=files_can_transfer(FILE_SELECT_SMALLER);
  available[FILE_SELECT_SIZE]=files_can_transfer(FILE_SELECT_SIZE);
  available[FILE_SELECT_CATEGORY]=files_can_transfer(FILE_SELECT_CATEGORY);
  available[FILE_SELECT_STEM]=files_can_transfer(FILE_SELECT_STEM);
  available[FILE_SELECT_FILES]=files_can_transfer(FILE_SELECT_FILES);
  available[FILE_SELECT_FOLDERS]=files_can_transfer(FILE_SELECT_FOLDERS);
  available[FILE_SELECT_TODAY]=files_can_transfer(FILE_SELECT_TODAY);
  available[FILE_SELECT_YESTERDAY]=files_can_transfer(FILE_SELECT_YESTERDAY);
  available[FILE_SELECT_THIS_WEEK]=files_can_transfer(FILE_SELECT_THIS_WEEK);
  available[FILE_SELECT_LAST_WEEK]=files_can_transfer(FILE_SELECT_LAST_WEEK);
  available[FILE_SELECT_THIS_MONTH]=files_can_transfer(FILE_SELECT_THIS_MONTH);
  available[FILE_SELECT_LAST_MONTH]=files_can_transfer(FILE_SELECT_LAST_MONTH);
  available[FILE_SELECT_EMPTY]=files_can_transfer(FILE_SELECT_EMPTY);
  available[FILE_SELECT_HIDDEN]=files_can_transfer(FILE_SELECT_HIDDEN);
  available[FILE_SELECT_NOEXT]=files_can_transfer(FILE_SELECT_NOEXT);
  available[FILE_SELECT_LINKS]=files_can_transfer(FILE_SELECT_LINKS);
  available[FILE_OPEN_FOLDER_TAB]=files_can_transfer(FILE_OPEN_FOLDER_TAB);
  available[FILE_OPEN_ENTRY]=files_can_transfer(FILE_OPEN_ENTRY);
  available[FILE_PREVIEW_ENTRY]=files_can_transfer(FILE_PREVIEW_ENTRY);
  const enum FileAction primary[]={FILE_OPEN_ENTRY,FILE_OPEN_FOLDER_TAB,FILE_PREVIEW_ENTRY,FILE_OPEN_WITH,FILE_RESTORE,FILE_RESTORE_TO,
      FILE_COPY,FILE_CUT,FILE_PASTE,FILE_RENAME,FILE_DUPLICATE,FILE_MOVE_TO,FILE_TAGS,FILE_ACTIONS,FILE_TRASH,FILE_INFO};
  context.file_count[0]=context.file_count[1]=0;
  for (unsigned i=0;i<sizeof primary/sizeof *primary;i++) {
    enum FileAction a=primary[i];
    if (a!=FILE_ACTIONS && !available[a]) continue;
    context.file_rows[0][context.file_count[0]++]=a;
    if (a!=FILE_ACTIONS) available[a]=false;
  }
  for (int i=0;i<FILE_ACTIONS;i++) if (available[i])
    context.file_rows[1][context.file_count[1]++]=(enum FileAction)i;
}
static enum FileAction context_file_action(const struct ContextPanel *panel,int row) {
  return context.file_rows[panel==&context.child][row];
}
enum NetworkMenuItem { NET_MENU_DETAILS, NET_MENU_SETUP, NET_MENU_ADVANCED,
                       NET_MENU_TEST, NET_MENU_SAVED, NET_MENU_FIREWALL };
static const struct {unsigned title; enum Icon icon;} network_menu_items[] = {
  {T_net_details,IC_USAGE},{T_net_wifi_setup,IC_SETTINGS},{T_net_advanced_menu,IC_MORE},
  {T_net_diagnostics,IC_MONITOR},{T_wifi_saved,IC_BOOKMARK},{T_firewall_title,IC_LOCK}
};
static enum NetworkMenuItem net_menu_item(const struct ContextPanel *p,int row) {
  return (enum NetworkMenuItem)((p==&context.child ? NET_MENU_TEST : NET_MENU_DETAILS)+row);
}
static bool menu_disclosure(const struct ContextPanel *p,int row) {
  return p==&context.root && ((context.network_menu && row==NET_MENU_ADVANCED) ||
         (context.files && context_file_action(p,row)==FILE_ACTIONS));
}
static bool terminal_mark_child(const struct ContextPanel *panel) {
  return panel == &context.child && context.group == TERMINAL_MARK_SUBMENU;
}
static bool terminal_clear_child(const struct ContextPanel *panel) {
  return panel == &context.child && context.group == TERMINAL_CLEAR_SUBMENU;
}
static unsigned terminal_context_submenu(const struct ContextPanel *panel,int row) {
  if (panel != &context.root || context.title || context.terminal_font || context.target != WIN_TERMINAL)
    return 0;
  if (row == TERMINAL_CONTEXT_MARKS) return TERMINAL_MARK_SUBMENU;
  if (row == TERMINAL_CONTEXT_CLEAR) return TERMINAL_CLEAR_SUBMENU;
  return 0;
}
static int context_window_actions(void) {
  return WINDOW_ACTION_COUNT - !window_can_pin(context.target);
}
static bool browser_tools_child(const struct ContextPanel *panel) {
  return panel == &context.child && context.group == BROWSER_TOOLS_SUBMENU;
}
static bool virtual_desktop_child(const struct ContextPanel *panel) {
  return panel == &context.child && context.group == WINDOW_DESKTOP_SUBMENU;
}
static bool context_can_move_desktop(void) {
  return window_desktop(context.target) != 0;
}
enum DesktopMenuAction { DESKTOP_ADD_WIDGET, DESKTOP_WALLPAPER, DESKTOP_OPEN_FOLDER, DESKTOP_REFRESH_FOLDER,
                         DESKTOP_THEME, DESKTOP_MENU_ROWS };
static const struct { unsigned title; enum Icon icon; } desktop_menu[] = {
  [DESKTOP_ADD_WIDGET]={T_widget_gallery_add,IC_ADD},
  [DESKTOP_WALLPAPER]={T_desktop_change_wallpaper,IC_IMAGE},
  [DESKTOP_OPEN_FOLDER]={T_desktop_open_folder,IC_FOLDER},
  [DESKTOP_REFRESH_FOLDER]={T_hardware_refresh,IC_RELOAD},
  [DESKTOP_THEME]={T_theme_title,IC_SETTINGS},
};
static int context_rows(const struct ContextPanel *panel) {
  if (context.choices.count) return context.choices.count;
  if (context.thread) return thread_menu_count();
  if (context.network_menu) return 3;
  if (context.files) return context.file_count[panel==&context.child];
  if (context.desktop) return DESKTOP_MENU_ROWS;
  if (context.chat.message) return 2+context.chat.has_trace+context.chat.editable_prompt;
  if (context.file_tab) return files_tab_history_rows() ? files_tab_history_rows() : FILE_TAB_ACTIONS;
  if (context.terminal_font) return TERMINAL_FONT_ACTIONS;
  if (context.terminal_pane_menu) return 3;
  if (terminal_mark_child(panel)) return TERMINAL_MARK_ACTIONS;
  if (terminal_clear_child(panel)) return TERMINAL_CLEAR_ACTIONS;
  if (browser_tools_child(panel)) return BROWSER_ACTIONS;
  if (virtual_desktop_child(panel)) return (int)windows_desktop_count() + (windows_desktop_count() < VIRTUAL_DESKTOP_LIMIT);
  if (panel == &context.child) return context.title ? (int)(sizeof window_tiles/sizeof *window_tiles)
                                                   : context.menu.group_count[context.group];
  if (context.title) return context_window_actions() + (context.target == WIN_BROWSER) + context_can_move_desktop();
  if (context.folder) return context.menu.count;
  if (context.trash) return (int)(sizeof trash_actions/sizeof trash_actions[0]);
  if (context.target == WIN_TERMINAL)
    return context.terminal_tab ? TERMINAL_CONTEXT_RENAME_TAB+1 : TERMINAL_CONTEXT_LAYOUT_OPEN+1;
  return 2;
}
static enum WindowAction context_window_action(int row) {
  if (row >= WINDOW_ACTION_PIN && !window_can_pin(context.target)) ++row;
  return (enum WindowAction)row;
}
static unsigned context_title_submenu(int row) {
  if (context.target == WIN_BROWSER && row == context_window_actions()) return BROWSER_TOOLS_SUBMENU;
  if (context_can_move_desktop() && row == context_window_actions()+(context.target == WIN_BROWSER))
    return WINDOW_DESKTOP_SUBMENU;
  return context_window_action(row) == WINDOW_ACTION_TILE ? WINDOW_TILE_SUBMENU : FOLDER_MENU_DIRECT;
}
static int context_header(const struct ContextPanel *panel) {
  if (context.network_menu && panel==&context.root) return 68;
  return CONTEXT_PAD+((context.choices.count || context.folder) && panel == &context.root ? FOLDER_MENU_HEADER : 0);
}
static int context_row_height(void) { return context.folder ? FOLDER_MENU_ROW : CONTEXT_ROW; }
static struct ListView context_list(const struct ContextPanel *panel) {
  struct ControlRect box = panel->box;
  int gutter = panel->visible < context_rows(panel) ? CONTEXT_SCROLL_WIDTH : 0;
  int row_height = context_row_height();
  return list_view((struct ControlRect){box.x+CONTEXT_PAD,box.y+context_header(panel),
                   box.w-2*CONTEXT_PAD-gutter,panel->visible*row_height},row_height);
}
static struct ScrollBar context_bar(const struct ContextPanel *panel) {
  struct ListView list = context_list(panel);
  struct ControlRect r = list.area;
  return scroll_bar((struct ControlRect){r.x+r.w,r.y,CONTEXT_SCROLL_WIDTH,r.h},
                    (size_t)context_rows(panel),(size_t)list.rows,(size_t)panel->first);
}
static char wifi_state[96], battery[24], clock_value[32], desktop_date[20];
static char connected_wifi_name[WIFI_NAME_BYTES];
static char battery_status[40];
static int display_volume = -1;
enum VolumeFocus { VOLUME_SLIDER, VOLUME_MUTE, VOLUME_DEVICES, VOLUME_FOCUS_COUNT };
static enum VolumeFocus volume_focus;
static enum WinId volume_drag=WIN_NONE;
static int volume_preview,volume_grab;
static bool wifi_ready, wifi_joining;
static int signal_db, signal_bars;
static struct NetworkStatus network;
static struct WifiRadio wifi_radio;
static bool wifi_radio_ready;
static bool wifi_setup, wifi_reveal, wifi_automatic=true, lookup_from_setup;
static enum NetworkPageOrigin { ORIGIN_OVERVIEW, ORIGIN_WIFI, ORIGIN_CABLE, ORIGIN_RADIO } lookup_origin;
enum NetworkPage { NET_OVERVIEW, NET_WIFI, NET_CABLE, NET_RADIO, NET_SAVED, NET_LOOKUP, NET_FIREWALL };
static enum NetworkPage net_page;
static int network_focus = -1;
static bool refresh_network(bool details) {
  struct NetworkStatus sample;
  if (!network_sample(&sample, details) || !memcmp(&network, &sample, sizeof sample)) return false;
  if (strcmp(network.wifi.name,sample.wifi.name)) { wifi_diagnostic_refresh(); wifi_nearby_reset(); }
  network = sample;
  return true;
}
static bool first_wifi;
static uint64_t first_wifi_after;
static bool installer_session;
static int display_brightness = -1, brightness_offset = -1, pending_brightness = -1;
enum DisplayPage { DISPLAY_MAIN, DISPLAY_IDLE_SETTINGS, DISPLAY_COLORS, DISPLAY_MAGNIFIER_PAGE,
                   DISPLAY_MOTION_PAGE, DISPLAY_NIGHT_LIGHT_PAGE, DISPLAY_TEXT_PAGE, DISPLAY_WALLPAPER_PAGE,
                   DISPLAY_THEME_PAGE, DISPLAY_GPU_PAGE };
enum DisplayAction { DISPLAY_SLEEP, DISPLAY_FILTERS, DISPLAY_IDLE, DISPLAY_MAGNIFIER, DISPLAY_MOTION,
                     DISPLAY_NIGHT_LIGHT, DISPLAY_TEXT, DISPLAY_WALLPAPER, DISPLAY_THEME,
                     DISPLAY_ACTION_COUNT, DISPLAY_BRIGHTNESS = DISPLAY_ACTION_COUNT,
                     DISPLAY_GRAPHICS_RETRY, DISPLAY_GPU, DISPLAY_STATS, DISPLAY_DONE, DISPLAY_BACK, DISPLAY_FOCUS_COUNT };
static enum DisplayPage display_page;
static int display_scroll;
static unsigned display_focus = DISPLAY_IDLE;
static int speech_rate = 100, speech_offset = -1;
static struct OptionFocus { enum WinId panel; unsigned row; } option_focus = {WIN_NONE,0};
static unsigned long usage[3];
static char usage_model[256];

static bool has_usage;
static struct {
  uint32_t serial;
  uint64_t deadline;
  unsigned long history, retained, bytes, budget;
  unsigned long summarized;
  unsigned recalled;
  bool valid, draft, auto_context, has_summary;
} conversation_context;
static struct PromptUsage latest_usage, total_usage;
static struct {
  bool valid;
  char model[64], backend[8], first[21], prompt[16], generation[16];
} inference_usage;
enum UsageTab { USAGE_LATEST, USAGE_TOTAL, USAGE_INFERENCE, USAGE_TAB_COUNT };
static enum UsageTab usage_selected;
static bool wifi_query_scanning, wifi_service_scanning;
static void wifi_event(enum WifiQueryEvent event,const char *entry) {
  wifi_nearby_event(event,entry);
  if (event!=WIFI_SCAN_ROW && event!=WIFI_NETWORK && event!=WIFI_LIST && event!=WIFI_LIST_END) {
    bool scanning=event==WIFI_SCAN_STARTED;
    if (scanning!=wifi_query_scanning) { wifi_query_scanning=scanning; desktop_invalidate(); }
  }
}
static uint64_t submitted_at;
static void usage_request(const char *draft) {
  if (!++conversation_context.serial) ++conversation_context.serial;
  conversation_context.valid = false;
  conversation_context.recalled = 0;
  conversation_context.summarized = 0;
  conversation_context.auto_context = conversation_context.has_summary = false;
  latest_usage.valid = total_usage.valid = false;
  inference_usage.valid = false;
  conversation_context.deadline = hal.millis()+8000;
  char query[DESKTOP_EDIT_BYTES+32];
  snprintf(query,sizeof query,"v1\t%u\t%s",conversation_context.serial,draft);
  send_frame('g',query);
  desktop_invalidate();
}

void linux_usage_resync(void) {
  const struct Window *usage_panel = window_get(WIN_USAGE);
  if (usage_panel->open && !usage_panel->minimized) usage_request("");
  else {
    latest_usage.valid = total_usage.valid = false;
    inference_usage.valid = false;
    ++conversation_context.serial;
  }
}

const char *linux_usage_model(void) { return usage_model; }
void linux_usage_model_frame(const char *model) {
  snprintf(usage_model,sizeof usage_model,"%s",model);
  linux_usage_resync();
}

void linux_usage_frame(const char *text) {
  int consumed = 0;
  has_usage =
      sscanf(text,"%lu\t%lu\t%lu%n",&usage[0],&usage[1],&usage[2],&consumed) == 3;
  if (has_usage && !text[consumed]) {
    conversation_context.deadline = 0;
    conversation_context.valid = false;
  } else if (has_usage) {
    unsigned serial, draft;
    unsigned long history, retained, bytes, budget;
    int end = 0;
    const char *details = text+consumed;
    if (sscanf(details,"\tv1\t%u\t%lu\t%lu\t%lu\t%lu\t%u%n",&serial,&history,&retained,&bytes,&budget,&draft,&end) == 6 &&
        end && !details[end] && serial == conversation_context.serial &&
        retained <= history && bytes >= 2 && budget && draft <= 1) {
      conversation_context.deadline = 0;
      conversation_context.valid = true;
      conversation_context.history = history;
      conversation_context.retained = retained;
      conversation_context.bytes = bytes;
      conversation_context.budget = budget;
      conversation_context.draft = draft != 0;
    }
  }
  desktop_invalidate();
}

bool linux_prompt_usage_read(const char *text,struct PromptUsage *out) {
  unsigned long long values[6];
  for (unsigned i=0;i<6;++i) {
    if (*text<'0' || *text>'9') return false;
    char *end;
    errno=0;
    values[i]=strtoull(text,&end,10);
    if (errno==ERANGE || *end!=(i<5 ? '\t' : 0)) return false;
    if (i<5) text=end+1;
  }
  unsigned long long rounds=values[0], reported=values[1], input=values[2];
  unsigned long long cache_reported=values[3], cache_input=values[4], cached=values[5];
  if (!rounds || rounds>UINT_MAX || (!reported && input) || reported > rounds ||
      cache_reported > reported || cached > cache_input || cache_input > input || (!cache_reported && cache_input))
    return false;
  *out = (struct PromptUsage){.valid=true,.rounds=rounds,.reported=reported,
      .cache_reported=cache_reported,.input=input,.cache_input=cache_input,.cached=cached};
  return true;
}

/* 兩種封包皆為總回合、已回報回合、用量、細項回合、分母與細項數。
 * 只補到同一份基礎讀值，重複收到時取代，避免累加快照。 */
bool linux_prompt_output_read(const char *text,struct PromptUsage *out) {
  struct PromptUsage extra;
  if (!linux_prompt_usage_read(text,&extra) || !extra.reported || extra.rounds!=out->rounds)
    return false;
  out->output_reported=extra.reported;
  out->output=extra.input;
  out->reasoning_reported=extra.cache_reported;
  out->reasoning_base=extra.cache_input;
  out->reasoning=extra.cached;
  out->valid=true;
  return true;
}

void linux_prompt_usage_frame(const char *text) {
  if (!strncmp(text,"performance-v1\t",15)) {
    unsigned serial;
    int end = 0;
    char model[64], backend[8], first[21], prompt[16], generation[16];
    if (sscanf(text+15,"%u\t%63[A-Za-z0-9._-]\t%7[a-z-]\t%20[0-9-]\t%15[0-9.-]\t%15[0-9.-]%n",
               &serial,model,backend,first,prompt,generation,&end) != 6 ||
        !end || text[15+end] || !serial || serial != conversation_context.serial ||
        !conversation_context.valid ||
        (strcmp(backend,"-") && strcmp(backend,"cpu") && strcmp(backend,"vulkan") && strcmp(backend,"cuda")))
      return;
    strcpy(inference_usage.model,model);
    strcpy(inference_usage.backend,backend);
    strcpy(inference_usage.first,first);
    strcpy(inference_usage.prompt,prompt);
    strcpy(inference_usage.generation,generation);
    inference_usage.valid = true;
    desktop_invalidate();
    return;
  }
  if (!strncmp(text,"compact-v1\t",11)) {
    unsigned long values[4];
    text += 11;
    for (int i=0; i<4; ++i) {
      if (*text<'0' || *text>'9') return;
      char *end;
      errno=0;
      values[i]=strtoul(text,&end,10);
      if (errno==ERANGE || *end!=(i==3 ? 0 : '\t')) return;
      text=end+1;
    }
    if (!values[0] || values[0]!=conversation_context.serial || !conversation_context.valid ||
        values[1]>1 || values[3]>1 || (!values[3] && values[2]) ||
        values[2]>conversation_context.history-conversation_context.retained) return;
    conversation_context.summarized=values[2];
    conversation_context.auto_context=values[1];
    conversation_context.has_summary=values[3];
    desktop_invalidate();
    return;
  }
  if (!strncmp(text,"recall-v1\t",10)) {
    unsigned serial, count;
    int end = 0;
    if (sscanf(text+10,"%u\t%u%n",&serial,&count,&end) == 2 && end && !text[10+end] &&
        serial && serial == conversation_context.serial && conversation_context.valid &&
        count > 0 && count <= 2 && count <= conversation_context.history-conversation_context.retained) {
      conversation_context.recalled = count;
      desktop_invalidate();
    }
    return;
  }
  bool total = strncmp(text,"total-",6) == 0;
  if (total) text += 6;
  bool output = !strncmp(text,"output-",7);
  if (output) text += 7;
  unsigned serial;
  int used = 0;
  if (sscanf(text,"v1\t%u%n",&serial,&used)!=1 || text[used]!='\t' ||
      !serial || serial!=conversation_context.serial) return;
  struct PromptUsage *target=total ? &total_usage : &latest_usage;
  if (output) {
    if (!linux_prompt_output_read(text+used+1,target)) return;
  } else {
    if (!linux_prompt_usage_read(text+used+1,target)) return;
    if (!total && !target->reported) target->valid=false;
  }
  desktop_invalidate();
}

static struct ControlRect usage_refresh_button(int w) {
  return (struct ControlRect){w-57,167,34,27};
}

static void usage_value(int y,int right,unsigned title,const char *value) {
  int number = right-text_width(value);
  label(22,y,tr(title),DIM,1,number-8);
  label(number,y,value,INK,1,right);
}

static struct ControlRect usage_tab(int w,enum UsageTab tab) {
  int width = (w-40)/USAGE_TAB_COUNT;
  return (struct ControlRect){16+(width+4)*tab,302,width,26};
}

static void draw_inference_usage(int right) {
  if (!inference_usage.valid) {
    label(22,337,tr(T_inference_usage_unavailable),DIM,1,right);
    return;
  }
  const char *const fields[] = {inference_usage.first,inference_usage.prompt,inference_usage.generation};
  const unsigned labels[] = {T_inference_usage_first,T_inference_usage_prompt,T_inference_usage_generation};
  char value[36];
  for (int i=0;i<3;++i) {
    if (!strcmp(fields[i],"-")) snprintf(value,sizeof value,"—");
    else snprintf(value,sizeof value,"%s %s",fields[i],i == 0 ? "ms" : "token/s");
    usage_value(330+i*21,right,labels[i],value);
  }
  const char *backend = !strcmp(inference_usage.backend,"cpu") ? "CPU" :
                        !strcmp(inference_usage.backend,"vulkan") ? "Vulkan" :
                        !strcmp(inference_usage.backend,"cuda") ? "CUDA" : "";
  char caption[84];
  snprintf(caption,sizeof caption,"%s%s%s",inference_usage.model,*backend ? " · " : "",backend);
  label(22,391,caption,DIM,1,right);
}

static void draw_prompt_usage(int w) {
  int right = w-24;
  control_card(10,298,w-20,112);
  const unsigned titles[] = {T_prompt_usage_latest,T_prompt_usage_total,T_inference_usage_tab};
  for (enum UsageTab i=USAGE_LATEST;i<USAGE_TAB_COUNT;++i) {
    struct ControlRect tab = usage_tab(w,i);
    bool selected = usage_selected == i;
    control_row(tab.x,tab.y,tab.w,tab.h,selected);
    row_label(tab.x,tab.y,tab.w,tab.h,tr(titles[i]),INK,1,true);
  }
  if (usage_selected == USAGE_INFERENCE) {
    draw_inference_usage(right);
  } else {
    bool total = usage_selected == USAGE_TOTAL;
    linux_prompt_usage_rows(total ? &total_usage : &latest_usage,331,right,total ? T_prompt_usage_no_total : T_prompt_usage_unavailable);
  }
}

void linux_prompt_usage_rows(const struct PromptUsage *reading,int y,int right,unsigned unavailable) {
  if (!reading->valid) {
    label(22,y+5,tr(unavailable),DIM,1,right);
    return;
  }
  char value[88];
  bool output=reading->output_reported!=0;
  if (output) {
    if (reading->reported)
      snprintf(value,sizeof value,"%llu  (%u/%u)",reading->input,reading->reported,reading->rounds);
    else snprintf(value,sizeof value,"—");
    usage_value(y,right,T_prompt_usage_input,value);
    snprintf(value,sizeof value,"%llu  (%u/%u)",reading->output,reading->output_reported,reading->rounds);
    usage_value(y+19,right,T_prompt_usage_output,value);
    if (reading->reasoning_reported)
      snprintf(value,sizeof value,"%llu / %llu  (%u/%u)",reading->reasoning,reading->reasoning_base,
               reading->reasoning_reported,reading->rounds);
    else snprintf(value,sizeof value,"—");
    usage_value(y+38,right,T_prompt_usage_reasoning,value);
  } else {
    snprintf(value,sizeof value,"%u / %u",reading->reported,reading->rounds);
    usage_value(y,right,T_prompt_usage_rounds,value);
    if (reading->reported) snprintf(value,sizeof value,"%llu",reading->input);
    else snprintf(value,sizeof value,"—");
    usage_value(y+23,right,T_prompt_usage_input,value);
  }
  if (reading->cache_reported && reading->cache_input) {
    double percent = 100.0*(double)reading->cached/(double)reading->cache_input;
    snprintf(value,sizeof value,"%llu / %llu (%.1f%%)",reading->cached,reading->cache_input,percent);
  } else if (reading->cache_reported) snprintf(value,sizeof value,"%llu / 0",reading->cached);
  else snprintf(value,sizeof value,"—");
  usage_value(y+(output ? 57 : 46),right,T_prompt_usage_cache,value);
}

static void draw_usage(int w) {
  int right = w-24;
  control_card(10,9,w-20,54);
  label(22,17,tr(T_usage_current_model),DIM,1,right);
  label(22,38,*usage_model ? usage_model : tr(T_provider_unset),INK,1,right);
  control_card(10,71,w-20,83);
  const unsigned labels[] = {T_thread_total,T_agent_total,T_tool_total};
  for (int i=0; i<3; ++i) {
    char number[24] = "—";
    if (has_usage) snprintf(number,sizeof number,"%lu",usage[i]);
    int y = 81+i*23;
    label(22,y,tr(labels[i]),DIM,1,right-90);
    label(right-text_width(number),y,number,INK,1,right);
  }
  draw_prompt_usage(w);
  control_card(10,162,w-20,128);
  struct ControlRect refresh = usage_refresh_button(w);
  label(22,173,tr(T_context_title),INK,1,refresh.x-27);
  control_icon_action(refresh,IC_RELOAD,T_hardware_refresh,false);
  if (conversation_context.deadline) {
    linux_activity(refresh.x-25,172,ACCENT);
    label(22,201,tr(T_monitor_loading),DIM,1,right);
    return;
  }
  if (!conversation_context.valid) {
    label(22,201,tr(T_context_unavailable),DIM,1,right);
    return;
  }
  char value[72];
  snprintf(value,sizeof value,"%lu / %lu",conversation_context.retained,conversation_context.history);
  int number = right-text_width(value);
  label(22,198,tr(T_context_history),DIM,1,number-8);
  label(number,198,value,INK,1,right);
  snprintf(value,sizeof value,"%.1f / %.1f",conversation_context.bytes/1024.,conversation_context.budget/1024.);
  number = right-text_width(value);
  label(22,220,tr(T_context_bytes),DIM,1,number-8);
  label(number,220,value,INK,1,right);
  int track = w-46;
  int used = conversation_context.bytes >= conversation_context.budget ? track :
    (int)((double)track*conversation_context.bytes/conversation_context.budget);
  rounded(22,241,track,6,3,LINE);
  if (used > 0) rounded(22,241,used,6,3,ACCENT);
  int status_right = right;
  if (conversation_context.auto_context) {
    const char *caption=tr(T_context_auto_active);
    int left=right-text_width(caption);
    label(left,251,caption,ACCENT,1,right);
    status_right=left-6;
  }
  label(22,251,tr(conversation_context.draft ? T_context_draft : T_context_saved),DIM,1,status_right);
  int recall_left=22;
  if (conversation_context.has_summary) {
    if (conversation_context.summarized)
      snprintf(value,sizeof value,"%s %lu",tr(T_context_summarized),conversation_context.summarized);
    else snprintf(value,sizeof value,"%s",tr(T_context_not_included));
    label(22,271,value,DIM,1,conversation_context.recalled ? w/2-4 : right);
    recall_left=w/2+4;
  }
  if (conversation_context.recalled) {
    snprintf(value,sizeof value,"%u",conversation_context.recalled);
    int x=right-text_width(value);
    label(recall_left,271,tr(T_context_recalled),DIM,1,x-8);
    label(x,271,value,INK,1,right);
  } else if (!conversation_context.has_summary && conversation_context.retained < conversation_context.history)
    label(22,271,tr(T_context_older),DIM,1,right);
}

void linux_wifi_open(void) {
  wifi_saved_close();
  network_lookup_close();
  net_page = NET_OVERVIEW;
  network_focus = -1;
  wifi_setup = first_wifi;
  wifi_reveal=false; wifi_automatic=true; lookup_from_setup=false; lookup_origin=ORIGIN_OVERVIEW;
  refresh_network(!wifi_setup);
  notice[0] = 0;
  wifi_focus = wifi_setup ? WIFI_SSID : WIFI_MODE;
  wifi_nearby_reset();
  window_open(WIN_WIFI);
}
static const char *letters[] = {"1234567890", "qwertyuiop", "asdfghjkl",
                                "zxcvbnm"};
static const char *marks[] = {"!@#$%^&*()", "-_=+[]{}<>", ";:'\"/\\|`~",
                              ",.? "};

static bool zhuyin_layout(void) { return !screen_guard_active() && desktop_zhuyin_keyboard(); }
static const char *row(int i) {
  static const char *const zhuyin[] = {"1234567890-", "qwertyuiop", "asdfghjkl;", "zxcvbnm,./"};
  return symbols ? marks[i] : zhuyin_layout() ? zhuyin[i] : letters[i];
}
static bool inside(int x, int y, int left, int top, int w, int h) {
  return x >= left && x < left + w && y >= top && y < top + h;
}
static int bound(int value, int low, int high) {
  return value < low ? low : value > high ? high : value;
}
static struct { int dx,dy,grab_x,grab_y; bool dragging; } keyboard_position;
static struct ControlRect keyboard_frame(int w,int h) {
  int width=w<480 ? w-8 : w*82/100;
  if (width>1080) width=1080;
  int height=KEYBOARD_HEIGHT+KEYBOARD_BAR_HEIGHT;
  int room_x=w-width, room_y=h>height ? h-height : 0;
  return (struct ControlRect){bound(room_x/2+keyboard_position.dx,0,room_x),
                              bound(room_y/2+keyboard_position.dy,0,room_y),width,height};
}
bool keyboard_covers(int x,int y,int w,int h) {
  return keyboard_shown && control_contains(keyboard_frame(w,h),x,y);
}
int keyboard_content_height_for(int x,int y,int w,int h) {
  if (!keyboard_shown) return h;
  struct ControlRect f=keyboard_frame(windows_width(),windows_height());
  if (x+w<=f.x || x>=f.x+f.w || y+h<=f.y || y+h>f.y+f.h) return h;
  return bound(f.y-y,0,h);
}
void keyboard_drag_cancel(void) { keyboard_position.dragging=false; }
bool keyboard_drag_pointer(int x,int y,bool down,bool start,int w,int h) {
  if (!keyboard_shown || screen_guard_active() || windows_switcher_active() ||
      shell_menu_active() || linux_context_menu_active() || windows_adjusting()) {
    keyboard_drag_cancel();
    return false;
  }
  struct ControlRect f=keyboard_frame(w,h);
  if (!keyboard_position.dragging) {
    if (!start || !inside(x,y,f.x+4,f.y,27,KEYBOARD_BAR_HEIGHT)) return false;
    keyboard_position.grab_x=x-f.x;
    keyboard_position.grab_y=y-f.y;
    keyboard_position.dragging=true;
    keyboard_popup=KEYBOARD_CLOSED;
  }
  int room_x=w-f.w, room_y=h>f.h ? h-f.h : 0;
  keyboard_position.dx=bound(x-keyboard_position.grab_x,0,room_x)-room_x/2;
  keyboard_position.dy=bound(y-keyboard_position.grab_y,0,room_y)-room_y/2;
  keyboard_position.dragging=down;
  desktop_invalidate();
  return true;
}
static bool config_save(void) {
  size_t a = strlen(ssid), b = strlen(pass);
  if (!a) {
    snprintf(notice, sizeof notice, "%s", tr(T_wifi_pick));
    return false;
  }
  if ((b && b < 8) ||
      (b == 64 && strspn(pass, "0123456789abcdefABCDEF") != 64)) {
    snprintf(notice, sizeof notice, "%s", tr(T_wifi_length));
    return false;
  }
  snprintf(notice, sizeof notice, "%s", tr(T_wifi_save_failed));
  char tmp[] = "/run/agenticos-wifi/request.XXXXXX";
  int fd = mkstemp(tmp);
  if (fd < 0)
    return false;
  FILE *f = fdopen(fd, "w");
  if (!f) {
    close(fd);
    unlink(tmp);
    return false;
  }
  bool ok = fprintf(f, "%s\n%s\n%s", ssid, pass,wifi_automatic ? "" : "0\n") > 0 && !fflush(f) && !fsync(fd);
  if (fclose(f))
    ok = false;
  if (!ok || link(tmp, "/run/agenticos-wifi/request")) {
    unlink(tmp);
    return false;
  }
  unlink(tmp);
  explicit_bzero(pass,sizeof pass);
  return true;
}
static void character(char c) {
  if (windows_desktop_showing()) return;
  input_caret_reset();
  if (window_focus() == WIN_SETTINGS && shell_settings_port_editor()) { shell_settings_port_character(c); return; }
  if (window_focus()==WIN_CALCULATOR) { calculator_character(c); return; }
  if (window_focus()==WIN_VAULT) { vault_view_character(c); return; }
  if (window_focus()==WIN_INSTALL) { install_view_character(c); return; }
  if (window_focus()==WIN_PROVIDER) { provider_character(c); return; }
  if (window_focus()==WIN_YOURDESK_HOST) { yourdesk_host_character(c); return; }
  struct RemoteViewer *remote=remote_viewer(window_focus());
  if (remote && remote_viewer_editing(remote)) { remote_viewer_character(remote,c); return; }
  if (window_focus() == WIN_BLUETOOTH) { bluetooth_character(c); return; }
  if(window_focus()==WIN_MONITOR && monitor_editing()){monitor_character(c);return;}
  if (window_focus() == WIN_WIFI) {
    if (!wifi_setup && net_page==NET_FIREWALL) { firewall_view_character(c); return; }
    if (!wifi_setup || !wifi_editing()) return;
    bool password = wifi_focus == WIFI_PASSWORD;
    char *s = password ? pass : ssid;
    size_t n = strlen(s), cap = password ? sizeof pass : sizeof ssid;
    if (c == '\b') {
      if (n)
        erase_char(s);
    } else if (n + 1 < cap && c >= 32 && c < 127) {
      s[n] = c;
      s[n + 1] = 0;
    }
    if (!password && strlen(ssid)!=n) explicit_bzero(pass,sizeof pass);
  } else {
    static const char plain[] = "\0\0331234567890-=\b\tqwertyuiop[]"
                                "\n\0asdfghjkl;'\x60\0\\zxcvbnm,./\0*\0 ";
    static const char upper[] = "\0\033!@#$%^&*()_+\b\tQWERTYUIOP{}"
                                "\n\0ASDFGHJKL:\"~\0|ZXCVBNM<>?\0*\0 ";
    for (size_t i = 1; i < sizeof plain - 1; i++) {
      if (plain[i] == c) {
        on_key(i, true);
        on_key(i, false);
        break;
      }
      if (upper[i] == c) {
        on_key(KEY_LEFT_SHIFT, true);
        on_key(i, true);
        on_key(i, false);
        on_key(KEY_LEFT_SHIFT, false);
        break;
      }
    }
  }
}
static void remember_setup(void) {
  FILE *f = fopen("/etc/agenticos/wifi-onboarded", "w");
  if (f)
    fclose(f);
}
void keyboard_hide(void) {
  keyboard_drag_cancel();
  keyboard_shown = false;
  touch_ctrl = shifted = symbols = false;
  keyboard_popup=KEYBOARD_CLOSED;
}
static int keyboard_content_height(enum WinId id,int height) {
  if (!keyboard_shown) return height;
  const struct Window *w = window_get(id);
  return keyboard_content_height_for(w->x+2,w->y+36,w->w-4,height);
}
static int plan_visible_height(int height) {
  return plan_question_open() ? keyboard_content_height(WIN_PLANS,height) : height;
}
static void join_wifi(void) {
  if (submitted_at || !config_save())
    return;
  submitted_at = hal.millis();
  snprintf(notice, sizeof notice, "%s", tr(T_wifi_connecting_notice));
  wifi_focus = WIFI_CONNECT;
  keyboard_hide();
}
static void keyboard_accept(void) {
  if (windows_desktop_showing()) { keyboard_hide(); return; }
  enum WinId focus = window_focus();
  if (desktop_input_composing() && (desktop_clipboard_editor() ||
      (focus==WIN_TEXT_EDITOR && text_editor_editing())) && desktop_commit_input()) return;
  if (focus == WIN_SETTINGS && shell_settings_port_editor()) {
    shell_settings_key(KEY_ENTER,true,false);
    if (shell_settings_port_editor()) return;
  } else if (focus == WIN_CALCULATOR) {
    calculator_submit();
  } else if (focus == WIN_CHARACTERS) {
    const struct Window *w = window_get(focus);
    character_view_key(KEY_ENTER,true,false,w->w-4,keyboard_content_height(focus,w->h-40));
  } else if (focus == WIN_QUICK_LAUNCH || focus == WIN_CLIPBOARD_HISTORY) {
    if (!desktop_commit_input()) {
      const struct Window *w = window_get(focus);
      int h = keyboard_content_height(focus,w->h-40);
      if (focus == WIN_QUICK_LAUNCH) quick_launch_key(KEY_ENTER,true,false,h);
      else clipboard_view_key(KEY_ENTER,true,false,h);
    }
  } else if (focus == WIN_DESKTOP_NAME) {
    shell_desktop_name_finish(true);
    return;
  } else if (focus == WIN_THREAD_OPTIONS && thread_options_editor()) {
    if (desktop_commit_input()) return;
    thread_options_accept();
  } else if (focus == WIN_FOLLOWUPS && desktop_followup_editor()) {
    desktop_followup_key(KEY_ENTER,true,false,false);
    return;
  } else if (focus == WIN_INSTALL && install_view_editing()) {
    install_view_accept();
    if (install_view_editing()) return;
  } else if (focus == WIN_PROVIDER) {
    provider_end_edit();
  } else if (focus == WIN_BLUETOOTH && bluetooth_editing()) {
    if (!bluetooth_submit()) return;
  } else if (focus == WIN_FILES && files_editor()) {
    files_accept();
    if (files_editor()) return;
  } else if (focus == WIN_VIDEO && video_view_editor()) {
    if (desktop_commit_input()) return;
    video_view_end_edit();
  } else if (focus == WIN_MEDIA && media_view_editor()) {
    if (!media_view_submit()) return;
  } else if (focus==WIN_YOURDESK_HOST) {
    yourdesk_host_key(KEY_ENTER,true,false);
  } else if (remote_viewer(focus) && remote_viewer_editing(remote_viewer(focus))) {
    if (!remote_viewer_accept(remote_viewer(focus))) return;
  } else if (focus == WIN_FILE_PICKER && file_picker_editor()) {
    file_picker_submit();
    if (file_picker_editor()) return;
  } else if (focus == WIN_MONITOR && monitor_search_editor()) {
    if (desktop_commit_input()) return;
    monitor_accept_search();
  } else if (focus == WIN_GIT_STATUS && git_view_editor()) {
    git_view_submit();
    if (git_view_editor()) return;
  } else if (focus == WIN_HARDWARE && hardware_search_editor()) {
    if (desktop_commit_input()) return;
    hardware_accept_search();
  } else if (focus == WIN_TOOL_LOG && tool_log_editor()) {
    tool_log_end_search();
  } else if (focus == WIN_APPS && app_search_editor()) {
    if (desktop_commit_input()) return;
    app_search_finish();
  } else if (focus == WIN_MONITOR && monitor_editing()) {
    if (monitor_next()) return;
  } else if (focus == WIN_WIFI && net_page == NET_LOOKUP) {
    if (!network_lookup_accept()) return;
  } else if (focus == WIN_WIFI && net_page == NET_FIREWALL && firewall_view_editor()) {
    const struct Window *w = window_get(focus);
    firewall_view_key(KEY_ENTER,false,w->h-40);
    if (firewall_view_editor()) return;
  } else if (focus == WIN_WIFI && wifi_setup && wifi_editing()) {
    if (wifi_focus == WIFI_PASSWORD)
      join_wifi();
    else {
      wifi_focus = WIFI_PASSWORD;
      touch_ctrl = shifted = symbols = false;
    }
    desktop_invalidate();
    return;
  } else if (focus == WIN_TERMINAL) {
    if (terminal_rename_editor()) {
      if (!terminal_rename_accept()) return;
    } else if (terminal_find_editor()) {
      if (desktop_commit_input()) return;
      terminal_find_move(-1);
    } else terminal_bytes(false, "\r");
  } else if (focus == WIN_TEXT_EDITOR) {
    text_editor_key(KEY_ENTER,true,false,false);
    return;
  } else if (focus == WIN_VAULT && vault_view_editing()) {
    vault_view_key(KEY_ENTER,true,false);
  } else if (focus == WIN_MEMORY) {
    if (memory_view_search_accept()) {
      if (memory_view_editor()) return;
    } else desktop_commit_input();
  } else if (focus == WIN_BROWSER) {
    browser_enter();
  } else if (focus == WIN_PLANS && plan_editor()) {
    if (!desktop_commit_input()) plan_submit();
  } else if (focus == WIN_REPLY_QUESTION && reply_question_editor()) {
    if (!desktop_commit_input()) reply_question_submit();
  } else {
    desktop_commit_input();
  }
  keyboard_hide();
}
static void field(int x, int y, int w, int h, const char *txt, bool focus) {
  bool focused = focus && window_focus() == WIN_WIFI;
  control_field(x - 1, y - 1, w + 2, h + 2, focused);
  input_draw_line(x + 8, y + (h - 16) / 2, x + w - 6, txt, NULL, focused);
}
static void status_line(char *s, size_t cap) {
  FILE *f = fopen("/run/agenticos-wifi/status", "r");
  if (f) {
    if (fgets(s, (int)cap, f))
      s[strcspn(s, "\r\n")] = 0;
    fclose(f);
  }
}
static void prepare_search_panel(void) {
  keyboard_hide();
  desktop_commit_input();
  context.open = false;
  shell_menu_close();
}
static enum KeyboardPage keyboard_page;
static bool keyboard_tabs_focused;
static void keyboard_select_page(enum KeyboardPage page) {
  if (window_focus() == WIN_INPUT && keyboard_page == KEYBOARD_SHORTCUTS) desktop_commit_input();
  if (page != KEYBOARD_SHORTCUTS) keyboard_hide();
  keyboard_page = page;
  keyboard_tabs_focused = false;
  switch (page) {
  case KEYBOARD_INPUT: option_focus.panel = WIN_NONE; break;
  case KEYBOARD_REPEAT: key_repeat_panel_open(); break;
  case KEYBOARD_SLOW: keyboard_filter_panel_open(KEY_FILTER_SLOW); break;
  case KEYBOARD_BOUNCE: keyboard_filter_panel_open(KEY_FILTER_BOUNCE); break;
  case KEYBOARD_STICKY: sticky_keys_panel_open(); break;
  default: break;
  }
  input_caret_reset();
  desktop_invalidate();
}
bool linux_open_keyboard(enum KeyboardPage page) {
  if (window_get(WIN_INSTALL)->open || window_get(WIN_FILE_PICKER)->open) return false;
  prepare_search_panel();
  if (!window_get(WIN_INPUT)->open) shortcut_settings_open();
  keyboard_select_page(page);
  window_open(WIN_INPUT);
  return true;
}
char *linux_keyboard_editor(void) {
  return keyboard_page == KEYBOARD_SHORTCUTS && !keyboard_tabs_focused ? shortcut_settings_editor() : NULL;
}
void linux_open_conversation_search(void) {
  prepare_search_panel();
  quick_launch_open_conversations(false);
}
void linux_open_pending_reply_search(void) {
  prepare_search_panel();
  quick_launch_open_conversations(true);
}
void linux_open_settings_search(void) {
  prepare_search_panel();
  quick_launch_open_settings();
}
bool linux_open_shortcuts(void) {
  return linux_open_keyboard(KEYBOARD_SHORTCUTS);
}
bool linux_open_recent_files(void) {
  if (window_get(WIN_INSTALL)->open || window_get(WIN_FILE_PICKER)->open) return false;
  prepare_search_panel();
  quick_launch_open_recents();
  return true;
}
bool linux_host_provider_settings;
void linux_open_panel(enum WinId id) {
  if (id == WIN_PROVIDER && linux_host_provider_settings) {
    if (!install_view_active() && !screen_guard_active()) send_frame('H', "provider-settings");
    return;
  }
  if (id == WIN_VOLUME) id = WIN_AUDIO_DEVICES;
  if (id==WIN_ABOUT && !window_get(id)->open) shell_about_open();
  if (id == WIN_INPUT) { linux_open_keyboard(KEYBOARD_INPUT); return; }
  if (id == WIN_PRINT) { keyboard_hide(); print_view_open(); return; }
  if (id == WIN_COLOR_METER) { color_meter_open(); return; }
  if (id == WIN_CHARACTERS) {
    prepare_search_panel();
    character_view_open();
    return;
  }
  if (id == WIN_QUICK_LAUNCH || id == WIN_CLIPBOARD_HISTORY) {
    prepare_search_panel();
    if (id == WIN_QUICK_LAUNCH) quick_launch_open();
    else window_open(id);
    return;
  }
  keyboard_hide();
  if (id == WIN_ACCOUNT) {
    local_accounts_focused = false;
    screen_local_account(local_account,sizeof local_account,&local_administrator);
  }
  if (id == WIN_WIFI) {
    linux_wifi_open();
    return;
  }
  if (id == WIN_TEXT_EDITOR) { text_editor_show(); return; }
  if (id == WIN_MEMORY) { memory_view_open(); return; }
  if (id == WIN_POWER_ACTIONS) power_panel_open();
  if (id == WIN_POWER_PROFILE && !window_get(id)->open) power_profile_open();
  if (id == WIN_AUDIO_DEVICES && !window_get(id)->open) audio_devices_open();
  if (id == WIN_MOUSE && !window_get(id)->open) mouse_settings_panel_open();
  if (id == WIN_TOUCHPAD && !window_get(id)->open) touchpad_settings_panel_open();
  if (id == WIN_MOUSE_KEYS && !window_get(id)->open) mouse_keys_panel_open();
  if (id == WIN_STARTUP_APPS && !window_get(id)->open) startup_apps_panel_open();
  window_prepare_panel(id);
  if (id == WIN_PROVIDER && !window_get(id)->open) {
    if (install_view_active()) return;
    if (!access(LOCAL_AI_OFFER,F_OK) && access("/etc/agenticos/provider.json",R_OK)) provider_first_use();
    else provider_open(false);
  }
  if (id == WIN_NOTIFICATIONS && !window_get(id)->open) notification_view_open();
  if (id == WIN_OTA) ota_view_open();
  if (id == WIN_BLUETOOTH) bluetooth_open();
  if (id==WIN_VAULT) vault_view_open(NULL);
  if (id==WIN_BROWSER) browser_open();
  if (id==WIN_PLANS) plan_view_open();
  if (id == WIN_APPS)
    app_catalog();
  if (id == WIN_USAGE) {
    usage_request(desktop_conversation_draft());
  }
  if (id == WIN_VOLUME || id == WIN_AUDIO_DEVICES) {
    linux_volume_refresh_route();
    display_volume = linux_volume();
    if (id == WIN_VOLUME && !window_get(id)->open)
      volume_focus = display_volume >= 0 ? VOLUME_SLIDER : VOLUME_DEVICES;
  }
  if (id == WIN_DISPLAY) {
    display_brightness = linux_brightness();
    if (!window_get(id)->open) {
      display_page = DISPLAY_MAIN;
      display_scroll = 0;
      display_focus = display_brightness >= 0 ? DISPLAY_BRIGHTNESS : DISPLAY_IDLE;
    }
  }
  if (option_focus.panel == id && !window_get(id)->open) option_focus.panel = WIN_NONE;
  window_open(id);
}
static bool option_panel(enum WinId id) {
  return id == WIN_LANGUAGE || id == WIN_VOICE;
}
static unsigned option_count(enum WinId id) {
  return id == WIN_INPUT ? desktop_input_count() : UI_LANGUAGE_COUNT + 1;
}
static unsigned selected_option(enum WinId id) {
  return id == WIN_INPUT   ? desktop_input_option()
         : id == WIN_VOICE ? (desktop_voice_follows_system() ? 0 : desktop_voice_locale() + 1)
                           : desktop_locale();
}
enum { OPTION_TOP = 8, OPTION_ROW = 44, VOICE_OPTION_TOP = 100, TRACK_INSET = 26, RATE_Y = 48 };
static int option_top(enum WinId id) { return id == WIN_VOICE ? VOICE_OPTION_TOP : OPTION_TOP; }
static int option_row_height(enum WinId id,int height) {
  return bound((height-option_top(id)-3)/(int)option_count(id),28,OPTION_ROW);
}
static unsigned focused_option(enum WinId id) {
  unsigned count = option_count(id);
  if (option_focus.panel == id && option_focus.row < count+(id == WIN_VOICE))
    return option_focus.row;
  return id == WIN_VOICE ? count : selected_option(id);
}
static void draw_track(int w, int y, int fill) {
  int span = w - 2 * TRACK_INSET;
  int knob = TRACK_INSET + fill;
  rounded(TRACK_INSET, y - 3, span, 6, 3, LINE);
  if (fill > 0) rounded(TRACK_INSET, y - 3, fill, 6, 3, ACCENT);
  rounded(knob - 11, y - 10, 22, 22, 11, 0xb4bdc8);
  rounded(knob - 10, y - 10, 20, 20, 10, PAPER);
}
static void drag_speech_to(int x, int w) {
  int span = w - 2 * TRACK_INSET;
  speech_offset = bound(x - TRACK_INSET, 0, span);
  speech_rate = 50 + 5 * ((speech_offset * 20 + span / 2) / span);
}
static void save_speech_rate(void) {
  char value[8];
  snprintf(value, sizeof value, "%d", speech_rate);
  send_frame('>', value);
}
void linux_vault_frame(const char *text) {
  if (screen_guard_active() || !*text) return;
  keyboard_hide();
  vault_view_open(text);
  window_open(WIN_VAULT);
}
void linux_speech_rate_frame(const char *text) {
  int rate = atoi(text);
  if (rate >= 50 && rate <= 150 && speech_offset < 0) speech_rate = rate;
}
size_t linux_language_settings_line(char *reply,size_t capacity) {
  unsigned input = desktop_input_option();
  int written = snprintf(reply,capacity,"v1\t%s\t%s\t%s\t%s\t%d\t%d\n",
                         desktop_locale_tag(desktop_locale()),desktop_input_id(input),
                         desktop_input_name(input),desktop_locale_tag(desktop_voice_locale()),
                         desktop_voice_follows_system(),speech_rate);
  return written > 0 && (size_t)written < capacity ? (size_t)written : 0;
}
static void option_content(enum WinId id,int w,int h) {
  int top = option_top(id), row = option_row_height(id,h);
  unsigned count = option_count(id), focus = focused_option(id);
  bool active = window_focus() == id && (id != WIN_INPUT || !keyboard_tabs_focused);
  if (id == WIN_VOICE) {
    control_card(4, 3, w - 8, 62);
    control_card(4,70,w-8,top-70+(int)count*row+3);
    char value[16];
    snprintf(value, sizeof value, "%d.%02d×", speech_rate / 100, speech_rate % 100);
    label(16, 12, tr(T_speech_rate), INK, 1, w - 80);
    label(w - 70, 12, value, DIM, 1, w - 10);
    int fill = speech_offset >= 0 ? speech_offset : (w - 2 * TRACK_INSET) * (speech_rate - 50) / 100;
    if (active && focus == count) control_field(12,RATE_Y-15,w-24,30,true);
    draw_track(w, RATE_Y, fill);
    label(16, 75, tr(T_voice_language), DIM, 1, w - 12);
  }
  unsigned chosen = selected_option(id);
  for (unsigned i = 0; i < count; ++i) {
    int y = top+(int)i*row, center = y+(row-4)/2;
    if (active && focus == i) rounded(8,y-2,w-16,row,CONTROL_RADIUS+2,ACCENT);
    control_row(10,y,w-20,row-4,i == chosen);
    if (id == WIN_LANGUAGE && i == UI_LANGUAGE_COUNT) {
      linux_icon(IC_KEYBOARD,22,center-11,22,INK,0);
      linux_icon(IC_PATH_FORWARD,w-41,center-9,19,DIM,0);
      const char *title = tr(T_input_method);
      int detail = 54+text_width(title)+12;
      label(54,center-7,title,INK,1,w-50);
      if (detail < w-50)
        control_ellipsis((struct ControlRect){detail,y,w-50-detail,row-4},
                         desktop_input_name(desktop_input_option()),DIM,13);
      continue;
    }
    const char *name = id == WIN_INPUT ? desktop_input_name(i)
                       : id == WIN_VOICE && i == 0
                       ? tr(T_follow_system) : desktop_locale_name(i - (id == WIN_VOICE));
    int text_x = 22;
    if (id == WIN_LANGUAGE) {
      linux_icon(linux_locale_icon(i),22,center-11,22,INK,0);
      text_x += 32;
    }
    label(text_x,center-7,name,INK,1,w-50);
    if (i == chosen)
      linux_icon(IC_CHECK,w-41,center-9,19,ACCENT,0);
  }
}
static void option_activate(enum WinId id,unsigned index) {
  if (id != WIN_INPUT) window_close(id);
  if (id == WIN_LANGUAGE && index == UI_LANGUAGE_COUNT)
    linux_open_panel(WIN_INPUT);
  else if (id == WIN_LANGUAGE)
    desktop_set_language(index);
  else if (id == WIN_VOICE)
    desktop_set_voice(index ? index - 1 : UI_LANGUAGE_COUNT);
  else if (index < desktop_input_count()) desktop_select_input(index);
  if (id == WIN_INPUT) {
    option_focus = (struct OptionFocus){id,index};
    desktop_invalidate();
  }
}
static void option_hit(enum WinId id,int x,int y,int w,int h) {
  if (id == WIN_VOICE && inside(x,y,12,RATE_Y-22,w-24,44)) {
    option_focus = (struct OptionFocus){id,option_count(id)};
    drag_speech_to(x,w);
    return;
  }
  int row = option_row_height(id,h), offset = y-option_top(id);
  if (x < 10 || x >= w-10 || offset < 0 || offset%row >= row-4) return;
  unsigned index = (unsigned)offset/(unsigned)row;
  if (index < option_count(id)) option_activate(id,index);
}

static bool option_key(enum WinId id,unsigned key,bool down,bool reverse) {
  unsigned count = option_count(id), focus = focused_option(id);
  bool voice = id == WIN_VOICE, rate = focus == count;
  switch (key) {
  case KEY_ESCAPE:
    if (down) window_close(id);
    return true;
  case KEY_ENTER: case KEY_KP_ENTER: case KEY_SPACE:
    if (down && !rate) option_activate(id,focus);
    return true;
  case KEY_TAB: {
    unsigned controls = count+voice;
    focus = (focus+(reverse ? controls-1 : 1))%controls;
    break;
  }
  case KEY_UP:
    if (!rate && (focus || voice)) focus = focus ? focus-1 : count;
    break;
  case KEY_DOWN:
    if (rate) focus = 0;
    else if (focus+1 < count) ++focus;
    break;
  case KEY_HOME: case KEY_END: case KEY_LEFT: case KEY_RIGHT:
    if (rate) {
      int target = key == KEY_HOME ? 50 : key == KEY_END ? 150 :
                   bound(speech_rate+(key == KEY_RIGHT ? 5 : -5),50,150);
      if (down && speech_rate != target) {
        speech_rate = target;
        save_speech_rate();
        desktop_invalidate();
      }
      return true;
    }
    if (key == KEY_HOME || key == KEY_END) focus = key == KEY_HOME ? 0 : count-1;
    break;
  default: return false;
  }
  if (down) {
    option_focus = (struct OptionFocus){id,focus};
    desktop_invalidate();
  }
  return true;
}

enum { KEYBOARD_TAB_PAD = 10, KEYBOARD_TAB_GAP = 4, KEYBOARD_TAB_PITCH = 38 };
static const unsigned keyboard_tab_titles[KEYBOARD_PAGE_COUNT] = {
  T_input_method,T_key_repeat_title,T_slow_keys_title,T_bounce_keys_title,T_sticky_keys_title,T_shortcuts_title,
};
static int keyboard_columns(int width) { return width >= 560 ? KEYBOARD_PAGE_COUNT : 3; }
static int keyboard_header(int width) {
  return 14+KEYBOARD_PAGE_COUNT/keyboard_columns(width)*KEYBOARD_TAB_PITCH;
}
static struct ControlRect keyboard_tab(enum KeyboardPage page,int width) {
  int columns = keyboard_columns(width), column = page%columns;
  int span = width-2*KEYBOARD_TAB_PAD+KEYBOARD_TAB_GAP;
  int left = span*column/columns, right = span*(column+1)/columns;
  return (struct ControlRect){KEYBOARD_TAB_PAD+left,6+page/columns*KEYBOARD_TAB_PITCH,
                              right-left-KEYBOARD_TAB_GAP,KEYBOARD_TAB_PITCH-4};
}
static enum KeyboardFilter keyboard_page_filter(void) {
  return keyboard_page == KEYBOARD_SLOW ? KEY_FILTER_SLOW : KEY_FILTER_BOUNCE;
}
static void keyboard_panel_draw(int w,int h) {
  bool focused = window_focus() == WIN_INPUT;
  int header = keyboard_header(w);
  for (enum KeyboardPage i = KEYBOARD_INPUT; i < KEYBOARD_PAGE_COUNT; ++i) {
    struct ControlRect tab = keyboard_tab(i,w);
    if (focused && keyboard_tabs_focused && i == keyboard_page) control_focus_outline(tab);
    control_row(tab.x,tab.y,tab.w,tab.h,i == keyboard_page);
    const char *title = tr(keyboard_tab_titles[i]);
    int pixels = bound(linux_font_pixels(15),8,tab.h-5);
    int measured = text_width_pixels(title,pixels);
    if (measured > tab.w-8) pixels = bound(pixels*(tab.w-8)/measured,8,pixels);
    row_label_pixels(tab.x+4,tab.y,tab.w-8,tab.h,title,i == keyboard_page ? ACCENT : INK,pixels,true);
    control_hint(tab,keyboard_tab_titles[i]);
  }
  rect(12,header-4,w-24,1,LINE);
  if (h <= header) return;
  const struct Window *window = window_get(WIN_INPUT);
  int ox = window->x+2, oy = window->y+36+header;
  linux_viewport(ox,oy,ox,oy,w,h-header);
  focused = focused && !keyboard_tabs_focused;
  switch (keyboard_page) {
  case KEYBOARD_INPUT: option_content(WIN_INPUT,w,h-header); break;
  case KEYBOARD_REPEAT: key_repeat_panel_draw(w,focused); break;
  case KEYBOARD_SLOW: case KEYBOARD_BOUNCE: keyboard_filter_panel_draw(keyboard_page_filter(),w,focused); break;
  case KEYBOARD_STICKY: sticky_keys_panel_draw(w,focused); break;
  case KEYBOARD_SHORTCUTS:
    shortcut_settings_draw(w,keyboard_content_height(WIN_INPUT,h)-header,focused);
    break;
  default: break;
  }
}
static void keyboard_panel_tap(int x,int y,int w,int h) {
  for (enum KeyboardPage i = KEYBOARD_INPUT; i < KEYBOARD_PAGE_COUNT; ++i) {
    if (!control_contains(keyboard_tab(i,w),x,y)) continue;
    if (keyboard_page != i) keyboard_select_page(i);
    else { keyboard_tabs_focused = false; desktop_invalidate(); }
    return;
  }
  int header = keyboard_header(w);
  if (y < header) return;
  y -= header;
  keyboard_tabs_focused = false;
  switch (keyboard_page) {
  case KEYBOARD_INPUT: option_hit(WIN_INPUT,x,y,w,h-header); break;
  case KEYBOARD_REPEAT: key_repeat_panel_tap(x,y,w); break;
  case KEYBOARD_SLOW: case KEYBOARD_BOUNCE: keyboard_filter_panel_tap(keyboard_page_filter(),x,y,w); break;
  case KEYBOARD_STICKY: sticky_keys_panel_tap(x,y,w); break;
  case KEYBOARD_SHORTCUTS: shortcut_settings_tap(x,y,w,keyboard_content_height(WIN_INPUT,h)-header); break;
  default: break;
  }
  desktop_invalidate();
}
static void keyboard_step_page(int step,bool keep_tab_focus) {
  keyboard_select_page((enum KeyboardPage)((keyboard_page+KEYBOARD_PAGE_COUNT+step)%KEYBOARD_PAGE_COUNT));
  keyboard_tabs_focused = keep_tab_focus;
}
static bool keyboard_panel_key(unsigned key,bool shift,bool clipboard_modifiers,int w,int h) {
  if (key == KEY_ESCAPE) {
    window_close(WIN_INPUT);
    return true;
  }
  if (key == KEY_TAB && clipboard_modifiers) {
    keyboard_step_page(shift ? -1 : 1,false);
    return true;
  }
  if (clipboard_modifiers) return true;
  if (key == KEY_F6) {
    if (!keyboard_tabs_focused) {
      desktop_commit_input();
      keyboard_hide();
    }
    keyboard_tabs_focused = !keyboard_tabs_focused;
    input_caret_reset();
    desktop_invalidate();
    return true;
  }
  if (keyboard_tabs_focused) {
    switch (key) {
    case KEY_LEFT: case KEY_RIGHT: keyboard_step_page(key == KEY_LEFT ? -1 : 1,true); break;
    case KEY_UP: case KEY_DOWN:
      if (keyboard_columns(w) < KEYBOARD_PAGE_COUNT) keyboard_step_page(keyboard_columns(w),true);
      break;
    case KEY_TAB: case KEY_ENTER: case KEY_KP_ENTER: case KEY_SPACE:
      keyboard_tabs_focused = false;
      input_caret_reset();
      desktop_invalidate();
      break;
    default: break;
    }
    return true;
  }
  switch (keyboard_page) {
  case KEYBOARD_INPUT: option_key(WIN_INPUT,key,true,shift); break;
  case KEYBOARD_REPEAT: key_repeat_panel_key(key,shift); break;
  case KEYBOARD_SLOW: case KEYBOARD_BOUNCE: keyboard_filter_panel_key(keyboard_page_filter(),key,shift); break;
  case KEYBOARD_STICKY: sticky_keys_panel_key(key); break;
  case KEYBOARD_SHORTCUTS: return shortcut_settings_key(key,shift,keyboard_content_height(WIN_INPUT,h)-keyboard_header(w));
  default: break;
  }
  return true;
}
enum {
  BRIGHTNESS_INSET=TRACK_INSET, BRIGHTNESS_Y=148, DISPLAY_HEADER=58,
  DISPLAY_FOOTER=44, SHORTCUT_TOP=182, SHORTCUT_HEIGHT=58, SHORTCUT_GAP=6
};

static int display_columns(int w) {
  int cols=(w-32+SHORTCUT_GAP)/64;
  return cols>=DISPLAY_ACTION_COUNT ? DISPLAY_ACTION_COUNT : cols>=5 ? 5 : cols>0 ? cols : 1;
}
static struct ControlRect display_button(unsigned choice,int w) {
  int cols=display_columns(w), col=(int)choice%cols;
  int span=w-32+SHORTCUT_GAP;
  int left=col*span/cols;
  return (struct ControlRect){16+left,SHORTCUT_TOP+(int)(choice/cols)*(SHORTCUT_HEIGHT+SHORTCUT_GAP),
                              (col+1)*span/cols-left-SHORTCUT_GAP,SHORTCUT_HEIGHT};
}
static int display_info_top(int w) {
  return display_button(DISPLAY_ACTION_COUNT-1,w).y+SHORTCUT_HEIGHT+36;
}
static int display_scroll_limit(int w,int h) {
  int limit=display_info_bottom(w,display_info_top(w))+12+DISPLAY_FOOTER-h;
  return limit>0 ? limit : 0;
}
static void display_scroll_to(int offset,int w,int h) {
  int limit=display_scroll_limit(w,h);
  display_scroll=offset<0 ? 0 : offset>limit ? limit : offset;
}
static struct ControlRect display_done_box(int w,int h) {
  return (struct ControlRect){w-98,h-36,82,29};
}
static struct ControlRect display_stats_box(int w,int h) {
  int space=display_done_box(w,h).x-116;
  return (struct ControlRect){108,h-40,space>=78 ? 78 : space>=40 ? 40 : 0,36};
}
static bool display_stats_available(void) {
  const struct Window *win=window_get(WIN_DISPLAY);
  int w=win->w-4,h=win->h-40;
  return display_scroll_limit(w,h) && display_stats_box(w,h).w;
}
static void display_action(unsigned choice) {
  display_focus = choice;
  if (choice==DISPLAY_DONE || choice==DISPLAY_BACK) {
    window_close(WIN_DISPLAY);
    if (choice==DISPLAY_BACK) linux_open_panel(WIN_SETTINGS);
    return;
  }
  if (choice == DISPLAY_STATS) {
    const struct Window *win=window_get(WIN_DISPLAY);
    int w=win->w-4,h=win->h-40;
    int end=display_scroll_limit(w,h);
    display_scroll_to(display_scroll==end ? 0 : end,w,h);
  } else if (choice == DISPLAY_SLEEP) {
    window_close(WIN_DISPLAY);
    linux_set_screen(false);
  } else if (choice == DISPLAY_IDLE) {
    display_page = DISPLAY_IDLE_SETTINGS;
    screen_idle_panel_open();
  } else if (choice == DISPLAY_FILTERS) {
    display_page = DISPLAY_COLORS;
    display_color_panel_open();
  } else if (choice == DISPLAY_MOTION) {
    display_page = DISPLAY_MOTION_PAGE;
    display_motion_panel_open();
  } else if (choice == DISPLAY_NIGHT_LIGHT) {
    display_page = DISPLAY_NIGHT_LIGHT_PAGE;
    night_light_panel_open();
  } else if (choice == DISPLAY_TEXT) {
    display_page = DISPLAY_TEXT_PAGE;
    display_text_panel_open();
  } else if (choice == DISPLAY_WALLPAPER) {
    display_page = DISPLAY_WALLPAPER_PAGE;
    wallpaper_panel_open();
  } else if (choice == DISPLAY_THEME) {
    display_page = DISPLAY_THEME_PAGE;
    theme_panel_open();
  } else if (choice == DISPLAY_GRAPHICS_RETRY) {
    linux_retry_graphics();
    return;
  } else if (choice == DISPLAY_GPU) {
    display_page = DISPLAY_GPU_PAGE;
    display_gpu_panel_open();
  } else {
    display_page = DISPLAY_MAGNIFIER_PAGE;
    magnifier_panel_open();
  }
  desktop_invalidate();
}
static void display_tab_focus(bool reverse) {
  unsigned step = reverse ? DISPLAY_FOCUS_COUNT-1 : 1;
  do {
    display_focus = (display_focus+step)%DISPLAY_FOCUS_COUNT;
  } while ((display_focus == DISPLAY_STATS && !display_stats_available()) ||
           (display_focus == DISPLAY_BRIGHTNESS && display_brightness < 0) ||
           (display_focus == DISPLAY_GRAPHICS_RETRY && !graphics_can_retry()));
}
static void reveal_display_focus(void) {
  const struct Window *win=window_get(WIN_DISPLAY);
  int w=win->w-4,h=win->h-40;
  struct ControlRect r;
  if (display_focus<DISPLAY_ACTION_COUNT) r=display_button(display_focus,w);
  else if (display_focus==DISPLAY_GPU) r=display_info_gpu_button(w,display_info_top(w));
  else if (display_focus==DISPLAY_GRAPHICS_RETRY) r=display_info_retry_button(w,display_info_top(w));
  else if (display_focus==DISPLAY_BRIGHTNESS) r=(struct ControlRect){12,104,w-24,64};
  else return;
  if (r.y<display_scroll+DISPLAY_HEADER) display_scroll_to(r.y-DISPLAY_HEADER,w,h);
  else if (r.y+r.h>display_scroll+h-DISPLAY_FOOTER)
    display_scroll_to(r.y+r.h-h+DISPLAY_FOOTER,w,h);
}
static bool open_display_page(unsigned action) {
  linux_open_panel(WIN_DISPLAY);
  display_action(action);
  return true;
}
bool linux_open_display_idle(void) { return open_display_page(DISPLAY_IDLE); }
bool linux_open_keep_awake(void) {
  open_display_page(DISPLAY_IDLE);
  screen_awake_panel_open();
  return true;
}
bool linux_open_display_colors(void) { return open_display_page(DISPLAY_FILTERS); }
bool linux_open_display_magnifier(void) { return open_display_page(DISPLAY_MAGNIFIER); }
bool linux_open_display_motion(void) { return open_display_page(DISPLAY_MOTION); }
bool linux_open_display_text(void) { return open_display_page(DISPLAY_TEXT); }
bool linux_open_night_light(void) { return open_display_page(DISPLAY_NIGHT_LIGHT); }
bool linux_open_wallpaper(void) { return open_display_page(DISPLAY_WALLPAPER); }
bool linux_open_theme(void) { return open_display_page(DISPLAY_THEME); }
bool linux_wallpaper_settings_visible(void) {
  return display_page == DISPLAY_WALLPAPER_PAGE &&
         (window_content_visible(WIN_DISPLAY) || file_picker_belongs_to(WIN_DISPLAY));
}
static void draw_brightness(int w) {
  row_label_pixels(16,68,w-32,28,tr(T_display_quick_controls),INK,20,false);
  label(16, 104, tr(T_brightness), INK, 1, w - 66);
  if (display_brightness < 0) {
    label(16, 131, tr(T_brightness_unavailable), INK, 1, w - 16);
    row_label_pixels(16,151,w-32,22,tr(T_display_manual_brightness),DIM,13,false);
    return;
  }
  char percent[12];
  snprintf(percent, sizeof percent, "%d%%", display_brightness);
  label(w - 56, 104, percent, DIM, 1, w - 12);
  int span = w - 2 * BRIGHTNESS_INSET;
  int fill = brightness_offset >= 0 ? brightness_offset : (span * (display_brightness - 1) + 49) / 99;
  if (window_focus() == WIN_DISPLAY && display_focus == DISPLAY_BRIGHTNESS)
    control_field(12,BRIGHTNESS_Y-17,w-24,34,true);
  draw_track(w, BRIGHTNESS_Y, fill);
}
static void queue_brightness(int percent) {
  if (percent == display_brightness) return;
  display_brightness = percent;
  pending_brightness = percent;
}
static void drag_brightness_to(int x, int w) {
  int span = w - 2 * BRIGHTNESS_INSET;
  int offset = x - BRIGHTNESS_INSET;
  if (offset < 0) offset = 0;
  if (offset > span) offset = span;
  int percent = 1 + (offset * 99 + span / 2) / span;
  brightness_offset = offset;
  queue_brightness(percent);
}
/* 一輪輸入可能包含多筆移動，背光只需要最後一個目標值。 */
static void apply_pending_brightness(void) {
  if (pending_brightness < 0)
    return;
  if (!linux_set_brightness(pending_brightness,brightness_offset < 0)) {
    display_brightness = linux_brightness();
    brightness_offset = -1;
    desktop_invalidate();
  }
  pending_brightness = -1;
}
static void refresh_desktop_volume(void) {
  display_volume = linux_volume_status();
  desktop_invalidate();
}
static void toggle_desktop_mute(void) {
  linux_volume_mute();
  refresh_desktop_volume();
}

size_t linux_device_levels_request(const char *request,char *reply,size_t capacity) {
  if (capacity < DEVICE_LEVEL_REPLY_LIMIT) return 0;
  const char *error = NULL;
  if (strcmp(request,"status")) {
    bool brightness = !strncmp(request,"brightness\t",11);
    bool volume = !strncmp(request,"volume\t",7);
    if (brightness || volume) {
      const char *value = strchr(request,'\t')+1;
      size_t digits = strlen(value);
      int level = digits && digits <= 3 && strspn(value,"0123456789") == digits ? atoi(value) : -1;
      if (level < (brightness ? 1 : 0) || level > 100) error = "invalid";
      else if (brightness) {
        if (linux_brightness() < 0) error = "unavailable";
        else if (!linux_set_brightness(level,true)) error = "failed";
        else {
          /* 此次操作比手勢尚未提交的值新。 */
          pending_brightness = brightness_offset = -1;
          display_brightness = linux_brightness();
          desktop_invalidate();
        }
      } else {
        if (linux_volume() < 0) error = "unavailable";
        else if (!linux_volume_set(level)) error = "failed";
        refresh_desktop_volume();
      }
    } else if (!strcmp(request,"mute") || !strcmp(request,"unmute")) {
      if (linux_volume() < 0) error = "unavailable";
      else if (!linux_volume_set_muted(!strcmp(request,"mute"))) error = "failed";
      refresh_desktop_volume();
    } else error = "invalid";
  }
  if (error) return (size_t)snprintf(reply,capacity,"E\t%s\n",error);
  bool pending;
  int brightness = linux_brightness_status(&pending);
  if (pending_brightness >= 0) {
    brightness = pending_brightness;
    pending = true;
  }
  return (size_t)snprintf(reply,capacity,"v1\t%d\t%d\t%d\n",linux_volume_status(),brightness,pending);
}

static int level_key_value(unsigned key,int current,int minimum) {
  if (current < minimum) return -1;
  switch (key) {
  case KEY_HOME: return minimum;
  case KEY_END: return 100;
  case KEY_LEFT: case KEY_DOWN: return bound(current-5,minimum,100);
  case KEY_RIGHT: case KEY_UP: return bound(current+5,minimum,100);
  default: return -1;
  }
}
static bool volume_key(unsigned key,bool down,bool shift) {
  switch (key) {
  case KEY_ESCAPE:
    if (down) window_close(WIN_VOLUME);
    return true;
  case KEY_TAB:
    if (down) {
      volume_focus = display_volume < 0 ? VOLUME_DEVICES :
        (volume_focus+(shift ? VOLUME_FOCUS_COUNT-1 : 1))%VOLUME_FOCUS_COUNT;
      desktop_invalidate();
    }
    return true;
  case KEY_SPACE: case KEY_ENTER: case KEY_KP_ENTER:
    if (down && (volume_focus == VOLUME_DEVICES || display_volume < 0))
      linux_open_panel(WIN_AUDIO_DEVICES);
    else if (down && volume_focus == VOLUME_MUTE) toggle_desktop_mute();
    return true;
  case KEY_HOME: case KEY_END: case KEY_LEFT: case KEY_RIGHT: case KEY_UP: case KEY_DOWN:
    if (down && volume_focus == VOLUME_SLIDER) {
      int current = linux_volume_status();
      int level = level_key_value(key,current,0);
      if (level >= 0 && level != current) linux_volume_set(level);
      refresh_desktop_volume();
    }
    return true;
  default: return false;
  }
}
static struct ControlRect network_card(int w,bool wireless) {
  return (struct ControlRect){16,wireless ? 123 : 50,w-32,65};
}
static struct ControlRect network_action(int w,int h,int index) {
  int width=(w-40)/2;
  return (struct ControlRect){16+(index%2)*(width+8),h-88+(index/2)*41,width,35};
}
static struct ControlRect nearby_preview(int w,int row) {
  return (struct ControlRect){16,224+row*34,w-32,32};
}
static int overview_rows(int h) { return bound((h-94-224)/34,0,3); }
static void show_firewall(void) {
  net_page = NET_FIREWALL;
  firewall_view_open();
}
static void show_saved_networks(void) {
  net_page = NET_SAVED;
  wifi_saved_open();
}

static void show_network_lookup(void) {
  lookup_origin=net_page==NET_RADIO ? ORIGIN_RADIO : net_page==NET_WIFI ? ORIGIN_WIFI : net_page==NET_CABLE ? ORIGIN_CABLE : ORIGIN_OVERVIEW;
  lookup_from_setup=wifi_setup;
  net_page=NET_LOOKUP;
  if (wifi_setup) {
    wifi_setup=false;
    wifi_reveal=false;
  }
  network_lookup_open();
}
void linux_open_network_diagnostics(void) {
  if (!window_get(WIN_WIFI)->open) linux_wifi_open();
  else window_open(WIN_WIFI);
  if (net_page!=NET_LOOKUP) show_network_lookup();
}
const char *linux_status_wifi_name(void) {
  return wifi_ready ? connected_wifi_name : "";
}
const char *linux_connected_wifi_name(const char *interface) {
  return wifi_ready && !strcmp(interface,network.wifi.name) ? connected_wifi_name : "";
}
static void hide_network_lookup(void) {
  network_lookup_close();
  desktop_discard_input();
  keyboard_hide();
  net_page=lookup_origin==ORIGIN_RADIO ? NET_RADIO : lookup_origin==ORIGIN_WIFI ? NET_WIFI : lookup_origin==ORIGIN_CABLE ? NET_CABLE : NET_OVERVIEW;
  wifi_setup=lookup_from_setup;
  lookup_from_setup=false;
  network_focus=4;
}
void linux_wifi_close(void) {
  if (window_focus() == WIN_WIFI) {
    desktop_discard_input();
    keyboard_hide();
  }
  if (wifi_setup || net_page == NET_LOOKUP) network_lookup_close();
  if (net_page == NET_SAVED) wifi_saved_close();
  if (net_page == NET_FIREWALL) firewall_view_close();
  net_page = NET_OVERVIEW;
  explicit_bzero(pass,sizeof pass);
  wifi_focus = WIFI_MODE;
  wifi_reveal=false;
  wifi_nearby_reset();
  wifi_setup = wifi_reveal = lookup_from_setup = false;
  if (first_wifi) remember_setup();
  first_wifi = false;
}
char *linux_network_name_editor(void) {
  return !wifi_setup && net_page == NET_LOOKUP ? network_lookup_editor() : NULL;
}
static const char *link_state(const struct NetLink *link, bool wireless) {
  if (!*link->name) return tr(T_net_no_adapter);
  if (wireless && *wifi_state) return wifi_state;
  return tr(link->carrier ? T_connected : T_disconnected);
}
static void network_summary(const struct NetLink *link,bool wireless,int w) {
  struct ControlRect r=network_card(w,wireless);
  if (network_focus==(wireless ? 0 : 1)) control_focus_outline(r);
  control_card(r.x,r.y,r.w,r.h);
  int x=r.x+12, y=r.y+12;
  rounded(x,y,40,40,8,wireless ? TINT : SUCCESS_SURFACE);
  linux_icon(wireless ? IC_NET_WIFI : IC_NET_ETHERNET,x+8,y+8,24,wireless ? ACCENT : SUCCESS_INK,0);
  const char *state=tr(!*link->name ? T_net_no_adapter : link->carrier ? T_connected : T_disconnected);
  int badge=text_width(state)+22;
  int right=r.x+r.w-31, end=right-badge-10;
  row_label(x+52,r.y+7,end-x-52,25,wireless ? "Wi-Fi" : tr(T_net_cable),INK,1,false);
  row_label(x+52,r.y+32,end-x-52,23,wireless && *wifi_state && *link->name ? wifi_state :
            *link->ipv4 ? link->ipv4 : link->name,DIM,1,false);
  rounded(right-badge,r.y+18,badge,27,8,link->carrier ? SUCCESS_SURFACE : ROW_SURFACE);
  row_label(right-badge,r.y+18,badge,27,state,link->carrier ? SUCCESS_INK : DIM,1,true);
  linux_icon(IC_PATH_FORWARD,right+6,r.y+24,15,DIM,0);
}
static struct ControlRect detail_tab(int w,int index) {
  int n=*network.wifi.name ? 3 : 2;
  int width=(w-32)/n;
  return (struct ControlRect){16+index*width,50,width,32};
}
static const enum NetworkPage detail_pages[]={NET_CABLE,NET_WIFI,NET_RADIO};
static const struct ControlRect network_back_box={12,7,32,32};
static struct ControlRect detail_footer(int w,int h,bool diagnostic) {
  int width=(w-40)/2;
  return (struct ControlRect){16+(diagnostic ? width+8 : 0),h-45,width,36};
}
struct NetworkFact {const char *key,*value;};
static void network_facts(const struct NetLink *link,bool wireless,int w,int h,bool copy) {
  char speed[32]="", freq[48]="", sig[32]="";
  unsigned rate=wireless ? (wifi_radio_ready ? wifi_radio.tx_rate : 0) : link->speed_mbps;
  if (rate) snprintf(speed,sizeof speed,"%u Mbps",rate);
  if (wireless && wifi_radio_ready && wifi_radio.frequency) snprintf(freq,sizeof freq,"%u MHz",wifi_radio.frequency);
  int db=wifi_radio_ready && wifi_radio.signal ? wifi_radio.signal : signal_db;
  if (wireless && db) snprintf(sig,sizeof sig,"%d dBm",db);
  char gw6[72]; snprintf(gw6,sizeof gw6,"%s IPv6",tr(T_net_gateway));
  struct NetworkFact facts[]={
    {tr(T_net_interface),link->name},{tr(T_net_link_speed),speed},
    {"IPv4",link->ipv4},{tr(T_net_subnet),link->subnet},
    {tr(T_net_gateway),link->gateway4},{tr(T_net_config_server),network.dns},
    {"IPv6",link->ipv6},{tr(T_net_hardware_address),link->mac},
    {gw6,link->gateway6},{tr(T_net_wifi_key_mgmt),wireless && wifi_radio_ready && strcmp(wifi_radio.auth,"-") ? wifi_radio.auth : ""},
    {tr(T_net_wifi_frequency),freq},{tr(T_net_signal),sig}};
  int count=wireless ? 12 : 9, top=149, bottom=h-55, step=bound((bottom-top)/((count+1)/2),24,48);
  char value[1600]="";
  if (copy) snprintf(value,sizeof value,"%s · %s\n",wireless ? "Wi-Fi" : tr(T_net_cable),link_state(link,wireless));
  for (int i=0;i<count;++i) {
    const char *v=*facts[i].value ? facts[i].value : "—";
    if (copy) {
      size_t used=strlen(value);
      snprintf(value+used,sizeof value-used,"%s: %s\n",facts[i].key,v);
    } else {
      int x=29+(i%2)*(w-48)/2, width=(w-48)/2-10, y=top+i/2*step;
      if (step>=35) {
        row_label_pixels(x,y,width,17,facts[i].key,DIM,linux_font_pixels(12),false);
        row_label(x,y+16,width,step-16,v,INK,1,false);
      } else {
        int key_width=bound(text_width(facts[i].key)+7,40,width/2);
        row_label_pixels(x,y,key_width,step,facts[i].key,DIM,linux_font_pixels(12),false);
        row_label(x+key_width,y,width-key_width,step,v,INK,1,false);
      }
    }
  }
  if (copy) clipboard_copy(value);
}
static void wifi_radio_column(int x,int right,int bottom) {
  linux_icon(IC_NET_WIFI,x,98,24,wifi_radio_ready ? ACCENT : DIM,wifi_radio_ready ? signal_bars : -1);
  label(x+33,99,tr(T_net_wifi_radio),INK,1,right);
  if (!wifi_radio_ready) {
    label(x,122,tr(T_net_wifi_radio_unavailable),DIM,1,right);
    return;
  }
  char channel[32]="", frequency[24]="", centers[24]="", width[20]="", rate[24]="";
  char average[24]="", noise[24]="", snr[24]="";
  if (wifi_radio.channel)
    snprintf(channel,sizeof channel,"%u · %s GHz",wifi_radio.channel,wifi_radio.band);
  else if (strcmp(wifi_radio.band,"-")) snprintf(channel,sizeof channel,"%s GHz",wifi_radio.band);
  if (wifi_radio.frequency) snprintf(frequency,sizeof frequency,"%u MHz",wifi_radio.frequency);
  unsigned c1=wifi_radio.center_frequency1, c2=wifi_radio.center_frequency2;
  if (c1 && c2) snprintf(centers,sizeof centers,"%u / %u",c1,c2);
  else if (c1 || c2) snprintf(centers,sizeof centers,"%u",c1 ? c1 : c2);
  if (strcmp(wifi_radio.width,"-")) snprintf(width,sizeof width,"%s MHz",wifi_radio.width);
  if (wifi_radio.tx_rate) snprintf(rate,sizeof rate,"%u Mbit/s",wifi_radio.tx_rate);
  if (wifi_radio.average_signal) snprintf(average,sizeof average,"%d dBm",wifi_radio.average_signal);
  if (wifi_radio.noise) snprintf(noise,sizeof noise,"%d dBm",wifi_radio.noise);
  if (wifi_radio.signal && wifi_radio.noise)
    snprintf(snr,sizeof snr,"%d dB",wifi_radio.signal-wifi_radio.noise);
  const unsigned keys[] = {T_net_wifi_channel,T_net_wifi_frequency,T_net_wifi_center_freq,T_net_wifi_width,
                           T_net_wifi_tx_rate,T_net_wifi_avg_signal,T_net_wifi_noise,T_net_wifi_snr};
  const char *values[] = {channel,frequency,centers,width,rate,average,noise,snr};
  enum { RADIO_ROWS = sizeof keys/sizeof *keys };
  int top=131, spacing=(bottom-top-44)/RADIO_ROWS, split=x+(right-x)*3/5;
  for (int i=0; i<RADIO_ROWS; ++i) {
    int y=top+i*spacing;
    row_label(x,y,split-x-8,spacing,tr(keys[i]),DIM,1,false);
    row_label(split,y,right-split,spacing,*values[i] ? values[i] : "—",INK,1,false);
  }
  int y=top+RADIO_ROWS*spacing+5;
  label(x,y,tr(T_net_wifi_key_mgmt),DIM,1,right);
  label(x,y+17,strcmp(wifi_radio.auth,"-") ? wifi_radio.auth : "—",INK,1,right);
}
static struct ControlRect wifi_form_box(enum WifiControl item,int w) {
  int split=wifi_nearby_split(w), left=split+22, width=w-left-24;
  switch (item) {
  case WIFI_MODE: return network_back_box;
  case WIFI_REFRESH: return (struct ControlRect){split-48,49,32,32};
  case WIFI_SSID: return (struct ControlRect){left,113,width,33};
  case WIFI_PASSWORD: return (struct ControlRect){left,166,width-39,33};
  case WIFI_REVEAL: return (struct ControlRect){w-58,166,33,33};
  case WIFI_AUTO: return (struct ControlRect){left,205,width,28};
  case WIFI_CANCEL:
  case WIFI_CONNECT: {
    const int gap=8, right=w-24, limit=(width-gap)/2;
    const int cancel=bound(text_width(tr(T_cancel_action))+40,limit<96?limit:96,limit);
    if (item==WIFI_CANCEL) return (struct ControlRect){right-cancel,240,cancel,36};
    const int connect=bound(text_width(tr(T_connect))+40,limit<104?limit:104,limit);
    return (struct ControlRect){right-cancel-gap-connect,240,connect,36};
  }
  case WIFI_TEST: return (struct ControlRect){w-116,305,92,32};
  case WIFI_DIAGNOSTICS: return (struct ControlRect){left,305,width-102,32};
  default: return (struct ControlRect){0};
  }
}
static void wifi_setup_page(bool setup) {
  if (wifi_setup && !setup) network_lookup_close();
  wifi_setup=setup; wifi_reveal=false;
  if (setup) wifi_automatic=true;
  wifi_focus=setup ? WIFI_SSID : WIFI_MODE;
  network_focus=2;
  notice[0]=0;
  if (!setup) explicit_bzero(pass,sizeof pass);
  wifi_nearby_reset();
  keyboard_hide();
  refresh_network(true);
  input_caret_reset();
  desktop_invalidate();
}
static void wifi_choose_network(const char *name) {
  if (!name) return;
  if (strcmp(ssid,name)) { explicit_bzero(pass,sizeof pass); wifi_reveal=false; }
  snprintf(ssid,sizeof ssid,"%s",name);
  wifi_focus=WIFI_PASSWORD;
  notice[0]=0;
  input_caret_reset();
  desktop_invalidate();
}
static bool wifi_focus_enabled(enum WifiControl item) {
  if (item==WIFI_NEARBY) return wifi_nearby_has_entries();
  if (item==WIFI_CONNECT) return !submitted_at;
  if (item==WIFI_TEST) return network.wifi.carrier && *network.wifi.gateway4;
  return true;
}
static void wifi_setting_action(enum WifiControl item) {
  switch (item) {
  case WIFI_MODE: case WIFI_CANCEL: wifi_setup_page(false); break;
  case WIFI_REFRESH: wifi_diagnostic_refresh(); wifi_query_rescan(); break;
  case WIFI_AUTO: wifi_automatic=!wifi_automatic; break;
  case WIFI_REVEAL: wifi_reveal=!wifi_reveal; break;
  case WIFI_TEST: network_lookup_gateway(network.wifi.gateway4); break;
  case WIFI_DIAGNOSTICS: desktop_discard_input(); explicit_bzero(pass,sizeof pass); keyboard_hide(); show_network_lookup(); break;
  case WIFI_NEARBY: wifi_choose_network(wifi_nearby_choose()); break;
  case WIFI_CONNECT: join_wifi(); break;
  default: keyboard_accept(); break;
  }
}
static void wifi_setup_key(unsigned key,bool shift) {
  bool activating=key==KEY_ENTER || key==KEY_KP_ENTER || (key==KEY_SPACE && !wifi_editing());
  if (key==KEY_ESCAPE) wifi_setup_page(false);
  else if (key==KEY_TAB) {
    do wifi_focus=(wifi_focus+(shift ? WIFI_CONTROLS-1 : 1))%WIFI_CONTROLS;
    while (!wifi_focus_enabled(wifi_focus));
    if (!wifi_editing()) keyboard_hide();
    input_caret_reset();
  } else if (activating) {
    wifi_setting_action(wifi_focus);
  } else if (!wifi_editing() && wifi_nearby_key(key)) {
    wifi_focus=WIFI_NEARBY;
  } else if (wifi_editing()) {
    char c=text_key(key,shift);
    if (c) character(c);
  }
  desktop_invalidate();
}
static struct VolumeLayout volume_layout(int w,int y,bool panel) {
  return volume_layout_for(w,y,panel,text_width_pixels(tr(T_volume_mute),14));
}
static void draw_volume_controls(int w,int y,enum VolumeFocus focus,bool panel) {
  struct VolumeLayout layout=volume_layout(w,y,panel);
  struct ControlRect mute=layout.mute, slider=layout.slider, track=layout.track;
  int level=volume_drag==(panel ? WIN_AUDIO_DEVICES : WIN_VOLUME) ? volume_preview : display_volume;
  bool available=level>=0, muted=level==0;
  if (panel) row_label_pixels(12,0,mute.x-20,32,tr(T_volume),INK,17,false);
  if (available) {
    row_label_pixels(mute.x,mute.y,mute.w-CONTROL_SWITCH_WIDTH-6,mute.h,tr(T_volume_mute),INK,14,false);
    control_switch(mute,muted,focus==VOLUME_MUTE);
    control_hint(mute,muted ? T_volume_unmute : T_volume_mute);
  }
  if (focus==VOLUME_SLIDER) control_focus_outline(slider);
  if (!available && !panel) slider.w=w-24;
  control_card(slider.x,slider.y,slider.w,slider.h);
  if (!available) {
    control_ellipsis((struct ControlRect){slider.x+10,slider.y,slider.w-20,slider.h},tr(T_audio_missing),DIM,13);
    return;
  }
  linux_icon(IC_VOLUME,slider.x+9,slider.y+8,20,muted ? DIM : INK,level);
  control_hint(layout.speaker,muted ? T_volume_unmute : T_volume_mute);
  if (track.w>0) {
    int filled=(track.w*level+50)/100;
    rounded(track.x,track.y,track.w,track.h,3,LINE);
    if (filled) rounded(track.x,track.y,filled,track.h,3,ACCENT);
    rounded(track.x+filled-9,track.y-5,18,18,9,LINE);
    rounded(track.x+filled-8,track.y-5,16,16,8,ACCENT);
    rounded(track.x+filled-6,track.y-3,12,12,6,ON_ACCENT);
  }
  char percent[12];
  snprintf(percent,sizeof percent,"%d%%",level);
  row_label_pixels(slider.x+slider.w-47,slider.y,42,slider.h,percent,INK,14,true);
}
static bool volume_controls_tap(int x,int y,int w,int row_y,enum VolumeFocus *focus) {
  struct VolumeLayout layout=volume_layout(w,row_y,!focus);
  if (display_volume<0) return false;
  if (control_contains(layout.mute,x,y) || control_contains(layout.speaker,x,y)) {
    if (focus) *focus=VOLUME_MUTE;
    toggle_desktop_mute();
    return true;
  }
  struct ControlRect track=layout.track;
  if (!volume_track_hit(layout,x,y)) return false;
  if (focus) *focus=VOLUME_SLIDER;
  volume_drag=focus ? WIN_VOLUME : WIN_AUDIO_DEVICES;
  volume_grab=x-track.x-(track.w*display_volume+50)/100;
  if (volume_grab < -8 || volume_grab > 8) volume_grab=0;
  volume_preview=volume_grab ? display_volume : volume_percent_at(track,x);
  desktop_invalidate();
  return true;
}
/* 拖曳只重繪預覽，放開時才寫入混音器與偏好設定。 */
static bool volume_motion(int x,int w,bool down,bool allowed) {
  if (volume_drag==WIN_NONE) return false;
  const struct Window *win=window_get(volume_drag);
  if (!allowed || window_focus()!=volume_drag || !win->open || display_volume<0) {
    volume_drag=WIN_NONE;
    desktop_invalidate();
    return false;
  }
  bool fullscreen=window_fullscreen_id()==volume_drag;
  struct ControlRect track=volume_layout(fullscreen ? w : win->w-4,0,volume_drag==WIN_AUDIO_DEVICES).track;
  volume_preview=volume_percent_at(track,x-(fullscreen ? 0 : win->x+2)-volume_grab);
  if (!down) {
    volume_drag=WIN_NONE;
    if (volume_preview!=display_volume) linux_volume_set(volume_preview);
    refresh_desktop_volume();
  } else desktop_invalidate();
  return true;
}
static struct ControlRect volume_devices_button(int w) { return control_quick_button(w-52,8); }
static struct ControlRect battery_health_button(void) { return control_quick_button(16,8); }
static struct ControlRect battery_profile_button(void) { return control_quick_button(62,8); }


static void network_header(int w,const char *title,bool back) {
  if (back) {
    linux_icon(IC_PATH_BACK,20,13,21,INK,0);
    control_hint(network_back_box,T_back);
  }
  int x=back ? 52 : 18;
  row_label_pixels(x,2,w-x-16,40,title,INK,linux_font_pixels(21),false);
  rect(12,43,w-24,1,LINE);
}

static void draw_network_overview(int w,int h) {
  network_header(w,tr(T_net_connections),false);
  network_summary(&network.cable,false,w);
  network_summary(&network.wifi,true,w);
  unsigned diagnosis=wifi_diagnostic_status();
  bool show_hardware=diagnosis && (!*network.wifi.name || !wifi_nearby_has_entries());
  row_label(18,192,w-36,30,tr(show_hardware ? T_net_wifi_hardware : T_nearby),INK,1,false);
  int rows=overview_rows(h);
  for (int i=0;i<rows;++i) {
    struct ControlRect r=nearby_preview(w,i);
    const struct WifiNearby *ap=*network.wifi.name ? wifi_nearby_at(i) : NULL;
    if (!ap) {
      if (!i) {
        const char *device=wifi_diagnostic_device();
        bool detail=show_hardware && *device && rows>=2;
        control_card(r.x,r.y,r.w,r.h+(detail ? 34 : 0));
        row_label(r.x+12,r.y,r.w-24,r.h,tr(show_hardware ? diagnosis :
                  *network.wifi.name ? T_net_nearby_empty : T_net_no_adapter),DIM,1,false);
        if (detail) {
          char info[160];
          snprintf(info,sizeof info,"%s  %s",tr(T_net_wifi_candidate),device);
          row_label(r.x+12,r.y+34,r.w-24,r.h,info,INK,1,false);
        }
      }
      break;
    }
    control_card(r.x,r.y,r.w,r.h);
    linux_icon(IC_NET_WIFI,r.x+10,r.y+7,18,DIM,0);
    row_label(r.x+38,r.y,r.w-144,r.h,ap->name,INK,1,false);
    if (ap->known) {
      char signal[24]; snprintf(signal,sizeof signal,"%d dBm",ap->signal);
      row_label(r.x+r.w-112,r.y,78,r.h,signal,DIM,1,true);
      if (ap->secured) linux_icon(IC_LOCK,r.x+r.w-29,r.y+7,16,DIM,0);
    }
  }
  const enum Icon icons[]={IC_SETTINGS,IC_BOOKMARK,IC_MONITOR,IC_LOCK};
  const unsigned labels[]={T_net_wifi_setup,T_wifi_saved,T_net_diagnostics,T_firewall_title};
  for (int i=0;i<4;++i) {
    struct ControlRect b=network_action(w,h,i);
    if (network_focus==i+2) control_focus_outline(b);
    control_action(b.x,b.y,b.w,icons[i],tr(labels[i]),i==0);
    control_hint(b,labels[i]);
  }
}

static void draw_network_details(int w,int h) {
  bool wireless=net_page!=NET_CABLE;
  const struct NetLink *link=wireless ? &network.wifi : &network.cable;
  network_header(w,tr(T_net_details),true);
  const char *tabs[]={tr(T_net_cable),"Wi-Fi",tr(T_net_wifi_radio)};
  for (int i=0;i<(*network.wifi.name ? 3 : 2);++i) {
    struct ControlRect r=detail_tab(w,i);
    bool selected=net_page==detail_pages[i];
    control_row(r.x+1,r.y,r.w-2,r.h,selected);
    row_label(r.x+4,r.y,r.w-8,r.h,tabs[i],selected ? ACCENT : DIM,1,true);
  }
  control_card(16,91,w-32,h-145);
  if (net_page==NET_RADIO) wifi_radio_column(32,w-32,h-61);
  else {
    linux_icon(wireless ? IC_NET_WIFI : IC_NET_ETHERNET,30,103,28,wireless ? ACCENT : SUCCESS_INK,0);
    row_label(69,97,w-104,22,wireless ? "Wi-Fi" : tr(T_net_cable),INK,1,false);
    row_label(69,117,w-104,22,link_state(link,wireless),DIM,1,false);
    rect(28,143,w-56,1,LINE);
    if (*link->name) network_facts(link,wireless,w,h,false);
  }
  struct ControlRect copy=detail_footer(w,h,false), test=detail_footer(w,h,true);
  control_action(copy.x,copy.y,copy.w,IC_COPY,tr(T_clipboard_copy),false);
  control_action(test.x,test.y,test.w,IC_MONITOR,tr(T_net_diagnostics),false);
}

static void draw_wifi_settings(int w,int h) {
  int split=wifi_nearby_split(w), left=split+22, width=w-left-24;
  bool focused=window_focus()==WIN_WIFI;
  rect(0,44,split,h-44,NAV);
  rect(split,44,1,h-44,LINE);
  network_header(w,tr(T_net_wifi_setup),true);
  unsigned diagnosis=wifi_diagnostic_status();
  bool show_hardware=diagnosis && (!*network.wifi.name || !wifi_nearby_has_entries());
  row_label(16,48,split-72,35,tr(show_hardware ? T_net_wifi_hardware : T_nearby),INK,1,false);
  struct ControlRect refresh=wifi_form_box(WIFI_REFRESH,w);
  linux_icon(IC_TOOL_RELOAD,refresh.x+6,refresh.y+7,19,ACCENT,0);
  control_hint(refresh,T_hardware_refresh);
  if (show_hardware) {
    row_label(18,93,split-36,34,tr(diagnosis),INK,1,false);
    if (*wifi_diagnostic_device()) {
      row_label(18,134,split-36,26,tr(T_net_wifi_candidate),DIM,1,false);
      row_label(18,161,split-36,30,wifi_diagnostic_device(),INK,1,false);
    }
  } else if (*network.wifi.name && wifi_nearby_has_entries()) {
    wifi_nearby_draw(w,keyboard_content_height(WIN_WIFI,h),focused && wifi_focus==WIFI_NEARBY,ssid);
  } else {
    bool scanning=wifi_query_scanning || wifi_service_scanning;
    row_label(18,93,split-36,34,tr(scanning ? T_wifi_scanning :
              *network.wifi.name ? T_net_nearby_empty : T_net_no_adapter),DIM,1,false);
  }
  row_label(left,48,width,35,tr(T_wifi_connection_test),INK,1,false);
  control_card(split+10,85,w-split-21,202);
  struct ControlRect name=wifi_form_box(WIFI_SSID,w), password=wifi_form_box(WIFI_PASSWORD,w);
  const struct WifiNearby *ap=wifi_nearby_named(ssid);
  if (wifi_focus==WIFI_SSID || !*ssid) {
    label(left,92,tr(T_ssid),DIM,1,w-25);
    field(name.x,name.y,name.w,name.h,ssid,wifi_focus==WIFI_SSID);
  } else {
    linux_icon(IC_NET_WIFI,left,103,29,ACCENT,0);
    row_label_pixels(left+41,92,width-75,28,ssid,INK,linux_font_pixels(18),false);
    char info[96]="";
    if (ap && ap->known)
      snprintf(info,sizeof info,"%s  ·  %d MHz  ·  %d dBm",tr(ap->secured ? T_wifi_secured : T_wifi_open_network),ap->frequency,ap->signal);
    else snprintf(info,sizeof info,"%s",tr(T_wifi_selected));
    row_label(left+41,118,width-69,22,info,DIM,1,false);
    linux_icon(IC_PATH_EDIT,name.x+name.w-24,name.y+4,17,DIM,0);
    control_hint(name,T_ssid);
  }
  label(left,147,tr(T_password),DIM,1,w-25);
  char mask[sizeof pass];
  size_t n=strlen(pass);
  memset(mask,'*',n); mask[n]=0;
  field(password.x,password.y,password.w,password.h,wifi_reveal ? pass : mask,wifi_focus==WIFI_PASSWORD);
  struct ControlRect reveal=wifi_form_box(WIFI_REVEAL,w);
  control_row(reveal.x,reveal.y,reveal.w,reveal.h,wifi_reveal);
  linux_icon(IC_VISIBILITY,reveal.x+7,reveal.y+7,18,ACCENT,wifi_reveal);
  control_hint(reveal,wifi_reveal ? T_wifi_hide_key : T_wifi_show_key);
  struct ControlRect automatic=wifi_form_box(WIFI_AUTO,w);
  control_switch((struct ControlRect){automatic.x,automatic.y,32,automatic.h},wifi_automatic,focused && wifi_focus==WIFI_AUTO);
  row_label(automatic.x+40,automatic.y,width-40,automatic.h,tr(T_wifi_automatic),INK,1,false);
  struct ControlRect connect=wifi_form_box(WIFI_CONNECT,w), cancel=wifi_form_box(WIFI_CANCEL,w);
  if (!submitted_at) control_action(connect.x,connect.y,connect.w,IC_NET_WIFI,tr(T_connect),true);
  else linux_activity(connect.x+(connect.w-24)/2,connect.y+7,ACCENT);
  control_action(cancel.x,cancel.y,cancel.w,IC_CLOSE,tr(T_cancel_action),false);
  struct ControlRect test=wifi_form_box(WIFI_TEST,w), diagnostics=wifi_form_box(WIFI_DIAGNOSTICS,w);
  control_card(split+10,296,w-split-21,h-304);
  linux_icon(IC_MONITOR,diagnostics.x,diagnostics.y+6,21,ACCENT,0);
  row_label(diagnostics.x+28,diagnostics.y,diagnostics.w-28,diagnostics.h,tr(T_net_diagnostics),INK,1,false);
  control_hint(diagnostics,T_net_diagnostics);
  bool available=wifi_focus_enabled(WIFI_TEST);
  control_row(test.x,test.y,test.w,test.h,available);
  row_label(test.x,test.y,test.w,test.h,tr(T_net_ping_run),available ? ACCENT : DIM,1,true);
  control_hint(test,T_net_ping);
  rect(left,342,width,1,LINE);
  char result[160]="";
  bool tested=network_gateway_result(network.wifi.gateway4,result,sizeof result);
  const char *values[]={*notice ? notice : link_state(&network.wifi,true),
    tested ? result : *network.wifi.gateway4 ? network.wifi.gateway4 : "—",
    *network.wifi.ipv4 ? network.wifi.ipv4 : "—"};
  const char *keys[]={tr(T_net_status),tr(T_net_gateway),"IPv4"};
  int step=bound((h-353)/3,18,32);
  for (int i=0;i<3;++i) {
    int y=346+i*step;
    if (y+step>h-6) break;
    row_label(left,y,width/3,step,keys[i],DIM,1,false);
    row_label(left+width/3,y,width-width/3,step,values[i],INK,1,false);
  }
  if (focused && !wifi_editing() && wifi_focus!=WIFI_NEARBY && wifi_focus!=WIFI_AUTO) {
    struct ControlRect b=wifi_form_box(wifi_focus,w);
    rect(b.x+4,b.y+b.h-2,b.w-8,2,ACCENT);
  }
}

static void window_content(enum WinId id, int w, int h) {
  if (id == WIN_DOCK) { shell_dock_settings_draw(w,h); return; }
  if (id == WIN_WIDGET_GALLERY) { desktop_widget_gallery_draw(w,h); return; }
  if (id == WIN_STARTUP_APPS) { startup_apps_panel_draw(w); return; }
  if (id == WIN_POWER_PROFILE) { power_profile_draw(w,h); return; }
  if (id == WIN_AUDIO_DEVICES) {
    draw_volume_controls(w,32,VOLUME_FOCUS_COUNT,true);
    rect(12,AUDIO_DEVICES_HEADER_HEIGHT-1,w-24,1,LINE);
    audio_devices_draw(w,h);
    return;
  }
  if (id == WIN_SCREENSHOT) { screenshot_draw(w,h); return; }
  if (id == WIN_COLOR_METER) { color_meter_draw(w,h); return; }
  if (id == WIN_PDF_READER || id == WIN_IMAGE_VIEWER) { files_reader_draw(id,w,h); return; }
  if (id == WIN_FILES) { files_draw(w,h,context.folder && linux_context_menu_active()); return; }
  if (id == WIN_FILE_TRANSFERS) { files_transfers_draw(w,h); return; }
  if (id == WIN_VIDEO) { video_view_draw(w,h); return; }
  if (id == WIN_MEDIA) { media_view_draw(w,h); return; }
  if (id == WIN_VNC_SHARE) { vnc_share_draw(w); return; }
  if (id == WIN_YOURDESK_HOST) { yourdesk_host_draw(w,h); return; }
  if (remote_viewer(id)) { remote_viewer_draw(remote_viewer(id),w,h); return; }
  if (id == WIN_FILE_PICKER) { file_picker_draw(w,h); return; }
  if (id == WIN_APP_REVIEW) { app_review_draw(w,h); return; }
  if (id == WIN_TEXT_EDITOR) { text_editor_draw(w,h); return; }
  if (id == WIN_MEMORY) { memory_view_draw(w,keyboard_content_height(id,h)); return; }
  if (id == WIN_TOOL_LOG) { tool_log_draw(w,keyboard_content_height(id,h)); return; }
  if (id == WIN_QUICK_LAUNCH) { quick_launch_draw(w,keyboard_content_height(id,h)); return; }
  if (id == WIN_INPUT) { keyboard_panel_draw(w,h); return; }
  if (id == WIN_CLIPBOARD_HISTORY) { clipboard_view_draw(w,keyboard_content_height(id,h)); return; }
  if (id == WIN_CHARACTERS) { character_view_draw(w,keyboard_content_height(id,h)); return; }
  if (id == WIN_CALCULATOR) { calculator_draw(w,h); return; }
  if (id == WIN_DESKTOP_NAME) { shell_desktop_name_draw(w); return; }
  if (id == WIN_THREAD_OPTIONS) { thread_options_draw(w,h); return; }
  if (id == WIN_NOTIFICATIONS) { notification_view_draw(w,h); return; }
  if (id == WIN_POWER_ACTIONS) { power_panel_draw(w); return; }
  if (id == WIN_PROVIDER) { provider_draw(w,h); return; }
  if (id == WIN_DEVELOPMENT) { development_draw(w,h); return; }
  if (id == WIN_OTA) { ota_view_draw(w,h); return; }
  if (id == WIN_INSTALL) { install_view_draw(w,h); return; }
  if (id == WIN_BLUETOOTH) { bluetooth_draw(w, h); return; }
  if (id == WIN_HARDWARE) { hardware_draw(w,keyboard_content_height(id,h)); return; }
  if (id == WIN_SVN) { svn_draw(w,h); return; }
  if (id == WIN_GIT_STATUS) { git_view_draw(w,h); return; }
  if (id == WIN_PRINT) { print_view_draw(w,h); return; }
  if(id==WIN_MONITOR){monitor_draw(w,h);return;}
  if(id==WIN_TERMINAL){terminal_draw(false,w,h);return;}
  if(id==WIN_VAULT){vault_view_draw(w,h);return;}
  if(id==WIN_BROWSER){browser_draw(w,h);return;}
  if(id==WIN_PLANS){plan_view_draw(w,plan_visible_height(h));return;}
  if (id == WIN_REPLY_QUESTION) { reply_question_draw(w,keyboard_content_height(id,h)); return; }
  if (id == WIN_FOLLOWUPS) { desktop_followup_draw(w,keyboard_content_height(id,h)); return; }
  if (window_is_content(id)) {
    app_view_bind(id);
    app_view_draw(w, h);
    return;
  }
  if (id == WIN_WIFI) {
    if (!wifi_setup && net_page == NET_SAVED) { wifi_saved_draw(w,h); return; }
    if (!wifi_setup && net_page == NET_LOOKUP) { network_lookup_draw(w,keyboard_content_height(id,h)); return; }
    if (!wifi_setup && net_page == NET_FIREWALL) { firewall_view_draw(w,h,window_focus()==id); return; }
    if (wifi_setup) { draw_wifi_settings(w,h); return; }
    if (net_page==NET_OVERVIEW) draw_network_overview(w,h);
    else draw_network_details(w,h);
  } else if (id == WIN_SETTINGS || id == WIN_ABOUT) {
    shell_settings_draw(id,w,h);
  } else if (option_panel(id)) {
    option_content(id,w,h);
  } else if (id == WIN_ACCOUNT) {
    bool focused = window_focus() == id;
    control_card(12,10,w-24,64);
    linux_icon(IC_ACCOUNT,25,31,22,ACCENT,0);
    struct ControlRect local = local_accounts_button(w);
    label(57,20,tr(local_administrator ? T_setup_local_admin : T_account_local),DIM,1,local.x-7);
    label(57,45,*local_account ? local_account : tr(T_account_local_missing),INK,1,local.x-7);
    control_icon_action(local,IC_OPEN,T_local_accounts_title,focused && local_accounts_focused);
    control_card(12,82,w-24,123);
    label(23,92,tr(T_account_service_access),DIM,1,w-20);
    label(23,116,"Gmail · iCloud Mail · IMAP / SMTP",INK,1,w-20);
    struct ControlRect mail = mail_account_button(w);
    if (focused && !local_accounts_focused) control_focus_outline(mail);
    control_action(mail.x,mail.y,mail.w,IC_ACCOUNT,tr(T_mail_account_settings),false);
    control_card(12,213,w-24,64);
    if (android_account_available()) {
      control_action(22,227,w-44,IC_ACCOUNT,tr(android_account_label()),false);
    } else {
      label(23,224,"Google · Microsoft · Apple",INK,1,w-20);
      label(23,250,tr(T_account_provider_pending),DIM,1,w-20);
    }
  } else if (id == WIN_USAGE) {
    draw_usage(w);
  } else if (id == WIN_APPS || id == WIN_CONSOLE) {
    const struct Window *p = window_get(id);
    char reading[160] = "";
    if (window_focus() == id) desktop_input_preview(reading, sizeof reading);
    linux_viewport(p->x + 2 - SIDE, p->y + 36 - 65, p->x + 2, p->y + 36, w, h);
    if (id == WIN_APPS)
      app_draw(w + SIDE, h + 65, "", reading);
    else
      console_draw(w + SIDE, h + 65, reading);
  } else if (id == WIN_MOUSE) {
    mouse_settings_panel_draw(w,window_focus() == WIN_MOUSE);
  } else if (id == WIN_TOUCHPAD) {
    touchpad_settings_panel_draw(w,window_focus() == WIN_TOUCHPAD);
  } else if (id == WIN_MOUSE_KEYS) {
    mouse_keys_panel_draw(w,window_focus() == WIN_MOUSE_KEYS);
  } else if(id==WIN_VOLUME){
    bool focused = window_focus() == WIN_VOLUME;
    struct ControlRect devices = volume_devices_button(w);
    control_icon_action(devices,IC_VOICE,T_audio_devices,focused && (volume_focus == VOLUME_DEVICES || display_volume < 0));
    draw_volume_controls(w,52,focused ? volume_focus : VOLUME_FOCUS_COUNT,false);
  } else if(id==WIN_DISPLAY){
    if (display_page == DISPLAY_IDLE_SETTINGS) { screen_idle_panel_draw(w); return; }
    if (display_page == DISPLAY_COLORS) { display_color_panel_draw(w); return; }
    if (display_page == DISPLAY_MAGNIFIER_PAGE) { magnifier_panel_draw(w); return; }
    if (display_page == DISPLAY_MOTION_PAGE) { display_motion_panel_draw(w); return; }
    if (display_page == DISPLAY_NIGHT_LIGHT_PAGE) { night_light_panel_draw(w,window_focus()==id); return; }
    if (display_page == DISPLAY_TEXT_PAGE) { display_text_panel_draw(w,window_focus()==id); return; }
    if (display_page == DISPLAY_WALLPAPER_PAGE) { wallpaper_panel_draw(w,window_focus()==id); return; }
    if (display_page == DISPLAY_THEME_PAGE) { theme_panel_draw(w,h,window_focus()==id); return; }
    if (display_page == DISPLAY_GPU_PAGE) { display_gpu_panel_draw(w,window_focus()==id); return; }
    const struct Window *win=window_get(id);
    int ox=win->x+2,oy=win->y+36;
    display_scroll_to(display_scroll,w,h);
    linux_viewport(ox,oy-display_scroll,ox,oy+DISPLAY_HEADER,w,h-DISPLAY_HEADER-DISPLAY_FOOTER);
    draw_brightness(w);
    static const unsigned captions[]={T_screen_off,T_display_color_filters,T_screen_idle_settings,
                                      T_display_magnifier,T_display_motion,T_night_light,T_display_text_size,
                                      T_wallpaper_title,T_theme_title};
    static const enum Icon icons[]={IC_DISPLAY,IC_COLOR_METER,IC_TIME,IC_SEARCH,IC_WAVEFORM,
                                    IC_NIGHT_LIGHT,IC_CHARACTERS,IC_IMAGE,IC_SETTINGS};
    bool focused=window_focus()==id;
    for (unsigned i=0;i<DISPLAY_ACTION_COUNT;++i) {
      struct ControlRect r=display_button(i,w);
      bool selected=(focused && i==display_focus) ||
                    (i==DISPLAY_MAGNIFIER && magnifier_zoom()>1) ||
                    (i==DISPLAY_MOTION && display_motion_reduced()) ||
                    (i==DISPLAY_NIGHT_LIGHT && night_light_enabled());
      if (selected) control_focus_outline(r);
      control_card(r.x,r.y,r.w,r.h);
      if (selected) rounded(r.x+1,r.y+1,r.w-2,r.h-2,7,TINT);
      unsigned ink=selected ? ACCENT : INK;
      linux_icon(icons[i],r.x+(r.w-21)/2,r.y+7,21,ink,0);
      int px=14;
      while (px>10 && text_width_pixels(tr(captions[i]),px)>r.w-4) --px;
      row_label_pixels(r.x+2,r.y+31,r.w-4,21,tr(captions[i]),ink,px,true);
      control_hint(r,captions[i]);
    }
    int info_y=display_info_top(w);
    row_label_pixels(16,info_y-32,w-32,27,tr(linux_has_power_key() ? T_wake_key : T_wake_input),DIM,14,false);
    display_info_draw(w,info_y,display_scroll+DISPLAY_HEADER,display_scroll+h-DISPLAY_FOOTER,
                      focused && display_focus==DISPLAY_GRAPHICS_RETRY,focused && display_focus==DISPLAY_GPU);
    linux_viewport(ox,oy,ox,oy,w,h);
    if (focused && display_focus==DISPLAY_BACK) control_focus_outline(control_detail_back(16));
    linux_icon(IC_BACK,16,18,22,DIM,0);
    control_hint(control_detail_back(16),T_back);
    row_label_pixels(49,4,w-65,29,tr(T_display_settings_title),INK,22,false);
    row_label_pixels(49,32,w-65,19,tr(T_display_settings_intro),DIM,13,false);
    rect(0,DISPLAY_HEADER-1,w,1,LINE);
    rect(0,h-DISPLAY_FOOTER,w,1,LINE);
    if (display_scroll_limit(w,h)) {
      control_icon_action(control_quick_button(16,h-40),IC_UP,T_hint_scroll_up,false);
      control_icon_action(control_quick_button(62,h-40),IC_DOWN,T_hint_scroll_down,false);
      struct ControlRect stats=display_stats_box(w,h);
      if (stats.w) {
        bool selected=display_scroll==display_scroll_limit(w,h);
        if (focused && display_focus==DISPLAY_STATS) control_focus_outline(stats);
        control_face(stats.x,stats.y,stats.w,stats.h,selected);
        row_label_pixels(stats.x,stats.y,stats.w,stats.h,"GPU",selected ? ON_ACCENT : INK,14,true);
        control_hint(stats,selected ? T_hint_scroll_up : T_gpu_devices);
      }
    }
    struct ControlRect done=display_done_box(w,h);
    if (focused && display_focus==DISPLAY_DONE) control_focus_outline(done);
    control_face(done.x,done.y,done.w,done.h,true);
    row_label(done.x,done.y,done.w,done.h,tr(T_done),ON_ACCENT,1,true);
  } else if (id == WIN_POWER) {
    control_icon_action(battery_health_button(),IC_BATTERY,T_battery_health,false);
    control_icon_action(battery_profile_button(),IC_POWER,T_power_profile_title,false);
    label(16, 58, tr(T_power_level), DIM, 1, w - 12);
    label(178, 58, *battery ? battery : tr(T_unknown), INK, 2, w - 8);
    label(16, 99, tr(T_power_state), DIM, 1, w - 12);
    label(178,99,tr(monitor_battery_status_label(battery_status)),INK,1,w-8);
    unsigned estimate_label = !strcmp(battery_status,"Charging") ? T_battery_time_to_full :
                              !strcmp(battery_status,"Discharging") ? T_battery_time_to_empty : 0;
    if (estimate_label && h >= 174) {
      bool loading;
      const char *estimate = linux_battery_estimate_text(&loading);
      const char *value = *estimate ? estimate : "—";
      int value_x = w-16-text_width(value);
      label(16,138,tr(estimate_label),DIM,1,loading ? w-46 : value_x-8);
      if (loading) linux_activity(w-37,133,ACCENT);
      else label(value_x,138,value,INK,1,w-12);
    }
  } else if (id == WIN_TIME) clock_timer_draw(w,keyboard_content_height(id,h));
}
#include "../sharing/share-router.h"
static void window_hit(enum WinId id, int x, int y, int w, int h) {
  if (key_modifiers&MOD_ALT) {
    if (id==WIN_CLIPBOARD_HISTORY) {
      if (clipboard_view_share(x,y,w,keyboard_content_height(id,h),share_drag.text)) share_start(id);
      return;
    }
    if (share_begin(id)) return;
  }
  if (id==WIN_ABOUT) { shell_about_tap(x,y,w,h); return; }
  if (id == WIN_POWER_PROFILE) { power_profile_tap(x,y,w,h); return; }
  if (id == WIN_AUDIO_DEVICES) {
    if (!volume_controls_tap(x,y,w,32,NULL)) audio_devices_tap(x,y,w,h);
    return;
  }
  if (id == WIN_PDF_READER || id == WIN_IMAGE_VIEWER) { files_reader_tap(id,x,y,h); return; }
  if (id == WIN_CALCULATOR) { calculator_tap(x,y,w,h); return; }
  if (id == WIN_REPLY_QUESTION) {
    reply_question_tap(x,y,w,keyboard_content_height(id,h));
    if (!reply_question_editor()) keyboard_hide();
    return;
  }
  if (id == WIN_FOLLOWUPS) { desktop_followup_tap(x,y,w,keyboard_content_height(id,h)); return; }
  if (id == WIN_DOCK) { shell_dock_settings_tap(x,y,w); return; }
  if (id == WIN_WIDGET_GALLERY) { desktop_widget_gallery_tap(x,y,w,h); return; }
  if (id == WIN_TIME) {
    clock_timer_tap(x,y,w,keyboard_content_height(id,h));
    if (!clock_timer_editor()) keyboard_hide();
    return;
  }
  if (id == WIN_SCREENSHOT) { screenshot_tap(x,y,w,h); return; }
  if (id == WIN_COLOR_METER) { color_meter_tap(x,y,w,h); return; }
  if (id == WIN_TOOL_LOG) {
    bool editing = tool_log_editor() != NULL;
    tool_log_tap(x,y,w,keyboard_content_height(id,h));
    if (editing && !tool_log_editor()) keyboard_hide();
    return;
  }
  if (id == WIN_QUICK_LAUNCH) {
    quick_launch_tap(x,y,w,keyboard_content_height(id,h));
    if (!window_get(id)->open) keyboard_hide();
    return;
  }
  if (id == WIN_INPUT) { keyboard_panel_tap(x,y,w,h); return; }
  if (id == WIN_CLIPBOARD_HISTORY) {
    clipboard_view_tap(x,y,w,keyboard_content_height(id,h));
    if (!window_get(id)->open) keyboard_hide();
    return;
  }
  if (id == WIN_CHARACTERS) {
    character_view_tap(x,y,w,keyboard_content_height(id,h));
    return;
  }
  if (id == WIN_POWER_ACTIONS) { power_panel_tap(x,y,w); return; }
  if (id == WIN_PROVIDER) { provider_tap(x,y,w,h); return; }
  if (id == WIN_ACCOUNT) {
    if (control_contains(local_accounts_button(w),x,y)) monitor_open_local_accounts();
    else if (control_contains(mail_account_button(w),x,y)) app_view_open_mail_settings();
    else if (android_account_available() && control_contains((struct ControlRect){22,227,w-44,36},x,y))
      android_account_open();
    return;
  }
  if (id == WIN_DEVELOPMENT) { development_tap(x,y,w,h); return; }
  if (id == WIN_OTA) { ota_view_tap(x,y,w,h); return; }
  if (id == WIN_INSTALL) { install_view_tap(x,y,w,h); return; }
  if (id == WIN_BLUETOOTH) {
    bluetooth_tap(x,y,w,h);
    if (!bluetooth_editing()) keyboard_hide();
    return;
  }
  if (id == WIN_HARDWARE) {
    hardware_tap(x,y,w,keyboard_content_height(id,h));
    if (!hardware_search_editor()) keyboard_hide();
    return;
  }
  if (id == WIN_SVN) { svn_tap(x,y,w,h); return; }
  if (id == WIN_GIT_STATUS) {
    git_view_tap(x,y,w,h,key_modifiers&MOD_SHIFT);
    if (!git_view_editor()) keyboard_hide();
    return;
  }
  if (id == WIN_PRINT) { print_view_tap(x,y,w,h); return; }
  if (id == WIN_VIDEO) {
    video_view_tap(x,y,w,h);
    if (!video_view_editor()) keyboard_hide();
    return;
  }
  if (id == WIN_MEDIA) {
    media_view_tap(x,y,w,h);
    if (!media_view_editor()) keyboard_hide();
    return;
  }
  if (id == WIN_VNC_SHARE) { vnc_share_tap(x,y,w); return; }
  if (id == WIN_YOURDESK_HOST) { yourdesk_host_tap(x,y,w,h); if (!yourdesk_host_editing()) keyboard_hide(); return; }
  if (remote_viewer(id)) {
    remote_viewer_tap(remote_viewer(id),x,y,w,h);
    if (!remote_viewer_editing(remote_viewer(id))) keyboard_hide();
    return;
  }
  if (id == WIN_FILE_TRANSFERS) { files_transfers_tap(x,y,w,h); return; }
  if (id == WIN_FILE_PICKER) {
    file_picker_tap(x,y,w,h);
    if (!file_picker_editor()) keyboard_hide();
    return;
  }
  if (id == WIN_APP_REVIEW) { app_review_tap(x,y,w,h); return; }
  if (id == WIN_DESKTOP_NAME) { shell_desktop_name_tap(x,y,w); return; }
  if (id == WIN_THREAD_OPTIONS) {
    thread_options_tap(x,y,w);
    if (!thread_options_editor()) keyboard_hide();
    return;
  }
  if (id == WIN_TEXT_EDITOR) { text_editor_tap(x,y,w,h,key_modifiers&MOD_SHIFT); return; }
  if (id == WIN_MEMORY) {
    memory_view_tap(x,y,w,keyboard_content_height(id,h));
    if (!memory_view_editor()) keyboard_hide();
    return;
  }
  if (id == WIN_FILES) {
    bool toggle = key_modifiers & (MOD_CTRL|MOD_COMMAND), range = key_modifiers & MOD_SHIFT;
    if ((!toggle && !range && files_drag_press(x,y,w,h)) || files_selection_tap(x,y,w,h,toggle,range)) {
      keyboard_hide();
    } else {
      files_window_tap(x,y,w,h);
      if (!files_editor()) keyboard_hide();
    }
    return;
  }
  if (id == WIN_MONITOR) {
    bool search = monitor_search_editor() != NULL;
    monitor_tap(x,y,w,h);
    if (search && !monitor_search_editor()) keyboard_hide();
    return;
  }
  if (id == WIN_PLANS) {
    bool answering = plan_question_open(), editing = plan_editor() != NULL;
    plan_view_tap(x,y,w,plan_visible_height(h));
    if ((answering && !plan_question_open()) || (editing && !plan_editor())) keyboard_hide();
    return;
  }
  if (id == WIN_NOTIFICATIONS) { notification_view_tap(x,y,w,h); return; }
  if (id == WIN_USAGE) {
    if (control_contains(usage_refresh_button(w),x,y)) usage_request(desktop_conversation_draft());
    else {
      for (enum UsageTab i=USAGE_LATEST;i<USAGE_TAB_COUNT;++i) {
        if (!control_contains(usage_tab(w,i),x,y)) continue;
        usage_selected = i;
        desktop_invalidate();
        break;
      }
    }
    return;
  }
  if(id==WIN_BROWSER){browser_press(x,y,w,h);return;}
  if (id == WIN_VAULT) {
    vault_view_tap(x,y,w,h);
    if (!vault_view_editing()) keyboard_hide();
    return;
  }
  if(id==WIN_TERMINAL){
    if (terminal_settings_hit(x,y,w)) {
      const struct Window *p=window_get(id);
      memset(&context,0,sizeof context);
      context.target=WIN_TERMINAL;
      context.width=windows_width(); context.height=windows_height();
      context.open=context_layout(&context.root,p->x+2+x-160,p->y+36+TERMINAL_TAB_STRIP);
      desktop_invalidate();
      return;
    }
    if (terminal_pane_menu_hit(x,y,w)) {
      const struct Window *p = window_get(id);
      open_terminal_menu(p->x+2+x-24,p->y+36+TERMINAL_TAB_STRIP,windows_width(),windows_height(),true);
      return;
    }
    if (terminal_tab_tap(x,y,w)) { keyboard_hide(); return; }
    if (terminal_rename_tap(x,y,w)) {
      if (!terminal_rename_editor()) keyboard_hide();
      return;
    }
    enum TerminalBarAction bar=terminal_bar_tap(x,y,w);
    if (bar!=BAR_IGNORE) {
      if (bar==BAR_DO_COPY || bar==BAR_DO_PASTE) clipboard_action(bar==BAR_DO_PASTE);
      return;
    }
    if (terminal_find_tap(x,y,w)) {
      if (!terminal_find_editor()) keyboard_hide();
      return;
    }
    if (terminal_font_hit(x,y,w)) {
      const struct Window *p = window_get(id);
      open_terminal_menu(p->x+2+x-24,p->y+36+y+16,windows_width(),windows_height(),false);
      return;
    }
    if (terminal_directory_tap(x,y,w) || terminal_export_tap(x,y,w)) {
      keyboard_hide();
      return;
    }
    if (terminal_body_tap(x,y,w,h)) return;
    switch (terminal_tool_at(x,y,w)) {
    case TERMINAL_SCROLL_UP: terminal_scroll(false,5); break;
    case TERMINAL_SCROLL_DOWN: terminal_scroll(false,-5); break;
    case TERMINAL_COPY_OR_INTERRUPT:
      if (terminal_has_selection()) clipboard_action(false);
      else terminal_interrupt(false);
      break;
    case TERMINAL_KEYBOARD: keyboard_toggle(); break;
    case TERMINAL_TOOLS_END:
      if (y >= TERMINAL_TAB_STRIP && y < TERMINAL_CONTENT_TOP &&
          x < w/2 && terminal_fd(false) < 0) terminal_open(false,NULL);
      break;
    }
    return;
  }
  if (window_is_content(id)) {
    app_view_bind(id);
    app_view_tap(x, y, w, h);
    return;
  }
  if (id == WIN_WIFI) {
    network_focus = -1;
    if (!wifi_setup && net_page == NET_SAVED) {
      if (!wifi_saved_tap(x,y,w,h)) { wifi_saved_close(); net_page=NET_OVERVIEW; network_focus=3; }
      desktop_invalidate();
      return;
    }
    if (!wifi_setup && net_page == NET_LOOKUP) {
      if (!network_lookup_tap(x,y,w,keyboard_content_height(id,h))) hide_network_lookup();
      else if (!network_lookup_editor()) keyboard_hide();
      desktop_invalidate();
      return;
    }
    if (!wifi_setup && net_page == NET_FIREWALL) {
      if (!firewall_view_tap(x,y,w,h)) { net_page=NET_OVERVIEW; network_focus=5; }
      if (!firewall_view_editor()) keyboard_hide();
      desktop_invalidate();
      return;
    }
    if (!wifi_setup && net_page!=NET_OVERVIEW) {
      if (control_contains(network_back_box,x,y)) net_page=NET_OVERVIEW;
      else if (control_contains(detail_footer(w,h,true),x,y)) show_network_lookup();
      else if (control_contains(detail_footer(w,h,false),x,y))
        network_facts(net_page==NET_CABLE ? &network.cable : &network.wifi,net_page!=NET_CABLE,w,h,true);
      else for (int i=0;i<(*network.wifi.name ? 3 : 2);++i)
        if (control_contains(detail_tab(w,i),x,y)) net_page=detail_pages[i];
    } else if (!wifi_setup) {
      if (control_contains(network_card(w,false),x,y)) net_page=NET_CABLE;
      else if (control_contains(network_card(w,true),x,y)) net_page=NET_WIFI;
      else if (control_contains(network_action(w,h,0),x,y)) wifi_setup_page(true);
      else if (control_contains(network_action(w,h,1),x,y)) show_saved_networks();
      else if (control_contains(network_action(w,h,2),x,y)) show_network_lookup();
      else if (control_contains(network_action(w,h,3),x,y)) show_firewall();
      else for (int i=0;i<overview_rows(h);++i) {
        const struct WifiNearby *ap=wifi_nearby_at(i);
        if (ap && *network.wifi.name && control_contains(nearby_preview(w,i),x,y)) {
          wifi_setup_page(true); wifi_choose_network(ap->name); break;
        }
      }
    } else {
      const char *name=NULL;
      if (wifi_nearby_tap(x,y,w,keyboard_content_height(id,h),&name)) {
        if (name) wifi_choose_network(name); else wifi_focus=WIFI_NEARBY;
      } else for (enum WifiControl item=WIFI_MODE;item<WIFI_CONTROLS;++item) {
        if (!control_contains(wifi_form_box(item,w),x,y) || !wifi_focus_enabled(item)) continue;
        wifi_focus=item;
        if (!wifi_editing()) { keyboard_hide(); wifi_setting_action(item); }
        break;
      }
    }
    input_caret_reset();
    desktop_invalidate();
  } else if(id==WIN_VOLUME){
    if(control_contains(volume_devices_button(w),x,y)) {
      volume_focus = VOLUME_DEVICES;
      linux_open_panel(WIN_AUDIO_DEVICES);
    } else volume_controls_tap(x,y,w,52,&volume_focus);
  } else if(id==WIN_DISPLAY){
    if (display_page == DISPLAY_IDLE_SETTINGS) {
      if (!screen_idle_panel_tap(x,y,w)) display_page = DISPLAY_MAIN;
      desktop_invalidate();
    } else if (display_page == DISPLAY_COLORS) {
      if (!display_color_panel_tap(x,y,w)) display_page = DISPLAY_MAIN;
      desktop_invalidate();
    } else if (display_page == DISPLAY_MAGNIFIER_PAGE) {
      if (!magnifier_panel_tap(x,y,w)) display_page = DISPLAY_MAIN;
      desktop_invalidate();
    } else if (display_page == DISPLAY_MOTION_PAGE) {
      if (!display_motion_panel_tap(x,y,w)) display_page = DISPLAY_MAIN;
      desktop_invalidate();
    } else if (display_page == DISPLAY_NIGHT_LIGHT_PAGE) {
      if (!night_light_panel_tap(x,y,w)) display_page = DISPLAY_MAIN;
      desktop_invalidate();
    } else if (display_page == DISPLAY_TEXT_PAGE) {
      if (!display_text_panel_tap(x,y,w)) display_page = DISPLAY_MAIN;
      desktop_invalidate();
    } else if (display_page == DISPLAY_WALLPAPER_PAGE) {
      if (!wallpaper_panel_tap(x,y,w)) display_page = DISPLAY_MAIN;
      desktop_invalidate();
    } else if (display_page == DISPLAY_THEME_PAGE) {
      if (!theme_panel_tap(x,y,w,h)) display_page = DISPLAY_MAIN;
      desktop_invalidate();
    } else if (display_page == DISPLAY_GPU_PAGE) {
      if (!display_gpu_panel_tap(x,y,w)) display_page = DISPLAY_MAIN;
      desktop_invalidate();
    } else if (y<DISPLAY_HEADER) {
      if (control_contains(control_detail_back(16),x,y)) display_action(DISPLAY_BACK);
    } else if (y>=h-DISPLAY_FOOTER) {
      if (control_contains(display_done_box(w,h),x,y)) display_action(DISPLAY_DONE);
      else if (display_scroll_limit(w,h)) {
        if (control_contains(display_stats_box(w,h),x,y)) display_action(DISPLAY_STATS);
        int step=h-DISPLAY_HEADER-DISPLAY_FOOTER;
        if (control_contains(control_quick_button(16,h-40),x,y)) display_scroll_to(display_scroll-step,w,h);
        if (control_contains(control_quick_button(62,h-40),x,y)) display_scroll_to(display_scroll+step,w,h);
        desktop_invalidate();
      }
    } else {
      y+=display_scroll;
      int top=display_info_top(w);
      if (display_brightness>=0 && inside(x,y,12,BRIGHTNESS_Y-20,w-24,40)) {
        display_focus=DISPLAY_BRIGHTNESS;
        drag_brightness_to(x,w);
      } else if (graphics_can_retry() && control_contains(display_info_retry_button(w,top),x,y))
        display_action(DISPLAY_GRAPHICS_RETRY);
      else if (control_contains(display_info_gpu_button(w,top),x,y)) display_action(DISPLAY_GPU);
      else for (unsigned i=0;i<DISPLAY_ACTION_COUNT;++i)
        if (control_contains(display_button(i,w),x,y)) { display_action(i); break; }
    }
  } else if (id == WIN_MOUSE) {
    mouse_settings_panel_tap(x,y,w);
  } else if (id == WIN_TOUCHPAD) {
    touchpad_settings_panel_tap(x,y,w);
  } else if (id == WIN_MOUSE_KEYS) {
    mouse_keys_panel_tap(x,y,w);
  } else if (id == WIN_STARTUP_APPS) {
    startup_apps_panel_tap(x,y,w);
  } else if (id == WIN_POWER) {
    if (control_contains(battery_health_button(),x,y)) monitor_open_battery();
    else if (control_contains(battery_profile_button(),x,y)) linux_open_panel(WIN_POWER_PROFILE);
  } else if (id == WIN_SETTINGS) {
    shell_settings_tap(x,y,w,h);
  } else if (option_panel(id)) {
    option_hit(id,x,y,w,h);
  } else if (id == WIN_APPS) {
    int ah = h + 65;
    bool searching = app_search_editor() != NULL;
    if (!app_opened() || y + 65 < ah - 150 || y + 65 >= ah - 80) {
      app_click(x + SIDE, y + 65, w + SIDE, ah);
      if (searching && !app_search_editor()) keyboard_hide();
    }
  } else if (id == WIN_CONSOLE) {
    if (console_run_hit(x+SIDE,y+65,w+SIDE,h+65))
      console_submit();
  }
}
static bool editable(enum WinId id) {
  switch (id) {
  case WIN_SETTINGS: return shell_settings_port_editor() != NULL;
  case WIN_CALCULATOR: return true;
  case WIN_PROVIDER: return provider_editing();
  case WIN_INSTALL: return install_view_editing();
  case WIN_WIFI:
    return linux_network_name_editor() || (wifi_setup && wifi_editing()) ||
           (net_page==NET_FIREWALL && firewall_view_editor());
  case WIN_BLUETOOTH: return bluetooth_editing();
  case WIN_MONITOR: return monitor_editing() || monitor_search_editor();
  case WIN_TERMINAL: return true;
  case WIN_TEXT_EDITOR: return text_editor_editing();
  case WIN_VAULT: return vault_view_editing();
  case WIN_YOURDESK_HOST: return yourdesk_host_editing();
  case WIN_VNC_VIEWER: case WIN_YOURDESK: return remote_viewer_editing(remote_viewer(id));
  default: return desktop_clipboard_editor() != NULL;
  }
}
bool linux_keyboard_text_focused(void) { return editable(window_focus()); }

static const char *copy_value(enum WinId id) {
  if (id==WIN_NONE) {
    const char *selected=desktop_chat_selection();
    if (selected) return selected;
  }
  switch (id) {
  case WIN_SETTINGS: return shell_settings_port_editor();
  case WIN_CALCULATOR: return calculator_copy_text();
  case WIN_CHARACTERS: return character_view_copy_text();
  case WIN_VAULT: return vault_view_copy_text();
  case WIN_VNC_VIEWER: case WIN_YOURDESK: return remote_viewer_copy_text(remote_viewer(id));
  case WIN_PROVIDER: return provider_copy_text();
  case WIN_INSTALL: return install_view_copy_text();
  case WIN_WIFI:
    if (net_page==NET_FIREWALL) return firewall_view_editor();
    return net_page==NET_LOOKUP ? network_lookup_copy_text() : wifi_setup && wifi_focus==WIFI_SSID ? ssid : NULL;
  case WIN_MONITOR: return monitor_copy_text();
  default: return desktop_clipboard_editor();
  }
}
static bool clipboard_can_copy(enum WinId id) {
  if (id == WIN_TEXT_EDITOR) return text_editor_has_selection();
  if (id == WIN_TERMINAL && terminal_has_selection()) return true;
  const char *value = copy_value(id);
  return value && *value;
}
static bool host_paste_pending;
static enum WinId host_paste_window;
static uint64_t host_paste_deadline;
static void paste_text(enum WinId id,char text[CLIPBOARD_CAPACITY]) {
  if (id == WIN_SETTINGS) {
    shell_settings_port_paste(text);
  } else if (id == WIN_INSTALL) {
    install_view_paste(text);
  } else if (id == WIN_WIFI && net_page==NET_FIREWALL) {
    firewall_view_paste(text);
  } else if (id == WIN_CALCULATOR) {
    calculator_paste(text);
  } else if (remote_viewer(id)) {
    if (!remote_viewer_paste_name(remote_viewer(id),text)) input_paste_line(text,character);
  } else if (id == WIN_VAULT) {
    vault_view_paste(text);
  } else if (id == WIN_TERMINAL && terminal_input_editor()) {
    char *end = text + strcspn(text, "\r\n");
    *end = 0;
    char line[CLIPBOARD_CAPACITY] = "";
    clipboard_append(line, sizeof line, text);
    for (char *p = line; *p; ++p) if (*p == '\t') *p = ' ';
    desktop_clipboard_paste(line);
    explicit_bzero(line, sizeof line);
  } else if (id == WIN_TERMINAL) {
    terminal_paste(text);
  } else if (id == WIN_TEXT_EDITOR) {
    char clean[CLIPBOARD_CAPACITY] = "";
    desktop_discard_input();
    clipboard_append(clean,sizeof clean,text);
    text_editor_insert(clean);
    explicit_bzero(clean,sizeof clean);
  } else if (desktop_clipboard_editor()) {
    if (id == WIN_WIFI && net_page == NET_LOOKUP) text[strcspn(text,"\r\n\t")] = 0;
    desktop_clipboard_paste(text);
  } else if (id == WIN_WIFI && wifi_setup && wifi_focus==WIFI_SSID) {
    text[strcspn(text, "\r\n\t")] = 0;
    size_t old=strlen(ssid);
    clipboard_append(ssid, sizeof ssid, text);
    if (strlen(ssid)!=old) explicit_bzero(pass,sizeof pass);
  } else {
    input_paste_line(text, character);
  }
  input_caret_reset();
  desktop_invalidate();
}
static bool clipboard_can_paste(enum WinId id) {
  return clipboard_has_text() || (id==WIN_NONE && desktop_chat_can_paste_file());
}
static void clipboard_action(bool paste) {
  enum WinId id = window_focus();
  if (paste && !editable(id)) return;
  if (paste && id==WIN_NONE && !desktop_official_agent() && desktop_chat_paste_file()) {
    host_paste_pending=false;
    return;
  }
  if (!paste) {
    if (id == WIN_TERMINAL && !terminal_rename_editor() && terminal_has_selection()) {
      char text[CLIPBOARD_CAPACITY];
      if (terminal_copy_selection(text, sizeof text)) clipboard_copy(text);
      explicit_bzero(text, sizeof text);
    } else if (id == WIN_TEXT_EDITOR) text_editor_copy(false);
    else clipboard_copy(copy_value(id));
    return;
  }
  if (linux_host_fullscreen_supported()) {
    host_paste_pending = true;
    host_paste_window = id;
    host_paste_deadline = hal.millis() + 1000;
    send_frame((char)HOST_CLIPBOARD_FRAME, "");
    return;
  }
  char text[CLIPBOARD_CAPACITY];
  if (clipboard_paste(text)) paste_text(id,text);
  explicit_bzero(text,sizeof text);
}
void linux_host_clipboard_paste(const char *value) {
  if (!host_paste_pending) return;
  host_paste_pending = false;
  enum WinId id = window_focus();
  if (id != host_paste_window || hal.millis() > host_paste_deadline ||
      screen_guard_active() || power_waiting() || !editable(id)) return;
  char text[CLIPBOARD_CAPACITY] = "";
  clipboard_append(text,sizeof text,value);
  if (*text || clipboard_paste(text)) paste_text(id,text);
  explicit_bzero(text,sizeof text);
}
enum KeyboardTool { KEYBOARD_LANGUAGE, KEYBOARD_VOICE, KEYBOARD_EMOJI, KEYBOARD_HISTORY,
                    KEYBOARD_COPY, KEYBOARD_PASTE, KEYBOARD_SETTINGS, KEYBOARD_HIDE, KEYBOARD_TOOLS };
static const struct {
  enum Icon icon;
  unsigned title;
} keyboard_tools[] = {
  {IC_GLOBE,T_input_method}, {IC_MIC,T_voice}, {IC_SMILE,T_keyboard_emoji},
  {IC_PASTE,T_clipboard_history}, {IC_COPY,T_clipboard_copy}, {IC_PASTE,T_clipboard_paste},
  {IC_SETTINGS,T_keyboard_settings}, {IC_KEYBOARD,T_hint_hide_keyboard}
};
static const char *keyboard_tool_label(enum KeyboardTool tool) {
  if (tool==KEYBOARD_LANGUAGE) return desktop_keyboard_method(desktop_input_option());
  return tr(tool==KEYBOARD_HIDE ? T_keyboard_hide_short : keyboard_tools[tool].title);
}
/* 切換輸入法是全域操作，只有候選預覽與表情輸入需要編輯焦點。 */
static bool keyboard_composer(void) {
  return !screen_guard_active() && (desktop_clipboard_editor() ||
         (window_focus()==WIN_TEXT_EDITOR && text_editor_editing()));
}
static void keyboard_tool_layout(int w,int bar,enum WinId focus,struct ControlRect boxes[KEYBOARD_TOOLS]) {
  memset(boxes,0,KEYBOARD_TOOLS*sizeof *boxes);
  bool edit=editable(focus), composer=keyboard_composer();
  bool enabled[]={!screen_guard_active(),focus==WIN_NONE && (desktop_agent() || desktop_simple()),
                  composer && focus!=WIN_CHARACTERS,edit && focus!=WIN_CLIPBOARD_HISTORY,
                  edit && clipboard_can_copy(focus),edit && clipboard_can_paste(focus),true,true};
  int inset=keyboard_inset(w), right=w-inset-6;
  for (int i=KEYBOARD_TOOLS-1;i>KEYBOARD_LANGUAGE;--i) {
    if (!enabled[i]) continue;
    int width=28;
    if (w>=900 && i!=KEYBOARD_COPY && i!=KEYBOARD_PASTE)
      width=32+text_width(keyboard_tool_label(i));
    if (right-width<inset+68) continue;
    boxes[i]=(struct ControlRect){right-width,bar+KEYBOARD_TOP_INSET,width,KEYBOARD_TOOL_HEIGHT};
    right-=width+4;
  }
  if (enabled[KEYBOARD_LANGUAGE]) boxes[KEYBOARD_LANGUAGE]=(struct ControlRect){inset+30,bar+KEYBOARD_TOP_INSET,
                                                   bound(right-inset-36,28,186),KEYBOARD_TOOL_HEIGHT};
}
static int keyboard_tool_at(int x,int y,int w,int bar,struct ControlRect *target) {
  struct ControlRect boxes[KEYBOARD_TOOLS];
  keyboard_tool_layout(w,bar,window_focus(),boxes);
  for (int i = 0; i < KEYBOARD_TOOLS; ++i) {
    if (!control_contains(boxes[i],x,y)) continue;
    *target = boxes[i];
    return i;
  }
  return -1;
}
static bool context_field(enum WinId id, int x, int y, int w, int h) {
  switch (id) {
  case WIN_CALCULATOR: return calculator_input_hit(x,y,w);
  case WIN_QUICK_LAUNCH: return quick_launch_input_hit(x,y,w);
  case WIN_INPUT:
    if (keyboard_page != KEYBOARD_SHORTCUTS || !shortcut_settings_input_hit(x,y-keyboard_header(w),w)) return false;
    keyboard_tabs_focused = false;
    return true;
  case WIN_CLIPBOARD_HISTORY: return clipboard_view_input_hit(x,y,w);
  case WIN_CHARACTERS:
    if (!character_view_input_hit(x,y,w)) return false;
    character_view_tap(x,y,w,h);
    return true;
  case WIN_REPLY_QUESTION: return reply_question_input_hit(x,y,w,keyboard_content_height(id,h));
  case WIN_FOLLOWUPS: return desktop_followup_editor() && x>=16 && x<w-16 && y>=12 &&
                            y<keyboard_content_height(id,h)-83;
  case WIN_DESKTOP_NAME: return shell_desktop_name_field_hit(x,y,w);
  case WIN_THREAD_OPTIONS: return thread_options_field_hit(x,y,w);
  case WIN_FILES: return files_focus_input(x,y,w);
  case WIN_VIDEO: return video_view_focus_input(x,y,w);
  case WIN_MEDIA: return media_view_focus_input(x,y,w);
  case WIN_YOURDESK_HOST: return yourdesk_host_focus_input(x,y,w);
  case WIN_VNC_VIEWER: case WIN_YOURDESK: return remote_viewer_focus_input(remote_viewer(id),x,y,w);
  case WIN_FILE_PICKER: return file_picker_focus_input(x,y,w);
  case WIN_TEXT_EDITOR: return text_editor_context_field(x,y,w,h);
  case WIN_MEMORY: return memory_view_focus_input(x,y,w,keyboard_content_height(id,h));
  case WIN_PROVIDER: return provider_focus_input(x, y, w);
  case WIN_INSTALL: return install_view_focus_input(x, y, w);
  case WIN_MONITOR: return monitor_focus_input(x, y, w);
  case WIN_HARDWARE: return hardware_focus_input(x,y,w);
  case WIN_TOOL_LOG: return tool_log_input_hit(x,y,w);
  case WIN_BLUETOOTH: return bluetooth_focus_input(x,y);
  case WIN_WIFI:
    if (!wifi_setup && net_page == NET_LOOKUP) return network_lookup_focus_input(x,y,w);
    if (!wifi_setup && net_page == NET_FIREWALL) return firewall_view_focus_input(x,y,w);
    if (!wifi_setup) return false;
    if (control_contains(wifi_form_box(WIFI_SSID,w),x,y)) wifi_focus=WIFI_SSID;
    else if (control_contains(wifi_form_box(WIFI_PASSWORD,w),x,y)) wifi_focus=WIFI_PASSWORD;
    else return false;
    return true;
  case WIN_TERMINAL:
    return terminal_rename_field(x,y,w) || terminal_pane_focus_at(x,y,w,h) || terminal_find_field(x,y,w);
  case WIN_VAULT: return vault_view_focus_input(x,y,w);
  case WIN_CONSOLE: return x > 20 && x < w - 45 && y >= h - 90 && y < h - 48;
  case WIN_APPS:
    return app_opened() ? x > 20 && x < w - 24 && y >= h - 150 && y < h - 80
                        : app_search_field(x+SIDE,y+65,w+SIDE);
  case WIN_PLANS:
    return plan_input_hit(x,y,w,plan_visible_height(h));
  default: return false;
  }
}
static bool context_hit;
static bool remote_pointer_uncovered(int x,int y) {
  return !linux_control_hints_blocked(x,y,windows_width(),windows_height()) &&
         windows_minimized_at(x,y,NULL) == WIN_NONE;
}
static bool focus_context(enum WinId id, int x, int y, int w, int h) {
  if (window_is_content(id)) {
    const struct Window *p = window_get(id);
    if (!remote_pointer_uncovered(p->x+2+x,p->y+36+y)) return false;
    app_view_bind(id);
    return app_view_secondary_tap(x,y,w,h);
  }
  if (id == WIN_BROWSER) {
    const struct Window *p = window_get(id);
    return remote_pointer_uncovered(p->x+2+x,p->y+36+y) && browser_pointer_context(x,y,w,h);
  }
  if (remote_viewer(id) && !remote_viewer_editing(remote_viewer(id))) {
    const struct Window *p=window_get(id);
    return remote_pointer_uncovered(p->x+2+x,p->y+36+y) && remote_viewer_context(remote_viewer(id),x,y,w,h);
  }
  context.file_tab = id == WIN_FILES && files_tab_context_hit(x,y,w);
  context.folder = id == WIN_FILES && !context.file_tab && files_folder_context(x,y-FILES_TAB_STRIP,w,h-FILES_TAB_STRIP,
                                                           &context.folder_edge);
  context.files = id == WIN_FILES && !context.file_tab && !context.folder && files_context(x,y-FILES_TAB_STRIP,w,h-FILES_TAB_STRIP);
  context.terminal_tab = id == WIN_TERMINAL ? terminal_tab_context(x,y,w) : 0;
  context_hit = context.file_tab || context.folder || context.files || context.terminal_tab || context_field(id,x,y,w,h);
  return context_hit;
}
static struct FolderMenuEntry context_folder_entry(const struct ContextPanel *panel, int row) {
  if (panel == &context.child)
    return (struct FolderMenuEntry){context.menu.actions[context.group][row],FOLDER_MENU_DIRECT};
  return context.menu.rows[row];
}
static unsigned context_caption(const struct ContextPanel *panel, int row) {
  if (context.thread) return thread_menu_caption(row);
  if (context.network_menu) return network_menu_items[net_menu_item(panel,row)].title;
  if (context.desktop) return desktop_menu[row].title;
  if (context.chat.message) {
    if (row == 0 && context.chat.has_trace) return T_tool_log_message_action;
    if (row == context_rows(panel)-1) return T_chat_copy_reference;
    return row > context.chat.has_trace ? T_chat_branch_edit_prompt : T_chat_branch_message;
  }
  if (context.file_tab) {
    if (row == FILE_TAB_PIN) return files_tab_context_pinned() ? T_files_unpin_tab : T_files_pin_tab;
    static const unsigned captions[FILE_TAB_ACTIONS] = {
      [FILE_TAB_DUPLICATE]=T_files_duplicate_tab,[FILE_TAB_CLOSE]=T_hint_close_tab,
      [FILE_TAB_CLOSE_OTHERS]=T_files_close_other_tabs,[FILE_TAB_CLOSE_LEFT]=T_files_close_left_tabs,
      [FILE_TAB_CLOSE_RIGHT]=T_files_close_right_tabs,[FILE_TAB_REOPEN]=T_files_reopen_tab,
      [FILE_TAB_MOVE_LEFT]=T_terminal_move_tab_left,[FILE_TAB_MOVE_RIGHT]=T_terminal_move_tab_right,
      [FILE_TAB_MOVE_FIRST]=T_files_move_first,[FILE_TAB_MOVE_LAST]=T_files_move_last,
    };
    return captions[row];
  }
  if (context.terminal_font) {
    static const unsigned captions[] = {T_terminal_font_smaller,T_terminal_font_reset,T_terminal_font_larger};
    return captions[row];
  }
  if (context.terminal_pane_menu) {
    if (!row) return terminal_pane_zoomed() ? T_terminal_pane_restore : T_terminal_pane_zoom;
    return row == 1 ? T_terminal_pane_swap : T_terminal_pane_move_new;
  }
  if (context.title) {
    if (browser_tools_child(panel)) return browser_action_caption((enum BrowserAction)row);
    if (virtual_desktop_child(panel)) return (unsigned)row == windows_desktop_count() ? T_virtual_desktop_new : T_virtual_desktop;
    if (panel == &context.child) return window_tiles[row].title;
    if (context_title_submenu(row) == BROWSER_TOOLS_SUBMENU) return T_browser_tools;
    if (context_title_submenu(row) == WINDOW_DESKTOP_SUBMENU) return T_virtual_desktop_move;
    static const unsigned captions[] = {T_window_move,T_window_resize,T_window_maximize,
                                        T_window_minimize,T_window_pin,T_window_tile,T_window_swap,T_window_undo_layout,T_window_redo_layout,T_window_close};
    enum WindowAction action = context_window_action(row);
    if (action == WINDOW_ACTION_ZOOM && window_get(context.target)->placement != WINDOW_FLOATING)
      return T_window_restore;
    if (action == WINDOW_ACTION_PIN && window_get(context.target)->pinned) return T_window_unpin;
    return captions[action];
  }
  if (context.folder) {
    struct FolderMenuEntry entry = context_folder_entry(panel,row);
    return entry.group ? group_captions[entry.group] : folder_caption(entry.action);
  }
  if (context.files) {
    enum FileAction action = context_file_action(panel,row);
    if (action==FILE_ACTIONS) return T_files_menu_more;
    if (action==FILE_OPEN_ENTRY) return T_open;
    if (action==FILE_PREVIEW_ENTRY) return T_display_text_preview;
    return action == FILE_FAVORITE ? files_favorite_caption(false) : file_captions[action];
  }
  if (terminal_mark_child(panel)) {
    static const unsigned captions[] = {T_terminal_mark_add,T_terminal_mark_previous,
                                        T_terminal_mark_next,T_terminal_mark_clear};
    if (row == TERMINAL_MARK_TOGGLE && terminal_mark_is_manual()) return T_terminal_mark_remove;
    return captions[row];
  }
  if (terminal_clear_child(panel)) {
    static const unsigned captions[] = {T_terminal_clear_screen,T_terminal_clear_scrollback,T_terminal_clear_all};
    return captions[row];
  }
  if (context.target == WIN_TERMINAL && row >= 2) {
    static const unsigned captions[] = {T_terminal_show_directory,T_terminal_duplicate_directory,
                                        T_terminal_clear_output,T_terminal_marks,T_terminal_font_size,T_terminal_export,
                                        T_terminal_export_selection,T_terminal_layout_save,
                                        T_terminal_layout_open,T_terminal_move_tab_left,
                                        T_terminal_move_tab_right,T_terminal_rename_tab};
    return captions[row-2];
  }
  return row == 0 ? T_clipboard_copy : T_clipboard_paste;
}
static const char *context_shortcut(const struct ContextPanel *panel,int row) {
  if (context.file_tab && !files_tab_history_rows() && row==FILE_TAB_PIN) return "Ctrl+Shift+P";
  if (context.terminal_pane_menu) return row ? "" : "Alt+Shift+Z";
  if (terminal_clear_child(panel) && row == TERMINAL_CLEAR_SCROLLBACK) return "Ctrl+Shift+K";
  if (context.network_menu) return "";
  if (context.files) {
    const char *key=file_menu_style[context_file_action(panel,row)].key;
    return key ? key : "";
  }
  if (!context.title) {
    if (panel == &context.root && context.target == WIN_TERMINAL && context.terminal_tab) {
      if (row == TERMINAL_CONTEXT_MOVE_LEFT) return "Ctrl+Shift+PgUp";
      if (row == TERMINAL_CONTEXT_MOVE_RIGHT) return "Ctrl+Shift+PgDn";
      if (row == TERMINAL_CONTEXT_RENAME_TAB) return "Ctrl+Shift+R";
    }
    return "";
  }
  if (panel == &context.child) return browser_tools_child(panel) || virtual_desktop_child(panel)
    ? "" : window_tiles[row].shortcut;
  unsigned group = context_title_submenu(row);
  if (group == BROWSER_TOOLS_SUBMENU || group == WINDOW_DESKTOP_SUBMENU) return "";
  switch (context_window_action(row)) {
  case WINDOW_ACTION_MOVE: return "Alt+F7";
  case WINDOW_ACTION_RESIZE: return "Alt+F8";
  case WINDOW_ACTION_UNDO: return "Ctrl+Super+Z";
  case WINDOW_ACTION_REDO: return "Ctrl+Super+Y";
  case WINDOW_ACTION_SWAP: return "Ctrl+Super+X";
  case WINDOW_ACTION_PIN: return "Ctrl+Super+T";
  case WINDOW_ACTION_CLOSE: return "Alt+F4";
  default: break;
  }
  return "";
}
static const char *context_label(const struct ContextPanel *panel,int row) {
  if (context.file_tab && files_tab_history_rows()) return files_tab_history_label(row);
  return context.choices.count ? context.choices.labels[row] : tr(context_caption(panel,row));
}
static bool context_layout(struct ContextPanel *panel, int x, int y) {
  *panel = (struct ContextPanel){.selected=-1};
  int rows = context_rows(panel), width = CONTEXT_WIDTH, header = context_header(panel);
  bool quick = context.thread && thread_menu_quick();
  if (quick) width=188;
  int available=context.height;
  // 長選單在工具列下方捲動，避免放開滑鼠時覆蓋原本的選取列。
  if (context.choices.count && !context.choices.above && available-y>=header+CONTEXT_PAD+4+3*context_row_height())
    available-=y;
  if (context.choices.above && y>header+CONTEXT_PAD+8+3*context_row_height())
    available=y-4;
  panel->visible = (available-header-CONTEXT_PAD-4)/context_row_height();
  if (panel->visible <= 0 || !rows) return false;
  if (panel->visible > rows) panel->visible = rows;
  if (context.choices.count || context.thread || context.network_menu || context.title || context.folder || context.files || context.file_tab || context.chat.message ||
      context.desktop || context.target == WIN_TERMINAL) {
    for (int i = 0; i < rows; ++i) {
      int inset = context.choices.count || context.thread || context.network_menu || context.files || context.folder || context.file_tab || context.desktop ? 60 : 24;
      if (menu_disclosure(panel,i)) inset += 24;
      if (context.folder && context_folder_entry(panel,i).group) inset += 16;
      if (context.title && (panel == &context.child || context_title_submenu(i)))
        inset += 23;
      if (terminal_context_submenu(panel,i)) inset += 23;
      const char *shortcut = context_shortcut(panel,i);
      if (*shortcut) inset += text_width(shortcut)+14;
      int needed = text_width(context_label(panel,i))+inset;
      if (needed > width) width = needed;
    }
  }
  if (context.network_menu && width < 266) width=266;
  if ((context.choices.count || context.folder) && panel == &context.root) {
    int title = text_width(context.choices.count ? tr(context.choices.title) : files_folder_label())+24;
    if (title > context.width/2) title = context.width/2;
    if (title > width) width = title;
  }
  if (panel->visible < rows) {
    width += CONTEXT_SCROLL_WIDTH;
    scroll_bar_show(&panel->scroll,hal.millis());
  }
  if (width > context.width-4) width = context.width-4;
  if (panel == &context.child) {
    int left = context.root.box.x;
    int right = context.width-x;
    if (right < width+2 && (left >= width+2 || left > right)) x = left-width;
  }
  int height = header+panel->visible*context_row_height()+CONTEXT_PAD;
  if (quick) {
    x-=width;
    if (y+height+2>context.height) y-=height+40;
  }
  panel->box = (struct ControlRect){bound(x,2,context.width-width-2),
                                  bound(y,2,context.height-height-2),width,height};
  return true;
}
void linux_chat_choices(const struct ChatChoices *choices,int x,int y,int w,int h) {
  if (!choices->choose || choices->count<1 || choices->count>CHAT_CHOICE_LIMIT) return;
  memset(&context,0,sizeof context);
  context.choices=*choices;
  context.width=w; context.height=h; context.target=WIN_NONE;
  context.open=context_layout(&context.root,x,y);
  if (context.open && choices->selected>=0 && choices->selected<choices->count) {
    if (choices->above)
      context.root.box.y=bound(y-context.root.box.h-4,2,h-context.root.box.h-2);
    context.root.selected=choices->selected;
    context.root.first=bound(choices->selected-context.root.visible/2,0,choices->count-context.root.visible);
  }
  desktop_invalidate();
}
void linux_close_chat_choices(void) {
  if (context.choices.count && context.open) {
    context.open=false;
    desktop_invalidate();
  }
}
bool linux_thread_menu(int x,int y,int w,int h) {
  memset(&context,0,sizeof context);
  context.thread=true;
  context.width=w; context.height=h; context.target=WIN_NONE;
  context.open=context_layout(&context.root,x,y);
  if (context.open) context.root.selected=0;
  desktop_invalidate();
  return context.open;
}
void linux_network_context(int x,int w,int h) {
  if (windows_switcher_active() || windows_adjusting() || windows_splitting()) return;
  memset(&context,0,sizeof context);
  refresh_network(false);
  context.network_menu=true;
  context.width=w; context.height=h; context.target=window_focus();
  context.open=context_layout(&context.root,x-132,4);
  desktop_invalidate();
}
bool linux_context_menu(int x, int y, int w, int h) {
  windows_size(w, h);
  if (windows_switcher_active()) return true;
  if (windows_locker_overlay(x,y)) return true;
  windows_locker_close();
  if (windows_adjusting() || windows_splitting()) { windows_cancel_move(); return true; }
  context.choices.count=0;
  context.thread = context.network_menu = context.open = context.files = context.folder = context_hit = false;
  context.terminal_tab = 0;
  context.terminal_font = context.terminal_pane_menu = context.file_tab = false;
  context.trash = context.desktop = false;
  context.chat = (struct ChatMessageTarget){0};
  enum WindowContext hit = windows_context(x,y,focus_context);
  context.title = hit == WINDOW_CONTEXT_TITLE;
  if (hit == WINDOW_CONTEXT_CONTENT && (window_focus() == WIN_BROWSER || window_is_content(window_focus()))) return true;
  if (hit == WINDOW_CONTEXT_CONTENT && !context_hit) return false;
  if (hit == WINDOW_CONTEXT_NONE) {
    if (desktop_mode() == HOME_DESKTOP && !linux_control_hints_blocked(x,y,w,h) &&
        !shell_workbench_focus_prompt(x,y,w,h)) context.desktop = true;
    else if (window_focus() != WIN_NONE ||
             (!desktop_edit_hit(x,y) && !desktop_chat_message_at(x,y,&context.chat))) return false;
  }
  context.target = window_focus();
  context.group = FOLDER_MENU_DIRECT;
  context.width = w;
  context.height = h;
  if (context.file_tab) {
    y = window_get(WIN_FILES)->y+36+FILES_TAB_STRIP-2;
  } else if (context.folder) {
    files_folder_menu(&context.menu);
    x = window_get(WIN_FILES)->x+2+context.folder_edge;
  } else if (context.files) {
    context.trash = files_in_trash();
    context.favorite = files_can_transfer(FILE_FAVORITE);
    context.open_with = !context.trash && files_can_transfer(FILE_OPEN_WITH);
    context.git_status = !context.trash && files_can_transfer(FILE_GIT_STATUS);
    context.print = !context.trash && files_can_transfer(FILE_PRINT);
    context.group_selection = !context.trash && files_can_transfer(FILE_GROUP_SELECTION);
    context.link_target = files_can_transfer(FILE_SHOW_LINK_TARGET);
    context.folder_transfer = !context.trash && files_can_transfer(FILE_COPY_TO);
    context.paste_link = files_can_transfer(FILE_PASTE_LINK);
    context.create_manifest = !context.trash && files_can_transfer(FILE_CREATE_MANIFEST);
    prepare_file_menu();
  }
  if (!context_layout(&context.root,x,y)) return false;
  context.open = true;
  input_caret_reset();
  return true;
}
static void open_terminal_menu(int x,int y,int w,int h,bool panes) {
  memset(&context,0,sizeof context);
  context.target = WIN_TERMINAL;
  context.width = w;
  context.height = h;
  context.terminal_font = !panes;
  context.terminal_pane_menu = panes;
  context.open = context_layout(&context.root,x,y);
  input_caret_reset();
  desktop_invalidate();
}
static void open_window_title_menu(enum WinId id) {
  if (file_picker_belongs_to(id)) {
    window_open(WIN_FILE_PICKER);
    id = WIN_FILE_PICKER;
  }
  const struct Window *p = window_get(id);
  shell_menu_close();
  files_drag_cancel();
  terminal_scroll_cancel();
  keyboard_hide();
  memset(&context,0,sizeof context);
  context.title = true;
  context.target = id;
  context.width = windows_width();
  context.height = windows_height();
  context.open = context_layout(&context.root,p->x+14,p->y+35);
  if (context.open) context.root.selected = 0;
  input_caret_reset();
  desktop_invalidate();
}
static void open_files_sidebar_menu(void) {
  const struct Window *p = window_get(WIN_FILES);
  struct ControlRect target;
  int w = p->w-4, h = p->h-40-FILES_TAB_STRIP, edge;
  if (!files_sidebar_focus_rect(w,h,&target) ||
      !files_folder_context(target.x+target.w/2,target.y+target.h/2,w,h,&edge)) return;
  shell_menu_close();
  keyboard_hide();
  memset(&context,0,sizeof context);
  context.target = WIN_FILES;
  context.folder = true;
  context.width = windows_width();
  context.height = windows_height();
  files_folder_menu(&context.menu);
  int y = p->y+36+FILES_TAB_STRIP+target.y+target.h/2;
  context.open = context_layout(&context.root,p->x+2+edge,y);
  input_caret_reset();
  desktop_invalidate();
}
static void open_file_tab_menu(void) {
  const struct Window *window = window_get(WIN_FILES);
  struct ControlRect tab;
  if (!files_tab_context_anchor(window->w-4,&tab)) return;
  shell_menu_close();
  keyboard_hide();
  memset(&context,0,sizeof context);
  context.target = WIN_FILES;
  context.file_tab = true;
  context.width = windows_width();
  context.height = windows_height();
  context.open = context_layout(&context.root,window->x+2+tab.x,window->y+36+tab.y+tab.h);
  input_caret_reset();
  desktop_invalidate();
}
static enum FolderAction files_sidebar_shortcut(unsigned key,bool shortcut,bool shift,bool alt) {
  if ((shortcut && !alt && key == KEY_I) || (!shortcut && alt && (key == KEY_ENTER || key == KEY_KP_ENTER)))
    return FOLDER_INFO;
  if (alt) return FOLDER_ACTIONS;
  if (!shortcut) {
    if (key == KEY_F2) return FOLDER_RENAME;
    if (key == KEY_DELETE) return FOLDER_TRASH;
  } else {
    switch (key) {
    case KEY_ENTER: case KEY_KP_ENTER: if (!shift) return FOLDER_TAB; break;
    case KEY_COPY: return FOLDER_COPY;
    case KEY_CUT: return FOLDER_CUT;
    case KEY_PASTE: return shift ? FOLDER_PASTE_KEEP_BOTH : FOLDER_PASTE;
    case KEY_D: if (!shift) return FOLDER_DUPLICATE; break;
    default: break;
    }
  }
  return FOLDER_ACTIONS;
}
static bool context_tile_enabled(int row) {
  enum WindowPlacement placement = window_tiles[row].placement;
  return window_tiles[row].pair ? windows_pair_available(context.target,placement == WINDOW_TOP) :
                                 window_can_place(context.target,placement);
}
static bool context_enabled(const struct ContextPanel *panel, int row) {
  if (row < 0 || row >= context_rows(panel)) return false;
  if (context.choices.count) return !(context.choices.headings & (1u<<row));
  if (context.thread) return thread_menu_available();
  if (context.network_menu) return true;
  if (context.files) {
    enum FileAction action=context_file_action(panel,row);
    return action==FILE_ACTIONS ? context.file_count[1]!=0 : files_can_transfer(action);
  }
  if (context.desktop) return !window_get(WIN_FILE_PICKER)->open && !window_get(WIN_INSTALL)->open &&
      (row != DESKTOP_OPEN_FOLDER || desktop_folder_available());
  if (context.chat.message) return desktop_chat_message_available(&context.chat,row == 0 && context.chat.has_trace);
  if (context.file_tab) return files_tab_context_can((enum FileTabAction)row);
  if (context.terminal_font) return terminal_font_can((enum TerminalFontAction)row);
  if (context.terminal_pane_menu) return terminal_pane_split() && (row < 2 || terminal_can_open_tab());
  if (terminal_mark_child(panel)) return terminal_mark_can((enum TerminalMarkAction)row);
  if (terminal_clear_child(panel)) return terminal_clear_can((enum TerminalClearAction)row);
  unsigned terminal_submenu = terminal_context_submenu(panel,row);
  if (terminal_submenu == TERMINAL_MARK_SUBMENU) return terminal_mark_can(TERMINAL_MARK_TOGGLE);
  if (terminal_submenu == TERMINAL_CLEAR_SUBMENU) return terminal_clear_can(TERMINAL_CLEAR_SCREEN);
  if (context.title) {
    if (browser_tools_child(panel)) return browser_action_can((enum BrowserAction)row);
    if (virtual_desktop_child(panel)) {
      if ((unsigned)row == windows_desktop_count()) return windows_desktop_count() < VIRTUAL_DESKTOP_LIMIT && windows_desktop_switch_available();
      return window_can_move_to_desktop(context.target,(unsigned)row+1);
    }
    if (panel == &context.child) return context_tile_enabled(row);
    if (context_title_submenu(row) == WINDOW_DESKTOP_SUBMENU) return windows_desktop_switch_available();
    if (context_title_submenu(row) == BROWSER_TOOLS_SUBMENU) {
      for (enum BrowserAction action = 0; action < BROWSER_ACTIONS; ++action)
        if (browser_action_can(action)) return true;
      return false;
    }
    if (context_window_action(row) == WINDOW_ACTION_UNDO) return windows_can_undo_layout(context.target);
    if (context_window_action(row) == WINDOW_ACTION_REDO) return windows_can_redo_layout(context.target);
    if (context_window_action(row) == WINDOW_ACTION_SWAP) return windows_swap_available(context.target);
    if (context_title_submenu(row) != WINDOW_TILE_SUBMENU) return true;
    for (int i=0;i<(int)(sizeof window_tiles/sizeof *window_tiles);++i)
      if (context_tile_enabled(i)) return true;
    return false;
  }
  if (context.folder) {
    struct FolderMenuEntry entry = context_folder_entry(panel,row);
    if (!entry.group) return files_folder_can(entry.action);
    for (int i = 0; i < context.menu.group_count[entry.group]; ++i)
      if (files_folder_can(context.menu.actions[entry.group][i])) return true;
    return false;
  }
  if (context.target == WIN_TERMINAL && (row == TERMINAL_CONTEXT_FONT || row == TERMINAL_CONTEXT_RENAME_TAB)) return true;
  if (context.target == WIN_TERMINAL && (row == TERMINAL_CONTEXT_MOVE_LEFT || row == TERMINAL_CONTEXT_MOVE_RIGHT))
    return terminal_can_move_tab(context.terminal_tab,row == TERMINAL_CONTEXT_MOVE_RIGHT);
  if (context.target == WIN_TERMINAL && row >= TERMINAL_CONTEXT_LAYOUT_SAVE)
    return terminal_layout_available();
  if (context.target == WIN_TERMINAL && row >= TERMINAL_CONTEXT_EXPORT)
    return terminal_can_export(row == TERMINAL_CONTEXT_EXPORT_SELECTION);
  if (context.target == WIN_TERMINAL && row >= 2)
    return terminal_can_use_directory() && (row == 2 || terminal_can_open_tab());
  return row == 0 ? clipboard_can_copy(context.target) : clipboard_can_paste(context.target);
}
bool linux_context_menu_active(void) {
  return context.open && window_focus() == context.target;
}
void linux_context_dismiss(void) { context.open = false; }
static struct ContextPanel *context_panel_at(int x, int y) {
  if (context.group && control_contains(context.child.box,x,y)) return &context.child;
  return control_contains(context.root.box,x,y) ? &context.root : NULL;
}
static int context_row_hit(const struct ContextPanel *panel, int x, int y) {
  int row = list_view_hit(context_list(panel),x,y);
  return row < 0 ? -1 : panel->first+row;
}
static void context_draw_panel(const struct ContextPanel *panel) {
  struct ControlRect box = panel->box;
  struct ListView list = context_list(panel);
  int radius=theme_drawing_spec(theme_drawing()).window_radius;
  theme_shadow(box.x,box.y,box.w,box.h,radius);
  rounded(box.x,box.y,box.w,box.h,radius,CONTROL_BOUNDARY);
  rounded(box.x+1,box.y+1,box.w-2,box.h-2,radius-1,MENU_SURFACE);
  if (context.network_menu && panel==&context.root) {
    bool wireless=network.wifi.carrier || !*network.cable.name;
    const struct NetLink *link=wireless ? &network.wifi : &network.cable;
    linux_icon(wireless ? IC_NET_WIFI : IC_NET_ETHERNET,box.x+16,box.y+19,28,ACCENT,0);
    const char *name=wireless ? "Wi-Fi" : tr(T_net_cable);
    row_label_pixels(box.x+57,box.y+8,box.w-70,26,name,INK,linux_font_pixels(18),false);
    row_label(box.x+57,box.y+35,box.w-70,22,link_state(link,wireless),DIM,1,false);
    rect(box.x+1,list.area.y-3,box.w-2,1,LINE);
  }
  if ((context.choices.count || context.folder) && panel == &context.root) {
    row_label(box.x+12,box.y+CONTEXT_PAD,box.w-24,FOLDER_MENU_HEADER,
              context.choices.count ? tr(context.choices.title) : files_folder_label(),DIM,1,false);
    rect(box.x+12,list.area.y-1,box.w-24,1,LINE);
  }
  for (int i = 0; i < list.rows; ++i) {
    int row = panel->first+i;
    struct ControlRect r = list_view_row(list,i);
    bool enabled = context_enabled(panel,row);
    bool parent = panel == &context.root && context.group && context.parent == row;
    bool selected=enabled && (panel->selected==row || parent);
    unsigned ink=enabled ? INK : DIM;
    bool danger=(context.thread && thread_menu_icon(row)==IC_DELETE) || (context.files && context_file_action(panel,row)==FILE_TRASH) ||
        (context.folder && !context_folder_entry(panel,row).group &&
         (context_folder_entry(panel,row).action==FOLDER_TRASH || context_folder_entry(panel,row).action==FOLDER_EMPTY_TRASH));
    if (danger && enabled) ink=DANGER_INK;
    if (selected) rounded(r.x,r.y+1,r.w,r.h-2,6,danger ? DANGER_SURFACE : TINT);
    int left = 7, right = 7;
    if (context.choices.count) {
      if (context.choices.headings & (1u<<row)) {
        if (i) rect(r.x+6,r.y,r.w-12,1,LINE);
        row_label_pixels(r.x+8,r.y,r.w-16,r.h,context.choices.labels[row],DIM,linux_font_pixels(14),false);
        continue;
      }
      if (context.choices.checked & (1u<<row)) linux_icon(IC_CHECK,r.x+7,r.y+(r.h-18)/2,18,ACCENT,0);
      left=32;
    }
    if (context.thread && thread_menu_quick()) left=16;
    else if (context.thread || context.desktop) {
      linux_icon(context.thread ? thread_menu_icon(row) : desktop_menu[row].icon,r.x+7,r.y+(r.h-18)/2,18,enabled ? ACCENT : DIM,0);
      left = 32;
    }
    if (context.folder) {
      struct FolderMenuEntry entry = context_folder_entry(panel,row);
      if (panel == &context.root && i &&
          folder_action_group(entry.action) != folder_action_group(context.menu.rows[row-1].action))
        rect(r.x+7,r.y,r.w-14,1,LINE);
      enum Icon icon = entry.group ? group_icons[entry.group] : folder_icons[entry.action];
      if (!entry.group && entry.action == FOLDER_TOGGLE) icon = files_folder_expanded() ? IC_UP : IC_DOWN;
      if (!entry.group && entry.action == FOLDER_FAVORITE) icon = IC_BOOKMARK;
      linux_icon(icon,r.x+7,r.y+(r.h-18)/2,18,enabled ? ACCENT : DIM,0);
      left = 32;
      if (entry.group) {
        linux_icon(IC_FORWARD,r.x+r.w-21,r.y+(r.h-14)/2,14,enabled ? ACCENT : DIM,0);
        right = 24;
      }
    }
    if (context.file_tab) {
      static const enum Icon icons[FILE_TAB_ACTIONS] = {
        [FILE_TAB_DUPLICATE]=IC_COPY,[FILE_TAB_CLOSE]=IC_CLOSE,[FILE_TAB_CLOSE_OTHERS]=IC_CLOSE,
        [FILE_TAB_CLOSE_LEFT]=IC_BACK,[FILE_TAB_CLOSE_RIGHT]=IC_FORWARD,[FILE_TAB_REOPEN]=IC_RESTORE,[FILE_TAB_PIN]=IC_PIN,
        [FILE_TAB_MOVE_LEFT]=IC_BACK,[FILE_TAB_MOVE_RIGHT]=IC_FORWARD,
        [FILE_TAB_MOVE_FIRST]=IC_PATH_BACK,[FILE_TAB_MOVE_LAST]=IC_PATH_FORWARD,
      };
      if (!files_tab_history_rows() && (row == FILE_TAB_REOPEN || row == FILE_TAB_MOVE_LEFT) && i) rect(r.x+7,r.y,r.w-14,1,LINE);
      linux_icon(files_tab_history_rows() ? IC_RESTORE : icons[row],r.x+7,r.y+(r.h-18)/2,18,enabled ? ACCENT : DIM,0);
      left = 32;
    }
    if (context.files || context.network_menu) {
      enum FileAction action=context.files ? context_file_action(panel,row) : FILE_ACTIONS;
      enum Icon icon=context.files ? file_menu_style[action].icon : network_menu_items[net_menu_item(panel,row)].icon;
      if (context.files && panel==&context.root && i &&
          (action==FILE_COPY || action==FILE_RENAME || action==FILE_TRASH || action==FILE_INFO))
        rect(r.x+5,r.y,r.w-10,1,LINE);
      linux_icon(icon,r.x+10,r.y+(r.h-20)/2,20,ink,0);
      left=42;
      if (menu_disclosure(panel,row)) {
        linux_icon(IC_PATH_FORWARD,r.x+r.w-23,r.y+(r.h-16)/2,16,DIM,0);
        right=30;
      }
    }
    if (browser_tools_child(panel)) {
      static const enum Icon icons[BROWSER_ACTIONS] = {
        [BROWSER_DOWNLOADS]=IC_FOLDER, [BROWSER_UPLOAD]=IC_UPLOAD, [BROWSER_IMAGE]=IC_IMAGE,
        [BROWSER_COPY]=IC_COPY, [BROWSER_PASTE]=IC_PASTE,
      };
      linux_icon(icons[row],r.x+7,r.y+(r.h-18)/2,18,enabled ? ACCENT : DIM,0);
      left = 32;
    } else if (virtual_desktop_child(panel)) {
      linux_icon(IC_DISPLAY,r.x+7,r.y+(r.h-18)/2,18,enabled ? ACCENT : DIM,0);
      if ((unsigned)row+1 == window_desktop(context.target))
        linux_icon(IC_CHECK,r.x+r.w-23,r.y+(r.h-16)/2,16,DIM,0);
      left = 32;
      right = 24;
    } else if (context.title && panel == &context.child) {
      enum WindowPlacement tile = window_tiles[row].placement;
      bool left_side = tile == WINDOW_LEFT || tile == WINDOW_TOP_LEFT || tile == WINDOW_BOTTOM_LEFT;
      bool bottom = tile == WINDOW_BOTTOM_LEFT || tile == WINDOW_BOTTOM_RIGHT || tile == WINDOW_BOTTOM;
      bool wide = tile == WINDOW_TOP || tile == WINDOW_BOTTOM;
      bool side = tile == WINDOW_LEFT || tile == WINDOW_RIGHT;
      int x = r.x+7, y = r.y+(r.h-16)/2;
      rounded(x,y,20,16,3,enabled ? ACCENT : DIM);
      rounded(x+1,y+1,18,14,2,ROW_SURFACE);
      if (tile == WINDOW_CENTER) rect(x+5,y+4,10,8,enabled ? ACCENT : DIM);
      else if (tile == WINDOW_TOP_TWO_THIRDS || tile == WINDOW_BOTTOM_TWO_THIRDS)
        rect(x+2,y+(tile == WINDOW_TOP_TWO_THIRDS ? 2 : 6),16,8,enabled ? ACCENT : DIM);
      else if (tile >= WINDOW_TOP_THIRD && tile <= WINDOW_BOTTOM_THIRD)
        rect(x+2,y+2+4*(tile-WINDOW_TOP_THIRD),16,3,enabled ? ACCENT : DIM);
      else if (tile == WINDOW_LEFT_TWO_THIRDS || tile == WINDOW_RIGHT_TWO_THIRDS)
        rect(x+(tile == WINDOW_LEFT_TWO_THIRDS ? 2 : 8),y+2,10,12,enabled ? ACCENT : DIM);
      else if (tile >= WINDOW_LEFT_THIRD && tile <= WINDOW_RIGHT_THIRD)
        rect(x+2+6*(tile-WINDOW_LEFT_THIRD),y+2,4,12,enabled ? ACCENT : DIM);
      else rect(x+(left_side || wide ? 2 : 11),y+(bottom ? 9 : 2),wide ? 16 : 7,side ? 12 : 5,
           enabled ? ACCENT : DIM);
      if (window_tiles[row].pair)
        rect(x+(wide ? 2 : 11),y+(wide ? 9 : 2),wide ? 16 : 7,side ? 12 : 5,DIM);
      if (i && (tile == WINDOW_TOP_THIRD || tile == WINDOW_LEFT_TWO_THIRDS || tile == WINDOW_LEFT_THIRD || tile == WINDOW_CENTER || window_tiles[row].title == T_window_tile_top_left || window_tiles[row].title == T_window_tile_top ||
                window_tiles[row].title == T_window_pair_columns)) rect(r.x+7,r.y,r.w-14,1,LINE);
      left = 34;
    } else if ((context.title && panel == &context.root && context_title_submenu(row)) ||
               terminal_context_submenu(panel,row)) {
      linux_icon(IC_FORWARD,r.x+r.w-21,r.y+(r.h-14)/2,14,enabled ? ACCENT : DIM,0);
      right = 24;
    }
    const char *shortcut = context_shortcut(panel,row);
    if (*shortcut) {
      int width = text_width(shortcut);
      if (r.w > left+right+width+20) {
        row_label(r.x+r.w-right-width,r.y,width,r.h,shortcut,DIM,1,false);
        right += width+10;
      }
    }
    char desktop_label[DESKTOP_LABEL_BYTES];
    const char *title = context_label(panel,row);
    if (virtual_desktop_child(panel) && (unsigned)row < windows_desktop_count()) {
      windows_desktop_label((unsigned)row+1,desktop_label);
      title = desktop_label;
      int space=text_width(title)+12;
      windows_desktop_icons((unsigned)row+1,r.x+left+space,r.y,r.w-left-right-space,r.h,ink);
    }
    row_label(r.x+left,r.y,r.w-left-right,r.h,title,ink,1,false);
  }
  scroll_bar_draw(context_bar(panel),&panel->scroll);
}
static void context_draw(void) {
  if (!linux_context_menu_active()) return;
  linux_protect_retained_regions();
  context_draw_panel(&context.root);
  if (context.group) context_draw_panel(&context.child);
}
static void context_enter_group(int row,unsigned group) {
  struct ControlRect root = context.root.box;
  struct ListView list = context_list(&context.root);
  struct ControlRect anchor = list_view_row(list,row-context.root.first);
  context.parent = context.root.selected = row;
  context.group = group;
  if (!context_layout(&context.child,root.x+root.w,anchor.y-CONTEXT_PAD))
    context.group = FOLDER_MENU_DIRECT;
  desktop_invalidate();
}
static void context_close_group(void) {
  if (!context.group) return;
  context.group = FOLDER_MENU_DIRECT;
  context.root.selected = context.parent;
  desktop_invalidate();
}
static void context_folder_action(enum FolderAction action) {
  context.open = false;
  files_folder_action(action);
  keyboard_hide();
  desktop_invalidate();
}
static void context_activate(struct ContextPanel *panel, int row) {
  if (!context_enabled(panel,row)) return;
  if (context.thread || context.choices.count) {
    context.open=false;
    if (context.choices.count) context.choices.choose(row); else thread_menu_activate(row);
    desktop_invalidate();
    return;
  }
  unsigned terminal_submenu = terminal_context_submenu(panel,row);
  if (menu_disclosure(panel,row)) {
    unsigned group=context.files ? FILE_MORE_SUBMENU : NETWORK_ADVANCED_SUBMENU;
    if (context.group==group) context_close_group(); else context_enter_group(row,group);
    return;
  }
  if (context.network_menu) {
    enum NetworkMenuItem item=net_menu_item(panel,row);
    if (window_get(WIN_WIFI)->open) linux_wifi_close();
    linux_wifi_open();
    if (item==NET_MENU_SETUP) wifi_setup_page(true);
    else {
      if (wifi_setup) wifi_setup_page(false);
      if (item==NET_MENU_DETAILS) {
        net_page=network.wifi.carrier || !*network.cable.name ? NET_WIFI : NET_CABLE;
        refresh_network(true);
      } else if (item==NET_MENU_TEST) show_network_lookup();
      else if (item==NET_MENU_SAVED) show_saved_networks();
      else if (item==NET_MENU_FIREWALL) show_firewall();
    }
  } else if (context.desktop) {
    if (row == DESKTOP_ADD_WIDGET) desktop_widget_gallery_open(context.root.box.x,context.root.box.y);
    else if (row == DESKTOP_WALLPAPER) linux_open_wallpaper();
    else if (row == DESKTOP_OPEN_FOLDER) desktop_folder_open();
    else if (row == DESKTOP_THEME) linux_open_theme();
    else desktop_folder_refresh();
  }
  else if (context.chat.message) {
    if (row == 0 && context.chat.has_trace) tool_log_open_message(context.chat.message);
    else if (row == context_rows(panel)-1) desktop_chat_copy_reference(&context.chat);
    else desktop_chat_fork(&context.chat,row > context.chat.has_trace);
  }
  else if (context.file_tab) {
    files_tab_context_run((enum FileTabAction)row);
    keyboard_hide();
  } else if (context.terminal_font) terminal_font_change((enum TerminalFontAction)row);
  else if (context.terminal_pane_menu) {
    enum TerminalPaneAction action = row == 2 ? TERMINAL_PANE_MOVE : row == 1 ? TERMINAL_PANE_SWAP :
      terminal_pane_zoomed() ? TERMINAL_PANE_RESTORE : TERMINAL_PANE_ZOOM;
    terminal_pane_action(action,0);
    keyboard_hide();
  }
  else if (terminal_mark_child(panel)) terminal_mark_action((enum TerminalMarkAction)row);
  else if (terminal_clear_child(panel)) terminal_clear_output((enum TerminalClearAction)row);
  else if (terminal_submenu) {
    if (context.group == terminal_submenu) context_close_group();
    else context_enter_group(row,terminal_submenu);
    return;
  } else if (context.title) {
    if (browser_tools_child(panel)) browser_action_run((enum BrowserAction)row);
    else if (virtual_desktop_child(panel)) {
      if ((unsigned)row == windows_desktop_count()) window_move_to_new_desktop(context.target);
      else window_move_to_desktop(context.target,(unsigned)row+1);
    }
    else if (panel == &context.child) {
      enum WindowPlacement placement = window_tiles[row].placement;
      if (window_tiles[row].pair) {
        if (windows_pair_pick(context.target,placement == WINDOW_TOP)) keyboard_hide();
      } else window_place(context.target,placement);
    } else {
      unsigned group = context_title_submenu(row);
      if (group) {
        if (context.group == group) context_close_group();
        else context_enter_group(row,group);
        return;
      }
      windows_title_action(context.target,context_window_action(row));
      if (windows_adjusting()) keyboard_hide();
    }
  } else if (context.folder) {
    struct FolderMenuEntry entry = context_folder_entry(panel,row);
    if (entry.group) {
      if (context.group == entry.group) context_close_group();
      else context_enter_group(row,entry.group);
      return;
    }
    context_folder_action(entry.action);
    return;
  } else if (context.files) files_transfer(context_file_action(panel,row));
  else if (context.target == WIN_TERMINAL && row >= 2) {
    if (row == TERMINAL_CONTEXT_FONT) {
      open_terminal_menu(panel->box.x,panel->box.y,context.width,context.height,false);
      return;
    }
    if (row == TERMINAL_CONTEXT_RENAME_TAB) terminal_rename_open();
    else if (row == TERMINAL_CONTEXT_MOVE_LEFT || row == TERMINAL_CONTEXT_MOVE_RIGHT)
      terminal_move_tab(context.terminal_tab,row == TERMINAL_CONTEXT_MOVE_RIGHT);
    else if (row >= TERMINAL_CONTEXT_LAYOUT_SAVE) terminal_layout_action(row == TERMINAL_CONTEXT_LAYOUT_SAVE);
    else if (row >= TERMINAL_CONTEXT_EXPORT) terminal_export(row == TERMINAL_CONTEXT_EXPORT_SELECTION);
    else terminal_directory_action(row == 3);
    keyboard_hide();
  } else clipboard_action(row == 1);
  context.open = false;
  desktop_invalidate();
}
static bool context_tap(int x, int y) {
  if (!linux_context_menu_active()) { context.open = false; return false; }
  struct ContextPanel *panel = context_panel_at(x,y);
  if (panel) {
    size_t first = (size_t)panel->first;
    if (scroll_bar_press(context_bar(panel),&panel->scroll,x,y,hal.millis(),&first)) {
      if (panel == &context.root) context_close_group();
      panel->first = (int)first;
      panel->selected = -1;
      desktop_invalidate();
    } else {
      int row = context_row_hit(panel,x,y);
      context_activate(panel,row);
    }
    return true;
  }
  context.open = false;
  desktop_invalidate();
  return false;
}
static bool context_key(unsigned key, bool down) {
  if (!linux_context_menu_active()) { context.open = false; return false; }
  if (context.title && (key == KEY_LEFT_SHIFT || key == KEY_RIGHT_SHIFT)) return true;
  if (context.folder) {
    if (key == KEY_LEFT_CTRL || key == KEY_RIGHT_CTRL || key == KEY_LEFT_SUPER || key == KEY_RIGHT_SUPER)
      return true;
    if ((key_modifiers & (MOD_CTRL|MOD_COMMAND)) && !(key_modifiers & MOD_ALT) &&
        (key == KEY_PASTE || (!(key_modifiers & MOD_SHIFT) && (key == KEY_COPY || key == KEY_CUT)))) {
      enum FolderAction action = key == KEY_COPY ? FOLDER_COPY : key == KEY_CUT ? FOLDER_CUT : FOLDER_PASTE;
      if (action == FOLDER_PASTE && (key_modifiers & MOD_SHIFT) && files_folder_can(FOLDER_PASTE_KEEP_BOTH))
        action = FOLDER_PASTE_KEEP_BOTH;
      if (down && files_folder_can(action)) context_folder_action(action);
      return true;
    }
  }
  struct ContextPanel *panel = context.group ? &context.child : &context.root;
  if (key == KEY_UP || key == KEY_DOWN || key == KEY_HOME || key == KEY_END) {
    if (down) {
      int count = context_rows(panel);
      bool backwards = key == KEY_UP || key == KEY_END;
      int step = backwards ? count-1 : 1;
      int row = panel->selected;
      if (row < 0 || key == KEY_HOME || key == KEY_END) row = backwards ? 0 : count-1;
      for (int i = 0; i < count; ++i) {
        row = (row + step) % count;
        if (!context_enabled(panel,row)) continue;
        panel->selected = row;
        int first = bound(panel->first,row-panel->visible+1,row);
        if (first != panel->first) {
          panel->first = first;
          scroll_bar_show(&panel->scroll,hal.millis());
        }
        desktop_invalidate();
        break;
      }
    }
    return true;
  }
  if (key == KEY_ENTER || key == KEY_KP_ENTER) {
    if (down) {
      context_activate(panel,panel->selected);
      if (!linux_context_menu_active() || windows_adjusting()) panel_activation_key = key;
    }
    return true;
  }
  if (context.group && (key == KEY_ESCAPE || key == KEY_LEFT)) {
    if (down) context_close_group();
    return true;
  }
  if ((context.files || context.network_menu || context.folder || context.title || context.target == WIN_TERMINAL) && key == KEY_RIGHT) {
    int row = panel->selected;
    if (down && panel == &context.root && row >= 0 &&
        (menu_disclosure(panel,row) || (context.title && context_title_submenu(row)) ||
         (context.folder && context.menu.rows[row].group) || terminal_context_submenu(panel,row)))
      context_activate(panel,row);
    return true;
  }
  if (down) {
    context.open = false;
    desktop_invalidate();
    if (key == KEY_ESCAPE) panel_activation_key = key;
  }
  return key == KEY_ESCAPE;
}
int linux_edit_target(void) {
  enum WinId id = window_focus();
  return id == WIN_APPS ? 1 : id == WIN_CONSOLE ? 2 : 0;
}
static const struct {
  enum WinId window;
  enum Icon icon;
  unsigned title;
} desktop_tools[] = {
  {WIN_PROVIDER, IC_SETTINGS, T_provider_title},
  {WIN_TOOL_LOG, IC_TOOL_LOG, T_tool_log_title},
};
enum { DESKTOP_TOOL_COUNT = sizeof desktop_tools / sizeof *desktop_tools };
static struct ControlRect desktop_tool_box(int index,int side,int height) {
  return control_quick_button(index ? side-58 : 18,height-56);
}
void linux_draw_desktop_toolbar(int side,int height) {
  enum WinId selected = window_focus();
  control_card(9,height-68,side-18,61);
  row_label(67,height-64,side-133,52,tr(T_agent),INK,1,false);
  for (int i=0; i<DESKTOP_TOOL_COUNT; ++i)
    control_icon_action(desktop_tool_box(i,side,height),desktop_tools[i].icon,desktop_tools[i].title,
                        desktop_tools[i].window == selected);
}
static bool desktop_toolbar_tap(int x,int y,int side,int height) {
  for (int i=0; i<DESKTOP_TOOL_COUNT; ++i) {
    if (!control_contains(desktop_tool_box(i,side,height),x,y)) continue;
    enum WinId selected = desktop_tools[i].window;
    if (selected == WIN_TOOL_LOG) tool_log_open();
    else linux_open_panel(selected);
    keyboard_hide();
    return true;
  }
  return false;
}
static bool surface_menu_covers_hints(void) {
  return shell_menu_active() || linux_context_menu_active() || windows_switcher_active() ||
         windows_adjusting() || windows_splitting();
}
bool linux_control_hints_blocked(int x,int y,int w,int h) {
  if (window_fullscreen_id() != WIN_NONE) return windows_switcher_active();
  return surface_menu_covers_hints() || notification_banner_contains(x,y,w) ||
         windows_locker_overlay(x,y) ||
         (keyboard_shown && control_contains(keyboard_frame(w,h),x,y)) ||
         ((!desktop_simple() || windows_desktop_showing()) && shell_dock_contains(x,y,w,h));
}
unsigned linux_overlay_control_hint(int x,int y,int w,int h,struct ControlRect *target) {
  if (windows_switcher_active())
    return windows_switcher_close_hit(x,y,target) ? T_window_switcher_close : 0;
  if (window_fullscreen_id() != WIN_NONE || surface_menu_covers_hints()) return 0;
  if (windows_locker_overlay(x,y)) return windows_locker_hint(x,y,target);
  struct ControlRect f=keyboard_frame(w,h);
  if (keyboard_shown && control_contains(f,x,y)) {
    if (y>=f.y+KEYBOARD_BAR_HEIGHT) return 0;
    int button=keyboard_tool_at(x-f.x,y-f.y,f.w,0,target);
    if (button<0) return 0;
    target->x+=f.x;
    target->y+=f.y;
    return keyboard_tools[button].title;
  }
  return notification_banner_dismiss_hit(x,y,w,target) ? T_notification_hide_banner : 0;
}
static bool remote_pointer_drag_allowed(void) {
  return !windows_switcher_active() && !windows_adjusting() &&
         !windows_splitting() && !shell_menu_active() && !linux_context_menu_active() && !power_waiting() &&
         !screen_guard_active() && !screenshot_selecting() && !color_meter_selecting();
}
bool linux_dock_drag_press(int x,int y,int w,int h) {
  return remote_pointer_drag_allowed() && !notification_banner_contains(x,y,w) &&
    (!keyboard_visible() || !control_contains(keyboard_frame(w,h),x,y)) && shell_dock_drag_press(x,y,w,h);
}
bool linux_remote_pointer_drag(int x,int y,bool down) {
  const enum WinId focus=window_focus();
  struct RemoteViewer *remote=remote_viewer(focus);
  if (remote) {
    if (!remote_pointer_drag_allowed()) { remote_viewer_cancel_input(remote); return false; }
    const struct Window *p=window_get(focus);
    return remote_viewer_drag(remote,x-p->x-2,y-p->y-36,p->w-4,p->h-40,down);
  }
  if (focus!=WIN_BROWSER || !remote_pointer_drag_allowed()) {
    browser_pointer_cancel();
    return false;
  }
  const struct Window *p = window_get(WIN_BROWSER);
  return browser_pointer_drag(x-p->x-2,y-p->y-36,p->w-4,p->h-40,down);
}
bool linux_window_motion(int x, int y, bool down, int w, int h) {
  if (!remote_pointer_drag_allowed()) {
    if (share_drag.active) linux_share_cancel();
    files_drag_cancel();
  } else if (share_motion(x,y,down,w,h)) return true;
  if (volume_drag!=WIN_NONE && volume_motion(x,w,down,remote_pointer_drag_allowed())) return true;
  if (windows_locker_motion(y,down)) return true;
  if (!remote_pointer_drag_allowed() && shell_dock_drag_cancel()) return true;
  if (shell_dock_drag_motion(x,y,down,w,h)) return true;
  if (windows_splitting()) return windows_move(x,y,down);
  if (windows_switcher_active()) {
    terminal_scroll_cancel();
    return windows_switcher_motion(y,down);
  }
  if (windows_adjusting()) return false;
  if (shell_menu_active()) return shell_menu_motion(x,y,down,h);
  const struct Window *dock = window_get(WIN_DOCK);
  if (shell_dock_settings_motion(x-dock->x-2,down && window_focus() == WIN_DOCK,dock->w-4)) return true;
  if (linux_context_menu_active()) {
    struct ContextPanel *panel = context.group ? &context.child : &context.root;
    if (panel->scroll.dragging) {
      size_t first = (size_t)panel->first;
      scroll_bar_motion(context_bar(panel),&panel->scroll,y,down,hal.millis(),&first);
      panel->first = (int)first;
      desktop_invalidate();
      return true;
    }
  }
  const struct Window *settings = window_get(WIN_SETTINGS);
  if (shell_settings_motion(x-settings->x-2,y-settings->y-36,settings->w-4,settings->h-40,down))
    return true;
  if (speech_offset >= 0) {
    bool focused = window_focus() == WIN_VOICE;
    if (focused) {
      const struct Window *p = window_get(WIN_VOICE);
      drag_speech_to(x - p->x - 2, p->w - 4);
    }
    if (!down || !focused) {
      speech_offset = -1;
      save_speech_rate();
    }
    return true;
  }
  if (brightness_offset >= 0) {
    bool focused = window_focus() == WIN_DISPLAY;
    if (focused) {
      const struct Window *p = window_get(WIN_DISPLAY);
      drag_brightness_to(x - p->x - 2, p->w - 4);
    }
    if (!down || !focused) {
      brightness_offset = -1;
      pending_brightness = display_brightness;
      apply_pending_brightness();
      display_brightness = linux_brightness();
    }
    return true;
  }
  const struct Window *display = window_get(WIN_DISPLAY);
  if (theme_panel_motion(y-display->y-36,display->w-4,display->h-40,down,
                         window_focus()==WIN_DISPLAY && display_page==DISPLAY_THEME_PAGE &&
                         !screen_guard_active() && !power_waiting())) return true;
  if (night_light_panel_motion(x-display->x-2,display->w-4,down,
                               window_focus()==WIN_DISPLAY && display_page==DISPLAY_NIGHT_LIGHT_PAGE &&
                               !screen_guard_active() && !power_waiting()))
    return true;
  if (display_text_panel_motion(x-display->x-2,display->w-4,down,
                                window_focus()==WIN_DISPLAY && display_page==DISPLAY_TEXT_PAGE &&
                                !screen_guard_active() && !power_waiting()))
    return true;
  const struct Window *terminal = window_get(WIN_TERMINAL);
  if (terminal_body_motion(x-terminal->x-2,y-terminal->y-36,terminal->w-4,terminal->h-40,down)) return true;
  const struct Window *files = window_get(WIN_FILES);
  if (files_drag_motion(x-files->x-2,y-files->y-36,files->w-4,files->h-40,down,key_modifiers&MOD_ALT)) {
    // 遠端輸入可能合併指標事件，跨過拖曳門檻的第一筆座標就可能在另一個視窗。
    if (down && files_drag_cursor()==POINTER_NO_DROP) share_motion(x,y,true,w,h);
    return true;
  }
  if (files_scroll_motion(y-files->y-36-FILES_TAB_STRIP,down,files->w-4,files->h-40-FILES_TAB_STRIP)) return true;
  enum WinId focus = window_focus();
  const struct Window *bluetooth = window_get(WIN_BLUETOOTH);
  if (bluetooth_motion(y-bluetooth->y-36,down && focus == WIN_BLUETOOTH,bluetooth->w-4,bluetooth->h-40))
    return true;
  if (wifi_setup) {
    const struct Window *wifi=window_get(WIN_WIFI);
    if (wifi_nearby_motion(y-wifi->y-36,down && focus==WIN_WIFI,wifi->w-4,
                           keyboard_content_height(WIN_WIFI,wifi->h-40))) return true;
  }
  if (net_page == NET_SAVED) {
    const struct Window *wifi = window_get(WIN_WIFI);
    if (wifi_saved_motion(y-wifi->y-36,down && focus == WIN_WIFI,wifi->w-4,wifi->h-40)) return true;
  }
  if (net_page == NET_LOOKUP) {
    const struct Window *wifi = window_get(WIN_WIFI);
    if (network_lookup_motion(y-wifi->y-36,down && focus == WIN_WIFI,wifi->w-4,
                              keyboard_content_height(WIN_WIFI,wifi->h-40))) return true;
  }
  if (net_page == NET_FIREWALL) {
    const struct Window *wifi = window_get(WIN_WIFI);
    if (firewall_view_motion(y-wifi->y-36,down && focus==WIN_WIFI,wifi->w-4,wifi->h-40)) return true;
  }
  app_view_bind(window_focus());
  const struct Window *content = window_get(app_view_owner());
  if (app_view_motion(x-content->x-2,y-content->y-36,content->w-4,content->h-40,down)) return true;
  const struct Window *editor = window_get(WIN_TEXT_EDITOR);
  if (text_editor_motion(x-editor->x-2,y-editor->y-36,editor->w-4,editor->h-40,
                         down && focus == WIN_TEXT_EDITOR)) return true;
  const struct Window *memory = window_get(WIN_MEMORY);
  if (memory_view_motion(y-memory->y-36,down && focus==WIN_MEMORY,memory->w-4,
                         keyboard_content_height(WIN_MEMORY,memory->h-40))) return true;
  const struct Window *picker = window_get(WIN_FILE_PICKER);
  if (file_picker_motion(y-picker->y-36,down && focus == WIN_FILE_PICKER,picker->w-4,picker->h-40))
    return true;
  const struct Window *transfers = window_get(WIN_FILE_TRANSFERS);
  if (files_transfers_motion(y-transfers->y-36,down && focus == WIN_FILE_TRANSFERS,transfers->w-4,transfers->h-40))
    return true;
  const struct Window *media = window_get(WIN_MEDIA);
  if (media_view_motion(y-media->y-36,down && focus == WIN_MEDIA,media->w-4,media->h-40)) return true;
  const struct Window *log = window_get(WIN_TOOL_LOG);
  if (tool_log_motion(y-log->y-36,down && focus == WIN_TOOL_LOG,log->w-4,
                      keyboard_content_height(WIN_TOOL_LOG,log->h-40))) return true;
  const struct Window *launch = window_get(WIN_QUICK_LAUNCH);
  if (quick_launch_motion(y-launch->y-36,down && focus == WIN_QUICK_LAUNCH,launch->w-4,
                          keyboard_content_height(WIN_QUICK_LAUNCH,launch->h-40))) return true;
  if (keyboard_page == KEYBOARD_SHORTCUTS) {
    const struct Window *keyboard = window_get(WIN_INPUT);
    int w = keyboard->w-4, header = keyboard_header(w);
    if (shortcut_settings_motion(y-keyboard->y-36-header,down && focus == WIN_INPUT,w,
                                 keyboard_content_height(WIN_INPUT,keyboard->h-40)-header)) return true;
  }
  const struct Window *clips = window_get(WIN_CLIPBOARD_HISTORY);
  if (clipboard_view_motion(y-clips->y-36,down && focus == WIN_CLIPBOARD_HISTORY,clips->w-4,
                            keyboard_content_height(WIN_CLIPBOARD_HISTORY,clips->h-40))) return true;
  const struct Window *characters = window_get(WIN_CHARACTERS);
  if (character_view_motion(y-characters->y-36,down && focus == WIN_CHARACTERS,characters->w-4,
                            keyboard_content_height(WIN_CHARACTERS,characters->h-40))) return true;
  const struct Window *plans = window_get(WIN_PLANS);
  if (plan_evidence_motion(y-plans->y-36,down && focus == WIN_PLANS,plans->w-4,
                           plan_visible_height(plans->h-40))) return true;
  const struct Window *question = window_get(WIN_REPLY_QUESTION);
  if (reply_question_motion(y-question->y-36,down && focus == WIN_REPLY_QUESTION,question->w-4,
                            keyboard_content_height(WIN_REPLY_QUESTION,question->h-40))) return true;
  const struct Window *notices = window_get(WIN_NOTIFICATIONS);
  if (notification_view_motion(y-notices->y-36,down && focus == WIN_NOTIFICATIONS,
                               notices->w-4,notices->h-40)) return true;
  const struct Window *timer = window_get(WIN_TIME);
  if (clock_timer_motion(y-timer->y-36,down && focus == WIN_TIME,timer->w-4,
                         keyboard_content_height(WIN_TIME,timer->h-40))) return true;
  const struct Window *hardware = window_get(WIN_HARDWARE);
  if (hardware_scroll_motion(y-hardware->y-36,down,focus==WIN_HARDWARE,
                             hardware->w-4,keyboard_content_height(WIN_HARDWARE,hardware->h-40))) return true;
  const struct Window *svn = window_get(WIN_SVN);
  if (svn_motion(y-svn->y-36,down && focus == WIN_SVN,svn->w-4,svn->h-40)) return true;
  const struct Window *git_status = window_get(WIN_GIT_STATUS);
  if (git_view_motion(y-git_status->y-36,down && focus == WIN_GIT_STATUS,
                      git_status->w-4,git_status->h-40)) return true;
  const struct Window *printing = window_get(WIN_PRINT);
  if (print_view_motion(y-printing->y-36,down && focus == WIN_PRINT,
                        printing->w-4,printing->h-40)) return true;
  const struct Window *profile = window_get(WIN_POWER_PROFILE);
  if (power_profile_motion(y-profile->y-36,down && focus == WIN_POWER_PROFILE,
                           profile->w-4,profile->h-40)) return true;
  const struct Window *audio = window_get(WIN_AUDIO_DEVICES);
  if (audio_devices_motion(y-audio->y-36,down && focus == WIN_AUDIO_DEVICES,
                           audio->w-4,audio->h-40)) return true;
  const struct Window *ota = window_get(WIN_OTA);
  if (ota_view_motion(y-ota->y-36,ota->w-4,ota->h-40,down && focus == WIN_OTA)) return true;
  const struct Window *monitor = window_get(WIN_MONITOR);
  if (monitor_scroll_motion(y-monitor->y-36,down,focus==WIN_MONITOR,
                            monitor->w-4,monitor->h-40)) return true;
  const struct Window *apps = window_get(WIN_APPS);
  if (app_scroll_motion(y-apps->y-36+65,down,apps->w-4+SIDE,apps->h-40+65)) return true;
  return windows_move(x, y, down);
}
void linux_window_scroll_hover(int x, int y) {
  if (windows_switcher_active()) {
    windows_switcher_hover(x,y);
    return;
  }
  if (shell_menu_hover(x,y,windows_height())) return;
  if (windows_locker_overlay(x,y)) return;
  if (linux_context_menu_active()) {
    struct ContextPanel *hit = context_panel_at(x,y);
    /* 點按觸發器後放開滑鼠，保留鍵盤選取的起點。 */
    if (!hit && (context.choices.count || context.thread)) return;
    struct ContextPanel *panels[] = {&context.root,&context.child};
    for (int i = 0; i < (context.group ? 2 : 1); ++i) {
      struct ContextPanel *panel = panels[i];
      bool redraw = scroll_bar_hover(context_bar(panel),&panel->scroll,x,y,hal.millis());
      int row = panel == hit ? context_row_hit(panel,x,y) : -1;
      if (!context_enabled(panel,row)) row = -1;
      if (redraw || panel->selected != row) desktop_invalidate();
      panel->selected = row;
    }
    return;
  }
  if (!desktop_simple() || windows_desktop_showing()) shell_dock_hover(x,y);
  enum WinId hovered = window_at(x,y);
  if (hovered == WIN_BROWSER && !file_picker_belongs_to(hovered) && remote_pointer_uncovered(x,y)) {
    const struct Window *p = window_get(hovered);
    browser_pointer_hover(x-p->x-2,y-p->y-36,p->w-4,p->h-40);
  }
  if (remote_viewer(hovered) && !file_picker_belongs_to(hovered) && remote_pointer_uncovered(x,y)) {
    const struct Window *p=window_get(hovered);
    remote_viewer_hover(remote_viewer(hovered),x-p->x-2,y-p->y-36,p->w-4,p->h-40);
  }
  enum WinId id = window_focus();
  if (id != WIN_NONE && hovered != id) x = y = -1;
  if (id == WIN_SETTINGS) {
    const struct Window *p = window_get(id);
    shell_settings_hover(x-p->x-2,y-p->y-36,p->w-4,p->h-40);
    return;
  }
  if (id == WIN_POWER_PROFILE) {
    const struct Window *p = window_get(id);
    power_profile_hover(x-p->x-2,y-p->y-36,p->w-4,p->h-40);
    return;
  }
  if (id == WIN_AUDIO_DEVICES) {
    const struct Window *p = window_get(id);
    audio_devices_hover(x-p->x-2,y-p->y-36,p->w-4,p->h-40);
    return;
  }
  if (id == WIN_OTA) {
    const struct Window *p = window_get(id);
    ota_view_hover(x-p->x-2,y-p->y-36,p->w-4,p->h-40);
    return;
  }
  if (id==WIN_WIFI && (wifi_setup || net_page==NET_SAVED)) {
    const struct Window *p=window_get(id);
    if (wifi_setup)
      wifi_nearby_hover(x-p->x-2,y-p->y-36,p->w-4,keyboard_content_height(id,p->h-40));
    else wifi_saved_hover(x-p->x-2,y-p->y-36,p->w-4,p->h-40);
    return;
  }
  if (id == WIN_WIFI && net_page == NET_LOOKUP) {
    const struct Window *p = window_get(id);
    network_lookup_hover(x-p->x-2,y-p->y-36,p->w-4,keyboard_content_height(id,p->h-40));
    return;
  }
  if (id == WIN_WIFI && net_page == NET_FIREWALL) {
    const struct Window *p = window_get(id);
    firewall_view_hover(x-p->x-2,y-p->y-36,p->w-4,p->h-40);
    return;
  }
  if (id != WIN_FILES && id != WIN_FILE_PICKER && id != WIN_FILE_TRANSFERS && id != WIN_MEDIA && id != WIN_HARDWARE && id != WIN_MONITOR && id != WIN_TEXT_EDITOR && id != WIN_MEMORY &&
      id != WIN_TOOL_LOG && id != WIN_PLANS && id != WIN_REPLY_QUESTION && id != WIN_APPS && id != WIN_TERMINAL &&
      id != WIN_QUICK_LAUNCH && id != WIN_INPUT && id != WIN_NOTIFICATIONS && id != WIN_CLIPBOARD_HISTORY &&
      id != WIN_CHARACTERS && id != WIN_TIME && id != WIN_SVN && id != WIN_GIT_STATUS && id != WIN_BLUETOOTH && id != WIN_PRINT) return;
  const struct Window *p = window_get(id);
  x -= p->x+2;
  y -= p->y+36;
  if (id == WIN_FILES) files_scroll_hover(x,y-FILES_TAB_STRIP,p->w-4,p->h-40-FILES_TAB_STRIP);
  else if (id == WIN_FILE_PICKER) file_picker_hover(x,y,p->w-4,p->h-40);
  else if (id == WIN_FILE_TRANSFERS) files_transfers_hover(x,y,p->w-4,p->h-40);
  else if (id == WIN_MEDIA) media_view_hover(x,y,p->w-4,p->h-40);
  else if (id == WIN_TEXT_EDITOR) text_editor_hover(x,y,p->w-4,p->h-40);
  else if (id == WIN_MEMORY) memory_view_hover(x,y,p->w-4,keyboard_content_height(id,p->h-40));
  else if (id == WIN_HARDWARE) hardware_scroll_hover(x,y,p->w-4,keyboard_content_height(id,p->h-40));
  else if (id == WIN_BLUETOOTH) bluetooth_hover(x,y,p->w-4,p->h-40);
  else if (id == WIN_SVN) svn_hover(x,y,p->w-4,p->h-40);
  else if (id == WIN_GIT_STATUS) git_view_hover(x,y,p->w-4,p->h-40);
  else if (id == WIN_PRINT) print_view_hover(x,y,p->w-4,p->h-40);
  else if (id == WIN_TOOL_LOG) tool_log_hover(x,y,p->w-4,keyboard_content_height(id,p->h-40));
  else if (id == WIN_QUICK_LAUNCH) quick_launch_hover(x,y,p->w-4,keyboard_content_height(id,p->h-40));
  else if (id == WIN_INPUT && keyboard_page == KEYBOARD_SHORTCUTS) {
    int header = keyboard_header(p->w-4);
    shortcut_settings_hover(x,y-header,p->w-4,keyboard_content_height(id,p->h-40)-header);
  }
  else if (id == WIN_CLIPBOARD_HISTORY) clipboard_view_hover(x,y,p->w-4,keyboard_content_height(id,p->h-40));
  else if (id == WIN_CHARACTERS) character_view_hover(x,y,p->w-4,keyboard_content_height(id,p->h-40));
  else if (id == WIN_NOTIFICATIONS) notification_view_hover(x,y,p->w-4,p->h-40);
  else if (id == WIN_TIME) clock_timer_hover(x,y,p->w-4,keyboard_content_height(id,p->h-40));
  else if (id == WIN_PLANS) plan_evidence_hover(x,y,p->w-4,plan_visible_height(p->h-40));
  else if (id == WIN_REPLY_QUESTION) reply_question_hover(x,y,p->w-4,keyboard_content_height(id,p->h-40));
  else if (id == WIN_APPS) app_scroll_hover(x+SIDE,y+65,p->w-4+SIDE,p->h-40+65);
  else if (id == WIN_TERMINAL) terminal_scroll_hover(x,y,p->w-4,p->h-40);
  else monitor_scroll_hover(x,y,p->w-4,p->h-40);
}
void linux_window_scroll(int x, int y, int lines) {
  if (windows_switcher_active()) {
    windows_switcher_scroll(x,y,lines);
    return;
  }
  if (windows_adjusting()) return;
  if (shell_menu_scroll(x,y,lines,windows_height())) return;
  if (linux_context_menu_active()) {
    struct ContextPanel *panel = context_panel_at(x,y);
    if (panel) {
      struct ScrollBar bar = context_bar(panel);
      if (bar.last) {
        if (panel == &context.root) context_close_group();
        panel->first = (int)scroll_step((size_t)panel->first,bar.last,lines);
        panel->selected = context_row_hit(panel,x,y);
        scroll_bar_show(&panel->scroll,hal.millis());
        desktop_invalidate();
      }
    }
    return;
  }
  if (windows_locker_scroll(x,y,lines)) return;
  if (shell_dock_scroll(x,y,lines,windows_width(),windows_height())) return;
  enum WinId id = window_at(x,y);
  if (id == WIN_NONE) {
    if (!windows_desktop_showing()) desktop_home_scroll(x,y,lines);
    return;
  }
  if (file_picker_belongs_to(id)) return;
  if (id == WIN_WIDGET_GALLERY) {
    desktop_widget_gallery_scroll(lines,window_get(id)->h-40);
  } else if (id == WIN_PDF_READER || id == WIN_IMAGE_VIEWER) {
    const struct Window *p = window_get(id);
    if (inside(x,y,p->x+2,p->y+36,p->w-4,p->h-40))
      files_reader_scroll(id,lines,(key_modifiers & (MOD_CTRL|MOD_COMMAND)) != 0);
  } else if (id == WIN_BROWSER) {
    const struct Window *p = window_get(id);
    if (remote_pointer_uncovered(x,y)) browser_pointer_scroll(x-p->x-2,y-p->y-36,p->w-4,p->h-40,lines);
  } else if (remote_viewer(id)) {
    const struct Window *p=window_get(id);
    if (remote_pointer_uncovered(x,y)) remote_viewer_wheel(remote_viewer(id),x-p->x-2,y-p->y-36,p->w-4,p->h-40,lines);
  } else if (id == WIN_SETTINGS) {
    const struct Window *p = window_get(id);
    shell_settings_scroll(x-p->x-2,y-p->y-36,p->w-4,p->h-40,lines);
  } else if (id == WIN_DISPLAY && display_page == DISPLAY_MAIN) {
    const struct Window *p=window_get(id);
    display_scroll_to(display_scroll+lines*32,p->w-4,p->h-40);
    desktop_invalidate();
  } else if (id == WIN_DISPLAY && display_page == DISPLAY_THEME_PAGE) {
    theme_panel_scroll(lines,window_get(id)->h-40);
  } else if (id == WIN_POWER_PROFILE) {
    const struct Window *p = window_get(id);
    power_profile_scroll(x-p->x-2,y-p->y-36,lines,p->w-4,p->h-40);
  } else if (id == WIN_AUDIO_DEVICES) {
    const struct Window *p = window_get(id);
    audio_devices_scroll(x-p->x-2,y-p->y-36,lines,p->w-4,p->h-40);
  } else if (id == WIN_OTA) {
    const struct Window *p = window_get(id);
    ota_view_scroll(x-p->x-2,y-p->y-36,p->w-4,p->h-40,lines);
  } else if (id==WIN_WIFI && wifi_setup) {
    const struct Window *p=window_get(id);
    wifi_nearby_scroll(x-p->x-2,y-p->y-36,p->w-4,keyboard_content_height(id,p->h-40),lines);
  } else if (id == WIN_WIFI && net_page == NET_SAVED) {
    const struct Window *p = window_get(WIN_WIFI);
    if (inside(x,y,p->x,p->y,p->w,p->h)) wifi_saved_scroll(lines,p->h-40);
  } else if (id == WIN_WIFI && net_page == NET_LOOKUP) {
    const struct Window *p = window_get(id);
    if (inside(x,y,p->x,p->y,p->w,p->h)) network_lookup_scroll(lines,keyboard_content_height(id,p->h-40));
  } else if (id == WIN_WIFI && net_page == NET_FIREWALL) {
    const struct Window *p = window_get(WIN_WIFI);
    if (inside(x,y,p->x,p->y,p->w,p->h)) firewall_view_scroll(-lines,p->h-40);
  } else if (window_is_content(id)) {
    app_view_bind(id);
    const struct Window *p = window_get(id);
    app_view_scroll(x-p->x-2,y-p->y-36,p->w-4,p->h-40,lines);
  } else if (id == WIN_TERMINAL) {
    const struct Window *p = window_get(id);
    int local_x = x-p->x-2, local_y = y-p->y-36;
    if (!((key_modifiers&MOD_CTRL) && !(key_modifiers&(MOD_SHIFT|MOD_COMMAND|MOD_ALT)) &&
          terminal_font_wheel(local_x,local_y,p->w-4,p->h-40,lines)))
      terminal_scroll_at(local_x,local_y,p->w-4,p->h-40,-lines);
  } else if (id == WIN_TEXT_EDITOR) {
    const struct Window *p = window_get(id);
    if (inside(x,y,p->x,p->y,p->w,p->h)) text_editor_scroll(lines,p->h-40);
  } else if (id == WIN_MEMORY) {
    const struct Window *p = window_get(id);
    int h = keyboard_content_height(id,p->h-40);
    if (inside(x,y,p->x+2,p->y+36,p->w-4,h)) memory_view_scroll(lines,p->w-4,h);
  } else if (id == WIN_INPUT && keyboard_page == KEYBOARD_SHORTCUTS) {
    const struct Window *p = window_get(id);
    int w = p->w-4, header = keyboard_header(w), top = p->y+36+header;
    int h = keyboard_content_height(id,p->h-40)-header;
    if (inside(x,y,p->x+2,top,w,h)) shortcut_settings_scroll(lines,h);
  } else if (id == WIN_TIME) {
    const struct Window *p = window_get(id);
    int h = keyboard_content_height(id,p->h-40);
    if (inside(x,y,p->x+2,p->y+36,p->w-4,h)) clock_timer_scroll(lines,h);
  } else if (id == WIN_FILES || id == WIN_FILE_PICKER || id == WIN_FILE_TRANSFERS || id == WIN_MEDIA || id == WIN_HARDWARE || id == WIN_MONITOR ||
             id == WIN_TOOL_LOG || id == WIN_PLANS || id == WIN_REPLY_QUESTION || id == WIN_APPS || id == WIN_QUICK_LAUNCH ||
             id == WIN_NOTIFICATIONS || id == WIN_CLIPBOARD_HISTORY || id == WIN_CHARACTERS ||
             id == WIN_SVN || id == WIN_GIT_STATUS || id == WIN_BLUETOOTH || id == WIN_PRINT) {
    const struct Window *p = window_get(id);
    x -= p->x+2;
    y -= p->y+36;
    if (id == WIN_FILES) {
      if (y >= FILES_TAB_STRIP) {
        files_scroll_at(x,y-FILES_TAB_STRIP,p->w-4,p->h-40-FILES_TAB_STRIP,lines);
        files_drag_motion(x,y,p->w-4,p->h-40,true,key_modifiers&MOD_ALT);
      }
    }
    else if (id == WIN_FILE_PICKER) file_picker_scroll(x,y,p->w-4,p->h-40,lines);
    else if (id == WIN_FILE_TRANSFERS && inside(x,y,0,0,p->w-4,p->h-40)) files_transfers_scroll(lines,p->w-4,p->h-40);
    else if (id == WIN_MEDIA) media_view_scroll(x,y,p->w-4,p->h-40,lines);
    else if (id == WIN_HARDWARE) hardware_scroll(x,y,p->w-4,keyboard_content_height(id,p->h-40),lines);
    else if (id == WIN_BLUETOOTH) bluetooth_scroll(x,y,p->w-4,p->h-40,lines);
    else if (id == WIN_SVN) svn_scroll(p->w-4,p->h-40,lines);
    else if (id == WIN_GIT_STATUS) git_view_scroll(x,y,p->w-4,p->h-40,lines);
    else if (id == WIN_PRINT) print_view_scroll(x,y,p->w-4,p->h-40,lines);
    else if (id == WIN_TOOL_LOG) {
      int h = keyboard_content_height(id,p->h-40);
      if (inside(x,y,0,0,p->w-4,h)) tool_log_scroll(lines,p->w-4,h);
    }
    else if (id == WIN_QUICK_LAUNCH || id == WIN_CLIPBOARD_HISTORY) {
      int h = keyboard_content_height(id,p->h-40);
      if (inside(x,y,0,0,p->w-4,h)) {
        if (id == WIN_QUICK_LAUNCH) quick_launch_scroll(lines,h);
        else clipboard_view_scroll(lines,h);
      }
    }
    else if (id == WIN_CHARACTERS) {
      int h = keyboard_content_height(id,p->h-40);
      if (inside(x,y,0,0,p->w-4,h)) character_view_scroll(lines,p->w-4,h);
    }
    else if (id == WIN_NOTIFICATIONS) {
      if (inside(x,y,0,0,p->w-4,p->h-40)) notification_view_scroll(lines,p->h-40);
    }
    else if (id == WIN_PLANS) {
      int h = plan_visible_height(p->h-40);
      if (inside(x,y,0,0,p->w-4,h)) plan_evidence_scroll(lines,p->w-4,h);
    } else if (id == WIN_REPLY_QUESTION) {
      int h = keyboard_content_height(id,p->h-40);
      if (inside(x,y,0,0,p->w-4,h)) reply_question_scroll(lines,p->w-4,h);
    } else if (id == WIN_APPS) app_scroll(x+SIDE,y+65,p->w-4+SIDE,p->h-40+65,lines);
    else monitor_scroll(x,y,p->w-4,p->h-40,lines);
  }
}
void linux_status_tap(int x, int w) {
  linux_context_dismiss();
  if (windows_adjusting()) windows_cancel_move();
  windows_switcher_cancel();
  windows_locker_close();
  shell_bar_tap(x,w);
}
void linux_locked_status_tap(int x, int w) {
  if (shell_keyboard_hit(x, w)) keyboard_toggle();
}
static char touch_character(char c) {
  if (!shifted || symbols) return c;
  if (c>='a' && c<='z') return c-'a'+'A';
  const char *plain="1234567890-;,./", *upper="!@#$%^&*()_:<>?";
  const char *found=strchr(plain,c);
  return found && c ? upper[found-plain] : c;
}
static const char *touch_key_label(struct TouchKey key,const char *accept,char text[2]) {
  switch (key.action) {
  case KEY_SHIFT_MODE: return key.box.w<48 ? "⇧" : "Shift";
  case KEY_CTRL_MODE: return "Ctrl";
  case KEY_ERASE: return key.box.w<48 ? "⌫" : tr(T_backspace);
  case KEY_SYMBOLS: return symbols ? "ABC" : "?123";
  case KEY_LANGUAGE: return key.box.w<100 ? tr(T_input_method) : desktop_keyboard_method(desktop_input_option());
  case KEY_ACCEPT: return accept;
  default:
    if (key.value==' ') return tr(T_space);
    text[0]=touch_character(key.value);
    return text;
  }
}
static struct ControlRect keyboard_menu_box(int w,int top) {
  int inset=keyboard_inset(w), width=bound(w-2*inset-12,1,246);
  return (struct ControlRect){inset+6,top+2,width,(int)(desktop_input_count()+1)*27+6};
}
static const struct { const char *text,*fallback; } keyboard_reactions[]={
  {"😊",":)"},{"👍","+1"},{"❤️","♥"},{"😂",":D"},{"🎉","☆"},{"🙏","♡"},{"🎵","♪"},{"☕","☕"}
};
static const char *reaction_label(unsigned i) {
  const char *text=keyboard_reactions[i].text, *p=text;
  return linux_font_advance(next_unicode(&p)) ? text : keyboard_reactions[i].fallback;
}
enum { REACTION_COUNT=sizeof keyboard_reactions/sizeof *keyboard_reactions };
// 候選字、換頁、假名切換及取消共用同一份配置，避免末頁少字時點擊位置偏移。
struct CandidateStrip {
  struct ControlRect previous,next,kana,cancel,items[REACTION_COUNT];
  const char *target;
  int count;
  bool reactions;
};
static struct CandidateStrip candidate_strip(int w,int top) {
  struct CandidateStrip bar={0};
  bar.reactions=keyboard_popup==KEYBOARD_REACTIONS && keyboard_composer();
  bar.count=bar.reactions ? REACTION_COUNT : (int)desktop_keyboard_candidates();
  int left=keyboard_inset(w)+6, right=w-left;
  int step=bound((right-left)/8,4,44);
  if (!bar.reactions && desktop_input_composing() && keyboard_composer()) {
    right-=step;
    bar.cancel=(struct ControlRect){right,top+2,step-2,24};
    bar.target=desktop_kana_target();
    if (bar.target) {
      right-=step;
      bar.kana=(struct ControlRect){right,top+2,step-2,24};
    } else if (desktop_more_candidates()) {
      right-=step;
      bar.next=(struct ControlRect){right,top+2,step-2,24};
      if (desktop_candidate_paged()) {
        bar.previous=(struct ControlRect){left,top+2,step-2,24};
        left+=step;
      }
    }
  }
  if (bar.count) {
    int width=bound((right-left)/bar.count,3,bar.count==1 ? 480 : 74);
    int x=left+(right-left-width*bar.count)/2;
    for (int i=0;i<bar.count;i++)
      bar.items[i]=(struct ControlRect){x+i*width,top+2,width-2,24};
  }
  return bar;
}
static void candidate_action(struct ControlRect box,const char *title) {
  if (!box.w) return;
  control_row(box.x,box.y,box.w,box.h,false);
  if (title) row_label(box.x,box.y,box.w,box.h,title,ACCENT,1,true);
  else linux_icon(IC_CLOSE,box.x+(box.w-16)/2,box.y+4,16,DIM,0);
}
void keyboard_draw(int w,int h,const char *accept) {
  int top=h-KEYBOARD_HEIGHT;
  bool locked=screen_guard_active();
  int inset=keyboard_inset(w);
  int bar=locked ? top : top-KEYBOARD_BAR_HEIGHT;
  int panel_h=h-bar-2;
  rounded(inset,bar,w-inset*2,panel_h,12,DOCK_BORDER);
  rounded(inset+1,bar+1,w-inset*2-2,panel_h-2,11,NAV);
  if (locked) {
    linux_icon(IC_LOCK,inset+8,top+5,16,DIM,0);
    linux_icon(IC_KEYBOARD,w-inset-31,top+3,22,INK,0);
  }
  for (int r=0;r<5;r++) {
    struct TouchKey keys[16];
    int count=keyboard_row(keys,r<4 ? row(r) : "",r,w,top,locked);
    for (int i=0;i<count;i++) {
      struct TouchKey key=keys[i];
      struct ControlRect k=key.box;
      char text[2]={0}, legend[5]="";
      const char *title=touch_key_label(key,accept,text);
      bool active=key.action==KEY_ACCEPT || (key.action==KEY_SHIFT_MODE && shifted) ||
                  (key.action==KEY_CTRL_MODE && touch_ctrl);
      bool function=key.action!=KEY_CHAR;
      rounded(k.x,k.y+1,k.w,k.h,7,CONTROL_EDGE);
      rounded(k.x,k.y,k.w,k.h-1,7,LINE);
      rounded(k.x+1,k.y+1,k.w-2,k.h-3,6,active ? TINT : function ? ROW_SURFACE : PAPER);
      unsigned cp=!locked && !symbols && !shifted && key.value ? desktop_key_legend(key.value) : 0;
      if (cp) append_unicode(legend,sizeof legend,cp);
      int pixels=linux_font_pixels(function || key.value==' ' ? 14 : 19);
      if (function && key.action!=KEY_LANGUAGE)
        while (pixels>10 && text_width_pixels(title,pixels)>k.w-4) --pixels;
      if (key.action==KEY_LANGUAGE && text_width_pixels(title,pixels)>k.w-4) {
        linux_icon(IC_GLOBE,k.x+(k.w-18)/2,k.y+(k.h-18)/2,18,ACCENT,0);
      } else if (cp) {
        row_label_pixels(k.x+2,k.y,k.w-4,k.h/2,title,INK,bound(linux_font_pixels(16),10,k.h/2-2),true);
        row_label_pixels(k.x+2,k.y+k.h/2,k.w-4,k.h/2,legend,DIM,bound(linux_font_pixels(13),10,k.h/2-3),true);
      } else row_label_pixels(k.x+2,k.y,k.w-4,k.h,title,active ? ACCENT : INK,pixels,true);
    }
  }
  if (locked) return;
  struct CandidateStrip strip=candidate_strip(w,top);
  candidate_action(strip.previous,"‹");
  candidate_action(strip.next,"›");
  candidate_action(strip.kana,strip.target);
  candidate_action(strip.cancel,NULL);
  for (int i=0;i<strip.count;i++) {
    char text[256]="";
    struct ControlRect k=strip.items[i];
    if (!strip.reactions) desktop_keyboard_candidate(i,text,sizeof text);
    control_row(k.x,k.y,k.w,k.h,(unsigned)i==(strip.reactions ? 0 : desktop_candidate_index()));
    row_label(k.x+3,k.y,k.w-6,k.h,strip.reactions ? reaction_label(i) : text,INK,1,true);
  }
  if (keyboard_popup!=KEYBOARD_METHODS) return;
  struct ControlRect menu=keyboard_menu_box(w,top);
  control_face(menu.x,menu.y,menu.w,menu.h,false);
  unsigned methods=desktop_input_count();
  for (unsigned i=0;i<=methods;i++) {
    int y=menu.y+3+27*(int)i;
    if (i==desktop_input_option()) {
      control_row(menu.x+3,y,menu.w-6,27,true);
      linux_icon(IC_CHECK,menu.x+9,y+5,16,ACCENT,0);
    }
    if (i==methods) linux_icon(IC_SETTINGS,menu.x+9,y+5,16,DIM,0);
    row_label_pixels(menu.x+32,y,menu.w-38,27,i==methods ? tr(T_keyboard_settings) : desktop_keyboard_method(i),
                     INK,bound(linux_font_pixels(15),11,19),false);
  }
}
/* 只在送出組合鍵時注入修飾鍵，避免誤放開使用者按住的實體鍵。 */
static void keyboard_chord(struct TouchKey key) {
  unsigned scan=key.action==KEY_ACCEPT ? KEY_ENTER : key.action==KEY_ERASE ? KEY_BACKSPACE : 0;
  bool shift=shifted;
  for (unsigned i=KEY_1;!scan && i<=KEY_SPACE;++i) {
    if (text_key(i,false)==key.value) scan=i;
    else if (text_key(i,true)==key.value) { scan=i; shift=true; }
  }
  shifted=touch_ctrl=false;
  if (!scan) return;
  bool add_ctrl=!(key_modifiers&MOD_CTRL), add_shift=shift && !(key_modifiers&MOD_SHIFT);
  if (add_ctrl) on_key(KEY_LEFT_CTRL,true);
  if (add_shift) on_key(KEY_LEFT_SHIFT,true);
  on_key(scan,true);
  on_key(scan,false);
  if (add_shift) on_key(KEY_LEFT_SHIFT,false);
  if (add_ctrl) on_key(KEY_LEFT_CTRL,false);
}
bool keyboard_tap(int x,int y,int w,int h,void (*input)(char),void (*accept)(void)) {
  int top=h-KEYBOARD_HEIGHT;
  if (y<top || x<keyboard_inset(w) || x>=w-keyboard_inset(w)) return false;
  bool locked=screen_guard_active();
  if (keyboard_popup==KEYBOARD_METHODS && !locked) {
    struct ControlRect menu=keyboard_menu_box(w,top);
    keyboard_popup=KEYBOARD_CLOSED;
    if (inside(x,y,menu.x+3,menu.y+3,menu.w-6,menu.h-6)) {
      unsigned index=(unsigned)(y-menu.y-3)/27;
      if (index==desktop_input_count()) linux_open_panel(WIN_INPUT);
      else {
        desktop_commit_input();
        desktop_select_input(index);
        touch_ctrl=shifted=symbols=false;
      }
    }
    return true;
  }
  if (y<top+29) {
    if (locked && x>=w-keyboard_inset(w)-44) keyboard_hide();
    if (!locked) {
      struct CandidateStrip strip=candidate_strip(w,top);
      if (control_contains(strip.cancel,x,y)) desktop_cancel_candidate();
      else if (control_contains(strip.kana,x,y)) desktop_toggle_kana();
      else if (control_contains(strip.previous,x,y)) desktop_page_candidates(true);
      else if (control_contains(strip.next,x,y)) desktop_page_candidates(false);
      else for (int i=0;i<strip.count;i++) if (control_contains(strip.items[i],x,y)) {
        if (strip.reactions) {
          char text[CLIPBOARD_CAPACITY];
          snprintf(text,sizeof text,"%s",keyboard_reactions[i].text);
          desktop_commit_input();
          paste_text(window_focus(),text);
          keyboard_popup=KEYBOARD_CLOSED;
        } else desktop_choose_candidate(i);
        break;
      }
    }
    return true;
  }
  for (int r=0;r<5;r++) {
    struct TouchKey keys[16];
    int count=keyboard_row(keys,r<4 ? row(r) : "",r,w,top,locked);
    for (int i=0;i<count;i++) if (control_contains(keys[i].box,x,y)) {
      keyboard_popup=KEYBOARD_CLOSED;
      enum KeyAction action=keys[i].action;
      if (!locked && touch_ctrl && (action==KEY_CHAR || action==KEY_ACCEPT || action==KEY_ERASE)) {
        keyboard_chord(keys[i]);
        return true;
      }
      char c=keys[i].value;
      switch (keys[i].action) {
      case KEY_CTRL_MODE: if (!locked) touch_ctrl=!touch_ctrl; break;
      case KEY_SHIFT_MODE: shifted=!shifted; break;
      case KEY_SYMBOLS: symbols=!symbols; break;
      case KEY_LANGUAGE: if (!locked) keyboard_popup=KEYBOARD_METHODS; break;
      case KEY_ERASE: input('\b'); break;
      case KEY_ACCEPT: accept(); break;
      default: input(touch_character(c)); break;
      }
      return true;
    }
  }
  return true;
}
bool keyboard_visible(void) { return keyboard_shown; }
void keyboard_toggle(void) {
  if (keyboard_shown)
    keyboard_hide();
  else
    keyboard_shown = true;
  input_caret_reset();
  desktop_invalidate();
}
size_t keyboard_request(const char *action,char *out,size_t size) {
  if (screen_guard_active()) return 0;
  if (strcmp(action,"status")) {
    bool show=!strcmp(action,"show");
    if (!show && strcmp(action,"hide")) return 0;
    if (show && window_fullscreen_id()!=WIN_NONE) return 0;
    if (keyboard_visible()!=show) keyboard_toggle();
  }
  struct ControlRect f=keyboard_visible() ? keyboard_frame(windows_width(),windows_height()) :
                                          (struct ControlRect){0};
  int n=snprintf(out,size,"v1\t%d\t%d\t%d\t%d\t%d\t%s\n",keyboard_visible(),f.x,f.y,f.w,f.h,
                 desktop_input_id(desktop_input_option()));
  return n>0 && (size_t)n<size ? (size_t)n : 0;
}
void linux_reset_input_modifiers(void) {
  touch_ctrl=false;
  key_repeat_cancel();
  linux_cancel_slow_keys();
  linux_clear_key_releases();
  linux_reset_sticky_keys();
  mouse_keys_cancel();
  key_modifiers = 0;
  show_desktop_key_held = other_windows_key_held = false;
  desktop_new_held = desktop_close_held = false;
  media_fullscreen_key = 0;
  launch_shortcut_held = false;
  chat_search_shortcut_held = false;
  clipboard_shortcut_held = false;
  characters_shortcut_held = false;
  panel_activation_key = 0;
  desktop_reset_input_keys();
  screenshot_cancel();
  color_meter_cancel(false);
  browser_pointer_cancel();
  linux_share_cancel();
  files_drag_cancel();
  terminal_scroll_cancel();
  windows_cancel_move();
  windows_switcher_cancel();
  shell_menu_close();
}
void keyboard_reset(void) {
  keyboard_hide();
  wifi_focus = WIFI_MODE;
  explicit_bzero(pass,sizeof pass);
  wifi_saved_close();
  if (net_page == NET_LOOKUP) hide_network_lookup();
  if (net_page == NET_FIREWALL) firewall_view_close();
  context.open = false;
  linux_reset_input_modifiers();
  clipboard_clear();
  notification_banner_clear();
  if (window_get(WIN_QUICK_LAUNCH)->open) window_close(WIN_QUICK_LAUNCH);
  if (window_get(WIN_INPUT)->open && keyboard_page == KEYBOARD_SHORTCUTS) {
    window_close(WIN_INPUT);
    shortcut_settings_open();
  }
  if (window_get(WIN_CLIPBOARD_HISTORY)->open) window_close(WIN_CLIPBOARD_HISTORY);
  if (window_get(WIN_CHARACTERS)->open) window_close(WIN_CHARACTERS);
  if (window_get(WIN_PRINT)->open) window_close(WIN_PRINT);
  if (window_get(WIN_THREAD_OPTIONS)->open) window_close(WIN_THREAD_OPTIONS);
  if (window_get(WIN_DESKTOP_NAME)->open) window_close(WIN_DESKTOP_NAME);
  tool_log_hide_result();
  files_clear_transfer();
  input_caret_reset();
}
static void floating_keyboard_draw(int w,int h) {
  int top = h - KEYBOARD_HEIGHT;
  int bar = top - KEYBOARD_BAR_HEIGHT;
  enum WinId focus = window_focus();
  bool wifi_input = focus==WIN_WIFI && wifi_setup && wifi_editing();
  struct ControlRect tools[KEYBOARD_TOOLS];
  keyboard_tool_layout(w,bar,focus,tools);
  keyboard_draw(w,h,tr(focus == WIN_TEXT_EDITOR && !text_editor_find_focused() ? T_text_newline :
                        !wifi_input ? T_done : wifi_focus==WIFI_PASSWORD ? T_connect : T_next_step));
  for (int row=0;row<3;row++) for (int col=0;col<2;col++)
    rounded(12+col*6,bar+KEYBOARD_TOP_INSET+(KEYBOARD_TOOL_HEIGHT-15)/2+row*6,3,3,1,DIM);
  int left=keyboard_inset(w)+10, right=w-left;
  char reading[256]="";
  if (keyboard_composer()) desktop_input_preview(reading,sizeof reading);
  if (keyboard_popup==KEYBOARD_CLOSED && !desktop_keyboard_candidates() &&
      (*reading || !input_caret_preview(left,top+6,right))) {
    const char *caption = "";
    if (wifi_input) caption = notice;
    else if (focus == WIN_WIFI && net_page == NET_LOOKUP) caption = tr(network_lookup_input_label());
    else if (focus == WIN_WIFI && net_page == NET_FIREWALL && firewall_view_editor())
      caption = tr(firewall_view_input_label());
    else if (focus == WIN_INSTALL && install_view_editing()) caption = install_view_caption();
    else if (focus == WIN_PROVIDER && provider_editing()) caption = provider_caption();
    else if (focus == WIN_BLUETOOTH && bluetooth_editing()) caption = bluetooth_caption();
    else if (focus == WIN_MONITOR && (monitor_editing() || monitor_search_editor())) caption = monitor_caption();
    else if (focus == WIN_GIT_STATUS && git_view_editor()) caption = tr(T_git_search);
    else if (focus == WIN_HARDWARE && hardware_search_editor()) caption = tr(T_hardware_search);
    else if (focus == WIN_VAULT && vault_view_editing()) caption = vault_view_caption();
    else if (focus == WIN_TERMINAL && terminal_rename_editor()) caption = tr(T_terminal_rename_tab);
    else if (focus == WIN_TERMINAL && terminal_find_editor()) caption = tr(T_terminal_find);
    else if (focus == WIN_TERMINAL || focus == WIN_BROWSER) caption = window_title(focus);
    else if (focus == WIN_QUICK_LAUNCH) caption = window_title(WIN_QUICK_LAUNCH);
    else if (focus == WIN_INPUT && linux_keyboard_editor()) caption = tr(T_shortcuts_search);
    else if (focus == WIN_DESKTOP_NAME) caption = tr(T_virtual_desktop_rename);
    else if (focus == WIN_THREAD_OPTIONS) caption = tr(T_thread_title);
    else if (focus == WIN_CLIPBOARD_HISTORY) caption = tr(T_clipboard_history_search);
    else if (focus == WIN_CHARACTERS) caption = tr(T_characters_search);
    else if (focus == WIN_CALCULATOR) caption = tr(T_calculator_expression);
    else if (focus == WIN_REPLY_QUESTION) caption = tr(T_plan_question_custom);
    else if (focus == WIN_FOLLOWUPS) caption = tr(T_reply_followup_edit);
    else if (focus == WIN_VIDEO && video_view_editor()) caption = video_view_editor();
    else if (focus == WIN_MEDIA && media_view_editor()) caption = tr(media_view_time_field() ? T_media_go_time : T_media_open_stream);
    else if (focus==WIN_YOURDESK_HOST) caption=tr(T_yd_password);
    else if (remote_viewer(focus) && remote_viewer_editing(remote_viewer(focus))) caption = tr(remote_viewer_caption(remote_viewer(focus)));
    else if (focus == WIN_FILE_PICKER && file_picker_editor()) caption = file_picker_editor();
    else if (focus == WIN_NONE || focus == WIN_PLANS || focus == WIN_APPS || focus == WIN_CONSOLE) caption = desktop_editor();
    if (*reading) right=candidate_strip(w,top).cancel.x-4;
    row_label(left,top+1,right-left,25,*reading ? reading : caption,DIM,1,true);
  }
  for (int i=0;i<KEYBOARD_TOOLS;i++) {
    struct ControlRect box=tools[i];
    if (!box.w) continue;
    if (i==KEYBOARD_LANGUAGE) control_face(box.x,box.y,box.w,box.h,false);
    linux_icon(keyboard_tools[i].icon,box.x+5,box.y+5,18,i==KEYBOARD_LANGUAGE ? ACCENT : INK,0);
    if (box.w>(i==KEYBOARD_LANGUAGE ? 66 : 34)) {
      row_label(box.x+27,box.y,box.w-31-(i==KEYBOARD_LANGUAGE ? 16 : 0),box.h,
                keyboard_tool_label(i),INK,1,false);
      if (i==KEYBOARD_LANGUAGE) linux_icon(IC_DOWN,box.x+box.w-18,box.y+7,14,DIM,0);
    }
  }
}
void linux_draw_behind_chat(void) {
  windows_draw_behind_chat(window_content);
}
void linux_surface_draw(int w, int h) {
  static bool first = true;
  static bool offer_provider;
  windows_size(w, h);
  if (first) {
    first = false;
    first_wifi = access("/etc/agenticos/wifi-onboarded", F_OK) != 0 &&
                 access("/etc/agenticos/wifi-ready", F_OK) != 0;
    if (ota_view_from_media()) { first_wifi=false; linux_open_panel(WIN_OTA); }
    else if (install_view_active()) {
      first_wifi=false;
      installer_session=true;
      install_view_poll();
      window_open(WIN_INSTALL);
    }
    else {
      offer_provider = access(LOCAL_AI_OFFER, F_OK) == 0;
      if (first_wifi) {
        bool saved=access("/etc/agenticos/wifi.conf",R_OK)==0;
        first_wifi_after=hal.millis()+(saved ? 20000 : 12000);
      }
    }
  }
  // 安裝完成後，首次進入 Agent 才選擇供應商。
  if (offer_provider && desktop_agent() && !windows_desktop_showing() && !first_wifi && !power_waiting() && !window_get(WIN_WIFI)->open &&
      !window_get(WIN_PROVIDER)->open && !screen_guard_active()) {
    offer_provider = false;
    if (!access(LOCAL_AI_OFFER,F_OK) && access("/etc/agenticos/provider.json", R_OK) != 0) {
      linux_open_panel(WIN_PROVIDER);
    } else {
      unlink(LOCAL_AI_OFFER);
    }
  }
  windows_draw(window_content);
  if (!desktop_simple() || windows_desktop_showing())
    shell_draw_dock(w,h,!shell_menu_active() && !linux_context_menu_active() && !windows_switcher_active() &&
                    !windows_adjusting() && !windows_splitting() && !keyboard_shown);
  notification_banner_draw(w);
  if (windows_switcher_active()) {
    windows_switcher_draw();
    return;
  }
  if (!keyboard_shown) {
    shell_draw_menu(h);
    context_draw();
    return;
  }
  struct ControlRect f=keyboard_frame(w,h);
  linux_protect_retained_regions();
  linux_viewport(f.x,f.y,f.x,f.y,f.w,f.h);
  floating_keyboard_draw(f.w,f.h);
  linux_viewport(0,0,0,0,0,0);
  shell_draw_menu(h);
  context_draw();
}
void linux_fullscreen_draw(int w,int h) {
  enum WinId id = window_fullscreen_id();
  if (id != WIN_NONE) {
    control_hint_owner(id);
    window_content(id,w,h);
    control_hint_owner(WIN_NONE);
  }
  if (windows_switcher_active()) windows_switcher_draw();
}
void linux_fullscreen_tap(int x,int y,int w,int h) {
  if (windows_switcher_active()) windows_switcher_tap(x,y);
  else {
    enum WinId id = window_fullscreen_id();
    if (id != WIN_NONE) window_hit(id,x,y,w,h);
  }
}
static bool floating_keyboard_tap(int x,int y,int w) {
  if (y<KEYBOARD_BAR_HEIGHT) {
    struct ControlRect target;
    int button = keyboard_tool_at(x,y,w,0,&target);
    if (button==KEYBOARD_LANGUAGE || button==KEYBOARD_EMOJI) {
      enum KeyboardPopup popup=button==KEYBOARD_LANGUAGE ? KEYBOARD_METHODS : KEYBOARD_REACTIONS;
      keyboard_popup=keyboard_popup==popup ? KEYBOARD_CLOSED : popup;
    }
    else {
      keyboard_popup=KEYBOARD_CLOSED;
      switch (button) {
      case KEYBOARD_VOICE: on_key(KEY_F3,true); on_key(KEY_F3,false); break;
      case KEYBOARD_HISTORY: linux_open_panel(WIN_CLIPBOARD_HISTORY); break;
      case KEYBOARD_SETTINGS: linux_open_panel(WIN_INPUT); break;
      case KEYBOARD_HIDE: keyboard_hide(); break;
      case KEYBOARD_COPY: case KEYBOARD_PASTE: clipboard_action(button==KEYBOARD_PASTE); break;
      }
    }
    return true;
  }
  keyboard_tap(x,y,w,KEYBOARD_HEIGHT+KEYBOARD_BAR_HEIGHT,character,keyboard_accept);
  return true;
}
bool linux_surface_tap(int x, int y, int w, int h) {
  windows_size(w, h);
  if (windows_switcher_active()) {
    windows_switcher_tap(x,y);
    return true;
  }
  if (windows_adjusting()) { windows_cancel_move(); return true; }
  if (shell_menu_tap(x,y,h)) return true;
  if (context_tap(x, y)) return true;
  input_caret_reset();
  if (notification_banner_tap(x,y,w))
    return true;
  struct ControlRect f=keyboard_frame(w,h);
  if (keyboard_shown && control_contains(f,x,y)) return floating_keyboard_tap(x-f.x,y-f.y,f.w);
  keyboard_popup=KEYBOARD_CLOSED;
  if (windows_locker_tap(x,y)) return true;
  if (shell_dock_tap(x,y,w,h)) return true;
  enum WinId focused = window_focus();
  bool log_editing = window_focus() == WIN_TOOL_LOG && tool_log_editor();
  if (windows_press(x, y, window_hit)) {
    if ((focused == WIN_QUICK_LAUNCH || focused == WIN_INPUT || focused == WIN_CLIPBOARD_HISTORY ||
         focused == WIN_CHARACTERS || focused == WIN_THREAD_OPTIONS || focused == WIN_DESKTOP_NAME || focused == WIN_CALCULATOR) &&
        focused != window_focus())
      keyboard_hide();
    if (log_editing && window_focus() != WIN_TOOL_LOG) {
      tool_log_hide_result();
      desktop_discard_input();
      keyboard_hide();
    }
    return true;
  }
  if (!desktop_agent() || desktop_official_agent() || desktop_mode_menu() || windows_desktop_showing()) return false;
  struct DockWorkspace area = desktop_chat_workspace(w,h);
  int base_x = x-area.x, base_y = y-area.y;
  if (desktop_toolbar_tap(base_x,base_y,agent_sidebar_width(area.w),area.h)) return true;
  return desktop_edit_hit(x, y);
}
bool linux_workspace_swipe(enum TouchpadSwipe swipe) {
  if (!linux_screen_awake() || !windows_desktop_switch_available() ||
      windows_adjusting() || windows_splitting() || desktop_mode_menu())
    return false;
  unsigned desktop = windows_desktop_current();
  switch (swipe) {
  case TOUCHPAD_SWIPE_LEFT:
    return desktop < windows_desktop_count() && windows_desktop_switch(desktop+1);
  case TOUCHPAD_SWIPE_RIGHT:
    return desktop > 1 && windows_desktop_switch(desktop-1);
  case TOUCHPAD_SWIPE_UP:
    linux_context_dismiss();
    windows_switcher_cancel();
    shell_menu_open_desktops();
    return true;
  case TOUCHPAD_SWIPE_DOWN:
    linux_context_dismiss();
    shell_menu_close();
    windows_desktop_toggle();
    return true;
  default:
    return false;
  }
}

bool linux_surface_key(unsigned key, bool down) {
  static bool duplicate_held;
  static bool notification_shortcut_held;
  /* Ctrl/Command 作系統剪貼簿捷徑。沒有選取文字時，終端機的 Ctrl+C 仍可中斷程序。 */
  unsigned mod = key == KEY_LEFT_CTRL ? 1 : key == KEY_RIGHT_CTRL ? 2 :
                 key == KEY_LEFT_SUPER ? 4 : key == KEY_RIGHT_SUPER ? 8 :
                 key == KEY_LEFT_SHIFT ? 16 : key == KEY_RIGHT_SHIFT ? 32 :
                 key == KEY_LEFT_ALT ? 64 : key == KEY_RIGHT_ALT ? 128 : 0;
  if (mod) key_modifiers = down ? key_modifiers | mod : key_modifiers & ~mod;
  if (panel_activation_key && key == panel_activation_key) {
    if (!down) panel_activation_key = 0;
    return true;
  }
  if (media_fullscreen_key && key == media_fullscreen_key) {
    if (!down) media_fullscreen_key = 0;
    return true;
  }
  if (key == KEY_D && duplicate_held) {
    duplicate_held = down;
    return true;
  }
  bool ctrl = key_modifiers & MOD_CTRL, shift = key_modifiers & MOD_SHIFT;
  bool command = key_modifiers & MOD_COMMAND, alt = key_modifiers & MOD_ALT;
  if (color_meter_selection_key(key,down,shift,windows_width(),windows_height()+LINUX_STATUS_HEIGHT)) return true;
  if (windows_splitting()) {
    if (down && key == KEY_ESCAPE) {
      windows_cancel_move();
      panel_activation_key = key;
    }
    return true;
  }
  if (windows_adjusting()) {
    windows_adjust_key(key,down,shift);
    if (down && !windows_adjusting()) panel_activation_key = key;
    return true;
  }
  if (key == KEY_F1 && ctrl && command && !alt && !shift && !screenshot_selecting()) {
    if (down) {
      if (window_focus() == WIN_INPUT && keyboard_page == KEYBOARD_SHORTCUTS) {
        window_close(WIN_INPUT);
        keyboard_hide();
      } else linux_open_shortcuts();
      panel_activation_key = key;
    }
    return true;
  }
  if (key==KEY_ESCAPE && ctrl && shift && !command && !alt && !screenshot_selecting()) {
    if (down) {
      keyboard_hide();
      monitor_open_processes();
      panel_activation_key=key;
    }
    return true;
  }
  if (key == KEY_PASTE && (clipboard_shortcut_held || (ctrl && command && !shift && !alt))) {
    if (down && !clipboard_shortcut_held) {
      if (window_focus() == WIN_CLIPBOARD_HISTORY) {
        window_close(WIN_CLIPBOARD_HISTORY);
        keyboard_hide();
      } else linux_open_panel(WIN_CLIPBOARD_HISTORY);
    }
    clipboard_shortcut_held = down;
    return true;
  }
  if (key == KEY_N && (notification_shortcut_held || (command && shift && !ctrl && !alt))) {
    if (down && !notification_shortcut_held) {
      if (window_focus() == WIN_NOTIFICATIONS) window_close(WIN_NOTIFICATIONS);
      else linux_open_panel(WIN_NOTIFICATIONS);
    }
    notification_shortcut_held = down;
    return true;
  }
  if (key == KEY_SPACE && (characters_shortcut_held || (ctrl && command && !shift && !alt))) {
    if (down && !characters_shortcut_held) {
      if (window_focus() == WIN_CHARACTERS) {
        window_close(WIN_CHARACTERS);
        keyboard_hide();
      } else linux_open_panel(WIN_CHARACTERS);
    }
    characters_shortcut_held = down;
    return true;
  }
  if (key == KEY_SPACE && (launch_shortcut_held || ((alt != command) && !ctrl && !shift))) {
    if (down && !launch_shortcut_held) {
      if (window_focus() == WIN_QUICK_LAUNCH) {
        window_close(WIN_QUICK_LAUNCH);
        keyboard_hide();
      } else linux_open_panel(WIN_QUICK_LAUNCH);
    }
    launch_shortcut_held = down;
    return true;
  }
  bool chat_launcher = window_focus() == WIN_QUICK_LAUNCH && quick_launch_conversations();
  if (key == KEY_K && (chat_search_shortcut_held ||
      ((ctrl != command) && !shift && !alt && (chat_launcher || desktop_conversation_search_allowed())))) {
    if (down && !chat_search_shortcut_held) {
      if (chat_launcher) window_close(WIN_QUICK_LAUNCH);
      else linux_open_conversation_search();
    }
    chat_search_shortcut_held = down;
    return true;
  }
  if (down && key==KEY_ESCAPE && share_drag.active) { linux_share_cancel(); return true; }
  if (mod & MOD_ALT) files_drag_copy(alt);
  if (down && !mod && key == KEY_ESCAPE && shell_dock_drag_cancel()) return true;
  if (down && !mod && files_drag_cancel() && key == KEY_ESCAPE) return true;
  if (screenshot_key(key,down,command,shift,alt,ctrl)) {
    context.open = false;
    terminal_scroll_cancel();
    return true;
  }
  if (key == KEY_HOME && (other_windows_key_held || (ctrl && command && !alt && !shift))) {
    if (down && !other_windows_key_held) {
      context.open=false;
      shell_menu_close();
      windows_other_action(true);
    }
    other_windows_key_held=down;
    return true;
  }
  if (key == KEY_D && (show_desktop_key_held || (ctrl && command && !alt && !shift))) {
    if (down && !show_desktop_key_held) {
      context.open = false;
      shell_menu_close();
      windows_desktop_toggle();
    }
    show_desktop_key_held = down;
    return true;
  }
  // 重複按鍵或先放開修飾鍵時，不要連續新增或關閉多個桌面。
  if (key == KEY_N && (desktop_new_held || (ctrl && command && !alt))) {
    if (down && !desktop_new_held) {
      if (shift) window_move_to_new_desktop(window_focus());
      else windows_desktop_create();
    }
    desktop_new_held = down;
    return true;
  }
  if (key == KEY_W && (desktop_close_held || (ctrl && command && !alt && !shift))) {
    if (down && !desktop_close_held) windows_desktop_close(windows_desktop_current());
    desktop_close_held = down;
    return true;
  }
  // Mac 主機本身使用 Command+Tab 切換 App，提供同一選單的另一組快捷鍵。
  if (command && !alt && !shift && ((key == KEY_TAB && !ctrl) || (key == KEY_G && ctrl))) {
    if (down) {
      linux_context_dismiss();
      windows_switcher_cancel();
      shell_menu_open_desktops();
      panel_activation_key = key;
    }
    return true;
  }
  if ((key == KEY_PAGEUP || key == KEY_PAGEDOWN) && ctrl && command && !alt) {
    if (down) {
      int target = (int)windows_desktop_current() + (key == KEY_PAGEUP ? -1 : 1);
      if (target > 0) {
        if (shift) window_move_to_desktop(window_focus(),(unsigned)target);
        else windows_desktop_switch((unsigned)target);
      }
      panel_activation_key = key;
    }
    return true;
  }
  if (windows_switcher_key(key,down,alt,shift)) {
    if (down && !windows_switcher_active()) panel_activation_key = key;
    return true;
  }
  if (!ctrl && !command && !alt && windows_locker_key(key,down,shift)) return true;
  if (key == KEY_F4 && alt && !ctrl && !command && !shift) {
    if (down) {
      context.open = false;
      shell_menu_close();
      windows_title_action(window_focus(),WINDOW_ACTION_CLOSE);
      panel_activation_key = key;
    }
    return true;
  }
  if (key == KEY_TAB && alt && !command) {
    if (down) {
      context.open = false;
      shell_menu_close();
      windows_switcher_open(!ctrl,shift);
    }
    return true;
  }
  if (key == KEY_F10 && ctrl && shift && !command && !alt && window_focus() == WIN_FILES &&
      window_fullscreen_id() == WIN_NONE && !windows_adjusting() && !screenshot_selecting()) {
    if (down) {
      if (linux_context_menu_active() && context.file_tab) {
        context.open = false;
        desktop_invalidate();
      } else open_file_tab_menu();
      panel_activation_key = key;
    }
    return true;
  }
  if (key == KEY_F10 && shift && !ctrl && !command && !alt && window_focus() == WIN_FILES &&
      window_fullscreen_id() == WIN_NONE && !windows_adjusting() && !screenshot_selecting() &&
      files_sidebar_focused(window_get(WIN_FILES)->w-4)) {
    if (down) {
      if (linux_context_menu_active()) {
        context.open = false;
        desktop_invalidate();
      } else open_files_sidebar_menu();
      panel_activation_key = key;
    }
    return true;
  }
  if (key == KEY_F10 && shift && !ctrl && !command && !alt && window_focus() != WIN_NONE &&
      window_fullscreen_id() == WIN_NONE && !desktop_mode_menu() && !screenshot_selecting()) {
    if (down) {
      if (linux_context_menu_active() && context.title) {
        context.open = false;
        desktop_invalidate();
      } else open_window_title_menu(window_focus());
      panel_activation_key = key;
    }
    return true;
  }
  if (alt && !ctrl && !command && !shift && (key == KEY_F7 || key == KEY_F8) &&
      window_focus() != WIN_NONE && window_fullscreen_id() == WIN_NONE &&
      !desktop_mode_menu() && !screenshot_selecting()) {
    if (down) {
      context.open = false;
      shell_menu_close();
      files_drag_cancel();
      keyboard_hide();
      windows_title_action(window_focus(),key == KEY_F7 ? WINDOW_ACTION_MOVE : WINDOW_ACTION_RESIZE);
      panel_activation_key = key;
    }
    return true;
  }
  if (shell_menu_active() || (key == KEY_F10 && window_fullscreen_id() == WIN_NONE)) {
    if (down && key == KEY_F10 && !shell_menu_active()) {
      context.open = false;
      files_drag_cancel();
      terminal_scroll_cancel();
      windows_cancel_move();
    }
    if (shell_menu_key(key,down,shift)) {
      if (down && (key == KEY_F10 || !shell_menu_active())) panel_activation_key = key;
      return true;
    }
  }
  if (context_key(key,down)) return true;
  if (!ctrl && !command && !alt && !keyboard_shown &&
      shell_desktop_key(key,down,shift,windows_width(),windows_height())) {
    if (down) panel_activation_key = key;
    return true;
  }
  if (key == KEY_COPY && ctrl && command && !alt && !shift) {
    if (down) {
      display_color_toggle();
      panel_activation_key = key;
    }
    return true;
  }
  if (ctrl && command && !alt && (key == KEY_EQUAL || (!shift && (key == KEY_M || key == KEY_MINUS)))) {
    if (down) {
      if (key == KEY_M) magnifier_toggle();
      else magnifier_step(key == KEY_EQUAL);
      panel_activation_key = key;
    }
    return true;
  }
  bool redo_key = (key == KEY_Z && shift) || (key == KEY_Y && !shift);
  if ((redo_key || (!shift && (key == KEY_T || key == KEY_CUT || key == KEY_Z))) && ctrl && command && !alt &&
      window_can_pin(window_focus()) && window_fullscreen_id() == WIN_NONE &&
      !desktop_mode_menu() && !screenshot_selecting()) {
    if (down) {
      if (key != KEY_T) shell_menu_close();
      windows_title_action(window_focus(),redo_key ? WINDOW_ACTION_REDO : key == KEY_Z ? WINDOW_ACTION_UNDO :
                           key == KEY_CUT ? WINDOW_ACTION_SWAP : WINDOW_ACTION_PIN);
      panel_activation_key = key;
    }
    return true;
  }
  if (ctrl && command && !alt && !shift && windows_place_key(key,down)) {
    if (down) shell_menu_close();
    return true;
  }
  if (ctrl && command && !alt && shift && key>=KEY_6 && key<=KEY_0 && window_focus()!=WIN_NONE) {
    if (down) {
      window_place(window_focus(),WINDOW_TOP_THIRD+(key-KEY_6));
      shell_menu_close();
    }
    return true;
  }
  if (ctrl && command && !alt && shift && (key == KEY_UP || key == KEY_DOWN) && window_focus() != WIN_NONE) {
    if (down) {
      window_place(window_focus(),key == KEY_UP ? WINDOW_TOP : WINDOW_BOTTOM);
      shell_menu_close();
    }
    return true;
  }
  if (ctrl && command && alt && windows_split_key(key,down,shift)) {
    if (down) shell_menu_close();
    return true;
  }
  enum WinId target = window_focus();
  bool clipboard_modifiers = ctrl || command;
  if (target==WIN_NONE && desktop_official_agent() && !windows_desktop_showing()) {
    if ((clipboard_modifiers && !alt && key==KEY_PASTE) ||
        (shift && !ctrl && !command && !alt && key==KEY_INSERT)) {
      if (down) clipboard_action(true);
      return true;
    }
    return false;
  }
  if (target == WIN_SCREENSHOT) return screenshot_panel_key(key,down,shift);
  if (target == WIN_TERMINAL) {
    if (!down || mod) return true;
    if (key == KEY_R && ctrl && shift && !command && !alt) {
      terminal_rename_open();
      return true;
    }
    if (terminal_rename_editor()) {
      if (key == KEY_ESCAPE) terminal_rename_cancel();
      else if (key == KEY_ENTER || key == KEY_KP_ENTER) terminal_rename_accept();
      else if (clipboard_modifiers && !alt && (key == KEY_COPY || key == KEY_PASTE))
        clipboard_action(key == KEY_PASTE);
      else if (key == KEY_INSERT && shift && !alt && !clipboard_modifiers) clipboard_action(true);
      else if (!clipboard_modifiers && !alt &&
               (key == KEY_BACKSPACE || key == KEY_TAB || text_key(key,shift) >= 32)) {
        input_caret_reset();
        return false;
      }
      if (!terminal_rename_editor()) {
        panel_activation_key = key;
        keyboard_hide();
      }
      return true;
    }
    if (key == KEY_TAB && ctrl && !command && !alt) {
      terminal_focus_relative(shift ? "previous" : "next",0);
      keyboard_hide();
      return true;
    }
    if (!alt && (ctrl != command) && terminal_font_key(key,shift)) return true;
    if (key == KEY_T && ((command && shift && !ctrl && !alt) || (ctrl && alt && !shift && !command))) {
      terminal_reopen_last_tab();
      keyboard_hide();
    } else if (key == KEY_K && ctrl && shift && !alt && !command) {
      terminal_clear_output(TERMINAL_CLEAR_SCROLLBACK);
      keyboard_hide();
    } else if (alt && !ctrl && !command && terminal_pane_key(key,shift)) keyboard_hide();
    else if (ctrl && shift && !alt && !command && terminal_move_tab_key(key)) keyboard_hide();
    else if (shift && !alt && clipboard_modifiers && terminal_mark_key(key)) keyboard_hide();
    else if (shift && !alt && (ctrl || command) && (key == KEY_D || key == KEY_O)) {
      terminal_directory_action(key == KEY_D);
      keyboard_hide();
    } else if (key == KEY_S && !alt && (command || (ctrl && shift))) {
      terminal_export(command && shift);
      keyboard_hide();
    } else if (terminal_tab_key(key,(ctrl && shift) || command,ctrl && !shift)) keyboard_hide();
    else if (key == KEY_F && !alt && (command || (ctrl && shift))) terminal_find_open();
    else if (key == KEY_PASTE && clipboard_modifiers && !alt) clipboard_action(true);
    else if (key == KEY_COPY && !alt &&
             (command || (ctrl && (shift || terminal_find_editor() || terminal_has_selection()))))
      clipboard_action(false);
    else if (shift && key == KEY_INSERT) clipboard_action(true);
    else if (terminal_find_editor()) {
      if (key == KEY_B && clipboard_modifiers && !alt && !shift) {
        terminal_find_toggle_word();
      } else if (key == KEY_ESCAPE) {
        terminal_find_close();
        keyboard_hide();
      } else if (key == KEY_ENTER || key == KEY_KP_ENTER ||
                 (key == KEY_F3 && !alt && !clipboard_modifiers)) {
        if (!desktop_commit_input()) {
          terminal_find_move(shift ? 1 : -1);
          keyboard_hide();
        }
      } else if (!clipboard_modifiers && !alt && (key == KEY_BACKSPACE || key == KEY_TAB || text_key(key,shift) >= 32)) {
        input_caret_reset();
        return false;
      }
    } else {
      terminal_key(key,shift,ctrl,alt);
    }
    input_caret_reset();
    return true;
  }
  if (target == WIN_FILES && clipboard_modifiers && !alt && files_tab_key(key,down,shift)) {
    if (down) keyboard_hide();
    return true;
  }
  if (target == WIN_FILE_TRANSFERS) {
    const struct Window *p = window_get(target);
    return files_transfers_key(key,down,p->w-4,p->h-40);
  }
  if (target == WIN_FILES && clipboard_modifiers && alt && !shift && !files_editor() &&
      (key == KEY_S || key == KEY_O)) {
    if (down) files_layout_action(key == KEY_S);
    return true;
  }
  if (target == WIN_FILES && clipboard_modifiers && !alt && !shift &&
      !files_editor() && (key == KEY_1 || key == KEY_2 || key == KEY_3)) {
    if (down) files_set_presentation(key == KEY_1 ? FILE_LARGE_ICONS : key == KEY_2 ? FILE_LIST_VIEW : FILE_SMALL_ICONS);
    return true;
  }
  if (target == WIN_FILES) {
    const struct Window *p = window_get(target);
    int w = p->w-4, h = p->h-40-FILES_TAB_STRIP;
    if (ctrl && !command && !alt && !files_editor() &&
        ((shift && key == KEY_EQUAL) || (!shift && (key == KEY_KP_PLUS || key == KEY_0)))) {
      if (down) files_fit_columns(w,key == KEY_0);
      return true;
    }
    if (!clipboard_modifiers && !alt && files_sidebar_key(key,down,w,h)) {
      if (down && (key == KEY_F6 || key == KEY_ENTER || key == KEY_KP_ENTER ||
                   key == KEY_SPACE || key == KEY_ESCAPE)) panel_activation_key = key;
      return true;
    }
    if (!alt && !files_editor() && clipboard_modifiers) {
      bool open = !shift && (key == KEY_O || (command && key == KEY_DOWN));
      if (open && (files_sidebar_focused(w) || files_can_transfer(FILE_OPEN_ENTRY))) {
        if (down) {
          panel_activation_key = key;
          if (files_sidebar_focused(w)) files_sidebar_action(FOLDER_OPEN,w,h);
          else files_transfer(FILE_OPEN_ENTRY);
        }
        return true;
      }
      if (shift && key == KEY_K) {
        if (down) {
          panel_activation_key = key;
          files_apply_tab_action(FILE_TAB_DUPLICATE,-1);
        }
        return true;
      }
    }
    if (files_sidebar_focused(w)) {
      enum FolderAction action = files_sidebar_shortcut(key,clipboard_modifiers,shift,alt);
      if (action != FOLDER_ACTIONS) {
        if (down) {
          files_sidebar_action(action,w,h);
          panel_activation_key = key;
        }
        return true;
      }
      if (clipboard_modifiers && !alt && (key == KEY_A || (shift && key == KEY_I))) return true;
    }
  }
  if (target == WIN_FILES && clipboard_modifiers && !alt && !shift && !files_editor() &&
      (key == KEY_ENTER || key == KEY_KP_ENTER) && files_open_folder_tab(down)) {
    if (down) panel_activation_key = key;
    return true;
  }
  if (target == WIN_FILES && files_navigation_key(key,down,key_modifiers & MOD_ALT,command)) return true;
  if (target == WIN_FILES && !files_editor() && ((ctrl && !shift && key == KEY_H) ||
      (command && shift && key == KEY_PERIOD))) {
    if (down) files_toggle_hidden();
    return true;
  }
  if (target == WIN_FILES && !files_editor() && ((clipboard_modifiers && key == KEY_L) ||
      (command && shift && key == KEY_G) || ((key_modifiers & MOD_ALT) && key == KEY_D))) {
    if (down) files_location_open();
    return true;
  }
  if (target == WIN_FILES && !files_editor() &&
      ((clipboard_modifiers && !shift && key == KEY_I) ||
       ((key_modifiers & MOD_ALT) && (key == KEY_ENTER || key == KEY_KP_ENTER)))) {
    if (down) files_show_info();
    return true;
  }
  if (target == WIN_FILES && !files_editor() && clipboard_modifiers && key == KEY_F) {
    if (down) {
      if (shift) files_find_content();
      else files_find();
    }
    return true;
  }
  if (target == WIN_FILES && !files_editor() && clipboard_modifiers && !alt && !shift && key == KEY_P) {
    if (down && files_can_transfer(FILE_PRINT)) {
      panel_activation_key=key;
      files_transfer(FILE_PRINT);
    }
    return true;
  }
  if (target == WIN_FILES && clipboard_modifiers && !alt && !shift && key == KEY_R &&
      files_can_transfer(FILE_SHOW_LINK_TARGET)) {
    if (down) files_transfer(FILE_SHOW_LINK_TARGET);
    return true;
  }
  if (target == WIN_FILES && !files_editor() && clipboard_modifiers && shift && !alt && key == KEY_O) {
    if (down) files_recent();
    return true;
  }
  if (target == WIN_FILES && clipboard_modifiers && !shift && !alt && files_search_shortcut(key,down))
    return true;
  if (target == WIN_FILES && clipboard_modifiers && !alt && !shift && key == KEY_A &&
      files_can_transfer(FILE_SELECT_ALL)) {
    if (down) files_transfer(FILE_SELECT_ALL);
    return true;
  }
  if (target == WIN_FILES && !files_editor() && clipboard_modifiers && !alt && shift) {
    enum FileAction action = key == KEY_A ? FILE_SELECT_NONE : key == KEY_I ? FILE_SELECT_INVERT :
                             key == KEY_E ? FILE_SELECT_EXTENSION : key == KEY_B ? FILE_SELECT_STEM :
                             key == KEY_H ? FILE_SELECT_HIDDEN : key == KEY_J ? FILE_SELECT_CATEGORY :
                             key == KEY_D ? FILE_SELECT_DAY : FILE_ACTIONS;
    if (action != FILE_ACTIONS && (key == KEY_A || key == KEY_I || files_can_transfer(action))) {
      if (down) files_transfer(action);
      return true;
    }
  }
  if (target == WIN_FILES && clipboard_modifiers && !alt && !shift && key == KEY_D &&
      files_can_transfer(FILE_DUPLICATE)) {
    if (down) {
      duplicate_held = true;
      files_transfer(FILE_DUPLICATE);
    }
    return true;
  }
  if (target == WIN_FILES && ctrl && alt && !shift && !command && key == KEY_N &&
      files_can_transfer(FILE_GROUP_SELECTION)) {
    if (down) {
      panel_activation_key = key;
      files_transfer(FILE_GROUP_SELECTION);
    }
    return true;
  }
  if (target == WIN_MONITOR && (clipboard_modifiers || (key_modifiers & MOD_ALT)) && key == KEY_F) {
    if (down) monitor_find();
    return true;
  }
  if (target == WIN_GIT_STATUS && clipboard_modifiers && !shift && !alt && key == KEY_F) {
    if (down) git_view_find();
    return true;
  }
  if (target == WIN_HARDWARE && clipboard_modifiers && !shift && !alt && key == KEY_F) {
    if (down) hardware_find();
    return true;
  }
  if (target == WIN_MONITOR && clipboard_modifiers && !shift && !alt && key == KEY_S && monitor_export_log(down)) {
    if (down) {
      keyboard_hide();
      panel_activation_key = key;
    }
    return true;
  }
  if (target == WIN_FILES && !files_editor() && clipboard_modifiers &&
      (key == KEY_COPY || key == KEY_CUT || key == KEY_PASTE)) {
    if (down) {
      enum FileAction action = key == KEY_COPY ? FILE_COPY : key == KEY_CUT ? FILE_CUT : FILE_PASTE;
      if (action == FILE_PASTE && shift && files_can_transfer(FILE_PASTE_KEEP_BOTH)) action = FILE_PASTE_KEEP_BOTH;
      files_transfer(action);
    }
    return true;
  }
  if (target == WIN_FILES && !files_editor() && clipboard_modifiers && !alt && (key == KEY_Z || redo_key)) {
    if (down) files_transfer(redo_key ? FILE_REDO_RENAME : FILE_UNDO_RENAME);
    return true;
  }
  if (target == WIN_TIME && clipboard_modifiers && !shift && !alt && key == KEY_Z &&
      clock_timer_undo_lap(down)) return true;
  if (target == WIN_TIME && clipboard_modifiers && !shift && !alt && key == KEY_COPY &&
      clock_timer_copy_laps(down)) return true;
  if (key==KEY_INSERT && shift && !alt && !clipboard_modifiers && editable(target)) {
    if (down) clipboard_action(true);
    return true;
  }
  if (clipboard_modifiers && (key == KEY_COPY || key == KEY_PASTE) &&
      (editable(target) || (key == KEY_COPY &&
       (target == WIN_NONE || target == WIN_PROVIDER || target == WIN_MONITOR ||
        (target == WIN_WIFI && net_page == NET_LOOKUP)) && clipboard_can_copy(target)))) {
    if (down) clipboard_action(key == KEY_PASTE);
    return true;
  }
  if (target==WIN_ABOUT && !mod && !ctrl && !command && !alt &&
      shell_about_key(key,down,shift)) {
    if (down && window_focus()!=WIN_ABOUT) panel_activation_key=key;
    return true;
  }
  if (target == WIN_WIDGET_GALLERY && !mod && !ctrl && !command && !alt)
    return desktop_widget_gallery_key(key,down,shift,window_get(target)->h-40);
  if ((target == WIN_PDF_READER || target == WIN_IMAGE_VIEWER) && !alt &&
      ((!mod && !ctrl && !command) || key == KEY_EQUAL || key == KEY_MINUS || key == KEY_0 ||
       (target == WIN_PDF_READER && clipboard_modifiers && key == KEY_G) ||
       key == KEY_KP_PLUS || key == KEY_KP_MINUS || key == KEY_KP_0))
    return files_reader_key(target,key,down,shift);
  if (target == WIN_CALCULATOR && !mod && !ctrl && !command && !alt)
    return calculator_key(key,down,shift);
  if (target == WIN_COLOR_METER && !alt)
    return color_meter_key(key,down,shift,clipboard_modifiers);
  if (target == WIN_NOTIFICATIONS && !alt) {
    bool read_all = clipboard_modifiers && shift && key == KEY_A;
    if ((read_all || (!ctrl && !command)) &&
        notification_view_key(key,down,read_all,window_get(target)->h-40)) return true;
  }
  if (target == WIN_TIME && !ctrl && !command && !alt &&
      clock_timer_key(key,down,shift,keyboard_content_height(target,window_get(target)->h-40))) {
    if (down && (key == KEY_ESCAPE || key == KEY_ENTER || key == KEY_KP_ENTER ||
                 (key == KEY_SPACE && !clock_timer_editor()))) panel_activation_key = key;
    if (!clock_timer_editor()) keyboard_hide();
    return true;
  }
  if (target == WIN_SETTINGS) {
    if (!alt && !shift && ((clipboard_modifiers && key == KEY_F) || (ctrl && key == KEY_E))) {
      if (down) linux_open_settings_search();
      return true;
    }
    if (!ctrl && !command && !alt && shell_settings_key(key,down,shift)) {
      if (down && (key == KEY_ESCAPE || key == KEY_ENTER || key == KEY_KP_ENTER ||
                   key == KEY_SPACE)) panel_activation_key = key;
      return true;
    }
  }
  if (target == WIN_DOCK && !ctrl && !command && !alt && shell_dock_settings_key(key,down,shift)) {
    if (down && key == KEY_ESCAPE) panel_activation_key = key;
    return true;
  }
  if (target == WIN_STARTUP_APPS && !ctrl && !command && !alt && startup_apps_panel_key(key,down,shift)) {
    if (down && (key == KEY_ESCAPE || key == KEY_ENTER || key == KEY_KP_ENTER || key == KEY_SPACE))
      panel_activation_key = key;
    return true;
  }
  if (target == WIN_POWER_PROFILE && !ctrl && !command && !alt &&
      power_profile_key(key,down,shift,window_get(target)->h-40)) {
    if (down && (key == KEY_ESCAPE || key == KEY_ENTER || key == KEY_KP_ENTER || key == KEY_SPACE))
      panel_activation_key = key;
    return true;
  }
  if (target == WIN_USAGE && !mod && key == KEY_F5) {
    if (down) usage_request(desktop_conversation_draft());
    return true;
  }
  if (target == WIN_USAGE && !mod && (key == KEY_LEFT || key == KEY_RIGHT)) {
    if (down) {
      usage_selected = (usage_selected+(key == KEY_RIGHT ? 1 : USAGE_TAB_COUNT-1))%USAGE_TAB_COUNT;
      desktop_invalidate();
    }
    return true;
  }
  if (target == WIN_MEMORY && !alt && (!mod || clipboard_modifiers)) {
    const struct Window *p = window_get(target);
    bool handled = memory_view_key(key,down,shift,clipboard_modifiers,p->w-4,keyboard_content_height(target,p->h-40));
    if (handled && !memory_view_editor()) keyboard_hide();
    if (handled && down && !p->open) panel_activation_key = key;
    if (handled) return true;
  }
  if (target == WIN_QUICK_LAUNCH || target == WIN_CLIPBOARD_HISTORY) {
    if (mod) return false;
    if (ctrl || command || alt) return true;
    if (down) input_caret_reset();
    const struct Window *p = window_get(target);
    int h = keyboard_content_height(target,p->h-40);
    bool handled = target == WIN_QUICK_LAUNCH ? quick_launch_key(key,down,shift,h)
                                            : clipboard_view_key(key,down,shift,h);
    if (!p->open) {
      keyboard_hide();
      if (down) panel_activation_key = key;
    }
    return handled;
  }
  if (target == WIN_CHARACTERS) {
    if (mod) return false;
    if (ctrl || command || alt) return true;
    const struct Window *p = window_get(target);
    bool handled = character_view_key(key,down,shift,p->w-4,keyboard_content_height(target,p->h-40));
    if (!p->open) {
      keyboard_hide();
      if (down) panel_activation_key = key;
    }
    return handled;
  }
  if (target == WIN_TEXT_EDITOR) {
    if (alt && !clipboard_modifiers && down && (key == KEY_UP || key == KEY_DOWN))
      text_editor_move_lines(key == KEY_DOWN,shift);
    return alt || text_editor_key(key,down,shift,clipboard_modifiers);
  }
  if (target == WIN_DESKTOP_NAME) {
    if (!down || mod || ctrl || command || alt) return true;
    input_caret_reset();
    if (key==KEY_ESCAPE || key==KEY_ENTER || key==KEY_KP_ENTER) {
      shell_desktop_name_finish(key!=KEY_ESCAPE);
      panel_activation_key=key;
      return true;
    }
    return key!=KEY_BACKSPACE && text_key(key,shift)<32;
  }
  if (target == WIN_THREAD_OPTIONS) {
    if (mod || ctrl || command || alt) return true;
    if (down) input_caret_reset();
    bool handled = thread_options_key(key,down,shift);
    if (down && !thread_options_editor()) keyboard_hide();
    return handled;
  }
  if (remote_viewer(target)) {
    bool handled=remote_viewer_key(remote_viewer(target),key,down,shift,ctrl||command||alt);
    if (down && !remote_viewer_editing(remote_viewer(target))) keyboard_hide();
    return handled;
  }
  if (down && editable(target)) input_caret_reset();
  if (key==KEY_F4) { if(down)linux_open_panel(WIN_ACCOUNT); return true; }
  if (window_focus()==WIN_ACCOUNT) {
    if(down && key==KEY_ESCAPE)window_close(WIN_ACCOUNT);
    else if (down && key == KEY_TAB) {
      local_accounts_focused = !local_accounts_focused;
      desktop_invalidate();
    } else if (down && (key == KEY_F6 || (local_accounts_focused &&
               (key == KEY_ENTER || key == KEY_KP_ENTER || key == KEY_SPACE))))
      monitor_open_local_accounts();
    else if (down && (key == KEY_ENTER || key == KEY_KP_ENTER || key == KEY_SPACE))
      app_view_open_mail_settings();
    return true;
  }
  bool provider_input = window_focus()==WIN_PROVIDER;
  if(provider_input && provider_key(key,down))return true;
  if (window_focus() == WIN_DEVELOPMENT) return development_key(key,down);
  if (window_focus() == WIN_OTA) {
    const struct Window *p = window_get(WIN_OTA);
    return ota_view_key(key,down,p->w-4,p->h-40);
  }
  bool install_input=window_focus()==WIN_INSTALL;
  if (install_input && install_view_key(key,down)) return true;
  if (option_panel(target) && !ctrl && !command && !alt && option_key(target,key,down,shift)) {
    if (down && (key == KEY_ESCAPE || key == KEY_ENTER || key == KEY_KP_ENTER ||
                 key == KEY_SPACE)) panel_activation_key = key;
    return true;
  }
  if (target == WIN_AUDIO_DEVICES && !ctrl && !command && !alt) {
    if (key == KEY_M) {
      if (down && display_volume >= 0) toggle_desktop_mute();
      return true;
    }
    if (key==KEY_EQUAL || key==KEY_KP_PLUS || key==KEY_MINUS || key==KEY_KP_MINUS) {
      if (down && display_volume>=0) {
        linux_volume_step(key==KEY_EQUAL || key==KEY_KP_PLUS ? 1 : -1);
        refresh_desktop_volume();
      }
      return true;
    }
    if (audio_devices_key(key,down,window_get(target)->h-40)) {
      if (down) panel_activation_key = key;
      return true;
    }
  }
  if (target == WIN_VOLUME && !ctrl && !command && !alt && volume_key(key,down,shift)) {
    if (down && (key == KEY_ESCAPE || key == KEY_ENTER || key == KEY_KP_ENTER ||
                 key == KEY_SPACE)) panel_activation_key = key;
    return true;
  }
  if (target == WIN_INPUT) {
    if (mod) return false;
    if (!down || alt || ((ctrl || command) && !clipboard_modifiers)) return true;
    const struct Window *p = window_get(target);
    bool handled = keyboard_panel_key(key,shift,clipboard_modifiers,p->w-4,p->h-40);
    if (handled && (key == KEY_ESCAPE || key == KEY_ENTER || key == KEY_KP_ENTER || key == KEY_SPACE))
      panel_activation_key = key;
    return handled;
  }
  if (target == WIN_MOUSE || target == WIN_TOUCHPAD || target == WIN_MOUSE_KEYS) {
    if (!down || ctrl || command || alt) return true;
    if (key == KEY_ESCAPE) window_close(target);
    else if (target == WIN_MOUSE) mouse_settings_panel_key(key,shift);
    else if (target == WIN_TOUCHPAD) touchpad_settings_panel_key(key,shift);
    else mouse_keys_panel_key(key,shift);
    if (key == KEY_ESCAPE || key == KEY_ENTER || key == KEY_KP_ENTER || key == KEY_SPACE)
      panel_activation_key = key;
    return true;
  }
  if (target == WIN_DISPLAY && !ctrl && !command && !alt) {
    if (!down) return display_page != DISPLAY_MAIN;
    if (display_page == DISPLAY_IDLE_SETTINGS) {
      if (!screen_idle_panel_key(key,shift)) display_page = DISPLAY_MAIN;
      desktop_invalidate();
    } else if (display_page == DISPLAY_COLORS) {
      if (!display_color_panel_key(key,shift)) display_page = DISPLAY_MAIN;
      desktop_invalidate();
    } else if (display_page == DISPLAY_MAGNIFIER_PAGE) {
      if (!magnifier_panel_key(key,shift)) display_page = DISPLAY_MAIN;
      desktop_invalidate();
    } else if (display_page == DISPLAY_MOTION_PAGE) {
      if (!display_motion_panel_key(key,shift)) display_page = DISPLAY_MAIN;
      desktop_invalidate();
    } else if (display_page == DISPLAY_NIGHT_LIGHT_PAGE) {
      if (!night_light_panel_key(key,shift)) display_page = DISPLAY_MAIN;
      desktop_invalidate();
    } else if (display_page == DISPLAY_TEXT_PAGE) {
      if (!display_text_panel_key(key,shift)) display_page = DISPLAY_MAIN;
      desktop_invalidate();
    } else if (display_page == DISPLAY_WALLPAPER_PAGE) {
      if (!wallpaper_panel_key(key,shift)) display_page = DISPLAY_MAIN;
      if (key == KEY_ESCAPE || key == KEY_ENTER || key == KEY_KP_ENTER || key == KEY_SPACE)
        panel_activation_key = key;
      desktop_invalidate();
    } else if (display_page == DISPLAY_THEME_PAGE) {
      if (!theme_panel_key(key,shift,window_get(target)->h-40)) display_page = DISPLAY_MAIN;
      if (key == KEY_ESCAPE || key == KEY_ENTER || key == KEY_KP_ENTER || key == KEY_SPACE)
        panel_activation_key = key;
      desktop_invalidate();
    } else if (display_page == DISPLAY_GPU_PAGE) {
      if (!display_gpu_panel_key(key,shift)) display_page = DISPLAY_MAIN;
      if (key == KEY_ESCAPE || key == KEY_ENTER || key == KEY_KP_ENTER || key == KEY_SPACE)
        panel_activation_key = key;
      desktop_invalidate();
    } else if (key == KEY_ESCAPE) {
      window_close(WIN_DISPLAY);
      panel_activation_key = key;
    } else if (key == KEY_TAB) {
      display_tab_focus(shift);
      reveal_display_focus();
      desktop_invalidate();
    } else if (key==KEY_PAGEUP || key==KEY_PAGEDOWN ||
               (display_focus!=DISPLAY_BRIGHTNESS && (key==KEY_HOME || key==KEY_END))) {
      const struct Window *win=window_get(WIN_DISPLAY);
      int w=win->w-4,h=win->h-40,step=h-DISPLAY_HEADER-DISPLAY_FOOTER;
      display_scroll_to(key==KEY_HOME ? 0 : key==KEY_END ? display_scroll_limit(w,h) :
                        display_scroll+(key==KEY_PAGEUP ? -step : step),w,h);
      desktop_invalidate();
    } else if (display_focus == DISPLAY_BRIGHTNESS) {
      int level = level_key_value(key,display_brightness,1);
      if (level >= 0) {
        queue_brightness(level);
        desktop_invalidate();
      }
    } else if (key == KEY_ENTER || key == KEY_KP_ENTER || key == KEY_SPACE) {
      display_action(display_focus);
      panel_activation_key = key;
    } else if (key == KEY_LEFT || key == KEY_RIGHT) {
      unsigned step = key == KEY_LEFT ? DISPLAY_ACTION_COUNT-1 : 1;
      display_focus = (display_focus+step)%DISPLAY_ACTION_COUNT;
      reveal_display_focus();
      desktop_invalidate();
    }
    return true;
  }
  if (target == WIN_TOOL_LOG) {
    if (clipboard_modifiers && !shift && !alt && key == KEY_F) {
      if (down) tool_log_find();
      return true;
    }
    if (clipboard_modifiers && key == KEY_COPY && tool_log_copy_result(down)) return true;
    if (clipboard_modifiers && !alt && key == KEY_S &&
        (shift ? tool_log_export_file(down) : tool_log_export_result(down))) {
      if (down) panel_activation_key = key;
      return true;
    }
    const struct Window *p = window_get(target);
    bool editing = tool_log_editor() != NULL;
    bool handled = tool_log_key(key,down,shift,p->w-4,keyboard_content_height(target,p->h-40));
    if (editing && !tool_log_editor()) keyboard_hide();
    if (down && (key == KEY_ENTER || key == KEY_KP_ENTER) && window_focus() == WIN_REPLY_QUESTION)
      panel_activation_key = key;
    return handled || ctrl || command || alt;
  }
  if (target == WIN_APPS && !app_opened() && !app_search_editor() && clipboard_modifiers && key == KEY_D) {
    if (down) app_pin_selected();
    return true;
  }
  if (target == WIN_APPS && !app_opened() && !app_search_editor() &&
      clipboard_modifiers && shift && !alt && (key == KEY_LEFT || key == KEY_RIGHT)) {
    if (down) app_move_dock_selected(key == KEY_LEFT ? -1 : 1);
    return true;
  }
  if (target == WIN_APPS && !app_opened() && clipboard_modifiers && !alt && key == KEY_O) {
    if (down) app_pick_import();
    return true;
  }
  if (target == WIN_APPS && !app_opened()) {
    if (clipboard_modifiers && !shift && !alt && key == KEY_F) {
      if (down) app_search_find();
      return true;
    }
    if (app_search_editor() && !ctrl && !command && !alt) {
      switch (key) {
      case KEY_ENTER: case KEY_KP_ENTER:
        if (down) keyboard_accept();
        return true;
      case KEY_ESCAPE: case KEY_TAB: case KEY_DOWN:
        if (down) {
          if (key == KEY_ESCAPE) desktop_discard_input();
          else desktop_commit_input();
          app_search_finish();
          keyboard_hide();
        }
        return true;
      case KEY_LEFT: case KEY_RIGHT: case KEY_UP: case KEY_HOME: case KEY_END:
      case KEY_PAGEUP: case KEY_PAGEDOWN: case KEY_DELETE:
        return true;
      }
    }
  }
  if (target == WIN_PLANS) {
    if (down && clipboard_modifiers && !shift && !alt && key == KEY_F && plan_find()) return true;
    const struct Window *p = window_get(target);
    bool answering = plan_question_open(), editing = plan_editor() != NULL;
    if (plan_evidence_key(key,down,p->w-4,plan_visible_height(p->h-40))) {
      if ((answering && !plan_question_open()) || (editing && !plan_editor())) keyboard_hide();
      return true;
    }
  }
  if (target == WIN_REPLY_QUESTION) {
    if (mod) return false;
    if (ctrl || command || alt) return true;
    if (key == KEY_ENTER || key == KEY_KP_ENTER) {
      if (down) keyboard_accept();
      return true;
    }
    const struct Window *p = window_get(target);
    return reply_question_key(key,down,p->w-4,keyboard_content_height(target,p->h-40));
  }
  if (target == WIN_FOLLOWUPS) {
    if (mod) return false;
    return desktop_followup_key(key,down,ctrl || command || alt,
                                clipboard_modifiers && !alt && !shift && key==KEY_S);
  }
  if (target == WIN_FILES) {
    if (down && !mod && !ctrl && !alt && !command && key==KEY_F3 && files_prefix_open()) return true;
    if (down && !mod && !ctrl && !alt && !command && !files_editor()) {
      const struct Window *window = window_get(WIN_FILES);
      char letter = text_key(key,shift);
      bool starts_name = (letter>='a' && letter<='z') || (letter>='A' && letter<='Z') ||
                         (letter>='0' && letter<='9');
      if (starts_name && !files_sidebar_focused(window->w-4) && files_prefix_open())
        return false;
    }
    if (key == KEY_TAB && !clipboard_modifiers && files_editor_tab(down,shift)) return true;
    if (files_editor() && (key == KEY_ENTER || key == KEY_KP_ENTER)) {
      if (down) keyboard_accept();
      return true;
    }
    if (key == KEY_ESCAPE || !files_editor()) {
      bool handled = files_key_modified(key, down, shift && !alt && !ctrl && !command);
      if (down && !files_editor()) keyboard_hide();
      return handled;
    }
    return false;
  }
  if (target == WIN_VIDEO) {
    bool handled = video_view_key(key,down);
    if (down && !video_view_editor()) keyboard_hide();
    return handled;
  }
  if (target == WIN_VNC_SHARE) return vnc_share_key(key,down);
  if (target == WIN_YOURDESK_HOST) {
    if (!ctrl && !command && !alt) yourdesk_host_key(key,down,shift);
    if (down && !yourdesk_host_editing()) keyboard_hide();
    return true;
  }
  if (target == WIN_MEDIA) {
    if (!alt && !shift && (key == KEY_F11 || (clipboard_modifiers && key == KEY_F && !media_view_editor()))) {
      if (down) {
        media_fullscreen_key = key;
        if (media_view_toggle_fullscreen()) {
          context.open = false;
          shell_menu_close();
          keyboard_hide();
        }
      }
      return true;
    }
    bool handled = media_view_key(key,down,clipboard_modifiers);
    if (down && !media_view_editor()) keyboard_hide();
    return handled;
  }
  if (target == WIN_FILE_PICKER) {
    bool editing = file_picker_editor() != NULL;
    bool handled = file_picker_key(key,down,clipboard_modifiers && !alt && key == KEY_L,shift);
    if (handled && down && (key == KEY_ENTER || key == KEY_KP_ENTER || key == KEY_ESCAPE ||
                           (key == KEY_SPACE && !editing))) panel_activation_key = key;
    if (down && !file_picker_editor()) keyboard_hide();
    return handled;
  }
  if (target == WIN_APP_REVIEW) return app_review_key(key,down);
  if (target == WIN_MONITOR && monitor_search_editor()) {
    if (key == KEY_ENTER || key == KEY_KP_ENTER) {
      if (down) keyboard_accept();
      return true;
    }
    if (key == KEY_ESCAPE || key == KEY_F5 || key == KEY_F6) {
      const struct Window *p = window_get(WIN_MONITOR);
      bool handled = monitor_key(key,down,shift,p->w-4,p->h-40);
      if (down && !monitor_search_editor()) keyboard_hide();
      return handled;
    }
    return false;
  }
  if (window_focus() == WIN_POWER_ACTIONS) { power_panel_key(key,down); return true; }
  if (target == WIN_POWER && (key == KEY_ENTER || key == KEY_KP_ENTER)) {
    if (down) monitor_open_battery();
    return true;
  }
  if (key == KEY_F8 && down) {
    window_open(WIN_APPS);
    app_catalog();
    return true;
  }
  if (key == KEY_F9 && down) {
    window_open(WIN_CONSOLE);
    return true;
  }
  if (target==WIN_WIFI) {
    if (!down || mod || ctrl || command || alt) return true;
    bool activate=key==KEY_ENTER || key==KEY_KP_ENTER || (key==KEY_SPACE && !editable(target));
    if (activate || key==KEY_ESCAPE || key==KEY_DELETE) panel_activation_key=key;
    if (wifi_setup) { wifi_setup_key(key,shift); return true; }
    if (net_page == NET_LOOKUP) {
      if (network_lookup_back_key(key)) { hide_network_lookup(); desktop_invalidate(); return true; }
      if (key == KEY_ENTER || key == KEY_KP_ENTER) { keyboard_accept(); return true; }
      const struct Window *p = window_get(WIN_WIFI);
      bool handled = network_lookup_key(key,shift,keyboard_content_height(WIN_WIFI,p->h-40));
      if (key == KEY_TAB && !network_lookup_editor()) keyboard_hide();
      return handled;
    }
    if (net_page == NET_SAVED) {
      const struct Window *p = window_get(WIN_WIFI);
      if (!wifi_saved_key(key,shift,p->h-40)) {
        wifi_saved_close(); net_page=NET_OVERVIEW; network_focus=3; desktop_invalidate();
      }
      return true;
    }
    if (net_page == NET_FIREWALL) {
      if (!firewall_view_key(key,shift,window_get(WIN_WIFI)->h-40)) {
        net_page=NET_OVERVIEW;
        network_focus=5;
        desktop_invalidate();
      }
      if (!firewall_view_editor()) keyboard_hide();
      return true;
    }
    if (key == KEY_ESCAPE) {
      if (net_page == NET_OVERVIEW) window_close(WIN_WIFI);
      net_page = NET_OVERVIEW;
    } else if (net_page != NET_OVERVIEW) {
      if (key==KEY_LEFT || key==KEY_RIGHT || key==KEY_TAB) {
        int n=*network.wifi.name ? 3 : 2, selected=net_page==NET_CABLE ? 0 : net_page==NET_WIFI ? 1 : 2;
        net_page=detail_pages[(selected+(key==KEY_LEFT || (key==KEY_TAB && shift) ? n-1 : 1))%n];
      } else if (activate) net_page=NET_OVERVIEW;
    } else if (key == KEY_TAB || key == KEY_RIGHT || key == KEY_LEFT) {
      do {
        if (network_focus < 0) network_focus = key == KEY_LEFT || (key==KEY_TAB && shift) ? 5 : 0;
        else network_focus = (network_focus + (key == KEY_LEFT || (key == KEY_TAB && shift) ? 5 : 1)) % 6;
      } while ((network_focus == 0 && !*network.wifi.name) ||
               (network_focus == 1 && !*network.cable.name));
    } else if (activate) {
      if (network_focus == 0 && *network.wifi.name) net_page = NET_WIFI;
      if (network_focus == 1 && *network.cable.name) net_page = NET_CABLE;
      if (network_focus == 2) wifi_setup_page(true);
      if (network_focus == 3) show_saved_networks();
      if (network_focus == 4) show_network_lookup();
      if (network_focus == 5) show_firewall();
    }
    desktop_invalidate();
    return true;
  }
  if (target == WIN_HARDWARE) {
    if (hardware_search_editor()) {
      if (key == KEY_ENTER || key == KEY_KP_ENTER) {
        if (down) keyboard_accept();
        return true;
      }
      if (key == KEY_TAB || key == KEY_DOWN) {
        if (down) {
          hardware_accept_search();
          keyboard_hide();
        }
        return true;
      }
      if (key != KEY_ESCAPE && key != KEY_F5 && key != KEY_F6 && key != KEY_F7) return false;
    }
    bool handled = hardware_key(key,down);
    if (down && !hardware_search_editor()) keyboard_hide();
    return handled;
  }
  if (window_focus() == WIN_SVN) return svn_key(key,down,clipboard_modifiers);
  if (window_focus() == WIN_GIT_STATUS) {
    if (git_view_editor()) {
      bool handled=git_view_key(key,down,shift);
      if (down && !git_view_editor()) keyboard_hide();
      return handled;
    }
    if (clipboard_modifiers && !shift && !alt && key == KEY_COPY)
      return !down || git_view_copy();
    if (clipboard_modifiers && !shift && !alt && key == KEY_A)
      return !down || git_view_select_page();
    if ((key==KEY_N || key==KEY_P || key==KEY_B || key==KEY_W) && (clipboard_modifiers || alt)) return false;
    return git_view_key(key,down,shift);
  }
  if (target == WIN_PRINT) {
    if (mod || ctrl || command || alt) return true;
    if (down && (key == KEY_ENTER || key == KEY_KP_ENTER || key == KEY_SPACE || key == KEY_ESCAPE))
      panel_activation_key=key;
    return print_view_key(key,down,shift);
  }
  if (target == WIN_BLUETOOTH) {
    if (mod || ctrl || command || alt) return true;
    bool editing = bluetooth_editing();
    bool handled = bluetooth_key(key,down,shift);
    if (down && (key == KEY_ENTER || key == KEY_KP_ENTER || key == KEY_ESCAPE ||
                 key == KEY_DELETE || (key == KEY_SPACE && !editing))) panel_activation_key = key;
    if (editing && !bluetooth_editing()) keyboard_hide();
    return handled;
  }
  if (target == WIN_VAULT) {
    if (mod || ctrl || command || alt) return true;
    bool editing = vault_view_editing();
    bool handled = vault_view_key(key,down,shift);
    if (down && (key == KEY_ENTER || key == KEY_KP_ENTER || key == KEY_ESCAPE ||
                 key == KEY_PAGEUP || key == KEY_PAGEDOWN || (key == KEY_SPACE && !editing)))
      panel_activation_key = key;
    if (editing && !vault_view_editing()) keyboard_hide();
    return handled;
  }
  if (window_focus() == WIN_BROWSER) {
    if ((ctrl || command) && !shift && !alt && (key == KEY_COPY || key == KEY_PASTE)) {
      if (down) browser_clipboard_shortcut(key == KEY_PASTE,ctrl);
      return true;
    }
    return browser_key(key,down);
  }
  if (window_focus() == WIN_PLANS && plan_editor() && down && (key == KEY_ENTER || key == KEY_KP_ENTER)) {
    if (!desktop_commit_input()) { plan_submit(); keyboard_hide(); }
    return true;
  }
  app_view_bind(window_focus());
  if (app_view_key(key,down,ctrl || command))
    return true;
  bool monitor_input=window_focus()==WIN_MONITOR && monitor_editing();
  if(window_focus()==WIN_MONITOR && !monitor_input) {
    const struct Window *p = window_get(WIN_MONITOR);
    return monitor_key(key,down,shift,p->w-4,p->h-40);
  }
  if (!monitor_input && !provider_input && !install_input)
    return false;
  if (!down)
    return true;
  if (key == KEY_ESCAPE) {
    keyboard_hide();
    return true;
  }
  if (key == KEY_TAB) {
    if(provider_input){provider_end_edit();keyboard_hide();}
    else if(monitor_input){if(!monitor_next())keyboard_hide();}
    return true;
  }
  if (key == KEY_ENTER || key == KEY_KP_ENTER) {
    keyboard_accept();
    return true;
  }
  char c=text_key(key,shift);
  if (c) character(c);
  return true;
}
static bool update_text(char *dest, size_t cap, const char *value) {
  if (!strcmp(dest, value))
    return false;
  snprintf(dest, cap, "%s", value);
  return true;
}
static uint64_t volume_feedback_until;
static int feedback_level;
void linux_volume_feedback(void) {
  feedback_level=linux_volume();
  display_volume=feedback_level;
  volume_feedback_until=hal.millis()+1500;
  desktop_invalidate();
}
void linux_draw_volume_feedback(int width) {
  if(!volume_feedback_until)return;
  linux_protect_retained_regions();
  int x=width-278,y=10;
  rounded(x,y,202,42,14,0x465571);
  rounded(x+1,y+1,200,40,13,0x172235);
  linux_icon(IC_VOLUME,x+11,y+9,24,0xeef5ff,feedback_level);
  if(feedback_level<0){label(x+43,y+12,tr(T_audio_missing),0xeef5ff,1,x+197);return;}
  int length=feedback_level*97/100;
  rounded(x+44,y+18,97,6,3,0x4e6176);
  if(length>0)rounded(x+44,y+18,length,6,3,0x8de7dd);
  char value[12];snprintf(value,sizeof value,"%d%%",feedback_level);
  label(x+150,y+12,value,0xeef5ff,1,x+200);
}
void linux_status_poll(void) {
  clipboard_poll();
  apply_pending_brightness();
  bluetooth_poll();
  provider_poll();
  const enum WinId focus=window_focus();
  if (focus!=WIN_DISPLAY || display_page!=DISPLAY_NIGHT_LIGHT_PAGE || screen_guard_active() || power_waiting())
    night_light_panel_motion(0,0,false,false);
  if (focus!=WIN_DISPLAY || display_page!=DISPLAY_TEXT_PAGE || screen_guard_active() || power_waiting())
    display_text_panel_motion(0,0,false,false);
  const bool remote_pointer_allowed=remote_pointer_drag_allowed();
  if (focus!=WIN_BROWSER || !remote_pointer_allowed) browser_pointer_cancel();
  if (focus!=WIN_ANDROID || !remote_pointer_allowed) remote_viewer_cancel_input(remote_viewer(WIN_ANDROID));
  if (focus!=WIN_VNC_VIEWER || !remote_pointer_allowed) remote_viewer_cancel_input(remote_viewer(WIN_VNC_VIEWER));
  if (focus!=WIN_YOURDESK || !remote_pointer_allowed) remote_viewer_cancel_input(remote_viewer(WIN_YOURDESK));
  vault_view_poll(); browser_poll(); monitor_poll(); hardware_poll(); files_poll();
  // 所有內容視窗都要處理回覆及回收工作程序，最後才處理前景的 DMA 圖層。
  enum WinId foreground=window_focus();
  for (unsigned i=0;i<CONTENT_LIMIT;++i) {
    enum WinId id=content_window(i);
    if (id!=foreground) { app_view_bind(id); app_view_poll(); }
  }
  if (window_is_content(foreground)) { app_view_bind(foreground); app_view_poll(); }
  app_view_bind(window_focus());
  static uint64_t next;
  uint64_t t = hal.millis();
  if (linux_context_menu_active()) {
    bool redraw = scroll_bar_tick(&context.root.scroll,t);
    if (context.group && scroll_bar_tick(&context.child.scroll,t)) redraw = true;
    if (redraw) desktop_invalidate();
  }
  shell_menu_tick(t);
  if (display_page==DISPLAY_MAIN && window_content_visible(WIN_DISPLAY)) {
    const struct Window *win=window_get(WIN_DISPLAY);
    int w=win->w-4,h=win->h-40;
    display_info_tick(w,display_info_top(w),display_scroll+DISPLAY_HEADER,display_scroll+h-DISPLAY_FOOTER,t);
  }
  if (display_page == DISPLAY_THEME_PAGE && window_content_visible(WIN_DISPLAY)) theme_panel_tick(t);
  windows_switcher_tick(t);
  files_scroll_tick(t);
  files_transfers_tick(t);
  file_picker_tick(t);
  media_view_tick(t);
  text_editor_tick(t);
  terminal_scroll_tick(t);
  tool_log_tick(t);
  quick_launch_tick(t);
  if (keyboard_page == KEYBOARD_SHORTCUTS && window_content_visible(WIN_INPUT)) shortcut_settings_tick(t);
  clipboard_view_tick(t);
  memory_view_tick(t);
  character_view_tick(t);
  calculator_tick(t);
  notification_view_tick(t);
  desktop_design_tick(t);
  if (conversation_context.deadline && t >= conversation_context.deadline) {
    conversation_context.deadline = 0;
    if (window_content_visible(WIN_USAGE)) desktop_invalidate();
  }
  plan_evidence_tick(t);
  reply_question_tick(t);
  hardware_scroll_tick(t);
  svn_tick(t);
  git_view_tick(t);
  print_view_tick(t);
  monitor_scroll_tick(t);
  app_scroll_tick(t);
  development_poll();
  ota_view_poll(t);
  const struct Window *panel = window_get(WIN_WIFI);
  bool visible = panel->open && !panel->minimized && linux_screen_awake() &&
                 !screen_guard_active() && window_content_visible(WIN_WIFI);
  network_lookup_poll(panel->open && (wifi_setup || net_page == NET_LOOKUP) && !screen_guard_active(),t);
  wifi_saved_poll(visible && (wifi_setup || net_page == NET_SAVED) && !screen_guard_active(),t);
  firewall_view_poll(visible && net_page == NET_FIREWALL && !screen_guard_active(),t);
  bool wifi_page=visible && (wifi_setup || net_page==NET_OVERVIEW);
  wifi_diagnostic_poll(wifi_page && !network.wifi.carrier,t);
  bool scan = wifi_page && *network.wifi.name;
  bool wifi_live = wifi_query_poll(scan,t,wifi_event);
  if (scan) wifi_nearby_tick(t);
  if(volume_feedback_until && t>=volume_feedback_until){
    volume_feedback_until=0;desktop_invalidate();
  }
  const struct Window *power = window_get(WIN_POWER);
  bool power_open = power->open && !power->minimized;
  static bool power_was_open;
  bool opened_power = power_open && !power_was_open;
  power_was_open = power_open;
  if (t < next && !opened_power)
    return;
  next = t + 1000;
  if (installer_session) install_view_poll();
  windows_refresh_loading(t);
  static char raw[160];
  static struct DesktopNetworkSchedule schedule;
  char data[96] = "", timebuf[32] = "", batbuf[24] = "";
  struct WifiStateEvents events = network_wifi_events(t);
  bool network_details = visible || first_wifi;
  struct DesktopNetworkReads reads = desktop_network_reads(&schedule,t,network_changed(),
      events.status,events.signal,events.watched,network_details,wifi_joining || submitted_at != 0);
  bool change = reads.links && refresh_network(network_details);
  bool show_radio = visible && (wifi_setup || net_page==NET_WIFI || net_page==NET_RADIO) && network.wifi.carrier;
  static bool was_showing_radio;
  if (show_radio && (!was_showing_radio || reads.links || reads.signal)) {
    struct WifiRadio radio;
    bool ready = network_wifi_radio(network.wifi.name,linux_retention_ms()/1000,&radio);
    if (ready && memcmp(&wifi_radio,&radio,sizeof radio)) {
      wifi_radio = radio;
      change = true;
    }
    change |= wifi_radio_ready != ready;
    wifi_radio_ready = ready;
  } else if (!show_radio) {
    change |= wifi_radio_ready;
    wifi_radio_ready = false;
  }
  was_showing_radio = show_radio;
  bool status_changed = false;
  if (reads.status) {
    char latest[sizeof raw] = "";
    status_line(latest,sizeof latest);
    status_changed = update_text(raw,sizeof raw,latest);
  }
  wifi_service_scanning = !wifi_live && !strcmp(raw, "scanning");
  bool was_ready = wifi_ready;
  wifi_ready = network.wifi.carrier && !strncmp(raw, "online ", 7);
  wifi_joining = !strcmp(raw, "joining") || !strcmp(raw, "dhcp");
  int db = signal_db;
  if (!wifi_ready) db = 0;
  else if (!was_ready || reads.signal || status_changed) {
    db = 0;
    FILE *signal_file = fopen("/run/agenticos-wifi/signal","r");
    if (signal_file) {
      if (fscanf(signal_file,"%d",&db) != 1 || db >= 0 || db < -127) db = 0;
      fclose(signal_file);
    }
  }
  change |= visible && db != signal_db;
  signal_db = db;
  int bars = desktop_signal_bars(db);
  unsigned bar_change = network.wifi.carrier && bars != signal_bars ? STATUS_NETWORK : 0;
  signal_bars = bars;
  connected_wifi_name[0]=0;
  if (wifi_ready) {
    wifi_decode_ssid(raw+7,connected_wifi_name);
    snprintf(data, sizeof data, "%s · %.60s", tr(T_connected), connected_wifi_name);
  } else if (!strcmp(raw, "config_error"))
    snprintf(data, sizeof data, "%s", tr(T_wifi_apply_failed));
  else if (!strcmp(raw, "not_found"))
    snprintf(data, sizeof data, "%s", tr(T_wifi_join_failed));
  else if (!strcmp(raw, "no_lease"))
    snprintf(data, sizeof data, "%s", tr(T_wifi_no_lease));
  else if (!strcmp(raw, "wrong_key"))
    snprintf(data, sizeof data, "%s", tr(T_wifi_bad_key));
  else if (!strcmp(raw, "dhcp"))
    snprintf(data, sizeof data, "%s", tr(T_wifi_dhcp));
  else if (!strcmp(raw, "joining"))
    snprintf(data, sizeof data, "%s", tr(T_wifi_joining));
  else if (!strcmp(raw, "scanning"))
    snprintf(data, sizeof data, "%s", tr(T_wifi_scanning));
  else
    snprintf(data, sizeof data, "%s", tr(network.wifi.carrier ? T_connected : T_disconnected));
  time_t epoch = time(NULL);
  struct tm tm;
  if (localtime_r(&epoch, &tm)) {
    strftime(timebuf, sizeof timebuf, "%H:%M", &tm);
    strftime(desktop_date,sizeof desktop_date,desktop_locale()==0 ? "%m / %d / %Y" : "%Y / %m / %d",&tm);
    night_light_tick((unsigned)tm.tm_hour*60+(unsigned)tm.tm_min);
  }
  char level[16], state[sizeof battery_status];
  linux_battery_sample(t, level, sizeof level, state, sizeof state);
  bool state_changed = update_text(battery_status, sizeof battery_status, state);
  int value = *level ? atoi(level) : -1;
  if (value >= 0 && value <= 100)
    snprintf(batbuf, sizeof batbuf, "%d%%", value);
  unsigned battery_parts = shell_battery_update(value,state);
  bar_change |= battery_parts;
  change |= (state_changed && power_open) || (battery_parts && screen_guard_active() && !screen_saver_active());
  int volume=linux_volume_sample(t);
  bool volume_changed = volume != display_volume;
  change |= volume_changed && (window_content_visible(WIN_VOLUME) || window_content_visible(WIN_AUDIO_DEVICES));
  if (volume_changed) bar_change |= STATUS_VOLUME;
  display_volume = volume;
  change |= update_text(wifi_state, sizeof wifi_state, data);
  const struct Window *display = window_get(WIN_DISPLAY);
  if (display->open && !display->minimized && brightness_offset < 0) {
    int level = linux_brightness();
    change |= level != display_brightness;
    display_brightness = level;
    if (level < 0 && display_focus == DISPLAY_BRIGHTNESS) display_focus = DISPLAY_IDLE;
  }
  if (update_text(clock_value, sizeof clock_value, timebuf)) {
    bar_change |= STATUS_CLOCK;
  }
  bool battery_changed = update_text(battery, sizeof battery, batbuf);
  change |= battery_changed && power_open;
  if (scan && !wifi_live) wifi_nearby_read_cache();
  if (submitted_at && (wifi_ready || wifi_joining ||
                       !strcmp(raw, "wrong_key") || t - submitted_at > 5000)) {
    submitted_at = 0;
    notice[0] = 0;
    change = true;
  }
  bool wired_ready=network.cable.carrier && (*network.cable.gateway4 || *network.cable.gateway6);
  bool wireless_ready=wifi_ready || (network.wifi.carrier && (*network.wifi.gateway4 || *network.wifi.gateway6));
  if (first_wifi && (wireless_ready || wired_ready)) {
    first_wifi = false;
    first_wifi_after=0;
    remember_setup();
    change = true;
  } else if (first_wifi && first_wifi_after && t>=first_wifi_after &&
             (!wifi_joining || t-first_wifi_after>=20000) &&
             !screen_guard_active() && !power_waiting()) {
    first_wifi_after=0;
    if (!window_get(WIN_WIFI)->open) linux_wifi_open();
    change=true;
  }
  if (bar_change && window_content_visible(WIN_SETTINGS) && !screen_saver_active()) change = true;
  desktop_message_publish(DESKTOP_STATUS_CHANGED,bar_change);
  if (change) desktop_invalidate();
}
void linux_status_draw(int w,unsigned parts) {
  if (screen_guard_active()) { shell_draw_locked_bar(w); return; }
  shell_draw_bar(w, clock_value, network.wifi.carrier,
                 network.wifi.carrier ? signal_bars : network.cable.carrier ? 1 : -1,
                 display_volume,parts);
}
void linux_desktop_clock_text(const char **clock,const char **date) {
  *clock = clock_value;
  *date = desktop_date;
}
struct DesktopIndicators linux_desktop_indicators(void) {
  return (struct DesktopIndicators){network.wifi.carrier,network.wifi.carrier || network.cable.carrier,
       network.wifi.carrier ? signal_bars : network.cable.carrier ? 1 : -1,
       battery[0] ? atoi(battery) : -1,display_volume};
}
