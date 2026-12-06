#define _GNU_SOURCE
#include "keyboard.h"
#include "clipboard.h"
#include "clipboard-view.h"
#include "calculator-view.h"
#include "color-meter.h"
#include "display-info.h"
#include "collection.h"
#include "controls.h"
#include "power.h"
#include "screen-idle.h"
#include "display-color.h"
#include "magnifier.h"
#include "clock-timer.h"
#include "input-text.h"
#include "strings.h"
#include "app-view.h"
#include "app-review.h"
#include "text-editor.h"
#include "video-view.h"
#include "media-view.h"
#include "file-picker.h"
#include "font.h"
#include "hardware-status.h"
#include "audio-control.h"
#include "icons.h"
#include "shell-menu.h"
#include "terminal.h"
#include "vault-view.h"
#include "monitor-view.h"
#include "hardware-view.h"
#include "bluetooth-view.h"
#include "wifi-query.h"
#include "wifi-saved.h"
#include "installer/view.h"
#include "installer/development.h"
#include "installer/provider-view.h"
#include "installer/ota-view.h"
#include "network-status.h"
#include "network-lookup.h"
#include "plan-view.h"
#include "reply-question.h"
#include "files-view.h"
#include "git-view.h"
#include "tool-log.h"
#include "quick-launch.h"
#include "character-view.h"
#include "notification-view.h"
#include "browser/client.h"
#include "surface.h"
#include "screenshot.h"
#include "windows.h"
#include <arpa/inet.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
enum WifiField { WIFI_NO_FIELD, WIFI_SSID, WIFI_PASSWORD };
static enum WifiField wifi_field;
static char local_admin[33];
static char ssid[33], pass[65], notice[100];
static bool keyboard_shown, shifted, symbols;
enum { MOD_CTRL = 3, MOD_COMMAND = 12, MOD_SHIFT = 48, MOD_ALT = 192 };
static unsigned key_modifiers;
static unsigned media_fullscreen_key;
static bool show_desktop_key_held;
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
  bool open, title, files, folder, favorite, trash, open_with, terminal_font, git_status;
  bool terminal_tab;
  enum WinId target;
  struct ContextPanel root, child;
  struct FolderMenu menu;
  unsigned group;
  int parent, folder_edge, width, height;
} context;
static void open_terminal_font_menu(int x,int y,int w,int h);
static void clipboard_action(bool paste);
enum { CONTEXT_WIDTH = 156, CONTEXT_ROW = 34, CONTEXT_PAD = 5,
       FOLDER_MENU_ROW = 32, FOLDER_MENU_HEADER = 29, CONTEXT_SCROLL_WIDTH = 20,
       WINDOW_TILE_SUBMENU = FOLDER_MENU_GROUPS, TERMINAL_MARK_SUBMENU };
static const struct { enum WindowPlacement placement; unsigned title; const char *shortcut; } window_tiles[] = {
  {WINDOW_LEFT,T_window_tile_left,"Ctrl+Super+←"}, {WINDOW_RIGHT,T_window_tile_right,"Ctrl+Super+→"},
  {WINDOW_TOP_LEFT,T_window_tile_top_left,"Ctrl+Super+1"}, {WINDOW_TOP_RIGHT,T_window_tile_top_right,"Ctrl+Super+2"},
  {WINDOW_BOTTOM_LEFT,T_window_tile_bottom_left,"Ctrl+Super+3"},
  {WINDOW_BOTTOM_RIGHT,T_window_tile_bottom_right,"Ctrl+Super+4"},
};
enum { TERMINAL_CONTEXT_MARKS = 4, TERMINAL_CONTEXT_FONT, TERMINAL_CONTEXT_EXPORT,
       TERMINAL_CONTEXT_EXPORT_SELECTION, TERMINAL_CONTEXT_RENAME_TAB };
static const unsigned folder_captions[FOLDER_ACTIONS] = {
  [FOLDER_OPEN]=T_open,[FOLDER_TAB]=T_files_open_tab,[FOLDER_PARENT]=T_files_open_parent,[FOLDER_NEW]=T_files_new,
  [FOLDER_TERMINAL]=T_files_open_terminal,[FOLDER_SEARCH]=T_files_search_folder,[FOLDER_REFRESH]=T_hardware_refresh,
  [FOLDER_NEW_FILE]=T_files_new_file,
  [FOLDER_COPY_PATH]=T_files_copy_path,[FOLDER_COPY]=T_clipboard_copy,[FOLDER_CUT]=T_clipboard_cut,
  [FOLDER_PASTE]=T_clipboard_paste,[FOLDER_DUPLICATE]=T_files_duplicate,[FOLDER_RENAME]=T_files_rename,[FOLDER_INFO]=T_files_info,
  [FOLDER_PASTE_KEEP_BOTH]=T_files_paste_keep_both,
  [FOLDER_GIT_STATUS]=T_git_status,
  [FOLDER_SYMLINK]=T_files_create_symlink,
  [FOLDER_ZIP_PACK]=T_files_zip_pack,
  [FOLDER_TRASH]=T_files_send_to_trash,[FOLDER_EMPTY_TRASH]=T_files_empty_trash,[FOLDER_UNMOUNT]=T_files_unmount,
};
static const enum Icon folder_icons[FOLDER_ACTIONS] = {
  [FOLDER_OPEN]=IC_OPEN,[FOLDER_TAB]=IC_ADD,[FOLDER_PARENT]=IC_UP,[FOLDER_NEW]=IC_FOLDER,[FOLDER_COPY_PATH]=IC_COPY,
  [FOLDER_TERMINAL]=IC_CONSOLE,[FOLDER_SEARCH]=IC_SEARCH,[FOLDER_REFRESH]=IC_RELOAD,[FOLDER_NEW_FILE]=IC_FILE,
  [FOLDER_COPY]=IC_COPY,[FOLDER_CUT]=IC_CUT,[FOLDER_PASTE]=IC_PASTE,[FOLDER_DUPLICATE]=IC_COPY,
  [FOLDER_PASTE_KEEP_BOTH]=IC_PASTE,
  [FOLDER_SYMLINK]=IC_LINK,
  [FOLDER_RENAME]=IC_NEW,[FOLDER_INFO]=IC_INFO,[FOLDER_ZIP_PACK]=IC_FILE,[FOLDER_TRASH]=IC_DELETE,
  [FOLDER_GIT_STATUS]=IC_BRANCH,
  [FOLDER_EMPTY_TRASH]=IC_DELETE,[FOLDER_UNMOUNT]=IC_EJECT,
};
static const unsigned group_captions[FOLDER_MENU_GROUPS] = {
  [FOLDER_MENU_NAVIGATE]=T_files_menu_navigate,[FOLDER_MENU_CREATE]=T_files_menu_create,
  [FOLDER_MENU_CLIPBOARD]=T_files_menu_clipboard,[FOLDER_MENU_MORE]=T_files_menu_more,
};
static const enum Icon group_icons[FOLDER_MENU_GROUPS] = {
  [FOLDER_MENU_NAVIGATE]=IC_OPEN,[FOLDER_MENU_CREATE]=IC_ADD,
  [FOLDER_MENU_CLIPBOARD]=IC_PASTE,[FOLDER_MENU_MORE]=IC_APPS,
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
  [FILE_INFO]=T_files_info,[FILE_ZIP_PACK]=T_files_zip_pack,[FILE_ZIP_UNPACK]=T_files_zip_unpack,
  [FILE_TRASH]=T_files_send_to_trash,[FILE_SYMLINK]=T_files_create_symlink,
  [FILE_SELECT_ALL]=T_files_select_all,[FILE_DUPLICATE]=T_files_duplicate,[FILE_RENAME]=T_files_rename,
  [FILE_NEW_FILE]=T_files_new_file,[FILE_TAGS]=T_files_tags,[FILE_UNDO_RENAME]=T_files_undo_rename,
  [FILE_RESTORE]=T_files_restore,[FILE_OPEN_WITH]=T_files_open_with,
  [FILE_GIT_STATUS]=T_git_status,
};
static const enum FileAction trash_actions[] = {FILE_RESTORE, FILE_INFO, FILE_SELECT_ALL};
static int file_context_rows(void) { return FILE_RESTORE-!context.favorite+context.open_with; }
static enum FileAction context_file_action(int row) {
  if (context.trash) return trash_actions[row];
  if (context.git_status && row == file_context_rows()) return FILE_GIT_STATUS;
  if (!context.open_with) return (enum FileAction)row;
  return row ? (enum FileAction)(row-1) : FILE_OPEN_WITH;
}
static bool terminal_mark_child(const struct ContextPanel *panel) {
  return panel == &context.child && context.group == TERMINAL_MARK_SUBMENU;
}
static bool terminal_mark_parent(const struct ContextPanel *panel,int row) {
  return panel == &context.root && !context.title && !context.terminal_font &&
      context.target == WIN_TERMINAL && row == TERMINAL_CONTEXT_MARKS;
}
static int context_rows(const struct ContextPanel *panel) {
  if (context.terminal_font) return TERMINAL_FONT_ACTIONS;
  if (terminal_mark_child(panel)) return TERMINAL_MARK_ACTIONS;
  if (panel == &context.child) return context.title ? (int)(sizeof window_tiles/sizeof *window_tiles)
                                                   : context.menu.group_count[context.group];
  if (context.title) return WINDOW_ACTION_COUNT - !window_can_pin(context.target);
  if (context.folder) return context.menu.count;
  if (context.trash) return (int)(sizeof trash_actions/sizeof trash_actions[0]);
  return context.files ? file_context_rows()+context.git_status :
                         context.target == WIN_TERMINAL ? TERMINAL_CONTEXT_RENAME_TAB+context.terminal_tab : 2;
}
static enum WindowAction context_window_action(int row) {
  if (row >= WINDOW_ACTION_PIN && !window_can_pin(context.target)) ++row;
  return (enum WindowAction)row;
}
static int context_header(const struct ContextPanel *panel) {
  return CONTEXT_PAD+(context.folder && panel == &context.root ? FOLDER_MENU_HEADER : 0);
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
static char wifi_state[96], battery[24], clock_value[32];
static char battery_status[40];
static int display_volume = -1;
static bool wifi_ready, wifi_joining;
static int signal_db, signal_bars;
static struct NetworkStatus network;
static struct WifiRadio wifi_radio;
static bool wifi_radio_ready;
static bool wifi_setup;
enum NetworkPage { NET_OVERVIEW, NET_WIFI, NET_CABLE, NET_SAVED, NET_LOOKUP };
static enum NetworkPage net_page;
static int network_focus = -1;
static bool refresh_network(bool details) {
  struct NetworkStatus sample;
  if (!network_sample(&sample, details) || !memcmp(&network, &sample, sizeof sample)) return false;
  network = sample;
  return true;
}
static char networks[64][33];
static char drawn_networks[6][33];
static int netpage;
static bool first_wifi;
static int nnet;
static int display_brightness = -1, brightness_offset = -1, pending_brightness = -1;
enum DisplayPage { DISPLAY_MAIN, DISPLAY_IDLE_SETTINGS, DISPLAY_COLORS, DISPLAY_MAGNIFIER_PAGE };
enum DisplayAction { DISPLAY_SLEEP, DISPLAY_FILTERS, DISPLAY_IDLE, DISPLAY_MAGNIFIER, DISPLAY_ACTION_COUNT };
static enum DisplayPage display_page;
static unsigned display_focus = DISPLAY_IDLE;
static int speech_rate = 100, speech_offset = -1;
static unsigned long usage[3];

/* wpa_cli 以跳脫序列傳回非 ASCII 的 SSID，連線時使用原始位元組。 */
static bool wifi_name(const char *s, char out[33]) {
  size_t n = 0;
  while (*s) {
    unsigned char value = (unsigned char)*s++;
    if (value == '\\') {
      if (*s == 'x' && isxdigit((unsigned char)s[1]) &&
          isxdigit((unsigned char)s[2])) {
        char hex[3] = {s[1], s[2], 0};
        value = (unsigned char)strtoul(hex, NULL, 16);
        s += 3;
      } else if (*s == '\\' || *s == '"')
        value = (unsigned char)*s++;
      else
        return false;
    }
    if (value < 32 || value == 127 || n == 32)
      return false;
    out[n++] = (char)value;
  }
  out[n] = 0;
  return n != 0;
}
static bool has_usage;
static struct {
  uint32_t serial;
  uint64_t deadline;
  unsigned long history, retained, bytes, budget;
  bool valid, draft;
} conversation_context;
static bool wifi_query_scanning, wifi_service_scanning;
static void wifi_event(enum WifiQueryEvent event,const char *entry) {
  if (event==WIFI_LIST) { nnet=0; desktop_invalidate(); return; }
  if (event!=WIFI_NETWORK) {
    bool scanning=event==WIFI_SCAN_STARTED;
    if (scanning!=wifi_query_scanning) { wifi_query_scanning=scanning; desktop_invalidate(); }
    return;
  }
  char name[33];
  if (nnet >= 64 || !wifi_name(entry,name)) return;
  for (int i=0; i<nnet; ++i) if (!strcmp(networks[i],name)) return;
  snprintf(networks[nnet++], sizeof networks[0], "%s",name);
  desktop_invalidate();
}
static uint64_t submitted_at;
static void usage_request(const char *draft) {
  if (!++conversation_context.serial) ++conversation_context.serial;
  conversation_context.valid = false;
  conversation_context.deadline = hal.millis()+8000;
  char query[DESKTOP_EDIT_BYTES+32];
  snprintf(query,sizeof query,"v1\t%u\t%s",conversation_context.serial,draft);
  send_frame('g',query);
  desktop_invalidate();
}

void linux_usage_resync(void) {
  const struct Window *usage_panel = window_get(WIN_USAGE);
  if (usage_panel->open && !usage_panel->minimized) usage_request("");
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

static struct ControlRect usage_refresh_button(int w) {
  return (struct ControlRect){w-57,128,34,30};
}

static void draw_usage(int w) {
  control_card(10,9,w-20,108);
  const unsigned labels[] = {T_thread_total,T_agent_total,T_tool_total};
  for (int i=0; i<3; ++i) {
    char number[24] = "—";
    if (has_usage) snprintf(number,sizeof number,"%lu",usage[i]);
    int y = 21+i*30, right = w-24;
    label(22,y,tr(labels[i]),DIM,1,right-90);
    label(right-text_width(number),y,number,INK,1,right);
  }
  control_card(10,124,w-20,166);
  struct ControlRect refresh = usage_refresh_button(w);
  label(22,136,tr(T_context_title),INK,1,refresh.x-27);
  control_icon_action(refresh,IC_RELOAD,T_hardware_refresh,false);
  if (conversation_context.deadline) {
    linux_activity(refresh.x-25,135,ACCENT);
    label(22,171,tr(T_monitor_loading),DIM,1,w-24);
    return;
  }
  if (!conversation_context.valid) {
    label(22,171,tr(T_context_unavailable),DIM,1,w-24);
    return;
  }
  char value[72];
  int right = w-24;
  snprintf(value,sizeof value,"%lu / %lu",conversation_context.retained,conversation_context.history);
  int number = right-text_width(value);
  label(22,166,tr(T_context_history),DIM,1,number-8);
  label(number,166,value,INK,1,right);
  snprintf(value,sizeof value,"%.1f / %.1f",conversation_context.bytes/1024.,conversation_context.budget/1024.);
  number = right-text_width(value);
  label(22,194,tr(T_context_bytes),DIM,1,number-8);
  label(number,194,value,INK,1,right);
  int track = w-46;
  int used = conversation_context.bytes >= conversation_context.budget ? track :
    (int)((double)track*conversation_context.bytes/conversation_context.budget);
  rounded(22,222,track,7,3,LINE);
  if (used > 0) rounded(22,222,used,7,3,ACCENT);
  label(22,241,tr(conversation_context.draft ? T_context_draft : T_context_saved),DIM,1,right);
  if (conversation_context.retained < conversation_context.history)
    label(22,264,tr(T_context_older),DIM,1,right);
}

void linux_wifi_open(void) {
  wifi_saved_close();
  network_lookup_close();
  net_page = NET_OVERVIEW;
  network_focus = -1;
  wifi_setup = first_wifi;
  refresh_network(!wifi_setup);
  notice[0] = 0;
  wifi_field = wifi_setup ? WIFI_SSID : WIFI_NO_FIELD;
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
  bool ok = fprintf(f, "%s\n%s\n", ssid, pass) > 0 && !fflush(f) && !fsync(fd);
  if (fclose(f))
    ok = false;
  if (!ok || link(tmp, "/run/agenticos-wifi/request")) {
    unlink(tmp);
    return false;
  }
  unlink(tmp);
  memset(pass, 0, sizeof pass);
  return true;
}
static void character(char c) {
  input_caret_reset();
  if (window_focus()==WIN_CALCULATOR) { calculator_character(c); return; }
  if (window_focus()==WIN_VAULT) { vault_view_character(c); return; }
  if (window_focus()==WIN_INSTALL) { install_view_character(c); return; }
  if (window_focus()==WIN_PROVIDER) { provider_character(c); return; }
  if (window_focus() == WIN_BLUETOOTH) { bluetooth_character(c); return; }
  if(window_focus()==WIN_MONITOR && monitor_editing()){monitor_character(c);return;}
  if (window_focus() == WIN_WIFI) {
    if (wifi_field == WIFI_NO_FIELD) return;
    bool password = wifi_field == WIFI_PASSWORD;
    char *s = password ? pass : ssid;
    size_t n = strlen(s), cap = password ? sizeof pass : sizeof ssid;
    if (c == '\b') {
      if (n)
        erase_char(s);
    } else if (n + 1 < cap && c >= 32 && c < 127) {
      s[n] = c;
      s[n + 1] = 0;
    }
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
static void keyboard_hide(void) {
  keyboard_shown = false;
  shifted = symbols = false;
}
static int keyboard_content_height(enum WinId id,int height) {
  if (!keyboard_shown) return height;
  const struct Window *w = window_get(id);
  const int bottom = windows_height()-KEYBOARD_BAR_HEIGHT-KEYBOARD_HEIGHT-w->y-36;
  return bottom < height ? (bottom > 0 ? bottom : 0) : height;
}
static int plan_visible_height(int height) {
  return plan_question_open() ? keyboard_content_height(WIN_PLANS,height) : height;
}
static void join_wifi(void) {
  if (!config_save())
    return;
  submitted_at = hal.millis();
  snprintf(notice, sizeof notice, "%s", tr(T_wifi_connecting_notice));
  wifi_field = WIFI_NO_FIELD;
  keyboard_hide();
}
static void keyboard_accept(void) {
  enum WinId focus = window_focus();
  if (focus == WIN_CALCULATOR) {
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
  } else if (focus == WIN_THREAD_OPTIONS && thread_options_editor()) {
    if (desktop_commit_input()) return;
    thread_options_accept();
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
  } else if (focus == WIN_FILE_PICKER && file_picker_editor()) {
    file_picker_submit();
    if (file_picker_editor()) return;
  } else if (focus == WIN_MONITOR && monitor_search_editor()) {
    if (desktop_commit_input()) return;
    monitor_accept_search();
  } else if (focus == WIN_TOOL_LOG && tool_log_editor()) {
    tool_log_end_search();
  } else if (focus == WIN_MONITOR && monitor_editing()) {
    if (monitor_next()) return;
  } else if (focus == WIN_WIFI && net_page == NET_LOOKUP) {
    if (!network_lookup_accept()) return;
  } else if (focus == WIN_WIFI && wifi_field != WIFI_NO_FIELD) {
    if (wifi_field == WIFI_PASSWORD)
      join_wifi();
    else {
      wifi_field = WIFI_PASSWORD;
      shifted = symbols = false;
    }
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
    vault_view_key(KEY_ENTER, true);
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
static void boxed(int x, int y, int w, int h, const char *s, bool active) {
  control_face(x, y, w, h, active);
  label(x + 6, y + (h - 16) / 2, s, active ? PAPER : INK, 1, x + w - 2);
}
static struct ControlRect keyboard_history_box(int w,int y,bool copy,bool paste) {
  return (struct ControlRect){w-(copy ? 276 : paste ? 162 : 46),y+1,36,30};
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
void linux_open_conversation_search(void) {
  prepare_search_panel();
  quick_launch_open_conversations();
}
void linux_open_panel(enum WinId id) {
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
    local_admin[0]=0;
    FILE *info=fopen("/etc/agenticos/local-admin","r");
    if (info) { if (fgets(local_admin,sizeof local_admin,info)) local_admin[strcspn(local_admin,"\r\n")]=0; fclose(info); }
  }
  if (id == WIN_WIFI) {
    linux_wifi_open();
    return;
  }
  if (id == WIN_TEXT_EDITOR) { text_editor_show(); return; }
  if (id == WIN_POWER_ACTIONS) power_panel_open();
  if (id==WIN_MONITOR) monitor_open();
  if (id == WIN_HARDWARE) hardware_open();
  if (id == WIN_FILES) files_open();
  if (id == WIN_PROVIDER && !window_get(id)->open) provider_open(install_view_active());
  if (id == WIN_DEVELOPMENT) development_open();
  if (id == WIN_NOTIFICATIONS && !window_get(id)->open) notification_view_open();
  if (id == WIN_OTA) ota_view_open();
  if (id == WIN_BLUETOOTH) bluetooth_open();
  if (id==WIN_TERMINAL) terminal_open(false, NULL);
  if (id==WIN_VAULT) vault_view_open(NULL);
  if (id==WIN_BROWSER) browser_open();
  if (id==WIN_PLANS) plan_view_open();
  if (id == WIN_APPS)
    app_catalog();
  if (id == WIN_USAGE) {
    usage_request(desktop_conversation_draft());
  }
  if (id == WIN_DISPLAY) {
    if (!window_get(id)->open) {
      display_page = DISPLAY_MAIN;
      display_focus = DISPLAY_IDLE;
    }
    display_brightness = linux_brightness();
  }
  window_open(id);
}
static bool option_panel(enum WinId id) {
  return id == WIN_INPUT || id == WIN_LANGUAGE || id == WIN_VOICE;
}
static unsigned option_count(enum WinId id) {
  return id == WIN_INPUT ? desktop_input_count() + 1 : UI_LANGUAGE_COUNT + (id == WIN_VOICE);
}
static unsigned selected_option(enum WinId id) {
  return id == WIN_INPUT   ? desktop_input_option()
         : id == WIN_VOICE ? (desktop_voice_follows_system() ? 0 : desktop_voice_locale() + 1)
                           : desktop_locale();
}
enum { OPTION_TOP = 8, OPTION_ROW = 44, VOICE_OPTION_TOP = 100, TRACK_INSET = 26, RATE_Y = 48 };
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
static void option_content(enum WinId id, int w) {
  int top = id == WIN_VOICE ? VOICE_OPTION_TOP : OPTION_TOP;
  if (id == WIN_VOICE) {
    control_card(4, 3, w - 8, 62);
    control_card(4, 70, w - 8, VOICE_OPTION_TOP - 70 + (int)option_count(id) * OPTION_ROW + 3);
    char value[16];
    snprintf(value, sizeof value, "%d.%02d×", speech_rate / 100, speech_rate % 100);
    label(16, 12, tr(T_speech_rate), INK, 1, w - 80);
    label(w - 70, 12, value, DIM, 1, w - 10);
    int fill = speech_offset >= 0 ? speech_offset : (w - 2 * TRACK_INSET) * (speech_rate - 50) / 100;
    draw_track(w, RATE_Y, fill);
    label(16, 75, tr(T_voice_language), DIM, 1, w - 12);
  }
  unsigned chosen = selected_option(id);
  for (unsigned i = 0; i < option_count(id); ++i) {
    int y = top + (int)i * OPTION_ROW;
    control_row(10, y, w - 20, OPTION_ROW - 4, i == chosen);
    const char *name = id == WIN_INPUT ? (i == desktop_input_count() ? tr(T_show_keyboard) : desktop_input_name(i))
                       : id == WIN_VOICE && i == 0
                       ? tr(T_follow_system) : desktop_locale_name(i - (id == WIN_VOICE));
    int text_x = 22;
    if (id == WIN_LANGUAGE) {
      linux_icon(linux_locale_icon(i), 22, y + 9, 22, INK, 0);
      text_x += 32;
    }
    label(text_x, y + 11, name, INK, 1, w - 50);
    if (i == chosen)
      linux_icon(IC_CHECK, w - 41, y + 11, 19, ACCENT, 0);
  }
}
static void option_hit(enum WinId id, int x, int y, int w) {
  int top = id == WIN_VOICE ? VOICE_OPTION_TOP : OPTION_TOP;
  if (id == WIN_VOICE && inside(x, y, 12, RATE_Y - 22, w - 24, 44)) {
    drag_speech_to(x, w);
    return;
  }
  if (x < 10 || x >= w - 10 || y < top)
    return;
  unsigned index = (unsigned)(y - top) / OPTION_ROW;
  if (index >= option_count(id) ||
      (y - top) % OPTION_ROW >= OPTION_ROW - 4)
    return;
  window_close(id);
  if (id == WIN_LANGUAGE)
    desktop_set_language(index);
  else if (id == WIN_VOICE)
    desktop_set_voice(index ? index - 1 : UI_LANGUAGE_COUNT);
  else if (index == desktop_input_count())
    keyboard_toggle();
  else desktop_select_input(index);
}
enum {
  BRIGHTNESS_INSET = TRACK_INSET, BRIGHTNESS_Y = 48,
  SCREEN_OFF_Y = 78, SCREEN_OFF_HEIGHT = 44
};

static struct ControlRect display_button(unsigned choice,int w) {
  int stride = (w-24)/DISPLAY_ACTION_COUNT;
  return (struct ControlRect){16+stride*(int)choice,SCREEN_OFF_Y,stride-8,SCREEN_OFF_HEIGHT};
}

static void display_action(unsigned choice) {
  display_focus = choice;
  if (choice == DISPLAY_SLEEP) {
    window_close(WIN_DISPLAY);
    linux_set_screen(false);
  } else if (choice == DISPLAY_IDLE) {
    display_page = DISPLAY_IDLE_SETTINGS;
    screen_idle_panel_open();
  } else if (choice == DISPLAY_FILTERS) {
    display_page = DISPLAY_COLORS;
    display_color_panel_open();
  } else {
    display_page = DISPLAY_MAGNIFIER_PAGE;
    magnifier_panel_open();
  }
  desktop_invalidate();
}
static void draw_brightness(int w) {
  label(16, 10, tr(T_brightness), INK, 1, w - 66);
  if (display_brightness < 0) {
    label(16, BRIGHTNESS_Y - 8, tr(T_brightness_unavailable), DIM, 1, w - 16);
    return;
  }
  char percent[12];
  snprintf(percent, sizeof percent, "%d%%", display_brightness);
  label(w - 56, 10, percent, DIM, 1, w - 12);
  int span = w - 2 * BRIGHTNESS_INSET;
  int fill = brightness_offset >= 0 ? brightness_offset : (span * (display_brightness - 1) + 49) / 99;
  draw_track(w, BRIGHTNESS_Y, fill);
}
static void drag_brightness_to(int x, int w) {
  int span = w - 2 * BRIGHTNESS_INSET;
  int offset = x - BRIGHTNESS_INSET;
  if (offset < 0) offset = 0;
  if (offset > span) offset = span;
  int percent = 1 + (offset * 99 + span / 2) / span;
  brightness_offset = offset;
  if (percent != display_brightness) {
    display_brightness = percent;
    pending_brightness = percent;
  }
}
/* 一輪輸入可能包含多筆移動，背光只需要最後一個目標值。 */
static void apply_pending_brightness(void) {
  if (pending_brightness < 0)
    return;
  if (!linux_set_brightness(pending_brightness)) {
    display_brightness = linux_brightness();
    brightness_offset = -1;
    desktop_invalidate();
  }
  pending_brightness = -1;
}
static struct ControlRect network_card(int w, bool wireless) {
  int half = w / 2;
  return (struct ControlRect){wireless ? 8 : half + 4, 46, half - 12, 154};
}
static struct ControlRect saved_network_button(void) {
  return (struct ControlRect){9,314,188,34};
}
static void show_saved_networks(void) {
  net_page = NET_SAVED;
  wifi_saved_open();
}
static struct ControlRect dns_card(int w) { return (struct ControlRect){8,210,w-16,95}; }
static void show_network_lookup(void) {
  net_page = NET_LOOKUP;
  network_lookup_open();
}
static void hide_network_lookup(void) {
  network_lookup_close();
  desktop_discard_input();
  keyboard_hide();
  net_page = NET_OVERVIEW;
  network_focus = 4;
}
void linux_wifi_close(void) {
  if (window_focus() == WIN_WIFI) {
    desktop_discard_input();
    keyboard_hide();
  }
  if (net_page == NET_LOOKUP) network_lookup_close();
  if (net_page == NET_SAVED) wifi_saved_close();
  net_page = NET_OVERVIEW;
  explicit_bzero(pass,sizeof pass);
  wifi_field = WIFI_NO_FIELD;
  wifi_setup = false;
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
static void network_summary(const struct NetLink *link, bool wireless, int w) {
  struct ControlRect r = network_card(w, wireless);
  int x = r.x + 12, right = r.x + r.w - 12;
  control_card(r.x, r.y, r.w, r.h);
  linux_icon(wireless ? IC_WIFI : IC_CABLE, x, r.y + 12, 24, link->carrier ? ACCENT : DIM,
             link->carrier ? (wireless ? signal_bars : 1) : -1);
  label(x + 32, r.y + 15, wireless ? "Wi-Fi" : tr(T_net_cable), INK, 1, right);
  label(x, r.y + 51, link_state(link, wireless), INK, 1, right);
  if (*link->name) {
    label(x, r.y + 78, *link->ipv4 ? link->ipv4 : link->ipv6, DIM, 1, right);
    if (network_focus == (wireless ? 0 : 1)) {
      struct ControlRect focus = card_details_rect(r);
      rounded(focus.x-2, focus.y-2, focus.w+4, focus.h+4, CONTROL_RADIUS, ACCENT);
    }
    control_details(r, tr(T_card_details));
  }
}
static void network_column(const struct NetLink *link, bool wireless, int x, int right, int bottom) {
  enum Icon icon = wireless ? IC_WIFI : IC_CABLE;
  linux_icon(icon, x, 58, 24, link->carrier ? ACCENT : DIM, link->carrier ? 3 : -1);
  label(x + 33, 60, wireless ? "Wi-Fi" : tr(T_net_cable), INK, 1, right);
  label(x, 94, link_state(link, wireless), INK, 1, right);
  if (!*link->name) return;
  char signal[24] = "";
  int db = wifi_radio_ready && wifi_radio.signal ? wifi_radio.signal : signal_db;
  if (wireless && link->carrier && db) snprintf(signal, sizeof signal, "%d dBm", db);
  const char *keys[] = {tr(T_net_interface), "IPv4", "IPv6", NULL, NULL, tr(T_net_signal)};
  const char *values[] = {link->name, link->ipv4, link->ipv6, link->gateway4, link->gateway6, signal};
  int rows = wireless ? 6 : 5;
  int spacing = (bottom-124)/rows;
  if (spacing > 45) spacing = 45;
  for (int i = 0; i < rows; ++i) {
    int y = 124+i*spacing;
    char key[80];
    if (!keys[i]) snprintf(key, sizeof key, "%s IPv%d", tr(T_net_gateway), i == 3 ? 4 : 6);
    label(x,y,keys[i] ? keys[i] : key,DIM,1,right);
    label(x,y+17,*values[i] ? values[i] : "—",INK,1,right);
  }
}
static void wifi_radio_column(int x,int right,int bottom) {
  linux_icon(IC_WIFI,x,58,24,wifi_radio_ready ? ACCENT : DIM,wifi_radio_ready ? signal_bars : -1);
  label(x+33,60,tr(T_net_wifi_radio),INK,1,right);
  if (!wifi_radio_ready) {
    label(x,94,tr(T_net_wifi_radio_unavailable),DIM,1,right);
    return;
  }
  char channel[32]="", frequency[24]="", width[20]="", rate[24]="", noise[24]="";
  if (wifi_radio.channel)
    snprintf(channel,sizeof channel,"%u · %s GHz",wifi_radio.channel,wifi_radio.band);
  else if (strcmp(wifi_radio.band,"-")) snprintf(channel,sizeof channel,"%s GHz",wifi_radio.band);
  if (wifi_radio.frequency) snprintf(frequency,sizeof frequency,"%u MHz",wifi_radio.frequency);
  if (strcmp(wifi_radio.width,"-")) snprintf(width,sizeof width,"%s MHz",wifi_radio.width);
  if (wifi_radio.tx_rate) snprintf(rate,sizeof rate,"%u Mbit/s",wifi_radio.tx_rate);
  if (wifi_radio.noise) snprintf(noise,sizeof noise,"%d dBm",wifi_radio.noise);
  const unsigned keys[] = {T_net_wifi_channel,T_net_wifi_frequency,T_net_wifi_width,
                           T_net_wifi_tx_rate,T_net_wifi_noise,T_net_wifi_key_mgmt};
  const char *values[] = {channel,frequency,width,rate,noise,
                          strcmp(wifi_radio.auth,"-") ? wifi_radio.auth : ""};
  int spacing = (bottom-124)/6;
  if (spacing > 45) spacing = 45;
  for (int i=0; i<6; ++i) {
    int y = 124+i*spacing;
    label(x,y,tr(keys[i]),DIM,1,right);
    label(x,y+17,*values[i] ? values[i] : "—",INK,1,right);
  }
}
static struct ControlRect wifi_page_button(int w, bool next) {
  return (struct ControlRect){w/2+(next ? 84 : 12),282,65,28};
}
static struct ControlRect volume_mute_button(void) {
  return (struct ControlRect){12,40,44,44};
}
static void window_content(enum WinId id, int w, int h) {
  if (id == WIN_DOCK) { shell_dock_settings_draw(w,h); return; }
  if (id == WIN_SCREENSHOT) { screenshot_draw(w,h); return; }
  if (id == WIN_COLOR_METER) { color_meter_draw(w,h); return; }
  if (id == WIN_FILES) { files_draw(w,h,context.folder && linux_context_menu_active()); return; }
  if (id == WIN_VIDEO) { video_view_draw(w,h); return; }
  if (id == WIN_MEDIA) { media_view_draw(w,h); return; }
  if (id == WIN_FILE_PICKER) { file_picker_draw(w,h); return; }
  if (id == WIN_APP_REVIEW) { app_review_draw(w,h); return; }
  if (id == WIN_TEXT_EDITOR) { text_editor_draw(w,h); return; }
  if (id == WIN_TOOL_LOG) { tool_log_draw(w,h); return; }
  if (id == WIN_QUICK_LAUNCH) { quick_launch_draw(w,keyboard_content_height(id,h)); return; }
  if (id == WIN_CLIPBOARD_HISTORY) { clipboard_view_draw(w,keyboard_content_height(id,h)); return; }
  if (id == WIN_CHARACTERS) { character_view_draw(w,keyboard_content_height(id,h)); return; }
  if (id == WIN_CALCULATOR) { calculator_draw(w,h); return; }
  if (id == WIN_THREAD_OPTIONS) { thread_options_draw(w,h); return; }
  if (id == WIN_NOTIFICATIONS) { notification_view_draw(w,h); return; }
  if (id == WIN_POWER_ACTIONS) { power_panel_draw(w); return; }
  if (id == WIN_PROVIDER) { provider_draw(w,h); return; }
  if (id == WIN_DEVELOPMENT) { development_draw(w,h); return; }
  if (id == WIN_OTA) { ota_view_draw(w,h); return; }
  if (id == WIN_INSTALL) { install_view_draw(w,h); return; }
  if (id == WIN_BLUETOOTH) { bluetooth_draw(w, h); return; }
  if (id == WIN_HARDWARE) { hardware_draw(w, h); return; }
  if (id == WIN_GIT_STATUS) { git_view_draw(w,h); return; }
  if(id==WIN_MONITOR){monitor_draw(w,h);return;}
  if(id==WIN_TERMINAL){terminal_draw(false,w,h);return;}
  if(id==WIN_VAULT){vault_view_draw(w,h);return;}
  if(id==WIN_BROWSER){browser_draw(w,h);return;}
  if(id==WIN_PLANS){plan_view_draw(w,plan_visible_height(h));return;}
  if (id == WIN_REPLY_QUESTION) { reply_question_draw(w,keyboard_content_height(id,h)); return; }
  if (id == WIN_CONTENT) {
    app_view_draw(w, h);
    return;
  }
  if (id == WIN_WIFI) {
    int half = w / 2;
    if (!wifi_setup && net_page == NET_SAVED) { wifi_saved_draw(w,h); return; }
    if (!wifi_setup && net_page == NET_LOOKUP) { network_lookup_draw(w,keyboard_content_height(id,h)); return; }
    if (!wifi_setup && net_page != NET_OVERVIEW) {
      bool wireless = net_page == NET_WIFI;
      int bottom = wireless ? 404 : 364;
      if (bottom > h-8) bottom = h-8;
      boxed(8, 4, 114, 34, tr(T_back), false);
      bool radio = wireless && *network.wifi.name;
      int left_width = radio ? half-12 : w-16;
      control_card(8,44,left_width,bottom-44);
      network_column(wireless ? &network.wifi : &network.cable,wireless,24,left_width-8,bottom-8);
      if (radio) {
        control_card(half+4,44,w-half-12,bottom-44);
        wifi_radio_column(half+20,w-24,bottom-8);
      }
      return;
    }
    if (!wifi_setup && network_focus == 2) rounded(w-186, 2, 172, 36, CONTROL_RADIUS, ACCENT);
    boxed(w - 184, 4, 168, 32, tr(wifi_setup ? T_net_status : T_net_wifi_setup), false);
    if (!wifi_setup) {
      label(16, 12, tr(T_net_status), INK, 1, w - 192);
      network_summary(&network.wifi, true, w);
      network_summary(&network.cable, false, w);
      struct ControlRect dns = dns_card(w), details = network_lookup_link(dns);
      control_card(dns.x,dns.y,dns.w,dns.h);
      label(20, 224, "DNS", DIM, 1, w - 20);
      wrap(20,250,details.x-10,*network.dns ? network.dns : "—",250,302,INK);
      if (network_focus == 4)
        rounded(details.x-2,details.y-2,details.w+4,details.h+4,CONTROL_RADIUS,ACCENT);
      control_row(details.x,details.y,details.w,details.h,false);
      row_label(details.x+4,details.y,details.w-8,details.h,tr(T_net_diagnostics),ACCENT,1,true);
      struct ControlRect saved = saved_network_button();
      boxed(saved.x,saved.y,saved.w,saved.h,tr(T_wifi_saved),network_focus == 3);
      return;
    }
    control_card(5, 39, half - 9, 247);
    control_card(half + 3, 39, half - 8, nnet > 6 ? 282 : 242);
    label(15, 12, wifi_state, INK, 1, w - 192);
    label(16, 49, tr(T_ssid), DIM, 1, half - 6);
    field(16, 71, half - 28, 35, ssid, wifi_field == WIFI_SSID);
    label(16, 122, tr(T_password), DIM, 1, half - 6);
    char mask[65];
    size_t n = strlen(pass);
    memset(mask, '*', n);
    mask[n] = 0;
    field(16, 145, half - 28, 35, mask, wifi_field == WIFI_PASSWORD);
    boxed(16, 205, 128, 36, tr(T_connect), true);
    label(16, 258, notice, INK, 1, half);
    bool scanning = wifi_query_scanning || wifi_service_scanning;
    bool network_busy = scanning || wifi_joining || submitted_at;
    if (network_busy) linux_activity(half + 12, 45, ACCENT);
    label(half + 12 + (network_busy ? 27 : 0), 48, tr(scanning ? T_wifi_scanning : T_nearby), DIM, 1, w - 12);
    int base = netpage * 6;
    memset(drawn_networks,0,sizeof drawn_networks);
    for (int i = 0; i < 6 && base + i < nnet; i++) {
      snprintf(drawn_networks[i],sizeof drawn_networks[i],"%s",networks[base+i]);
      boxed(half + 12, 71 + i * 34, half - 30, 30, drawn_networks[i], false);
    }
    if (netpage > 0) control_icon_action(wifi_page_button(w,false),IC_BACK,T_previous,false);
    if (base + 6 < nnet) control_icon_action(wifi_page_button(w,true),IC_FORWARD,T_next,false);
  } else if (id == WIN_SETTINGS || id == WIN_ABOUT) {
    shell_settings_draw(id, w);
  } else if (option_panel(id)) {
    option_content(id, w);
  } else if (id == WIN_ACCOUNT) {
    control_card(10,10,w-20,70);
    linux_icon(IC_ACCOUNT,24,33,22,DIM,0);
    if (*local_admin) {
      label(56,18,tr(T_setup_local_admin),DIM,1,w-18);
      label(56,47,local_admin,INK,1,w-18);
    } else row_label(56,12,w-78,66,tr(T_not_supported_yet),INK,1,false);
    control_action(10,91,w-20,IC_ACCOUNT,tr(T_mail_account_settings),false);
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
  } else if(id==WIN_VOLUME){
    int volume=display_volume;
    if(volume<0){label(16,25,tr(T_audio_missing),DIM,1,w-12);return;}
    char percent[12];snprintf(percent,sizeof percent,"%d%%",volume);
    label(w-72,13,percent,INK,1,w-12);
    struct ControlRect mute = volume_mute_button();
    rounded(mute.x,mute.y,mute.w,mute.h,12,TINT);
    linux_icon(IC_VOLUME,mute.x+8,mute.y+8,27,INK,volume);
    control_hint(mute,volume ? T_volume_mute : T_volume_unmute);
    int left=70,track=w-left-26,knob=left+track*volume/100;
    rounded(left,60,track,6,3,LINE);
    if(knob>left)rounded(left,60,knob-left,6,3,ACCENT);
    rounded(knob-8,55,16,16,8,ACCENT);
    label(16,103,tr(T_volume_hint),DIM,1,w-12);
  } else if(id==WIN_DISPLAY){
    if (display_page == DISPLAY_IDLE_SETTINGS) { screen_idle_panel_draw(w); return; }
    if (display_page == DISPLAY_COLORS) { display_color_panel_draw(w); return; }
    if (display_page == DISPLAY_MAGNIFIER_PAGE) { magnifier_panel_draw(w); return; }
    draw_brightness(w);
    static const unsigned captions[] = {T_screen_off,T_display_color_filters,T_screen_idle_settings,T_display_magnifier};
    for (unsigned i = 0; i < DISPLAY_ACTION_COUNT; ++i) {
      struct ControlRect r = display_button(i,w);
      if (i == display_focus && window_focus() == WIN_DISPLAY)
        rounded(r.x-2,r.y-2,r.w+4,r.h+4,CONTROL_RADIUS,ACCENT);
      boxed(r.x,r.y,r.w,r.h,tr(captions[i]),i == DISPLAY_MAGNIFIER && magnifier_zoom() > 1);
    }
    label(16, 132, tr(linux_has_power_key() ? T_wake_key : T_wake_input), DIM, 1, w - 12);
    display_info_draw(w,160);
  } else if (id == WIN_POWER) {
    label(16, 18, tr(T_power_level), DIM, 1, w - 12);
    label(178, 18, *battery ? battery : tr(T_unknown), INK, 2, w - 8);
    label(16, 68, tr(T_power_state), DIM, 1, w - 12);
    label(178,68,tr(monitor_battery_status_label(battery_status)),INK,1,w-8);
    control_action(16,h-45,w-32,IC_BATTERY,tr(T_battery_health),false);
  } else if (id == WIN_TIME) clock_timer_draw(w,h);
}
static void window_hit(enum WinId id, int x, int y, int w, int h) {
  if (id == WIN_CALCULATOR) { calculator_tap(x,y,w,h); return; }
  if (id == WIN_REPLY_QUESTION) {
    reply_question_tap(x,y,w,keyboard_content_height(id,h));
    if (!reply_question_editor()) keyboard_hide();
    return;
  }
  if (id == WIN_DOCK) { shell_dock_settings_tap(x,y,w); return; }
  if (id == WIN_TIME) { clock_timer_tap(x,y,w,h); return; }
  if (id == WIN_SCREENSHOT) { screenshot_tap(x,y,w,h); return; }
  if (id == WIN_COLOR_METER) { color_meter_tap(x,y,w,h); return; }
  if (id == WIN_TOOL_LOG) {
    bool editing = tool_log_editor() != NULL;
    tool_log_tap(x,y,w,h);
    if (editing && !tool_log_editor()) keyboard_hide();
    return;
  }
  if (id == WIN_QUICK_LAUNCH) {
    quick_launch_tap(x,y,w,keyboard_content_height(id,h));
    if (!window_get(id)->open) keyboard_hide();
    return;
  }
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
    if (inside(x,y,10,91,w-20,36)) app_view_open_mail_settings();
    return;
  }
  if (id == WIN_DEVELOPMENT) { development_tap(x,y,w,h); return; }
  if (id == WIN_OTA) { ota_view_tap(x,y,w,h); return; }
  if (id == WIN_INSTALL) { install_view_tap(x,y,w,h); return; }
  if (id == WIN_BLUETOOTH) { bluetooth_tap(x, y); return; }
  if (id == WIN_HARDWARE) { hardware_tap(x, y, w, h); return; }
  if (id == WIN_GIT_STATUS) { git_view_tap(x,y,w,h); return; }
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
  if (id == WIN_FILE_PICKER) {
    file_picker_tap(x,y,w,h);
    if (!file_picker_editor()) keyboard_hide();
    return;
  }
  if (id == WIN_APP_REVIEW) { app_review_tap(x,y,w,h); return; }
  if (id == WIN_THREAD_OPTIONS) {
    thread_options_tap(x,y,w);
    if (!thread_options_editor()) keyboard_hide();
    return;
  }
  if (id == WIN_TEXT_EDITOR) { text_editor_tap(x,y,w,h,key_modifiers&MOD_SHIFT); return; }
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
    bool answering = plan_question_open();
    plan_view_tap(x,y,w,plan_visible_height(h));
    if (answering && (!plan_question_open() || !plan_editor())) keyboard_hide();
    return;
  }
  if (id == WIN_NOTIFICATIONS) { notification_view_tap(x,y,w,h); return; }
  if (id == WIN_USAGE) {
    if (control_contains(usage_refresh_button(w),x,y)) usage_request(desktop_conversation_draft());
    return;
  }
  if(id==WIN_BROWSER){if(browser_press(x,y,w,h))keyboard_toggle();return;}
  if(id==WIN_VAULT){vault_view_tap(x,y,w,h);return;}
  if(id==WIN_TERMINAL){
    if (terminal_tab_tap(x,y,w)) { keyboard_hide(); return; }
    if (terminal_rename_tap(x,y,w,h)) {
      if (!terminal_rename_editor()) keyboard_hide();
      return;
    }
    if (terminal_find_tap(x,y,w,h)) {
      if (!terminal_find_editor()) keyboard_hide();
      return;
    }
    if (terminal_font_hit(x,y,w,h)) {
      const struct Window *p = window_get(id);
      open_terminal_font_menu(p->x+2+x-24,p->y+36+y-TERMINAL_FONT_ACTIONS*CONTEXT_ROW-2*CONTEXT_PAD,
                              windows_width(),windows_height());
      return;
    }
    if (terminal_directory_tap(x,y,w,h) || terminal_export_tap(x,y,w,h)) {
      keyboard_hide();
      return;
    }
    if (terminal_body_tap(x,y,w,h) || y < h-39) return;
    if(x<w-240 && terminal_fd(false)<0) terminal_open(false, NULL);
    else if(x>=w-78)terminal_scroll(false, x<w-43?5:-5);
    else if (x >= w-144) {
      if (terminal_has_selection()) clipboard_action(false);
      else terminal_interrupt(false);
    }
    else if(x>=w-202)keyboard_toggle();
    return;
  }
  if (id == WIN_CONTENT) {
    app_view_tap(x, y, w, h);
    return;
  }
  int half = w / 2;
  if (id == WIN_WIFI) {
    network_focus = -1;
    if (!wifi_setup && net_page == NET_SAVED) {
      if (!wifi_saved_tap(x,y,w,h)) { wifi_saved_close(); net_page = NET_OVERVIEW; }
      desktop_invalidate();
      return;
    }
    if (!wifi_setup && net_page == NET_LOOKUP) {
      if (!network_lookup_tap(x,y,w,keyboard_content_height(id,h))) hide_network_lookup();
      else if (!network_lookup_editor()) keyboard_hide();
      desktop_invalidate();
      return;
    }
    if (!wifi_setup && net_page != NET_OVERVIEW) {
      if (inside(x, y, 8, 4, 114, 34)) net_page = NET_OVERVIEW;
      return;
    }
    if (inside(x, y, w - 184, 4, 168, 32)) {
      wifi_setup = !wifi_setup;
      wifi_field = wifi_setup ? WIFI_SSID : WIFI_NO_FIELD;
      keyboard_hide();
      refresh_network(!wifi_setup);
      desktop_invalidate();
      return;
    }
    if (!wifi_setup) {
      if (control_contains(saved_network_button(),x,y)) { show_saved_networks(); desktop_invalidate(); return; }
      if (control_contains(network_lookup_link(dns_card(w)),x,y)) {
        show_network_lookup(); desktop_invalidate(); return;
      }
      bool wireless = x < w / 2;
      const struct NetLink *link = wireless ? &network.wifi : &network.cable;
      struct ControlRect r = card_details_rect(network_card(w, wireless));
      if (*link->name && inside(x, y, r.x, r.y, r.w, r.h))
        net_page = wireless ? NET_WIFI : NET_CABLE;
      return;
    }
    if (inside(x, y, 16, 71, half - 28, 35)) {
      wifi_field = WIFI_SSID;
    } else if (inside(x, y, 16, 145, half - 28, 35)) {
      wifi_field = WIFI_PASSWORD;
    } else if (inside(x, y, 16, 205, 128, 36))
      join_wifi();
    else if (x >= half + 12 && x < w - 16 && y >= 71 && y < 275) {
      int i = (y - 71) / 34;
      if (*drawn_networks[i] && (y - 71) % 34 < 30) {
        if (strcmp(ssid, drawn_networks[i]))
          memset(pass, 0, sizeof pass);
        snprintf(ssid, sizeof ssid, "%s", drawn_networks[i]);
        wifi_field = WIFI_PASSWORD;
        notice[0] = 0;
      }
    } else if (control_contains(wifi_page_button(w,false),x,y) && netpage > 0)
      netpage--;
    else if (control_contains(wifi_page_button(w,true),x,y) && (netpage + 1) * 6 < nnet)
      netpage++;
  } else if(id==WIN_VOLUME){
    if(control_contains(volume_mute_button(),x,y)) {
      if (linux_volume_mute()) display_volume = linux_volume();
    }
    else if(inside(x,y,62,40,w-78,44)){
      int value=(x-70)*100/(w-96);
      if (linux_volume_set(value)) display_volume = linux_volume();
    }
    desktop_invalidate();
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
    } else if (display_brightness >= 0 && inside(x, y, 12, BRIGHTNESS_Y - 22, w - 24, 44)) {
      drag_brightness_to(x, w);
    } else
      for (unsigned i = 0; i < DISPLAY_ACTION_COUNT; ++i)
        if (control_contains(display_button(i,w),x,y)) { display_action(i); break; }
  } else if (id == WIN_POWER) {
    if (inside(x,y,16,h-45,w-32,36)) monitor_open_battery();
  } else if (id == WIN_SETTINGS) {
    shell_settings_tap(id, x, y, w);
  } else if (option_panel(id)) {
    option_hit(id, x, y, w);
  } else if (id == WIN_APPS) {
    int ah = h + 65;
    if (!app_opened() || y + 65 < ah - 150 || y + 65 >= ah - 80)
      app_click(x + SIDE, y + 65, w + SIDE, ah);
  } else if (id == WIN_CONSOLE) {
    if (x > w - 135 && y > h - 64)
      console_submit();
  }
}
static bool editable(enum WinId id) {
  switch (id) {
  case WIN_CALCULATOR: return true;
  case WIN_PROVIDER: return provider_editing();
  case WIN_INSTALL: return install_view_editing();
  case WIN_WIFI: return linux_network_name_editor() || (wifi_setup && wifi_field != WIFI_NO_FIELD);
  case WIN_BLUETOOTH: return bluetooth_editing();
  case WIN_MONITOR: return monitor_editing() || monitor_search_editor();
  case WIN_TERMINAL: return true;
  case WIN_TEXT_EDITOR: return text_editor_editing();
  case WIN_VAULT: return vault_view_editing();
  default: return desktop_clipboard_editor() != NULL;
  }
}
static const char *copy_value(enum WinId id) {
  switch (id) {
  case WIN_CALCULATOR: return calculator_copy_text();
  case WIN_CHARACTERS: return character_view_copy_text();
  case WIN_VAULT: return vault_view_copy_text();
  case WIN_PROVIDER: return provider_copy_text();
  case WIN_INSTALL: return install_view_copy_text();
  case WIN_WIFI: return net_page == NET_LOOKUP ? network_lookup_copy_text() : wifi_field == WIFI_SSID ? ssid : NULL;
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
static void clipboard_action(bool paste) {
  enum WinId id = window_focus();
  if (paste && !editable(id)) return;
  if (!paste) {
    if (id == WIN_TERMINAL && !terminal_rename_editor() && terminal_has_selection()) {
      char text[CLIPBOARD_CAPACITY];
      if (terminal_copy_selection(text, sizeof text)) clipboard_copy(text);
      explicit_bzero(text, sizeof text);
    } else if (id == WIN_TEXT_EDITOR) text_editor_copy(false);
    else clipboard_copy(copy_value(id));
    return;
  }
  char text[CLIPBOARD_CAPACITY];
  if (clipboard_paste(text)) {
    if (id == WIN_CALCULATOR) {
      calculator_paste(text);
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
    } else if (id == WIN_WIFI && wifi_field == WIFI_SSID) {
      text[strcspn(text, "\r\n\t")] = 0;
      clipboard_append(ssid, sizeof ssid, text);
    } else {
      input_paste_line(text, character);
    }
    input_caret_reset();
    desktop_invalidate();
  }
  explicit_bzero(text, sizeof text);
}
static bool context_field(enum WinId id, int x, int y, int w, int h) {
  switch (id) {
  case WIN_CALCULATOR: return calculator_input_hit(x,y,w);
  case WIN_QUICK_LAUNCH: return quick_launch_input_hit(x,y,w);
  case WIN_CLIPBOARD_HISTORY: return clipboard_view_input_hit(x,y,w);
  case WIN_CHARACTERS:
    if (!character_view_input_hit(x,y,w)) return false;
    character_view_tap(x,y,w,h);
    return true;
  case WIN_REPLY_QUESTION: return reply_question_input_hit(x,y,w,keyboard_content_height(id,h));
  case WIN_THREAD_OPTIONS: return thread_options_field_hit(x,y,w);
  case WIN_FILES: return files_focus_input(x,y,w);
  case WIN_VIDEO: return video_view_focus_input(x,y,w);
  case WIN_MEDIA: return media_view_focus_input(x,y,w);
  case WIN_FILE_PICKER: return file_picker_focus_input(x,y,w);
  case WIN_TEXT_EDITOR: return text_editor_context_field(x,y,w,h);
  case WIN_PROVIDER: return provider_focus_input(x, y, w);
  case WIN_INSTALL: return install_view_focus_input(x, y, w);
  case WIN_MONITOR: return monitor_focus_input(x, y, w);
  case WIN_TOOL_LOG: return tool_log_input_hit(x,y,w);
  case WIN_BLUETOOTH: return bluetooth_input_hit(x, y);
  case WIN_WIFI:
    if (!wifi_setup && net_page == NET_LOOKUP) return network_lookup_focus_input(x,y,w);
    if (!wifi_setup || x < 16 || x >= w / 2 - 12) return false;
    if (y >= 71 && y < 106) wifi_field = WIFI_SSID;
    else if (y >= 145 && y < 180) wifi_field = WIFI_PASSWORD;
    else return false;
    return true;
  case WIN_TERMINAL:
    return terminal_rename_field(x,y,w,h) || terminal_pane_focus_at(x,y,w,h) || terminal_find_field(x,y,w,h);
  case WIN_VAULT: return vault_view_input_hit(x, y, w);
  case WIN_CONSOLE: return x > 20 && x < w - 45 && y >= h - 90 && y < h - 48;
  case WIN_APPS: return app_opened() && x > 20 && x < w - 24 && y >= h - 150 && y < h - 80;
  case WIN_PLANS:
    return plan_question_open() ? plan_question_input_hit(x,y,w,plan_visible_height(h))
                                : plan_editor() && inside(x,y,15,62,w-30,75);
  default: return false;
  }
}
static bool context_hit;
static bool browser_input_uncovered(int x,int y) {
  return !linux_control_hints_blocked(x,y,windows_width(),windows_height()) &&
         windows_minimized_at(x,y,NULL) == WIN_NONE;
}
static bool focus_context(enum WinId id, int x, int y, int w, int h) {
  if (id == WIN_BROWSER) {
    const struct Window *p = window_get(id);
    return browser_input_uncovered(p->x+2+x,p->y+36+y) && browser_pointer_context(x,y,w,h);
  }
  context.folder = id == WIN_FILES && files_folder_context(x,y-FILES_TAB_STRIP,w,h-FILES_TAB_STRIP,
                                                           &context.folder_edge);
  context.files = id == WIN_FILES && !context.folder && files_context(x,y-FILES_TAB_STRIP,w,h-FILES_TAB_STRIP);
  context.terminal_tab = id == WIN_TERMINAL && terminal_tab_context(x,y,w);
  context_hit = context.folder || context.files || context.terminal_tab || context_field(id,x,y,w,h);
  return context_hit;
}
static struct FolderMenuEntry context_folder_entry(const struct ContextPanel *panel, int row) {
  if (panel == &context.child)
    return (struct FolderMenuEntry){context.menu.actions[context.group][row],FOLDER_MENU_DIRECT};
  return context.menu.rows[row];
}
static unsigned context_caption(const struct ContextPanel *panel, int row) {
  if (context.terminal_font) {
    static const unsigned captions[] = {T_terminal_font_smaller,T_terminal_font_reset,T_terminal_font_larger};
    return captions[row];
  }
  if (context.title) {
    if (panel == &context.child) return window_tiles[row].title;
    static const unsigned captions[] = {T_window_move,T_window_resize,T_window_maximize,
                                        T_window_minimize,T_window_pin,T_window_tile,T_window_close};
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
    enum FileAction action = context_file_action(row);
    return action == FILE_FAVORITE ? files_favorite_caption(false) : file_captions[action];
  }
  if (terminal_mark_child(panel)) {
    static const unsigned captions[] = {T_terminal_mark_add,T_terminal_mark_previous,
                                        T_terminal_mark_next,T_terminal_mark_clear};
    if (row == TERMINAL_MARK_TOGGLE && terminal_mark_is_manual()) return T_terminal_mark_remove;
    return captions[row];
  }
  if (context.target == WIN_TERMINAL && row >= 2) {
    static const unsigned captions[] = {T_terminal_show_directory,T_terminal_duplicate_directory,
                                        T_terminal_marks,T_terminal_font_size,T_terminal_export,
                                        T_terminal_export_selection,T_terminal_rename_tab};
    return captions[row-2];
  }
  return row == 0 ? T_clipboard_copy : T_clipboard_paste;
}
static const char *context_shortcut(const struct ContextPanel *panel,int row) {
  if (!context.title)
    return panel == &context.root && context.target == WIN_TERMINAL &&
           !context.terminal_font && row == TERMINAL_CONTEXT_RENAME_TAB ? "Ctrl+Shift+R" : "";
  if (panel == &context.child) return window_tiles[row].shortcut;
  switch (context_window_action(row)) {
  case WINDOW_ACTION_MOVE: return "Alt+F7";
  case WINDOW_ACTION_RESIZE: return "Alt+F8";
  case WINDOW_ACTION_PIN: return "Ctrl+Super+T";
  case WINDOW_ACTION_CLOSE: return "Alt+F4";
  default: break;
  }
  return "";
}
static bool context_layout(struct ContextPanel *panel, int x, int y) {
  *panel = (struct ContextPanel){.selected=-1};
  int rows = context_rows(panel), width = CONTEXT_WIDTH, header = context_header(panel);
  panel->visible = (context.height-header-CONTEXT_PAD-4)/context_row_height();
  if (panel->visible <= 0 || !rows) return false;
  if (panel->visible > rows) panel->visible = rows;
  if (context.title || context.folder || context.files || context.target == WIN_TERMINAL) {
    for (int i = 0; i < rows; ++i) {
      int inset = context.folder ? 50 : 24;
      if (context.files && context_file_action(i) == FILE_GIT_STATUS) inset += 22;
      if (context.folder && context_folder_entry(panel,i).group) inset += 16;
      if (context.title && (panel == &context.child || context_window_action(i) == WINDOW_ACTION_TILE))
        inset += 23;
      if (terminal_mark_parent(panel,i)) inset += 23;
      const char *shortcut = context_shortcut(panel,i);
      if (*shortcut) inset += text_width(shortcut)+14;
      int needed = text_width(tr(context_caption(panel,i)))+inset;
      if (needed > width) width = needed;
    }
  }
  if (context.folder && panel == &context.root) {
    int title = text_width(files_folder_label())+24;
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
  panel->box = (struct ControlRect){bound(x,2,context.width-width-2),
                                  bound(y,2,context.height-height-2),width,height};
  return true;
}
bool linux_context_menu(int x, int y, int w, int h) {
  windows_size(w, h);
  if (windows_switcher_active()) return true;
  if (windows_adjusting() || windows_splitting()) { windows_cancel_move(); return true; }
  context.open = context.files = context.folder = context_hit = false;
  context.terminal_font = context.terminal_tab = false;
  context.trash = false;
  enum WindowContext hit = windows_context(x,y,focus_context);
  context.title = hit == WINDOW_CONTEXT_TITLE;
  if (hit == WINDOW_CONTEXT_CONTENT && window_focus() == WIN_BROWSER) return true;
  if (hit == WINDOW_CONTEXT_CONTENT && !context_hit) return false;
  if (hit == WINDOW_CONTEXT_NONE && (window_focus() != WIN_NONE || !desktop_edit_hit(x,y))) {
    return false;
  }
  context.target = window_focus();
  context.group = FOLDER_MENU_DIRECT;
  context.width = w;
  context.height = h;
  if (context.folder) {
    files_folder_menu(&context.menu);
    x = window_get(WIN_FILES)->x+2+context.folder_edge;
  } else if (context.files) {
    context.trash = files_in_trash();
    context.favorite = files_can_transfer(FILE_FAVORITE);
    context.open_with = !context.trash && files_can_transfer(FILE_OPEN_WITH);
    context.git_status = !context.trash && files_can_transfer(FILE_GIT_STATUS);
  }
  if (!context_layout(&context.root,x,y)) return false;
  context.open = true;
  input_caret_reset();
  return true;
}
static void open_terminal_font_menu(int x,int y,int w,int h) {
  memset(&context,0,sizeof context);
  context.target = WIN_TERMINAL;
  context.width = w;
  context.height = h;
  context.terminal_font = true;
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
static bool context_enabled(const struct ContextPanel *panel, int row) {
  if (row < 0 || row >= context_rows(panel)) return false;
  if (context.terminal_font) return terminal_font_can((enum TerminalFontAction)row);
  if (terminal_mark_child(panel)) return terminal_mark_can((enum TerminalMarkAction)row);
  if (terminal_mark_parent(panel,row)) return terminal_mark_can(TERMINAL_MARK_TOGGLE);
  if (context.title) {
    if (panel == &context.child) return window_can_place(context.target,window_tiles[row].placement);
    return context_window_action(row) != WINDOW_ACTION_TILE || window_can_place(context.target,WINDOW_LEFT) ||
           window_can_place(context.target,WINDOW_RIGHT);
  }
  if (context.folder) {
    struct FolderMenuEntry entry = context_folder_entry(panel,row);
    if (!entry.group) return files_folder_can(entry.action);
    for (int i = 0; i < context.menu.group_count[entry.group]; ++i)
      if (files_folder_can(context.menu.actions[entry.group][i])) return true;
    return false;
  }
  if (context.files) return files_can_transfer(context_file_action(row));
  if (context.target == WIN_TERMINAL && (row == TERMINAL_CONTEXT_FONT || row == TERMINAL_CONTEXT_RENAME_TAB)) return true;
  if (context.target == WIN_TERMINAL && row >= TERMINAL_CONTEXT_EXPORT)
    return terminal_can_export(row == TERMINAL_CONTEXT_EXPORT_SELECTION);
  if (context.target == WIN_TERMINAL && row >= 2)
    return terminal_can_use_directory() && (row == 2 || terminal_can_open_tab());
  return row == 0 ? clipboard_can_copy(context.target) : clipboard_has_text();
}
bool linux_context_menu_active(void) {
  return context.open && window_focus() == context.target;
}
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
  control_card(box.x,box.y,box.w,box.h);
  if (context.folder && panel == &context.root) {
    row_label(box.x+12,box.y+CONTEXT_PAD,box.w-24,FOLDER_MENU_HEADER,
              files_folder_label(),DIM,1,false);
    rect(box.x+12,list.area.y-1,box.w-24,1,LINE);
  }
  for (int i = 0; i < list.rows; ++i) {
    int row = panel->first+i;
    struct ControlRect r = list_view_row(list,i);
    bool enabled = context_enabled(panel,row);
    bool parent = panel == &context.root && context.group && context.parent == row;
    list_view_row_draw(r,enabled && (panel->selected == row || parent),false);
    int left = 7, right = 7;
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
    if (context.files && context_file_action(row) == FILE_GIT_STATUS) {
      linux_icon(IC_BRANCH,r.x+7,r.y+(r.h-18)/2,18,enabled ? ACCENT : DIM,0);
      left = 32;
    }
    if (context.title && panel == &context.child) {
      enum WindowPlacement tile = window_tiles[row].placement;
      bool left_side = tile == WINDOW_LEFT || tile == WINDOW_TOP_LEFT || tile == WINDOW_BOTTOM_LEFT;
      bool bottom = tile == WINDOW_BOTTOM_LEFT || tile == WINDOW_BOTTOM_RIGHT;
      int x = r.x+7, y = r.y+(r.h-16)/2;
      rounded(x,y,20,16,3,enabled ? ACCENT : DIM);
      rounded(x+1,y+1,18,14,2,ROW_SURFACE);
      rect(x+(left_side ? 2 : 11),y+(bottom ? 9 : 2),7,row < 2 ? 12 : 5,enabled ? ACCENT : DIM);
      if (row == 2 && i) rect(r.x+7,r.y,r.w-14,1,LINE);
      left = 34;
    } else if ((context.title && context_window_action(row) == WINDOW_ACTION_TILE) ||
               terminal_mark_parent(panel,row)) {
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
    row_label(r.x+left,r.y,r.w-left-right,r.h,tr(context_caption(panel,row)),enabled ? INK : DIM,1,false);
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
  if (context.terminal_font) terminal_font_change((enum TerminalFontAction)row);
  else if (terminal_mark_child(panel)) terminal_mark_action((enum TerminalMarkAction)row);
  else if (terminal_mark_parent(panel,row)) {
    if (context.group) context_close_group();
    else context_enter_group(row,TERMINAL_MARK_SUBMENU);
    return;
  } else if (context.title) {
    if (panel == &context.child) window_place(context.target,window_tiles[row].placement);
    else {
      enum WindowAction action = context_window_action(row);
      if (action == WINDOW_ACTION_TILE) {
        if (context.group) context_close_group();
        else context_enter_group(row,WINDOW_TILE_SUBMENU);
        return;
      }
      windows_title_action(context.target,action);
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
  } else if (context.files) files_transfer(context_file_action(row));
  else if (context.target == WIN_TERMINAL && row >= 2) {
    if (row == TERMINAL_CONTEXT_FONT) {
      open_terminal_font_menu(panel->box.x,panel->box.y,context.width,context.height);
      return;
    }
    if (row == TERMINAL_CONTEXT_RENAME_TAB) terminal_rename_open();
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
  if (key == KEY_UP || key == KEY_DOWN) {
    if (down) {
      int count = context_rows(panel);
      int step = key == KEY_UP ? count-1 : 1;
      int row = panel->selected < 0 ? key == KEY_UP ? 0 : count-1 : panel->selected;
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
  if ((context.folder || context.title || context.target == WIN_TERMINAL) && key == KEY_RIGHT) {
    int row = panel->selected;
    if (down && panel == &context.root && row >= 0 &&
        ((context.title && context_window_action(row) == WINDOW_ACTION_TILE) ||
         (context.folder && context.menu.rows[row].group) || terminal_mark_parent(panel,row)))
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
  {WIN_NONE, IC_CHAT, T_conversation},
  {WIN_APPS, IC_APPS, T_apps},
  {WIN_CONSOLE, IC_CONSOLE, T_console},
  {WIN_TOOL_LOG, IC_TOOL_LOG, T_tool_log_title},
};
enum { DESKTOP_TOOL_COUNT = sizeof desktop_tools / sizeof *desktop_tools };
static struct ControlRect desktop_tool_box(int index) {
  return (struct ControlRect){SIDE+26+index*47,10,40,38};
}
void linux_draw_desktop_toolbar(void) {
  enum WinId selected = window_focus();
  if (selected != WIN_APPS && selected != WIN_CONSOLE && selected != WIN_TOOL_LOG) selected = WIN_NONE;
  for (int i = 0; i < DESKTOP_TOOL_COUNT; ++i)
    control_icon_action(desktop_tool_box(i),desktop_tools[i].icon,desktop_tools[i].title,
                        desktop_tools[i].window == selected);
}
static bool desktop_toolbar_tap(int x,int y) {
  for (int i = 0; i < DESKTOP_TOOL_COUNT; ++i) {
    if (!control_contains(desktop_tool_box(i),x,y)) continue;
    enum WinId selected = desktop_tools[i].window;
    if (selected == WIN_NONE) {
      enum WinId focus = window_focus();
      if (focus == WIN_APPS || focus == WIN_CONSOLE || focus == WIN_TOOL_LOG)
        windows_title_action(focus,WINDOW_ACTION_MINIMIZE);
    } else if (selected == WIN_TOOL_LOG) tool_log_open();
    else {
      window_open(selected);
      if (selected == WIN_APPS) app_catalog();
    }
    keyboard_hide();
    return true;
  }
  return false;
}
bool linux_control_hints_blocked(int x,int y,int w,int h) {
  if (window_fullscreen_id() != WIN_NONE) return windows_switcher_active();
  return shell_menu_active() || linux_context_menu_active() || windows_switcher_active() ||
         windows_adjusting() || windows_splitting() ||
         notification_banner_contains(x,y,w) ||
         (keyboard_shown && y >= h-KEYBOARD_HEIGHT-KEYBOARD_BAR_HEIGHT) ||
         (!desktop_simple() && shell_dock_contains(x,y,w,h));
}
static bool browser_drag_allowed(void) {
  return window_focus() == WIN_BROWSER && !windows_switcher_active() && !windows_adjusting() &&
         !windows_splitting() && !shell_menu_active() && !linux_context_menu_active() && !power_waiting() &&
         !screen_guard_active() && !screenshot_selecting() && !color_meter_selecting();
}
bool linux_browser_drag(int x,int y,bool down) {
  if (!browser_drag_allowed()) {
    browser_pointer_cancel();
    return false;
  }
  const struct Window *p = window_get(WIN_BROWSER);
  return browser_pointer_drag(x-p->x-2,y-p->y-36,p->w-4,p->h-40,down);
}
bool linux_window_motion(int x, int y, bool down, int w, int h) {
  (void)w;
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
      apply_pending_brightness();
      brightness_offset = -1;
      display_brightness = linux_brightness();
    }
    return true;
  }
  const struct Window *terminal = window_get(WIN_TERMINAL);
  if (terminal_body_motion(x-terminal->x-2,y-terminal->y-36,terminal->w-4,terminal->h-40,down)) return true;
  const struct Window *files = window_get(WIN_FILES);
  if (files_drag_motion(x-files->x-2,y-files->y-36,files->w-4,files->h-40,down,key_modifiers&MOD_ALT)) return true;
  if (files_scroll_motion(y-files->y-36-FILES_TAB_STRIP,down,files->w-4,files->h-40-FILES_TAB_STRIP)) return true;
  enum WinId focus = window_focus();
  if (net_page == NET_SAVED) {
    const struct Window *wifi = window_get(WIN_WIFI);
    if (wifi_saved_motion(y-wifi->y-36,down && focus == WIN_WIFI,wifi->w-4,wifi->h-40)) return true;
  }
  if (net_page == NET_LOOKUP) {
    const struct Window *wifi = window_get(WIN_WIFI);
    if (network_lookup_motion(y-wifi->y-36,down && focus == WIN_WIFI,wifi->w-4,
                              keyboard_content_height(WIN_WIFI,wifi->h-40))) return true;
  }
  const struct Window *content = window_get(WIN_CONTENT);
  if (app_view_motion(x-content->x-2,y-content->y-36,content->w-4,content->h-40,down)) return true;
  const struct Window *editor = window_get(WIN_TEXT_EDITOR);
  if (text_editor_motion(x-editor->x-2,y-editor->y-36,editor->w-4,editor->h-40,
                         down && focus == WIN_TEXT_EDITOR)) return true;
  const struct Window *picker = window_get(WIN_FILE_PICKER);
  if (file_picker_motion(y-picker->y-36,down && focus == WIN_FILE_PICKER,picker->w-4,picker->h-40))
    return true;
  const struct Window *media = window_get(WIN_MEDIA);
  if (media_view_motion(y-media->y-36,down && focus == WIN_MEDIA,media->w-4,media->h-40)) return true;
  const struct Window *log = window_get(WIN_TOOL_LOG);
  if (tool_log_motion(y-log->y-36,down && focus == WIN_TOOL_LOG,log->w-4,log->h-40)) return true;
  const struct Window *launch = window_get(WIN_QUICK_LAUNCH);
  if (quick_launch_motion(y-launch->y-36,down && focus == WIN_QUICK_LAUNCH,launch->w-4,
                          keyboard_content_height(WIN_QUICK_LAUNCH,launch->h-40))) return true;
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
  if (clock_timer_motion(y-timer->y-36,down && focus == WIN_TIME,timer->w-4,timer->h-40)) return true;
  const struct Window *hardware = window_get(WIN_HARDWARE);
  if (hardware_scroll_motion(y-hardware->y-36,down,focus==WIN_HARDWARE,
                             hardware->w-4,hardware->h-40)) return true;
  const struct Window *git_status = window_get(WIN_GIT_STATUS);
  if (git_view_motion(y-git_status->y-36,down && focus == WIN_GIT_STATUS,
                      git_status->w-4,git_status->h-40)) return true;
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
  if (linux_context_menu_active()) {
    struct ContextPanel *hit = context_panel_at(x,y);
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
  if (!desktop_simple()) shell_dock_hover(x,y);
  enum WinId hovered = window_at(x,y);
  if (hovered == WIN_BROWSER && !file_picker_belongs_to(hovered) && browser_input_uncovered(x,y)) {
    const struct Window *p = window_get(hovered);
    browser_pointer_hover(x-p->x-2,y-p->y-36,p->w-4,p->h-40);
  }
  enum WinId id = window_focus();
  if (id != WIN_NONE && hovered != id) x = y = -1;
  if (id == WIN_WIFI && net_page == NET_LOOKUP) {
    const struct Window *p = window_get(id);
    network_lookup_hover(x-p->x-2,y-p->y-36,p->w-4,keyboard_content_height(id,p->h-40));
    return;
  }
  if (id != WIN_FILES && id != WIN_FILE_PICKER && id != WIN_MEDIA && id != WIN_HARDWARE && id != WIN_MONITOR && id != WIN_TEXT_EDITOR &&
      id != WIN_TOOL_LOG && id != WIN_PLANS && id != WIN_REPLY_QUESTION && id != WIN_APPS && id != WIN_TERMINAL &&
      id != WIN_QUICK_LAUNCH && id != WIN_NOTIFICATIONS && id != WIN_CLIPBOARD_HISTORY &&
      id != WIN_CHARACTERS && id != WIN_TIME && id != WIN_GIT_STATUS) return;
  const struct Window *p = window_get(id);
  x -= p->x+2;
  y -= p->y+36;
  if (id == WIN_FILES) files_scroll_hover(x,y-FILES_TAB_STRIP,p->w-4,p->h-40-FILES_TAB_STRIP);
  else if (id == WIN_FILE_PICKER) file_picker_hover(x,y,p->w-4,p->h-40);
  else if (id == WIN_MEDIA) media_view_hover(x,y,p->w-4,p->h-40);
  else if (id == WIN_TEXT_EDITOR) text_editor_hover(x,y,p->w-4,p->h-40);
  else if (id == WIN_HARDWARE) hardware_scroll_hover(x,y,p->w-4,p->h-40);
  else if (id == WIN_GIT_STATUS) git_view_hover(x,y,p->w-4,p->h-40);
  else if (id == WIN_TOOL_LOG) tool_log_hover(x,y,p->w-4,p->h-40);
  else if (id == WIN_QUICK_LAUNCH) quick_launch_hover(x,y,p->w-4,keyboard_content_height(id,p->h-40));
  else if (id == WIN_CLIPBOARD_HISTORY) clipboard_view_hover(x,y,p->w-4,keyboard_content_height(id,p->h-40));
  else if (id == WIN_CHARACTERS) character_view_hover(x,y,p->w-4,keyboard_content_height(id,p->h-40));
  else if (id == WIN_NOTIFICATIONS) notification_view_hover(x,y,p->w-4,p->h-40);
  else if (id == WIN_TIME) clock_timer_hover(x,y,p->w-4,p->h-40);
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
  if (shell_dock_scroll(x,y,lines,windows_width(),windows_height())) return;
  enum WinId id = window_at(x,y);
  if (id == WIN_NONE) { desktop_home_scroll(x,y,lines); return; }
  if (file_picker_belongs_to(id)) return;
  if (id == WIN_BROWSER) {
    const struct Window *p = window_get(id);
    if (browser_input_uncovered(x,y)) browser_pointer_scroll(x-p->x-2,y-p->y-36,p->w-4,p->h-40,lines);
  } else if (id == WIN_WIFI && net_page == NET_SAVED) {
    const struct Window *p = window_get(WIN_WIFI);
    if (inside(x,y,p->x,p->y,p->w,p->h)) wifi_saved_scroll(lines,p->h-40);
  } else if (id == WIN_WIFI && net_page == NET_LOOKUP) {
    const struct Window *p = window_get(id);
    if (inside(x,y,p->x,p->y,p->w,p->h)) network_lookup_scroll(lines,keyboard_content_height(id,p->h-40));
  } else if (id == WIN_CONTENT) {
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
  } else if (id == WIN_TIME) {
    const struct Window *p = window_get(id);
    if (inside(x,y,p->x,p->y,p->w,p->h)) clock_timer_scroll(lines,p->h-40);
  } else if (id == WIN_FILES || id == WIN_FILE_PICKER || id == WIN_MEDIA || id == WIN_HARDWARE || id == WIN_MONITOR ||
             id == WIN_TOOL_LOG || id == WIN_PLANS || id == WIN_REPLY_QUESTION || id == WIN_APPS || id == WIN_QUICK_LAUNCH ||
             id == WIN_NOTIFICATIONS || id == WIN_CLIPBOARD_HISTORY || id == WIN_CHARACTERS || id == WIN_GIT_STATUS) {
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
    else if (id == WIN_MEDIA) media_view_scroll(x,y,p->w-4,p->h-40,lines);
    else if (id == WIN_HARDWARE) hardware_scroll(x,y,p->w-4,p->h-40,lines);
    else if (id == WIN_GIT_STATUS) git_view_scroll(x,y,p->w-4,p->h-40,lines);
    else if (id == WIN_TOOL_LOG) {
      if (inside(x,y,0,0,p->w-4,p->h-40)) tool_log_scroll(lines,p->w-4,p->h-40);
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
  context.open = false;
  if (windows_adjusting()) windows_cancel_move();
  windows_switcher_cancel();
  shell_bar_tap(x,w);
}
void linux_locked_status_tap(int x, int w) {
  if (shell_keyboard_hit(x, w)) keyboard_toggle();
}
void keyboard_draw(int w,int h,const char *accept) {
  int top=h-KEYBOARD_HEIGHT, kw=(w-20)/(zhuyin_layout() && !symbols ? 11 : 10);
  rect(0, top, w, h - top, NAV);
  for (int i = 0; i < 4; i++)
    for (int j = 0; row(i)[j]; j++) {
      char c = row(i)[j];
      if (shifted && c >= 'a' && c <= 'z')
        c -= 32;
      char txt[5] = {0};
      unsigned symbol = !symbols && !shifted && !screen_guard_active() ? desktop_key_legend(c) : 0;
      append_unicode(txt, sizeof txt, symbol ? symbol : (unsigned char)c);
      boxed(10 + j * kw, top + 4 + i * 42, kw - 4, 37, txt, false);
    }
  const char *keys[] = {tr(T_shift), symbols ? "ABC" : "#+=", tr(T_space),
                        tr(T_backspace), accept};
  for (int j = 0; j < 5; j++)
    boxed(10 + j * (w - 20) / 5, top + 172, (w - 20) / 5 - 4, 45, keys[j],
          j == 4);
}
bool keyboard_tap(int x,int y,int w,int h,void (*input)(char),void (*accept)(void)) {
  int top=h-KEYBOARD_HEIGHT, kw=(w-20)/(zhuyin_layout() && !symbols ? 11 : 10);
  if (y >= top) {
    if (x < 10 || x >= w - 10)
      return true;
    if (y >= top + 172) {
      int k = (x - 10) * 5 / (w - 20);
      if (k == 0)
        shifted = !shifted;
      else if (k == 1)
        symbols = !symbols;
      else if (k == 2)
        input(' ');
      else if (k == 3)
        input('\b');
      else
        accept();
      return true;
    }
    int r = (y - top - 4) / 42, col = (x - 10) / kw;
    if (y >= top + 4 && r >= 0 && r < 4 && col >= 0 &&
        (size_t)col < strlen(row(r))) {
      char c = row(r)[col];
      if (shifted && c >= 'a' && c <= 'z')
        c -= 32;
      input(c);
    }
    return true;
  }
  return false;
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
void linux_reset_input_modifiers(void) {
  key_modifiers = 0;
  show_desktop_key_held = false;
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
  files_drag_cancel();
  terminal_scroll_cancel();
  windows_cancel_move();
  windows_switcher_cancel();
  shell_menu_close();
}
void keyboard_reset(void) {
  keyboard_hide();
  wifi_field = WIFI_NO_FIELD;
  wifi_saved_close();
  if (net_page == NET_LOOKUP) hide_network_lookup();
  context.open = false;
  linux_reset_input_modifiers();
  clipboard_clear();
  notification_banner_clear();
  if (window_get(WIN_QUICK_LAUNCH)->open) window_close(WIN_QUICK_LAUNCH);
  if (window_get(WIN_CLIPBOARD_HISTORY)->open) window_close(WIN_CLIPBOARD_HISTORY);
  if (window_get(WIN_CHARACTERS)->open) window_close(WIN_CHARACTERS);
  if (window_get(WIN_THREAD_OPTIONS)->open) window_close(WIN_THREAD_OPTIONS);
  tool_log_hide_result();
  files_clear_transfer();
  input_caret_reset();
}
void linux_surface_draw(int w, int h) {
  static bool first = true;
  static bool offer_local_ai;
  windows_size(w, h);
  if (first) {
    first = false;
    first_wifi = access("/etc/agenticos/wifi-onboarded", F_OK) != 0 &&
                 access("/etc/agenticos/wifi-ready", F_OK) != 0;
    if (ota_view_from_media()) { first_wifi=false; linux_open_panel(WIN_OTA); }
    else if (install_view_active()) { first_wifi=false; install_view_poll(); window_open(WIN_INSTALL); }
    else {
      offer_local_ai = access(LOCAL_AI_OFFER, F_OK) == 0;
      if (first_wifi) linux_wifi_open();
    }
  }
  // 先讓使用者完成網路設定，等首次設定視窗關閉後再清除磁碟上的提示。
  if (offer_local_ai && !power_waiting() && !window_get(WIN_WIFI)->open &&
      !window_get(WIN_PROVIDER)->open && !screen_guard_active()) {
    offer_local_ai = false;
    if (access("/etc/agenticos/provider.json", R_OK) != 0) {
      provider_offer_local();
      window_open(WIN_PROVIDER);
    } else {
      unlink(LOCAL_AI_OFFER);
    }
  }
  windows_draw(window_content);
  if (!desktop_simple())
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
  linux_protect_retained_regions();
  int top = h - KEYBOARD_HEIGHT;
  int bar = top - KEYBOARD_BAR_HEIGHT;
  enum WinId focus = window_focus();
  bool wifi_input = focus == WIN_WIFI && wifi_field != WIFI_NO_FIELD;
  bool editing = editable(focus);
  bool can_copy = editing && clipboard_can_copy(focus), can_paste = editing && clipboard_has_text();
  bool can_history = editing && focus != WIN_CLIPBOARD_HISTORY;
  struct ControlRect history = keyboard_history_box(w,bar,can_copy,can_paste);
  int right = w - (can_copy ? 242 : can_paste ? 128 : 16);
  if (can_history) right = history.x-8;
  rect(0, bar, w, KEYBOARD_BAR_HEIGHT, PAPER);
  if (!input_caret_preview(12, bar + 8, right)) {
    const char *caption = "";
    if (wifi_input) caption = notice;
    else if (focus == WIN_WIFI && net_page == NET_LOOKUP) caption = tr(T_net_lookup_host);
    else if (focus == WIN_INSTALL && install_view_editing()) caption = install_view_caption();
    else if (focus == WIN_PROVIDER && provider_editing()) caption = provider_caption();
    else if (focus == WIN_BLUETOOTH && bluetooth_editing()) caption = bluetooth_caption();
    else if (focus == WIN_MONITOR && (monitor_editing() || monitor_search_editor())) caption = monitor_caption();
    else if (focus == WIN_VAULT && vault_view_editing()) caption = vault_view_caption();
    else if (focus == WIN_TERMINAL && terminal_rename_editor()) caption = tr(T_terminal_rename_tab);
    else if (focus == WIN_TERMINAL && terminal_find_editor()) caption = tr(T_terminal_find);
    else if (focus == WIN_TERMINAL || focus == WIN_BROWSER) caption = window_title(focus);
    else if (focus == WIN_QUICK_LAUNCH) caption = window_title(WIN_QUICK_LAUNCH);
    else if (focus == WIN_THREAD_OPTIONS) caption = tr(T_thread_title);
    else if (focus == WIN_CLIPBOARD_HISTORY) caption = tr(T_clipboard_history_search);
    else if (focus == WIN_CHARACTERS) caption = tr(T_characters_search);
    else if (focus == WIN_CALCULATOR) caption = tr(T_calculator_expression);
    else if (focus == WIN_REPLY_QUESTION) caption = tr(T_plan_question_custom);
    else if (focus == WIN_VIDEO && video_view_editor()) caption = video_view_editor();
    else if (focus == WIN_MEDIA && media_view_editor()) caption = tr(T_media_open_stream);
    else if (focus == WIN_FILE_PICKER && file_picker_editor()) caption = file_picker_editor();
    else if (focus == WIN_NONE || focus == WIN_PLANS || focus == WIN_APPS || focus == WIN_CONSOLE) caption = desktop_editor();
    label(12, bar + 8, caption, INK, 1, right);
  }
  if (can_copy) boxed(w - 234, bar + 1, 110, 30, tr(T_clipboard_copy), false);
  if (can_paste) boxed(w - 120, bar + 1, 110, 30, tr(T_clipboard_paste), false);
  if (can_history) {
    control_face(history.x,history.y,history.w,history.h,false);
    linux_icon(IC_TIME,history.x+9,history.y+6,18,INK,0);
  }
  keyboard_draw(w,h,tr(focus == WIN_TEXT_EDITOR && !text_editor_find_focused() ? T_text_newline :
                        !wifi_input ? T_done : wifi_field==WIFI_PASSWORD ? T_connect : T_next_step));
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
  if (keyboard_shown && y >= h - KEYBOARD_HEIGHT - KEYBOARD_BAR_HEIGHT && y < h - KEYBOARD_HEIGHT) {
    enum WinId focus = window_focus();
    if (editable(focus)) {
      bool copy = clipboard_can_copy(focus), paste = clipboard_has_text();
      int bar = h-KEYBOARD_HEIGHT-KEYBOARD_BAR_HEIGHT;
      if (focus != WIN_CLIPBOARD_HISTORY && control_contains(keyboard_history_box(w,bar,copy,paste),x,y))
        linux_open_panel(WIN_CLIPBOARD_HISTORY);
      else if (paste && x >= w - 120 && x < w - 10) clipboard_action(true);
      else if (copy && x >= w - 234 && x < w - 124) clipboard_action(false);
    }
    return true;
  }
  if (keyboard_shown && keyboard_tap(x,y,w,h,character,keyboard_accept)) return true;
  if (shell_dock_tap(x,y,w,h)) return true;
  enum WinId focused = window_focus();
  bool log_editing = window_focus() == WIN_TOOL_LOG && tool_log_editor();
  if (windows_press(x, y, window_hit)) {
    if ((focused == WIN_QUICK_LAUNCH || focused == WIN_CLIPBOARD_HISTORY ||
         focused == WIN_CHARACTERS || focused == WIN_THREAD_OPTIONS || focused == WIN_CALCULATOR) &&
        focused != window_focus())
      keyboard_hide();
    if (log_editing && window_focus() != WIN_TOOL_LOG) {
      tool_log_hide_result();
      desktop_discard_input();
      keyboard_hide();
    }
    return true;
  }
  if (desktop_simple() || desktop_mode_menu()) return false;
  struct DockWorkspace area = shell_dock_workspace(w,h);
  int base_x = x-area.x, base_y = y-area.y;
  if (desktop_toolbar_tap(base_x,base_y)) return true;
  return desktop_edit_hit(x, y);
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
  if (mod & MOD_ALT) files_drag_copy(alt);
  if (down && !mod && files_drag_cancel() && key == KEY_ESCAPE) return true;
  if (screenshot_key(key,down,command,shift,alt,ctrl)) {
    context.open = false;
    terminal_scroll_cancel();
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
  if (windows_switcher_key(key,down,alt,shift)) return true;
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
    if (shell_menu_key(key,down)) {
      if (down && (key == KEY_F10 || !shell_menu_active())) panel_activation_key = key;
      return true;
    }
  }
  if (context_key(key,down)) return true;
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
  if (key == KEY_T && ctrl && command && !alt && !shift &&
      window_can_pin(window_focus()) && window_fullscreen_id() == WIN_NONE &&
      !desktop_mode_menu() && !screenshot_selecting()) {
    if (down) {
      windows_title_action(window_focus(),WINDOW_ACTION_PIN);
      panel_activation_key = key;
    }
    return true;
  }
  if (ctrl && command && !alt && !shift && windows_place_key(key,down)) {
    if (down) shell_menu_close();
    return true;
  }
  if (ctrl && command && alt && windows_split_key(key,down,shift)) {
    if (down) shell_menu_close();
    return true;
  }
  enum WinId target = window_focus();
  bool clipboard_modifiers = ctrl || command;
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
    if (!alt && (ctrl != command) && terminal_font_key(key,shift)) return true;
    if (alt && !ctrl && !command && terminal_pane_key(key,shift)) keyboard_hide();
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
      if (key == KEY_ESCAPE) {
        terminal_find_close();
        keyboard_hide();
      } else if (key == KEY_ENTER || key == KEY_KP_ENTER) {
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
  if (target == WIN_FILES && clipboard_modifiers && files_tab_key(key,down,shift)) {
    if (down) keyboard_hide();
    return true;
  }
  if (target == WIN_FILES && files_navigation_key(key,down,key_modifiers & MOD_ALT,command)) return true;
  if (target == WIN_FILES && !files_editor() && ((ctrl && key == KEY_H) ||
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
      ((clipboard_modifiers && key == KEY_I) ||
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
  if (target == WIN_FILES && clipboard_modifiers && !alt && !shift && key == KEY_D &&
      files_can_transfer(FILE_DUPLICATE)) {
    if (down) {
      duplicate_held = true;
      files_transfer(FILE_DUPLICATE);
    }
    return true;
  }
  if (target == WIN_MONITOR && (clipboard_modifiers || (key_modifiers & MOD_ALT)) && key == KEY_F) {
    if (down) monitor_find();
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
  if (target == WIN_FILES && !files_editor() && clipboard_modifiers && !shift && !alt && key == KEY_Z) {
    if (down) files_transfer(FILE_UNDO_RENAME);
    return true;
  }
  if (clipboard_modifiers && (key == KEY_COPY || key == KEY_PASTE) &&
      (editable(target) || (key == KEY_COPY &&
       (target == WIN_MONITOR || (target == WIN_WIFI && net_page == NET_LOOKUP)) && clipboard_can_copy(target)))) {
    if (down) clipboard_action(key == KEY_PASTE);
    return true;
  }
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
      clock_timer_key(key,down,shift,window_get(target)->h-40)) {
    if (down && key == KEY_ESCAPE) panel_activation_key = key;
    return true;
  }
  if (target == WIN_DOCK && !ctrl && !command && !alt && shell_dock_settings_key(key,down,shift)) {
    if (down && key == KEY_ESCAPE) panel_activation_key = key;
    return true;
  }
  if (target == WIN_USAGE && !mod && key == KEY_F5) {
    if (down) usage_request(desktop_conversation_draft());
    return true;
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
  if (target == WIN_TEXT_EDITOR) return alt || text_editor_key(key,down,shift,clipboard_modifiers);
  if (target == WIN_THREAD_OPTIONS) {
    if (mod || ctrl || command || alt) return true;
    if (down) input_caret_reset();
    bool handled = thread_options_key(key,down,shift);
    if (down && !thread_options_editor()) keyboard_hide();
    return handled;
  }
  if (down && editable(target)) input_caret_reset();
  if (key==KEY_F4) { if(down)linux_open_panel(WIN_ACCOUNT); return true; }
  if (window_focus()==WIN_ACCOUNT) {
    if(down && key==KEY_ESCAPE)window_close(WIN_ACCOUNT);
    else if (down && (key == KEY_ENTER || key == KEY_KP_ENTER)) app_view_open_mail_settings();
    return true;
  }
  bool provider_input = window_focus()==WIN_PROVIDER;
  if(provider_input && provider_key(key,down))return true;
  if (window_focus() == WIN_DEVELOPMENT) return development_key(key,down);
  if (window_focus() == WIN_OTA) return ota_view_key(key,down);
  bool install_input=window_focus()==WIN_INSTALL;
  if (install_input && install_view_key(key,down)) return true;
  if (window_focus() == WIN_VOICE && (key == KEY_LEFT || key == KEY_RIGHT)) {
    if (down) {
      speech_rate = bound(speech_rate + (key == KEY_RIGHT ? 5 : -5), 50, 150);
      save_speech_rate();
    }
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
    } else if (key == KEY_ESCAPE) window_close(WIN_DISPLAY);
    else if (key == KEY_ENTER || key == KEY_KP_ENTER || key == KEY_SPACE) {
      display_action(display_focus);
      panel_activation_key = key;
    } else if (key == KEY_TAB || key == KEY_LEFT || key == KEY_RIGHT) {
      unsigned step = key == KEY_LEFT || (key == KEY_TAB && shift) ? DISPLAY_ACTION_COUNT-1 : 1;
      display_focus = (display_focus+step)%DISPLAY_ACTION_COUNT;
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
    const struct Window *p = window_get(target);
    bool editing = tool_log_editor() != NULL;
    bool handled = tool_log_key(key,down,shift,p->w-4,p->h-40);
    if (editing && !tool_log_editor()) keyboard_hide();
    return handled || ctrl || command || alt;
  }
  if (target == WIN_APPS && !app_opened() && clipboard_modifiers && key == KEY_D) {
    if (down) app_pin_selected();
    return true;
  }
  if (target == WIN_APPS && !app_opened() && clipboard_modifiers && !alt && key == KEY_O) {
    if (down) app_pick_import();
    return true;
  }
  if (target == WIN_PLANS) {
    const struct Window *p = window_get(target);
    bool answering = plan_question_open();
    if (plan_evidence_key(key,down,p->w-4,plan_visible_height(p->h-40))) {
      if (answering && (!plan_question_open() || !plan_editor())) keyboard_hide();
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
  if (target == WIN_FILES) {
    if (key == KEY_TAB && !clipboard_modifiers && files_editor_tab(down)) return true;
    if (files_editor() && (key == KEY_ENTER || key == KEY_KP_ENTER)) {
      if (down) keyboard_accept();
      return true;
    }
    if (key == KEY_ESCAPE || !files_editor()) {
      bool handled = files_key(key, down);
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
    bool handled = file_picker_key(key,down,clipboard_modifiers && key == KEY_L);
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
  if (window_focus() == WIN_WIFI && !wifi_setup) {
    if (!down) return true;
    if (net_page == NET_LOOKUP) {
      if (network_lookup_back_key(key)) { hide_network_lookup(); desktop_invalidate(); return true; }
      if (key == KEY_ENTER || key == KEY_KP_ENTER) { keyboard_accept(); return true; }
      if (ctrl || command || alt) return true;
      const struct Window *p = window_get(WIN_WIFI);
      bool handled = network_lookup_key(key,shift,keyboard_content_height(WIN_WIFI,p->h-40));
      if (key == KEY_TAB && !network_lookup_editor()) keyboard_hide();
      return handled;
    }
    if (net_page == NET_SAVED) {
      const struct Window *p = window_get(WIN_WIFI);
      if (!wifi_saved_key(key,p->h-40)) { wifi_saved_close(); net_page = NET_OVERVIEW; desktop_invalidate(); }
      return true;
    }
    if (key == KEY_ESCAPE) {
      if (net_page == NET_OVERVIEW) window_close(WIN_WIFI);
      net_page = NET_OVERVIEW;
    } else if (net_page != NET_OVERVIEW) {
      if (key == KEY_ENTER || key == KEY_KP_ENTER) net_page = NET_OVERVIEW;
    } else if (key == KEY_TAB || key == KEY_RIGHT || key == KEY_LEFT) {
      do {
        if (network_focus < 0) network_focus = key == KEY_LEFT ? 4 : 0;
        else network_focus = (network_focus + (key == KEY_LEFT || (key == KEY_TAB && shift) ? 4 : 1)) % 5;
      } while ((network_focus == 0 && !*network.wifi.name) ||
               (network_focus == 1 && !*network.cable.name));
    } else if (key == KEY_ENTER || key == KEY_KP_ENTER) {
      if (network_focus == 0 && *network.wifi.name) net_page = NET_WIFI;
      if (network_focus == 1 && *network.cable.name) net_page = NET_CABLE;
      if (network_focus == 2) {
        wifi_setup = true;
        wifi_field = WIFI_SSID;
      }
      if (network_focus == 3) show_saved_networks();
      if (network_focus == 4) show_network_lookup();
    }
    desktop_invalidate();
    return true;
  }
  if (window_focus() == WIN_HARDWARE) return hardware_key(key, down);
  if (window_focus() == WIN_GIT_STATUS) return git_view_key(key,down);
  bool bluetooth_input = window_focus() == WIN_BLUETOOTH && bluetooth_editing();
  if (window_focus() == WIN_BLUETOOTH && (!bluetooth_input || key == KEY_ESCAPE))
    return bluetooth_key(key, down);
  if(window_focus()==WIN_VAULT)return vault_view_key(key,down);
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
  if (app_view_key(key,down,ctrl || command))
    return true;
  bool monitor_input=window_focus()==WIN_MONITOR && monitor_editing();
  if(window_focus()==WIN_MONITOR && !monitor_input) {
    const struct Window *p = window_get(WIN_MONITOR);
    return monitor_key(key,down,shift,p->w-4,p->h-40);
  }
  bool wifi_input = window_focus() == WIN_WIFI;
  if (!wifi_input && !monitor_input && !bluetooth_input && !provider_input && !install_input)
    return false;
  if (!down)
    return true;
  if (key == KEY_ESCAPE) {
    keyboard_hide();
    wifi_field = WIFI_NO_FIELD;
    memset(pass, 0, sizeof pass);
    return true;
  }
  if (key == KEY_TAB) {
    if(provider_input){provider_end_edit();keyboard_hide();}
    else if(monitor_input){if(!monitor_next())keyboard_hide();}
    else if(wifi_input) wifi_field = wifi_field == WIFI_SSID ? WIFI_PASSWORD : WIFI_SSID;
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
  if (!browser_drag_allowed()) browser_pointer_cancel();
  vault_view_poll(); browser_poll(); monitor_poll(); hardware_poll(); files_poll();
  app_view_poll();
  static uint64_t next;
  uint64_t t = hal.millis();
  if (linux_context_menu_active()) {
    bool redraw = scroll_bar_tick(&context.root.scroll,t);
    if (context.group && scroll_bar_tick(&context.child.scroll,t)) redraw = true;
    if (redraw) desktop_invalidate();
  }
  shell_menu_tick(t);
  windows_switcher_tick(t);
  files_scroll_tick(t);
  file_picker_tick(t);
  media_view_tick(t);
  text_editor_tick(t);
  terminal_scroll_tick(t);
  tool_log_tick(t);
  quick_launch_tick(t);
  clipboard_view_tick(t);
  character_view_tick(t);
  calculator_tick(t);
  notification_view_tick(t);
  if (conversation_context.deadline && t >= conversation_context.deadline) {
    conversation_context.deadline = 0;
    if (window_content_visible(WIN_USAGE)) desktop_invalidate();
  }
  plan_evidence_tick(t);
  reply_question_tick(t);
  hardware_scroll_tick(t);
  git_view_tick(t);
  monitor_scroll_tick(t);
  app_scroll_tick(t);
  development_poll();
  ota_view_poll(t);
  const struct Window *panel = window_get(WIN_WIFI);
  bool visible = panel->open && !panel->minimized;
  network_lookup_poll(panel->open && net_page == NET_LOOKUP && !screen_guard_active(),t);
  wifi_saved_poll(visible && net_page == NET_SAVED && !screen_guard_active(),t);
  bool scan = visible && wifi_setup;
  bool wifi_live = wifi_query_poll(scan,t,wifi_event);
  if (netpage*6>=nnet) netpage=nnet?(nnet-1)/6:0;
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
  if (window_get(WIN_INSTALL)->open) install_view_poll();
  windows_refresh_loading(t);
  char raw[160] = "", data[96] = "", timebuf[32] = "", batbuf[24] = "";
  static uint64_t sample_at;
  bool details = visible && !wifi_setup;
  bool change = false;
  static bool had_details;
  bool needs_details = details && !had_details;
  had_details = details;
  if (network_changed() || needs_details || t >= sample_at) {
    change = refresh_network(details);
    sample_at = t + (details ? 2000 : 15000);
  }
  struct WifiRadio radio;
  bool radio_ready = details && net_page == NET_WIFI && network.wifi.carrier &&
      linux_screen_awake() && !screen_guard_active() && window_content_visible(WIN_WIFI) &&
      network_wifi_radio(network.wifi.name,linux_retention_ms()/1000,&radio);
  if (radio_ready && memcmp(&wifi_radio,&radio,sizeof radio)) {
    memcpy(&wifi_radio,&radio,sizeof radio);
    change = true;
  }
  change |= wifi_radio_ready != radio_ready;
  wifi_radio_ready = radio_ready;
  status_line(raw, sizeof raw);
  wifi_service_scanning = !wifi_live && !strcmp(raw, "scanning");
  wifi_ready = network.wifi.carrier && !strncmp(raw, "online ", 7);
  wifi_joining = !strcmp(raw, "joining") || !strcmp(raw, "dhcp");
  int db = 0;
  FILE *signal_file = wifi_ready ? fopen("/run/agenticos-wifi/signal", "r") : NULL;
  if (signal_file) {
    if (fscanf(signal_file, "%d", &db) != 1 || db >= 0 || db < -127) db = 0;
    fclose(signal_file);
  }
  change |= db != signal_db;
  signal_db = db;
  signal_bars = !db ? 0 : db >= -60 ? 3 : db >= -75 ? 2 : 1;
  if (wifi_ready) {
    char name[33] = "";
    wifi_name(raw + 7, name);
    snprintf(data, sizeof data, "%s · %.60s", tr(T_connected), name);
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
  if (localtime_r(&epoch, &tm))
    strftime(timebuf, sizeof timebuf, "%H:%M", &tm);
  char level[16], state[sizeof battery_status];
  linux_battery_sample(t, level, sizeof level, power_open ? state : NULL, sizeof state);
  if (power_open) change |= update_text(battery_status, sizeof battery_status, state);
  int value;
  if (sscanf(level, "%d", &value) == 1 && value >= 0 && value <= 100)
    snprintf(batbuf, sizeof batbuf, "%d%%", value);
  int volume=linux_volume_sample(t);
  change |= volume != display_volume;
  display_volume = volume;
  change |= update_text(wifi_state, sizeof wifi_state, data);
  const struct Window *display = window_get(WIN_DISPLAY);
  if (display->open && !display->minimized && brightness_offset < 0) {
    int level = linux_brightness();
    change |= level != display_brightness;
    display_brightness = level;
  }
  change |= update_text(clock_value, sizeof clock_value, timebuf);
  change |= update_text(battery, sizeof battery, batbuf);
  if (scan && !wifi_live) {
    char nearby[64][33] = {{0}};
    int n = 0;
    FILE *f = fopen("/run/agenticos-wifi/networks", "r");
    if (f) {
      char entry[160];
      while (n < 64 && fgets(entry, sizeof entry, f)) {
        entry[strcspn(entry, "\r\n")] = 0;
        if (wifi_name(entry, nearby[n]))
          n++;
      }
      fclose(f);
    }
    if (n != nnet || memcmp(nearby, networks, sizeof nearby)) {
      memcpy(networks, nearby, sizeof nearby);
      nnet = n;
      if (netpage * 6 >= nnet)
        netpage = nnet ? (nnet - 1) / 6 : 0;
      change = true;
    }
  }
  if (submitted_at && (wifi_ready || wifi_joining ||
                       !strcmp(raw, "wrong_key") || t - submitted_at > 5000)) {
    submitted_at = 0;
    notice[0] = 0;
    change = true;
  }
  if (wifi_ready && first_wifi) {
    first_wifi = false;
    remember_setup();
    change = true;
  }
  if (change)
    desktop_invalidate();
}
void linux_status_draw(int w) {
  if (screen_guard_active()) { shell_draw_locked_bar(w); return; }
  shell_draw_bar(w, clock_value, network.wifi.carrier,
                 network.wifi.carrier ? signal_bars : network.cable.carrier ? 1 : -1,
                 battery[0] ? atoi(battery) : -1,display_volume);
}
