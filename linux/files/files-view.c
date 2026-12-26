#define _GNU_SOURCE
#include "files-view.h"
#include "../apps/app-review.h"
#include "../shell/desktop-open.h"
#include "../apps/media-view.h"
#include "../apps/text-editor.h"
#include "../input/clipboard.h"
#include "../terminal/terminal.h"
#include "../sharing/remote-viewer.h"
#include "../android/android-icon.h"
#include "../ui/collection.h"
#include "file-info.h"
#include "../ui/font.h"
#include "file-picker.h"
#include "file-wire.h"
#include "../apps/svn-view.h"
#include "../apps/git-view.h"
#include "../shell/hotplug.h"
#include "../display/host-display.h"
#include "../apps/print-view.h"
#include "../ui/input-text.h"
#include "../input/keyboard.h"
#include "../monitor/monitor-view.h"
#include "../shell/power.h"
#include "../shell/shell-menu.h"
#include "strings.h"
#include "../ui/surface.h"
#include "../ui/tab-strip.h"
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <sys/random.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/epoll.h>
#include <sys/inotify.h>
#include <sys/mman.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

enum { PAGE = 24, ROW = 32, TOP = 76, OUTPUT_BYTES = 64 * 1024, NAME = 256 };
enum { USAGE_OUTPUT_BYTES = USAGE_RANK_LIMIT*(5*(PATH_MAX+NAME)+96)+256+USAGE_TYPE_OUTPUT_BYTES };
enum { USAGE_GROUP_OUTPUT_BYTES = USAGE_OUTPUT_BYTES+64+2*USAGE_RANK_LIMIT*(5*PATH_MAX+80)+(USAGE_AGE_LIMIT+USAGE_TYPE_LIMIT+USAGE_SIZE_LIMIT)*(96+USAGE_AGE_RANK_LIMIT*(5*PATH_MAX+80)) };
enum {
  BROWSER_TOOLBAR_Y = 8, BROWSER_TOOLBAR_PITCH = CONTROL_QUICK_WIDTH+CONTROL_QUICK_GAP,
  BROWSER_PATH_Y = BROWSER_TOOLBAR_Y, BROWSER_PATH_HEIGHT = 34,
  BROWSER_OPTIONS_Y = BROWSER_PATH_Y+BROWSER_PATH_HEIGHT+8,
  BROWSER_HEADER_Y = BROWSER_OPTIONS_Y+38,
  DIRECTORY_TOP = BROWSER_HEADER_Y+30, TRASH_HEADER_Y = 93,
  SEARCH_SELECTION_Y = 48, SEARCH_TOP = SEARCH_SELECTION_Y+CONTROL_QUICK_HEIGHT+8,
  SELECTION_GUTTER = 26,
};
enum { PREVIEW_TOP = 52, PREVIEW_EDGE = 18, PREVIEW_FOOT = 56, IMAGE_W = 1600, IMAGE_H = 1200 };
enum { HEX_BYTES = 256, HEX_ROW = 22, HEX_TOP = 112 };
enum Request { LIST, REVEAL_ITEM, PREFIX_ITEM, RESOLVE_LINK_TARGET, TAG_READ, TAG_CHANGE, TAG_BATCH_READ, TAG_BATCH_CHANGE, MOUNT_LOCATION, NETWORK_LOCATION, MOUNT_VOLUME, UNMOUNT_VOLUME, FOLDERS, PREVIEW, PREVIEW_MATCH, OPEN_ITEM, OPEN_HANDLERS, SAVE_DEFAULT_APP, IMAGE_NEIGHBOR, ADJACENT_PAGE, CHANGE, CREATE_FILE, PASTE_IMAGE, COPY_ITEM, MOVE_ITEM, TRASH_LIST,
               TRASH_LIST_FOR_EMPTY, TRASH_FILTER, TRASH_ITEM, TRASH_EMPTY, RESTORE_ITEM, SEARCH_FILES, INFO_ITEM, INFO_SELECTION, INFO_ACL, INFO_XATTRS, INFO_MODE_CHANGE, INFO_GROUP_CHOICES, INFO_GROUP_CHANGE, INFO_USAGE, INFO_DUPLICATES, INFO_CHECKSUM, INFO_COMPARE, INFO_TEXT_DIFF, INFO_USERS, INFO_VOLUME_USERS, ZIP_LIST, ZIP_PACK, ZIP_UNPACK, ZIP_MEMBER, ZIP_VERIFY,
               FAVORITES, RECENT_TOUCH, RECENT_CLEAR, SAVED_SEARCH_LIST, SAVED_SEARCH_ADD, SAVED_SEARCH_REMOVE,
               SELECT_NAMES, BATCH_COPY, BATCH_MOVE, BATCH_TRASH, BATCH_RESTORE, BATCH_DROP, BATCH_DUPLICATE, BATCH_SYMLINK, BATCH_GROUP,
               RENAME_PLAN, BATCH_RENAME, RENAME_HISTORY_STATUS, RENAME_HISTORY_APPLY, HEX_PAGE, EXPORT_IMAGE,
               DEFAULT_APP_QUERY, DEFAULT_APP_RESET, TABLE_PREVIEW, CREATE_MANIFEST };
static bool folder_scan_request(enum Request request) {
  return request == INFO_USAGE || request == INFO_DUPLICATES;
}
static bool batch_creates_sibling(enum Request request) {
  return request == BATCH_DUPLICATE || request == BATCH_SYMLINK;
}
static bool transfer_request(enum Request request) {
  return request == COPY_ITEM || request == MOVE_ITEM || request == BATCH_COPY ||
         request == BATCH_MOVE || request == BATCH_DROP || request == BATCH_DUPLICATE || request == BATCH_GROUP ||
         request == ZIP_PACK || request == ZIP_MEMBER || request == ZIP_VERIFY || request == EXPORT_IMAGE ||
         request == CREATE_MANIFEST;
}
static bool tracked_transfer(enum Request request) {
  return request == COPY_ITEM || request == MOVE_ITEM || request == BATCH_COPY ||
         request == BATCH_MOVE || request == BATCH_DROP;
}
static bool batch_request(enum Request request) {
  return request == BATCH_COPY || request == BATCH_MOVE || request == BATCH_TRASH ||
         request == BATCH_RESTORE || request == BATCH_DROP || request == BATCH_GROUP ||
         batch_creates_sibling(request) || request == BATCH_RENAME;
}
static bool background_request(enum Request request) {
  return transfer_request(request) || batch_request(request) || request == ZIP_UNPACK;
}
enum View { BROWSER, TEXT, IMAGE, PREVIEW_ITEM, OPEN_WITH, NEW_FOLDER, NEW_FILE, GROUP_FOLDER, RENAME, LOCATION_FORM, PREFIX_FORM, TRASH, TRASH_SEARCH_FORM, SEARCH_FORM, SEARCH_RESULTS, SAVED_SEARCHES, SAVE_SEARCH_FORM,
            PROPERTIES, ZIP_CONTENT, RENAME_FORM, RENAME_RESULTS, HEX_PREVIEW, TAG_EDITOR, TAG_SEARCH, PATH_LEVELS,
            IMAGE_EXPORT, DEFAULT_APPS, TABLE_VIEW };
enum ImageExportChoice { EXPORT_BACK, EXPORT_PNG, EXPORT_JPEG, EXPORT_WEBP, EXPORT_ORIGINAL, EXPORT_1920, EXPORT_1024,
                         EXPORT_NEXT, EXPORT_CHOICES };
struct ImageExportView {
  enum ImageExportChoice format, size, focus;
  uint64_t width, height;
};
enum FileConfirmation { CONFIRM_NONE, CONFIRM_TRASH, CONFIRM_UNMOUNT, CONFIRM_MOUNT, CONFIRM_RENAME_HISTORY, CONFIRM_DROP_FILES, CONFIRM_DROP_CLIP };
enum ConfirmationFocus { CONFIRM_CANCEL_BUTTON, CONFIRM_READ_ONLY, CONFIRM_ACCEPT_BUTTON };
enum SearchAction { SEARCH_STAY, SEARCH_BACK, SEARCH_EDIT, SEARCH_EDIT_CONTENT, SEARCH_OPEN, SEARCH_OPEN_WITH, SEARCH_PEEK, SEARCH_LOCATE, SEARCH_INFO, SEARCH_LINK_TARGET };
enum ScrollTarget { SCROLL_NONE, SCROLL_FILES, SCROLL_TREE };
enum { DROP_SCROLL_EDGE = ROW/3, DROP_SCROLL_DELAY_MS = 280, DROP_SCROLL_STEP_MS = 100 };
enum SortColumn { SORT_NAME, SORT_KIND, SORT_SIZE, SORT_MODIFIED, SORT_COLUMNS, SORT_ALLOCATED };
static const char *const file_sort_fields[] = {"name","kind","size","modified",[SORT_ALLOCATED]="allocated"};
enum NavigationButton { NAV_BACK, NAV_FORWARD, NAV_PARENT, NAV_BUTTONS };
enum ListFormat { LIST_LEGACY, LIST_DETAILS, LIST_BADGES, LIST_TRASH };
enum ListingAPI { LISTING_UNCHECKED, LISTING_LEGACY, LISTING_SORTED, LISTING_VISIBILITY, LISTING_TAGS };
enum { TAG_COUNT = 7 };
#define TAG_COLOR(name, rgb) {#name, T_files_tag_##name, rgb, "-tag:" #name}
static const struct { const char *key; unsigned title; uint32_t color; const char *filter; } tag_colors[TAG_COUNT] = {
  TAG_COLOR(red,0xe44554), TAG_COLOR(orange,0xe68218), TAG_COLOR(yellow,0xd7a611),
  TAG_COLOR(green,0x39a269), TAG_COLOR(blue,0x2b81de), TAG_COLOR(purple,0x8e66cb), TAG_COLOR(gray,0x767e8c)
};
#undef TAG_COLOR
enum TrashAPI { TRASH_UNCHECKED, TRASH_SINGLE, TRASH_MULTIPLE, TRASH_DESTINATION };
enum { TREE_LIMIT = 512, FAVORITES_LIMIT = 32, HISTORY_LIMIT = 32 };
enum { VOLUME_LIMIT = 128 };
enum { SELECTION_LIMIT = 1024 };
struct FileOrder { enum SortColumn column; bool descending; };
struct ListingOptions { struct FileOrder order; enum ListingAPI api; bool show_hidden; };
struct FileColumns { int edge[SORT_COLUMNS+1]; };
struct DirectoryVisit { char *path; size_t top; };
struct PathLevels { size_t count, top, selected, visible; };
struct Entry {
  char kind;
  uint8_t tags;
  char name[NAME], label[NAME * 3];
  char original[512], date[20];
  char modified[32];
  unsigned long long size;
};
enum { THUMB_EDGE = 48, THUMB_PIXELS = THUMB_EDGE*THUMB_EDGE, THUMB_TIMEOUT_MS = 10000 };
struct Thumbnail {
  char name[NAME], modified[32];
  uint64_t size;
  uint8_t w, h;
  bool ready;
};
static struct {
  struct Thumbnail entries[PAGE];
  char folder[PATH_MAX];
  uint32_t *pixels;
  uint64_t deadline;
  size_t page, used;
  unsigned edge, count, next;
  pid_t child;
  int stream;
  uint8_t order[PAGE], record[2+THUMB_PIXELS*sizeof(uint32_t)];
} thumbnails = {.stream=-1};
struct Found {
  char *name, *folder;
  char kind;
  uint64_t line;
  char *path;
};
struct ImagePreview {
  uint32_t *pixels;
  size_t used, length;
  unsigned width, height, source_width, source_height;
  struct {
    unsigned index, count, glyphs;
    char family[129], style[129];
    bool outlines;
  } font;
  struct {
    unsigned number, count;
    char revision[128];
    uint32_t *filtered;
    unsigned filtered_w, filtered_h;
  } pdf;
};
struct HexPreview {
  uint64_t offset, total;
  size_t count;
  int top, columns, visible;
  char revision[128];
  uint8_t data[HEX_BYTES];
  bool ready, editing, stale;
};
struct FolderNode {
  char *name, *path;
  size_t next;
  int depth;
  unsigned title;
  bool expanded;
};
enum SidebarFocus { SIDEBAR_NONE, SIDEBAR_TRASH, SIDEBAR_TREE, SIDEBAR_FAVORITE, SIDEBAR_VOLUME };
enum { SIDEBAR_NO_ROW = -2, SIDEBAR_TRASH_ROW = -1 };
struct Favorite { char *path, *label; };
enum FileSearchMode { SEARCH_NAMES, SEARCH_TEXT, SEARCH_CRITERIA, SEARCH_MODES };
static const struct {
  const char *key, *operation;
  unsigned title, placeholder, empty, partial;
  enum Icon icon;
} search_modes[SEARCH_MODES] = {
  [SEARCH_NAMES] = {"name","search",T_files_search_name_mode,T_files_search_name,
                    T_files_search_empty,T_files_search_partial,IC_FILE},
  [SEARCH_TEXT] = {"content","search-content",T_files_search_content_mode,T_files_search_content,
                   T_files_search_content_empty,T_files_search_content_partial,IC_SEARCH},
  [SEARCH_CRITERIA] = {"criteria","search-filtered",T_files_search_criteria_mode,T_files_search_criteria_example,
                       T_files_search_criteria_empty,T_files_search_partial,IC_SETTINGS},
};
static const char search_criteria_examples[] = "kind:file · kind:folder · kind:link · ext:pdf";
static const char search_metadata_examples[] = "size:1MiB..10MiB · modified:2026-12-01..";
static const char *const text_search_keys[] = {"content","content-case","content-regex","content-regex-case","content-word","content-word-case"};

static int text_options_from_key(const char *key) {
  for (unsigned i = 0; key && i < sizeof text_search_keys/sizeof *text_search_keys; ++i)
    if (!strcmp(key,text_search_keys[i])) return (int)i;
  return -1;
}

static enum FileSearchMode search_mode_from_key(const char *key) {
  if (text_options_from_key(key) >= 0) return SEARCH_TEXT;
  for (enum FileSearchMode mode = SEARCH_NAMES; key && mode < SEARCH_MODES; ++mode)
    if (!strcmp(key,search_modes[mode].key)) return mode;
  return SEARCH_MODES;
}

enum { SAVED_SEARCH_LIMIT = 32, SAVED_SEARCH_NAME = 97, SAVED_SEARCH_SCOPE = 260 };
struct SavedSearch {
  char name[SAVED_SEARCH_NAME], scope[SAVED_SEARCH_SCOPE];
  enum FileSearchMode mode;
};
struct SavedSearchList {
  struct SavedSearch entries[SAVED_SEARCH_LIMIT];
  int count, selected, top, visible;
};
struct Volume { uint64_t id; char *path, *label, *token; bool network; };
struct ZipEntry {
  uint64_t size, compressed;
  char *name;
  char kind;
};
struct ZipView {
  char *path, *name, *data;
  char revision[128];
  struct ZipEntry rows[PAGE];
  size_t first, total, selected;
  int top, count, visible;
  bool quick_preview, legacy;
};
enum RenameMode { RENAME_PREFIX, RENAME_SUFFIX, RENAME_REPLACE, RENAME_NUMBER, RENAME_EXTENSION, RENAME_STRIP_PREFIX, RENAME_STRIP_SUFFIX, RENAME_DATE, RENAME_MODES };
enum { RENAME_START = 1, RENAME_SEPARATOR = 2, RENAME_FOCUS_POSITION = 3, RENAME_DATE_SOURCE, RENAME_DATE_FORMAT };
enum { DATE_ISO, DATE_COMPACT, DATE_TIME, DATE_FORMATS };
static const char *const rename_formats[DATE_FORMATS] = {"iso","compact","datetime"};
struct RenameRow { char *old, *new; char state; };
struct RenameDraft {
  char input[2][PATH_MAX], extension[PATH_MAX], token[65];
  char number_start[PATH_MAX], separator[PATH_MAX];
  struct RenameRow *rows;
  int count, expected, changes, blocked, top, visible, focus;
  enum RenameMode mode;
  bool ready, accept_focused, number_before, date_before, date_created;
  int date_format;
};
enum FileHandler { HANDLER_PREVIEW, HANDLER_TEXT, HANDLER_DOCUMENT, HANDLER_MEDIA, HANDLER_PAINT,
                   HANDLER_SPREADSHEET, HANDLER_OFFICE, HANDLER_TABLE, HANDLER_SYSTEM, FILE_HANDLERS };
static const struct { char code; const char *id; unsigned title; enum Icon icon; } file_handlers[FILE_HANDLERS] = {
  [HANDLER_PREVIEW] = {'p',"preview",T_files_open_with_preview,IC_VISIBILITY},
  [HANDLER_TEXT] = {'t',"text-editor",T_text_title,IC_NEW},
  [HANDLER_DOCUMENT] = {'d',"document-editor",T_files_open_with_document,IC_FILE},
  [HANDLER_MEDIA] = {'m',"media-player",T_media_title,IC_PLAY},
  [HANDLER_PAINT] = {'a',"paint",T_paint_title,IC_IMAGE},
  [HANDLER_SPREADSHEET] = {'L',"spreadsheet",T_files_open_with_spreadsheet,IC_GRID_VIEW},
  [HANDLER_OFFICE] = {'E',"office",T_files_open_with_office,IC_FILE},
  [HANDLER_TABLE] = {'1',"table",T_files_open_with_table,IC_GRID_VIEW},
  [HANDLER_SYSTEM] = {'s',"system",T_files_default_app_system,IC_SETTINGS},
};
struct FileChooser {
  char *path;
  enum View return_view;
  enum FileHandler choices[FILE_HANDLERS];
  enum FileHandler current, pending;
  char extension[NAME*3];
  bool setting_default, by_extension;
  int count, focus;
};
enum DefaultAppFocus { DEFAULT_EXT, DEFAULT_CHOOSE, DEFAULT_CHANGE, DEFAULT_RESET, DEFAULT_FOCUS_COUNT };
struct DefaultAppSettings {
  char queried[NAME*3+2];
  enum FileHandler handler;
  enum DefaultAppFocus focus;
  unsigned choices;
  bool ready, query_choices;
};
struct FileTransferProgress {
  uint64_t done, total, copied, size;
  bool stopping, pausable, paused;
  char pending;
};
enum { TRANSFER_HISTORY = 8, TRANSFER_VISIBLE = 16 };
struct TransferRecord {
  uint64_t id;
  unsigned title, error, done, failed;
  char folders[2*NAME+8];
};
static struct {
  struct TransferRecord history[TRANSFER_HISTORY];
  size_t count, first, shown;
  uint64_t serial, selected, rendered[TRANSFER_VISIBLE];
  struct ScrollBarInput scroll;
} transfer_view;
struct DirectoryWatch {
  struct Picked replaced;
  uint64_t due;
  int id;
  bool reset_selection, target_lost;
};
struct FolderTransfer {
  struct Files *tab;
  enum Request request;
  char *directory;
  struct Picked items;
};
enum { TABLE_ROWS = 128, TABLE_COLUMNS = 24, TABLE_CELL_BYTES = 192, TABLE_ROW_HEIGHT = 27 };
struct TablePreview {
  uint16_t offsets[TABLE_ROWS][TABLE_COLUMNS];
  int rows, columns, top, left, visible_rows, visible_columns, row, col;
  unsigned limits;
  char data[];
};
struct Files {
  bool airdrop, tab_pinned;
  char tab_id[17];
  uint64_t last_visit;
  struct Files *closed_next;
  pid_t child;
  int stream;
  bool wake_registered;
  char dir[PATH_MAX], path_label[PATH_MAX * 3], input[PATH_MAX], selected_path[PATH_MAX];
  char search_query[PATH_MAX], search_folder[NAME * 3];
  char trash_query[DESKTOP_EDIT_BYTES];
  char *search_filter, *search_filter_input;
  bool search_filter_focused;
  int date_preset_index, type_preset_index, tag_preset_index, trash_date_index;
  enum { DATE_MODIFIED, DATE_ACCESSED, DATE_CREATED, DATE_FIELD_COUNT } date_field;
  bool allocated_sizes, exclude_tags;
  enum { PRESET_DATE, PRESET_SIZE, PRESET_TYPE, PRESET_TAG } preset_page;
  char saved_search_name[SAVED_SEARCH_NAME];
  char preview_label[NAME * 3];
  char output[OUTPUT_BYTES];
  char *package_output;
  size_t package_capacity;
  struct Entry entries[PAGE];
  struct Found *matches;
  struct SavedSearchList *saved_searches;
  struct FileInfo *info;
  struct ZipView *zip;
  struct RenameDraft *rename_draft;
  struct FileChooser chooser;
  struct DefaultAppSettings defaults;
  struct Picked picked, pending_picks;
  struct DirectoryWatch watch;
  struct FileTransferProgress progress;
  struct TransferRecord transfer;
  struct FolderTransfer *folder_transfer;
  char *batch_source, *batch_target;
  char anchor[NAME];
  int expected_picks, batch_count, batch_done, batch_failed, rename_skipped;
  unsigned batch_error;
  bool batch_report, batch_selection, batch_on_mount, batch_clipboard_cut, refresh_listing, disposed;
  char rename_history_id[33];
  unsigned rename_history_count;
  bool redo_rename;
  unsigned rename_result_label;
  struct ImagePreview image;
  struct ImageExportView image_export;
  struct HexPreview hex;
  struct TablePreview *table_preview;
  size_t bytes, start, total;
  size_t list_offset, search_return_top;
  uint64_t last_pick, transfer_revision, trash_revision, recent_revision, trash_removed, trash_errors, editor_session;
  int reader_zoom, pan_x, pan_y;
  bool turn_failed;
  bool page_edit, zoom_menu;
  int zoom_cursor;
  uint64_t page_target;
  int count, selection, selection_cursor, top, visible, icon_columns, text_scroll, text_end, text_page_lines, preview_w, preview_h;
  size_t pending_pick;
  bool pending_extend;
  int range_endpoint;
  bool selection_mode;
  enum FilePresentation icon_view;
  unsigned notice, list_notice, preview_line;
  char tag_token[48];
  enum View tag_return;
  uint8_t tag_mask;
  int tag_focus;
  struct BatchTags {
    char token[65];
    unsigned counts[TAG_COUNT], changed, unchanged, failed;
    bool active, removing, reported;
  } batch_tags;
  bool finished, truncated, request_cancelled, home_request, auto_measure;
  bool search_stopped, search_done, search_limited, search_partial, search_edit_results, search_preview;
  enum FileSearchMode search_mode, result_mode;
  unsigned search_options, result_options;
  bool recent_results;
  bool tag_search_results, search_timed_out;
  bool search_show_hidden, saved_search_wait;
  bool search_from_trash, tree_refresh, show_hidden;
  bool trash_empty_supported, picked_from_trash, mount_read_only, trash_report;
  enum ConfirmationFocus confirm_focus;
  enum TrashAPI trash_request;
  uint64_t unmount_id;
  bool unmount_from_monitor;
  char mount_token[65];
  enum FileConfirmation confirmation;
  int match_count, match_capacity;
  int tree_parent, tree_after;
  struct ScrollBarInput main_scroll;
  enum ScrollTarget scroll_target;
  size_t scroll_goal;
  bool scroll_pending;
  char search_kind, preview_kind;
  enum SearchAction after_search;
  char *text, *preview_path, *list_path, *search_path, *pending_open, *lost_volume;
  bool pending_preview;
  enum Request request;
  enum View view, info_return, zip_return, form_return;
  struct FileOrder order, search_sort;
  struct ListingOptions list_options;
  struct DirectoryVisit history[HISTORY_LIMIT];
  int history_count, history_index, history_target;
  struct PathLevels levels;
};
static struct Files *files, *tabs[FILE_TABS], *closed_tabs;
static struct Files *readers[2];
static bool reader_load(unsigned id,const char *path);
static bool reader_adopt(void);
int files_reader_fd(unsigned slot) {
  return slot<2 && readers[slot] ? readers[slot]->stream : -1;
}
static int background_events = -1;
static size_t background_streams;
static struct Files *context_tab;
static int tab_count, active_tab, tab_start;
static struct {
  int from, to, x, y;
  bool moved;
} tab_drag = {.from=-1,.to=-1};
static struct {
  pid_t child;
  int stream;
  char result;
  bool save;
} layout_job = {.stream=-1};
struct ClosedFileTab {
  char tab_id[17];
  char *directory;
  size_t top;
  struct FileOrder order;
  bool show_hidden, trash;
  enum FilePresentation icon_view;
};
static struct ClosedFileTab closed_locations[FILE_TABS];
static size_t closed_count;
// 選單以開啟時的 ID 為準。其他操作改動清單時，不可用原列號還原不同位置。
static char history_ids[FILE_TABS][17];
static int history_rows;
static int directory_events = -1;
enum { COLUMN_FRACTION = 10000, COLUMN_GRAB = 6 };
static int column_fractions[SORT_COLUMNS-1];
static struct {
  struct Files *tab;
  int boundary, width, start, preview, x;
  bool moved;
} column_drag;
static struct {
  struct Files *tab;
  int boundary, x;
  uint64_t at;
} column_click;
static struct {
  struct Files *tab;
  char name[NAME];
  char destination[PATH_MAX];
  int origin_x, origin_y, x, y;
  struct ControlRect target;
  enum ScrollTarget scroll_pane;
  int scroll_direction;
  uint64_t scroll_at, mount;
  bool active, copy, paging, needs_frame;
} transfer_drag;
static struct {
  struct FolderNode *tree;
  struct Files *tree_reader;
  char *home;
  struct Favorite favorites[FAVORITES_LIMIT];
  char menu_path[PATH_MAX], menu_label[NAME * 3];
  uint64_t trash_revision, recent_revision, menu_volume;
  int tree_count, tree_top, menu_tree_index, favorite_count;
  struct {
    enum SidebarFocus kind;
    int tree_index;
    uint64_t volume;
    char path[PATH_MAX];
  } sidebar;
  struct ScrollBarInput tree_scroll;
  enum ListingAPI listing_api;
  enum TrashAPI trash_api;
  bool tree_dirty, tree_show_hidden, menu_protected, menu_shortcut, menu_trash, favorites_checked, favorites_usable;
} workspace = {.menu_tree_index=-1};
static struct {
  struct Volume items[VOLUME_LIMIT];
  int count, watch, hotplug, stream;
  pid_t child;
  char *snapshot;
  size_t bytes;
  bool more, watching, refresh, complete, legacy;
} volumes = {.watch=-1,.hotplug=-1,.stream=-1};
enum { SEARCH_LIMIT = 512 };

int files_fd(void) { return files ? files->stream : -1; }
int files_background_fd(void) { return background_events; }
bool files_background_pending(void) {
  for (int i = 0; i < tab_count; ++i)
    if (tabs[i]->child > 0 && background_request(tabs[i]->request) && !tabs[i]->wake_registered) return true;
  for (const struct Files *tab = closed_tabs; tab; tab = tab->closed_next)
    if (background_request(tab->request) && !tab->wake_registered) return true;
  return false;
}
int files_thumbnail_fd(void) { return thumbnails.stream; }
bool files_thumbnail_pending(void) { return thumbnails.child > 0; }
int files_watch_fd(void) { return directory_events; }
bool files_image_visible(void) {
  return files && (files->view == IMAGE || (files->view == BROWSER && files->icon_view));
}

static void close_thumbnail_stream(bool cancel) {
  if (thumbnails.stream < 0) return;
  close(thumbnails.stream);
  thumbnails.stream = -1;
  if (cancel && thumbnails.child > 0) kill(thumbnails.child,SIGTERM);
  thumbnails.used = 0;
}

static void cancel_thumbnails(void) {
  close_thumbnail_stream(true);
  for (unsigned i = thumbnails.next; i < thumbnails.count; ++i)
    thumbnails.entries[thumbnails.order[i]].name[0] = 0;
  thumbnails.count = thumbnails.next = 0;
}

static void clear_thumbnails(void) {
  cancel_thumbnails();
  linux_image_detach(thumbnails.pixels);
  free(thumbnails.pixels);
  thumbnails.pixels = NULL;
  thumbnails.folder[0] = 0;
  memset(thumbnails.entries,0,sizeof thumbnails.entries);
}

static bool thumbnail_cached_name(const char *name) {
  for (unsigned i = 0; i < PAGE; ++i)
    if (!strcmp(name,thumbnails.entries[i].name)) return true;
  return false;
}

static bool preview_view(void) {
  return files->view == IMAGE || files->view == TEXT || files->view == PREVIEW_ITEM ||
         files->view == HEX_PREVIEW || files->view == TABLE_VIEW;
}

static bool decoding_preview(void) {
  return files->request == PREVIEW || files->request == PREVIEW_MATCH || files->request == OPEN_ITEM;
}

static void notify(unsigned message) {
  files->notice = message;
  desktop_invalidate();
}

static bool tab_lists_folder(const struct Files *tab, const char *directory) {
  return tab->view == BROWSER && !strcmp(tab->dir,directory) &&
         (!tab->list_path || !strcmp(tab->list_path,directory));
}

static void queue_folder_refresh(const char *directory, const struct Files *except) {
  for (int i = 0; i < tab_count; ++i) {
    struct Files *tab = tabs[i];
    if (tab != except && tab_lists_folder(tab,directory)) tab->refresh_listing = true;
  }
  desktop_invalidate();
}

static void watch_background_stream(struct Files *tab) {
  if (!background_request(tab->request)) return;
  if (background_events < 0) background_events = epoll_create1(EPOLL_CLOEXEC);
  if (background_events < 0) return;
  struct epoll_event event = {.events=EPOLLIN};
  if (!epoll_ctl(background_events,EPOLL_CTL_ADD,tab->stream,&event)) {
    tab->wake_registered = true;
    ++background_streams;
  } else if (!background_streams) {
    close(background_events);
    background_events = -1;
  }
}

static void close_file_stream(struct Files *tab) {
  if (tab->stream < 0) return;
  if (tab->wake_registered) {
    epoll_ctl(background_events,EPOLL_CTL_DEL,tab->stream,NULL);
    tab->wake_registered = false;
    if (!--background_streams) {
      close(background_events);
      background_events = -1;
    }
  }
  close(tab->stream);
  tab->stream = -1;
}

static void end_stream(void) {
  close_file_stream(files);
}

static char *take_pending_open(void) {
  char *path = files->pending_open;
  files->pending_open = NULL;
  return path;
}

static void clear_matches(void) {
  for (int i = 0; i < files->match_count; i++) free(files->matches[i].path);
  free(files->matches);
  files->matches = NULL;
  files->match_count = files->match_capacity = 0;
}

static void free_picks(struct Picked *items) {
  for (int i = 0; i < items->count; ++i) free(items->names[i]);
  free(items->names);
  *items = (struct Picked){0};
}

static void clear_selection(void) {
  free_picks(&files->picked);
  files->anchor[0] = 0;
  files->selection = -1;
  files->last_pick = 0;
}

static int pick_index(const struct Picked *items, const char *name) {
  for (int i = 0; i < items->count; ++i)
    if (!strcmp(items->names[i],name)) return i;
  return -1;
}

static bool add_pick(struct Picked *items, const char *name) {
  if (items->count == SELECTION_LIMIT) return false;
  if (items->count == items->capacity) {
    int capacity = items->capacity ? items->capacity*2 : 8;
    char **names = realloc(items->names,(size_t)capacity*sizeof *names);
    if (!names) return false;
    items->names = names;
    items->capacity = capacity;
  }
  char *copy = strdup(name);
  if (!copy) return false;
  items->names[items->count++] = copy;
  return true;
}

static void remove_pick(struct Picked *items, int index) {
  free(items->names[index]);
  --items->count;
  memmove(items->names+index,items->names+index+1,(size_t)(items->count-index)*sizeof *items->names);
}

static bool one_selected(void) {
  return files->selection >= 0 &&
         ((files->view != BROWSER && files->view != TRASH) || files->picked.count <= 1);
}

static void find_picked_row(void) {
  files->selection = -1;
  for (int i = 0; i < files->count; ++i)
    if (pick_index(&files->picked,files->entries[i].name) >= 0) {
      files->selection = i;
      return;
    }
}

static void drop_directory_watch(struct Files *tab) {
  struct DirectoryWatch *watch = &tab->watch;
  int id = watch->id;
  free_picks(&watch->replaced);
  *watch = (struct DirectoryWatch){0};
  if (!id) return;
  for (int i=0; i<tab_count; ++i)
    if (tabs[i] && tabs[i] != tab && tabs[i]->watch.id == id) return;
  inotify_rm_watch(directory_events,id);
}

static bool watch_directory(struct Files *tab,const char *path) {
  struct DirectoryWatch *watch = &tab->watch;
  bool same = !strcmp(tab->dir,path);
  if (*path != '/' || (watch->id && same)) return false;
  if (directory_events < 0) directory_events = inotify_init1(IN_NONBLOCK|IN_CLOEXEC);
  const uint32_t mask = IN_ONLYDIR|IN_DONT_FOLLOW|IN_CREATE|IN_DELETE|IN_MOVED_FROM|IN_MOVED_TO|
                        IN_CLOSE_WRITE|IN_ATTRIB|IN_DELETE_SELF|IN_MOVE_SELF|IN_UNMOUNT;
  int id = directory_events < 0 ? -1 : inotify_add_watch(directory_events,path,mask);
  bool changed = id > 0 && id != watch->id;
  if (!same && (id <= 0 || changed)) drop_directory_watch(tab);
  watch->id = id > 0 ? id : 0;
  return changed;
}

static void note_directory_change(struct DirectoryWatch *watch,uint64_t now) {
  // 一批通知合併成一次重新讀取。持續寫入時仍會按期更新。
  if (!watch->due) watch->due = now+120;
}

static void directory_event(const struct inotify_event *event,uint64_t now) {
  bool overflow = (event->mask & IN_Q_OVERFLOW) != 0;
  bool lost = (event->mask & (IN_IGNORED|IN_DELETE_SELF|IN_MOVE_SELF|IN_UNMOUNT)) != 0;
  const char *name = event->len ? event->name : "";
  for (int i=0; i<tab_count; ++i) {
    struct Files *tab = tabs[i];
    struct DirectoryWatch *watch = &tab->watch;
    if (!watch->id || (!overflow && watch->id != event->wd)) continue;
    if (*name == '.' && tab->child <= 0 && !tab->show_hidden && workspace.listing_api >= LISTING_VISIBILITY) continue;
    if (*thumbnails.folder && !strcmp(tab->dir,thumbnails.folder) &&
        (lost || overflow || (*name && thumbnail_cached_name(name)))) {
      clear_thumbnails();
      desktop_invalidate();
    }
    note_directory_change(watch,now);
    if (lost) watch->id = 0;
    if (tab->picked_from_trash) continue;
    if (lost) watch->target_lost = true;
    if (lost || overflow) watch->reset_selection = true;
    if (lost || overflow || (event->mask & (IN_CREATE|IN_DELETE|IN_MOVED_FROM|IN_MOVED_TO))) {
      if (tab->child > 0 && tab->request == SELECT_NAMES && tab->view == BROWSER) {
        tab->request_cancelled = true;
        kill(tab->child,SIGTERM);
      }
      const struct FolderTransfer *transfer = tab->folder_transfer;
      bool chosen = *name && transfer && !strcmp(transfer->directory,tab->dir) &&
                    pick_index(&transfer->items,name) >= 0;
      if (*name && !watch->reset_selection && (chosen || pick_index(&tab->picked,name) >= 0) &&
          pick_index(&watch->replaced,name) < 0 && !add_pick(&watch->replaced,name))
        watch->reset_selection = true;
    }
  }
  if (event->mask & IN_MOVE_SELF) inotify_rm_watch(directory_events,event->wd);
}

void files_watch_poll(void) {
  if (directory_events < 0) return;
  uint64_t now = hal.millis();
  _Alignas(struct inotify_event) char data[4096];
  for (unsigned batch=0; batch<4; ++batch) {
    ssize_t bytes = read(directory_events,data,sizeof data);
    if (bytes <= 0) break;
    for (size_t pos=0; pos<(size_t)bytes;) {
      const struct inotify_event *event = (const void *)(data+pos);
      directory_event(event,now);
      pos += sizeof *event+event->len;
    }
  }
}

static void apply_directory_selection(void) {
  struct DirectoryWatch *watch = &files->watch;
  if (watch->reset_selection) clear_selection();
  else if (watch->replaced.count) {
    for (int i=0; i<watch->replaced.count; ++i) {
      const char *name = watch->replaced.names[i];
      int selected = pick_index(&files->picked,name);
      if (selected >= 0) remove_pick(&files->picked,selected);
      if (!strcmp(files->anchor,name)) files->anchor[0] = 0;
    }
    find_picked_row();
  }
  free_picks(&watch->replaced);
  watch->reset_selection = false;
}
static void discard_pdf_filter(struct ImagePreview *image) {
  linux_image_detach(image->pdf.filtered);
  free(image->pdf.filtered);
  image->pdf.filtered = NULL;
  image->pdf.filtered_w = image->pdf.filtered_h = 0;
}

static void clear_image(void) {
  discard_pdf_filter(&files->image);
  linux_image_detach(files->image.pixels);
  free(files->image.pixels);
  files->image = (struct ImagePreview){0};
}

static void clear_preview(void) {
  clear_image();
  files->hex = (struct HexPreview){0};
  free(files->text);
  files->text = NULL;
  free(files->table_preview);
  files->table_preview = NULL;
  free(files->preview_path);
  files->preview_path = NULL;
  files->preview_line = 0;
  files->editor_session = 0;
}
static void clear_zip(void) {
  if (!files->zip) return;
  free(files->zip->path);
  free(files->zip->name);
  free(files->zip->data);
  free(files->zip);
  files->zip = NULL;
}

static void tree_replace(int first, int end, const struct FolderNode *nodes, int count) {
  if (workspace.menu_tree_index >= end) {
    workspace.menu_tree_index += count-(end-first);
  } else if (workspace.menu_tree_index >= first) {
    workspace.menu_tree_index = -1;
    for (int i = 0; i < count; ++i) {
      if (!nodes[i].path || strcmp(nodes[i].path,workspace.menu_path)) continue;
      workspace.menu_tree_index = first+i;
      break;
    }
  }
  if (workspace.sidebar.kind == SIDEBAR_TREE) {
    int index = workspace.sidebar.tree_index;
    if (index >= end) index += count-(end-first);
    else if (index >= first) {
      const struct FolderNode *old = &workspace.tree[index];
      /* 「更多資料夾」載入後，焦點移到新一頁的第一項。 */
      index = old->next && count ? first : first-1;
      for (int i = 0; old->path && i < count; ++i) {
        if (!nodes[i].path || strcmp(nodes[i].path,old->path)) continue;
        index = first+i;
        break;
      }
    }
    if (index < 0) workspace.sidebar.kind = SIDEBAR_NONE;
    else workspace.sidebar.tree_index = index;
  }
  for (int i = first; i < end; i++) free(workspace.tree[i].path);
  memmove(workspace.tree+first+count,workspace.tree+end,(size_t)(workspace.tree_count-end)*sizeof *workspace.tree);
  if (count) memcpy(workspace.tree+first,nodes,(size_t)count*sizeof *nodes);
  workspace.tree_count += count-(end-first);
}

static void clear_tree(void) {
  if (workspace.tree_count) tree_replace(0,workspace.tree_count,NULL,0);
  free(workspace.tree);
  workspace.tree = NULL;
  workspace.tree_top = 0;
}
static void clear_favorites(void) {
  for (int i = 0; i < workspace.favorite_count; ++i) free(workspace.favorites[i].path);
  workspace.favorite_count = 0;
}
static int favorite_index(const char *path) {
  for (int i = 0; i < workspace.favorite_count; ++i)
    if (!strcmp(workspace.favorites[i].path,path)) return i;
  return -1;
}
static bool favorites_pending(void) {
  for (int i = 0; i < tab_count; ++i)
    if (tabs[i]->child > 0 && tabs[i]->request == FAVORITES) return true;
  for (const struct Files *tab = closed_tabs; tab; tab = tab->closed_next)
    if (tab->request == FAVORITES) return true;
  return false;
}

static void remember_position(void) {
  if (files->view == BROWSER && files->history_count &&
      !strcmp(files->dir,files->history[files->history_index].path))
    files->history[files->history_index].top = files->start+(size_t)files->top;
}

static void remove_visit(int index) {
  free(files->history[index].path);
  --files->history_count;
  memmove(files->history+index,files->history+index+1,
          (size_t)(files->history_count-index)*sizeof files->history[0]);
  if (files->history_index > index) --files->history_index;
}

static void record_visit(const char *path) {
  if (files->history_target) {
    files->history_index = files->history_target-1;
    files->history_target = 0;
    struct DirectoryVisit *visit = &files->history[files->history_index];
    if (strcmp(path,visit->path)) {
      char *actual = strdup(path);
      if (actual) { free(visit->path); visit->path = actual; }
    }
    return;
  }
  if (files->history_count && !strcmp(path,files->history[files->history_index].path)) return;
  char *actual = strdup(path);
  if (!actual) return;
  while (files->history_count > files->history_index+1) remove_visit(files->history_count-1);
  if (files->history_count == HISTORY_LIMIT) remove_visit(0);
  files->history_index = files->history_count++;
  files->history[files->history_index] = (struct DirectoryVisit){.path=actual};
}

static bool begin_request(enum Request request) {
  if (files->child < 0) {
    notify(T_files_io);
    return false;
  }
  files->finished = false;
  files->bytes = 0;
  files->request = request;
  files->batch_clipboard_cut = false;
  files->progress = (struct FileTransferProgress){0};
  const size_t handshake = tracked_transfer(request) ? 2 : 1;
  if (!transfer_request(request) || send(files->stream,"pV",handshake,MSG_NOSIGNAL) < 1)
    shutdown(files->stream, SHUT_WR);
  if (fcntl(files->stream, F_SETFL, O_NONBLOCK) != 0) {
    end_stream();
    files->request_cancelled = true;
    notify(T_files_io);
    return false;
  }
  watch_background_stream(files);
  remember_position();
  files->history_target = 0;
  files->home_request = false;
  files->last_pick = 0;
  notify(0);
  return true;
}
static bool run_request(enum Request request, const char *path, char *const args[]) {
  if (files->child > 0) return false;
  files->child = desktop_start_helper(path,args,&files->stream,false);
  if (!begin_request(request)) return false;
  if (tracked_transfer(request)) {
    unsigned title = request == BATCH_DROP ? T_files_transfers_title :
      request == MOVE_ITEM || request == BATCH_MOVE ? T_files_transfer_move : T_clipboard_copy;
    if (!transfer_view.serial &&
        getrandom(&transfer_view.serial,sizeof transfer_view.serial,GRND_NONBLOCK) != (ssize_t)sizeof transfer_view.serial)
      transfer_view.serial = (uint64_t)time(NULL)<<32 ^ (uint64_t)getpid()<<16 ^ linux_retention_ms();
    if (!++transfer_view.serial) ++transfer_view.serial;
    files->transfer = (struct TransferRecord){.id=transfer_view.serial,.title=title};
    const char *source = strrchr(args[4],'/'), *target = strrchr(args[5],'/');
    snprintf(files->transfer.folders,sizeof files->transfer.folders,"%.*s → %.*s",
             NAME-1,source && source[1] ? source+1 : args[4],
             NAME-1,target && target[1] ? target+1 : args[5]);
    for (char *p = files->transfer.folders; *p; ++p)
      if ((unsigned char)*p < 32 || *p == 127) *p = ' ';
  }
  return true;
}

static void record_transfer_result(unsigned done,unsigned failed,unsigned error) {
  if (!files->transfer.id) return;
  struct TransferRecord *result = &files->transfer;
  result->done = done;
  result->failed = failed;
  result->error = error;
  size_t count = transfer_view.count;
  if (count == TRANSFER_HISTORY) --count;
  memmove(transfer_view.history+1,transfer_view.history,count*sizeof *result);
  transfer_view.history[0] = *result;
  transfer_view.count = count+1;
  result->id = 0;
  desktop_invalidate();
}
static bool start(enum Request request, const char *op, const char *first, const char *second) {
  char *args[] = {"agenticos","--files","--ui",(char *)op,(char *)first,(char *)second,NULL};
  return run_request(request,"/opt/agenticos/agenticos",args);
}

static bool start_visible(enum Request request, const char *op, const char *first, const char *second) {
  if (workspace.listing_api < LISTING_VISIBILITY || files->show_hidden)
    return start(request,op,first,second);
  char *args[] = {"agenticos","--files","--ui","--hide-dotfiles",(char *)op,(char *)first,(char *)second,NULL};
  return run_request(request,"/opt/agenticos/agenticos",args);
}

static bool start_text_query(enum Request request,const char *operation,const char *path,const char *query,
                             unsigned options,const char *filter) {
  char *args[12] = {"agenticos","--files","--ui"};
  unsigned end = 3;
  if (request == SEARCH_FILES && workspace.listing_api >= LISTING_VISIBILITY && !files->show_hidden)
    args[end++] = "--hide-dotfiles";
  args[end++] = (char *)operation;
  args[end++] = (char *)path;
  args[end++] = (char *)query;
  if (filter) {
    args[end++] = "--filter";
    args[end++] = (char *)filter;
  }
  text_match_args(args+end,options);
  return run_request(request,"/opt/agenticos/agenticos",args);
}

static struct ListingOptions listing_options(struct FileOrder order) {
  enum ListingAPI api = workspace.listing_api == LISTING_UNCHECKED ? LISTING_TAGS : workspace.listing_api;
  return (struct ListingOptions){order,api,files->show_hidden};
}

static void listing_sort_option(char option[24],struct FileOrder order) {
  snprintf(option,24,"%s:%s",file_sort_fields[order.column],order.descending ? "desc" : "asc");
}

static bool start_sorted_search(enum SortColumn column) {
  const char *scope = files->search_path ? files->search_path : files->dir;
  bool descending = files->search_sort.column == column ? !files->search_sort.descending :
                    column != SORT_NAME;
  char option[24];
  listing_sort_option(option,(struct FileOrder){column,descending});
  char *args[14] = {"agenticos","--files","--ui"};
  unsigned n = 3;
  if (!files->search_show_hidden) args[n++] = "--hide-dotfiles";
  args[n++] = "--sort";
  args[n++] = option;
  args[n++] = (char *)search_modes[files->result_mode].operation;
  args[n++] = (char *)scope;
  args[n++] = files->search_query;
  if (files->result_mode == SEARCH_TEXT) {
    if (files->search_filter) {
      args[n++] = "--filter";
      args[n++] = files->search_filter;
    }
    text_match_args(args+n,files->result_options);
  }
  return run_request(SEARCH_FILES,"/opt/agenticos/agenticos",args);
}

static bool start_ordered(enum Request request, const char *op, const char *first, const char *second,
                          const char *anchor, struct ListingOptions view) {
  if (view.api == LISTING_LEGACY && request != SELECT_NAMES) return start(request,op,first,second);
  char option[24];
  listing_sort_option(option,view.order);
  char *args[12] = {"agenticos","--files","--ui"};
  int n = 3;
  if (view.api == LISTING_TAGS && request != SELECT_NAMES) args[n++] = "--tag-badges";
  if (view.api >= LISTING_VISIBILITY && !view.show_hidden) args[n++] = "--hide-dotfiles";
  if (view.api != LISTING_LEGACY) {
    args[n++] = "--sort";
    args[n++] = option;
  }
  args[n++] = (char *)op;
  args[n++] = (char *)first;
  args[n++] = (char *)second;
  args[n++] = (char *)anchor;
  args[n] = NULL;
  return run_request(request,"/opt/agenticos/agenticos",args);
}

static void prepare_selection_request(void) {
  free_picks(&files->pending_picks);
  files->expected_picks = -1;
  files->range_endpoint = -1;
  files->last_pick = 0;
  files->batch_report = false;
}

enum FilterSelection { FILTER_REPLACE, FILTER_ADD, FILTER_REMOVE, FILTER_KEEP, FILTER_COUNT };
static const struct { const char *wire; unsigned title, hint; } selection_filters[FILTER_COUNT] = {
  [FILTER_REPLACE] = {"filter",T_files_select_matches,T_files_select_criteria},
  [FILTER_ADD] = {"add",T_files_select_add,T_files_select_add_hint},
  [FILTER_REMOVE] = {"remove",T_files_select_remove,T_files_select_remove_hint},
  [FILTER_KEEP] = {"keep",T_files_select_keep,T_files_select_keep_hint},
};

static void select_names(const char *anchor, const char *target) {
  bool started;
  if (files->view == TRASH && *files->trash_query) {
    char *args[] = {"agenticos","--files","--ui","trash-search-select",files->trash_query,(char *)anchor,(char *)target,NULL};
    started = run_request(SELECT_NAMES,"/opt/agenticos/agenticos",args);
  } else if (files->view == TRASH) started = start(SELECT_NAMES,"trash-select",anchor,target);
  else started = start_ordered(SELECT_NAMES,"select-entries",files->dir,anchor,target,listing_options(files->order));
  if (started) prepare_selection_request();
}

/* 反選與條件調整共用目前分頁的排序、顯示範圍及原始檔名。 */
static bool select_with_picks(const char *mode,const char *query) {
  char *args[SELECTION_LIMIT+11] = {"agenticos","--files","--ui"};
  char order[24];
  size_t n = 3;
  if (files->view == TRASH) {
    args[n++] = *files->trash_query ? "trash-search-inverse" : "trash-inverse";
    if (*files->trash_query) args[n++] = files->trash_query;
  }
  else {
    struct ListingOptions view = listing_options(files->order);
    if (view.api >= LISTING_VISIBILITY && !view.show_hidden) args[n++] = "--hide-dotfiles";
    if (view.api != LISTING_LEGACY) {
      listing_sort_option(order,view.order);
      args[n++] = "--sort";
      args[n++] = order;
    }
    args[n++] = query ? "select-filter" : "select-inverse";
    args[n++] = files->dir;
    if (query) {
      args[n++] = (char *)query;
      args[n++] = (char *)mode;
    }
  }
  for (int i = 0; i < files->picked.count; ++i) args[n++] = files->picked.names[i];
  args[n] = NULL;
  if (!run_request(SELECT_NAMES,"/opt/agenticos/agenticos",args)) return false;
  prepare_selection_request();
  return true;
}

static void invert_selection(void) {
  select_with_picks(NULL,NULL);
}

static bool select_filter(enum FilterSelection mode,const char *query) {
  if (files->child > 0 || files->dir[0] != '/' || !*query || strlen(query)>1024 || strpbrk(query,"\r\n\t")) return false;
  if (mode != FILTER_REPLACE) return select_with_picks(selection_filters[mode].wire,query);
  if (!start_ordered(SELECT_NAMES,"select-filter",files->dir,query,NULL,listing_options(files->order))) return false;
  prepare_selection_request();
  return true;
}

static bool can_select_filter(void) {
  return files->view == SEARCH_FORM && files->search_mode == SEARCH_CRITERIA && !files->search_edit_results &&
         !files->search_path && !files->search_from_trash && files->dir[0] == '/';
}

static void apply_selection_filter(enum FilterSelection mode) {
  if (files->child <= 0 && !desktop_commit_input() && !select_filter(mode,files->input) && !files->notice)
    notify(T_files_search_criteria_invalid);
}

static void list_with_options(const char *dir, size_t start_at, struct ListingOptions view) {
  if (files->child > 0) return;
  bool probe = workspace.listing_api == LISTING_UNCHECKED && view.api != LISTING_LEGACY;
  char *pending = probe ? strdup(dir) : NULL;
  if (probe && !pending) { notify(T_files_io); return; }
  if (files->view == BROWSER && !strcmp(dir,files->dir)) {
    apply_directory_selection();
    watch_directory(files,dir);
  }
  char position[24];
  snprintf(position, sizeof position, "%zu", start_at);
  if (start_ordered(LIST,"list",dir,position,NULL,view)) {
    if (!strcmp(files->dir,dir)) files->watch.due = 0;
    free(files->list_path);
    files->list_path = pending;
    files->list_offset = start_at;
    files->list_options = view;
    files->home_request = !strcmp(dir,".");
    files->list_notice = 0;
    if (!start_at) scroll_bar_show(&files->main_scroll,hal.millis());
    if (view.show_hidden != files->show_hidden) clear_selection();
    if (files->view == SEARCH_RESULTS) {
      files->count = 0;
      files->selection = -1;
      files->start = files->total = 0;
    }
    if (files->view != LOCATION_FORM && files->view != TRASH) files->view = BROWSER;
  } else free(pending);
}

static void list_ordered(const char *dir, size_t start_at, struct FileOrder order) {
  list_with_options(dir,start_at,listing_options(order));
}

static void sort_files_by(enum SortColumn column) {
  if (!*files->dir || workspace.listing_api < LISTING_SORTED) return;
  bool descending = column == files->order.column ? !files->order.descending :
                    column == SORT_SIZE || column == SORT_MODIFIED;
  list_ordered(files->dir,0,(struct FileOrder){column,descending});
}

static void list(const char *dir, size_t start_at) {
  list_ordered(dir,start_at,files->order);
}

static bool revealable_path(const char *path) {
  if (!path || path[0] != '/' || strlen(path) >= PATH_MAX) return false;
  const char *name = strrchr(path,'/')+1;
  return *name && strlen(name) < NAME;
}

static bool start_reveal(const char *path) {
  char *pending = strdup(path);
  if (!pending) { notify(T_files_io); return false; }
  struct ListingOptions view = listing_options(files->order);
  if (strrchr(path,'/')[1] == '.') view.show_hidden = true;
  if (!start_ordered(REVEAL_ITEM,"reveal-entry",path,NULL,NULL,view)) {
    free(pending);
    return false;
  }
  free(files->list_path);
  files->list_path = pending;
  files->list_options = view;
  files->list_notice = 0;
  return true;
}

void files_toggle_hidden(void) {
  if (!files || files->confirmation || files->child > 0 ||
      !*files->dir || workspace.listing_api < LISTING_VISIBILITY) return;
  if (files->view == SEARCH_RESULTS && files->recent_results) {
    files->show_hidden = !files->show_hidden;
    files_recent();
    return;
  }
  if (files->view != BROWSER) return;
  struct ListingOptions view = listing_options(files->order);
  view.show_hidden = !view.show_hidden;
  list_with_options(files->dir,0,view);
}

static bool can_visit(int step) {
  int index = files->history_index+step;
  return files->view == BROWSER && files->child <= 0 && index >= 0 && index < files->history_count;
}

static void visit_history(int step) {
  if (!can_visit(step)) return;
  int index = files->history_index+step;
  const struct DirectoryVisit *visit = &files->history[index];
  list(visit->path,visit->top);
  if (files->child > 0 && !files->request_cancelled) files->history_target = index+1;
}

static void ask_empty_trash(void);

static const char *trash_filter_query(void) {
  return files->view == TRASH_SEARCH_FORM ? files->input : files->view == TRASH ? files->trash_query : "";
}

static void load_trash(size_t start_at, bool confirm_empty) {
  char position[24];
  snprintf(position, sizeof position, "%zu", start_at);
  bool editing = files->view == TRASH_SEARCH_FORM;
  const char *query = trash_filter_query();
  enum TrashAPI api = workspace.trash_api == TRASH_UNCHECKED ? TRASH_DESTINATION : workspace.trash_api;
  if (*query) api = TRASH_DESTINATION;
  const char *operation = *query ? "trash-search-v1" : api == TRASH_DESTINATION ? "trash-list-v3" :
                          api == TRASH_MULTIPLE ? "trash-list-v2" : "trash-list";
  if (start(editing ? TRASH_FILTER : confirm_empty ? TRASH_LIST_FOR_EMPTY : TRASH_LIST,
            operation,position,*query ? query : NULL)) {
    files->trash_revision = workspace.trash_revision;
    files->trash_request = api;
    files->list_offset = start_at;
    files->trash_report = false;
    files->list_notice = 0;
    if (!start_at) scroll_bar_show(&files->main_scroll,hal.millis());
    if (editing) return;
    if (files->view != TRASH) {
      files->trash_query[0] = 0;
      clear_selection();
      files->picked_from_trash = true;
      files->batch_report = false;
      files->count = 0;
      files->start = files->total = 0;
    }
    files->view = TRASH;
  }
}

static void trash_page(size_t start_at) { load_trash(start_at,false); }

static void finish_empty_trash(const uint64_t *counts, unsigned notice) {
  workspace.trash_revision++;
  clear_selection();
  files->batch_report = false;
  trash_page(0);
  if (counts) {
    files->trash_report = true;
    files->trash_removed = counts[0];
    files->trash_errors = counts[1];
  }
  if (files->child > 0) files->list_notice = notice;
  else if (notice) notify(notice);
}

static void page(size_t start_at) {
  if (files->view == TRASH) trash_page(start_at);
  else list(files->dir, start_at);
}

static void tree_changed(void) {
  if (workspace.tree_reader) workspace.tree_dirty = true;
  else clear_tree();
}

static void sync_tree_visibility(void) {
  if (workspace.tree_show_hidden == files->show_hidden) return;
  struct Files *reader = workspace.tree_reader;
  if (reader) {
    close_file_stream(reader);
    reader->request_cancelled = true;
    kill(reader->child,SIGTERM);
    workspace.tree_reader = NULL;
  }
  workspace.tree_show_hidden = files->show_hidden;
  clear_tree();
}

static void select_tab(int index) {
  if (files && files != tabs[index]) {
    if (files->folder_transfer) window_close(WIN_FILE_PICKER);
    workspace.sidebar.kind = SIDEBAR_NONE;
    files_drag_cancel();
    desktop_discard_input();
  }
  static uint64_t visits;
  active_tab = index;
  files = tabs[index];
  files->last_visit = ++visits;
  sync_tree_visibility();
  files->main_scroll.dragging = workspace.tree_scroll.dragging = false;
  files->scroll_target = SCROLL_NONE;
  scroll_bar_show(&files->main_scroll,hal.millis());
  desktop_invalidate();
}

// 釘選區連續靠左，只有切換釘選狀態可以跨區。搬移時仍以原分頁物件保持焦點。
static int pinned_tab_count(void) {
  int count=0;
  while (count<tab_count && tabs[count]->tab_pinned) ++count;
  return count;
}

static bool same_tab_group(int from,int to) {
  return from>=0 && from<tab_count && to>=0 && to<tab_count &&
         tabs[from]->tab_pinned==tabs[to]->tab_pinned;
}

static void place_tab(int from,int to) {
  files_drag_cancel();
  struct Files *tab = tabs[from];
  if (from < to) memmove(tabs+from,tabs+from+1,(size_t)(to-from)*sizeof *tabs);
  else memmove(tabs+to+1,tabs+to,(size_t)(from-to)*sizeof *tabs);
  tabs[to] = tab;
  for (int i = 0; i < tab_count; ++i) {
    if (tabs[i] == files) { active_tab = i; break; }
  }
  desktop_invalidate();
}

bool files_reorder_tab(int from,int to) {
  if (!files || !window_get(WIN_FILES)->open || files->confirmation || files_layout_pending() ||
      !same_tab_group(from,to)) return false;
  if (from!=to) place_tab(from,to);
  return true;
}

#ifndef FILES_VIEW_PATH
#define FILES_VIEW_PATH "/etc/agenticos/files-view.conf"
#endif
static const char *const presentation_names[] = {
  [FILE_LIST_VIEW]="list", [FILE_LARGE_ICONS]="icons", [FILE_SMALL_ICONS]="small-icons"
};

static ssize_t read_preference(const char *path,char *buf,size_t capacity) {
  int fd = open(path,O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK);
  if (fd < 0) return -1;
  struct stat info;
  ssize_t n = !fstat(fd,&info) && S_ISREG(info.st_mode) ? read(fd,buf,capacity) : -1;
  close(fd);
  return n;
}

static enum FilePresentation preferred_presentation(void) {
  char buf[32];
  ssize_t n=read_preference(FILES_VIEW_PATH,buf,sizeof buf);
  for (int i=0; i<=FILE_SMALL_ICONS; ++i) {
    size_t len = strlen(presentation_names[i]);
    if (n==(ssize_t)len && !memcmp(buf,presentation_names[i],len)) return (enum FilePresentation)i;
  }
  return FILE_LARGE_ICONS;
}

static bool save_preference(const char *destination,const char *name) {
  char path[PATH_MAX];
  int n=snprintf(path,sizeof path,"%s.XXXXXX",destination);
  if (n<0 || (size_t)n>=sizeof path) return false;
  int fd = mkstemp(path);
  if (fd<0) return false;
  size_t size = strlen(name);
  bool ok = write(fd,name,size)==(ssize_t)size && !fsync(fd);
  if (close(fd) || !ok || rename(path,destination)) {
    unlink(path);
    return false;
  }
  return true;
}

// 分頁識別碼只在開啟期間有效。還原版面與重新開啟都分配新碼。
static struct Files *new_file_tab(void) {
  static uint64_t sequence;
  if (!sequence && getrandom(&sequence,sizeof sequence,GRND_NONBLOCK)!=(ssize_t)sizeof sequence)
    sequence=((uint64_t)getpid()<<32)^hal.millis();
  struct Files *tab=calloc(1,sizeof *tab);
  if (tab) snprintf(tab->tab_id,sizeof tab->tab_id,"%016llx",(unsigned long long)++sequence);
  return tab;
}

static bool append_tab(void) {
  if (tab_count == FILE_TABS) { notify(T_files_tab_limit); return false; }
  struct Files *tab = new_file_tab();
  if (!tab) {
    if (files) notify(T_files_io);
    return false;
  }
  if (files) {
    tab->order = files->order;
    tab->show_hidden = files->show_hidden;
    tab->icon_view = files->icon_view;
  } else tab->icon_view = preferred_presentation();
  tab->stream = -1;
  tab->selection = -1;
  tabs[tab_count++] = tab;
  select_tab(tab_count-1);
  return true;
}

static void new_tab(const char *directory) {
  if (append_tab()) list(directory,0);
}

void files_open(void) {
  if (!files) new_tab(".");
}

void files_open_trash(void) {
  window_open(WIN_FILES);
  for (int i = 0; i < tab_count; ++i) {
    if (tabs[i]->view != TRASH) continue;
    select_tab(i);
    return;
  }
  if (append_tab()) trash_page(0);
}

bool files_open_default_settings(void) {
  if (keyboard_visible()) keyboard_toggle();
  window_open(WIN_FILES);
  for (int i = 0; i < tab_count; ++i) {
    const struct Files *tab = tabs[i];
    if (tab->view == DEFAULT_APPS ||
        (tab->view == OPEN_WITH && tab->chooser.return_view == DEFAULT_APPS)) {
      select_tab(i);
      return true;
    }
  }
  if (!append_tab()) return false;
  files->view = DEFAULT_APPS;
  return true;
}

static bool open_in_tab(const char *path,bool folder,bool preview) {
  if (!path || *path != '/' || strlen(path) >= PATH_MAX) return false;
  const char *name = strrchr(path,'/');
  if (!folder && !name[1]) return false;
  char *pending = folder ? NULL : strdup(path);
  if (!folder && !pending) return false;
  window_open(WIN_FILES);
  if (!append_tab()) { free(pending); return false; }
  files->pending_open = pending;
  files->pending_preview = preview;
  char directory[PATH_MAX];
  if (!folder)
    snprintf(directory,sizeof directory,"%.*s",name == path ? 1 : (int)(name-path),path);
  list(folder ? path : directory,0);
  if (files->child > 0 && !files->request_cancelled) return true;
  free(take_pending_open());
  return false;
}

static bool has_suffix(const char *name, const char *suffix);
static bool android_target(const char *path) {
  if (!path || *path!='/') return false;
  if (has_suffix(path,".android")) return android_shortcut(path,NULL)>0;
  if (!has_suffix(path,".apk") && !has_suffix(path,".xapk")) return false;
  unsigned char magic[4];
  int fd=open(path,O_RDONLY|O_CLOEXEC|O_NONBLOCK|O_NOFOLLOW);
  if (fd<0) return false;
  bool zip=read(fd,magic,4)==4 && !memcmp(magic,"PK\003\004",4);
  close(fd);
  return zip;
}
static bool open_android_target(const char *path) {
  if (android_open(path)) return true;
  notify(T_android_busy);
  return false;
}

bool files_open_target(const char *path,bool folder) {
  if (!folder && android_target(path)) return open_android_target(path);
  return open_in_tab(path,folder,false);
}

bool files_reveal(const char *path) {
  if (!revealable_path(path)) return false;
  window_open(WIN_FILES);
  return append_tab() && start_reveal(path);
}

void files_open_directory(const char *path) {
  files_open_target(path,true);
}
void files_open_image(const char *path) {
  if (!reader_load(WIN_IMAGE_VIEWER,path)) open_in_tab(path,false,true);
}
static bool reader_image_suffix(const char *path) {
  const char *suffix = strrchr(path,'.');
  if (!suffix) return false;
  const char *formats[] = {".png",".jpg",".jpeg",".gif",".bmp",".webp",".svg"};
  for (unsigned i = 0; i < sizeof formats/sizeof *formats; ++i)
    if (!strcasecmp(suffix,formats[i])) return true;
  return false;
}

bool files_reader_supported(const char *path) {
  const char *suffix = strrchr(path,'.');
  return (suffix && !strcasecmp(suffix,".pdf")) || reader_image_suffix(path);
}

bool files_open_preview(const char *path) {
  if (!path || *path != '/' || strlen(path) >= PATH_MAX) return false;
  if (files_reader_supported(path))
    return reader_load(reader_image_suffix(path) ? WIN_IMAGE_VIEWER : WIN_PDF_READER,path);
  return open_in_tab(path,false,true);
}

static void start_mount(const char *id, const char *expected, bool analyze) {
  char *args[] = {"agenticos-monitor","mount-path",(char *)id,"--ui",(char *)expected,NULL};
  if (run_request(MOUNT_LOCATION,MONITOR_CLI_PATH,args)) files->auto_measure = analyze;
}

void files_open_mount(const char *id, bool analyze) {
  files_open();
  window_open(WIN_FILES);
  if (!files || !append_tab()) return;
  start_mount(id,NULL,analyze);
}

static void clear_rename_preview(struct RenameDraft *draft) {
  for (int i = 0; i < draft->count; ++i) free(draft->rows[i].old);
  free(draft->rows);
  draft->rows = NULL;
  draft->token[0] = 0;
  draft->count = draft->expected = draft->changes = draft->blocked = draft->top = 0;
  draft->ready = draft->accept_focused = false;
}
static void free_rename(void) {
  if (!files->rename_draft) return;
  clear_rename_preview(files->rename_draft);
  free(files->rename_draft);
  files->rename_draft = NULL;
}

static void dispose_tab(void) {
  if (files->folder_transfer) window_close(WIN_FILE_PICKER);
  if (context_tab == files) context_tab = NULL;
  drop_directory_watch(files);
  if (transfer_drag.tab == files) files_drag_cancel();
  if (workspace.tree_reader == files) workspace.tree_reader = NULL;
  free_rename();
  free(files->saved_searches);
  free(files->lost_volume);
  free(files->chooser.path);
  files->lost_volume = NULL;
  if (files->child > 0) {
    switch (files->request) {
    case LIST: case REVEAL_ITEM: case PREFIX_ITEM: case RESOLVE_LINK_TARGET:
    case MOUNT_LOCATION: case NETWORK_LOCATION: case TRASH_LIST: case TRASH_LIST_FOR_EMPTY: case TRASH_FILTER:
    case SEARCH_FILES: case SELECT_NAMES:
    case PREVIEW: case OPEN_ITEM: case OPEN_HANDLERS: case RENAME_PLAN:
    case IMAGE_NEIGHBOR: case ADJACENT_PAGE: case FOLDERS: case INFO_ITEM: case INFO_SELECTION: case INFO_ACL: case INFO_USAGE: case INFO_DUPLICATES: case INFO_CHECKSUM: case INFO_COMPARE:
    case INFO_TEXT_DIFF: case INFO_USERS: case INFO_VOLUME_USERS: case INFO_XATTRS: case INFO_GROUP_CHOICES: case ZIP_LIST: case ZIP_VERIFY:
    case SAVED_SEARCH_LIST: case HEX_PAGE: case TABLE_PREVIEW: case RENAME_HISTORY_STATUS: case DEFAULT_APP_QUERY:
      kill(files->child,SIGTERM);
      break;
    case FAVORITES:
      workspace.favorites_checked = false;
      break;
    case TRASH_EMPTY: case INFO_MODE_CHANGE: case INFO_GROUP_CHANGE: case MOUNT_VOLUME: case UNMOUNT_VOLUME: case BATCH_SYMLINK: case CREATE_FILE: case PASTE_IMAGE:
    case SAVE_DEFAULT_APP: case RECENT_TOUCH: case RECENT_CLEAR: case SAVED_SEARCH_ADD: case SAVED_SEARCH_REMOVE:
    case RENAME_HISTORY_APPLY: case DEFAULT_APP_RESET:
      break;
    default:
      workspace.tree_dirty = true;
      break;
    }
  }
  if (files->child <= 0 || (files->request != FAVORITES && files->request != CREATE_FILE &&
      files->request != RECENT_CLEAR && files->request != PASTE_IMAGE &&
      files->request != RENAME_HISTORY_APPLY &&
      !batch_request(files->request) && !transfer_request(files->request)))
    end_stream();
  clear_matches();
  free_picks(&files->picked);
  free_picks(&files->pending_picks);
  clear_preview();
  free(files->search_path);
  free(files->search_filter);
  free(files->search_filter_input);
  free(take_pending_open());
  free(files->list_path);
  files->list_path = NULL;
  for (int i = 0; i < files->history_count; ++i) free(files->history[i].path);
  file_info_free(files->info);
  clear_zip();
  if (files->child > 0) {
    files->disposed = true;
    files->closed_next = closed_tabs;
    closed_tabs = files;
  } else {
    free(files->package_output);
    free(files);
  }
  files = NULL;
}

static bool tab_location_is_trash(const struct Files *tab) {
  return tab->view == TRASH || (tab->view == PROPERTIES && tab->info_return == TRASH);
}

static size_t tab_location_top(const struct Files *tab,bool trash) {
  if (trash && *tab->trash_query) return 0;
  if (!trash && tab->view != BROWSER && tab->history_count)
    return tab->history[tab->history_index].top;
  return tab->start+(size_t)tab->top;
}

static bool remember_closed_tab(const struct Files *tab) {
  bool trash = tab_location_is_trash(tab);
  if (!trash && tab->dir[0] != '/') return false;
  char *directory = strdup(tab->dir);
  if (!directory) return false;
  size_t top = tab_location_top(tab,trash);
  if (closed_count == FILE_TABS) {
    free(closed_locations[0].directory);
    --closed_count;
    memmove(closed_locations,closed_locations+1,closed_count*sizeof closed_locations[0]);
  }
  closed_locations[closed_count++] = (struct ClosedFileTab){
    .directory=directory,.top=top,.order=tab->order,.show_hidden=tab->show_hidden,
    .trash=trash,.icon_view=tab->icon_view
  };
  memcpy(closed_locations[closed_count-1].tab_id,tab->tab_id,sizeof tab->tab_id);
  return true;
}

static void load_tab_location(const struct ClosedFileTab *location) {
  files->order = location->order;
  files->show_hidden = location->show_hidden;
  files->icon_view = location->icon_view;
  sync_tree_visibility();
  if (location->trash) {
    snprintf(files->dir,sizeof files->dir,"%s",location->directory);
    trash_page(location->top);
  } else list(location->directory,location->top);
}

static bool reopen_closed_at(size_t index) {
  if (index >= closed_count || !append_tab()) return false;
  struct ClosedFileTab location = closed_locations[index];
  --closed_count;
  memmove(closed_locations+index,closed_locations+index+1,
          (closed_count-index)*sizeof closed_locations[0]);
  closed_locations[closed_count] = (struct ClosedFileTab){0};
  load_tab_location(&location);
  free(location.directory);
  return true;
}

static bool reopen_closed_tab(void) {
  return closed_count && reopen_closed_at(closed_count-1);
}

static bool tab_location_ready(const struct Files *tab) {
  return tab->dir[0] == '/' || tab_location_is_trash(tab);
}

size_t files_layout_snapshot(unsigned char *data,size_t capacity) {
  _Static_assert(SORT_COLUMNS == 4 && PATH_MAX == 4096,"file layout wire format");
  if (!tab_count || capacity < FILE_LAYOUT_LIMIT) return 0;
  memcpy(data,"AOF1",4);
  data[4] = data[5] = 0;
  size_t used = 6;
  for (int index = 0; index < tab_count; ++index) {
    const struct Files *tab = tabs[index];
    if (!tab_location_ready(tab)) continue;
    bool trash = tab_location_is_trash(tab);
    size_t length = tab->dir[0] == '/' ? strlen(tab->dir) : 0;
    size_t top = tab_location_top(tab,trash);
    if (top > UINT32_MAX) top = UINT32_MAX;
    if (index <= active_tab) data[5] = data[4];
    ++data[4];
    if (tab->tab_pinned) data[3] = '4';
    else if (tab->icon_view == FILE_SMALL_ICONS && data[3] < '3') data[3] = '3';
    else if (tab->icon_view && data[3] < '2') data[3] = '2';
    data[used++] = tab->order.column | (tab->order.descending << 2) |
                   (tab->show_hidden << 3) | (trash << 4) | (tab->icon_view << 5) | (tab->tab_pinned << 7);
    data[used++] = length & 255;
    data[used++] = length >> 8;
    for (unsigned shift = 0; shift < 32; shift += 8) data[used++] = (top >> shift) & 255;
    memcpy(data+used,tab->dir,length);
    used += length;
  }
  return data[4] ? used : 0;
}

static bool can_replace_tabs(void) {
  if (transfer_drag.tab || tab_drag.from >= 0) return false;
  for (int i = 0; i < tab_count; ++i) {
    const struct Files *tab = tabs[i];
    if (tab->confirmation || (tab->view != BROWSER && tab->view != TRASH)) return false;
    if (tab->child > 0 && tab->request != LIST && tab->request != FOLDERS &&
        tab->request != TRASH_LIST) return false;
  }
  return true;
}

unsigned char files_layout_restore(const unsigned char *data,size_t size) {
  if (size < 6 || size > FILE_LAYOUT_LIMIT || memcmp(data,"AOF",3) ||
      (data[3] < '1' || data[3] > '4') ||
      !data[4] || data[4] > FILE_TABS || data[5] >= data[4]) return 6;
  unsigned count = data[4], focus = data[5];
  struct { const unsigned char *path; unsigned length,flags; uint32_t top; } record[FILE_TABS];
  size_t offset = 6;
  for (unsigned i = 0; i < count; ++i) {
    if (size-offset < 7) return 6;
    const unsigned char *row = data+offset;
    unsigned flags = row[0], length = row[1] | (unsigned)row[2]<<8;
    offset += 7;
    // AOF4 以最高位表示釘選，檢查分組順序後才替換目前分頁。
    if ((flags & 128) && (data[3] != '4' || (i && !(record[i-1].flags & 128)))) return 6;
    if ((flags & 127) > (data[3] >= '3' ? 95u : data[3] == '2' ? 63u : 31u) || length >= PATH_MAX || length > size-offset ||
        (length ? data[offset] != '/' || memchr(data+offset,0,length) : !(flags & 16))) return 6;
    record[i].path = data+offset;
    record[i].length = length;
    record[i].flags = flags;
    record[i].top = (uint32_t)row[3] | (uint32_t)row[4]<<8 |
                    (uint32_t)row[5]<<16 | (uint32_t)row[6]<<24;
    offset += length;
  }
  if (offset != size) return 6;
  if (!can_replace_tabs()) return 5;

  struct Files *staged[FILE_TABS] = {0};
  for (unsigned i = 0; i < count; ++i) {
    struct Files *tab = new_file_tab();
    if (!tab) {
      while (i) free(staged[--i]);
      return 4;
    }
    staged[i] = tab;
    tab->stream = tab->selection = -1;
    tab->order = (struct FileOrder){record[i].flags & 3,record[i].flags & 4};
    tab->show_hidden = (record[i].flags & 8) != 0;
    tab->icon_view = (enum FilePresentation)((record[i].flags >> 5) & 3);
    tab->tab_pinned = (record[i].flags & 128) != 0;
  }
  if (window_focus() == WIN_FILES) desktop_discard_input();
  workspace.sidebar.kind = SIDEBAR_NONE;
  for (int i = 0; i < tab_count; ++i) {
    files = tabs[i];
    tabs[i] = NULL;
    remember_closed_tab(files);
    dispose_tab();
  }
  memcpy(tabs,staged,sizeof tabs);
  tab_count = (int)count;
  tab_start = 0;
  select_tab((int)focus);
  window_open(WIN_FILES);
  for (unsigned i = 0; i < count; ++i) {
    files = tabs[i];
    char path[PATH_MAX];
    memcpy(path,record[i].path,record[i].length);
    path[record[i].length] = 0;
    if (record[i].flags & 16) {
      memcpy(files->dir,path,record[i].length+1);
      trash_page(record[i].top);
    } else list(path,record[i].top);
  }
  files = tabs[focus];
  return 0;
}

int files_layout_fd(void) { return layout_job.stream; }
bool files_layout_pending(void) { return layout_job.child > 0; }

void files_layout_action(bool save) {
  if (!files || files_layout_pending()) return;
  if (!save && !can_replace_tabs()) { notify(T_files_layout_busy); return; }
  char *args[] = {"agenticos","--file-layout",save ? "save" : "open","--ui",NULL};
  layout_job.child = desktop_start_helper("/opt/agenticos/agenticos",args,&layout_job.stream,false);
  layout_job.save = save;
  layout_job.result = 0;
  if (layout_job.child <= 0 || fcntl(layout_job.stream,F_SETFL,O_NONBLOCK) < 0) {
    if (layout_job.stream >= 0) close(layout_job.stream);
    layout_job.stream = -1;
    if (layout_job.child > 0) kill(layout_job.child,SIGTERM);
    else notify(T_files_layout_failed);
  } else shutdown(layout_job.stream,SHUT_WR);
  desktop_invalidate();
}

void files_layout_poll(void) {
  if (!files_layout_pending()) return;
  if (layout_job.stream >= 0) {
    char result[8];
    ssize_t size = read(layout_job.stream,result,sizeof result);
    if (size > 0) {
      layout_job.result = size == 1 && !layout_job.result ? result[0] : '?';
      return;
    }
    if (size < 0 && (errno == EINTR || errno == EAGAIN)) return;
    close(layout_job.stream);
    layout_job.stream = -1;
  }
  int status;
  pid_t child = waitpid(layout_job.child,&status,WNOHANG);
  if (!child || (child < 0 && errno == EINTR)) return;
  layout_job.child = 0;
  if (!files) return;
  unsigned message = T_files_layout_failed;
  if (child > 0 && WIFEXITED(status) && !WEXITSTATUS(status)) {
    switch (layout_job.result) {
    case 's': message = layout_job.save ? T_files_layout_saved : T_files_layout_opened; break;
    case 'm': message = T_files_layout_missing; break;
    case 'b': message = T_files_layout_busy; break;
    }
  }
  if (files->child > 0 && files->request == LIST && !files->list_notice)
    files->list_notice = message;
  else if (!files->notice || message != T_files_layout_opened)
    notify(message);
  desktop_invalidate();
}

static void remove_tab(int index) {
  files_drag_cancel();
  if (tab_count == 1) { window_close(WIN_FILES); return; }
  int next = active_tab == index ? (index ? index-1 : 0) : active_tab-(active_tab>index);
  if (index == active_tab) desktop_discard_input();
  files = tabs[index];
  dispose_tab();
  memmove(tabs+index,tabs+index+1,(size_t)(tab_count-index-1)*sizeof *tabs);
  --tab_count;
  tabs[tab_count] = NULL;
  select_tab(next);
}

static void close_tab(int index) {
  if (tabs[index]->tab_pinned) { notify(T_files_tab_protected); return; }
  if (tab_count > 1) remember_closed_tab(tabs[index]);
  remove_tab(index);
}

static int tab_move_target(enum FileTabAction action,int index) {
  switch (action) {
  case FILE_TAB_MOVE_LEFT: return index-1;
  case FILE_TAB_MOVE_RIGHT: return index+1;
  case FILE_TAB_MOVE_FIRST: return 0;
  case FILE_TAB_MOVE_LAST: return tab_count-1;
  default: return -1;
  }
}

static bool close_candidate(enum FileTabAction action,int keep,int index) {
  if (tabs[index]->tab_pinned || index==keep) return false;
  return action==FILE_TAB_CLOSE_OTHERS ||
         (action==FILE_TAB_CLOSE_LEFT && index<keep) || (action==FILE_TAB_CLOSE_RIGHT && index>keep);
}

static bool tab_action_can(enum FileTabAction action,int index) {
  if (!files || !window_get(WIN_FILES)->open || files->confirmation || files_layout_pending() ||
      index < 0 || index >= tab_count) return false;
  switch (action) {
  case FILE_TAB_DUPLICATE: return tab_count < FILE_TABS && tab_location_ready(tabs[index]);
  case FILE_TAB_MOVE_LEFT: case FILE_TAB_MOVE_RIGHT:
  case FILE_TAB_MOVE_FIRST: case FILE_TAB_MOVE_LAST: {
    int target=tab_move_target(action,index);
    return target!=index && same_tab_group(index,target);
  }
  case FILE_TAB_PIN: return tab_drag.from<0 && !transfer_drag.tab &&
                           (tabs[index]->tab_pinned || tab_location_ready(tabs[index]));
  case FILE_TAB_CLOSE: return !tabs[index]->tab_pinned;
  case FILE_TAB_CLOSE_OTHERS: case FILE_TAB_CLOSE_LEFT: case FILE_TAB_CLOSE_RIGHT:
    for (int i=0;i<tab_count;++i) if (close_candidate(action,index,i)) return true;
    return false;
  case FILE_TAB_REOPEN: return tab_count < FILE_TABS && closed_count;
  default: return false;
  }
}

// 重複要求相同狀態不得再次換位。回傳的是異動後的位置。
static int set_tab_pinned(int index,bool pinned) {
  if (!tab_action_can(FILE_TAB_PIN,index)) return -1;
  if (tabs[index]->tab_pinned==pinned) return index;
  int destination=pinned_tab_count()-(pinned ? 0 : 1);
  tabs[index]->tab_pinned=pinned;
  if (!pinned && tabs[index]->notice==T_files_tab_protected) tabs[index]->notice=0;
  place_tab(index,destination);
  return destination;
}

bool files_apply_tab_action(enum FileTabAction action,int index) {
  if (index == -1) index = active_tab;
  if (!tab_action_can(action,index)) return false;
  if (action == FILE_TAB_PIN) return set_tab_pinned(index,!tabs[index]->tab_pinned)>=0;
  if (action == FILE_TAB_REOPEN) return reopen_closed_tab();
  int target=tab_move_target(action,index);
  if (target>=0) return files_reorder_tab(index,target);
  if (action == FILE_TAB_DUPLICATE) {
    struct Files *source = tabs[index];
    bool trash = tab_location_is_trash(source);
    const struct ClosedFileTab location = {
      .directory=source->dir,.top=tab_location_top(source,trash),.order=source->order,
      .show_hidden=source->show_hidden,.trash=trash,.icon_view=source->icon_view,
    };
    if (!append_tab()) return false;
    files_reorder_tab(tab_count-1,source->tab_pinned ? pinned_tab_count() : index+1);
    load_tab_location(&location);
  } else if (action == FILE_TAB_CLOSE) close_tab(index);
  else {
    select_tab(index);
    for (int i=tab_count-1;i>=0;--i)
      if (close_candidate(action,index,i)) close_tab(i);
  }
  return true;
}

static int context_tab_index(void) {
  for (int i = 0; i < tab_count; ++i)
    if (tabs[i] == context_tab) return i;
  return -1;
}

int files_tab_history_rows(void) { return history_rows; }

static size_t history_index(int row) {
  if (row>=0 && row<history_rows)
    for (size_t i=0;i<closed_count;++i)
      if (!strcmp(history_ids[row],closed_locations[i].tab_id)) return i;
  return closed_count;
}

const char *files_tab_history_label(int row) {
  static char label[PATH_MAX+32];
  size_t index=history_index(row);
  if (index==closed_count) return "—";
  const struct ClosedFileTab *entry=&closed_locations[index];
  snprintf(label,sizeof label,"%d   %s",row+1,entry->trash ? tr(T_files_trash) : entry->directory);
  for (unsigned char *p=(unsigned char *)label; *p; ++p)
    if (*p<32 || *p==127) *p=' ';
  return label;
}

bool files_tab_context_pinned(void) {
  int index=context_tab_index();
  return index>=0 && tabs[index]->tab_pinned;
}

bool files_tab_context_can(enum FileTabAction action) {
  if (history_rows) return history_index(action)<closed_count && tab_action_can(FILE_TAB_REOPEN,active_tab);
  return tab_action_can(action, context_tab_index());
}

void files_tab_context_run(enum FileTabAction action) {
  if (history_rows) {
    if (files_tab_context_can(action)) reopen_closed_at(history_index(action));
    return;
  }
  int index = context_tab_index();
  if (index >= 0) files_apply_tab_action(action,index);
}

static void clear_volumes(void) {
  for (int i = 0; i < volumes.count; ++i) free(volumes.items[i].path);
  volumes.count = 0;
  volumes.more = false;
}

void files_close(void) {
  files_drag_cancel();
  clear_thumbnails();
  workspace.sidebar.kind = SIDEBAR_NONE;
  while (closed_count) {
    free(closed_locations[--closed_count].directory);
    closed_locations[closed_count] = (struct ClosedFileTab){0};
  }
  for (int i = 0; i < tab_count; i++) {
    files = tabs[i];
    tabs[i] = NULL;
    dispose_tab();
  }
  if (directory_events >= 0) close(directory_events);
  directory_events = -1;
  clear_tree();
  clear_favorites();
  clear_volumes();
  if (volumes.watch >= 0) close(volumes.watch);
  if (volumes.hotplug >= 0) close(volumes.hotplug);
  if (volumes.stream >= 0) close(volumes.stream);
  if (volumes.child > 0) kill(volumes.child,SIGTERM);
  volumes.watch = volumes.hotplug = volumes.stream = -1;
  volumes.watching = volumes.complete = false;
  free(volumes.snapshot);
  volumes.snapshot = NULL;
  free(workspace.home);
  memset(&workspace,0,sizeof workspace);
  memset(tabs,0,sizeof tabs);
  tab_count = active_tab = tab_start = 0;
  files = NULL;
}

static bool favorites_received(char *body) {
  struct Favorite list[FAVORITES_LIMIT];
  int count = 0;
  bool valid = body != NULL;
  while (valid && *body) {
    char *line = strsep(&body,"\n"), *raw = strsep(&line,"\t");
    char decoded[PATH_MAX];
    if (!body || !line || !*line || count == FAVORITES_LIMIT ||
        !file_wire_decode_path(raw,decoded,sizeof decoded) || decoded[0] != '/' || strlen(line) >= NAME*3) {
      valid = false;
      break;
    }
    size_t path_bytes = strlen(decoded)+1;
    char *data = malloc(path_bytes+strlen(line)+1);
    if (!data) { valid = false; break; }
    memcpy(data,decoded,path_bytes);
    list[count++] = (struct Favorite){data,strcpy(data+path_bytes,line)};
  }
  if (!valid) {
    for (int i = 0; i < count; ++i) free(list[i].path);
    return false;
  }
  clear_favorites();
  memcpy(workspace.favorites,list,(size_t)count*sizeof *list);
  workspace.favorite_count = count;
  workspace.favorites_usable = true;
  workspace.tree_top = 0;
  scroll_bar_show(&workspace.tree_scroll,hal.millis());
  return true;
}

static int shortcut_rows(void);

static int volume_rows(void) {
  return volumes.count + (volumes.count > 0 || volumes.more) + volumes.more;
}

static bool within_location(const char *path,const char *location) {
  size_t length = strlen(location);
  return !strncmp(path,location,length) && (!path[length] || path[length] == '/');
}

static bool removable_location(const char *path) {
  return (within_location(path,"/media") || within_location(path,"/mnt") || within_location(path,"/run/media")) &&
         !within_location(path,"/media/agenticos-packages") && !within_location(path,"/mnt/vendor");
}

static const struct Volume *find_volume(const struct Volume *list,int count,uint64_t id,const char *path) {
  for (int i = 0; i < count; ++i)
    if (list[i].id == id && !strcmp(list[i].path,path)) return &list[i];
  return NULL;
}

static void mount_location_lost(const char *path) {
  for (int i = 0; i < tab_count; ++i)
    if (!tabs[i]->lost_volume && within_location(tabs[i]->dir,path)) tabs[i]->lost_volume = strdup(path);
  if (within_location(clipboard_files.path,path)) files_clear_transfer();
  if (transfer_drag.active && within_location(transfer_drag.destination,path)) files_drag_cancel();
}

static bool volumes_received(char *body) {
  if (strncmp(body,"V\n",2)) return false;
  body += 2;
  struct Volume next[VOLUME_LIMIT];
  int count = 0;
  bool more = false, valid = true;
  while (*body) {
    char *line = strsep(&body,"\n");
    if (body && !*body && !strcmp(line,"+")) { more = true; break; }
    char *id_text = strsep(&line,"\t"), *kind = strsep(&line,"\t"), *raw = strsep(&line,"\t");
    bool external = kind && !strcmp(kind,"e");
    char *token = external ? strsep(&line,"\t") : NULL;
    char path[PATH_MAX];
    uint64_t id;
    if (!body || !line || !*line || !kind || (!external && strcmp(kind,"d") && strcmp(kind,"n")) ||
        count == VOLUME_LIMIT || !file_wire_numbers(id_text,&id,1) || external != (id == 0) ||
        (external && (!token || strlen(token) != 64 || strspn(token,"0123456789abcdef") != 64)) ||
        !file_wire_decode_path(raw,path,sizeof path) || path[0] != '/') {
      valid = false;
      break;
    }
    size_t offset = strlen(path)+1;
    size_t label_end = offset+strlen(line)+1;
    char *data = malloc(label_end+(external ? 65 : 0));
    if (!data) { valid = false; break; }
    memcpy(data,path,offset);
    next[count++] = (struct Volume){id,data,strcpy(data+offset,line),
                                   external ? strcpy(data+label_end,token) : NULL,*kind == 'n'};
  }
  if (!valid) {
    for (int i = 0; i < count; ++i) free(next[i].path);
    return false;
  }
  if (!more)
    for (int i = 0; i < volumes.count; ++i) {
      const struct Volume *old = &volumes.items[i];
      if (old->id && !find_volume(next,count,old->id,old->path)) mount_location_lost(old->path);
    }
  clear_volumes();
  memcpy(volumes.items,next,(size_t)count*sizeof *next);
  volumes.count = count;
  volumes.more = more;
  return true;
}

static bool block_hotplug(const char *message,size_t bytes) {
  const char subsystem[] = "SUBSYSTEM=block";
  for (const char *entry = message, *end = message+bytes; entry < end;) {
    const char *next = memchr(entry,0,(size_t)(end-entry));
    if (!next) break;
    if (next-entry == sizeof subsystem-1 && !memcmp(entry,subsystem,sizeof subsystem)) return true;
    entry = next+1;
  }
  return false;
}

static void poll_volumes(bool visible) {
  if (volumes.stream >= 0) {
    while (volumes.bytes < OUTPUT_BYTES-1) {
      ssize_t count = read(volumes.stream,volumes.snapshot+volumes.bytes,OUTPUT_BYTES-1-volumes.bytes);
      if (count > 0) { volumes.bytes += (size_t)count; continue; }
      if (count < 0 && errno == EINTR) continue;
      if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
      volumes.complete = count == 0;
      break;
    }
    if (volumes.complete || volumes.bytes == OUTPUT_BYTES-1) {
      close(volumes.stream);
      volumes.stream = -1;
    } else if (errno != EAGAIN && errno != EWOULDBLOCK) {
      close(volumes.stream);
      volumes.stream = -1;
    }
  }
  if (volumes.child > 0 && volumes.stream < 0) {
    int status;
    pid_t done = waitpid(volumes.child,&status,WNOHANG);
    if (done > 0 || (done < 0 && errno == ECHILD)) {
      if (done > 0 && volumes.complete && WIFEXITED(status) && !WEXITSTATUS(status)) {
        volumes.snapshot[volumes.bytes] = 0;
        volumes_received(volumes.snapshot);
      } else if (done > 0 && visible && !volumes.legacy && WIFEXITED(status) && WEXITSTATUS(status) != 0) {
        // 救援 USB 可單獨換桌面，舊版工具仍可列出已掛載的位置。
        volumes.legacy = volumes.refresh = true;
      }
      free(volumes.snapshot);
      volumes.snapshot = NULL;
      volumes.child = 0;
      desktop_invalidate();
    }
  }
  if (!visible) return;
  if (!volumes.watching) {
    volumes.watch = open("/proc/self/mounts",O_RDONLY|O_CLOEXEC);
    volumes.hotplug = linux_hotplug_open();
    volumes.watching = volumes.refresh = true;
  }
  struct pollfd watch = {volumes.watch,POLLPRI,0};
  if (volumes.watch >= 0 && poll(&watch,1,0) > 0 && (watch.revents & POLLPRI)) volumes.refresh = true;
  if (volumes.hotplug >= 0 && linux_hotplug_changed(volumes.hotplug,block_hotplug)) volumes.refresh = true;
  if (volumes.child > 0 || !volumes.refresh) return;
  volumes.refresh = volumes.complete = false;
  volumes.bytes = 0;
  volumes.snapshot = malloc(OUTPUT_BYTES);
  if (!volumes.snapshot) return;
  volumes.child = desktop_list_volumes(&volumes.stream,!volumes.legacy);
  if (volumes.child <= 0) {
    free(volumes.snapshot);
    volumes.snapshot = NULL;
    return;
  }
  if (fcntl(volumes.stream,F_SETFL,O_NONBLOCK) != 0) {
    close(volumes.stream);
    volumes.stream = -1;
    kill(volumes.child,SIGTERM);
  } else {
    shutdown(volumes.stream,SHUT_WR);
  }
  desktop_invalidate();
}

static const char *tree_path(const struct FolderNode *node) {
  if (node->title == T_files_home) return workspace.home;
  if (node->title == T_files_root) return "/";
  return node->path;
}

static void tree_roots(void) {
  if (workspace.tree_count) return;
  workspace.tree = calloc(2,sizeof *workspace.tree);
  if (!workspace.tree) return;
  workspace.tree[0].title = T_files_home;
  workspace.tree[1].title = T_files_root;
  workspace.tree_count = 2;
}

static bool folder_record(struct FolderNode *node, const char *parent, int depth, char *line) {
  char name[NAME];
  char *raw = strsep(&line,"\t");
  if (!line || !file_wire_decode_path(raw,name,sizeof name) || strchr(name,'/') ||
      !strcmp(name,".") || !strcmp(name,"..")) return false;
  size_t parent_bytes = strcmp(parent,"/") ? strlen(parent) : 0;
  size_t path_bytes = parent_bytes+strlen(name)+2;
  if (path_bytes > PATH_MAX) return false;
  char *data = malloc(path_bytes+strlen(line)+1);
  if (!data) return false;
  snprintf(data,path_bytes,"%.*s/%s",(int)parent_bytes,parent,name);
  *node = (struct FolderNode){.path=data,.name=strcpy(data+path_bytes,line),.depth=depth};
  return true;
}

static unsigned folders_received(const char *offset, char *body) {
  int parent = files->tree_parent, first = files->tree_after;
  int depth = workspace.tree[parent].depth+1, count = 0;
  bool replacing = first < workspace.tree_count && workspace.tree[first].depth == depth && workspace.tree[first].next;
  int end = first + replacing;
  if (files->tree_refresh)
    while (end < workspace.tree_count && workspace.tree[end].depth >= depth) end++;
  const char *path = tree_path(&workspace.tree[parent]);
  struct FolderNode nodes[PAGE+1];
  char *tail;
  size_t next = strtoull(offset,&tail,10);
  if (tail == offset || *tail || !body || !path) return T_files_io;
  unsigned error = 0;
  while (*body) {
    char *line = strsep(&body,"\n");
    if (count == PAGE || !body || !folder_record(&nodes[count],path,depth,line)) {
      error = T_files_io;
      break;
    }
    count++;
  }
  if (!error && next)
    nodes[count++] = (struct FolderNode){.title=T_files_more_folders,.next=next,.depth=depth};
  int total = workspace.tree_count-end+first+count;
  if (!error && total > TREE_LIMIT) error = T_files_tree_limit;
  if (!error && total > workspace.tree_count) {
    struct FolderNode *tree = realloc(workspace.tree,(size_t)total*sizeof *tree);
    if (!tree) error = T_files_io;
    else workspace.tree = tree;
  }
  if (error) {
    for (int i = 0; i < count; i++) free(nodes[i].path);
    return error;
  }
  tree_replace(first,end,nodes,count);
  workspace.tree[parent].expanded = true;
  scroll_bar_show(&workspace.tree_scroll,hal.millis());
  return 0;
}

static bool read_modified(struct Entry *entry, const char *stamp) {
  if (!stamp || strlen(stamp) >= sizeof entry->modified) return false;
  if (!*stamp) return true;
  char *end;
  errno = 0;
  long long seconds = strtoll(stamp,&end,10);
  if (errno || end == stamp || *end != ':') return false;
  uint64_t nanos;
  if (!file_wire_numbers(end+1,&nanos,1) || nanos >= 1000000000) return false;
  snprintf(entry->modified,sizeof entry->modified,"%s",stamp);
  time_t when = (time_t)seconds;
  struct tm local;
  if ((long long)when == seconds && localtime_r(&when,&local) &&
      !strftime(entry->date,sizeof entry->date,"%Y-%m-%d %H:%M",&local)) entry->date[0] = 0;
  return true;
}

static bool listing(char *header, char *body, enum ListFormat format) {
  bool trash = format == LIST_TRASH;
  char *dir = trash ? NULL : strsep(&header, "\t");
  char *offset = strsep(&header, "\t"), *total = strsep(&header, "\t");
  if (!offset || !total) return false;
  char directory[PATH_MAX];
  if (!trash && (!dir || !header || strlen(header) >= sizeof files->path_label ||
      !file_wire_decode_path(dir,directory,sizeof directory) || directory[0] != '/')) return false;
  struct Entry entries[PAGE];
  int count = 0;
  while (count < PAGE && body && *body) {
    char *line = strsep(&body, "\n");
    char *kind = strsep(&line, "\t"), *size = strsep(&line, "\t"), *name = strsep(&line, "\t");
    char *stamp = format == LIST_DETAILS || format == LIST_BADGES ? strsep(&line,"\t") : NULL;
    char *tags = format == LIST_BADGES ? strsep(&line,"\t") : NULL;
    char *text = trash ? strsep(&line, "\t") : line;
    char *date = trash ? strsep(&line, "\t") : NULL;
    struct Entry *entry = &entries[count];
    memset(entry,0,sizeof *entry);
    if (!kind || strlen(kind) != 1 || !size || !name || !text || strlen(text) >= sizeof entry->label ||
        !file_wire_decode_path(name, entry->name, sizeof entry->name)) return false;
    if (trash && (!date || !line || strlen(date) >= sizeof entry->date || strlen(line) >= sizeof entry->original))
      return false;
    if ((format == LIST_DETAILS || format == LIST_BADGES) && !read_modified(entry,stamp)) return false;
    if (format == LIST_BADGES) {
      uint64_t mask;
      if (!tags || !file_wire_numbers(tags,&mask,1) || mask >= (1u<<TAG_COUNT)) return false;
      entry->tags = (uint8_t)mask;
    }
    entry->kind = kind[0];
    entry->size = strtoull(size, NULL, 10);
    snprintf(entry->label, sizeof entry->label, "%s", text);
    if (trash) {
      snprintf(entry->date,sizeof entry->date,"%s",date);
      snprintf(entry->original,sizeof entry->original,"%s",line);
    }
    count++;
  }
  if (body && *body) return false;
  if (trash) files->trash_empty_supported = header && !strcmp(header,"trash_empty");
  if (!trash) {
    if (files->picked_from_trash || strcmp(files->dir,directory)) {
      clear_selection();
      files->picked_from_trash = false;
      files->batch_report = false;
    }
    record_visit(directory);
    // 只監看檔案服務已確認可列出的目錄。
    // 重新讀取一次，涵蓋首次讀取到註冊監看之間的變動。
    if (watch_directory(files,directory)) note_directory_change(&files->watch,hal.millis());
    snprintf(files->dir,sizeof files->dir,"%s",directory);
    snprintf(files->path_label,sizeof files->path_label,"%s",header);
    if (!workspace.home && files->home_request) workspace.home = strdup(files->dir);
  }
  files->start = strtoull(offset,NULL,10);
  files->total = strtoull(total,NULL,10);
  memcpy(files->entries,entries,(size_t)count*sizeof entries[0]);
  files->count = count;
  find_picked_row();
  files->top = 0;
  files->selection_cursor = 0;
  return true;
}

static bool directory_listing(char *header, char *body) {
  bool browsing = files->request == LIST || files->request == REVEAL_ITEM || files->request == PREFIX_ITEM;
  if (!strncmp(header,"L3\t",3) && listing(header+3,body,LIST_BADGES)) {
    if (browsing) workspace.listing_api = LISTING_TAGS;
    return true;
  }
  if (!strncmp(header,"L2\t",3) && listing(header+3,body,LIST_DETAILS)) {
    if (browsing) workspace.listing_api = files->list_options.api;
    return true;
  }
  if (!strncmp(header,"L\t",2) && listing(header+2,body,LIST_LEGACY)) {
    if (browsing) workspace.listing_api = LISTING_LEGACY;
    return true;
  }
  return false;
}

static unsigned error_message(const char *code) {
  if (files->request == PREFIX_ITEM) {
    if (!strcmp(code,"prefix_missing")) return T_files_prefix_missing;
    if (!strcmp(code,"invalid")) return T_files_prefix_invalid;
  }
  if (files->request == LIST && files->list_options.order.column == SORT_KIND && !strcmp(code,"invalid"))
    return T_files_sort_kind_unavailable;
  if (files->request == RESOLVE_LINK_TARGET) {
    if (!strcmp(code,"missing")) return T_files_link_target_missing;
    if (!strcmp(code,"link_loop")) return T_files_link_target_loop;
  }
  if (files->request == INFO_TEXT_DIFF) {
    if (!strcmp(code,"diff_binary")) return T_files_diff_binary;
    if (!strcmp(code,"diff_limit")) return T_files_diff_limit;
    if (!strcmp(code,"diff_tool")) return T_files_diff_tool;
    if (!strcmp(code,"diff_timeout")) return T_files_diff_timeout;
    if (!strcmp(code,"changed")) return T_files_compare_changed;
  }
  if (files->request == TAG_READ || files->request == TAG_CHANGE) {
    if (!strcmp(code,"unsupported") || !strcmp(code,"invalid")) return T_files_tags_unsupported;
    if (!strcmp(code,"changed")) return T_files_tags_changed;
  }
  if (files->request == TAG_BATCH_READ || files->request == TAG_BATCH_CHANGE) {
    if (!strcmp(code,"unsupported") || !strcmp(code,"invalid")) return T_files_tags_unsupported;
    if (!strcmp(code,"changed") || !strcmp(code,"missing")) return T_files_tags_batch_changed;
  }
  if (files->request == OPEN_HANDLERS && !strcmp(code,"unsupported"))
    return files->chooser.setting_default ? T_files_default_app_unsupported : T_files_open_with_none;
  if (files->request == SAVE_DEFAULT_APP && !strcmp(code,"unsupported")) return T_files_open_with_none;
  if (files->request == SAVE_DEFAULT_APP && !strcmp(code,"changed")) return T_files_permissions_stale;
  if (files->request == BATCH_RENAME && !strcmp(code,"changed")) return T_files_rename_stale;
  if (files->batch_on_mount && (files->request == BATCH_COPY || files->request == BATCH_DROP) && !strcmp(code,"changed"))
    return T_io_gone;
  if (files->request == RENAME_HISTORY_STATUS || files->request == RENAME_HISTORY_APPLY) {
    if (!strcmp(code,"changed")) return T_files_undo_rename_changed;
    if (!strcmp(code,"exists")) return files->redo_rename ? T_files_redo_rename_conflict : T_files_undo_rename_conflict;
    if (!strcmp(code,"invalid")) return files->redo_rename ? T_files_redo_rename_unavailable : T_files_undo_rename_unavailable;
  }
  if (files->request == PREVIEW_MATCH && !strcmp(code,"preview_limits")) return T_files_search_match_limit;
  if ((files->request == MOUNT_LOCATION || files->request == NETWORK_LOCATION || files->request == MOUNT_VOLUME ||
       files->request == UNMOUNT_VOLUME) && !strcmp(code,"mount_gone"))
    return T_io_gone;
  if (files->request == MOUNT_VOLUME) {
    if (!strcmp(code,"mount_busy")) return T_files_mount_busy;
    if (!strcmp(code,"mount_unsupported")) return T_files_mount_unsupported;
  }
  if (files->request == UNMOUNT_VOLUME) {
    if (!strcmp(code,"mount_busy")) return T_files_mount_busy;
    if (!strcmp(code,"mount_protected")) return T_files_mount_protected;
    if (!strcmp(code,"permission")) return T_files_unmount_denied;
  }
  if (files->request == RESTORE_ITEM || files->request == BATCH_RESTORE) {
    if (!strcmp(code,"missing") && !files->batch_target) return T_files_restore_missing;
    if (!strcmp(code,"cross_device") && files->batch_target) return T_files_restore_same_disk;
    if (!strcmp(code,"unsupported")) return T_files_trash_unknown;
  }
  if ((files->request == TRASH_ITEM || files->request == BATCH_TRASH) && !strcmp(code, "cross_device"))
    return T_files_trash_unavailable;
  static const struct { const char *code; unsigned text; } errors[] = {
    {"permission", T_files_permission}, {"missing", T_files_missing}, {"exists", T_files_exists},
    {"not_directory", T_files_not_directory},
    {"network_address", T_files_network_address}, {"network_unmounted", T_files_network_unmounted},
    {"table_invalid", T_files_table_invalid},
    {"cross_device", T_files_cross_device},
    {"storage_full", T_files_zip_full},
    {"move_incomplete", T_files_move_incomplete},
    {"cancelled", T_files_transfer_cancelled},
    {"preview_limits", T_files_preview_limits},
    {"pdf_engine", T_files_pdf_engine}, {"pdf_password", T_files_pdf_password},
    {"pdf_invalid", T_files_pdf_invalid}, {"pdf_timeout", T_files_pdf_timeout},
    {"invalid_image", T_files_invalid_image},
    {"match_gone", T_files_search_match_gone},
    {"search_pattern", T_files_search_pattern_invalid},
    {"search_criteria", T_files_search_criteria_invalid},
    {"app_manifest_limit", T_app_review_limit}, {"app_manifest_invalid", T_app_error},
    {"manifest_invalid", T_files_manifest_invalid},
    {"manifest_empty", T_files_manifest_empty}, {"manifest_limit", T_files_manifest_limit},
    {"manifest_kind", T_files_manifest_kind},
    {"app_manifest_changed", T_app_review_changed},
    {"invalid", T_files_invalid},
    {"changed", T_files_info_changed},
    {"archive_invalid", T_files_zip_invalid}, {"archive_unsupported", T_files_zip_unsupported},
    {"archive_password", T_files_zip_password},
    {"archive_limit", T_files_zip_limit}, {"archive_full", T_files_zip_full},
    {"favorites_full", T_files_favorites_full},
    {"saved_search_full", T_files_saved_search_full},
    {"selection_limit", T_files_selection_limit},
  };
  for (unsigned i = 0; i < sizeof errors / sizeof errors[0]; i++)
    if (!strcmp(code, errors[i].code)) return errors[i].text;
  if (!strcmp(code, "unsupported"))
    return decoding_preview() ? T_files_unsupported : T_files_change_unsupported;
  return T_files_io;
}

static void open_entry_at(int index, bool preview_only);
static bool start_preview(const char *path, const char *label, char kind, bool preview_only);
static bool start_hex_page(uint64_t offset,bool reload);
static void open_properties(const char *path, const char *name, bool trashed);
static void close_properties(void);
static bool open_volume_users(const struct Volume *volume,bool after_eject);
static bool path_in(const char *directory, const char *name, char *output, size_t cap);
static void open_zip(const char *path, const char *name, bool quick_preview);
static void measure_folder(void);
static void start_folder_measurement(enum UsageProtocol protocol);

static int file_column_step(void) {
  return files->view == BROWSER && files->icon_view && files->icon_columns > 0 ? files->icon_columns : 1;
}
static void show_row(int index) {
  int visible = files->visible > 0 ? files->visible : 1;
  int step = file_column_step();
  if (index < files->top) {
    files->top -= (files->top-index+step-1)/step*step;
    if (files->top < 0) files->top = 0;
  }
  if (index >= files->top + visible)
    files->top += (index-files->top-visible+step)/step*step;
}

static void select_row(int index) {
  files->selection = index;
  show_row(index);
}

static void pick_row(int index, bool toggle) {
  const char *name = files->entries[index].name;
  int previous = pick_index(&files->picked,name);
  if (!toggle) clear_selection();
  bool remove = toggle && previous >= 0;
  if (remove) remove_pick(&files->picked,previous);
  else if (!add_pick(&files->picked,name)) {
    notify(files->picked.count == SELECTION_LIMIT ? T_files_selection_limit : T_files_io);
    return;
  }
  if (remove) {
    find_picked_row();
    snprintf(files->anchor,sizeof files->anchor,"%s",files->picked.count ? files->picked.names[0] : "");
  } else {
    snprintf(files->anchor,sizeof files->anchor,"%s",name);
    select_row(index);
  }
  files->batch_report = false;
  notify(0);
}

static void pick_named_row(const char *name) {
  for (int index=0;index<files->count;++index) {
    if (strcmp(files->entries[index].name,name)) continue;
    pick_row(index,false);
    scroll_bar_show(&files->main_scroll,hal.millis());
    return;
  }
  notify(T_files_missing);
}

// 起點在本頁時直接使用畫面上的排序。跨頁才請檔案服務解析兩端之間的完整清單。
static void extend_file_range(int index) {
  int origin = 0;
  while (origin < files->count && strcmp(files->entries[origin].name,files->anchor)) ++origin;
  if (origin == files->count) {
    select_names(files->anchor,files->entries[index].name);
    if (files->child > 0) files->range_endpoint = index;
    return;
  }
  struct Picked next = {0};
  int first = origin < index ? origin : index;
  int last = origin > index ? origin : index;
  for (int i = first; i <= last; ++i) {
    if (!add_pick(&next,files->entries[i].name)) {
      free_picks(&next);
      notify(T_files_io);
      return;
    }
  }
  free_picks(&files->picked);
  files->picked = next;
  files->batch_report = false;
  select_row(index);
  notify(0);
}

static void focus_file_row(int index, bool extend) {
  if (files->selection_mode) {
    files->selection_cursor = index;
    show_row(index);
  } else if (extend && *files->anchor) extend_file_range(index);
  else pick_row(index,false);
}

static void prefix_response(char *header,char *body) {
  if (!strncmp(header,"E\t",2)) {
    notify(error_message(header+2));
    return;
  }
  char name[NAME];
  char *listing_header = strsep(&body,"\n");
  if (strncmp(header,"P1\t",3) || !file_wire_decode_path(header+3,name,sizeof name) ||
      !*name || strchr(name,'/') || !listing_header || !directory_listing(listing_header,body)) {
    notify(T_files_io);
    return;
  }
  files->view = BROWSER;
  files->input[0] = 0;
  pick_named_row(name);
}

static void reveal_response(char *header, char *body) {
  char *path = files->list_path;
  files->list_path = NULL;
  unsigned notice = files->list_notice;
  files->list_notice = 0;
  if (!path) { notify(T_files_io); return; }
  if (!strcmp(header,"E\tinvalid")) {
    char *slash = strrchr(path,'/');
    if (slash == path) ++slash;
    *slash = 0;
    list(path,0);
    if (files->child > 0 && !files->request_cancelled) {
      files->list_notice = notice ? notice : T_files_reveal_unavailable;
      if (files->view == BROWSER) clear_matches();
    }
  } else if (!strncmp(header,"E\t",2)) {
    notify(error_message(header+2));
  } else if (directory_listing(header,body)) {
    files->order = files->list_options.order;
    files->show_hidden = files->list_options.show_hidden;
    if (files->view == PROPERTIES) close_properties();
    if (files->view == SEARCH_RESULTS) clear_matches();
    files->view = BROWSER;
    pick_named_row(strrchr(path,'/')+1);
    if (notice) notify(notice);
  } else notify(T_files_io);
  free(path);
}

static void keep_failed(struct Picked *items, const bool *failed) {
  int kept = 0;
  for (int i = 0; i < items->count; ++i) {
    if (failed[i]) items->names[kept++] = items->names[i];
    else free(items->names[i]);
  }
  items->count = kept;
}

static void invalidate_batch_paths(bool changed) {
  for (int i = 0; changed && i < tab_count; ++i) {
    struct Files *tab = tabs[i];
    if (tab == files) continue;
    if ((files->batch_source && !strcmp(tab->dir,files->batch_source)) ||
        (files->batch_target && !strcmp(tab->dir,files->batch_target))) tab->refresh_listing = true;
  }
  free(files->batch_source);
  free(files->batch_target);
  files->batch_source = files->batch_target = NULL;
}

static void refresh_after_restore(void) {
  ++workspace.trash_revision;
  tree_changed();
  for (int i = 0; i < tab_count; ++i)
    if (tabs[i]->view == BROWSER) tabs[i]->refresh_listing = true;
}

static bool finish_batch(char *header, char *body) {
  uint64_t totals[2];
  if (!body || !file_wire_numbers(header,totals,2) || totals[0] > (uint64_t)files->batch_count ||
      totals[1] != (uint64_t)files->batch_count-totals[0]) return false;
  bool failed[SELECTION_LIMIT] = {0};
  unsigned first_error = 0;
  bool published = false;
  for (uint64_t i = 0; i < totals[1]; ++i) {
    char *line = strsep(&body,"\n");
    char *index = strsep(&line,"\t");
    uint64_t number;
    if (!body || !line || !*line || !file_wire_numbers(index,&number,1) ||
        number >= (uint64_t)files->batch_count || failed[number]) return false;
    failed[number] = true;
    bool incomplete = !strcmp(line,"move_incomplete");
    if (!first_error || incomplete || (!published && !strcmp(line,"cancelled")))
      first_error = error_message(line);
    published |= incomplete;
  }
  if (*body) return false;
  if (files->request == BATCH_MOVE && files->batch_clipboard_cut &&
      files->transfer_revision == clipboard_files.revision) {
    keep_failed(&clipboard_files.group,failed);
    if (totals[0]) {
      if (clipboard_files.group.count == 0) files_clear_transfer();
      else ++clipboard_files.revision;
    }
  }
  if (files->request == BATCH_TRASH) {
    keep_failed(&files->picked,failed);
    files->anchor[0] = 0;
    if (totals[0]) ++workspace.trash_revision;
  }
  if (files->request == BATCH_RESTORE) {
    keep_failed(&files->picked,failed);
    files->anchor[0] = 0;
    if (totals[0]) refresh_after_restore();
  }
  if (files->request == BATCH_DROP && totals[0]) {
    keep_failed(&files->picked,failed);
    files->anchor[0] = 0;
  }
  if (files->request == BATCH_GROUP) {
    if (files->batch_selection) keep_failed(&files->picked,failed);
    else if (totals[0]) files->selection = -1;
    files->anchor[0] = 0;
    files->view = BROWSER;
  }
  if ((batch_creates_sibling(files->request) || files->request == BATCH_RENAME) &&
      files->batch_selection && totals[0] && (totals[1] || files->request == BATCH_RENAME)) {
    keep_failed(&files->picked,failed);
    files->anchor[0] = 0;
  }
  files->batch_done = (int)totals[0];
  files->batch_failed = (int)totals[1];
  files->batch_error = first_error;
  files->batch_report = true;
  record_transfer_result((unsigned)totals[0],(unsigned)totals[1],first_error);
  files->rename_result_label = 0;
  if (files->request == BATCH_RENAME) {
    files->batch_done -= files->rename_skipped;
    free_rename();
    files->view = BROWSER;
  }
  const char *modified = files->batch_target ? files->batch_target : files->batch_source;
  bool reload = !batch_creates_sibling(files->request) || (modified && !strcmp(files->dir,modified));
  invalidate_batch_paths(totals[0] > 0 || published || files->request == BATCH_GROUP);
  if (files->request != BATCH_SYMLINK && files->request != BATCH_RESTORE) tree_changed();
  if (files->request == BATCH_RESTORE && !files->disposed) trash_page(files->start);
  else if (reload && !files->disposed && files->view != TRASH) list(files->dir,files->start);
  else desktop_invalidate();
  return true;
}

static void report_batch_failure(void) {
  record_transfer_result(0,0,T_files_io);
  invalidate_batch_paths(true);
  if (files->request == BATCH_RESTORE) refresh_after_restore();
  else if (files->request != BATCH_SYMLINK) tree_changed();
  if (files->disposed) return;
  if (files->request == BATCH_RENAME) files->rename_draft->ready = false;
  if (files->request == BATCH_RESTORE) trash_page(files->start);
  else if (files->view == BROWSER) list(files->dir,files->start);
  if (files->child > 0) files->list_notice = T_files_io;
  else notify(T_files_io);
}

static void reload_after_change(bool trashed) {
  bool form = files->view == NEW_FOLDER || files->view == RENAME;
  if (!trashed && (files->view == TRASH || (form && files->form_return == TRASH))) {
    files->view = TRASH;
    notify(0);
    return;
  }
  const char *directory = *files->dir ? files->dir : ".";
  if (trashed || files->view == RENAME) {
    const char *target = files->selected_path;
    size_t length = strlen(target);
    const char *slash = strrchr(target,'/');
    if (slash && !strncmp(directory,target,length) &&
        (!directory[length] || directory[length]=='/')) {
      char next[PATH_MAX];
      if (!trashed) {
        int count = snprintf(next,sizeof next,"%.*s%s%s",(int)(slash-target+1),target,
                             files->input,directory+length);
        if (count >= 0 && (size_t)count < sizeof next) { list(next,0); return; }
      }
      int parent = slash==target ? 1 : (int)(slash-target);
      snprintf(next,sizeof next,"%.*s",parent,target);
      list(next,0);
      return;
    }
  }
  list(directory,files->start);
}

static bool zip_list(size_t first);

static bool read_zip_page(char *header, const char *body) {
  uint64_t bounds[2];
  struct ZipView *zip = files->zip;
  const char *revision = "";
  if (!zip->legacy) {
    char *separator = strrchr(header,'\t');
    if (!separator) return false;
    *separator = 0;
    revision = separator+1;
    size_t length = strlen(revision);
    if (!length || length >= sizeof zip->revision || strspn(revision,"0123456789abcdef:-") != length)
      return false;
  }
  if (!body || !file_wire_numbers(header,bounds,2) || bounds[0] > bounds[1] || bounds[1] > SIZE_MAX)
    return false;
  char *data = strdup(body);
  if (!data) return false;
  struct ZipEntry rows[PAGE];
  int count = 0;
  char *cursor = data;
  while (cursor && *cursor && count < PAGE) {
    char *record = strsep(&cursor,"\n");
    char *kind = strsep(&record,"\t");
    char *size = strsep(&record,"\t");
    char *compressed = strsep(&record,"\t");
    uint64_t unpacked[1], packed[1];
    if (!record || strlen(kind) != 1 || !strchr("dflo",kind[0]) ||
        !file_wire_numbers(size,unpacked,1) || !file_wire_numbers(compressed,packed,1)) {
      free(data);
      return false;
    }
    rows[count++] = (struct ZipEntry){unpacked[0],packed[0],record,kind[0]};
  }
  size_t remaining = (size_t)(bounds[1]-bounds[0]);
  if ((cursor && *cursor) || (size_t)count != (remaining < PAGE ? remaining : PAGE)) {
    free(data);
    return false;
  }
  free(zip->data);
  zip->data = data;
  strcpy(zip->revision,revision);
  zip->first = (size_t)bounds[0];
  zip->total = (size_t)bounds[1];
  zip->count = count;
  zip->top = 0;
  memcpy(zip->rows,rows,(size_t)count*sizeof *rows);
  return true;
}

static unsigned finish_zip(char *record) {
  char name[NAME], *kind = strsep(&record,"\t"), *encoded = strsep(&record,"\t");
  if (!record || strlen(kind)!=1 || !strchr("df",kind[0]) || !file_wire_decode_path(encoded,name,sizeof name) ||
      strchr(name,'/') || !strcmp(name,".") || !strcmp(name,"..")) return T_files_io;
  if (files->request == ZIP_PACK) {
    if (files->view == BROWSER) {
      list(files->dir,files->start);
      if (files->child > 0) files->list_notice = T_files_zip_created;
    }
    return T_files_zip_created;
  }
  const char *slash = strrchr(files->selected_path,'/');
  if (!slash) return T_files_io;
  char path[PATH_MAX];
  int prefix = (int)(slash-files->selected_path);
  if (files->request == ZIP_MEMBER) {
    if (kind[0] != 'f') return T_files_io;
    int length = snprintf(path,sizeof path,"%.*s/%s",prefix,files->selected_path,name);
    if (length < 0 || (size_t)length >= sizeof path) return T_files_invalid;
    files_text_created(path);
    return T_files_zip_member_saved;
  }
  int length = kind[0]=='d' ? snprintf(path,sizeof path,"%.*s/%s",prefix,files->selected_path,name) :
                              snprintf(path,sizeof path,"%.*s",prefix ? prefix : 1,files->selected_path);
  if (length < 0 || (size_t)length >= sizeof path) return T_files_invalid;
  clear_zip();
  clear_matches();
  tree_changed();
  files->refresh_listing = false;
  list(path,0);
  if (files->child > 0) files->list_notice = T_files_zip_extracted;
  else files->view = BROWSER;
  return T_files_zip_extracted;
}

static bool usable_rank_path(const char *path) {
  for (;;) {
    size_t length = strcspn(path,"/");
    if (!length || (length == 1 && *path == '.') || (length == 2 && !memcmp(path,"..",2))) return false;
    if (!path[length]) return true;
    path += length+1;
  }
}

static bool read_usage_rank(struct UsageRank *rank,uint64_t total,char nested,int limit) {
  char *cursor = rank->data;
  while (cursor && *cursor && rank->count < limit) {
    char *line = strsep(&cursor,"\n");
    char *kind = strsep(&line,"\t"), *size = strsep(&line,"\t"), *name = strsep(&line,"\t");
    uint64_t bytes;
    if (strlen(kind) != 1 || (nested ? *kind!=nested : !strchr("dflo",*kind)) || !size || !name || !line || !*line ||
        !file_wire_numbers(size,&bytes,1) || bytes > total ||
        !file_wire_decode_path(name,name,nested ? PATH_MAX : NAME) ||
        !usable_rank_path(name) || (!nested && strchr(name,'/')))
      return false;
    if (rank->count && bytes > rank->items[rank->count-1].bytes) return false;
    char *parent = NULL;
    char *slash = nested ? strrchr(line,'/') : NULL;
    if (slash) { parent = line; *slash = 0; line = slash+1; }
    rank->items[rank->count++] = (struct UsageRankItem){.bytes=bytes,.name=name,.label=line,.parent=parent,.kind=*kind};
  }
  return (!cursor || !*cursor) && (uint64_t)rank->count ==
         (rank->total < (uint64_t)limit ? rank->total : (uint64_t)limit);
}

static struct UsageRank *load_usage_rank(const char *data,size_t length,uint64_t count,uint64_t total,char nested,int limit) {
  struct UsageRank *rank = calloc(1,sizeof *rank);
  if (!rank) return NULL;
  rank->data = strndup(data,length);
  rank->selected = -1;
  rank->total = count;
  if (rank->data && read_usage_rank(rank,total,nested,limit)) return rank;
  usage_rank_free(rank);
  return NULL;
}

static bool read_usage_types(struct UsageTypes *types,const char *body,const char *limit,uint64_t total) {
  uint64_t sum = 0, previous = total;
  unsigned seen = 0;
  while (body < limit) {
    const char *end = memchr(body,'\n',(size_t)(limit-body));
    char row[72];
    if (!end || end == body || (size_t)(end-body) >= sizeof row || types->count == USAGE_TYPE_LIMIT)
      return false;
    memcpy(row,body,(size_t)(end-body));
    row[end-body] = 0;
    char *values = row;
    const char *name = strsep(&values,"\t");
    unsigned id = 0;
    while (id < USAGE_TYPE_LIMIT && strcmp(name,usage_types[id].key)) ++id;
    uint64_t parsed[2];
    if (id == USAGE_TYPE_LIMIT || (seen & (1u << id)) ||
        !file_wire_numbers(values,parsed,2) || parsed[0] > previous || !parsed[1])
      return false;
    seen |= 1u << id;
    previous = parsed[0];
    sum = parsed[0] > UINT64_MAX-sum ? UINT64_MAX : sum+parsed[0];
    types->rows[types->count].bytes = parsed[0];
    types->rows[types->count].items = parsed[1];
    types->rows[types->count++].title = usage_types[id].title;
    body = end+1;
  }
  return types->count && sum == total;
}

static bool read_usage_groups(struct UsageGroups *groups,const char *body,uint64_t total,enum UsageTab tab) {
  bool by_type = tab == USAGE_TYPES;
  const struct UsageLabel *labels = by_type ? usage_types : tab == USAGE_AGES ? usage_ages : usage_sizes;
  int count = by_type ? USAGE_TYPE_LIMIT : tab == USAGE_AGES ? USAGE_AGE_LIMIT : USAGE_SIZE_LIMIT;
  const char *end = strchr(body,'\n');
  char header[96];
  if (!end || (size_t)(end-body) >= sizeof header) return false;
  memcpy(header,body,(size_t)(end-body));
  header[end-body] = 0;
  if (!file_wire_numbers(header,&groups->total,1) || groups->total > total) return false;
  if (by_type && groups->total != total) return false;
  unsigned seen = 0;
  uint64_t previous_bytes = total;
  groups->selected = -1;
  body = end+1;
  int previous = -1;
  uint64_t remaining = groups->total;
  while (*body && !(by_type && !strncmp(body,"A\t",2)) && !(tab == USAGE_AGES && !strncmp(body,"S\t",2))) {
    end = strchr(body,'\n');
    if (strncmp(body,"B\t",2) || !end || (size_t)(end-body) >= sizeof header) return false;
    memcpy(header,body+2,(size_t)(end-body-2));
    header[end-body-2] = 0;
    char *fields = header, *key = strsep(&fields,"\t");
    int bucket = by_type ? 0 : previous+1;
    while (bucket < count && strcmp(labels[bucket].key,key)) ++bucket;
    uint64_t values[3];
    if (bucket == count || (seen & (1u<<bucket)) || !file_wire_numbers(fields,values,3) ||
        values[0] > remaining || !values[1] || values[2] > values[1] ||
        (by_type && (values[0] > previous_bytes || (usage_types[bucket].title == T_files_usage_metadata && values[2]))))
      return false;
    seen |= 1u<<bucket;
    previous_bytes = values[0];
    const char *next = end+1;
    while (!strncmp(next,"f\t",2)) {
      const char *line = strchr(next,'\n');
      if (!line) return false;
      next = line+1;
    }
    int index = groups->buckets.count;
    groups->files[index] = load_usage_rank(end+1,(size_t)(next-end-1),values[2],values[0],'f',USAGE_AGE_RANK_LIMIT);
    if (!groups->files[index]) return false;
    groups->buckets.rows[index].bytes = values[0];
    groups->buckets.rows[index].items = values[1];
    groups->buckets.rows[index].title = labels[bucket].title;
    ++groups->buckets.count;
    remaining -= values[0];
    previous = bucket;
    body = next;
  }
  return !remaining && (!by_type || groups->buckets.count);
}

static struct UsageRank *load_nested_rank(const char *section,const char *end_rows,uint64_t total,char kind) {
  const char *count = section+3;
  char *end;
  errno = 0;
  uint64_t items = strtoull(count,&end,10);
  if (*count < '0' || *count > '9' || end >= end_rows || *end != '\n' || errno == ERANGE) return NULL;
  return load_usage_rank(end+1,(size_t)(end_rows-end-1),items,total,kind,USAGE_RANK_LIMIT);
}

static bool read_usage(char *header, const char *body) {
  uint64_t usage[USAGE_FIELDS] = {0};
  // 舊版摘要僅有五欄，不能將未提供的檔案大小顯示為零。
  if (strncmp(header,"U\t",2)) return false;
  int count = 1;
  for (const char *p = header+2; *p; ++p) if (*p == '\t') ++count;
  if ((count != USAGE_LOGICAL && count != USAGE_FIELDS) ||
      !file_wire_numbers(header+2,usage,count) ||
      usage[USAGE_REGULAR_ALLOCATED] > usage[USAGE_BYTES]) return false;
  struct UsageRank *rank = NULL;
  struct UsageRank *large = NULL, *empty = NULL, *zero = NULL;
  struct UsageGroups *types = NULL;
  struct UsageGroups *ages = NULL, *sizes = NULL;
  if (body && *body) {
    if (strncmp(body,"R\n",2)) return false;
    const char *section = strstr(body+1,"\nF\t");
    const char *categories = strstr(body+1,"\nC\n");
    const char *group_section = strstr(body+1,"\nT\t");
    if (group_section && categories) return false;
    if (group_section) categories = group_section;
    const char *age_section = strstr(body+1,"\nA\t");
    const char *size_section = strstr(body+1,"\nS\t");
    if (size_section && (!age_section || size_section <= age_section)) return false;
    const char *end_types = age_section ? age_section+1 : body+strlen(body);
    const char *end_rows = categories ? categories+1 : end_types;
    if (categories && categories >= end_types) return false;
    const char *direct = body+2;
    const char *empty_section = strstr(body+1,"\nE\t");
    const char *zero_section = strstr(body+1,"\nZ\t");
    if (zero_section && (!empty_section || zero_section >= empty_section)) return false;
    if (empty_section && (!section || empty_section >= section)) return false;
    if (section) {
      if (section >= end_rows) return false;
      large = load_nested_rank(section,end_rows,usage[USAGE_BYTES],'f');
      if (!large) goto invalid;
      if (empty_section) {
        empty = load_nested_rank(empty_section,section+1,usage[USAGE_BYTES],'d');
        if (!empty) goto invalid;
        if (zero_section) {
          zero = load_nested_rank(zero_section,empty_section+1,usage[USAGE_BYTES],'f');
          if (!zero || zero->total > large->total) goto invalid;
        }
      }
    }
    const char *first = zero_section ? zero_section : empty_section ? empty_section : section;
    size_t length = (size_t)((first ? first+1 : end_rows)-direct);
    rank = load_usage_rank(direct,length,usage[USAGE_ITEMS],usage[USAGE_BYTES],0,USAGE_RANK_LIMIT);
    if (!rank) goto invalid;
    if (categories) {
      types = calloc(1,sizeof *types);
      if (!large || !types) goto invalid;
      types->total = usage[USAGE_BYTES];
      types->selected = -1;
      if (group_section) {
        if (!read_usage_groups(types,group_section+3,types->total,USAGE_TYPES)) goto invalid;
      } else if (!read_usage_types(&types->buckets,categories+3,end_types,types->total)) goto invalid;
    }
    if (age_section) {
      ages = calloc(1,sizeof *ages);
      if (!large || !ages || !read_usage_groups(ages,age_section+3,usage[USAGE_BYTES],USAGE_AGES)) goto invalid;
    }
    if (size_section) {
      sizes = calloc(1,sizeof *sizes);
      if (!sizes || !read_usage_groups(sizes,size_section+3,ages->total,USAGE_SIZES) ||
          sizes->total != ages->total) goto invalid;
    }
  }
  struct FileInfo *info = files->info;
  usage_rank_free(info->rank);
  usage_rank_free(info->files_rank);
  usage_rank_free(info->zero_rank);
  usage_rank_free(info->empty_rank);
  usage_groups_free(info->types);
  usage_groups_free(info->ages);
  usage_groups_free(info->sizes);
  info->rank = rank;
  info->files_rank = large;
  info->zero_rank = zero;
  info->empty_rank = empty;
  info->types = types;
  info->ages = ages;
  info->sizes = sizes;
  if ((info->usage_tab == USAGE_TYPES && !types) || (info->usage_tab == USAGE_FILES && !large) ||
      (info->usage_tab == USAGE_SIZES && !sizes) || (info->usage_tab == USAGE_AGES && !ages) || (info->usage_tab == USAGE_ZERO_FILES && !zero) || (info->usage_tab == USAGE_EMPTY && !empty))
    info->usage_tab = USAGE_DIRECT;
  info->show_rank = rank != NULL;
  info->usage_count = count;
  memcpy(info->usage,usage,sizeof usage);
  info->measured = true;
  scroll_bar_show(&files->main_scroll,hal.millis());
  return true;
invalid:
  usage_rank_free(rank);
  usage_rank_free(large);
  usage_rank_free(zero);
  usage_rank_free(empty);
  usage_groups_free(types);
  usage_groups_free(ages);
  usage_groups_free(sizes);
  return false;
}

static bool read_duplicate_rows(struct UsageRank *rank,uint64_t shown) {
  unsigned group = 0, members = 0;
  uint64_t copies = 0, bytes = 0;
  char *cursor = rank->data;
  while (cursor && *cursor) {
    if (rank->count == USAGE_RANK_LIMIT) return false;
    char *line = strsep(&cursor,"\n");
    if (strncmp(line,"F\t",2)) return false;
    char *numbers = line+2, *name = numbers;
    for (unsigned i = 0; i < 3; ++i) {
      name = strchr(name,'\t');
      if (!name) return false;
      ++name;
    }
    name[-1] = 0;
    uint64_t values[3];
    char *label = strchr(name,'\t');
    if (!label || !file_wire_numbers(numbers,values,3) || values[0] == 0 ||
        values[0] > shown || values[1] < 2 || !values[2]) return false;
    *label++ = 0;
    if (!*label || !file_wire_decode_path(name,name,PATH_MAX) || !usable_rank_path(name)) return false;
    if (values[0] != group) {
      if (values[0] != group+1 || (group && members != (copies < 4 ? copies : 4))) return false;
      group = (unsigned)values[0];
      copies = values[1];
      bytes = values[2];
      members = 0;
    }
    if (values[1] != copies || values[2] != bytes || ++members > 4) return false;
    char *parent = NULL, *slash = strrchr(label,'/');
    if (slash) { parent = label; *slash = 0; label = slash+1; }
    rank->items[rank->count++] = (struct UsageRankItem){
      .bytes=bytes,.name=name,.label=label,.parent=parent,.kind='f',.group=group,.copies=copies};
  }
  return group == shown && (!group || members == (copies < 4 ? copies : 4));
}

static bool read_duplicates(char *header,const char *body) {
  uint64_t summary[DUP_FIELDS];
  if (strncmp(header,"D\t",2) || !body || !file_wire_numbers(header+2,summary,DUP_FIELDS) ||
      summary[DUP_LIMITED] > 1 || summary[DUP_SHOWN] > 4 || summary[DUP_SHOWN] > summary[DUP_GROUPS]) return false;
  struct UsageRank *rank = calloc(1,sizeof *rank);
  if (!rank) return false;
  rank->selected = -1;
  rank->data = strdup(body);
  if (!rank->data || !read_duplicate_rows(rank,summary[DUP_SHOWN])) {
    usage_rank_free(rank);
    return false;
  }
  struct FileInfo *info = files->info;
  usage_rank_free(info->duplicates);
  info->duplicates = rank;
  memcpy(info->duplicate_summary,summary,sizeof summary);
  info->duplicates_ready = true;
  scroll_bar_show(&files->main_scroll,hal.millis());
  return true;
}

static bool handler_available(enum FileHandler handler) {
  return handler != HANDLER_MEDIA || media_view_can_open();
}

static int handler_for_code(char code) {
  for (int i = 0; i < FILE_HANDLERS; ++i)
    if (code == file_handlers[i].code) return i;
  return -1;
}

static void focus_current_handler(struct FileChooser *chooser) {
  for (int i = 0; i < chooser->count; ++i) {
    if (!handler_available(chooser->choices[i])) continue;
    if (chooser->focus < 0 || (chooser->setting_default && chooser->choices[i] == chooser->current))
      chooser->focus = i;
  }
}

static void read_file_handlers(char *header) {
  if (files->view != OPEN_WITH) return;
  char *payload = header+2;
  char path[PATH_MAX];
  unsigned seen = 0;
  struct FileChooser *chooser = &files->chooser;
  if (strncmp(header,"O\t",2)) { notify(T_files_io); return; }
  const char *list = strsep(&payload,"\t");
  const char *encoded = strsep(&payload,"\t");
  if (!encoded || !file_wire_decode_path(encoded,path,sizeof path) || *path != '/' ||
      strnlen(list,FILE_HANDLERS) >= FILE_HANDLERS) { notify(T_files_io); return; }
  int count = 0;
  if (chooser->setting_default) {
    const char *extension = strsep(&payload,"\t");
    if (!extension || !*extension || strlen(extension) >= sizeof chooser->extension ||
        strpbrk(extension,"\r\n\t") || !payload || strlen(payload) != 1) {
      notify(T_files_io);
      return;
    }
    int current = handler_for_code(*payload);
    if (current < 0) { notify(T_files_io); return; }
    snprintf(chooser->extension,sizeof chooser->extension,"%s",extension);
    chooser->current = (enum FileHandler)current;
    chooser->choices[count++] = HANDLER_SYSTEM;
  } else if (payload) { notify(T_files_io); return; }
  for (const char *code = list; *code; ++code) {
    int handler = handler_for_code(*code);
    if (handler < 0 || handler == HANDLER_SYSTEM || (seen & (1u<<handler))) { notify(T_files_io); return; }
    seen |= 1u<<handler;
    chooser->choices[count++] = (enum FileHandler)handler;
  }
  chooser->path = strdup(path);
  if (!chooser->path) { notify(T_files_io); return; }
  chooser->count = count;
  focus_current_handler(chooser);
  notify(0);
}

static int default_handler_reply(const char *header) {
  return !strncmp(header,"D\t",2) && header[2] ? handler_for_code(header[2]) : -1;
}

static bool read_default_app(const char *header,bool queried) {
  int handler = default_handler_reply(header);
  if (handler < 0) return false;
  unsigned choices = queried ? 0 : files->defaults.choices;
  if (queried && header[3] == '\t') {
    for (const char *code = header+4; *code; ++code) {
      int app = handler_for_code(*code);
      if (app < 0 || app == HANDLER_SYSTEM || (choices & (1u<<app))) return false;
      choices |= 1u<<app;
    }
  } else if (header[3]) return false;
  files->defaults.handler = (enum FileHandler)handler;
  files->defaults.choices = choices;
  files->defaults.ready = true;
  return true;
}

static bool receive_saved_searches(char *body) {
  struct SavedSearchList result = {.selected=-1};
  while (body && *body) {
    char *row = strsep(&body,"\n");
    char *name = strsep(&row,"\t"), *mode = strsep(&row,"\t");
    enum FileSearchMode kind = search_mode_from_key(mode);
    if (result.count >= SAVED_SEARCH_LIMIT || !*name || strlen(name) >= SAVED_SEARCH_NAME ||
        kind == SEARCH_MODES || !row || *row != '/' ||
        strlen(row) >= SAVED_SEARCH_SCOPE || strchr(row,'\t')) return false;
    struct SavedSearch *entry = &result.entries[result.count++];
    snprintf(entry->name,sizeof entry->name,"%s",name);
    snprintf(entry->scope,sizeof entry->scope,"%s",row);
    entry->mode = kind;
  }
  *files->saved_searches = result;
  return true;
}

static bool valid_file_revision(const char *revision, size_t capacity) {
  return revision && *revision && strlen(revision) < capacity &&
         strspn(revision,"0123456789abcdef:") == strlen(revision);
}

static bool read_table_preview(char *header,char *body) {
  uint64_t fields[3];
  if (!body || !file_wire_numbers(header,fields,3) || fields[0] > TABLE_ROWS ||
      fields[1] > TABLE_COLUMNS || fields[2] > 7 || ((fields[0] == 0) != (fields[1] == 0))) return false;
  size_t capacity = strlen(body)+1;
  if (capacity > UINT16_MAX) return false;
  struct TablePreview *table = calloc(1,sizeof *table+capacity);
  if (!table) return false;
  table->rows = (int)fields[0];
  table->columns = (int)fields[1];
  table->limits = (unsigned)fields[2];
  table->row = table->col = -1;
  size_t offset = 1;
  int widest = 0;
  for (int row = 0; row < table->rows; ++row) {
    char *record = strsep(&body,"\n");
    if (!record || strncmp(record,"R\t",2)) goto invalid;
    record += 2;
    int col = 0;
    do {
      const char *cell = strsep(&record,"\t");
      size_t encoded = strlen(cell);
      size_t size = encoded/2+1;
      if (col >= table->columns || encoded > 2*TABLE_CELL_BYTES || size > capacity-offset)
        goto invalid;
      if (encoded && !file_wire_decode_path(cell,table->data+offset,size)) goto invalid;
      table->offsets[row][col++] = (uint16_t)offset;
      offset += size;
    } while (record);
    if (col > widest) widest = col;
  }
  if ((body && *body) || widest != table->columns) goto invalid;
  free(files->table_preview);
  files->table_preview = table;
  files->view = TABLE_VIEW;
  files->scroll_target = SCROLL_NONE;
  files->main_scroll = (struct ScrollBarInput){0};
  scroll_bar_show(&files->main_scroll,hal.millis());
  return true;

invalid:
  free(table);
  return false;
}

static bool read_hex_page(char *header,const char *body) {
  char *offset = strsep(&header,"\t");
  char *total = strsep(&header,"\t");
  struct HexPreview result = {.ready=true,.columns=16};
  if (!body || !valid_file_revision(header,sizeof result.revision) ||
      !file_wire_numbers(offset,&result.offset,1) || !file_wire_numbers(total,&result.total,1) ||
      result.offset > result.total) return false;
  uint64_t remaining = result.total-result.offset;
  result.count = remaining < HEX_BYTES ? (size_t)remaining : HEX_BYTES;
  if (strlen(body) != 2*result.count) return false;
  for (size_t i=0;i<result.count;++i) {
    unsigned high = file_wire_nibble(body[2*i]), low = file_wire_nibble(body[2*i+1]);
    if (high > 15 || low > 15) return false;
    result.data[i] = (uint8_t)(high*16+low);
  }
  strcpy(result.revision,header);
  clear_image();
  free(files->text);
  files->text = NULL;
  files->hex = result;
  if (!preview_view()) files->search_preview = files->view == SEARCH_RESULTS;
  files->view = HEX_PREVIEW;
  files->scroll_target = SCROLL_NONE;
  files->main_scroll = (struct ScrollBarInput){0};
  scroll_bar_show(&files->main_scroll,hal.millis());
  return true;
}

static void tag_response(char *header) {
  bool missing = !strncmp(header,"E\t",2);
  if (missing) {
    if (files->request == TAG_READ || !strcmp(header+2,"changed") || !strcmp(header+2,"missing"))
      files->tag_token[0] = 0;
    notify(error_message(header+2));
    return;
  }
  char *fields = header+2;
  char *token = !strncmp(header,"G\t",2) ? strsep(&fields,"\t") : NULL;
  uint64_t mask;
  if (!token || !*token || strlen(token) >= sizeof files->tag_token ||
      token[strspn(token,"0123456789abcdef:")] || !fields ||
      !file_wire_numbers(fields,&mask,1) || mask >= (1u<<TAG_COUNT)) {
    files->tag_token[0] = 0;
    notify(T_files_io);
    return;
  }
  strcpy(files->tag_token,token);
  files->tag_mask = (uint8_t)mask;
  for (int i = 0; i < tab_count; ++i) {
    struct Files *tab = tabs[i];
    if (tab->view == TRASH || tab->picked_from_trash) continue;
    for (int row = 0; row < tab->count; ++row) {
      struct Entry *entry = &tab->entries[row];
      char path[PATH_MAX];
      if ((entry->kind == 'd' || entry->kind == 'f') && path_in(tab->dir,entry->name,path,sizeof path) &&
          !strcmp(path,files->selected_path)) entry->tags = files->tag_mask;
    }
  }
  notify(0);
}

static bool batch_tag_response(char *header,const char *body) {
  struct BatchTags *tags = &files->batch_tags;
  const int count = files->picked.count;
  const bool applied = files->request == TAG_BATCH_CHANGE;
  if (strncmp(header,"J\t",2) || !body || count < 2 || count > SELECTION_LIMIT ||
      strlen(body) != (size_t)(2*count+1) || body[2*count] != '\n') return false;
  char *fields = header+2, *token = strsep(&fields,"\t");
  bool bound = strlen(token) == 64 && strspn(token,"0123456789abcdef") == 64;
  uint64_t totals[3];
  if ((!bound && strcmp(token,"-")) || !fields || !file_wire_numbers(fields,totals,3) ||
      totals[0] > (uint64_t)count || totals[1] > (uint64_t)count || totals[2] > (uint64_t)count ||
      totals[0]+totals[1]+totals[2] != (applied ? (uint64_t)count : 0)) return false;
  unsigned counts[TAG_COUNT] = {0};
  uint8_t badges[SELECTION_LIMIT];
  bool complete = true;
  for (int i = 0; i < count; ++i) {
    unsigned high = file_wire_nibble(body[2*i]), low = file_wire_nibble(body[2*i+1]);
    unsigned mask = high*16+low;
    if (high > 15 || low > 15 || (mask >= (1u<<TAG_COUNT) && mask != UINT8_MAX)) return false;
    badges[i] = (uint8_t)mask;
    if (mask == UINT8_MAX) { complete = false; continue; }
    for (int color = 0; color < TAG_COUNT; ++color) counts[color] += (mask>>color)&1u;
  }
  if (bound != complete || (!applied && !complete)) return false;
  strcpy(tags->token,bound ? token : "");
  memcpy(tags->counts,counts,sizeof counts);
  tags->changed = (unsigned)totals[0];
  tags->unchanged = (unsigned)totals[1];
  tags->failed = (unsigned)totals[2];
  tags->reported = applied;
  for (int i = 0; i < tab_count; ++i) {
    struct Files *tab = tabs[i];
    if (tab->view == TRASH || tab->picked_from_trash || strcmp(tab->dir,files->dir)) continue;
    for (int row = 0; row < tab->count; ++row) {
      struct Entry *entry = &tab->entries[row];
      if (entry->kind != 'd' && entry->kind != 'f') continue;
      int item = pick_index(&files->picked,entry->name);
      if (item >= 0 && badges[item] != UINT8_MAX) entry->tags = badges[item];
    }
  }
  return true;
}

static void rename_history_status(char *header) {
  if (!strncmp(header,"E\t",2)) { notify(error_message(header+2)); return; }
  if (strncmp(header,"G\t",2)) { notify(T_files_io); return; }
  char *fields = header+2, *id = strsep(&fields,"\t");
  uint64_t counts[3];
  if (!fields || !file_wire_numbers(fields,counts,3) || counts[0] > SELECTION_LIMIT ||
      counts[1] > SELECTION_LIMIT-counts[0] || counts[2] > SELECTION_LIMIT-counts[0]-counts[1]) {
    notify(T_files_io);
    return;
  }
  if (counts[2]) notify(T_files_undo_rename_changed);
  else if (counts[1]) notify(files->redo_rename ? T_files_redo_rename_conflict : T_files_undo_rename_conflict);
  else if (!counts[0]) notify(files->redo_rename ? T_files_redo_rename_empty : T_files_undo_rename_empty);
  else if (strlen(id) != 32 || id[strspn(id,"0123456789abcdef")]) notify(T_files_io);
  else if (!files->disposed) {
    strcpy(files->rename_history_id,id);
    files->rename_history_count = (unsigned)counts[0];
    files->confirmation = CONFIRM_RENAME_HISTORY;
    files->confirm_focus = CONFIRM_CANCEL_BUTTON;
    notify(0);
  }
}

static void rename_history_result(char *header) {
  bool valid = !strncmp(header,"U\t",2);
  uint64_t completed = 0, remaining = 0;
  char *error = NULL;
  unsigned message = T_files_io;
  if (valid) {
    char *fields = header+2, *done = strsep(&fields,"\t"), *left = strsep(&fields,"\t");
    error = fields;
    valid = done && left && error && *error && !strchr(error,'\t') &&
            file_wire_numbers(done,&completed,1) && file_wire_numbers(left,&remaining,1) &&
            completed <= SELECTION_LIMIT && remaining <= SELECTION_LIMIT-completed;
  } else if (!strncmp(header,"E\t",2)) message = error_message(header+2);
  if (valid) {
    files->batch_done = (int)completed;
    files->batch_failed = (int)remaining;
    files->batch_error = strcmp(error,"-") ? error_message(error) : 0;
    files->batch_report = true;
    files->rename_result_label = files->redo_rename ? T_files_redo_rename_result : T_files_undo_rename_result;
  }
  invalidate_batch_paths(true);
  tree_changed();
  if (!files->disposed) {
    list(files->dir,files->start);
    if (!valid) {
      if (files->child > 0) files->list_notice = message;
      else notify(message);
    }
  }
}

static bool receive_text_comparison(char *header,char *body) {
  if (!body) return false;
  struct TextComparison parsed = {.open=true};
  char *patch = body;
  if (!strncmp(header,"D2\t",3)) {
    char *fields = header+3;
    char *truncated = strsep(&fields,"\t");
    if (strcmp(truncated,"0") && strcmp(truncated,"1")) return false;
    parsed.truncated = truncated[0] == '1';
    for (unsigned i=0; i<2; ++i) {
      char *version = strsep(&fields,"\t");
      if (!version || !*version) return false;
      if (!strcmp(version,"-")) continue;
      size_t length = strlen(version);
      if (length >= sizeof parsed.version[i] || strspn(version,"0123456789abcdef:") != length)
        return false;
      strcpy(parsed.version[i],version);
    }
    if (fields) return false;
    while (*patch && *patch != '\n') {
      patch = strchr(patch,'\n');
      if (!patch || ++parsed.range_count >= CLIPBOARD_CAPACITY/16) return false;
      ++patch;
    }
    if (*patch++ != '\n') return false;
  } else {
    if (strcmp(header,"D\t0") && strcmp(header,"D\t1")) return false;
    parsed.truncated = header[2] == '1';
  }
  size_t bytes = files->bytes-(size_t)(patch-files->output);
  if (bytes >= CLIPBOARD_CAPACITY || strlen(patch) != bytes || (bytes && patch[bytes-1] != '\n'))
    return false;
  for (size_t i=0; i<bytes; ++i) if (patch[i] == '\n') ++parsed.count;
  if (parsed.range_count > parsed.count) return false;
  parsed.patch = strdup(patch);
  parsed.offsets = malloc((parsed.count+1)*sizeof *parsed.offsets);
  if (parsed.range_count) parsed.ranges = malloc(parsed.range_count*sizeof *parsed.ranges);
  if (!parsed.patch || !parsed.offsets || (parsed.range_count && !parsed.ranges)) goto invalid;
  parsed.offsets[0] = 0;
  size_t row = 0;
  for (size_t i=0; i<bytes; ++i)
    if (patch[i] == '\n') parsed.offsets[++row] = (uint16_t)(i+1);
  row = 2;
  for (size_t i=0; i<parsed.range_count; ++i) {
    uint64_t fields[3];
    if (!file_wire_numbers(strsep(&body,"\n"),fields,3) ||
        fields[0] >= bytes || fields[1] > 50000 || fields[2] > 50000) goto invalid;
    while (row < parsed.count && parsed.offsets[row] < fields[0]) ++row;
    if (row >= parsed.count || parsed.offsets[row] != fields[0] || strncmp(patch+fields[0],"@@ ",3))
      goto invalid;
    parsed.ranges[i] = (struct TextDiffRange){(unsigned)row,{(unsigned)fields[1],(unsigned)fields[2]}};
    ++row;
  }
  struct TextComparison *text = &files->info->comparison.text;
  text_comparison_clear(text);
  *text = parsed;
  return true;
invalid:
  text_comparison_clear(&parsed);
  return false;
}

static bool append_file_user(struct FileUsers *users,char *line,unsigned max_roles) {
  char *name = strrchr(line,'\t');
  uint64_t fields[4];
  if (users->count == FILE_USERS_LIMIT || !name) return false;
  *name++ = 0;
  struct FileUser *row = &users->rows[users->count];
  if (!file_wire_numbers(line,fields,4) || !fields[0] || fields[0]>INT_MAX ||
      fields[3]>max_roles || (!fields[2] && !fields[3]) || strlen(name)>=sizeof row->name)
    return false;
  *row = (struct FileUser){.pid=fields[0],.start=fields[1],.descriptors=fields[2],.roles=fields[3]};
  memcpy(row->name,name,strlen(name)+1);
  ++users->count;
  return true;
}

static bool read_file_users(char *header,char *body) {
  uint64_t values[2];
  if (!files->info->users_open || strncmp(header,"U\t",2) ||
      !file_wire_numbers(header+2,values,2) || values[1]>1) return false;
  struct FileUsers *result = calloc(1,sizeof *result);
  if (!result) return false;
  result->inaccessible = values[0];
  result->limited = values[1]!=0;
  result->selected = -1;
  while (body && *body) {
    if (!append_file_user(result,strsep(&body,"\n"),7)) {
      free(result);
      return false;
    }
  }
  free(files->info->users);
  files->info->users = result;
  return true;
}

static bool volume_user_record(char *line) {
  struct FileInfo *info = files->info;
  if (!info || !info->users_mount || info->users_done || !info->users) return false;
  if (!strncmp(line,"R\t",2)) return append_file_user(info->users,line+2,15);
  if (!strncmp(line,"S\t",2)) {
    uint64_t fields[3];
    if (!file_wire_numbers(line+2,fields,3) || fields[0] != info->users_mount || fields[2] > 1)
      return false;
    info->users->inaccessible = fields[1];
    info->users->limited = fields[2] != 0;
  } else if (!strncmp(line,"E\t",2)) {
    const char *code = line+2;
    free(info->users);
    info->users = NULL;
    unsigned message = error_message(code);
    if (!strcmp(code,"changed") || !strcmp(code,"missing")) message = T_io_gone;
    if (!strcmp(code,"unsupported")) message = T_files_volume_users_unavailable;
    notify(message);
  } else {
    return false;
  }
  info->users_done = true;
  return true;
}

static void response(void) {
  if (decoding_preview() && files->image.pixels) {
    if (files->request == OPEN_ITEM && reader_adopt()) return;
    if (!preview_view()) files->search_preview = files->view == SEARCH_RESULTS;
    files->view = IMAGE;
    notify(0);
    return;
  }
  char *body = folder_scan_request(files->request) && files->info && files->info->scan.output ?
               files->info->scan.output : files->package_output ? files->package_output : files->output;
  char *header = strsep(&body, "\n");
  if (files->request == REVEAL_ITEM) {
    reveal_response(header,body);
    return;
  }
  if (files->request == PREFIX_ITEM) {
    prefix_response(header,body);
    return;
  }
  if (files->request == RESOLVE_LINK_TARGET && !strncmp(header,"L\t",2)) {
    char target[PATH_MAX];
    if (!body || *body || !file_wire_decode_path(header+2,target,sizeof target)) notify(T_files_io);
    else if (!strcmp(target,"/")) {
      if (files->view == PROPERTIES) close_properties();
      if (files->view == SEARCH_RESULTS) clear_matches();
      list(target,0);
    } else if (revealable_path(target)) start_reveal(target);
    else notify(T_files_io);
    return;
  }
  if (files->request == INFO_TEXT_DIFF) {
    if (!receive_text_comparison(header,body))
      notify(!strncmp(header,"E\t",2) ? error_message(header+2) : T_files_io);
    else desktop_invalidate();
    return;
  }
  if (files->request == TAG_READ || files->request == TAG_CHANGE) {
    tag_response(header);
    return;
  }
  if (files->request == TAG_BATCH_READ || files->request == TAG_BATCH_CHANGE) {
    if (batch_tag_response(header,body)) {
      notify(*files->batch_tags.token ? 0 : T_files_tags_batch_incomplete);
    } else {
      files->batch_tags.token[0] = 0;
      files->batch_tags.reported = false;
      notify(!strncmp(header,"E\t",2) ? error_message(header+2) : T_files_io);
    }
    return;
  }
  if (files->request == RENAME_HISTORY_STATUS) { rename_history_status(header); return; }
  if (files->request == RENAME_HISTORY_APPLY) { rename_history_result(header); return; }
  if (files->request == TRASH_EMPTY) {
    uint64_t counts[2];
    if (!strncmp(header,"X\t",2) && file_wire_numbers(header+2,counts,2))
      finish_empty_trash(counts,0);
    else
      finish_empty_trash(NULL,!strncmp(header,"E\t",2) ? error_message(header+2) : T_files_io);
    return;
  }
  if (files->request == FAVORITES) {
    if (!strcmp(header,"E\tinvalid") && !workspace.favorites_usable) { notify(0); return; }
    notify(!strncmp(header,"E\t",2) ? error_message(header+2) :
           !strcmp(header,"Q") && favorites_received(body) ? 0 : T_files_io);
    return;
  }
  if (files->request == SAVED_SEARCH_LIST || files->request == SAVED_SEARCH_REMOVE) {
    notify(!strncmp(header,"E\t",2) ? error_message(header+2) :
           !strcmp(header,"L") && receive_saved_searches(body) ? 0 : T_files_io);
    return;
  }
  if (files->request == SAVED_SEARCH_ADD) {
    if (!strcmp(header,"D")) {
      files->view = SEARCH_RESULTS;
      notify(T_files_saved_search_saved);
    } else notify(!strncmp(header,"E\t",2) ? error_message(header+2) : T_files_io);
    return;
  }
  if (files->request == RECENT_CLEAR) {
    if (!strcmp(header,"D")) {
      workspace.recent_revision++;
      if (!files->disposed) files_recent();
    } else if (!files->disposed) {
      notify(!strncmp(header,"E\t",2) ? error_message(header+2) : T_files_io);
    }
    return;
  }
  if (files->request == LIST && files->list_path) {
    char *path = files->list_path;
    files->list_path = NULL;
    /* 救援 USB 可單獨更新桌面。依序測試標籤、隱藏項目、排序和舊版清單。 */
    if (!strcmp(header,"E\tinvalid")) {
      unsigned notice = files->list_notice;
      int target = files->history_target;
      struct ListingOptions retry = files->list_options;
      retry.api = retry.api == LISTING_TAGS ? LISTING_VISIBILITY :
                  retry.api == LISTING_VISIBILITY ? LISTING_SORTED : LISTING_LEGACY;
      list_with_options(path,files->list_offset,retry);
      files->list_notice = notice;
      files->history_target = target;
      if (files->child <= 0 || files->request_cancelled) files->auto_measure = false;
      free(path);
      return;
    }
    free(path);
  }
  if ((files->request == TRASH_LIST || files->request == TRASH_LIST_FOR_EMPTY || files->request == TRASH_FILTER) &&
      files->trash_request > TRASH_SINGLE && !strcmp(header,"E\tinvalid")) {
    if (*trash_filter_query()) { notify(T_files_trash_search_unavailable); return; }
    workspace.trash_api = files->trash_request-1;
    load_trash(files->list_offset,files->request == TRASH_LIST_FOR_EMPTY);
    return;
  }
  if (!strncmp(header, "E\t", 2)) {
    if (files->request == UNMOUNT_VOLUME && !strcmp(header+2,"mount_busy") &&
        open_volume_users(find_volume(volumes.items,volumes.count,files->unmount_id,files->selected_path),true))
      return;
    if (files->request == DEFAULT_APP_QUERY && files->defaults.query_choices &&
        !strcmp(header+2,"invalid")) {
      /* 救援 USB 可更新桌面並保留較舊的命令列程式。 */
      files->defaults.query_choices = false;
      start(DEFAULT_APP_QUERY,"default-app-extension",files->defaults.queried,NULL);
      return;
    }
    if (files->request == ZIP_LIST && files->zip && !files->zip->data && !files->zip->legacy &&
        !strcmp(header+2,"invalid")) {
      files->zip->legacy = true;
      zip_list(0);
      return;
    }
    if (batch_request(files->request)) invalidate_batch_paths(false);
    if (files->request == BATCH_RENAME && files->rename_draft) files->rename_draft->ready = false;
    if (files->request == LIST && files->pending_open) {
      char *pending = take_pending_open();
      /* 已知檔名仍可讀取時，資料夾的列出權限與開啟檔案無關。 */
      bool opened = start_preview(pending,strrchr(pending,'/')+1,'f',files->pending_preview);
      free(pending);
      if (opened) return;
    }
    if (decoding_preview()) clear_preview();
    files->auto_measure = false;
    unsigned message = error_message(header+2);
    record_transfer_result(0,0,message);
    if (files->request == EXPORT_IMAGE && message == T_files_transfer_cancelled)
      message = T_files_image_export_cancelled;
    if (files->request == ZIP_MEMBER && message == T_files_transfer_cancelled)
      message = T_files_zip_member_cancelled;
    if (files->request == ZIP_VERIFY) {
      if (message == T_files_transfer_cancelled) message = T_files_archive_verify_cancelled;
      if (message == T_files_zip_invalid) message = T_files_archive_verify_invalid;
    }
    if (files->zip && (files->request == ZIP_LIST || files->request == ZIP_MEMBER ||
                       files->request == ZIP_VERIFY || files->request == ZIP_UNPACK) &&
        !strcmp(header+2,"changed")) {
      files->zip->revision[0] = 0;
      files->zip->selected = 0;
      message = T_files_zip_changed;
    }
    if (files->request == ZIP_PACK && message == T_files_transfer_cancelled)
      message = T_files_zip_cancelled;
    if (files->request == HEX_PAGE && (message == T_files_info_changed || message == T_files_missing)) {
      files->hex.ready = files->hex.editing = false;
      files->hex.stale = true;
      files->hex.top = 0;
    }
    if (files->request == INFO_GROUP_CHOICES) file_info_clear_groups(files->info);
    if ((files->request == INFO_MODE_CHANGE || files->request == INFO_GROUP_CHOICES ||
         files->request == INFO_GROUP_CHANGE) && message == T_files_info_changed) {
      files->info->permission_stamp = NULL;
      files->info->editing_mode = false;
      file_info_clear_groups(files->info);
      file_info_clear_acl(files->info);
      message = T_files_permissions_stale;
    }
    if (files->request == INFO_ACL) {
      if (message == T_files_info_changed) message = T_files_permissions_stale;
      else if (message != T_files_missing && message != T_files_permission) message = T_files_acl_unavailable;
    }
    if (files->request == INFO_XATTRS && message != T_files_missing && message != T_files_permission &&
        message != T_files_info_changed) message = T_files_xattrs_unavailable;
    if (files->request == LIST && files->history_target) {
      if (message == T_files_missing || message == T_files_not_directory) remove_visit(files->history_target-1);
      files->history_target = 0;
    }
    notify(message);
    return;
  }
  if (batch_request(files->request)) {
    if (!strncmp(header,"B\t",2) && finish_batch(header+2,body)) return;
    report_batch_failure();
    return;
  }
  if (files->request == OPEN_HANDLERS) {
    read_file_handlers(header);
  } else if (files->request == SAVE_DEFAULT_APP) {
    bool saved = files->chooser.by_extension ?
      default_handler_reply(header) == (int)files->chooser.pending && !header[3] : !strcmp(header,"D");
    if (saved) {
      files->chooser.current = files->chooser.pending;
      notify(T_files_default_app_saved);
    } else notify(T_files_io);
  } else if (files->request == DEFAULT_APP_QUERY || files->request == DEFAULT_APP_RESET) {
    bool queried = files->request == DEFAULT_APP_QUERY;
    notify(read_default_app(header,queried) ?
           (queried ? 0 : T_files_default_app_saved) : T_files_io);
  } else if (files->request == MOUNT_LOCATION || files->request == NETWORK_LOCATION || files->request == MOUNT_VOLUME) {
    char path[PATH_MAX];
    if (strncmp(header,"V\t",2) || !file_wire_decode_path(header+2,path,sizeof path) || *path != '/') {
      files->auto_measure = false;
      notify(T_files_io);
      return;
    }
    if (files->request == MOUNT_VOLUME) volumes.refresh = true;
    list(path,0);
    if (files->child <= 0 || files->request_cancelled) files->auto_measure = false;
  } else if (files->request == UNMOUNT_VOLUME) {
    if (!strcmp(header,"D")) {
      mount_location_lost(files->selected_path);
      volumes.refresh = true;
      notify(T_files_unmounted);
    } else notify(T_files_io);
  } else if (files->request == INFO_SELECTION) {
    bool loaded = !strncmp(header,"S\t",2) && file_info_read_selection(files->info,header+2);
    notify(loaded ? 0 : T_files_io);
  } else if (files->request == INFO_ITEM) {
    bool loaded = !strncmp(header,"I\t",2) && file_info_read(files->info,header+2,body);
    if (loaded) scroll_bar_show(&files->main_scroll,hal.millis());
    notify(loaded ? 0 : T_files_io);
    bool analyze = files->auto_measure;
    files->auto_measure = false;
    if (loaded && analyze) measure_folder();
  } else if (files->request == INFO_ACL) {
    struct FileInfo *info = files->info;
    bool loaded = !strcmp(header,"ACL") && file_info_read_acl(info,body);
    if (loaded) {
      info->top = 1 + (info->measured ? info->usage_count : 0);
      for (enum InfoField field = INFO_LOCATION; field <= INFO_MODE; ++field)
        info->top += file_info_has_field(info,field);
      scroll_bar_show(&files->main_scroll,hal.millis());
    }
    notify(loaded ? 0 : T_files_acl_unavailable);
  } else if (files->request == INFO_XATTRS) {
    struct FileInfo *info = files->info;
    bool loaded = !strncmp(header,"XATTR\t",6) && file_info_read_xattrs(info,header+6,body);
    if (loaded) {
      info->top = file_info_count(info)-info->xattrs.count-1;
      scroll_bar_show(&files->main_scroll,hal.millis());
    }
    notify(loaded ? 0 : T_files_xattrs_unavailable);
  } else if (files->request == INFO_MODE_CHANGE) {
    bool loaded = !strncmp(header,"I\t",2) && file_info_read(files->info,header+2,body);
    if (loaded) files->info->editing_mode = false;
    notify(loaded ? T_files_permissions_saved : T_files_io);
  } else if (files->request == INFO_GROUP_CHOICES) {
    struct FileInfo *info = files->info;
    bool loaded = !strncmp(header,"GROUPS\t",7) && file_info_read_groups(info,header+7,body);
    if (loaded) scroll_bar_show(&files->main_scroll,hal.millis());
    else file_info_clear_groups(info);
    notify(loaded ? 0 : T_files_io);
  } else if (files->request == INFO_GROUP_CHANGE) {
    struct FileInfo *info = files->info;
    bool dirty = info->draft_mode != info->mode;
    bool loaded = !strncmp(header,"I\t",2) && file_info_read(info,header+2,body);
    if (loaded) {
      file_info_clear_groups(info);
      if (!dirty) info->draft_mode = info->mode;
      info->editing_mode = info->permission_stamp != NULL;
    }
    notify(loaded ? T_files_group_saved : T_files_io);
  } else if (files->request == EXPORT_IMAGE) {
    uint64_t size[2];
    if (!strncmp(header,"D\t",2) && file_wire_numbers(header+2,size,2) && size[0] && size[1]) {
      files->image_export.width = size[0];
      files->image_export.height = size[1];
      files_text_created(files->selected_path);
      notify(T_files_image_export_saved);
    } else notify(T_files_io);
  } else if (files->request == INFO_USAGE) {
    notify(read_usage(header,body) ? 0 : T_files_io);
  } else if (files->request == INFO_DUPLICATES) {
    if (!strncmp(header,"E\t",2)) notify(error_message(header+2));
    else notify(read_duplicates(header,body) ? 0 : T_files_io);
  } else if (files->request == INFO_USERS) {
    if (!strncmp(header,"E\t",2)) notify(error_message(header+2));
    else if (read_file_users(header,body)) {
      scroll_bar_show(&files->main_scroll,hal.millis());
      notify(0);
    } else notify(T_files_io);
  } else if (files->request == ZIP_LIST) {
    bool loaded = !strncmp(header,"Z\t",2) && read_zip_page(header+2,body);
    if (loaded) scroll_bar_show(&files->main_scroll,hal.millis());
    notify(loaded ? 0 : T_files_zip_invalid);
  } else if (files->request == ZIP_VERIFY) {
    uint64_t totals[2];
    bool valid = files->zip && strlen(header) > 4 && !strncmp(header,"V\t",2) &&
                 strchr("ZGTS7XB",header[2]) && header[3] == '\t' &&
                 file_wire_numbers(header+4,totals,2) && totals[0] == files->zip->total;
    unsigned message = T_files_io;
    if (valid) {
      switch (header[2]) {
      case 'T': message = T_files_archive_verify_tar; break;
      case '7': case 'X': case 'B': message = T_files_archive_verify_stream; break;
      case 'S': message = T_files_archive_verify_zstd; break;
      default: message = T_files_archive_verify_crc; break;
      }
    }
    notify(message);
  } else if (files->request == ZIP_PACK || files->request == ZIP_UNPACK || files->request == ZIP_MEMBER) {
    notify(!strncmp(header,"A\t",2) ? finish_zip(header+2) : T_files_io);
  } else if (files->request == CREATE_MANIFEST) {
    char name[NAME], path[PATH_MAX];
    if (strncmp(header,"D\t",2) || !file_wire_decode_path(header+2,name,sizeof name) ||
        strchr(name,'/') || !strcmp(name,".") || !strcmp(name,"..")) {
      notify(T_files_io);
      return;
    }
    int length = snprintf(path,sizeof path,"%s/%s",strcmp(files->selected_path,"/") ? files->selected_path : "",name);
    if (length <= 0 || (size_t)length >= sizeof path) { notify(T_files_io); return; }
    files_text_created(path);
    if (!files->disposed) {
      files->refresh_listing = false;
      if (start_reveal(path)) files->list_notice = T_files_manifest_created;
      else {
        files->refresh_listing = true;
        notify(T_files_manifest_created);
      }
    }
  } else if (files->request == FOLDERS) {
    unsigned message = strncmp(header,"F\t",2) ? T_files_io : folders_received(header+2,body);
    notify(message);
    if (!message && files->tree_refresh) {
      const char *directory = tree_path(&workspace.tree[files->tree_parent]);
      queue_folder_refresh(directory,files);
      if (files->view == BROWSER && !strcmp(files->dir,directory)) page(files->start+(size_t)files->top);
    }
  } else if (files->request == IMAGE_NEIGHBOR) {
    if (!strcmp(header,"N")) return;
    char path[PATH_MAX];
    if (!body || *body || strncmp(header,"I\t",2) ||
        !file_wire_decode_path(header+2,path,sizeof path) || path[0]!='/' ||
        !reader_image_suffix(path)) {
      notify(T_files_io);
      return;
    }
    if (start_preview(path,strrchr(path,'/')+1,'f',true))
      files->reader_zoom = files->pan_x = files->pan_y = 0;
  } else if (files->request == ADJACENT_PAGE) {
    if (!strcmp(header, "N")) {
      notify(T_files_preview_end);
      return;
    }
    if (!strncmp(header, "P\t", 2) && body) {
      char *end;
      long index = strtol(header + 2, &end, 10);
      char *page_header = strsep(&body, "\n");
      if (end != header + 2 && !*end && index >= 0 && index < PAGE &&
          directory_listing(page_header,body) &&
          index < files->count) {
        open_entry_at((int)index, true);
        return;
      }
    }
    notify(T_files_io);
  } else if (files->request == OPEN_ITEM && !strncmp(header,"A\t",2)) {
    bool active = files == tabs[active_tab] && window_get(WIN_FILES)->open &&
                  !window_get(WIN_FILES)->minimized;
    bool offered = !active || app_review_offer(header+2,body);
    clear_preview();
    notify(offered ? 0 : T_app_error);
  } else if ((files->request == OPEN_ITEM || files->request == PREVIEW) && !strncmp(header,"H\t",2)) {
    char path[PATH_MAX];
    int handler = handler_for_code(header[2]);
    bool dispatch = handler >= 0 && handler != HANDLER_PREVIEW && handler != HANDLER_SYSTEM;
    bool valid = (dispatch || header[2] == 'z') && header[3] == '\t' &&
                 file_wire_decode_path(header+4,path,sizeof path) && path[0] == '/';
    if (preview_view()) files->view = files->search_preview ? SEARCH_RESULTS : BROWSER;
    clear_preview();
    notify(valid ? 0 : T_files_io);
    if (valid && header[2] == 'z') {
      bool preview = files->request == PREVIEW;
      if (preview || files != tabs[active_tab] || window_focus() != WIN_FILES || desktop_open_file('z',path))
        open_zip(path,files->preview_label,preview);
    }
    else if (valid && files == tabs[active_tab] && window_focus() == WIN_FILES) {
      if (header[2] == 'm') media_view_open_file(path);
      else if (desktop_open_file((unsigned char)header[2],path)) notify(T_files_io);
    }
  } else if ((files->request == LIST || files->request == OPEN_ITEM) && directory_listing(header,body)) {
    if (files->request == OPEN_ITEM) clear_preview();
    if (files->request == LIST) {
      files->order = files->list_options.order;
      files->show_hidden = files->list_options.show_hidden;
    }
    if (files->view == SEARCH_RESULTS) {
      clear_matches();
      files->view = BROWSER;
    }
    if (files->view == LOCATION_FORM || files->view == TRASH) files->view = BROWSER;
    unsigned notice = files->list_notice;
    files->list_notice = 0;
    notify(notice);
    if (files->request == LIST && files->pending_open) {
      char *path = take_pending_open();
      const char *name = strrchr(path,'/')+1;
      if (start_preview(path,name,'f',files->pending_preview)) {
        for (int i = 0; i < files->count; ++i)
          if (!strcmp(name,files->entries[i].name)) { pick_row(i,false); break; }
      }
      free(path);
    } else if (files->request == LIST && files->auto_measure) {
      open_properties(files->dir,files->path_label,false);
      files->auto_measure = files->child > 0 && !files->request_cancelled;
    }
  } else if ((files->request == TRASH_LIST || files->request == TRASH_LIST_FOR_EMPTY || files->request == TRASH_FILTER) &&
             !strncmp(header,"T\t",2) && listing(header+2,body,LIST_TRASH)) {
    workspace.trash_api = files->trash_request;
    if (files->request == TRASH_FILTER) {
      snprintf(files->trash_query,sizeof files->trash_query,"%.*s",(int)sizeof files->trash_query-1,files->input);
      clear_selection();
      files->batch_report = false;
      files->view = TRASH;
    }
    unsigned notice = files->list_notice;
    files->list_notice = 0;
    notify(notice);
    if (files->request == TRASH_LIST_FOR_EMPTY && files->trash_revision == workspace.trash_revision)
      ask_empty_trash();
  } else if (files->request == TABLE_PREVIEW) {
    notify(!strncmp(header,"G\t",2) && read_table_preview(header+2,body) ? 0 : T_files_io);
  } else if ((decoding_preview() || files->request == HEX_PAGE) && !strncmp(header,"Q\t",2)) {
    notify(read_hex_page(header+2,body) ? 0 : T_files_io);
  } else if (decoding_preview() && body && (header[0] == 'V' || header[0] == 'J') && header[1] == '\t') {
    uint64_t position[] = {0,0};
    if (files->request == PREVIEW_MATCH ?
        (header[0] != 'J' || !file_wire_numbers(header+2,position,2) ||
         !position[0] || position[0] > UINT32_MAX || position[1] > 1) :
        (header[0] != 'V' || !file_wire_numbers(header+2,&position[1],1) || position[1] > 1)) {
      notify(T_files_io);
      return;
    }
    char *text = strdup(body);
    if (!text) { notify(T_files_io); return; }
    if (!preview_view()) files->search_preview = files->view == SEARCH_RESULTS;
    files->view = TEXT;
    files->text = text;
    files->text_scroll = 0;
    files->text_end = 0;
    files->text_page_lines = 1;
    files->truncated = position[1] != 0;
    files->preview_line = (unsigned)position[0];
    if (files->preview_line && files->selection >= 0 && files->selection < files->match_count) {
      struct Found *item = &files->matches[files->selection];
      if (!strcmp(item->path,files->preview_path)) item->line = files->preview_line;
    }
    notify(0);
  } else if (files->request == PASTE_IMAGE && (header[0] == 'S' || header[0] == 'U') && header[1] == '\t') {
    queue_folder_refresh(files->selected_path,NULL);
    if (!files->disposed) notify(T_files_image_pasted);
  } else if (files->request == CREATE_FILE && !strcmp(header,"D")) {
    if (!files->disposed) files->view = files->form_return;
    for (int i = 0; i < tab_count; ++i)
      if (!strcmp(tabs[i]->dir,files->selected_path)) tabs[i]->refresh_listing = true;
    notify(0);
  } else if ((files->request == CHANGE || files->request == COPY_ITEM || files->request == MOVE_ITEM) &&
             !strcmp(header, "D")) {
    record_transfer_result(1,0,0);
    tree_changed();
    if (files->request == MOVE_ITEM && files->transfer_revision == clipboard_files.revision)
      files_clear_transfer();
    if (files->view == RENAME) clear_selection();
    if (!files->disposed) reload_after_change(false);
  } else if (files->request == TRASH_ITEM && !strcmp(header, "D")) {
    tree_changed();
    clear_selection();
    if (files->transfer_revision == clipboard_files.revision) files_clear_transfer();
    reload_after_change(true);
  } else if (files->request == RESTORE_ITEM && !strcmp(header, "D")) {
    refresh_after_restore();
    clear_selection();
    trash_page(files->start);
  } else {
    files->auto_measure = false;
    if (files->request == LIST) {
      files->history_target = 0;
      free(take_pending_open());
    }
    notify(T_files_io);
  }
}

static bool saved_search_header(char *record) {
  char *mode = strsep(&record,"\t"), *hidden = strsep(&record,"\t");
  char *scope = strsep(&record,"\t"), *encoded_query = strsep(&record,"\t");
  char path[PATH_MAX], query[PATH_MAX];
  enum FileSearchMode kind = search_mode_from_key(mode);
  if (!record || !encoded_query || !scope || !hidden || strlen(hidden) != 1 ||
      !strchr("01",*hidden) || kind == SEARCH_MODES ||
      !file_wire_decode_path(scope,path,sizeof path) || *path != '/' ||
      !file_wire_decode_path(encoded_query,query,sizeof query) || strchr(record,'\t') ||
      strlen(record) >= sizeof files->search_folder) return false;
  char *copy = strdup(path);
  if (!copy) return false;
  free(files->search_path);
  files->search_path = copy;
  free(files->search_filter);
  files->search_filter = NULL;
  snprintf(files->search_query,sizeof files->search_query,"%s",query);
  snprintf(files->search_folder,sizeof files->search_folder,"%s",record);
  files->result_mode = kind;
  files->result_options = kind == SEARCH_TEXT ? (unsigned)text_options_from_key(mode) : 0;
  files->search_show_hidden = *hidden == '1';
  files->saved_search_wait = false;
  return true;
}

static bool search_record(char *record) {
  char *type = strsep(&record, "\t");
  if (!record || files->search_done) return false;
  if (files->saved_search_wait && strcmp(type,"E"))
    return !strcmp(type,"G") && saved_search_header(record);
  if (!strcmp(type,"F")) {
    char filter[1025];
    if (!*files->saved_search_name || files->result_mode != SEARCH_TEXT || files->search_filter ||
        !file_wire_decode_path(record,filter,sizeof filter) || !*filter) return false;
    files->search_filter = strdup(filter);
    return files->search_filter != NULL;
  }
  if (!strcmp(type,"O")) {
    char *field = strsep(&record,":");
    if (!record || (strcmp(record,"asc") && strcmp(record,"desc"))) return false;
    for (enum SortColumn column = SORT_NAME; column <= SORT_ALLOCATED; ++column) {
      if (column == SORT_KIND || !file_sort_fields[column] || strcmp(field,file_sort_fields[column])) continue;
      files->search_sort = (struct FileOrder){column,!strcmp(record,"desc")};
      return true;
    }
    return false;
  }
  if (!strcmp(type,"S")) {
    char *skipped = strsep(&record, "\t");
    char *limit = strsep(&record,"\t");
    if (!limit || (*limit != '0' && *limit != '1') || limit[1] ||
        (record && ((*record != '0' && *record != '1') || record[1]))) return false;
    files->search_partial = strtoull(skipped,NULL,10) != 0;
    files->search_limited = *limit == '1';
    files->search_timed_out = record && *record == '1';
    files->search_done = true;
    return true;
  }
  if (!strcmp(type,"E")) {
    notify(error_message(record));
    files->search_done = true;
    return true;
  }
  bool content = !strcmp(type,"C");
  if ((!content && strcmp(type,"R")) || content != (files->result_mode == SEARCH_TEXT) ||
      files->match_count >= SEARCH_LIMIT) return false;
  const char *kind = content ? "f" : strsep(&record,"\t");
  char *path_hex = strsep(&record,"\t");
  uint64_t number = 0;
  if (content && (!file_wire_numbers(strsep(&record,"\t"),&number,1) || !number || number > UINT32_MAX)) return false;
  char *name = strsep(&record,"\t");
  char path[PATH_MAX];
  if (!kind || !path_hex || !name || !record || strlen(kind)!=1 || !strchr("dfl",kind[0]) ||
      !file_wire_decode_path(path_hex,path,sizeof path) || path[0]!='/') return false;
  if (files->match_count == files->match_capacity) {
    int capacity = files->match_capacity ? files->match_capacity * 2 : 16;
    struct Found *larger = realloc(files->matches, (size_t)capacity * sizeof *larger);
    if (!larger) return false;
    files->matches = larger;
    files->match_capacity = capacity;
  }
  size_t path_bytes = strlen(path)+1, name_bytes = strlen(name)+1, folder_bytes = strlen(record)+1;
  char *data = malloc(path_bytes+name_bytes+folder_bytes);
  if (!data) return false;
  struct Found *item = &files->matches[files->match_count++];
  item->path = memcpy(data,path,path_bytes);
  item->name = memcpy(data+path_bytes,name,name_bytes);
  item->folder = memcpy(data+path_bytes+name_bytes,record,folder_bytes);
  item->kind = kind[0];
  item->line = number;
  return true;
}

static bool selection_record(char *record) {
  if (files->expected_picks < 0) {
    uint64_t count;
    if (!strncmp(record,"N\t",2) && file_wire_numbers(record+2,&count,1) && count <= SELECTION_LIMIT) {
      files->expected_picks = (int)count;
      return true;
    }
    if (!strncmp(record,"E\t",2)) {
      notify(error_message(record+2));
      return true;
    }
    return false;
  }
  char name[NAME];
  struct Picked *pending = &files->pending_picks;
  return pending->count < files->expected_picks && file_wire_decode_path(record,name,sizeof name) && *name &&
         !strchr(name,'/') && strcmp(name,".") && strcmp(name,"..") &&
         pick_index(pending,name) < 0 && add_pick(pending,name);
}

static bool rename_record(char *line) {
  struct RenameDraft *draft = files->rename_draft;
  if (!*draft->token) {
    if (!strncmp(line,"E\t",2)) { notify(error_message(line+2)); return true; }
    if (strncmp(line,"M\t",2)) return false;
    line += 2;
    char *token = strsep(&line,"\t");
    uint64_t counts[3];
    if (!line || strlen(token) != 64 || strspn(token,"0123456789abcdef") != 64 ||
        !file_wire_numbers(line,counts,3) || counts[0] != (uint64_t)files->picked.count ||
        counts[0] > SELECTION_LIMIT || counts[1] > counts[0] || counts[2] > counts[0]-counts[1]) return false;
    draft->rows = calloc((size_t)counts[0],sizeof *draft->rows);
    if (!draft->rows) return false;
    memcpy(draft->token,token,sizeof draft->token);
    draft->expected = (int)counts[0];
    draft->changes = (int)counts[1];
    draft->blocked = (int)counts[2];
    return true;
  }
  char *state = strsep(&line,"\t"), *old = strsep(&line,"\t");
  if (strlen(state) != 1 || !strchr("rscimd",state[0]) || !old || !*old || !line || strchr(line,'\t') ||
      draft->count == draft->expected) return false;
  size_t offset = strlen(old)+1;
  char *labels = malloc(offset+strlen(line)+1);
  if (!labels) return false;
  memcpy(labels,old,offset);
  draft->rows[draft->count++] = (struct RenameRow){labels,strcpy(labels+offset,line),*state};
  return true;
}

static bool checksum_record(char *line) {
  struct FileInfo *info = files->info;
  if (files->notice || *info->checksum) return false;
  if (!strncmp(line,"E\t",2)) {
    notify(!strcmp(line+2,"changed") ? T_files_checksum_changed : error_message(line+2));
    return true;
  }
  uint64_t progress;
  if (!strncmp(line,"H\t",2) && file_wire_numbers(line+2,&progress,1) &&
      progress >= info->checksum_progress && progress < 100) {
    info->checksum_progress = (unsigned)progress;
    return true;
  }
  if (!strncmp(line,"D\t",2) && strlen(line+2) == 64 && strspn(line+2,"0123456789abcdef") == 64) {
    memcpy(info->checksum,line+2,sizeof info->checksum);
    info->checksum_progress = 100;
    return true;
  }
  return false;
}

static bool compare_record(char *line) {
  struct FileComparison *result = &files->info->comparison;
  if (files->notice || result->outcome || !line[0] || line[1] != '\t') return false;
  if (line[0] == 'E') {
    notify(!strcmp(line+2,"changed") ? (result->manifest ? T_files_checksum_changed : T_files_compare_changed)
                                    : error_message(line+2));
    return true;
  }
  if (line[0] == 'N') {
    if (result->label || !line[2]) return false;
    result->label = strdup(line+2);
    return result->label != NULL;
  }
  uint64_t parts[4];
  if (line[0] == 'H' && file_wire_numbers(line+2,parts,2) && parts[0] >= result->scanned) {
    result->scanned = parts[0];
    result->total = parts[1];
    result->entry_progress = 0;
    return true;
  }
  if (result->manifest && line[0] == 'B' && file_wire_numbers(line+2,parts,1) &&
      result->scanned < result->total && parts[0] >= result->entry_progress && parts[0] < 100) {
    result->entry_progress = (unsigned)parts[0];
    return true;
  }
  struct DirectoryComparison *tree = result->tree;
  if (tree) {
    if (line[0] == 'I' && line[2] && strchr("lrctsu",line[2]) &&
        line[3] == '\t' && line[4] && tree->count < DIRECTORY_COMPARE_ROWS) {
      char *path = strdup(line+4);
      if (!path) return false;
      tree->rows[tree->count].path = path;
      tree->rows[tree->count++].kind = line[2];
      return true;
    }
    if (line[0] != 'F' || !result->label || !file_wire_numbers(line+2,parts,4) ||
        parts[0] < result->scanned || parts[1] > parts[0] || parts[2] > parts[0]-parts[1] ||
        parts[3] > 1 || (uint64_t)tree->count !=
          (parts[1]+parts[2] < DIRECTORY_COMPARE_ROWS ? parts[1]+parts[2] : DIRECTORY_COMPARE_ROWS))
      return false;
    result->scanned = parts[0];
    tree->differences = parts[1];
    tree->unchecked = parts[2];
    tree->limited = parts[3] != 0;
    result->outcome = 'f';
    return true;
  }
  const char outcome = line[2];
  if (line[0] != 'D' || !outcome || !strchr("edlr",outcome) ||
      line[3] != '\t' || !file_wire_numbers(line+4,parts,4) ||
      !result->label || (outcome == 'e' ? parts[0] || parts[1] : !parts[0] || !parts[1]))
    return false;
  result->outcome = outcome;
  result->byte = parts[0];
  result->line = parts[1];
  result->left_size = parts[2];
  result->right_size = parts[3];
  return true;
}

static void read_records(bool (*consume)(char *)) {
  size_t limit = sizeof files->output - 1;
  ssize_t got;
  do {
    got = read(files->stream,files->output+files->bytes,limit-files->bytes);
  } while (got < 0 && errno == EINTR);
  if (got < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return;
  if (got <= 0) {
    files->finished = got == 0 && files->bytes == 0;
    if (got < 0 || files->bytes) notify(T_files_io);
    end_stream();
    return;
  }
  files->bytes += (size_t)got;
  char *start = files->output, *end = start+files->bytes, *newline;
  while ((newline = memchr(start,'\n',(size_t)(end-start)))) {
    *newline = 0;
    if (!consume(start)) {
      notify(T_files_io);
      end_stream();
      kill(files->child,SIGTERM);
      return;
    }
    start = newline+1;
  }
  if (start != files->output) {
    files->bytes = (size_t)(end-start);
    memmove(files->output,start,files->bytes);
    desktop_invalidate();
  } else if (files->bytes == limit) {
    notify(T_files_io);
    end_stream();
    kill(files->child,SIGTERM);
  }
}

static void search_action(enum SearchAction action);
static void scroll_to(size_t goal);
static void drag_scroll_tick(uint64_t now);

static void image_read(void) {
  struct ImagePreview *image = &files->image;
  /* 保留事件迴圈服務觸控與其他視窗的時間。 */
  size_t budget = 256 * 1024;
  while (budget) {
    size_t room = image->length - image->used;
    unsigned char extra;
    void *dest = room ? (unsigned char *)image->pixels + image->used : &extra;
    ssize_t got = read(files->stream, dest, room ? (room < budget ? room : budget) : 1);
    if (got < 0 && errno == EINTR) continue;
    if (got < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return;
    if (got <= 0 || !room) {
      files->finished = got == 0 && !room;
      end_stream();
      return;
    }
    image->used += (size_t)got;
    budget -= (size_t)got;
  }
}

static bool font_header(char *fields, struct ImagePreview *image) {
  char *style = strrchr(fields,'\t');
  if (!style) return false;
  *style++ = 0;
  char *family = strrchr(fields,'\t');
  if (!family) return false;
  *family++ = 0;
  uint64_t values[6];
  if (!file_wire_numbers(fields,values,6) || !values[0] || values[0] > IMAGE_W ||
      !values[1] || values[1] > IMAGE_H || !values[3] || values[3] > UINT_MAX ||
      values[2] >= values[3] || values[4] > UINT16_MAX || values[5] > 1 ||
      (*family && !file_wire_decode_path(family,image->font.family,sizeof image->font.family)) ||
      (*style && !file_wire_decode_path(style,image->font.style,sizeof image->font.style))) return false;
  image->source_width = image->width = (unsigned)values[0];
  image->source_height = image->height = (unsigned)values[1];
  image->font.index = (unsigned)values[2];
  image->font.count = (unsigned)values[3];
  image->font.glyphs = (unsigned)values[4];
  image->font.outlines = values[5] != 0;
  return true;
}

static bool pdf_header(char *fields, struct ImagePreview *image) {
  char *revision = strrchr(fields,'\t');
  if (!revision) return false;
  *revision++ = 0;
  uint64_t values[4];
  if (!valid_file_revision(revision,sizeof image->pdf.revision) ||
      !file_wire_numbers(fields,values,4) || !values[0] || values[0] > IMAGE_W ||
      !values[1] || values[1] > IMAGE_H || !values[2] || values[2] > values[3] ||
      values[3] > UINT_MAX) return false;
  image->width = (unsigned)values[0];
  image->height = (unsigned)values[1];
  image->pdf.number = (unsigned)values[2];
  image->pdf.count = (unsigned)values[3];
  strcpy(image->pdf.revision,revision);
  return true;
}

static bool image_header(void) {
  if (files->bytes < 2) return false;
  bool font = !memcmp(files->output,"F\t",2);
  bool pdf = !memcmp(files->output,"Y\t",2);
  if (!font && !pdf && memcmp(files->output,"I\t",2)) return false;
  char *end = memchr(files->output, '\n', files->bytes);
  size_t limit = font ? 640 : pdf ? 191 : 63;
  if (!end && files->bytes <= limit) return false;
  struct ImagePreview image = {0};
  if (end && (size_t)(end-files->output) <= limit) {
    *end++ = 0;
    int consumed = 0;
    bool valid = font ? font_header(files->output+2,&image) :
      pdf ? pdf_header(files->output+2,&image) :
      sscanf(files->output, "I\t%u\t%u\t%u\t%u%n", &image.width, &image.height,
             &image.source_width, &image.source_height, &consumed) == 4 &&
      !files->output[consumed] && image.width && image.width <= IMAGE_W &&
      image.height && image.height <= IMAGE_H && image.source_width >= image.width &&
      image.source_height >= image.height && image.source_width <= 8192 && image.source_height <= 8192;
    if (valid) {
      image.length = (size_t)image.width * image.height * sizeof *image.pixels;
      image.used = files->bytes - (size_t)(end - files->output);
      if (image.used <= image.length && (image.pixels = malloc(image.length))) {
        memcpy(image.pixels, end, image.used);
        files->image = image;
        image_read();
        return true;
      }
    }
  }
  end_stream();
  return true;
}

static void read_transfer_progress(void) {
  while (files->bytes >= 2 && (!memcmp(files->output,"P\t",2) ||
      (tracked_transfer(files->request) && !memcmp(files->output,"S\t",2)))) {
    char *end = memchr(files->output,'\n',files->bytes);
    if (!end) return;
    *end++ = 0;
    uint64_t parts[4];
    struct FileTransferProgress *progress = &files->progress;
    uint64_t limit = files->request == ZIP_VERIFY ? progress->total :
                     files->request == CREATE_MANIFEST ? 4096 : SELECTION_LIMIT;
    if (files->output[0] == 'S') {
      bool paused = !strcmp(files->output+2,"paused");
      if (paused || !strcmp(files->output+2,"running")) {
        progress->pausable = true;
        progress->paused = paused;
        if (progress->pending == (paused ? 'h' : 'r')) progress->pending = 0;
        if (!files->disposed || window_content_visible(WIN_FILE_TRANSFERS)) desktop_invalidate();
      }
    } else if (file_wire_numbers(files->output+2,parts,4) && parts[1] &&
        parts[1] <= limit && parts[0] <= parts[1] &&
        (!progress->total || progress->total == parts[1]) &&
        parts[0] >= progress->done && parts[2] >= progress->copied &&
        (!progress->size || progress->size == parts[3])) {
      bool changed = progress->done != parts[0] || progress->total != parts[1] ||
                     progress->copied != parts[2] || progress->size != parts[3];
      progress->done = parts[0];
      progress->total = parts[1];
      progress->copied = parts[2];
      progress->size = parts[3];
      if (changed && (!files->disposed ||
          (files->transfer.id && window_content_visible(WIN_FILE_TRANSFERS)))) desktop_invalidate();
    }
    files->bytes -= (size_t)(end-files->output);
    memmove(files->output,end,files->bytes);
  }
}

static bool read_usage_progress(void) {
  while (files->bytes >= 2 && !memcmp(files->output,"P\t",2)) {
    char *end = memchr(files->output,'\n',files->bytes);
    if (!end) return files->bytes < 52;
    *end++ = 0;
    uint64_t values[2];
    struct FileInfo *info = files->info;
    if (!info || !info->scan.streaming || !file_wire_numbers(files->output+2,values,2) ||
        values[0] < info->scan.checked || values[1] < info->scan.allocated)
      return false;
    if (!info->scan.received || values[0] != info->scan.checked || values[1] != info->scan.allocated) {
      info->scan.received = true;
      info->scan.checked = values[0];
      info->scan.allocated = values[1];
      desktop_invalidate();
    }
    files->bytes -= (size_t)(end-files->output);
    memmove(files->output,end,files->bytes);
  }
  return true;
}

static void poll_tab(void) {
  if (files->child <= 0) return;
  if (files->stream >= 0 && files->request == INFO_VOLUME_USERS) {
    read_records(volume_user_record);
    if (files->stream >= 0) return;
  } else if (files->stream >= 0 && (files->request == INFO_CHECKSUM || files->request == INFO_COMPARE)) {
    read_records(files->request == INFO_CHECKSUM ? checksum_record : compare_record);
    if (files->stream >= 0) return;
  } else if (files->stream >= 0 && (files->request == SEARCH_FILES || files->request == SELECT_NAMES || files->request == RENAME_PLAN)) {
    read_records(files->request == SEARCH_FILES ? search_record :
                 files->request == SELECT_NAMES ? selection_record : rename_record);
    if (files->stream >= 0) return;
  } else if (files->stream >= 0 && decoding_preview() && files->image.pixels) {
    image_read();
    if (files->stream >= 0) return;
  } else if (files->stream >= 0) {
    bool duplicate_scan = files->request == INFO_DUPLICATES;
    struct FileInfo *usage = folder_scan_request(files->request) ? files->info : NULL;
    char *output = usage && usage->scan.output ? usage->scan.output : files->output;
    size_t report_cap = usage && !duplicate_scan && usage->scan.protocol >= USAGE_AGE_REPORT ?
                        USAGE_GROUP_OUTPUT_BYTES : USAGE_OUTPUT_BYTES;
    size_t cap = output == files->output ? sizeof files->output-1 : report_cap-1;
    if (files->package_output) {
      output = files->package_output;
      cap = files->package_capacity - 1;
    }
    for (;;) {
      if (files->bytes == cap) {
        if (files->request == OPEN_ITEM && !memcmp(output,"A\t",2)) {
          const size_t max = APP_MANIFEST_LIMIT + 2048;
          if (cap >= max) break;
          size_t capacity = cap > max/2 ? max+1 : 2*cap+1;
          char *grown = realloc(files->package_output,capacity);
          if (!grown) break;
          if (!files->package_output) memcpy(grown,files->output,files->bytes);
          files->package_output = output = grown;
          files->package_capacity = capacity;
          cap = capacity-1;
          continue;
        }
        if (!usage || (!duplicate_scan && usage->scan.protocol < USAGE_RANKINGS) || usage->scan.output ||
            memcmp(output,duplicate_scan ? "D\t" : "U\t",2)) break;
        usage->scan.output = malloc(report_cap);
        if (!usage->scan.output) break;
        memcpy(usage->scan.output,output,files->bytes);
        output = usage->scan.output;
        cap = report_cap-1;
      }
      ssize_t count = read(files->stream,output+files->bytes,cap-files->bytes);
      if (count > 0) {
        files->bytes += (size_t)count;
        if (transfer_request(files->request)) read_transfer_progress();
        if (usage && !usage->scan.output && !read_usage_progress()) {
          notify(T_files_io);
          end_stream();
          kill(files->child,SIGTERM);
          break;
        }
        if (decoding_preview() && image_header()) break;
        continue;
      }
      if (count < 0 && errno == EINTR) continue;
      if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return;
      files->finished = count == 0;
      break;
    }
    if (decoding_preview() && files->image.pixels) {
      if (files->stream >= 0) return;
    } else {
      output[files->bytes] = 0;
      end_stream();
    }
  }
  int status;
  pid_t result = waitpid(files->child, &status, WNOHANG);
  if (!result || (result < 0 && errno == EINTR)) return;
  uint64_t transfer_id = files->transfer.id;
  files->child = 0;
  if (files->request == LIST && (files->request_cancelled || result < 0 || !WIFEXITED(status) ||
                                 WEXITSTATUS(status) || !files->finished)) free(take_pending_open());
  bool tree = workspace.tree_reader == files;
  if (files->request_cancelled) {
    files->request_cancelled = false;
    files->auto_measure = false;
    if (files->request == LIST || files->request == REVEAL_ITEM) { free(files->list_path); files->list_path = NULL; }
    if (files->request == TRASH_EMPTY) finish_empty_trash(NULL,T_files_io);
    desktop_invalidate();
  } else if (files->request == RECENT_TOUCH) {
    /* 開啟請求已交給應用程式，歷史寫入失敗不會中斷操作。 */
    desktop_invalidate();
  } else if (files->request == INFO_VOLUME_USERS) {
    if (!files->info->users_done || result < 0 || !WIFEXITED(status) ||
        WEXITSTATUS(status) || !files->finished) {
      free(files->info->users);
      files->info->users = NULL;
      notify(T_files_io);
    }
    desktop_invalidate();
  } else if (files->request == SEARCH_FILES) {
    if (!files->search_stopped && !files->notice &&
        (!files->search_done || result < 0 || !WIFEXITED(status) || WEXITSTATUS(status)))
      notify(T_files_io);
    enum SearchAction after = files->after_search;
    files->after_search = SEARCH_STAY;
    search_action(after);
    desktop_invalidate();
  } else if (files->request == RENAME_PLAN) {
    struct RenameDraft *draft = files->rename_draft;
    int changes = 0, blocked = 0;
    for (int i = 0; i < draft->count; ++i) {
      char state = draft->rows[i].state;
      if (state == 'r') changes++;
      else if (state != 's') blocked++;
    }
    draft->ready = !files->notice && result > 0 && WIFEXITED(status) && !WEXITSTATUS(status) && files->finished &&
                   *draft->token && draft->count == draft->expected && changes == draft->changes && blocked == draft->blocked;
    if (!draft->ready && !files->notice) notify(T_files_io);
    desktop_invalidate();
  } else if (files->request == SELECT_NAMES) {
    if (result > 0 && WIFEXITED(status) && WEXITSTATUS(status) == 0 && files->finished &&
        !files->notice && files->expected_picks == files->pending_picks.count) {
      free_picks(&files->picked);
      if (files->view == SEARCH_FORM) files->view = BROWSER;
      files->picked = files->pending_picks;
      files->pending_picks = (struct Picked){0};
      int end = files->range_endpoint;
      if (end >= 0 && end < files->count && pick_index(&files->picked,files->entries[end].name) >= 0)
        select_row(end);
      else find_picked_row();
    } else if (!files->notice) notify(T_files_io);
    free_picks(&files->pending_picks);
    desktop_invalidate();
  } else if (files->request == INFO_CHECKSUM) {
    if (files->notice || result < 0 || !WIFEXITED(status) || WEXITSTATUS(status) ||
        !files->finished || !*files->info->checksum) {
      files->info->checksum[0] = 0;
      if (!files->notice) notify(T_files_io);
    }
    desktop_invalidate();
  } else if (files->request == INFO_COMPARE) {
    if (files->notice || result < 0 || !WIFEXITED(status) || WEXITSTATUS(status) ||
        !files->finished || !files->info->comparison.outcome) {
      files->info->comparison.outcome = 0;
      if (!files->notice) notify(T_files_io);
    }
    desktop_invalidate();
  } else if (files->request == INFO_USAGE && files->info && files->info->scan.streaming &&
             !files->info->scan.received && !files->bytes && !files->notice &&
             result > 0 && WIFEXITED(status) && WEXITSTATUS(status)) {
    /* 恢復媒體可能只更新桌面。依序退回舊版串流與摘要格式。 */
    start_folder_measurement((enum UsageProtocol)(files->info->scan.protocol-1));
  } else if (result > 0 && WIFEXITED(status) && WEXITSTATUS(status) == 0 && files->finished) {
    response();
  } else if (files->request == TRASH_EMPTY) {
    finish_empty_trash(NULL,T_files_io);
  } else if (files->request == RENAME_HISTORY_APPLY) {
    char error[] = "E\tio";
    rename_history_result(error);
  } else if (batch_request(files->request)) {
    report_batch_failure();
  } else {
    if (files->request == LIST || files->request == REVEAL_ITEM) { free(files->list_path); files->list_path = NULL; }
    files->history_target = 0;
    files->auto_measure = false;
    if (decoding_preview()) clear_preview();
    notify(T_files_io);
  }
  if (folder_scan_request(files->request) && files->info) {
    free(files->info->scan.output);
    files->info->scan.output = NULL;
  }
  free(files->package_output);
  files->package_output = NULL;
  if (transfer_id && files->transfer.id == transfer_id) record_transfer_result(0,0,T_files_io);
  if (tree) workspace.tree_reader = NULL;
  if (!files->child && files->scroll_pending) {
    files->scroll_pending = false;
    if (!files->notice) scroll_to(files->scroll_goal);
  }
  if (!files->child && files->pending_pick) {
    size_t index = files->pending_pick-1;
    files->pending_pick = 0;
    bool extend = files->pending_extend;
    files->pending_extend = false;
    if (!files->notice && (files->view == BROWSER || files->view == TRASH) && index >= files->start &&
        index-files->start < (size_t)files->count)
      focus_file_row((int)(index-files->start),extend);
  }
}

static void fail_thumbnails(void) {
  close_thumbnail_stream(true);
  while (thumbnails.next < thumbnails.count)
    thumbnails.entries[thumbnails.order[thumbnails.next++]].ready = true;
  desktop_invalidate();
}

static void read_thumbnails(uint64_t now) {
  bool changed = false;
  /* 一次最多接收四張，讓大型資料夾有機會處理滑鼠與鍵盤事件。 */
  for (unsigned reads = 0, frames = 0; reads < 16 && frames < 4 && thumbnails.next < thumbnails.count; ++reads) {
    const uint8_t *record = thumbnails.record;
    unsigned w = 0, h = 0;
    size_t wanted = 2;
    if (thumbnails.used >= 2) {
      w = record[0];
      h = record[1];
      if (w > thumbnails.edge || h > thumbnails.edge || ((w == 0) != (h == 0))) {
        fail_thumbnails();
        return;
      }
      wanted += (size_t)w*h*sizeof(uint32_t);
      if (thumbnails.used == wanted) {
        unsigned slot = thumbnails.order[thumbnails.next++];
        struct Thumbnail *entry = &thumbnails.entries[slot];
        if (w && !thumbnails.pixels) thumbnails.pixels = calloc(PAGE*THUMB_PIXELS,sizeof(uint32_t));
        if (w && thumbnails.pixels) {
          memcpy(thumbnails.pixels+slot*THUMB_PIXELS,record+2,wanted-2);
          entry->w = w;
          entry->h = h;
        }
        entry->ready = true;
        thumbnails.used = 0;
        thumbnails.deadline = now+THUMB_TIMEOUT_MS;
        changed = true;
        ++frames;
        continue;
      }
    }
    ssize_t count = read(thumbnails.stream,thumbnails.record+thumbnails.used,wanted-thumbnails.used);
    if (count < 0 && errno == EINTR) continue;
    if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
    if (count <= 0) { fail_thumbnails(); return; }
    thumbnails.used += (size_t)count;
  }
  if (thumbnails.next == thumbnails.count) close_thumbnail_stream(false);
  if (changed) desktop_invalidate();
}

static void poll_thumbnails(void) {
  if (*thumbnails.folder && (!files || !files->icon_view || strcmp(files->dir,thumbnails.folder) ||
      !linux_screen_awake() || screen_guard_active() || power_waiting() || !window_content_visible(WIN_FILES))) {
    clear_thumbnails();
  } else if (thumbnails.stream >= 0) {
    uint64_t now = hal.millis();
    if (files->view != BROWSER || files->start != thumbnails.page) cancel_thumbnails();
    else if (now >= thumbnails.deadline) fail_thumbnails();
    else read_thumbnails(now);
  }
  if (thumbnails.child > 0 && thumbnails.stream < 0) {
    pid_t reaped = waitpid(thumbnails.child,NULL,WNOHANG);
    if (reaped > 0 || (reaped < 0 && errno == ECHILD)) {
      thumbnails.child = 0;
      if (*thumbnails.folder) desktop_invalidate();
    }
  }
}

static void poll_closed_tabs(bool background_only) {
  struct Files **next = &closed_tabs;
  while (*next) {
    struct Files *tab = *next;
    if (background_only && !background_request(tab->request)) {
      next = &tab->closed_next;
      continue;
    }
    if (batch_request(tab->request) || transfer_request(tab->request) ||
        tab->request == CREATE_FILE || tab->request == RECENT_CLEAR || tab->request == PASTE_IMAGE ||
        tab->request == RENAME_HISTORY_APPLY) {
      files = tab;
      poll_tab();
      if (tab->child > 0) next = &tab->closed_next;
      else { *next = tab->closed_next; free(tab); }
      continue;
    }
    if (tab->stream >= 0) {
      /* 常用資料夾的寫入可跨分頁關閉完成。收掉已無視窗接收的回覆。 */
      char discard[4096];
      for (int i = 0; i < 4 && read(tab->stream,discard,sizeof discard)>0; ++i) {}
    }
    pid_t reaped = waitpid(tab->child,NULL,WNOHANG);
    if (reaped > 0 || (reaped < 0 && errno == ECHILD)) {
      *next = tab->closed_next;
      if (tab->request == TRASH_EMPTY) workspace.trash_revision++;
      close_file_stream(tab);
      free(tab);
    } else {
      next = &tab->closed_next;
    }
  }
}

void files_background_poll(void) {
  poll_closed_tabs(true);
  for (int i = 0; i < tab_count; ++i) {
    files = tabs[i];
    if (background_request(files->request)) poll_tab();
  }
  files = tab_count ? tabs[active_tab] : NULL;
}

void files_poll(void) {
  poll_volumes(tab_count > 0 && window_content_visible(WIN_FILES));
  poll_closed_tabs(false);
  for (unsigned i=0;i<2;i++) if (readers[i]) {
    files=readers[i];
    poll_tab();
  }
  for (int i = 0; i < tab_count; i++) {
    files = tabs[i];
    poll_tab();
    if (files->view == TEXT && files->child <= 0 && files->editor_session &&
        !terminal_editor_running(files->editor_session)) {
      files->editor_session = 0;
      start_preview(files->preview_path,files->preview_label,files->preview_kind,true);
    }
    if (files->child <= 0 && files->lost_volume && files->view == BROWSER) {
      bool inside = within_location(files->dir,files->lost_volume);
      free(files->lost_volume);
      files->lost_volume = NULL;
      if (inside) {
        if (files->folder_transfer) window_close(WIN_FILE_PICKER);
        files->refresh_listing = false;
        files->confirmation = CONFIRM_NONE;
        if (transfer_drag.tab == files) files_drag_cancel();
        clear_selection();
        unsigned notice = files->notice == T_files_unmounted ? T_files_unmounted : T_io_gone;
        list(".",0);
        if (files->child > 0) files->list_notice = notice;
        else notify(notice);
      }
    }
    if (files->child <= 0 && files->refresh_listing && files->view == BROWSER && !files->confirmation &&
        files != transfer_drag.tab && !files->folder_transfer) {
      files->refresh_listing = false;
      clear_selection();
      page(files->start+(size_t)files->top);
    }
    if (i == active_tab && files->watch.due && hal.millis() >= files->watch.due && files->child <= 0 &&
        files->view == BROWSER && !files->confirmation && files != transfer_drag.tab && !files->folder_transfer &&
        !linux_context_menu_active() && !screen_guard_active() && window_content_visible(WIN_FILES)) {
      unsigned notice = files->notice;
      files->watch.due = 0;
      if (files->watch.target_lost) {
        files->count = files->top = 0;
        files->start = files->total = 0;
        files->watch.target_lost = false;
      }
      page(files->start+(size_t)files->top);
      if (files->child > 0) files->list_notice = notice;
    }
    if (files->child <= 0 && files->view == TRASH && files->trash_revision != workspace.trash_revision) {
      if (files->confirmation == CONFIRM_TRASH) files->confirmation = CONFIRM_NONE;
      clear_selection();
      files->batch_report = false;
      trash_page(0);
    }
    if (files->child <= 0 && files->view == SEARCH_RESULTS && files->recent_results &&
        files->recent_revision != workspace.recent_revision) files_recent();
  }
  files = tab_count ? tabs[active_tab] : NULL;
  poll_thumbnails();
  if (files) sync_tree_visibility();
  if (!workspace.tree_reader && workspace.tree_dirty && !closed_tabs && files) {
    workspace.tree_dirty = false;
    clear_tree();
    desktop_invalidate();
  }
  if (files && files != transfer_drag.tab && !files->folder_transfer && files->child <= 0 && !files->notice &&
      (files->view == BROWSER || files->view == TRASH) && *files->dir &&
      !workspace.favorites_checked && !favorites_pending()) {
    workspace.favorites_checked = true;
    start(FAVORITES,"favorites",NULL,NULL);
  }
}

static bool path_in(const char *directory, const char *name, char *output, size_t cap) {
  if (!*directory) return false;
  int size = snprintf(output,cap,"%s/%s",strcmp(directory,"/") ? directory : "",name);
  if (size >= 0 && (size_t)size < cap) return true;
  notify(T_files_invalid);
  return false;
}
static bool make_path(const char *name, char *output, size_t cap) {
  return path_in(files->dir,name,output,cap);
}

static bool previewable(char kind) {
  return kind == 'f' || kind == 'l';
}

static bool has_suffix(const char *name, const char *suffix) {
  size_t length = strlen(name), ending = strlen(suffix);
  return length >= ending && !strcasecmp(name+length-ending,suffix);
}

static bool tar_name(const char *name) {
  return has_suffix(name,".tar") || has_suffix(name,".tar.gz") || has_suffix(name,".tgz") ||
         has_suffix(name,".tar.zst") || has_suffix(name,".tzst") ||
         has_suffix(name,".7z") || has_suffix(name,".tar.xz") || has_suffix(name,".txz") ||
         has_suffix(name,".tar.bz2") || has_suffix(name,".tbz") || has_suffix(name,".tbz2");
}

static bool archive_name(const char *name) {
  return has_suffix(name,".zip") || tar_name(name);
}

static bool zip_list(size_t first) {
  struct ZipView *zip = files->zip;
  char position[24];
  snprintf(position,sizeof position,"%zu",first);
  char *args[] = {"agenticos","--files","--ui",zip->legacy ? "archive-list" : "archive-page",zip->path,position,
                  *zip->revision ? zip->revision : NULL,NULL};
  return run_request(ZIP_LIST,"/opt/agenticos/agenticos",args);
}

static bool zip_list_ready(void) {
  return files->zip->data && (files->zip->legacy || *files->zip->revision);
}

static void open_zip(const char *path, const char *name, bool quick_preview) {
  if (files->child > 0) return;
  struct ZipView *zip = calloc(1,sizeof *zip);
  if (zip) {
    zip->path = strdup(path);
    zip->name = strdup(name);
    zip->quick_preview = quick_preview;
  }
  files->zip = zip;
  if (!zip || !zip->path || !zip->name || !zip_list(0)) {
    clear_zip();
    notify(T_files_io);
    return;
  }
  files->zip_return = files->view;
  files->view = ZIP_CONTENT;
  files->scroll_pending = false;
}

static void back_from_zip(void) {
  if (files->child > 0) {
    if (files->request != ZIP_LIST) return;
    end_stream();
    kill(files->child,SIGTERM);
    files->request_cancelled = true;
  }
  files->view = files->zip_return;
  files->scroll_pending = false;
  files->scroll_target = SCROLL_NONE;
  files->main_scroll.dragging = false;
  files->last_pick = 0;
  clear_zip();
  notify(0);
}

static void zip_change(const char *path, bool unpack) {
  if (files->child > 0) return;
  snprintf(files->selected_path,sizeof files->selected_path,"%s",path);
  start(unpack ? ZIP_UNPACK : ZIP_PACK,unpack ? "archive-unpack" : "archive-pack",files->selected_path,NULL);
}

static bool zip_member_ready(void) {
  const struct ZipView *zip = files->zip;
  size_t first_visible = zip->first+(size_t)zip->top;
  return files->child <= 0 && *zip->revision && zip->selected > first_visible &&
         zip->selected-first_visible <= (size_t)zip->visible &&
         zip->selected-zip->first <= (size_t)zip->count &&
         zip->rows[zip->selected-zip->first-1].kind == 'f';
}

static bool zip_verify_ready(void) {
  return files->child <= 0 && zip_list_ready() && *files->zip->revision;
}

static void archive_verify(void) {
  if (!zip_verify_ready()) return;
  const struct ZipView *zip = files->zip;
  char count[24];
  snprintf(count,sizeof count,"%zu",zip->total);
  char *args[] = {"agenticos","--files","--ui","archive-test",zip->path,(char *)zip->revision,count,NULL};
  if (run_request(ZIP_VERIFY,"/opt/agenticos/agenticos",args) && !files->request_cancelled)
    files->progress.total = zip->total ? zip->total : 1;
}

static void zip_extract_member(void) {
  if (!zip_member_ready()) return;
  struct ZipView *zip = files->zip;
  char position[24];
  snprintf(position,sizeof position,"%zu",zip->selected-1);
  snprintf(files->selected_path,sizeof files->selected_path,"%s",zip->path);
  char *args[] = {"agenticos","--files","--ui","archive-extract",files->selected_path,position,zip->revision,NULL};
  run_request(ZIP_MEMBER,"/opt/agenticos/agenticos",args);
}

static void zip_selection(void) {
  char *args[SELECTION_LIMIT+6] = {"agenticos","--files","--ui","archive-pack-set",files->dir};
  memcpy(args+5,files->picked.names,(size_t)files->picked.count*sizeof *args);
  run_request(ZIP_PACK,"/opt/agenticos/agenticos",args);
}

static void create_manifest(void) {
  char *args[SELECTION_LIMIT+6] = {"agenticos","--files","--ui","create-sha256",files->selected_path};
  snprintf(files->selected_path,sizeof files->selected_path,"%s",files->dir);
  if (files->picked.count) memcpy(args+5,files->picked.names,(size_t)files->picked.count*sizeof *args);
  else args[5] = files->entries[files->selection].name;
  run_request(CREATE_MANIFEST,"/opt/agenticos/agenticos",args);
}

static void open_properties(const char *path, const char *name, bool trashed) {
  if (files->child > 0) return;
  struct FileInfo *info = calloc(1,sizeof *info);
  if (info) {
    info->path = strdup(path);
    info->name = strdup(name);
    info->trashed = trashed;
  }
  if (!info || !info->path || !info->name) {
    file_info_free(info);
    notify(T_files_io);
    return;
  }
  if (!start(INFO_ITEM,trashed ? "trash-info" : "info",info->path,NULL)) {
    file_info_free(info);
    return;
  }
  files->info = info;
  files->info_return = files->view;
  files->view = PROPERTIES;
}

static void open_selection_info(void) {
  struct FileInfo *info = calloc(1,sizeof *info);
  if (!info) { notify(T_files_io); return; }
  info->selected_total = (unsigned)files->picked.count;
  bool trashed = files->view == TRASH;
  char *args[SELECTION_LIMIT+6] = {"agenticos","--files","--ui",
                                  trashed ? "selection-info-trash" : "selection-info-in"};
  size_t count = 4;
  if (!trashed) args[count++] = files->dir;
  memcpy(args+count,files->picked.names,info->selected_total*sizeof *args);
  if (!run_request(INFO_SELECTION,"/opt/agenticos/agenticos",args)) { free(info); return; }
  files->info = info;
  files->info_return = files->view;
  files->view = PROPERTIES;
}

static void cancel_properties_request(void) {
  if (files->child <= 0) return;
  end_stream();
  kill(files->child,SIGTERM);
  files->request_cancelled = true;
}

static void close_properties(void) {
  cancel_properties_request();
  file_info_free(files->info);
  files->info = NULL;
  files->view = files->info_return;
  files->scroll_target = SCROLL_NONE;
  files->main_scroll.dragging = false;
  files->last_pick = 0;
  notify(0);
}

static void show_usage_rank(bool show) {
  files->info->show_rank = show;
  files->scroll_target = SCROLL_NONE;
  files->main_scroll.dragging = false;
  scroll_bar_show(&files->main_scroll,hal.millis());
  notify(0);
}

static void back_from_properties(void) {
  if (files->info->users_mount) { close_properties(); return; }
  if (files->info->users_open) {
    cancel_properties_request();
    files->info->users_open = false;
    free(files->info->users);
    files->info->users = NULL;
    files->scroll_target = SCROLL_NONE;
    files->main_scroll.dragging = false;
    notify(0);
    return;
  }
  if (files->info->comparison.text.open) {
    cancel_properties_request();
    text_comparison_clear(&files->info->comparison.text);
    files->scroll_target = SCROLL_NONE;
    files->main_scroll.dragging = false;
    notify(0);
    return;
  }
  if (files->info->comparison.open) {
    cancel_properties_request();
    file_comparison_clear(&files->info->comparison);
    files->scroll_target = SCROLL_NONE;
    files->main_scroll.dragging = false;
    notify(0);
    return;
  }
  if (files->info->checksum_open) {
    cancel_properties_request();
    files->info->checksum_open = files->info->checksum_focus = false;
    desktop_discard_input();
    notify(0);
    return;
  }
  if (!files->info->show_rank) { close_properties(); return; }
  cancel_properties_request();
  struct UsageGroups *groups = file_info_groups(files->info);
  if (groups && groups->open) {
    groups->open = false;
    show_usage_rank(true);
    return;
  }
  if (files->info->usage_tab == USAGE_DUPLICATES) {
    files->info->usage_tab = USAGE_DIRECT;
    show_usage_rank(true);
    return;
  }
  show_usage_rank(false);
}

static bool can_measure_folder(void) {
  return files->info->kind == 'd' && !files->info->trashed;
}

static bool can_find_file_users(void) {
  const struct FileInfo *info = files->info;
  return files->child <= 0 && (info->users_mount ||
         (info->data && !info->trashed && !info->show_rank && (info->kind == 'd' || info->kind == 'f')));
}

static void find_file_users(void) {
  if (!can_find_file_users()) return;
  struct FileInfo *info = files->info;
  char identity[48];
  bool volume = info->users_mount != 0;
  info->users_open = true;
  info->users_done = false;
  free(info->users);
  info->users = NULL;
  if (volume) {
    info->users = calloc(1,sizeof *info->users);
    if (!info->users) { notify(T_files_io); return; }
    info->users->selected = -1;
    snprintf(identity,sizeof identity,"%" PRIu64,info->users_mount);
  } else {
    snprintf(identity,sizeof identity,"%" PRIu64 ":%" PRIu64,info->device,info->inode);
  }
  char *args[] = {"agenticos-monitor",volume ? "volume-users" : "file-users",info->path,"--ui",identity,NULL};
  if (run_request(volume ? INFO_VOLUME_USERS : INFO_USERS,MONITOR_CLI_PATH,args))
    scroll_bar_show(&files->main_scroll,hal.millis());
}

static bool open_volume_users(const struct Volume *volume,bool after_eject) {
  if (!volume || !volume->id || volume->token || files->child > 0 || files->info) return false;
  struct FileInfo *info = calloc(1,sizeof *info);
  if (!info) return false;
  info->path = strdup(volume->path);
  info->name = strdup(volume->label);
  if (!info->path || !info->name) { file_info_free(info); return false; }
  info->users_mount = volume->id;
  info->users_after_eject = after_eject;
  files->info = info;
  files->info_return = files->view;
  files->view = PROPERTIES;
  files->scroll_target = SCROLL_NONE;
  files->main_scroll.dragging = false;
  find_file_users();
  desktop_invalidate();
  return true;
}

static const struct FileUser *selected_file_user(void) {
  const struct FileUsers *users = files->info->users;
  return users && users->selected >= 0 && users->selected < users->count ? &users->rows[users->selected] : NULL;
}

static bool can_edit_info_mode(void) {
  const struct FileInfo *info = files->info;
  return files->child <= 0 && info->permission_stamp && (info->kind == 'f' || info->kind == 'd') &&
         !info->trashed && !info->show_rank;
}

static bool acl_loading(void) {
  return files->child > 0 && files->request == INFO_ACL && !files->request_cancelled;
}

static bool can_toggle_acl(void) {
  const struct FileInfo *info = files->info;
  return info->acl_supported && !info->show_rank && (files->child <= 0 || acl_loading());
}

static void toggle_acl(void) {
  struct FileInfo *info = files->info;
  if (acl_loading()) {
    cancel_properties_request();
    notify(0);
  } else if (info->acl) {
    file_info_clear_acl(info);
    notify(0);
  } else {
    char identity[48];
    snprintf(identity,sizeof identity,"%" PRIu64 ":%" PRIu64,info->device,info->inode);
    start(INFO_ACL,"acl",info->path,identity);
  }
}

static bool xattrs_loading(void) {
  return files->child > 0 && files->request == INFO_XATTRS && !files->request_cancelled;
}

static bool can_toggle_xattrs(void) {
  const struct FileInfo *info = files->info;
  return info->xattrs_supported && !info->show_rank && (files->child <= 0 || xattrs_loading());
}

static void toggle_xattrs(void) {
  struct FileInfo *info = files->info;
  if (xattrs_loading()) {
    cancel_properties_request();
    notify(0);
  } else if (info->xattrs.data) {
    file_info_clear_xattrs(info);
    notify(0);
  } else {
    char identity[48];
    snprintf(identity,sizeof identity,"%" PRIu64 ":%" PRIu64,info->device,info->inode);
    start(INFO_XATTRS,"xattrs",info->path,identity);
  }
}

static bool can_choose_default_app(void) {
  const struct FileInfo *info = files->info;
  return files->child <= 0 && info->data && !info->trashed && !info->show_rank &&
         (info->kind == 'f' || info->kind == 'l');
}

static void begin_mode_edit(void) {
  struct FileInfo *info = files->info;
  info->draft_mode = info->mode;
  info->permission_focus = -1;
  info->editing_mode = true;
  files->scroll_target = SCROLL_NONE;
  files->main_scroll.dragging = false;
  notify(0);
}

static void cancel_mode_edit(void) {
  files->info->editing_mode = false;
  notify(0);
}

static bool can_apply_mode(void) {
  return can_edit_info_mode() && files->info->mode != files->info->draft_mode;
}

static void apply_info_mode(void) {
  if (!can_apply_mode()) return;
  struct FileInfo *info = files->info;
  char bits[8];
  snprintf(bits,sizeof bits,"%03o",info->draft_mode);
  char *args[] = {"agenticos","--files","--ui","chmod",info->path,(char *)info->permission_stamp,bits,NULL};
  run_request(INFO_MODE_CHANGE,"/opt/agenticos/agenticos",args);
}

static void begin_group_edit(void) {
  struct FileInfo *info = files->info;
  if (!can_edit_info_mode() || !info->group_editable) return;
  if (start(INFO_GROUP_CHOICES,"chgrp-candidates",info->path,info->permission_stamp))
    info->choosing_group = true;
}

static void cancel_group_edit(void) {
  if (files->child > 0) {
    if (files->request != INFO_GROUP_CHOICES) return;
    cancel_properties_request();
  }
  file_info_clear_groups(files->info);
  files->scroll_target = SCROLL_NONE;
  files->main_scroll.dragging = false;
  notify(0);
}

static bool can_apply_group(void) {
  const struct FileGroups *groups = files->info->groups;
  return can_edit_info_mode() && groups && groups->selected >= 0 &&
         groups->rows[groups->selected].id != groups->current;
}

static void apply_info_group(void) {
  if (!can_apply_group()) return;
  struct FileInfo *info = files->info;
  char group[16];
  snprintf(group,sizeof group,"%" PRIu64,info->groups->rows[info->groups->selected].id);
  char *args[] = {"agenticos","--files","--ui","chgrp",info->path,(char *)info->permission_stamp,group,NULL};
  run_request(INFO_GROUP_CHANGE,"/opt/agenticos/agenticos",args);
}

static void start_folder_measurement(enum UsageProtocol protocol) {
  if (files->child > 0 || !can_measure_folder()) return;
  struct FileInfo *info = files->info;
  char identity[48];
  snprintf(identity,sizeof identity,"%" PRIu64 ":%" PRIu64,info->device,info->inode);
  static const char *const flags[] = {"--ui-summary","--ui-progress","--ui-rankings","--ui-categories","--ui-ages","--ui-groups","--ui-empty","--ui-sizes","--ui-zero","--ui-storage"};
  char *args[] = {"agenticos-monitor","disk-usage",info->path,(char *)flags[protocol],identity,NULL};
  if (run_request(INFO_USAGE,MONITOR_CLI_PATH,args)) {
    free(info->scan.output);
    memset(&info->scan,0,sizeof info->scan);
    info->scan.protocol = protocol;
    info->scan.streaming = protocol != USAGE_SUMMARY;
  }
}
static void measure_folder(void) { start_folder_measurement(USAGE_STORAGE_REPORT); }

static void scan_duplicates(void) {
  if (files->child > 0 || !can_measure_folder()) return;
  struct FileInfo *info = files->info;
  char identity[48];
  snprintf(identity,sizeof identity,"%" PRIu64 ":%" PRIu64,info->device,info->inode);
  char *args[] = {"agenticos-monitor","disk-duplicates",info->path,"--ui-report",identity,NULL};
  if (run_request(INFO_DUPLICATES,MONITOR_CLI_PATH,args)) {
    free(info->scan.output);
    memset(&info->scan,0,sizeof info->scan);
    info->scan.streaming = true;
  }
}

static bool can_checksum(void) {
  return files->info->checksum_supported && files->info->kind == 'f' &&
         !files->info->trashed && files->child <= 0;
}

static bool checksum_ready(void) {
  return files->view == PROPERTIES && files->info->checksum_open &&
         files->child <= 0 && *files->info->checksum;
}

static void start_checksum(void) {
  if (!can_checksum()) return;
  struct FileInfo *info = files->info;
  if (!info->checksum_open) files->input[0] = 0;
  info->checksum_open = true;
  info->checksum_focus = false;
  info->checksum[0] = 0;
  info->checksum_progress = 0;
  char identity[48];
  snprintf(identity,sizeof identity,"%" PRIu64 ":%" PRIu64,info->device,info->inode);
  char *args[] = {"agenticos","--files","--ui","checksum",info->path,identity,NULL};
  run_request(INFO_CHECKSUM,"/opt/agenticos/agenticos",args);
}

static bool can_compare(void) {
  return files->info->compare_supported && !files->info->trashed && !files->info->show_rank && files->child <= 0;
}

static bool can_verify_manifest(void) {
  if (!can_compare() || !can_checksum()) return false;
  const char *name = files->info->name;
  const char *suffix = strrchr(name,'.');
  return !strcasecmp(name,"SHA256SUMS") || (suffix &&
         (!strcasecmp(suffix,".sha256") || !strcasecmp(suffix,".sha256sum") || !strcasecmp(suffix,".sha256sums")));
}

static unsigned compare_caption(void) {
  if (files->info->comparison.manifest) return T_files_verify_manifest;
  return files->info->kind == 'd' ? T_files_compare_folders : T_files_compare;
}

static void start_comparison(void) {
  struct FileInfo *info = files->info;
  struct FileComparison *comparison = &info->comparison;
  if (!can_compare() || (!comparison->manifest && !comparison->path)) return;
  char identity[48];
  snprintf(identity,sizeof identity,"%" PRIu64 ":%" PRIu64,info->device,info->inode);
  free(comparison->label);
  comparison->label = NULL;
  comparison->scanned = comparison->total = 0;
  comparison->entry_progress = 0;
  comparison->outcome = 0;
  directory_comparison_clear(comparison->tree);
  char *operation = comparison->manifest ? "verify-sha256" : comparison->tree ? "compare-tree" : "compare";
  char *args[] = {"agenticos","--files","--ui",operation,info->path,
                  comparison->manifest ? identity : comparison->path,comparison->manifest ? NULL : identity,NULL};
  run_request(INFO_COMPARE,"/opt/agenticos/agenticos",args);
}

static void verify_manifest(void) {
  if (!can_verify_manifest()) return;
  struct DirectoryComparison *tree = calloc(1,sizeof *tree);
  if (!tree) { notify(T_files_io); return; }
  struct FileComparison *comparison = &files->info->comparison;
  file_comparison_clear(comparison);
  comparison->tree = tree;
  comparison->open = comparison->manifest = true;
  files->scroll_target = SCROLL_NONE;
  files->main_scroll.dragging = false;
  start_comparison();
}

static bool can_text_diff(void) {
  const struct FileComparison *c = &files->info->comparison;
  return c->open && !c->tree && c->outcome && c->outcome != 'e' && files->child <= 0;
}

static void start_text_comparison(void) {
  if (!can_text_diff()) return;
  struct FileInfo *info = files->info;
  struct FileComparison *c = &info->comparison;
  text_comparison_clear(&c->text);
  c->text.open = true;
  files->scroll_target = SCROLL_NONE;
  files->main_scroll.dragging = false;
  char identity[48];
  snprintf(identity,sizeof identity,"%" PRIu64 ":%" PRIu64,info->device,info->inode);
  char *args[] = {"agenticos","--files","--ui",info->diff_index ? "text-diff-indexed" : "text-diff",
                  info->path,c->path,identity,NULL};
  run_request(INFO_TEXT_DIFF,"/opt/agenticos/agenticos",args);
}

static void comparison_chosen(const char *path,void *owner) {
  if (!files || files->view != PROPERTIES || files->info != owner || !can_compare()) return;
  char *target = strdup(path);
  struct DirectoryComparison *tree = files->info->kind == 'd' ? calloc(1,sizeof *tree) : NULL;
  if (!target || (files->info->kind == 'd' && !tree)) {
    free(target);
    free(tree);
    notify(T_files_io);
    return;
  }
  file_comparison_clear(&files->info->comparison);
  files->info->comparison.path = target;
  files->info->comparison.tree = tree;
  files->info->comparison.open = true;
  files->scroll_target = SCROLL_NONE;
  files->main_scroll.dragging = false;
  start_comparison();
}

static void choose_comparison(void) {
  if (can_compare())
    file_picker_open(WIN_FILES,files->dir[0] ? files->dir : ".",files->info->kind == 'd' ? "/" : "*",
                     comparison_chosen,files->info);
}

static struct ControlRect checksum_field(int w) {
  return (struct ControlRect){24,165,w-48,38};
}

static bool start_preview(const char *path, const char *label, char kind, bool preview_only) {
  if (!preview_only && kind=='f' && android_target(path)) return open_android_target(path);
  char *target = strdup(path);
  if (!target) { notify(T_files_io); return false; }
  bool replacing = preview_view();
  bool from_search = replacing ? files->search_preview : files->view == SEARCH_RESULTS;
  bool match = from_search && files->result_mode == SEARCH_TEXT;
  char fit[32];
  snprintf(fit, sizeof fit, "%dx%d", files->preview_w > 0 ? files->preview_w : 800,
           files->preview_h > 0 ? files->preview_h : 480);
  if (!preview_only && has_suffix(path,".pdf")) snprintf(fit,sizeof fit,"%dx%d",IMAGE_W,IMAGE_H);
  const char *operation = !preview_only ? "open" : kind == 'l' ? "preview-link" : "preview";
  bool started = match ? start_text_query(PREVIEW_MATCH,"preview-match",path,files->search_query,files->result_options,NULL) :
                 preview_only ? start(PREVIEW,operation,path,fit) :
                 start_ordered(OPEN_ITEM,operation,path,fit,NULL,listing_options(files->order));
  if (!started) { free(target); return false; }
  if (label != files->preview_label)
    snprintf(files->preview_label, sizeof files->preview_label, "%s", label);
  files->search_preview = from_search;
  clear_preview();
  if (match || preview_only || replacing) files->view = PREVIEW_ITEM;
  files->preview_kind = kind;
  files->preview_path = target;
  return true;
}

static bool start_hex_page(uint64_t offset,bool reload) {
  if (files->child > 0 || !files->preview_path) return false;
  char position[24];
  snprintf(position,sizeof position,"%" PRIu64,offset);
  char *args[] = {"agenticos","--files","--ui","hex-page",files->preview_path,position,
                  reload ? "" : files->hex.revision,NULL};
  return run_request(HEX_PAGE,"/opt/agenticos/agenticos",args);
}

static bool can_preview_table(void) {
  return files->view == TEXT && files->child <= 0 && files->preview_kind != 'l' &&
         files->preview_path && (has_suffix(files->preview_path,".csv") ||
                                 has_suffix(files->preview_path,".tsv"));
}

static void toggle_table_preview(void) {
  if (files->child > 0) return;
  if (files->view == TABLE_VIEW) {
    files->view = TEXT;
    files->scroll_target = SCROLL_NONE;
    files->main_scroll = (struct ScrollBarInput){0};
    free(files->table_preview);
    files->table_preview = NULL;
    notify(0);
  } else if (can_preview_table()) {
    start(TABLE_PREVIEW,"table-preview-wire",files->preview_path,NULL);
  }
}

static bool can_step_preview_page(int step) {
  const struct ImagePreview *image = &files->image;
  if (files->view != IMAGE || files->child > 0 || !files->preview_path) return false;
  if (image->pdf.count)
    return step < 0 ? image->pdf.number > 1 : image->pdf.number < image->pdf.count;
  return image->font.count && (step < 0 ? image->font.index > 0 : image->font.index+1 < image->font.count);
}

static void load_preview_page(unsigned target) {
  const struct ImagePreview *image = &files->image;
  bool pdf = image->pdf.count != 0;
  if (files->view != IMAGE || files->child > 0 || !files->preview_path) return;
  if (pdf ? (!target || target > image->pdf.count || target == image->pdf.number)
          : (target >= image->font.count || target == image->font.index)) return;
  char fit[32], position[16];
  snprintf(position,sizeof position,"%u",target);
  snprintf(fit,sizeof fit,"%dx%d",files->preview_w > 0 ? files->preview_w : 800,
           files->preview_h > 0 ? files->preview_h : 480);
  if (pdf && files == readers[0]) snprintf(fit,sizeof fit,"%dx%d",IMAGE_W,IMAGE_H);
  char *args[] = {"agenticos","--files","--ui",pdf ? "pdf-page" : "font-preview",
                  files->preview_path,position,fit,pdf ? files->image.pdf.revision : NULL,NULL};
  if (!run_request(PREVIEW,"/opt/agenticos/agenticos",args)) return;
  if (pdf && files == readers[0]) {
    files->pan_x = 0;
    files->pan_y = files->reader_zoom ? -5000 : 0;
  }
  clear_image();
  files->view = PREVIEW_ITEM;
}

static void step_preview_page(int step) {
  if (!can_step_preview_page(step)) return;
  const struct ImagePreview *image = &files->image;
  unsigned index = image->pdf.count ? image->pdf.number : image->font.index;
  load_preview_page(step < 0 ? index-1 : index+1);
}

static void begin_hex_offset(void) {
  files->hex.editing = true;
  snprintf(files->input,sizeof files->input,"0x%" PRIx64,files->hex.offset);
  input_caret_reset();
  notify(0);
}
static void apply_hex_offset(void) {
  const char *value = files->input;
  bool prefixed = value[0] == '0' && (value[1] == 'x' || value[1] == 'X');
  if (prefixed) value += 2;
  const char *digits = prefixed ? "0123456789abcdefABCDEF" : "0123456789";
  if (!*value || strspn(value,digits) != strlen(value)) {
    notify(T_files_hex_offset_invalid);
    return;
  }
  errno = 0;
  uint64_t offset = strtoull(value,NULL,prefixed ? 16 : 10);
  if (errno == ERANGE || offset > files->hex.total) { notify(T_files_hex_offset_invalid); return; }
  if (start_hex_page(offset,false)) files->hex.editing = false;
}

static bool default_app_result(void) {
  return files->defaults.ready && !strcmp(files->input,files->defaults.queried);
}

static bool default_app_can_reset(void) {
  return files->child <= 0 && default_app_result() && files->defaults.handler != HANDLER_SYSTEM;
}

static bool default_app_can_change(void) {
  return files->child <= 0 && default_app_result() && files->defaults.choices;
}

static void default_app_lookup(bool reset) {
  const char *extension = files->input;
  if (files->child > 0 || (reset && !default_app_can_reset())) return;
  if (!*extension || strlen(extension) >= sizeof files->defaults.queried) {
    notify(T_files_invalid);
    return;
  }
  if (start(reset ? DEFAULT_APP_RESET : DEFAULT_APP_QUERY,"default-app-extension",
            extension,reset ? "system" : "--choices")) {
    strcpy(files->defaults.queried,extension);
    files->defaults.ready = false;
    files->defaults.query_choices = !reset;
    files->defaults.focus = DEFAULT_EXT;
  }
}

static void choose_default_app_for_extension(void) {
  if (!default_app_can_change()) return;
  const char *extension = files->defaults.queried;
  if (*extension == '.') ++extension;
  struct FileChooser *chooser = &files->chooser;
  if (strlen(extension) >= sizeof chooser->extension) return;
  *chooser = (struct FileChooser){
    .return_view=DEFAULT_APPS,.setting_default=true,.by_extension=true,
    .current=files->defaults.handler,.focus=-1,
  };
  strcpy(chooser->extension,extension);
  chooser->choices[chooser->count++] = HANDLER_SYSTEM;
  for (int i = 0; i < HANDLER_SYSTEM; ++i)
    if (files->defaults.choices & (1u<<i)) chooser->choices[chooser->count++] = (enum FileHandler)i;
  focus_current_handler(chooser);
  files->view = OPEN_WITH;
  desktop_discard_input();
  if (keyboard_visible()) keyboard_toggle();
  desktop_invalidate();
}

static void start_open_with(const char *path,const char *label,bool set_default) {
  if (!start(OPEN_HANDLERS,set_default ? "default-app" : "open-handlers",path,NULL)) return;
  files->chooser = (struct FileChooser){.return_view=files->view,.focus=-1,.setting_default=set_default};
  if (label != files->preview_label)
    snprintf(files->preview_label,sizeof files->preview_label,"%s",label);
  files->view = OPEN_WITH;
  desktop_discard_input();
  desktop_invalidate();
}

static void close_open_with(void) {
  if (files->child > 0 && files->request == SAVE_DEFAULT_APP) return;
  if (files->child > 0) {
    files->request_cancelled = true;
    end_stream();
    kill(files->child,SIGTERM);
  }
  files->view = files->chooser.return_view;
  free(files->chooser.path);
  files->chooser = (struct FileChooser){0};
  notify(0);
  if (files->view == DEFAULT_APPS && default_app_result()) default_app_lookup(false);
}

static void default_app_file(const char *path,void *owner) {
  if (files == owner && files->view == DEFAULT_APPS)
    start_open_with(path,tr(T_files_default_app),true);
}

static void default_app_picker(void) {
  if (files->child > 0) return;
  if (keyboard_visible()) keyboard_toggle();
  file_picker_open(WIN_FILES,workspace.home ? workspace.home : ".","*",default_app_file,files);
}

static void default_app_back(void) {
  if (files->child > 0 && files->request == DEFAULT_APP_RESET) return;
  close_tab(active_tab);
  linux_open_panel(WIN_SETTINGS);
}

static struct ControlRect default_app_field(int w) { return (struct ControlRect){18,77,w-88,38}; }
static struct ControlRect default_app_search(int w) { return (struct ControlRect){w-60,78,40,36}; }
static struct ControlRect default_app_choose(int w) { return (struct ControlRect){18,201,w-36,36}; }
static struct ControlRect default_app_reset(int w) { return (struct ControlRect){w-64,129,40,36}; }
static struct ControlRect default_app_change(int w) {
  struct ControlRect change = default_app_reset(w);
  if (default_app_can_reset()) change.x -= CONTROL_QUICK_WIDTH+CONTROL_QUICK_GAP;
  return change;
}

static void default_app_focus(enum DefaultAppFocus focus) {
  if (files->defaults.focus == DEFAULT_EXT && focus != DEFAULT_EXT) desktop_commit_input();
  files->defaults.focus = focus;
  input_caret_reset();
  desktop_invalidate();
}

static void draw_default_apps(int w) {
  bool busy = files->child > 0;
  bool editing = !busy && files->defaults.focus == DEFAULT_EXT && window_focus() == WIN_FILES;
  control_detail_title(12,w-12,tr(T_files_default_app),busy && files->request == DEFAULT_APP_RESET ? 0 : T_back);
  label(18,54,tr(T_files_default_extension),DIM,1,w-18);
  struct ControlRect field = default_app_field(w);
  control_field(field.x,field.y,field.w,field.h,editing);
  input_draw_line(field.x+9,field.y+11,field.x+field.w-8,files->input,".md",editing);
  struct ControlRect search = default_app_search(w);
  if (busy) linux_activity(search.x+10,search.y+8,ACCENT);
  else control_icon_action(search,IC_SEARCH,T_files_default_lookup,false);
  if (busy) {
    unsigned message = files->request == DEFAULT_APP_RESET ? T_files_default_app_saving : T_files_default_lookup_wait;
    row_label(18,129,w-36,36,tr(message),DIM,1,false);
  } else if (default_app_result()) {
    struct ControlRect reset = default_app_reset(w);
    struct ControlRect change = default_app_change(w);
    bool restore = default_app_can_reset(), editable = default_app_can_change();
    const enum FileHandler handler = files->defaults.handler;
    control_card(18,122,w-36,50);
    linux_icon(file_handlers[handler].icon,30,137,20,ACCENT,0);
    int label_right = editable ? change.x-7 : restore ? reset.x-7 : w-21;
    row_label(59,129,label_right-59,36,
              tr(handler == HANDLER_SYSTEM ? T_files_default_inherited : file_handlers[handler].title),INK,1,false);
    if (editable) {
      if (files->defaults.focus == DEFAULT_CHANGE) control_focus_outline(change);
      control_icon_action(change,IC_NEW,T_files_default_change,false);
    }
    if (restore) {
      if (files->defaults.focus == DEFAULT_RESET) control_focus_outline(reset);
      control_icon_action(reset,IC_RESTORE,T_files_default_reset,false);
    }
  } else if (files->notice && files->notice != T_files_default_app_saved) {
    row_label(18,129,w-36,36,tr(files->notice),DIM,1,false);
  }
  if (!busy) {
    struct ControlRect choose = default_app_choose(w);
    if (files->defaults.focus == DEFAULT_CHOOSE)
      rounded(choose.x-2,choose.y-2,choose.w+4,choose.h+4,10,ACCENT);
    control_action(choose.x,choose.y,choose.w,IC_FOLDER,tr(T_files_default_choose),false);
  }
}

static void tap_default_apps(int x,int y,int w) {
  if (control_contains(control_detail_back(12),x,y)) { default_app_back(); return; }
  if (files->child > 0) return;
  if (control_contains(default_app_field(w),x,y)) default_app_focus(DEFAULT_EXT);
  else if (control_contains(default_app_search(w),x,y)) {
    desktop_commit_input();
    default_app_lookup(false);
  } else if (control_contains(default_app_choose(w),x,y)) default_app_picker();
  else if (default_app_can_reset() && control_contains(default_app_reset(w),x,y)) default_app_lookup(true);
  else if (default_app_can_change() && control_contains(default_app_change(w),x,y))
    choose_default_app_for_extension();
}

static bool open_with_enabled(int row) {
  return row >= 0 && row < files->chooser.count && handler_available(files->chooser.choices[row]);
}

static void choose_handler(int row) {
  if (!open_with_enabled(row) || files->child > 0) return;
  const enum FileHandler handler = files->chooser.choices[row];
  if (files->chooser.setting_default) {
    const struct FileChooser *chooser = &files->chooser;
    if (handler != files->chooser.current &&
        start(SAVE_DEFAULT_APP,chooser->by_extension ? "default-app-extension" : "default-app",
              chooser->by_extension ? chooser->extension : chooser->path,file_handlers[handler].id))
      files->chooser.pending = handler;
    return;
  }
  if (handler != HANDLER_PREVIEW) {
    unsigned status = desktop_open_file((unsigned char)file_handlers[handler].code,files->chooser.path);
    if (status) notify(status == 3 ? T_media_engine : T_files_io);
    else {
      start(RECENT_TOUCH,"recent-touch",files->chooser.path,NULL);
      close_open_with();
    }
    return;
  }
  char *path = files->chooser.path;
  files->chooser.path = NULL;
  close_open_with();
  start_preview(path,files->preview_label,'f',true);
  free(path);
}

static struct ControlRect open_with_row(int w,int h,int row) {
  int pitch = files->chooser.setting_default ? (h-117)/FILE_HANDLERS : 40;
  if (pitch > 40) pitch = 40;
  if (pitch < 26) pitch = 26;
  return (struct ControlRect){18,82+row*pitch,w-36,pitch-4};
}

static void draw_open_with(int w,int h) {
  const struct FileChooser *chooser = &files->chooser;
  control_detail_title(12,w-12,tr(chooser->setting_default ? T_files_default_app : T_files_open_with), T_back);
  char scope[NAME*3+128];
  const char *subtitle = files->preview_label;
  if (*chooser->extension) {
    snprintf(scope,sizeof scope,tr(T_files_default_app_scope),chooser->extension);
    subtitle = scope;
  }
  row_label(18,48,w-36,27,subtitle,DIM,1,false);
  if (files->child > 0) {
    linux_activity(21,89,ACCENT);
    unsigned status = files->request == SAVE_DEFAULT_APP ? T_files_default_app_saving : T_files_open_with_loading;
    row_label(49,82,w-67,36,tr(status),INK,1,false);
    return;
  }
  unsigned detail = files->notice;
  if (!detail && !files->chooser.count) detail = T_files_open_with_none;
  for (int row = 0; row < files->chooser.count; ++row) {
    const enum FileHandler handler = files->chooser.choices[row];
    struct ControlRect r = open_with_row(w,h,row);
    bool enabled = open_with_enabled(row);
    control_row(r.x,r.y,r.w,r.h,row == files->chooser.focus && enabled);
    linux_icon(file_handlers[handler].icon,r.x+10,r.y+(r.h-20)/2,20,enabled ? ACCENT : DIM,0);
    if (chooser->setting_default && handler == chooser->current)
      linux_icon(IC_CHECK,r.x+r.w-30,r.y+(r.h-18)/2,18,ACCENT,0);
    row_label(r.x+40,r.y,r.w-72,r.h,tr(file_handlers[handler].title),enabled ? INK : DIM,1,false);
    if (!detail && handler == HANDLER_MEDIA && !enabled) detail = T_media_engine;
  }
  if (detail) row_label(18,files->chooser.count ? h-35 : 82,w-36,32,tr(detail),DIM,1,false);
}

static bool key_open_with(unsigned key) {
  if (key == KEY_ESCAPE || key == KEY_BACKSPACE) close_open_with();
  else if (key == KEY_ENTER || key == KEY_KP_ENTER) choose_handler(files->chooser.focus);
  else if (files->chooser.count && (key == KEY_UP || key == KEY_DOWN || key == KEY_TAB)) {
    const int count = files->chooser.count;
    const int step = key == KEY_UP ? count-1 : 1;
    int row = files->chooser.focus < 0 ? (key == KEY_UP ? 0 : count-1) : files->chooser.focus;
    for (int i = 0; i < count; ++i) {
      row = (row+step)%count;
      if (!open_with_enabled(row)) continue;
      files->chooser.focus = row;
      desktop_invalidate();
      break;
    }
  }
  return true;
}

static void search_form(const char *path, const char *folder) {
  bool editing = files->view == SEARCH_RESULTS;
  if (!editing) {
    char *scope = path ? strdup(path) : NULL;
    if (path && !scope) { notify(T_files_io); return; }
    free(files->search_path);
    files->search_path = scope;
    if (folder) snprintf(files->search_folder,sizeof files->search_folder,"%s",folder);
    files->search_from_trash = files->view == TRASH;
    files->search_return_top = files->start+(size_t)files->top;
    remember_position();
  }
  files->search_edit_results = editing;
  if (!editing) {
    files->date_field=DATE_MODIFIED;
    files->allocated_sizes=files->exclude_tags=false;
    files->date_preset_index=files->type_preset_index=files->tag_preset_index=0;
    files->preset_page=PRESET_DATE;
  }
  files->search_mode = editing ? files->result_mode : SEARCH_NAMES;
  files->search_options = editing && files->result_mode == SEARCH_TEXT ? files->result_options : 0;
  files->search_filter_focused = false;
  if (!editing || files->result_mode != SEARCH_TEXT || !files->search_filter) {
    free(files->search_filter_input);
    files->search_filter_input = NULL;
  } else {
    if (!files->search_filter_input) files->search_filter_input = calloc(PATH_MAX,1);
    if (!files->search_filter_input) { notify(T_files_io); return; }
    snprintf(files->search_filter_input,PATH_MAX,"%s",files->search_filter);
  }
  snprintf(files->input,sizeof files->input,"%s",editing && !files->tag_search_results ? files->search_query : "");
  files->view = SEARCH_FORM;
  if (files == tabs[active_tab]) desktop_discard_input();
  notify(0);
}

static void show_matches(bool recent) {
  clear_matches();
  files->top = 0;
  files->selection = -1;
  files->view = SEARCH_RESULTS;
  files->recent_results = recent;
  files->search_sort = (struct FileOrder){SORT_COLUMNS,false};
  files->tag_search_results = files->search_timed_out = false;
  files->search_stopped = files->search_done = files->search_limited = files->search_partial = false;
  files->after_search = SEARCH_STAY;
  scroll_bar_show(&files->main_scroll,hal.millis());
}

static void open_tag_editor(const char *path, const char *title) {
  if (!start(TAG_READ,"tags",path,NULL)) return;
  files->batch_tags.active = false;
  snprintf(files->selected_path,sizeof files->selected_path,"%s",path);
  snprintf(files->preview_label,sizeof files->preview_label,"%s",title);
  files->tag_token[0] = 0;
  files->tag_mask = 0;
  files->tag_focus = -1;
  files->tag_return = files->view;
  files->view = TAG_EDITOR;
  desktop_discard_input();
  notify(0);
}

static bool request_batch_tags(int color) {
  bool updating = color >= 0;
  char *args[SELECTION_LIMIT+9] = {"agenticos","--files","--ui",
    updating ? "tag-batch" : "tags-batch",files->dir};
  int arg = 5;
  if (updating) {
    args[arg++] = files->batch_tags.removing ? "remove" : "add";
    args[arg++] = (char *)tag_colors[color].key;
    args[arg++] = files->batch_tags.token;
  }
  for (int i = 0; i < files->picked.count; ++i) args[arg++] = files->picked.names[i];
  args[arg] = NULL;
  return run_request(updating ? TAG_BATCH_CHANGE : TAG_BATCH_READ,"/opt/agenticos/agenticos",args);
}

static void open_batch_tags(void) {
  if (!request_batch_tags(-1)) return;
  files->batch_tags = (struct BatchTags){.active=true};
  files->tag_focus = -1;
  files->tag_return = BROWSER;
  files->view = TAG_EDITOR;
  desktop_discard_input();
}

static void choose_tag(int color) {
  if (files->child > 0) return;
  if (files->view == TAG_EDITOR) {
    if (files->batch_tags.active) {
      struct BatchTags *tags = &files->batch_tags;
      if (color >= TAG_COUNT) {
        tags->removing = color == TAG_COUNT+1;
        desktop_invalidate();
      } else if (*tags->token && request_batch_tags(color)) {
        tags->reported = false;
      }
      return;
    }
    if (!*files->tag_token) return;
    char *args[] = {"agenticos","--files","--ui","tag-change",files->selected_path,
      (char *)tag_colors[color].key,files->tag_mask & (1u<<color) ? "remove" : "add",
      files->tag_token,NULL};
    run_request(TAG_CHANGE,"/opt/agenticos/agenticos",args);
    return;
  }
  const char *scope = files->search_path ? files->search_path : files->dir;
  if (*scope && start_visible(SEARCH_FILES,"search-tag",scope,tag_colors[color].key)) {
    files->result_mode = SEARCH_NAMES;
    files->saved_search_name[0] = 0;
    files->saved_search_wait = false;
    snprintf(files->search_query,sizeof files->search_query,"%s · %s",
             tr(T_files_tags),tr(tag_colors[color].title));
    show_matches(false);
    files->tag_search_results = true;
  }
}

static void close_tags(void) {
  if (files->child > 0) return;
  files->view = files->view == TAG_EDITOR ? files->tag_return : SEARCH_FORM;
  files->batch_tags.active = false;
  notify(0);
}

static void open_saved_searches(void) {
  if (files->view != SEARCH_FORM || files->child > 0) return;
  struct SavedSearchList *list = calloc(1,sizeof *list);
  if (!list) { notify(T_files_io); return; }
  if (!start(SAVED_SEARCH_LIST,"saved-search-list",NULL,NULL)) { free(list); return; }
  list->selected = -1;
  files->saved_searches = list;
  files->view = SAVED_SEARCHES;
  desktop_discard_input();
  desktop_invalidate();
}

static void close_saved_searches(void) {
  if (files->child > 0) return;
  free(files->saved_searches);
  files->saved_searches = NULL;
  files->view = SEARCH_FORM;
  input_caret_reset();
  notify(0);
}

static void run_saved_search(const char *name) {
  if (!*name || !start(SEARCH_FILES,"saved-search-run",name,NULL)) return;
  memmove(files->saved_search_name,name,strlen(name)+1);
  free(files->saved_searches);
  files->saved_searches = NULL;
  free(files->search_path);
  files->search_path = NULL;
  files->search_query[0] = 0;
  files->saved_search_wait = true;
  files->result_mode = SEARCH_NAMES;
  show_matches(false);
}

static void save_search_form(void) {
  if (files->child > 0 || files->recent_results || files->tag_search_results || !*files->search_query) return;
  files->input[0] = 0;
  files->view = SAVE_SEARCH_FORM;
  desktop_discard_input();
  input_caret_reset();
  notify(0);
}

static void save_search(const char *name) {
  if (!*name || strlen(name) >= SAVED_SEARCH_NAME) { notify(T_files_invalid); return; }
  const char *mode = files->result_mode == SEARCH_TEXT ? text_search_keys[files->result_options] :
                       search_modes[files->result_mode].key;
  char *args[] = {"agenticos","--files","--ui","saved-search-add",(char *)name,
    (char *)mode,files->search_path ? files->search_path : files->dir,
    files->search_query,files->search_show_hidden ? "all" : "visible",
    files->result_mode == SEARCH_TEXT && files->search_filter ? "--filter" : NULL,
    files->search_filter,NULL};
  run_request(SAVED_SEARCH_ADD,"/opt/agenticos/agenticos",args);
}

static void toggle_search_option(unsigned option) {
  if (option == TEXT_MATCH_WORD) files->search_options &= ~TEXT_MATCH_REGEX;
  if (option == TEXT_MATCH_REGEX) files->search_options &= ~TEXT_MATCH_WORD;
  files->search_options ^= option;
  notify(0);
}

bool files_search_shortcut(unsigned key,bool down) {
  if (!files) return false;
  if (key >= KEY_1 && key <= KEY_4 && can_select_filter()) {
    if (down) apply_selection_filter((enum FilterSelection)(key-KEY_1));
    return true;
  }
  if (files->view == SEARCH_FORM && files->search_mode == SEARCH_TEXT && (key == KEY_I || key == KEY_R || key == KEY_B)) {
    if (down) {
      toggle_search_option(key == KEY_I ? TEXT_MATCH_CASE : key == KEY_R ? TEXT_MATCH_REGEX : TEXT_MATCH_WORD);
    }
    return true;
  }
  if (key == KEY_O && files->view == SEARCH_FORM) {
    if (down) open_saved_searches();
    return true;
  }
  if (key == KEY_S && files->view == SEARCH_RESULTS && !files->recent_results) {
    if (down) save_search_form();
    return true;
  }
  return false;
}

void files_recent(void) {
  if (!files || files->confirmation || files->child > 0 || !*files->dir) return;
  bool refreshing = files->view == SEARCH_RESULTS && files->recent_results;
  if (!refreshing && files->view != BROWSER) return;
  files->recent_revision = workspace.recent_revision;
  if (!start_visible(SEARCH_FILES,"recent",NULL,NULL)) return;
  if (!refreshing) {
    files->search_return_top = files->start+(size_t)files->top;
    files->search_from_trash = false;
  }
  free(files->search_path);
  files->search_path = NULL;
  files->search_query[0] = 0;
  files->saved_search_name[0] = 0;
  files->saved_search_wait = false;
  files->result_mode = SEARCH_NAMES;
  show_matches(true);
}

static void search_action(enum SearchAction action) {
  if (files->child > 0 && files->request == SEARCH_FILES) {
    files->after_search = action;
    files->search_stopped = true;
    end_stream();
    kill(files->child,SIGTERM);
    desktop_invalidate();
    return;
  }
  if (files->child > 0 || action == SEARCH_STAY) return;
  if (action == SEARCH_INFO) {
    open_properties(files->selected_path,files->preview_label,false);
    return;
  }
  if (action == SEARCH_OPEN_WITH) {
    start_open_with(files->selected_path,files->preview_label,false);
    return;
  }
  if (action == SEARCH_EDIT || action == SEARCH_EDIT_CONTENT) {
    search_form(NULL,NULL);
    if (action == SEARCH_EDIT_CONTENT) files->search_mode = SEARCH_TEXT;
    return;
  }
  if (action == SEARCH_LOCATE) {
    if (revealable_path(files->selected_path)) start_reveal(files->selected_path);
    return;
  }
  if (action == SEARCH_LINK_TARGET) {
    start(RESOLVE_LINK_TARGET,"resolve-link",files->selected_path,NULL);
    return;
  }
  if (action == SEARCH_BACK || files->search_kind == 'd') {
    if (action != SEARCH_BACK) list(files->selected_path,0);
    else if (files->search_from_trash) trash_page(files->search_return_top);
    else list(files->dir,files->search_return_top);
    if (files->view == BROWSER || files->view == TRASH) clear_matches();
  } else {
    start_preview(files->selected_path, files->preview_label, files->search_kind, action == SEARCH_PEEK);
  }
}

void files_find(void) {
  if (files_in_trash()) {
    if (files->confirmation || files->child > 0) return;
    snprintf(files->input,sizeof files->input,"%s",files->trash_query);
    files->view = TRASH_SEARCH_FORM;
    desktop_discard_input();
    notify(0);
    return;
  }
  if (files && *files->dir && (files->view == BROWSER || files->view == SEARCH_RESULTS))
    search_action(SEARCH_EDIT);
}

void files_find_content(void) {
  if (files && *files->dir && (files->view == BROWSER || files->view == SEARCH_RESULTS))
    search_action(SEARCH_EDIT_CONTENT);
}

static void open_match(enum SearchAction action) {
  if (files->selection < 0 || files->selection >= files->match_count) return;
  const struct Found *item = &files->matches[files->selection];
  if (action == SEARCH_PEEK && !previewable(item->kind)) return;
  snprintf(files->selected_path,sizeof files->selected_path,"%s",item->path);
  snprintf(files->preview_label,sizeof files->preview_label,"%s",item->name);
  files->search_kind = item->kind;
  search_action(action);
}

void files_show_info(void) {
  if (!files_can_transfer(FILE_INFO)) return;
  if (files->view == SEARCH_RESULTS) {
    open_match(SEARCH_INFO);
    return;
  }
  if (files->picked.count > 1) { open_selection_info(); return; }
  const struct Entry *entry = &files->entries[files->selection];
  if (files->view == TRASH) {
    open_properties(entry->name,entry->label,true);
  } else {
    char path[PATH_MAX];
    if (make_path(entry->name,path,sizeof path)) open_properties(path,entry->label,false);
  }
}

static void back_from_preview(void) {
  if (files->child > 0) {
    end_stream();
    kill(files->child, SIGTERM);
    files->request_cancelled = true;
  }
  if (files->hex.editing) desktop_discard_input();
  clear_preview();
  files->view = files->search_preview ? SEARCH_RESULTS : BROWSER;
  files->last_pick = 0;
  notify(0);
}

static void open_parent(const char *path) {
  if (path[0] != '/' || !path[1]) return;
  const char *slash = strrchr(path,'/');
  char directory[PATH_MAX];
  snprintf(directory,sizeof directory,"%.*s",slash == path ? 1 : (int)(slash-path),path);
  list(directory,0);
}

struct PathEnd { size_t raw, text; };

static struct PathEnd current_path_end(void) {
  return (struct PathEnd){strlen(files->dir),strlen(files->path_label)};
}

static size_t parent_end(const char *path, size_t end) {
  while (end > 1 && path[end-1] != '/') --end;
  return end > 1 ? end-1 : 1;
}

static struct PathEnd parent_path_end(struct PathEnd end) {
  return (struct PathEnd){parent_end(files->dir,end.raw),parent_end(files->path_label,end.text)};
}

static void path_segment_name(struct PathEnd end, char name[NAME*3], bool compact) {
  if (end.raw == 1) {
    snprintf(name,NAME*3,"%s",compact ? "/" : tr(T_files_root));
    return;
  }
  size_t start = end.text;
  while (start && files->path_label[start-1] != '/') --start;
  snprintf(name,NAME*3,"%.*s",(int)(end.text-start),files->path_label+start);
}

static bool path_ready(void) {
  return files->dir[0] == '/' && files->path_label[0] == '/';
}

static void open_path_levels(void) {
  if (!path_ready() || files->child > 0) return;
  files->scroll_target = SCROLL_NONE;
  files->main_scroll.dragging = false;
  files->levels = (struct PathLevels){.count=1};
  if (files->dir[1]) {
    files->levels.count = 2;
    for (const char *p = files->dir+1; *p; ++p) if (*p == '/') ++files->levels.count;
    files->levels.selected = 1;
  }
  files->view = PATH_LEVELS;
  notify(0);
}

static void open_path_prefix(struct PathEnd end) {
  files->view = BROWSER;
  if (files->dir[end.raw] == '\0') { desktop_invalidate(); return; }
  char target[PATH_MAX];
  memcpy(target,files->dir,end.raw);
  target[end.raw] = '\0';
  list(target,0);
}

static struct PathEnd path_level(size_t index) {
  struct PathEnd end = current_path_end();
  for (size_t i = 0; i < index; ++i) end = parent_path_end(end);
  return end;
}

bool files_navigation_key(unsigned key, bool down, bool alt, bool command) {
  if (alt && key == KEY_HOME && files && !files->confirmation &&
      (files->view == BROWSER || files->view == TRASH)) {
    if (down && files->child <= 0) list(".",0);
    return true;
  }
  if (!files || files->confirmation || files->view != BROWSER) return false;
  if (alt && key == KEY_DOWN) {
    if (down) open_path_levels();
    return true;
  }
  if ((alt || command) && key == KEY_UP) {
    if (down && files->child <= 0) open_parent(files->dir);
    return true;
  }
  bool back = (alt && key == KEY_LEFT) || (command && key == KEY_LEFTBRACE);
  bool forward = (alt && key == KEY_RIGHT) || (command && key == KEY_RIGHTBRACE);
  if (down && (back || forward)) visit_history(back ? -1 : 1);
  return back || forward;
}

static void open_entry_at(int index, bool preview_only) {
  if (index < 0 || index >= files->count || files->child > 0) return;
  const struct Entry *entry = &files->entries[index];
  if (preview_only && !previewable(entry->kind)) return;
  char path[PATH_MAX];
  if (!make_path(entry->name, path, sizeof path)) return;
  if (entry->kind == 'd') list(path, 0);
  else if (previewable(entry->kind)) {
    if (start_preview(path, entry->label, entry->kind, preview_only)) pick_row(index,false);
  }
  else notify(T_files_unsupported);
}

static int preview_neighbor(int step) {
  bool search = files->search_preview;
  int count = search ? files->match_count : files->count;
  for (int index = files->selection + step; index >= 0 && index < count; index += step) {
    if (previewable(search ? files->matches[index].kind : files->entries[index].kind)) return index;
  }
  return -1;
}

static bool preview_has_page(int step) {
  return !files->search_preview && (step < 0 ? files->start > 0 : files->start + PAGE < files->total);
}

static void step_preview(int step) {
  if (files->child > 0 || files->selection < 0) return;
  int index = preview_neighbor(step);
  if (index >= 0) {
    if (files->search_preview) {
      const struct Found *item = &files->matches[index];
      if (start_preview(item->path, item->name, item->kind, true)) select_row(index);
    } else {
      open_entry_at(index, true);
    }
  } else if (preview_has_page(step)) {
    const struct Entry *entry = &files->entries[files->selection];
    char anchor[64];
    snprintf(anchor,sizeof anchor,"%c\t%llu\t%s",entry->kind,entry->size,entry->modified);
    start_ordered(ADJACENT_PAGE,step < 0 ? "preview-previous" : "preview-next",
                  files->dir,entry->name,anchor,listing_options(files->order));
  }
}

static int label_button_width(const char *caption, int minimum) {
  int width = text_width(caption)+42;
  return width > minimum ? width : minimum;
}

enum { PREVIEW_NAV_WIDTH = 40 };
static int preview_button_x(int w, int step) {
  return w - 12 - PREVIEW_NAV_WIDTH - (step < 0 ? PREVIEW_NAV_WIDTH + 6 : 0);
}

static struct ControlRect table_mode_button(int w) {
  return (struct ControlRect){preview_button_x(w,-1)-46,8,40,36};
}

static void start_batch(enum Request request,const char *directory,const char *target,const struct Picked *items);

static void begin_form(enum View view) {
  if (files->child > 0 || (!*files->dir && view != LOCATION_FORM)) return;
  files->input[0] = 0;
  if (view == RENAME) {
    if (!one_selected()) return;
    const struct Entry *entry = &files->entries[files->selection];
    if (!make_path(entry->name, files->selected_path, sizeof files->selected_path)) return;
    snprintf(files->input, sizeof files->input, "%s", entry->label);
  } else if (view == NEW_FOLDER || view == NEW_FILE || view == GROUP_FOLDER) {
    snprintf(files->selected_path,sizeof files->selected_path,"%s",files->dir);
  }
  files->form_return = files->view;
  files->view = view;
  desktop_discard_input();
  notify(0);
}

static void start_rename_batch(bool apply) {
  struct RenameDraft *draft = files->rename_draft;
  if (apply && (!draft->ready || draft->blocked || !draft->changes)) return;
  if (files->child > 0) return;
  char *text = draft->mode == RENAME_DATE ? draft->separator :
               draft->mode == RENAME_EXTENSION ? draft->extension : draft->input[0];
  if (!apply && draft->mode == RENAME_EXTENSION && *text) {
    const char *ext = text + (*text == '.');
    if (!*ext || strpbrk(ext,". \t\r\n")) {
      notify(T_files_invalid);
      return;
    }
  }
  if (!apply && ((!*text && draft->mode != RENAME_NUMBER && draft->mode != RENAME_EXTENSION && draft->mode != RENAME_DATE) ||
      strlen(text) >= NAME || strchr(text,'/') ||
      (draft->mode == RENAME_REPLACE && (strlen(draft->input[1]) >= NAME || strchr(draft->input[1],'/'))))) {
    notify(T_files_invalid);
    return;
  }
  if (!apply && draft->mode == RENAME_NUMBER) {
    if (strlen(draft->separator) >= NAME || strchr(draft->separator,'/')) {
      notify(T_files_invalid);
      return;
    }
    size_t digits = strspn(draft->number_start,"0123456789");
    if (!digits || digits > 10 || draft->number_start[digits]) {
      notify(T_files_rename_number_invalid);
      return;
    }
  }
  static const char *rules[] = {"prefix","suffix","replace","number","extension","strip_prefix","strip_suffix","date"};
  bool custom = draft->mode == RENAME_NUMBER && strcmp(draft->separator,"-");
  char *args[SELECTION_LIMIT+12] = {"agenticos","--files","--ui",apply ? "rename-apply" : "rename-preview",files->dir};
  int count = 5;
  if (apply) args[count++] = draft->token;
  args[count++] = custom ? "number-with" : (char *)rules[draft->mode];
  if (draft->mode == RENAME_DATE) {
    args[count++] = draft->date_created ? "created" : "modified";
    args[count++] = (char *)rename_formats[draft->date_format];
    args[count++] = draft->date_before ? "before" : "after";
  }
  args[count++] = text;
  if (draft->mode == RENAME_REPLACE) args[count++] = draft->input[1];
  if (draft->mode == RENAME_NUMBER) {
    args[count++] = draft->number_start;
    args[count++] = draft->number_before ? "before" : "after";
    if (custom) args[count++] = draft->separator;
  }
  memcpy(args+count,files->picked.names,(size_t)files->picked.count*sizeof *args);
  args[count+files->picked.count] = NULL;
  char *source = apply ? strdup(files->dir) : NULL;
  if (apply && !source) { notify(T_files_io); return; }
  if (!run_request(apply ? BATCH_RENAME : RENAME_PLAN,"/opt/agenticos/agenticos",args)) {
    free(source);
    return;
  }
  if (apply) {
    files->batch_source = source;
    files->batch_count = files->picked.count;
    files->rename_skipped = draft->expected-draft->changes;
    files->batch_selection = true;
    files->batch_report = false;
  } else {
    clear_rename_preview(draft);
    files->view = RENAME_RESULTS;
    scroll_bar_show(&files->main_scroll,hal.millis());
  }
}

static void begin_batch_rename(void) {
  files->rename_draft = calloc(1,sizeof *files->rename_draft);
  if (!files->rename_draft) { notify(T_files_io); return; }
  files->rename_draft->date_before = true;
  strcpy(files->rename_draft->separator,"-");
  snprintf(files->rename_draft->number_start,sizeof files->rename_draft->number_start,"001");
  remember_position();
  files->view = RENAME_FORM;
  desktop_discard_input();
  notify(0);
}

static void back_from_rename(void) {
  if (files->child > 0) {
    if (files->request == BATCH_RENAME) return;
    end_stream();
    kill(files->child,SIGTERM);
    files->request_cancelled = true;
  }
  if (files->view == RENAME_RESULTS) {
    clear_rename_preview(files->rename_draft);
    files->view = RENAME_FORM;
  } else {
    free_rename();
    files->view = BROWSER;
  }
  desktop_discard_input();
  notify(0);
}

static char *rename_editor(struct RenameDraft *draft,int field) {
  if (draft->mode == RENAME_DATE) return field == 0 ? draft->separator : NULL;
  if (field == 0) return draft->mode == RENAME_EXTENSION ? draft->extension : draft->input[0];
  if (draft->mode == RENAME_NUMBER) {
    if (field == RENAME_SEPARATOR) return draft->separator;
    if (field == RENAME_START) return draft->number_start;
  } else if (field == 1) return draft->input[1];
  return NULL;
}

char *files_editor(void) {
  if (files && files->view == DEFAULT_APPS && files->child <= 0 && files->defaults.focus == DEFAULT_EXT)
    return files->input;
  if (files && checksum_ready() && files->info->checksum_focus) return files->input;
  if (files && files->view == HEX_PREVIEW && files->hex.editing && files->child <= 0)
    return files->input;
  if (files && files->child <= 0 && files->view == RENAME_FORM)
    return rename_editor(files->rename_draft,files->rename_draft->focus);
  if (files && files->child <= 0 && files->view == SEARCH_FORM &&
      files->search_mode == SEARCH_TEXT && files->search_filter_focused)
    return files->search_filter_input;
  return files && files->child <= 0 && (files->view == NEW_FOLDER || files->view == NEW_FILE ||
                                 files->view == GROUP_FOLDER || files->view == RENAME ||
                                 files->view == SEARCH_FORM || files->view == TRASH_SEARCH_FORM || files->view == SAVE_SEARCH_FORM ||
                                 files->view == LOCATION_FORM || files->view == PREFIX_FORM) ? files->input : NULL;
}

static int rename_field_count(void) {
  enum RenameMode mode = files->rename_draft->mode;
  return mode == RENAME_NUMBER ? 3 : mode == RENAME_REPLACE ? 2 : 1;
}

static int rename_columns(int w) {
  return w < 760 ? (RENAME_MODES+1)/2 : RENAME_MODES;
}

static struct ControlRect rename_field(int w,int field) {
  int top = rename_columns(w) < RENAME_MODES ? 141 : 105;
  if (files->rename_draft->mode == RENAME_DATE) {
    int third = (w-44)/3;
    return (struct ControlRect){w-18-third,top+60,third,36};
  }
  if (files->rename_draft->mode == RENAME_NUMBER) {
    int third = (w-44)/3;
    if (field == RENAME_START) return (struct ControlRect){w-18-third,top,third,36};
    if (field == RENAME_SEPARATOR) return (struct ControlRect){w-18-third,top+60,third,36};
    return (struct ControlRect){18,top,w-48-third,36};
  }
  return (struct ControlRect){18,top+field*60,w-36,36};
}

static struct ControlRect rename_position(int w,bool before) {
  struct ControlRect field = rename_field(w,RENAME_SEPARATOR);
  int half = (field.x-18-12-6)/2;
  return (struct ControlRect){18+(before ? 0 : half+6),field.y,half,field.h};
}

// 上列依選項數分配寬度，下列沿用連續編號的前後位置與分隔符號。
static struct ControlRect rename_date_option(int w,int group,int index) {
  int start = group == RENAME_DATE_SOURCE ? 0 : 2;
  int step = (w-30)/(2+DATE_FORMATS);
  return (struct ControlRect){18+(start+index)*step,rename_field(w,0).y-60,step-6,36};
}

static bool *rename_before(struct RenameDraft *draft) {
  return draft->mode == RENAME_DATE ? &draft->date_before : &draft->number_before;
}

static void focus_rename_field(int field) {
  if (files->rename_draft->focus != field) desktop_commit_input();
  files->rename_draft->focus = field;
  input_caret_reset();
  desktop_invalidate();
}

static struct ControlRect search_filter_field(int w) {
  return (struct ControlRect){262,207,w-280,36};
}

static void focus_search_field(enum FileSearchMode mode,bool filter) {
  if (filter && !files->search_filter_input) {
    files->search_filter_input = calloc(PATH_MAX,1);
    if (!files->search_filter_input) { notify(T_files_io); return; }
  }
  if (files->search_filter_focused != filter || files->search_mode != mode) desktop_commit_input();
  files->search_mode = mode;
  files->search_filter_focused = filter;
  input_caret_reset();
  desktop_invalidate();
}

bool files_focus_input(int x,int y,int w) {
  if (files && files->view == DEFAULT_APPS && files->child <= 0 &&
      control_contains(default_app_field(w),x,y-FILES_TAB_STRIP)) {
    default_app_focus(DEFAULT_EXT);
    return true;
  }
  if (files && checksum_ready() && control_contains(checksum_field(w),x,y-FILES_TAB_STRIP)) {
    files->info->checksum_focus = true;
    input_caret_reset();
    return true;
  }
  if (files && files->child <= 0 && files->view == RENAME_FORM) {
    int fields = rename_field_count();
    for (int field = 0; field < fields; ++field)
      if (control_contains(rename_field(w,field),x,y-FILES_TAB_STRIP)) {
        focus_rename_field(field);
        return true;
      }
    return false;
  }
  if (!files_editor()) return false;
  y -= FILES_TAB_STRIP;
  if (files->view == HEX_PREVIEW) return control_contains((struct ControlRect){18,65,w-150,36},x,y);
  bool main = control_contains((struct ControlRect){18,64,w-36,38},x,y);
  if (files->view == SEARCH_FORM && files->search_mode == SEARCH_TEXT) {
    bool filter = control_contains(search_filter_field(w),x,y);
    if (main || filter) focus_search_field(SEARCH_TEXT,filter);
    return main || (filter && files->search_filter_focused);
  }
  return main;
}

bool files_editor_tab(bool down,bool reverse) {
  if (files && files->view == DEFAULT_APPS) {
    if (down && files->child <= 0) {
      int step = reverse ? DEFAULT_FOCUS_COUNT-1 : 1;
      enum DefaultAppFocus focus = files->defaults.focus;
      do {
        focus = (enum DefaultAppFocus)((focus+step)%DEFAULT_FOCUS_COUNT);
      } while ((focus == DEFAULT_CHANGE && !default_app_can_change()) ||
               (focus == DEFAULT_RESET && !default_app_can_reset()));
      default_app_focus(focus);
    }
    return true;
  }
  if (files && checksum_ready()) {
    if (down) {
      files->info->checksum_focus = !files->info->checksum_focus;
      input_caret_reset();
      desktop_invalidate();
    }
    return true;
  }
  if (files && files->view == SEARCH_FORM && files_editor()) {
    if (down) {
      int position = files->search_mode == SEARCH_NAMES ? 0 :
           files->search_mode == SEARCH_CRITERIA ? 3 : files->search_filter_focused ? 2 : 1;
      position = (position+(reverse ? 3 : 1))%4;
      focus_search_field(position == 0 ? SEARCH_NAMES : position == 3 ? SEARCH_CRITERIA : SEARCH_TEXT,position == 2);
    }
    return true;
  }
  if (!files || files->child > 0 || files->view != RENAME_FORM) return false;
  enum RenameMode mode = files->rename_draft->mode;
  if (mode != RENAME_DATE && rename_field_count() == 1) return false;
  static const int date[] = {RENAME_DATE_SOURCE, RENAME_DATE_FORMAT, RENAME_FOCUS_POSITION, 0};
  static const int number[] = {0, RENAME_START, RENAME_FOCUS_POSITION, RENAME_SEPARATOR};
  const int *order = mode == RENAME_DATE ? date : number;
  int controls = mode == RENAME_REPLACE ? 2 : 4;
  if (down) {
    for (int i=0; i<controls; ++i) if (files->rename_draft->focus == order[i]) {
      focus_rename_field(order[(i+(reverse ? controls-1 : 1))%controls]);
      break;
    }
  }
  return true;
}

void files_location_open(void) {
  if (!files || (files->view != BROWSER && files->view != PATH_LEVELS) || files->child > 0) return;
  files->view = BROWSER;
  remember_position();
  begin_form(LOCATION_FORM);
}

static bool can_locate_prefix(void) {
  return files && files->view==BROWSER && !files->selection_mode && !files->confirmation &&
      files->child<=0 && *files->dir;
}

bool files_prefix_open(void) {
  if (files && files->view==PREFIX_FORM) return true;
  if (!can_locate_prefix()) return false;
  workspace.sidebar.kind = SIDEBAR_NONE;
  begin_form(PREFIX_FORM);
  return true;
}

void files_accept(void) {
  if (files && files->view == RENAME_FORM && files->child <= 0) {
    if (!desktop_commit_input()) start_rename_batch(false);
    return;
  }
  char *name = files_editor();
  if (!name || desktop_commit_input()) return;
  if (files->view == DEFAULT_APPS) { default_app_lookup(false); return; }
  if (files->view == HEX_PREVIEW) { apply_hex_offset(); return; }
  if (checksum_ready()) {
    files->info->checksum_focus = false;
    desktop_invalidate();
    return;
  }
  if (files->view == SAVE_SEARCH_FORM) { save_search(name); return; }
  if (files->view == TRASH_SEARCH_FORM) {
    if (strlen(name) >= sizeof files->trash_query || strpbrk(name,"\r\n\t")) { notify(T_files_invalid); return; }
    trash_page(0);
    return;
  }
  if (files->view == PREFIX_FORM) {
    if (!*name || strlen(name)>=NAME || strpbrk(name,"/\r\n\t")) {
      notify(T_files_prefix_invalid);
      return;
    }
    struct ListingOptions view = listing_options(files->order);
    if (start_ordered(PREFIX_ITEM,"prefix-entry",files->dir,name,NULL,view))
      files->list_options = view;
    return;
  }
  if (files->view == LOCATION_FORM) {
    char path[PATH_MAX];
    if (!*name) { notify(T_files_invalid); return; }
    if (!strncasecmp(name,"smb://",6) || !strncasecmp(name,"nfs://",6) || !strncmp(name,"\\\\",2)) {
      char *args[] = {"agenticos-monitor","network-location",name,"--ui",NULL};
      run_request(NETWORK_LOCATION,MONITOR_CLI_PATH,args);
    } else if (*name == '/') list(name,0);
    else if (workspace.home && !strcmp(name,"~")) list(workspace.home,0);
    else {
      bool home = workspace.home && !strncmp(name,"~/",2);
      const char *base = home ? workspace.home : files->dir;
      if (!*base) notify(T_files_invalid);
      else if (path_in(base,home ? name+2 : name,path,sizeof path)) list(path,0);
    }
    return;
  }
  if (files->view == SEARCH_FORM) {
    name = files->input;
    if (!*name) { notify(T_files_invalid); return; }
    const char *op = search_modes[files->search_mode].operation;
    const char *scope = files->search_path ? files->search_path : files->dir;
    char *filter = NULL;
    if (files->search_mode == SEARCH_TEXT && files->search_filter_input && *files->search_filter_input) {
      if (strlen(files->search_filter_input) > 1024) { notify(T_files_search_criteria_invalid); return; }
      filter = strdup(files->search_filter_input);
      if (!filter) { notify(T_files_io); return; }
    }
    bool started = files->search_mode == SEARCH_TEXT ?
      start_text_query(SEARCH_FILES,op,scope,name,files->search_options,filter) :
      start_visible(SEARCH_FILES,op,scope,name);
    if (started) {
      free(files->search_filter);
      files->search_filter = filter;
      files->result_mode = files->search_mode;
      files->result_options = files->search_mode == SEARCH_TEXT ? files->search_options : 0;
      files->search_show_hidden = workspace.listing_api < LISTING_VISIBILITY || files->show_hidden;
      files->saved_search_name[0] = 0;
      files->saved_search_wait = false;
      snprintf(files->search_query,sizeof files->search_query,"%s",name);
      show_matches(false);
    } else free(filter);
    return;
  }
  if (!*name || strlen(name) >= NAME || strchr(name, '/') || !strcmp(name, ".") || !strcmp(name, "..")) {
    notify(T_files_invalid);
    return;
  }
  if (files->view == RENAME) {
    start(CHANGE, "rename", files->selected_path, name);
  } else if (files->view == GROUP_FOLDER) {
    char *selected = one_selected() && files->selection < files->count ? files->entries[files->selection].name : NULL;
    const struct Picked single = {.names=&selected,.count=1};
    if (files->picked.count || selected)
      start_batch(BATCH_GROUP,files->selected_path,name,files->picked.count ? &files->picked : &single);
  } else {
    char path[PATH_MAX];
    if (path_in(files->selected_path,name,path,sizeof path)) {
      if (files->view == NEW_FILE) start(CREATE_FILE,"create-file",path,NULL);
      else start(CHANGE,"mkdir",path,NULL);
    }
  }
}

static bool hit(int x, int y, int l, int t, int w, int h) {
  return x >= l && x < l + w && y >= t && y < t + h;
}

static struct ControlRect search_mode_button(int w,enum FileSearchMode mode) {
  int available = w-36-8*(SEARCH_MODES-1);
  int start = mode*available/SEARCH_MODES, end = (mode+1)*available/SEARCH_MODES;
  return (struct ControlRect){18+8*mode+start,160,end-start,36};
}

struct SearchPreset { const char *filter; unsigned title, compact; };
static const struct { const char *key; unsigned title; } date_fields[DATE_FIELD_COUNT] = {
  [DATE_MODIFIED]={"modified:",T_files_info_modified},
  [DATE_ACCESSED]={"accessed:",T_files_info_accessed},
  [DATE_CREATED]={"created:",T_files_info_created}
};
#define DATE_PRESET(period,title,compact) {{"modified:" period,"accessed:" period,"created:" period},"deleted:" period,title,compact}
static const struct { const char *filters[DATE_FIELD_COUNT], *deleted; unsigned title, compact; } search_dates[] = {
  DATE_PRESET("today",T_widget_today,T_widget_today),DATE_PRESET("yesterday",T_clock_yesterday,T_files_short_yesterday),
  DATE_PRESET("last7d",T_files_last_seven_days,T_files_short_week),DATE_PRESET("last30d",T_files_last_thirty_days,T_files_short_month),
  DATE_PRESET("thisweek",T_files_this_week,T_files_this_week_short),DATE_PRESET("lastweek",T_files_last_week,T_files_last_week_short),
  DATE_PRESET("thismonth",T_files_this_month,T_files_this_month_short),DATE_PRESET("lastmonth",T_files_last_month,T_files_last_month_short),
  DATE_PRESET("thisquarter",T_files_this_quarter,T_files_this_quarter_short),DATE_PRESET("lastquarter",T_files_last_quarter,T_files_last_quarter_short),
  DATE_PRESET("thisyear",T_files_this_year,T_files_this_year_short),DATE_PRESET("lastyear",T_files_last_year,T_files_last_year_short)
};
#undef DATE_PRESET
enum { SEARCH_DATES = sizeof search_dates / sizeof *search_dates, SEARCH_DATES_WIDTH = 280+66*SEARCH_DATES };

#define SIZE_PRESET(range,label,compact) {"size:" range,"allocated:" range,label,compact}
static const struct { const char *filter, *allocated, *label, *compact; } search_sizes[] = {
  SIZE_PRESET("0B","0 B","0 B"),SIZE_PRESET("1MB..","1 MB+","1M+"),
  SIZE_PRESET("100MB..","100 MB+","100M+"),SIZE_PRESET("1GB..","1 GB+","1G+")
};
#undef SIZE_PRESET
enum { SEARCH_SIZES = sizeof search_sizes / sizeof *search_sizes };
static const struct SearchPreset search_types[] = {
  {"type:images",T_files_usage_images,T_files_short_images},
  {"type:documents",T_files_usage_documents,T_files_short_documents},
  {"type:audio",T_files_usage_audio,T_files_short_audio},
  {"type:video",T_files_usage_video,T_files_short_video},
  {"type:archives",T_files_usage_archives,T_files_short_archives},
  {"type:packages",T_files_usage_packages,T_files_short_packages},
  {"type:disk-images",T_files_usage_disk_images,T_files_short_disk_images},
  {"type:models",T_files_usage_models,T_files_short_models},
  {"type:code",T_files_usage_code,T_files_short_code},
  {"type:other",T_files_usage_other,T_files_short_other},
  {"perm:readonly",T_files_perm_readonly,T_files_short_readonly},
  {"perm:executable",T_files_perm_executable,T_files_short_executable},
  {"storage:linked",T_files_storage_linked,T_files_short_linked},
  {"storage:compact",T_files_storage_compact,T_files_short_compact},
  {"suffix:none",T_files_suffix_none,T_files_short_suffix_none},
  {"suffix:present",T_files_suffix_present,T_files_short_suffix_present},
  {"owner:me",T_files_owner_me,T_files_short_owner_me},
  {"owner:other",T_files_owner_other,T_files_short_owner_other},
  {"group:primary",T_files_group_primary,T_files_short_group_primary},
  {"group:other",T_files_group_other,T_files_short_group_other}
};
enum { SEARCH_TYPES = sizeof search_types / sizeof *search_types };
enum { SEARCH_PRESETS_WIDTH = 280+66*(SEARCH_TYPES>SEARCH_DATES ? SEARCH_TYPES : SEARCH_DATES) };
static struct ControlRect search_size_switch(int w) {
  return (struct ControlRect){w-(w>=SEARCH_PRESETS_WIDTH ? 58 : 106),15,40,36};
}
static struct ControlRect search_type_switch(int w) {
  struct ControlRect box=search_size_switch(w);
  box.x-=48;
  return box;
}
static struct ControlRect search_access_switch(int w) {
  struct ControlRect box=search_type_switch(w);
  box.w=132;
  box.x-=box.w+8;
  return box;
}
static unsigned search_tag_title(int i) {
  return i==TAG_COUNT ? T_files_untagged : tag_colors[i].title;
}
static const char *search_preset(int i) {
  if (files->preset_page==PRESET_TAG)
    return (i==TAG_COUNT ? "-tag:none" : tag_colors[i].filter) + !files->exclude_tags;
  if (files->preset_page==PRESET_TYPE) return search_types[i].filter;
  if (files->preset_page==PRESET_SIZE) return files->allocated_sizes ? search_sizes[i].allocated : search_sizes[i].filter;
  return search_dates[i].filters[files->date_field];
}

// 各組篩選條件各自保留頁面，調整視窗時讓最近選取的條件保持可見。
static int search_preset_total(void) {
  if (files->preset_page==PRESET_TAG) return TAG_COUNT+1;
  return files->preset_page==PRESET_TYPE ? SEARCH_TYPES : files->preset_page==PRESET_SIZE ? SEARCH_SIZES : SEARCH_DATES;
}
static int search_preset_capacity(int w) {
  // 各語系均保留色點和名稱的位置，寬度不足時成對分頁。
  if (files->preset_page==PRESET_TAG) {
    if (w>=280+96*(TAG_COUNT+1)) return TAG_COUNT+1;
    return w>=280+96*4 ? 4 : 2;
  }
  // 每次增加四個位置，讓寬視窗也能利用最後一頁之前的空間。
  int capacity=(w-280)/(66*4)*4;
  if (capacity<4) capacity=4;
  return capacity<search_preset_total() ? capacity : search_preset_total();
}
static int search_preset_start(int w) {
  if (files->preset_page==PRESET_SIZE) return 0;
  int capacity=search_preset_capacity(w);
  int index=files->preset_page==PRESET_TAG ? files->tag_preset_index :
            files->preset_page==PRESET_TYPE ? files->type_preset_index : files->date_preset_index;
  return index / capacity * capacity;
}
static int search_preset_count(int w) {
  int capacity=search_preset_capacity(w), remaining=search_preset_total()-search_preset_start(w);
  return remaining < capacity ? remaining : capacity;
}
static int next_preset_start(int w) {
  return (search_preset_start(w)+search_preset_count(w))%search_preset_total();
}
static struct ControlRect search_date_switch(int w) {
  return (struct ControlRect){w-58,15,40,36};
}
static struct ControlRect search_preset_button(int w,int i) {
  int count=search_preset_count(w);
  int width = (w-262-18-6*(count-1))/count;
  if (width>116) width=116;
  return (struct ControlRect){262+(i%search_preset_capacity(w))*(width+6),114,width,36};
}

static const char *search_preset_label(int width,int i) {
  if (files->preset_page==PRESET_TAG) {
    const char *label=tr(search_tag_title(i));
    return i==TAG_COUNT && text_width(label)+8>width ? tr(T_files_no_tag) : label;
  }
  if (files->preset_page==PRESET_SIZE) {
    const char *label=(i || files->allocated_sizes) ? search_sizes[i].label : tr(T_files_empty_filter);
    return text_width(label)+8<=width ? label : search_sizes[i].compact;
  }
  bool type=files->preset_page==PRESET_TYPE;
  const char *title=tr(type ? search_types[i].title : search_dates[i].title);
  return text_width(title)+8<=width ? title : tr(type ? search_types[i].compact : search_dates[i].compact);
}

// 只檢查起始的條件串，名稱片段中的 modified: 是要搜尋的文字。
static const char *search_preset_token(const char *query,size_t *length,int index) {
  bool tags=files->preset_page==PRESET_TAG;
  bool category=tags || files->preset_page==PRESET_TYPE;
  const char *key=category ? search_preset(index) : files->preset_page==PRESET_SIZE ? (files->allocated_sizes ? "allocated:" : "size:") : date_fields[files->date_field].key;
  static const char *const keys[] = {"kind:","type:","perm:","storage:","suffix:","owner:","group:","tag:","-tag:","ext:","-ext:","dir:","-dir:","glob:","-glob:","scope:","depth:","size:","allocated:","modified:","accessed:","created:","sort:"};
  // 同一欄只接受一個值。切換預設值時也能取代手動輸入的 UID 或 GID。
  static const char *const exclusive[] = {"suffix:","owner:","group:"};
  if (category) for (size_t i=0;i<sizeof exclusive/sizeof *exclusive;++i) {
    if (!strncmp(key,exclusive[i],strlen(exclusive[i]))) {
      key=exclusive[i];
      category=false;
      break;
    }
  }
  const char *space=" \t\r\n";
  *length=0;
  if (!query) return NULL;
  for (const char *p=query+strspn(query,space); *p;) {
    size_t n=strcspn(p,space);
    size_t quoted=!strncasecmp(p,"dir:\"",5) ? 5 :
                  (!strncasecmp(p,"-dir:\"",6) || !strncasecmp(p,"glob:\"",6)) ? 6 :
                  !strncasecmp(p,"-glob:\"",7) ? 7 : 0;
    if (quoted) {
      const char *end=strchr(p+quoted,'"');
      if (!end || (end[1] && !strchr(space,end[1]))) return NULL;
      n=(size_t)(end-p)+1;
    }
    // 同色的包含和排除互斥，切換時只替換該色。
    size_t sign=tags && *p=='-';
    const char *expected=key+(tags && *key=='-');
    if ((!category || n-sign==strlen(expected)) && !strncasecmp(p+sign,expected,strlen(expected))) {
      *length=n;
      return p;
    }
    bool filter=false;
    for (unsigned i=0;i<sizeof keys/sizeof *keys;++i)
      if (!strncasecmp(p,keys[i],strlen(keys[i]))) { filter=true; break; }
    if (!filter) break;
    p+=n;
    p+=strspn(p,space);
  }
  return NULL;
}

static bool search_preset_active(const char *token,size_t length,int i) {
  return token && length==strlen(search_preset(i)) && !strncasecmp(token,search_preset(i),length);
}

// 垃圾桶只解析開頭的移入日期及類型。text: 與一般路徑之後的空白都是搜尋內容。
static const struct SearchPreset trash_kinds[] = {
  {"kind:file",T_files_info_file,T_files_info_file},
  {"kind:folder",T_files_info_folder,T_files_info_folder},
  {"kind:link",T_files_info_symlink,T_files_info_symlink},
  {"kind:other",T_files_selection_other,T_files_short_other}
};
enum { TRASH_KINDS=sizeof trash_kinds/sizeof *trash_kinds };
struct TrashPreset {
  struct ControlRect box;
  const char *token;
  unsigned title, compact;
  int date;
};
struct TrashPresets {
  struct TrashPreset buttons[SEARCH_DATES+1+TRASH_KINDS];
  int count, next, left;
  struct ControlRect more;
};

static struct TrashPresets trash_presets(int w) {
  struct TrashPresets group={0};
  int left=group.left=w>=540 ? 148 : 18;
  int available=w-left-18;
  int capacity=available>=13*72 ? 12 : available>=9*72+46 ? 8 : available>=5*62+46 ? 4 : 2;
  int first=files->trash_date_index/capacity*capacity;
  int dates=SEARCH_DATES-first;
  if (dates>capacity) dates=capacity;
  int width=(available-(capacity<SEARCH_DATES ? 46 : 0)+6)/(dates+1)-6;
  if (width>134) width=134;
  for (int i=0;i<=dates;++i) {
    int index=first+i;
    struct ControlRect box={left+i*(width+6),164,width,36};
    group.buttons[group.count++]=i==dates ?
      (struct TrashPreset){box,"deleted:unknown",T_files_usage_age_unknown,T_unknown,-1} :
      (struct TrashPreset){box,search_dates[index].deleted,search_dates[index].title,search_dates[index].compact,index};
  }
  if (capacity<SEARCH_DATES) {
    group.next=(first+dates)%SEARCH_DATES;
    group.more=(struct ControlRect){left+(dates+1)*(width+6),164,40,36};
  }
  width=(available+6)/TRASH_KINDS-6;
  if (width>166) width=166;
  for (int i=0;i<TRASH_KINDS;++i)
    group.buttons[group.count++]=(struct TrashPreset){{left+i*(width+6),210,width,36},
      trash_kinds[i].filter,trash_kinds[i].title,trash_kinds[i].compact,-1};
  return group;
}

static const char *trash_token(const char *query,const char *preset,size_t *length) {
  size_t prefix=strcspn(preset,":")+1;
  *length=0;
  while (!strncasecmp(query,"deleted:",8) || !strncasecmp(query,"kind:",5)) {
    size_t n=strcspn(query," ");
    if (!strncasecmp(query,preset,prefix)) { *length=n; return query; }
    query+=n;
    query+=strspn(query," ");
  }
  return NULL;
}

static bool trash_active(const char *token,size_t length,const char *preset) {
  return token && length==strlen(preset) && !strncasecmp(token,preset,length);
}

static bool trash_preset_tap(int x,int y,int w) {
  if (files->view!=TRASH_SEARCH_FORM) return false;
  struct TrashPresets group=trash_presets(w);
  if (group.more.w && control_contains(group.more,x,y)) {
    files->trash_date_index=group.next;
    desktop_invalidate();
    return true;
  }
  for (int i=0;i<group.count;++i) {
    const struct TrashPreset *p=&group.buttons[i];
    if (!control_contains(p->box,x,y)) continue;
    desktop_commit_input();
    size_t length;
    const char *token=trash_token(files->input,p->token,&length);
    const char *add=trash_active(token,length,p->token) ? "" : p->token;
    size_t start=token ? (size_t)(token-files->input) : 0;
    const char *rest=files->input+start+length;
    if (token) rest+=strspn(rest," ");
    char next[sizeof files->trash_query];
    int n=snprintf(next,sizeof next,"%.*s%s%s%s",(int)start,files->input,add,*add && *rest ? " " : "",rest);
    if (n<0 || (size_t)n>=sizeof next) { notify(T_files_search_criteria_invalid); return true; }
    if (!*add && !*rest) while (n && next[n-1]==' ') next[--n]=0;
    memcpy(files->input,next,(size_t)n+1);
    if (p->date>=0) files->trash_date_index=p->date;
    input_caret_reset();
    notify(0);
    return true;
  }
  return false;
}

static void draw_trash_presets(int w) {
  struct TrashPresets group=trash_presets(w);
  if (group.left>18) {
    row_label(18,164,group.left-24,36,tr(T_files_trash_date),DIM,1,false);
    row_label(18,210,group.left-24,36,tr(T_files_info_kind),DIM,1,false);
  }
  for (int i=0;i<group.count;++i) {
    const struct TrashPreset *p=&group.buttons[i];
    struct ControlRect box=p->box;
    size_t length;
    const char *token=trash_token(files->input,p->token,&length);
    bool active=trash_active(token,length,p->token);
    const char *title=tr(p->title);
    if (text_width(title)+8>box.w) title=tr(p->compact);
    control_face(box.x,box.y,box.w,box.h,active);
    row_label(box.x,box.y,box.w,box.h,title,active ? PAPER : INK,1,true);
    control_hint(box,p->title);
  }
  if (group.more.w) control_icon_action(group.more,IC_FORWARD,T_files_date_filters,group.next==0);
}

static bool search_preset_tap(int x,int y,int w) {
  if (files->view!=SEARCH_FORM || files->search_mode==SEARCH_NAMES) return false;
  if (files->preset_page==PRESET_TAG && control_contains(search_access_switch(w),x,y)) {
    files->exclude_tags=!files->exclude_tags;
    desktop_invalidate();
    return true;
  }
  if (files->preset_page==PRESET_SIZE && control_contains(search_access_switch(w),x,y)) {
    files->allocated_sizes=!files->allocated_sizes;
    desktop_invalidate();
    return true;
  }
  if (files->preset_page==PRESET_DATE && control_contains(search_access_switch(w),x,y)) {
    files->date_field=(files->date_field+1)%DATE_FIELD_COUNT;
    desktop_invalidate();
    return true;
  }
  if (control_contains(search_type_switch(w),x,y)) {
    files->preset_page=files->preset_page==PRESET_TYPE ? PRESET_DATE : PRESET_TYPE;
    desktop_invalidate();
    return true;
  }
  if (control_contains(search_size_switch(w),x,y)) {
    files->preset_page=files->preset_page==PRESET_SIZE ? PRESET_DATE : PRESET_SIZE;
    desktop_invalidate();
    return true;
  }
  if (search_preset_count(w)<search_preset_total() && control_contains(search_date_switch(w),x,y)) {
    if (files->preset_page==PRESET_TAG) files->tag_preset_index=next_preset_start(w);
    else if (files->preset_page==PRESET_TYPE) files->type_preset_index=next_preset_start(w);
    else files->date_preset_index=next_preset_start(w);
    desktop_invalidate();
    return true;
  }
  int first=search_preset_start(w);
  int count=search_preset_count(w);
  for (int i=first;i<first+count;++i) {
    if (!control_contains(search_preset_button(w,i),x,y)) continue;
    bool content=files->search_mode==SEARCH_TEXT;
    desktop_commit_input();
    focus_search_field(files->search_mode,content);
    char *query=content ? files->search_filter_input : files->input;
    if (!query) return true;
    size_t length;
    const char *token=search_preset_token(query,&length,i);
    if (files->preset_page==PRESET_DATE) files->date_preset_index=i;
    if (files->preset_page==PRESET_TYPE) files->type_preset_index=i;
    if (files->preset_page==PRESET_TAG) files->tag_preset_index=i;
    const char *replacement=search_preset_active(token,length,i) ? "" : search_preset(i);
    size_t start=token ? (size_t)(token-query) : 0;
    const char *rest=query+start+length;
    rest+=strspn(rest," \t\r\n");
    char updated[PATH_MAX];
    int n=snprintf(updated,sizeof updated,"%.*s%s%s%s",(int)start,query,replacement,
                   *replacement && *rest ? " " : "",rest);
    if (n<0 || (size_t)n>=sizeof updated || (content && n>1024)) {
      notify(T_files_search_criteria_invalid);
      return true;
    }
    if (!*replacement && !*rest) while (n && updated[n-1]==' ') updated[--n]=0;
    memcpy(query,updated,(size_t)n+1);
    notify(0);
    return true;
  }
  return false;
}

static bool search_mode_tap(int x,int y,int w) {
  if (files->view != SEARCH_FORM) return false;
  for (enum FileSearchMode mode = SEARCH_NAMES; mode < SEARCH_MODES; ++mode) {
    if (!control_contains(search_mode_button(w,mode),x,y)) continue;
    focus_search_field(mode,false);
    return true;
  }
  return false;
}

static struct ControlRect saved_searches_button(void) {
  return (struct ControlRect){18,207,40,36};
}
static struct ControlRect tag_search_button(void) {
  struct ControlRect saved = saved_searches_button();
  saved.x += saved.w+8;
  return saved;
}
static struct ControlRect select_filter_button(int w,enum FilterSelection mode) {
  int width = (w-36-8*(FILTER_COUNT-1))/FILTER_COUNT;
  if (width>116) width=116;
  return (struct ControlRect){18+mode*(width+8),249,width,30};
}

static struct ControlRect search_option_button(unsigned option) {
  struct ControlRect box = tag_search_button();
  box.x += (box.w+8)*(option == TEXT_MATCH_CASE ? 1 : option == TEXT_MATCH_REGEX ? 2 : 3);
  return box;
}
static struct ControlRect tag_button(int w, int color) {
  int width = (w-44)/2;
  return (struct ControlRect){18+(width+8)*(color%2),78+color/2*42,width,36};
}

static struct ControlRect tag_mode_button(int w, int mode) {
  int width = w < 420 ? 74 : 94;
  return (struct ControlRect){w-22-2*width+(width+4)*mode,46,width,26};
}

static struct ControlRect save_search_button(int w) {
  return (struct ControlRect){w-100,8,40,36};
}

static struct ControlRect saved_search_action(int w,int h,bool open) {
  return (struct ControlRect){open ? w-52 : 12,h-45,40,36};
}

static struct ControlRect text_page_button(int w, int h, int step) {
  return (struct ControlRect){w-52-(step<0 ? 46 : 0),h-45,40,36};
}
static const struct ControlRect file_view_back = {12,8,40,36};
static struct ControlRect text_edit_button(int h) {
  return (struct ControlRect){12,h-45,40,36};
}
static bool can_edit_preview(void) {
  return files->view == TEXT && files->child <= 0 && files->preview_path;
}
static struct ControlRect terminal_edit_button(int h) {
  struct ControlRect button = text_edit_button(h);
  button.x += button.w+8;
  return button;
}
static struct ControlRect preview_page_button(int h,int step) {
  return (struct ControlRect){step < 0 ? 16 : 62,h-45,40,36};
}
static struct ControlRect hex_switch_button(int w,int h) {
  int x = files->view == TEXT ? terminal_edit_button(h).x+48 : w-52;
  return (struct ControlRect){x,h-45,40,36};
}
static bool can_switch_hex(int w,int h) {
  return (files->view == TEXT || files->view == IMAGE) && files->child <= 0 &&
         files->preview_path && (files->view == IMAGE ||
           hex_switch_button(w,h).x+40+8 <= text_page_button(w,h,-1).x);
}
static struct ControlRect image_export_button(int w,int h) {
  return (struct ControlRect){w-98,h-45,40,36};
}
static bool can_export_image(void) {
  return files->view == IMAGE && files->child <= 0 && files->preview_path &&
         files->image.pixels && !files->image.font.count && !files->image.pdf.count;
}
static const char *const image_export_suffix[] = {".png",".jpg",".webp"};
static void image_export_picked(const char *path,void *context) {
  if (!files || context != files || files->view != IMAGE_EXPORT || files->child > 0 || !files->preview_path) return;
  const struct ImageExportView *view = &files->image_export;
  const char *suffix = image_export_suffix[view->format-EXPORT_PNG];
  const char *base = strrchr(path,'/');
  if (!base) { notify(T_files_invalid); return; }
  const char *extension = strrchr(base+1,'.');
  if (extension && (!strcasecmp(extension,suffix) ||
      (view->format == EXPORT_JPEG && !strcasecmp(extension,".jpeg")))) suffix = "";
  int written = snprintf(files->selected_path,sizeof files->selected_path,"%s%s",path,suffix);
  if (written <= 0 || (size_t)written >= sizeof files->selected_path) {
    notify(T_files_invalid);
    return;
  }
  const char *fit = view->size == EXPORT_1920 ? "1920x1920" : view->size == EXPORT_1024 ? "1024x1024" : NULL;
  char *args[] = {"agenticos","--files","--ui","image-export",files->preview_path,files->selected_path,(char *)fit,NULL};
  run_request(EXPORT_IMAGE,"/opt/agenticos/agenticos",args);
}
static void choose_image_export_path(void) {
  const char *slash = strrchr(files->preview_path,'/');
  if (!slash) { notify(T_files_invalid); return; }
  char directory[PATH_MAX], name[NAME];
  size_t length = slash == files->preview_path ? 1 : (size_t)(slash-files->preview_path);
  if (length >= sizeof directory) { notify(T_files_invalid); return; }
  memcpy(directory,files->preview_path,length);
  directory[length] = 0;
  const char *base = files->preview_label, *dot = strrchr(base,'.');
  size_t stem = dot && dot != base ? (size_t)(dot-base) : strlen(base);
  if (stem > sizeof name-14) stem = sizeof name-14;
  while (stem && ((unsigned char)base[stem] & 0xc0) == 0x80) --stem;
  snprintf(name,sizeof name,"%.*s-export%s",(int)stem,base,
           image_export_suffix[files->image_export.format-EXPORT_PNG]);
  file_picker_save(WIN_FILES,directory,name,T_files_image_export,image_export_picked,files);
}
static struct ControlRect image_export_choice(enum ImageExportChoice choice,int w,int h) {
  if (choice == EXPORT_BACK) return file_view_back;
  if (choice == EXPORT_NEXT) return (struct ControlRect){w-154,h-45,142,36};
  bool format = choice <= EXPORT_WEBP;
  int col = choice-(format ? EXPORT_PNG : EXPORT_ORIGINAL), width = (w-56)/3;
  return (struct ControlRect){20+col*(width+8),format ? 91 : 165,width,36};
}
static void select_image_export(enum ImageExportChoice choice) {
  if (files->child > 0) return;
  files->image_export.focus = choice;
  notify(0);
  if (choice == EXPORT_BACK) files->view = IMAGE;
  else if (choice == EXPORT_NEXT) choose_image_export_path();
  else if (choice <= EXPORT_WEBP) files->image_export.format = choice;
  else files->image_export.size = choice;
}
static struct ControlRect hex_jump_button(int w,int h) {
  return files->hex.editing ? (struct ControlRect){w-120,65,102,36} : (struct ControlRect){60,h-45,40,36};
}
static struct ControlRect hex_offset_clear(int w) { return (struct ControlRect){w-166,65,34,36}; }
static struct ControlRect hex_change_button(int w,int h,int direction) {
  return (struct ControlRect){w-(direction < 0 ? 112 : 58),h-45,46,36};
}
static struct ControlRect hex_copy_button(int h) { return (struct ControlRect){12,h-45,40,36}; }
static struct ControlRect hex_reload_button(int h) { return (struct ControlRect){12,h-45,40,36}; }
static bool can_change_hex_page(int direction) {
  return files->child <= 0 && files->hex.ready && !files->hex.editing &&
         (direction < 0 ? files->hex.offset > 0 : files->hex.offset+files->hex.count < files->hex.total);
}
static void change_hex_page(int direction) {
  if (!can_change_hex_page(direction)) return;
  const struct HexPreview *hex = &files->hex;
  uint64_t next = direction < 0 ? (hex->offset > HEX_BYTES ? hex->offset-HEX_BYTES : 0) : hex->offset+hex->count;
  start_hex_page(next,false);
}
void files_text_saved(const char *path) {
  if (!tab_count) return;
  struct Files *active = files;
  for (int i = 0; i < tab_count; ++i) {
    files = tabs[i];
    if (can_edit_preview() && !strcmp(files->preview_path,path))
      start_preview(files->preview_path,files->preview_label,files->preview_kind,true);
  }
  files = active;
}
void files_text_created(const char *path) {
  const char *slash = strrchr(path,'/');
  if (!slash || (size_t)(slash-path) >= PATH_MAX) return;
  char directory[PATH_MAX];
  size_t length = slash == path ? 1 : (size_t)(slash-path);
  memcpy(directory,path,length);
  directory[length] = 0;
  for (int i = 0; i < tab_count; ++i) {
    if (!strcmp(tabs[i]->dir,directory)) tabs[i]->refresh_listing = true;
  }
  desktop_invalidate();
}
static struct ControlRect info_button(int w, int h) {
  return (struct ControlRect){w-52,h-45,40,36};
}
static struct ControlRect zip_unpack_button(int w, int h) {
  int width = label_button_width(tr(T_files_zip_all),126);
  return (struct ControlRect){w-12-width,h-45,width,36};
}
static struct ControlRect zip_member_button(int w, int h) {
  return (struct ControlRect){zip_unpack_button(w,h).x-46,h-45,40,36};
}
static struct ControlRect zip_header_button(int w) {
  return (struct ControlRect){w-54,9,40,36};
}
static unsigned measure_caption(void) {
  if (files->child > 0) return T_cancel_action;
  if (files->info->show_rank && files->info->usage_tab == USAGE_DUPLICATES)
    return files->info->duplicates_ready ? T_hardware_refresh : T_files_duplicates_scan;
  if (!files->info->rank) return T_files_info_calculate;
  return files->info->show_rank ? T_hardware_refresh : T_files_info_largest;
}
static struct ControlRect copy_path_button(int h) {
  return (struct ControlRect){12,h-45,40,36};
}
static struct ControlRect acl_button(int h) {
  struct ControlRect button = copy_path_button(h);
  button.x += button.w+8;
  return button;
}
static struct ControlRect file_users_button(int h) {
  struct ControlRect button = acl_button(h);
  button.x += button.w+8;
  return button;
}
static struct ControlRect xattrs_button(int h) {
  struct ControlRect button = file_users_button(h);
  button.x += button.w+8;
  return button;
}
static struct ControlRect compare_button(int w,int h) {
  struct ControlRect button = info_button(w,h);
  button.x -= button.w+8;
  return button;
}
static struct ControlRect manifest_button(int w,int h) {
  struct ControlRect button = compare_button(w,h);
  button.x -= button.w+8;
  return button;
}
static struct ControlRect compare_other_button(int h) {
  unsigned title = files->info->kind == 'd' ? T_files_compare_other_folder : T_files_compare_other;
  return (struct ControlRect){12,h-45,label_button_width(tr(title),136),36};
}
static struct ControlRect text_diff_button(int w) {
  return (struct ControlRect){w-52,7,40,36};
}
static struct ControlRect text_diff_copy(int w) {
  return (struct ControlRect){w-100,7,40,36};
}

#define FILES_SIDEBAR_PATH FILES_VIEW_PATH ".sidebar"
enum { SIDEBAR_MIN=160, SIDEBAR_DEFAULT=192, SIDEBAR_MAX=460 };
static int sidebar_width;

static int preferred_sidebar_width(void) {
  if (!sidebar_width) {
    char buf[4];
    int width=0;
    if (read_preference(FILES_SIDEBAR_PATH,buf,sizeof buf)==3) {
      for (int i=0;i<3;++i) {
        if (buf[i]<'0' || buf[i]>'9') { width=0; break; }
        width=width*10+buf[i]-'0';
      }
    }
    sidebar_width=width>=SIDEBAR_MIN && width<=SIDEBAR_MAX ? width : SIDEBAR_DEFAULT;
  }
  return sidebar_width;
}

static struct { int width,start,x,preview; } sidebar_drag;
bool files_set_sidebar_width(int width) {
  if (!width) width=SIDEBAR_DEFAULT;
  if (sidebar_drag.width || width<SIDEBAR_MIN || width>SIDEBAR_MAX) return false;
  char value[8];
  snprintf(value,sizeof value,"%d",width);
  if (!save_preference(FILES_SIDEBAR_PATH,value)) return false;
  sidebar_width=width;
  desktop_invalidate();
  return true;
}

static int sidebar_fit(int w,int width) {
  int limit=w-508;
  if (limit>SIDEBAR_MAX) limit=SIDEBAR_MAX;
  return width<SIDEBAR_MIN ? SIDEBAR_MIN : width>limit ? limit : width;
}
static int content_left(int w) {
  if (w<700) return 12;
  return sidebar_fit(w,sidebar_drag.width==w ? sidebar_drag.preview : preferred_sidebar_width());
}
static int selection_toolbar_y(void) {
  if (files->view == SEARCH_RESULTS || files->view == TRASH) return SEARCH_SELECTION_Y;
  return window_get(WIN_FILES)->h-40-FILES_TAB_STRIP-42;
}
static struct ControlRect selection_button(int x,int slot) {
  return control_quick_button(x+slot*BROWSER_TOOLBAR_PITCH,selection_toolbar_y());
}
static struct ControlRect airdrop_button(int left,int w) {
  struct ControlRect r=selection_button(left,6);
  int space=selection_button(w-52,-1).x-r.x-6;
  r.w=space>=102 ? 102 : space>=40 ? 40 : 0;
  return r;
}
// 展開後暫時借用選取工具列，避免覆蓋清單或把按下事件傳入刪除鍵。
static struct ControlRect airdrop_option(int left,int w,int i) {
  int width=(w-left-70)/4;
  if (width>156) width=156;
  return (struct ControlRect){left+i*(width+4),selection_toolbar_y(),width,36};
}
static bool airdrop_tap(int left,int w,int x,int y) {
  if (files->view!=BROWSER || files->child>0) return false;
  if (!files->airdrop) {
    if (!control_contains(airdrop_button(left,w),x,y)) return false;
    files->airdrop=true;
  } else {
    files->airdrop=false;
    bool ok=true;
    if (control_contains(airdrop_option(left,w,0),x,y)) {
      if (files->picked.count>0 || one_selected()) {
        files->confirmation=CONFIRM_DROP_FILES;
        files->confirm_focus=CONFIRM_CANCEL_BUTTON;
      }
    } else if (control_contains(airdrop_option(left,w,1),x,y)) {
      files->confirmation=CONFIRM_DROP_CLIP;
      files->confirm_focus=CONFIRM_CANCEL_BUTTON;
    }
    else if (control_contains(airdrop_option(left,w,2),x,y)) ok=shell_settings_open_page("airdrop");
    else if (control_contains(airdrop_option(left,w,3),x,y)) ok=terminal_airdrop(NULL,NULL,0,DROP_CHECK);
    if (!ok) notify(T_app_error);
  }
  desktop_invalidate();
  return true;
}
static void airdrop_draw(int left,int w) {
  if (!files->airdrop) {
    struct ControlRect r=airdrop_button(left,w);
    if (r.w==40) control_icon_action(r,IC_SEND,T_send,false);
    else if (r.w) control_action(r.x,r.y,r.w,IC_SEND,"AirDrop",false);
    return;
  }
  static const char *const receive[]={"Receive","接收","受信","받기"};
  static const char *const check[]={"Status","診斷","診断","진단"};
  unsigned lang=desktop_locale();
  const char *labels[]={tr(T_send),tr(T_workbench_clipboard),receive[lang<4?lang:0],check[lang<4?lang:0]};
  const enum Icon icons[]={IC_SEND,IC_PASTE,IC_INSTALL,IC_INFO};
  rect(left,selection_toolbar_y(),w-left,36,ROW_SURFACE);
  for (int i=0;i<4;++i) {
    struct ControlRect r=airdrop_option(left,w,i);
    if (i || one_selected() || files->picked.count)
      control_action(r.x,r.y,r.w,icons[i],labels[i],false);
    else row_label(r.x,r.y,r.w,r.h,labels[i],DIM,1,true);
  }
  control_icon_action(selection_button(w-52,0),IC_CLOSE,T_cancel_action,false);
}
static struct ControlRect selection_info_button(int w,bool archive) {
  return selection_button(w-52,archive ? -1 : 0);
}
enum { FILE_TOOL_WIDTH=32, FILE_TOOL_STEP=35 };
static struct ControlRect view_segment(int w,int index) {
  int width = w-content_left(w) >= 610 ? 88 : 37;
  return (struct ControlRect){w-12-(3-index)*width,BROWSER_OPTIONS_Y,width,32};
}
static const enum FilePresentation view_modes[] = {FILE_LARGE_ICONS,FILE_SMALL_ICONS,FILE_LIST_VIEW};
static const unsigned view_titles[] = {T_files_view_large,T_files_view_small,T_files_view_rows};
static void toolbar_glyph(struct ControlRect box,enum Icon icon,unsigned title,bool active) {
  if (active) control_row(box.x,box.y,box.w,box.h,true);
  linux_icon(icon,box.x+(box.w-20)/2,box.y+(box.h-20)/2,20,active ? ACCENT : INK,0);
  control_hint(box,title);
}
enum { FILE_LIST_FOOT = 70 };
static struct ControlRect narrow_option(int slot) {
  return (struct ControlRect){12+slot*FILE_TOOL_STEP,BROWSER_OPTIONS_Y,FILE_TOOL_WIDTH,32};
}
static struct ControlRect trash_navigation(int w,int h) {
  (void)h;
  return content_left(w)>12 ? (struct ControlRect){12,110,content_left(w)-28,34} :
         files->view==TRASH ? selection_button(12,2) : narrow_option(2);
}
static struct ControlRect search_shortcut(int w,int h) {
  (void)h;
  return content_left(w)>12 ? (struct ControlRect){12,9,content_left(w)-28,36} : narrow_option(0);
}
static struct ControlRect trash_back_shortcut(int w) {
  return (struct ControlRect){content_left(w),8,40,36};
}
static struct ControlRect trash_search_button(int w) {
  return (struct ControlRect){content_left(w)+48,8,40,36};
}
static struct ControlRect trash_clear_search_button(int w) {
  return (struct ControlRect){w-152,8,36,36};
}
static struct ControlRect recent_clear_button(int w) {
  return (struct ControlRect){w-52,8,40,36};
}
static struct ControlRect result_search_button(int w) {
  return (struct ControlRect){w-52,8,40,36};
}
static const struct SearchSortButton {
  enum SortColumn column;
  enum Icon icon;
  unsigned hint;
} search_sort_buttons[] = {
  {SORT_NAME,IC_FILE,T_files_name},
  {SORT_SIZE,IC_DISK,T_files_size},
  {SORT_MODIFIED,IC_TIME,T_files_info_modified},
  {SORT_ALLOCATED,IC_USAGE,T_files_info_allocated},
};
static struct ControlRect search_sort_button(size_t index,int w) {
  if (w < 356) return (struct ControlRect){56+(int)index*38,8,34,36};
  return (struct ControlRect){64+(int)index*48,8,40,36};
}
static bool can_sort_search(int w) {
  return w >= 310 && files->child <= 0 && !files->recent_results &&
         !files->tag_search_results && *files->search_query;
}
static int name_inset(void) { return 38 + (files->selection_mode ? SELECTION_GUTTER : 0); }
static int sort_inset(enum SortColumn column) { return column == SORT_NAME ? name_inset() : 8; }

static int column_minimum(enum SortColumn column) {
  static const int minimum[] = {0,68,54,128};
  return column == SORT_NAME ? name_inset()+48 : minimum[column];
}

static int column_minimum_total(void) {
  return column_minimum(SORT_NAME)+column_minimum(SORT_KIND)+
         column_minimum(SORT_SIZE)+column_minimum(SORT_MODIFIED);
}

static struct FileColumns file_columns(int w) {
  int left = content_left(w), right = w-38, available = right-left;
  int kind = available/5, size = available/6, date = available/3;
  if (kind > 160) kind = 160;
  if (size > 96) size = 96;
  if (date > 164) date = 164;
  struct FileColumns columns = {{left,right-date-size-kind,right-date-size,right-date,right}};
  int remaining = column_minimum_total();
  if (available < remaining) return columns;
  for (int boundary = 1; boundary < SORT_COLUMNS; ++boundary) {
    int width = column_minimum((enum SortColumn)(boundary-1));
    remaining -= width;
    int wanted = columns.edge[boundary];
    if (column_fractions[0])
      wanted = left+(available*column_fractions[boundary-1]+COLUMN_FRACTION/2)/COLUMN_FRACTION;
    int minimum = columns.edge[boundary-1]+width, maximum = right-remaining;
    columns.edge[boundary] = wanted < minimum ? minimum : wanted > maximum ? maximum : wanted;
  }
  return columns;
}

static struct ControlRect sort_column(const struct FileColumns *columns, enum SortColumn column) {
  int x = columns->edge[column];
  return (struct ControlRect){x,BROWSER_HEADER_Y,columns->edge[column+1]-x,DIRECTORY_TOP-BROWSER_HEADER_Y};
}

static bool directory_has_sort_headers(void) {
  return files && files->view == BROWSER && *files->dir && files->icon_view == FILE_LIST_VIEW &&
         workspace.listing_api >= LISTING_SORTED;
}

static bool adjustable_columns(int w) {
  return directory_has_sort_headers() && !files->confirmation && w-38-content_left(w) > column_minimum_total();
}

static struct ControlRect column_handle(const struct FileColumns *columns,int boundary) {
  return (struct ControlRect){columns->edge[boundary]-COLUMN_GRAB,BROWSER_HEADER_Y,
                              2*COLUMN_GRAB+1,DIRECTORY_TOP-BROWSER_HEADER_Y-1};
}

static void remember_columns(const struct FileColumns *columns) {
  int left = columns->edge[0], available = columns->edge[SORT_COLUMNS]-left;
  for (int boundary = 1; boundary < SORT_COLUMNS; ++boundary)
    column_fractions[boundary-1] =
        ((columns->edge[boundary]-left)*COLUMN_FRACTION+available/2)/available;
  desktop_invalidate();
}

static int column_position(const struct FileColumns *columns,int boundary,int wanted) {
  int minimum = columns->edge[boundary-1]+column_minimum((enum SortColumn)(boundary-1));
  int maximum = columns->edge[boundary+1]-column_minimum((enum SortColumn)boundary);
  return wanted < minimum ? minimum : wanted > maximum ? maximum : wanted;
}
static struct ListView file_rows(int w, int h) {
  if (files->view == PATH_LEVELS)
    return list_view((struct ControlRect){14,TOP,w-48,h-TOP-14},ROW);
  bool full = files->view == SEARCH_RESULTS || files->view == ZIP_CONTENT || files->view == SAVED_SEARCHES;
  int left = full ? 12 : content_left(w);
  int top = files->view == SEARCH_RESULTS ? SEARCH_TOP :
            files->view == TRASH ? TRASH_HEADER_Y+30 : TOP;
  if (files->view == BROWSER)
    top = directory_has_sort_headers() ? DIRECTORY_TOP : BROWSER_HEADER_Y;
  int height = h-top-FILE_LIST_FOOT;
  if (files->view != SEARCH_RESULTS && height > PAGE*ROW) height = PAGE*ROW;
  return list_view((struct ControlRect){left,top,w-left-38,height},ROW);
}
struct FileItems {
  struct ListView lines;
  int columns;
};
static struct FileItems file_items(int w,int h) {
  struct FileItems items = {file_rows(w,h),1};
  if (files->view != BROWSER || !files->icon_view) return items;
  struct ControlRect area = items.lines.area;
  bool compact = files->icon_view == FILE_SMALL_ICONS;
  int columns = area.w / (compact ? 96 : 132);
  if (columns < 1) columns = 1;
  if (columns > 8) columns = 8;
  int room = h-area.y-FILE_LIST_FOOT;
  int height = compact ? 78 : 148;
  if (height > room) height = room > 0 ? room : 1;
  int limit = PAGE/columns*height;
  area.h = room < limit ? room : limit;
  return (struct FileItems){list_view(area,height),columns};
}
static int file_items_visible(struct FileItems items) {
  return items.lines.rows*items.columns;
}
static struct ControlRect file_item_rect(struct FileItems items,int slot) {
  struct ControlRect r = list_view_row(items.lines,slot/items.columns);
  int column = slot%items.columns;
  int left = r.w*column/items.columns, right = r.w*(column+1)/items.columns;
  r.x += left;
  r.w = right-left;
  return r;
}
static int file_item_hit(struct FileItems items,int x,int y) {
  int row = list_view_hit(items.lines,x,y);
  if (row < 0) return -1;
  const struct ControlRect area = items.lines.area;
  int column = ((x-area.x+1)*items.columns-1)/area.w;
  return row*items.columns+column;
}

static bool thumbnail_candidate(const struct Entry *entry) {
  return entry->kind == 'f' && reader_image_suffix(entry->name);
}

static int thumbnail_slot(const struct Entry *entry) {
  for (int i = 0; i < PAGE; ++i) {
    const struct Thumbnail *saved = &thumbnails.entries[i];
    if (saved->size == entry->size && !strcmp(saved->name,entry->name) &&
        !strcmp(saved->modified,entry->modified)) return i;
  }
  return -1;
}

static void prepare_thumbnails(struct FileItems items,int slots[PAGE]) {
  for (int i = 0; i < PAGE; ++i) slots[i] = -1;
  if (files->view != BROWSER || !files->icon_view || !*files->dir || !items.lines.rows ||
      !linux_screen_awake() || screen_guard_active() || power_waiting()) return;
  int height = items.lines.row_height;
  if (height < 64) return;
  unsigned edge = (unsigned)(height-(height>=134 ? 75 : height>=106 ? 59 : 36));
  if (edge > THUMB_EDGE) edge = THUMB_EDGE;
  if (edge != thumbnails.edge || strcmp(thumbnails.folder,files->dir)) {
    clear_thumbnails();
    thumbnails.edge = edge;
    snprintf(thumbnails.folder,sizeof thumbnails.folder,"%s",files->dir);
  } else if (thumbnails.stream >= 0 && thumbnails.page != files->start) {
    cancel_thumbnails();
  }
  int visible = file_items_visible(items), remaining = files->count-files->top;
  if (visible > remaining) visible = remaining;
  bool reserved[PAGE] = {false};
  for (int i = 0; i < visible; ++i) {
    const struct Entry *entry = &files->entries[files->top+i];
    if (thumbnail_candidate(entry)) slots[i] = thumbnail_slot(entry);
    if (slots[i] >= 0) reserved[slots[i]] = true;
  }
  if (thumbnails.child > 0 || files->child > 0 || files->watch.due) return;
  char limit[4];
  snprintf(limit,sizeof limit,"%u",edge);
  char *args[PAGE+7] = {"agenticos","--files","--ui","thumbnail-strip",thumbnails.folder,limit};
  thumbnails.count = thumbnails.next = 0;
  int free_slot = 0;
  for (int i = 0; i < visible; ++i) {
    const struct Entry *entry = &files->entries[files->top+i];
    if (slots[i] >= 0 || !thumbnail_candidate(entry)) continue;
    while (free_slot < PAGE && reserved[free_slot]) ++free_slot;
    if (free_slot == PAGE) break;
    struct Thumbnail *saved = &thumbnails.entries[free_slot];
    *saved = (struct Thumbnail){.size=entry->size};
    memcpy(saved->name,entry->name,sizeof saved->name);
    memcpy(saved->modified,entry->modified,sizeof saved->modified);
    slots[i] = free_slot;
    thumbnails.order[thumbnails.count] = (uint8_t)free_slot;
    args[6+thumbnails.count++] = saved->name;
    reserved[free_slot++] = true;
  }
  if (!thumbnails.count) return;
  thumbnails.child = desktop_start_helper("/opt/agenticos/agenticos",args,&thumbnails.stream,false);
  if (thumbnails.child < 0 || fcntl(thumbnails.stream,F_SETFL,O_NONBLOCK)) {
    fail_thumbnails();
    return;
  }
  shutdown(thumbnails.stream,SHUT_WR);
  thumbnails.page = files->start;
  thumbnails.deadline = hal.millis()+THUMB_TIMEOUT_MS;
}

bool files_set_icon_view(bool icons) {
  return files_set_presentation(icons ? FILE_LARGE_ICONS : FILE_LIST_VIEW);
}

bool files_set_presentation(enum FilePresentation icons) {
  if ((unsigned)icons > FILE_SMALL_ICONS) return false;
  if (!files || !window_get(WIN_FILES)->open || files->view != BROWSER ||
      !*files->dir || files->confirmation || files->child > 0 || files_layout_pending()) return false;
  if (!save_preference(FILES_VIEW_PATH,presentation_names[icons])) notify(T_files_layout_failed);
  if (icons == files->icon_view) return true;
  files_drag_cancel();
  const struct Window *window = window_get(WIN_FILES);
  bool selection_visible = files->selection >= files->top && files->selection < files->top+files->visible;
  files->icon_view = icons;
  if (!icons) clear_thumbnails();
  struct FileItems items = file_items(window->w-4,window->h-40-FILES_TAB_STRIP);
  files->visible = file_items_visible(items);
  files->icon_columns = items.columns;
  if (selection_visible) show_row(files->selection);
  files->last_pick = 0;
  scroll_bar_show(&files->main_scroll,hal.millis());
  desktop_invalidate();
  return true;
}
static bool host_volume_picker(void) {
  static int available = -1;
  if (available < 0) available = getenv("AGENTICOS_VOLUME_PICKER") != NULL;
  return available != 0;
}

static struct ControlRect connect_volume_button(int left) {
  return (struct ControlRect){left-45,159,30,28};
}

static struct ListView folder_rows(int h) {
  int left=content_left(window_get(WIN_FILES)->w-4);
  return list_view((struct ControlRect){12,191,left>12 ? left-44 : 148,h-205},ROW);
}
static int shortcut_rows(void) { return workspace.favorite_count ? workspace.favorite_count+1 : 0; }
static int tree_start(void) { return shortcut_rows(); }
static int volume_start(void) { return tree_start()+workspace.tree_count; }
static int sidebar_count(void) { return volume_start()+volume_rows(); }
static bool sidebar_tree_row(int row) { return row>=tree_start() && row<volume_start(); }
static const struct Volume *sidebar_volume(int row) {
  int index = row-volume_start()-1;
  return index >= 0 && index < volumes.count ? &volumes.items[index] : NULL;
}
static void open_volume(uint64_t id,const char *path,bool new_page) {
  if (new_page && !append_tab()) return;
  char number[24];
  snprintf(number,sizeof number,"%" PRIu64,id);
  start_mount(number,path,false);
}
static struct ControlRect volume_eject(struct ControlRect row) {
  return (struct ControlRect){row.x+row.w-28,row.y,28,row.h};
}
static void ask_unmount(const struct Volume *volume) {
  if (!volume || files->child > 0 || !removable_location(volume->path)) return;
  files->unmount_id = volume->id;
  files->unmount_from_monitor=false;
  snprintf(files->selected_path,sizeof files->selected_path,"%s",volume->path);
  files->confirmation = CONFIRM_UNMOUNT;
  files->confirm_focus = CONFIRM_CANCEL_BUTTON;
  desktop_invalidate();
}
bool files_can_unmount(const char *path) { return removable_location(path); }

void files_confirm_unmount(const char *id,const char *path) {
  if (!removable_location(path)) return;
  char *end=NULL;
  uint64_t mount=strtoull(id,&end,10);
  if (!mount || *end) return;
  window_open(WIN_FILES);
  if ((!files || files->child>0) && !append_tab()) return;
  struct Volume target={.id=mount,.path=(char *)path};
  ask_unmount(&target);
  files->unmount_from_monitor=true;
}
static void ask_mount(const struct Volume *volume) {
  if (!volume || !volume->token || files->child > 0) return;
  snprintf(files->selected_path,sizeof files->selected_path,"%s",volume->path);
  snprintf(files->mount_token,sizeof files->mount_token,"%s",volume->token);
  files->confirmation = CONFIRM_MOUNT;
  files->confirm_focus = CONFIRM_CANCEL_BUTTON;
  files->mount_read_only = false;
  notify(0);
}
static int usage_tabs(const struct FileInfo *info) {
  return 2 + (info->zero_rank != NULL) + (info->empty_rank != NULL) + (info->files_rank != NULL) + (info->types != NULL) + (info->ages != NULL) + (info->sizes != NULL);
}

static enum UsageTab usage_tab_at(const struct FileInfo *info,int index) {
  if (index-- == 0) return USAGE_DIRECT;
  if (info->files_rank && index-- == 0) return USAGE_FILES;
  if (info->types && index-- == 0) return USAGE_TYPES;
  if (info->ages && index-- == 0) return USAGE_AGES;
  if (info->sizes && index-- == 0) return USAGE_SIZES;
  if (info->zero_rank && index-- == 0) return USAGE_ZERO_FILES;
  if (info->empty_rank && index == 0) return USAGE_EMPTY;
  return USAGE_DUPLICATES;
}

static const unsigned usage_tab_titles[] = {
  T_files_info_direct_items,T_files_info_largest_files,T_files_usage_types,
  T_files_usage_ages,T_files_usage_sizes,T_files_usage_zero_files,T_files_usage_empty,T_files_duplicates_title,
};
enum { USAGE_TAB_EDGE = 12, USAGE_TAB_GAP = 6, USAGE_TAB_HEIGHT = 26, USAGE_TAB_PITCH = 32 };
struct UsageTabLayout {
  struct ControlRect choices[sizeof usage_tab_titles / sizeof usage_tab_titles[0]];
  int rows;
};

static struct UsageTabLayout usage_tab_layout(const struct FileInfo *info,int width) {
  struct UsageTabLayout layout = {0};
  int tabs = usage_tabs(info), available = width-2*USAGE_TAB_EDGE;
  if (available <= 0) return layout;
  int sizes[sizeof usage_tab_titles / sizeof usage_tab_titles[0]];
  for (int tab = 0; tab < tabs; ++tab) {
    int pixels = text_width(tr(usage_tab_titles[usage_tab_at(info,tab)]))+16;
    sizes[tab] = pixels < available ? pixels : available;
  }
  for (int first = 0; first < tabs;) {
    int end = first+1, used = sizes[first];
    while (end < tabs && used+USAGE_TAB_GAP+sizes[end] <= available) {
      used += USAGE_TAB_GAP+sizes[end];
      ++end;
    }
    int extra = (available-used)/(end-first), x = USAGE_TAB_EDGE;
    int y = 75+layout.rows++*USAGE_TAB_PITCH;
    for (int tab = first; tab < end; ++tab) {
      int cell = tab == end-1 ? width-USAGE_TAB_EDGE-x : sizes[tab]+extra;
      layout.choices[tab] = (struct ControlRect){x,y,cell,USAGE_TAB_HEIGHT};
      x += cell+USAGE_TAB_GAP;
    }
    first = end;
  }
  return layout;
}

static struct ListView info_list(int w, int h) {
  if (files->info->choosing_group)
    return list_view((struct ControlRect){12,74,w-48,h-150},34);
  if (files->info->users_open)
    return list_view((struct ControlRect){12,78,w-48,h-160},34);
  if (files->info->show_rank) {
    const struct UsageTabLayout layout = usage_tab_layout(files->info,w);
    int extra = layout.rows > 1 ? (layout.rows-1)*USAGE_TAB_PITCH : 0;
    return list_view((struct ControlRect){12,105+extra,w-48,h-178-extra},44);
  }
  return list_view((struct ControlRect){12,52,w-48,h-134},34);
}
enum { MODE_COLUMNS = 3, MODE_CELLS = 9 };
static struct ControlRect info_edit_button(int w) {
  return (struct ControlRect){w-52,8,40,36};
}
static struct ControlRect default_app_button(int w) {
  struct ControlRect button = info_edit_button(w);
  if (can_edit_info_mode()) button.x -= button.w+8;
  return button;
}
static struct ControlRect permission_grid(int w) {
  int width = w-24 < 640 ? w-24 : 640;
  return (struct ControlRect){(w-width)/2,68,width,142};
}
static bool can_tag_properties(void) {
  return files->child <= 0 && files->info->data && !files->info->trashed && !files->info->show_rank &&
         (files->info->kind == 'd' || files->info->kind == 'f');
}
static struct ControlRect properties_tags_button(int w) {
  struct ControlRect button = default_app_button(w);
  if (can_choose_default_app()) button.x -= button.w+8;
  return button;
}
static struct ControlRect permission_cell(struct ControlRect grid,int index) {
  int heading = grid.w/3;
  int step = (grid.w-heading-8)/MODE_COLUMNS;
  return (struct ControlRect){grid.x+heading+index%MODE_COLUMNS*step+4,
                              grid.y+32+index/MODE_COLUMNS*34,step-8,30};
}
static struct ControlRect permission_footer(int w,int h,bool apply) {
  int apply_width = label_button_width(tr(T_files_permissions_apply),106);
  int cancel_width = label_button_width(tr(T_cancel_action),106);
  int left = w-12-apply_width;
  return apply ? (struct ControlRect){left,h-45,apply_width,36} :
                 (struct ControlRect){left-8-cancel_width,h-45,cancel_width,36};
}
static unsigned mode_bit(int index) { return 1u << (MODE_CELLS-1-index); }
static int max_top(int count, int visible) { return count > visible ? count-visible : 0; }
static struct ListView rename_table(int w,int h) {
  return list_view((struct ControlRect){18,83,w-54,h-156},ROW);
}
static struct DirectoryComparison *directory_comparison(void) {
  return files->view == PROPERTIES ? files->info->comparison.tree : NULL;
}
static struct ListView comparison_table(int w,int h) {
  return list_view((struct ControlRect){12,153,w-47,h-208},ROW);
}
static struct TextComparison *text_comparison(void) {
  if (files->view != PROPERTIES || !files->info->comparison.text.open) return NULL;
  return &files->info->comparison.text;
}
static struct ListView text_diff_table(int w,int h) {
  const struct TextComparison *text = text_comparison();
  int top = text && text->range_count ? 92 : 54;
  return list_view((struct ControlRect){12,top,w-47,h-top-37},22);
}
static struct ControlRect diff_step_button(unsigned next) {
  return control_quick_button(12+48*(int)next,48);
}
static struct ControlRect diff_open_button(int w,unsigned side) {
  return (struct ControlRect){w-192+92*(int)side,48,88,36};
}
static void diff_select(struct TextComparison *text,size_t choice,bool reveal) {
  if (choice >= text->range_count) return;
  text->selected_range = choice;
  if (reveal) scroll_to(text->ranges[choice].row);
  else desktop_invalidate();
}
static void diff_open_source(const struct TextComparison *text,unsigned side) {
  if (!text->range_count || !*text->version[side]) return;
  unsigned line = text->ranges[text->selected_range].line[side];
  if (!line) return;
  const struct FileInfo *info = files->info;
  if (!text_editor_open_version(side ? info->comparison.path : info->path,line,text->version[side]))
    notify(T_files_diff_open_busy);
}
static int hex_columns(int w) {
  int address = text_width(files->hex.total > UINT32_MAX ? "0000000000000000" : "00000000")+20;
  int needed = address+16*(text_width("00")+8)+text_width("MMMMMMMMMMMMMMMM")+64;
  return needed <= w ? 16 : 8;
}
static size_t hex_row_count(int columns) { return (files->hex.count+(size_t)columns-1)/(size_t)columns; }
static struct ListView hex_table(int w,int h) {
  int top = HEX_TOP+(files->hex.editing ? 20 : 0);
  return list_view((struct ControlRect){16,top,w-55,h-top-58},HEX_ROW);
}
static size_t hex_last_row(void) {
  int columns = files->hex.columns ? files->hex.columns : 16;
  return scroll_last(hex_row_count(columns),(size_t)files->hex.visible);
}
enum { TABLE_HEAD = 80, TABLE_GUTTER = 42 };
static struct ListView table_rows_view(int w,int h) {
  return list_view((struct ControlRect){16,TABLE_HEAD,w-54,h-TABLE_HEAD-57},TABLE_ROW_HEIGHT);
}

static int table_columns_visible(struct ListView view) {
  int columns = (view.area.w-TABLE_GUTTER)/132;
  return columns > 0 ? columns : 1;
}

static int table_column_width(struct ListView view,const struct TablePreview *table) {
  int shown = table_columns_visible(view);
  if (table->columns && shown > table->columns) shown = table->columns;
  return (view.area.w-TABLE_GUTTER)/shown;
}

static struct ControlRect table_column_button(int w,int h,int step) {
  return (struct ControlRect){w-(step < 0 ? 98 : 52),h-45,40,36};
}

static struct ControlRect table_copy_button(int h) {
  return (struct ControlRect){12,h-45,40,36};
}

static void table_shift_columns(int w,int h,int step) {
  struct TablePreview *table = files->table_preview;
  size_t last = scroll_last((size_t)table->columns,(size_t)table_columns_visible(table_rows_view(w,h)));
  table->left = (int)scroll_step((size_t)table->left,last,step);
  desktop_invalidate();
}

static void table_tap(int x,int y,int w,int h) {
  struct TablePreview *table = files->table_preview;
  if (control_contains(table_copy_button(h),x,y)) {
    files_transfer(FILE_COPY);
    return;
  }
  for (int step = -1; step <= 1; step += 2) {
    if (control_contains(table_column_button(w,h,step),x,y)) {
      table_shift_columns(w,h,step);
      return;
    }
  }
  struct ListView list = table_rows_view(w,h);
  int row = list_view_hit(list,x,y), start = list.area.x+TABLE_GUTTER;
  int width = table_column_width(list,table);
  if (row < 0 || x < start || width <= 0) return;
  int col = (x-start)/width;
  if (table->top+row >= table->rows || col >= table->visible_columns ||
      table->left+col >= table->columns) return;
  table->row = table->top+row;
  table->col = table->left+col;
  desktop_invalidate();
}

static struct ScrollBar file_bar(int w, int h) {
  if (files->view == HEX_PREVIEW) {
    struct ListView table = hex_table(w,h);
    return scroll_bar((struct ControlRect){w-34,table.area.y,22,table.area.h},
                      files->hex.ready ? hex_row_count(hex_columns(w)) : 0,(size_t)table.rows,(size_t)files->hex.top);
  }
  if (files->view == TABLE_VIEW) {
    const struct TablePreview *table = files->table_preview;
    struct ListView list = table_rows_view(w,h);
    return scroll_bar((struct ControlRect){w-34,list.area.y,22,list.area.h},
                      (size_t)table->rows,(size_t)list.rows,(size_t)table->top);
  }
  struct DirectoryComparison *tree = directory_comparison();
  if (tree) {
    struct ListView list = comparison_table(w,h);
    return scroll_bar((struct ControlRect){w-34,list.area.y,22,list.area.h},
                      (size_t)tree->count,(size_t)list.rows,(size_t)tree->top);
  }
  const struct TextComparison *text = text_comparison();
  if (text) {
    struct ListView list = text_diff_table(w,h);
    return scroll_bar((struct ControlRect){w-34,list.area.y,22,list.area.h},
                      text->count,(size_t)list.rows,text->top);
  }
  if (files->view == RENAME_RESULTS) {
    struct ListView list = rename_table(w,h);
    struct RenameDraft *draft = files->rename_draft;
    return scroll_bar((struct ControlRect){w-34,list.area.y,22,list.area.h},
                      (size_t)draft->count,(size_t)list.rows,(size_t)draft->top);
  }
  if (files->view == PROPERTIES) {
    struct ListView list = info_list(w,h);
    return scroll_bar((struct ControlRect){w-34,list.area.y,22,list.area.h},
                      (size_t)file_info_count(files->info),(size_t)list.rows,(size_t)*file_info_top(files->info));
  }
  struct FileItems items = file_items(w,h);
  struct ListView list = items.lines;
  if (files->view == PATH_LEVELS)
    return scroll_bar((struct ControlRect){w-32,list.area.y,20,list.area.h},
                      files->levels.count,(size_t)list.rows,files->levels.top);
  if (files->view == SAVED_SEARCHES) {
    const struct SavedSearchList *saved = files->saved_searches;
    return scroll_bar((struct ControlRect){w-36,list.area.y,22,list.area.h},
                      (size_t)saved->count,(size_t)list.rows,(size_t)saved->top);
  }
  if (files->view == ZIP_CONTENT) {
    const struct ZipView *zip = files->zip;
    size_t first = files->scroll_pending ? files->scroll_goal : zip->first+(size_t)zip->top;
    return scroll_bar((struct ControlRect){w-36,TOP,22,list.area.h},zip->total,(size_t)list.rows,first);
  }
  bool search = files->view == SEARCH_RESULTS;
  size_t first = search ? (size_t)files->top : files->start+(size_t)files->top;
  if (files->scroll_pending) first = files->scroll_goal;
  return scroll_bar((struct ControlRect){w-36,list.area.y,22,list.area.h},
                    search ? (size_t)files->match_count : files->total,(size_t)file_items_visible(items),first);
}
static struct ScrollBar folder_bar(struct ListView list) {
  return scroll_bar((struct ControlRect){list.area.x+list.area.w,list.area.y,20,list.area.h},
                    (size_t)sidebar_count(),(size_t)list.rows,(size_t)workspace.tree_top);
}

static void folder_load(int parent, int first, size_t start_at, bool refresh) {
  const char *path = tree_path(&workspace.tree[parent]);
  char offset[24];
  snprintf(offset,sizeof offset,"%zu",start_at);
  if (path && start_visible(FOLDERS,"folders",path,offset)) {
    workspace.tree_reader = files;
    files->tree_parent = parent;
    files->tree_after = first;
    files->tree_refresh = refresh;
  }
}

static void folder_toggle(int index) {
  if (workspace.tree_reader) return;
  struct FolderNode *node = &workspace.tree[index];
  if (node->expanded) {
    int end = index+1;
    while (end < workspace.tree_count && workspace.tree[end].depth > node->depth) end++;
    tree_replace(index+1,end,NULL,0);
    node->expanded = false;
    notify(0);
    return;
  }
  int parent = index, first = index+1;
  if (node->next) {
    first = index;
    do { parent--; } while (workspace.tree[parent].depth >= node->depth);
  }
  folder_load(parent,first,node->next,false);
}

static void sidebar_activate(int sidebar) {
  if (sidebar == SIDEBAR_TRASH_ROW) { trash_page(0); return; }
  if (sidebar < shortcut_rows()) {
    int favorite = sidebar-1;
    if (favorite >= 0) list(workspace.favorites[favorite].path,0);
    return;
  }
  const struct Volume *volume = sidebar_volume(sidebar);
  if (volume) {
    if (volume->token) ask_mount(volume);
    else open_volume(volume->id,volume->path,false);
    return;
  }
  int index = sidebar-tree_start();
  if (index < 0 || index >= workspace.tree_count) return;
  const struct FolderNode *node = &workspace.tree[index];
  const char *path = tree_path(node);
  if (node->next) folder_toggle(index);
  else if (path) list(path,0);
  else if (node->title == T_files_home) list(".",0);
}

static void folder_tap(int x,int y,int h) {
  struct ListView rows = folder_rows(h);
  int row = list_view_hit(rows,x,y);
  if (row < 0) return;
  int sidebar = workspace.tree_top+row, index = sidebar-tree_start();
  struct ControlRect box = list_view_row(rows,row);
  const struct Volume *volume = sidebar_volume(sidebar);
  if (volume && !volume->token && removable_location(volume->path) &&
      control_contains(volume_eject(box),x,y)) ask_unmount(volume);
  else if (index >= 0 && index < workspace.tree_count &&
           control_contains(tree_view_disclosure_box(box,workspace.tree[index].depth),x,y)) folder_toggle(index);
  else sidebar_activate(sidebar);
}

bool files_in_trash(void) {
  return files && files->view == TRASH;
}

static bool supports_selection_mode(void) {
  return files && ((files->view == BROWSER && *files->dir) ||
                   (files_in_trash() && workspace.trash_api >= TRASH_MULTIPLE));
}

static int visible_selection_cursor(void) {
  int cursor = files->selection_cursor;
  return cursor >= files->top && cursor-files->top < files->visible && cursor < files->count ?
      cursor : files->top;
}

static void set_selection_mode(bool enabled) {
  if (files->selection_mode == enabled) return;
  files_drag_cancel();
  files->selection_mode = enabled;
  files->last_pick = 0;
  workspace.sidebar.kind = SIDEBAR_NONE;
  if (enabled) {
    files->selection_cursor = files->selection;
    files->selection_cursor = visible_selection_cursor();
  }
  desktop_invalidate();
}

// 游標涵蓋整份選取清單。名稱以 NUL 隔開，保留換行和非 UTF-8 位元組。
size_t files_selected_page(unsigned offset,char *reply,size_t capacity) {
  if (!window_get(WIN_FILES)->open || files->view != BROWSER || files->child > 0 ||
      files->confirmation || files->dir[0] != '/' || offset%32) return 0;
  const unsigned count = files->picked.count;
  if (count > SELECTION_LIMIT || (offset && offset >= count)) return 0;
  uint64_t hash = UINT64_C(14695981039346656037);
  for (unsigned i=0; i<=count; ++i) {
    const char *s = i ? files->picked.names[i-1] : files->dir;
    do { hash = (hash ^ (unsigned char)*s) * UINT64_C(1099511628211); } while (*s++);
  }
  int header = snprintf(reply,capacity,"%016" PRIx64 ":%u",hash,count);
  if (header<0 || (size_t)header>=capacity) return 0;
  size_t used = (size_t)header+1;
  for (unsigned i=0; i<=32 && (!i || offset+i<=count); ++i) {
    const char *field = i ? files->picked.names[offset+i-1] : files->dir;
    size_t n = strlen(field)+1;
    if (n > capacity-used) return 0;
    memcpy(reply+used,field,n);
    used+=n;
  }
  return used;
}

size_t files_selection_request(const char *action,char *reply,size_t capacity) {
  if (!window_get(WIN_FILES)->open || !supports_selection_mode() || files->confirmation) return 0;
  bool legacy = !strcmp(action,"status") || !strcmp(action,"on") || !strcmp(action,"off");
  const char *query = strchr(action,':');
  if (query) {
    enum FilterSelection mode = FILTER_REPLACE;
    size_t len = (size_t)(query-action);
    while (mode < FILTER_COUNT && (strlen(selection_filters[mode].wire)!=len ||
           memcmp(action,selection_filters[mode].wire,len))) ++mode;
    if (files->view != BROWSER || mode == FILTER_COUNT || !select_filter(mode,query+1)) return 0;
  } else if (!legacy && strcmp(action,"info")) {
    enum FileAction op;
    if (!strcmp(action,"same")) op = FILE_SELECT_EXTENSION;
    else if (!strcmp(action,"kind")) op = FILE_SELECT_CATEGORY;
    else if (!strcmp(action,"new")) op = FILE_SELECT_NEWER;
    else if (!strcmp(action,"old")) op = FILE_SELECT_OLDER;
    else if (!strcmp(action,"day")) op = FILE_SELECT_DAY;
    else if (!strcmp(action,"gt")) op = FILE_SELECT_LARGER;
    else if (!strcmp(action,"lt")) op = FILE_SELECT_SMALLER;
    else if (!strcmp(action,"size")) op = FILE_SELECT_SIZE;
    else if (!strcmp(action,"stem")) op = FILE_SELECT_STEM;
    else if (!strcmp(action,"files")) op = FILE_SELECT_FILES;
    else if (!strcmp(action,"dirs")) op = FILE_SELECT_FOLDERS;
    else if (!strcmp(action,"today")) op = FILE_SELECT_TODAY;
    else if (!strcmp(action,"yday")) op = FILE_SELECT_YESTERDAY;
    else if (!strcmp(action,"week")) op = FILE_SELECT_THIS_WEEK;
    else if (!strcmp(action,"pweek")) op = FILE_SELECT_LAST_WEEK;
    else if (!strcmp(action,"mon")) op = FILE_SELECT_THIS_MONTH;
    else if (!strcmp(action,"pmon")) op = FILE_SELECT_LAST_MONTH;
    else if (!strcmp(action,"empty")) op = FILE_SELECT_EMPTY;
    else if (!strcmp(action,"hidden")) op = FILE_SELECT_HIDDEN;
    else if (!strcmp(action,"noext")) op = FILE_SELECT_NOEXT;
    else if (!strcmp(action,"links")) op = FILE_SELECT_LINKS;
    else if (!strcmp(action,"all")) op = FILE_SELECT_ALL;
    else if (!strcmp(action,"invert")) op = FILE_SELECT_INVERT;
    else if (!strcmp(action,"clear")) op = FILE_SELECT_NONE;
    else return 0;
    if (!files_can_transfer(op)) return 0;
    files_transfer(op);
    if (op != FILE_SELECT_NONE && files->child <= 0) return 0;
  } else if (legacy && strcmp(action,"status")) {
    if (files->child > 0) return 0;
    set_selection_mode(!strcmp(action,"on"));
  }
  int length = legacy ? snprintf(reply,capacity,"v1\t%d\t%d\n",files->selection_mode,files->picked.count) :
      snprintf(reply,capacity,"v2\t%d\t%d\t%d\n",files->selection_mode,files->picked.count,
               files->child > 0 && files->request == SELECT_NAMES);
  return length > 0 && (size_t)length < capacity ? (size_t)length : 0;
}

static bool can_restore(void) {
  return files_in_trash() && files->child <= 0 &&
         ((workspace.trash_api >= TRASH_MULTIPLE && files->picked.count > 0 &&
            (files->picked.count > 1 || files->selection < 0)) ||
          (files->selection >= 0 && *files->entries[files->selection].original));
}

static bool can_empty_trash(void) {
  if (!files || files->view != TRASH || *files->trash_query || files->child > 0 || !files->total || !files->trash_empty_supported)
    return false;
  for (int i = 0; i < tab_count; ++i)
    if (tabs[i]->child > 0 && tabs[i]->request == TRASH_EMPTY) return false;
  for (const struct Files *tab = closed_tabs; tab; tab = tab->closed_next)
    if (tab->request == TRASH_EMPTY) return false;
  return true;
}

static void ask_empty_trash(void) {
  if (!can_empty_trash()) return;
  files->confirmation = CONFIRM_TRASH;
  files->confirm_focus = CONFIRM_CANCEL_BUTTON;
  desktop_invalidate();
}

static void finish_confirmation(bool accept) {
  enum FileConfirmation pending = files->confirmation;
  files->confirmation = CONFIRM_NONE;
  if (accept && (pending==CONFIRM_DROP_FILES || pending==CONFIRM_DROP_CLIP)) {
    bool ok=false;
    if (pending==CONFIRM_DROP_CLIP) ok=terminal_airdrop(NULL,NULL,0,DROP_CLIPBOARD);
    else if (files->picked.count>0)
      ok=terminal_airdrop(files->dir,(const char *const *)files->picked.names,files->picked.count,DROP_FILES);
    else if (one_selected()) {
      const char *name=files->entries[files->selection].name;
      ok=terminal_airdrop(files->dir,&name,1,DROP_FILES);
    }
    if (!ok) notify(T_app_error);
  } else if (accept && pending == CONFIRM_UNMOUNT && files->child <= 0) {
    const char *path = files->selected_path;
    if (!files->unmount_from_monitor && !find_volume(volumes.items,volumes.count,files->unmount_id,path)) {
      notify(T_io_gone);
    } else {
      char id[24];
      snprintf(id,sizeof id,"%" PRIu64,files->unmount_id);
      files->child = desktop_unmount_volume(id,path,&files->stream);
      begin_request(UNMOUNT_VOLUME);
    }
  } else if (accept && pending == CONFIRM_MOUNT && files->child <= 0) {
    const struct Volume *volume = find_volume(volumes.items,volumes.count,0,files->selected_path);
    if (!volume || !volume->token || strcmp(volume->token,files->mount_token)) {
      notify(T_io_gone);
    } else {
      files->child = desktop_mount_volume(volume->path,volume->token,files->mount_read_only,&files->stream);
      begin_request(MOUNT_VOLUME);
    }
  } else if (accept && pending == CONFIRM_TRASH && can_empty_trash()) {
    if (start(TRASH_EMPTY,"trash-empty","--yes",NULL)) {
      files->trash_report = false;
      for (int i = 0; i < tab_count; ++i)
        if (tabs[i]->confirmation == CONFIRM_TRASH) tabs[i]->confirmation = CONFIRM_NONE;
    }
  } else if (accept && pending == CONFIRM_RENAME_HISTORY && files->child <= 0) {
    char *directory = strdup(files->dir);
    if (!directory) notify(T_files_io);
    else if (start(RENAME_HISTORY_APPLY,files->redo_rename ? "rename-redo" : "rename-undo",directory,files->rename_history_id)) {
      files->batch_source = directory;
      files->batch_report = false;
    } else free(directory);
  }
  desktop_invalidate();
}

static void restore_entry(void) {
  if (!can_restore()) return;
  if (workspace.trash_api >= TRASH_MULTIPLE && (files->picked.count > 1 || files->selection < 0)) {
    char *args[SELECTION_LIMIT+5] = {"agenticos","--files","--ui","restore-set"};
    memcpy(args+4,files->picked.names,(size_t)files->picked.count*sizeof *args);
    args[4+files->picked.count] = NULL;
    if (run_request(BATCH_RESTORE,"/opt/agenticos/agenticos",args)) {
      files->batch_count = files->picked.count;
      files->batch_report = false;
    }
  } else if (start(RESTORE_ITEM,"restore",files->entries[files->selection].name,NULL)) {
    files->batch_report = false;
  }
}

static bool can_restore_to(void) {
  return workspace.trash_api == TRASH_DESTINATION && files_in_trash() && files->child <= 0 &&
         (files->picked.count > 0 || files->selection >= 0);
}

static void restore_to_chosen(const char *path,void *owner) {
  if (files != owner || !can_restore_to() || !path || path[0] != '/') return;
  char *destination = strdup(path);
  if (!destination) { notify(T_files_io); return; }
  char *args[SELECTION_LIMIT+6] = {"agenticos","--files","--ui","restore-to",destination};
  int count = files->picked.count;
  if (count) memcpy(args+5,files->picked.names,(size_t)count*sizeof *args);
  else args[5+count++] = files->entries[files->selection].name;
  args[5+count] = NULL;
  if (run_request(BATCH_RESTORE,"/opt/agenticos/agenticos",args)) {
    files->batch_target = destination;
    files->batch_count = count;
    files->batch_report = false;
  } else free(destination);
}

static void choose_restore_folder(void) {
  if (can_restore_to())
    file_picker_open(WIN_FILES,workspace.home ? workspace.home : ".","/",restore_to_chosen,files);
}

bool files_context(int x, int y, int w, int h) {
  if (!files || files->confirmation) return false;
  bool search = files->view == SEARCH_RESULTS;
  bool browser = files->view == BROWSER;
  if ((!search && !browser && files->view != TRASH) ||
      (files->child > 0 && !(search && files->request == SEARCH_FILES))) return false;
  struct FileItems items = file_items(w,h);
  struct ListView list = items.lines;
  int bottom = h-FILE_LIST_FOOT;
  if (!hit(x,y,list.area.x,list.area.y,list.area.w,bottom-list.area.y)) return false;
  workspace.sidebar.kind = SIDEBAR_NONE;
  int row = file_item_hit(items,x,y), index = files->top+row;
  int count = search ? files->match_count : files->count;
  bool picked = row >= 0 && index < count;
  if (search) files->selection = picked ? index : -1;
  else if (!picked) clear_selection();
  else if (pick_index(&files->picked,files->entries[index].name) < 0) pick_row(index,false);
  else files->selection = index;
  files->last_pick = 0;
  notify(0);
  return picked || (browser && *files->dir);
}

bool files_selection_tap(int x, int y, int w, int h, bool toggle, bool range) {
  if (!files || files->confirmation ||
      (files->view != BROWSER && !(files_in_trash() && workspace.trash_api >= TRASH_MULTIPLE)) ||
      (!toggle && !range && !files->selection_mode) ||
      files->child > 0 || y < FILES_TAB_STRIP) return false;
  int row = file_item_hit(file_items(w,h-FILES_TAB_STRIP),x,y-FILES_TAB_STRIP);
  int index = files->top+row;
  if (row < 0 || index >= files->count) return false;
  workspace.sidebar.kind = SIDEBAR_NONE;
  if (files->selection_mode) files->selection_cursor = index;
  if (range && *files->anchor)
    extend_file_range(index);
  else
    pick_row(index,toggle || files->selection_mode);
  files->last_pick = 0;
  return true;
}

bool files_folder_context(int x, int y, int w, int h, int *sidebar_right) {
  workspace.menu_path[0] = 0;
  workspace.menu_tree_index = -1;
  workspace.menu_shortcut = workspace.menu_trash = false;
  workspace.menu_volume = 0;
  if (!files || files->confirmation || (files->view != BROWSER && files->view != TRASH)) return false;
  int left = content_left(w);
  struct ControlRect trash = trash_navigation(w,h);
  if (control_contains(trash,x,y)) {
    workspace.menu_trash = true;
    snprintf(workspace.menu_label,sizeof workspace.menu_label,"%s",tr(T_files_trash));
    *sidebar_right = left > 12 ? left : trash.x+trash.w;
    return true;
  }
  if (left == 12) return false;
  int row = list_view_hit(folder_rows(h),x,y);
  if (row < 0) return false;
  *sidebar_right = left;
  int sidebar = workspace.tree_top+row;
  if (sidebar < shortcut_rows()) {
    int favorite = sidebar-1;
    if (favorite < 0) return false;
    const struct Favorite *pin = &workspace.favorites[favorite];
    snprintf(workspace.menu_path,sizeof workspace.menu_path,"%s",pin->path);
    snprintf(workspace.menu_label,sizeof workspace.menu_label,"%s",pin->label);
    workspace.menu_protected = !strcmp(pin->path,"/") || (workspace.home && !strcmp(pin->path,workspace.home));
    workspace.menu_shortcut = true;
    return true;
  }
  const struct Volume *volume = sidebar_volume(sidebar);
  if (volume) {
    if (volume->token) return false;
    workspace.menu_volume = volume->id;
    snprintf(workspace.menu_path,sizeof workspace.menu_path,"%s",volume->path);
    snprintf(workspace.menu_label,sizeof workspace.menu_label,"%s",volume->label);
    return true;
  }
  int index = sidebar-tree_start();
  if (index < 0 || index >= workspace.tree_count) return false;
  const struct FolderNode *node = &workspace.tree[index];
  const char *path = tree_path(node);
  if (!path || node->next) return false;
  snprintf(workspace.menu_path,sizeof workspace.menu_path,"%s",path);
  snprintf(workspace.menu_label,sizeof workspace.menu_label,"%s",node->title ? tr(node->title) : node->name);
  workspace.menu_tree_index = index;
  workspace.menu_protected = node->title || (workspace.home && !strcmp(path,workspace.home));
  return true;
}

static const struct FolderNode *folder_menu_node(void) {
  if (workspace.menu_tree_index < 0 || workspace.menu_tree_index >= workspace.tree_count) return NULL;
  const struct FolderNode *node = &workspace.tree[workspace.menu_tree_index];
  const char *path = tree_path(node);
  return path && !node->next && !strcmp(path,workspace.menu_path) ? node : NULL;
}

static bool favorite_available(void) {
  return workspace.favorites_usable && files->child <= 0 && !favorites_pending();
}
static void change_favorite(const char *path) {
  start(FAVORITES,favorite_index(path) >= 0 ? "favorite-remove" : "favorite-add",path,NULL);
}
static bool selected_folder_path(char path[PATH_MAX]) {
  int index = files->selection;
  if (!one_selected()) return false;
  if (files->view == SEARCH_RESULTS) {
    if (index >= files->match_count || files->matches[index].kind != 'd') return false;
    snprintf(path,PATH_MAX,"%s",files->matches[index].path);
    return true;
  }
  if (files->view != BROWSER || index >= files->count || files->entries[index].kind != 'd' || !*files->dir)
    return false;
  int bytes = snprintf(path,PATH_MAX,"%s/%s",strcmp(files->dir,"/") ? files->dir : "",files->entries[index].name);
  return bytes > 0 && bytes < PATH_MAX;
}
bool files_open_folder_tab(bool down) {
  char path[PATH_MAX];
  if (!files || files->confirmation || files->child > 0 || !selected_folder_path(path)) return false;
  if (down) new_tab(path);
  return true;
}

unsigned files_favorite_caption(bool folder) {
  char path[PATH_MAX];
  bool saved = folder ? workspace.menu_shortcut || favorite_index(workspace.menu_path) >= 0 :
               selected_folder_path(path) && favorite_index(path) >= 0;
  return saved ? T_files_favorites_remove : T_files_favorites_add;
}

static bool clipboard_link_ready(void) {
  return *clipboard_files.path && !clipboard_files.cut;
}

bool files_folder_offered(enum FolderAction action) {
  if (!files || files->confirmation) return false;
  if (workspace.menu_trash)
    return action == (files->view == TRASH ? FOLDER_REFRESH : FOLDER_OPEN) || action == FOLDER_EMPTY_TRASH;
  if (!*workspace.menu_path || action == FOLDER_EMPTY_TRASH) return false;
  if (action == FOLDER_GIT_STATUS || action == FOLDER_SVN) return workspace.menu_path[0] == '/';
  if (workspace.menu_volume)
    return action == FOLDER_OPEN || action == FOLDER_TAB || action == FOLDER_REFRESH || action == FOLDER_COPY_PATH ||
           action == FOLDER_VOLUME_USERS ||
           (action == FOLDER_UNMOUNT && removable_location(workspace.menu_path));
  if (action == FOLDER_PASTE_LINK) return clipboard_link_ready();
  if (action == FOLDER_UNMOUNT || action == FOLDER_VOLUME_USERS) return false;
  if (action == FOLDER_PARENT) return workspace.menu_path[0] == '/' && workspace.menu_path[1];
  if (action == FOLDER_COPY_TO || action == FOLDER_MOVE_TO)
    return files->view == BROWSER && !workspace.menu_protected &&
           (!workspace.menu_shortcut || action == FOLDER_COPY_TO);
  if (workspace.menu_shortcut) {
    return action == FOLDER_OPEN || action == FOLDER_TAB || action == FOLDER_TERMINAL || action == FOLDER_SEARCH ||
           action == FOLDER_REFRESH || action == FOLDER_NEW || action == FOLDER_NEW_FILE ||
           (action == FOLDER_COPY && !workspace.menu_protected) ||
           action == FOLDER_COPY_PATH || action == FOLDER_PASTE || action == FOLDER_PASTE_KEEP_BOTH ||
           action == FOLDER_INFO || action == FOLDER_FAVORITE;
  }
  if (action == FOLDER_FAVORITE) return !workspace.menu_protected && workspace.favorites_usable;
  if (workspace.menu_protected) {
    return action != FOLDER_COPY && action != FOLDER_CUT && action != FOLDER_RENAME &&
           action != FOLDER_DUPLICATE && action != FOLDER_SYMLINK && action != FOLDER_ZIP_PACK && action != FOLDER_TRASH;
  }
  return true;
}

void files_folder_menu(struct FolderMenu *menu) {
  static const enum FolderMenuGroup groups[FOLDER_ACTIONS] = {
    [FOLDER_PARENT]=FOLDER_MENU_NAVIGATE,[FOLDER_TERMINAL]=FOLDER_MENU_NAVIGATE,
    [FOLDER_SEARCH]=FOLDER_MENU_NAVIGATE,[FOLDER_TOGGLE]=FOLDER_MENU_NAVIGATE,
    [FOLDER_NEW]=FOLDER_MENU_CREATE,[FOLDER_NEW_FILE]=FOLDER_MENU_CREATE,
    [FOLDER_CUT]=FOLDER_MENU_CLIPBOARD,[FOLDER_COPY]=FOLDER_MENU_CLIPBOARD,
    [FOLDER_PASTE]=FOLDER_MENU_CLIPBOARD,[FOLDER_PASTE_KEEP_BOTH]=FOLDER_MENU_CLIPBOARD,
    [FOLDER_PASTE_LINK]=FOLDER_MENU_CLIPBOARD,
    [FOLDER_COPY_PATH]=FOLDER_MENU_CLIPBOARD,
    [FOLDER_DUPLICATE]=FOLDER_MENU_MORE,[FOLDER_SYMLINK]=FOLDER_MENU_MORE,
    [FOLDER_ZIP_PACK]=FOLDER_MENU_MORE,[FOLDER_FAVORITE]=FOLDER_MENU_MORE,
    [FOLDER_COPY_TO]=FOLDER_MENU_TRANSFER,[FOLDER_MOVE_TO]=FOLDER_MENU_TRANSFER,
  };
  enum { DIRECT_MENU_LIMIT = 10 };
  *menu = (struct FolderMenu){0};
  struct FolderMenuEntry offered[FOLDER_ACTIONS];
  int count = 0;
  for (enum FolderAction action = FOLDER_OPEN; action < FOLDER_ACTIONS; ++action) {
    if (!files_folder_offered(action)) continue;
    enum FolderMenuGroup group = groups[action];
    offered[count++] = (struct FolderMenuEntry){action,group};
    if (group) menu->actions[group][menu->group_count[group]++] = action;
  }
  bool added[FOLDER_MENU_GROUPS] = {0};
  for (int i = 0; i < count; ++i) {
    enum FolderMenuGroup group = offered[i].group;
    if (count <= DIRECT_MENU_LIMIT || menu->group_count[group] < 2) group = FOLDER_MENU_DIRECT;
    if (group && added[group]) continue;
    added[group] = true;
    menu->rows[menu->count++] = (struct FolderMenuEntry){offered[i].action,group};
  }
}

static bool clipboard_files_ready(void) {
  if (!*clipboard_files.path) return false;
  if (!clipboard_files.cut) return true;
  for (int i = 0; i < tab_count; ++i)
    if (tabs[i]->child > 0 && (tabs[i]->request == MOVE_ITEM || tabs[i]->batch_clipboard_cut) &&
        tabs[i]->transfer_revision == clipboard_files.revision) return false;
  for (const struct Files *tab = closed_tabs; tab; tab = tab->closed_next)
    if ((tab->request == MOVE_ITEM || tab->batch_clipboard_cut) &&
        tab->transfer_revision == clipboard_files.revision) return false;
  return true;
}

static bool clipboard_ready(void) {
  return clipboard_image(NULL) || clipboard_host_has_image() || clipboard_files_ready();
}

static bool folder_can_paste(bool keep_both) {
  if (files->child > 0) return false;
  if (!keep_both && (clipboard_image(NULL) || clipboard_host_has_image())) return true;
  if (!clipboard_files_ready()) return false;
  if (clipboard_files.group.count) return true;
  const char *source = clipboard_files.path, *target = workspace.menu_path;
  size_t length = strlen(source);
  return strncmp(target,source,length) || (target[length] && target[length] != '/');
}

bool files_folder_can(enum FolderAction action) {
  if (!files_folder_offered(action)) return false;
  if (workspace.menu_trash)
    return files->child <= 0 && (action != FOLDER_EMPTY_TRASH || files->view != TRASH || can_empty_trash());
  bool alias = workspace.menu_volume || workspace.menu_shortcut;
  if (workspace.menu_volume && !find_volume(volumes.items,volumes.count,workspace.menu_volume,workspace.menu_path))
    return false;
  if (workspace.menu_shortcut && favorite_index(workspace.menu_path) < 0) return false;
  if (!alias && !folder_menu_node()) return false;
  if (alias && action == FOLDER_REFRESH) {
    for (int i = 0; i < tab_count; ++i)
      if (tab_lists_folder(tabs[i],workspace.menu_path)) return true;
    return false;
  }
  switch (action) {
  case FOLDER_TAB: return tab_count < FILE_TABS;
  case FOLDER_TERMINAL: return terminal_can_open_tab();
  case FOLDER_TOGGLE: case FOLDER_REFRESH:
    return files->child <= 0 && !workspace.tree_reader;
  case FOLDER_FAVORITE: return favorite_available();
  case FOLDER_COPY_PATH: case FOLDER_COPY: case FOLDER_CUT: return true;
  case FOLDER_RENAME: case FOLDER_ZIP_PACK: case FOLDER_TRASH: case FOLDER_DUPLICATE: case FOLDER_SYMLINK:
  case FOLDER_COPY_TO: case FOLDER_MOVE_TO:
    return files->child<=0;
  case FOLDER_PASTE: case FOLDER_PASTE_KEEP_BOTH:
    return folder_can_paste(action == FOLDER_PASTE_KEEP_BOTH);
  case FOLDER_PASTE_LINK: return files->child<=0;
  case FOLDER_OPEN: case FOLDER_PARENT: case FOLDER_SEARCH: case FOLDER_NEW: case FOLDER_NEW_FILE:
  case FOLDER_GIT_STATUS: case FOLDER_SVN:
  case FOLDER_INFO: case FOLDER_VOLUME_USERS: case FOLDER_UNMOUNT: return files->child<=0;
  default: return false;
  }
}

const char *files_folder_label(void) { return workspace.menu_label; }
const char *files_folder_path(void) { return workspace.menu_path; }
bool files_folder_expanded(void) {
  const struct FolderNode *node = folder_menu_node();
  return node && node->expanded;
}
static void prepare_transfer(const char *path, const char *label, bool cut) {
  clipboard_begin_files();
  snprintf(clipboard_files.path,sizeof clipboard_files.path,"%s",path);
  snprintf(clipboard_files.label,sizeof clipboard_files.label,"%s",label);
  clipboard_files.cut = cut;
  files->batch_report = false;
  notify(0);
}

static void prepare_group(bool cut) {
  struct Picked group = {0};
  for (int i = 0; i < files->picked.count; ++i) {
    if (add_pick(&group,files->picked.names[i])) continue;
    free_picks(&group);
    notify(T_files_io);
    return;
  }
  prepare_transfer(files->dir,"",cut);
  clipboard_files.group = group;
}

static bool start_batch_at_mount(enum Request request,const char *directory,const char *target,
                                 const struct Picked *items,uint64_t mount,bool keep_both) {
  const char *op;
  switch (request) {
  case BATCH_COPY: op = mount ? "copy-mounted-set" : keep_both ? "copy-keep-both-set" : "copy-set"; break;
  case BATCH_MOVE: op = keep_both ? "move-keep-both-set" : "move-set"; break;
  case BATCH_DROP: op = mount ? "drop-mounted-set" : "drop-set"; break;
  case BATCH_DUPLICATE: op = "duplicate-set"; break;
  case BATCH_SYMLINK: op = target ? "symlink-to-set" : "symlink-set"; break;
  case BATCH_TRASH: op = "trash-set"; break;
  case BATCH_GROUP: op = "group-selection"; break;
  default: return false;
  }
  char mount_id[24];
  char *args[SELECTION_LIMIT+8] = {"agenticos","--files","--ui",(char *)op,(char *)directory};
  int count = 5;
  if (target) args[count++] = (char *)target;
  if (mount) {
    snprintf(mount_id,sizeof mount_id,"%" PRIu64,mount);
    args[count++] = mount_id;
  }
  memcpy(args+count,items->names,(size_t)items->count*sizeof *args);
  args[count+items->count] = NULL;
  char *source = request != BATCH_COPY ? strdup(directory) : NULL;
  bool has_destination = target && request != BATCH_GROUP; // GROUP 使用新資料夾的名稱。
  char *destination = has_destination ? strdup(target) : NULL;
  if ((request != BATCH_COPY && !source) || (has_destination && !destination)) {
    notify(T_files_io);
  } else if (run_request(request,"/opt/agenticos/agenticos",args)) {
    files->batch_source = source;
    files->batch_target = destination;
    files->batch_count = items->count;
    files->batch_selection = items == &files->picked;
    files->batch_on_mount = mount != 0;
    files->batch_report = false;
    return true;
  }
  free(source);
  free(destination);
  return false;
}

static void start_batch(enum Request request,const char *directory,const char *target,const struct Picked *items) {
  start_batch_at_mount(request,directory,target,items,0,false);
}

static void release_folder_transfer(void *context) {
  struct FolderTransfer *transfer = context;
  if (transfer->tab->folder_transfer == transfer) transfer->tab->folder_transfer = NULL;
  free_picks(&transfer->items);
  free(transfer->directory);
  free(transfer);
}

static void transfer_to_folder(const char *target,void *context) {
  const struct FolderTransfer *transfer = context;
  if (files != transfer->tab || files->view != BROWSER || files->child > 0 || files->confirmation) return;
  files_watch_poll();
  if (!strcmp(transfer->directory,files->dir)) {
    if (files->watch.target_lost || files->watch.reset_selection) { notify(T_io_gone); return; }
    for (int i = 0; i < transfer->items.count; ++i)
      if (pick_index(&files->watch.replaced,transfer->items.names[i]) >= 0) { notify(T_io_gone); return; }
  }
  uint64_t mount = 0;
  if (transfer->request == BATCH_COPY) {
    for (int i = 0; i < volumes.count; ++i)
      if (!volumes.items[i].token && !strcmp(volumes.items[i].path,target)) mount = volumes.items[i].id;
  }
  start_batch_at_mount(transfer->request,transfer->directory,target,&transfer->items,mount,false);
}

static void choose_transfer_folder(enum Request request,const char *directory,const struct Picked *items) {
  struct FolderTransfer *transfer = calloc(1,sizeof *transfer);
  if (!transfer) { notify(T_files_io); return; }
  transfer->tab = files;
  transfer->request = request;
  transfer->directory = strdup(directory);
  for (int i = 0; transfer->directory && i < items->count; ++i)
    if (!add_pick(&transfer->items,items->names[i])) break;
  if (!transfer->directory || transfer->items.count != items->count) {
    release_folder_transfer(transfer);
    notify(T_files_io);
    return;
  }
  files->folder_transfer = transfer;
  file_picker_open_folder(WIN_FILES,workspace.home ? workspace.home : directory,
                          request == BATCH_COPY ? T_files_copy_to : T_files_move_to,
                          transfer_to_folder,transfer,release_folder_transfer);
}

static void paste_picture(const char *target,const void *image,size_t length,bool bitmap) {
  int input = memfd_create("agenticos-clipboard-image",MFD_CLOEXEC);
  if (input < 0) { notify(T_files_io); return; }
  size_t sent = 0;
  while (sent < length) {
    ssize_t count = write(input,(const char *)image+sent,length-sent);
    if (count > 0) sent += (size_t)count;
    else if (count < 0 && errno == EINTR) continue;
    else break;
  }
  if (sent == length && lseek(input,0,SEEK_SET) == 0) {
    snprintf(files->selected_path,sizeof files->selected_path,"%s",target);
    char amount[24];
    snprintf(amount,sizeof amount,"%zu",length);
    char *args[] = {"agenticos","--paint-file",bitmap ? "paste-bitmap" : "paste",files->selected_path,amount,NULL};
    files->child = desktop_start_file_input("/opt/agenticos/agenticos",args,input,&files->stream);
    begin_request(PASTE_IMAGE);
  } else notify(T_files_io);
  close(input);
}

enum PasteMode { PASTE_NORMAL, PASTE_KEEP_BOTH, PASTE_LINK };

static void paste_into(const char *target,enum PasteMode mode) {
  if (mode == PASTE_NORMAL) {
    size_t length;
    if (clipboard_host_has_image()) {
      void *bitmap = clipboard_read_host_image(&length);
      if (bitmap) {
        paste_picture(target,bitmap,length,true);
        explicit_bzero(bitmap,length);
        free(bitmap);
      } else notify(T_files_invalid_image);
      return;
    }
    const char *encoded = clipboard_image(&length);
    if (encoded) { paste_picture(target,encoded,length,false); return; }
  }
  if (!clipboard_files_ready()) return;
  if (mode == PASTE_LINK && !clipboard_link_ready()) return;
  files->transfer_revision = clipboard_files.revision;
  enum Request batch = mode == PASTE_LINK ? BATCH_SYMLINK : clipboard_files.cut ? BATCH_MOVE : BATCH_COPY;
  bool keep_both = mode == PASTE_KEEP_BOTH;
  if (clipboard_files.group.count) {
    if (start_batch_at_mount(batch,clipboard_files.path,target,&clipboard_files.group,0,keep_both))
      files->batch_clipboard_cut = batch == BATCH_MOVE;
  } else if (mode != PASTE_NORMAL) {
    const char *path = clipboard_files.path, *slash = strrchr(path,'/');
    if (!slash || !slash[1]) { notify(T_files_io); return; }
    char directory[PATH_MAX];
    snprintf(directory,sizeof directory,"%.*s",slash == path ? 1 : (int)(slash-path),path);
    char *name = clipboard_files.path+(slash-path)+1;
    const struct Picked item = {.names=&name,.count=1};
    if (start_batch_at_mount(batch,directory,target,&item,0,keep_both))
      files->batch_clipboard_cut = batch == BATCH_MOVE;
  } else {
    enum Request request = clipboard_files.cut ? MOVE_ITEM : COPY_ITEM;
    start(request,clipboard_files.cut ? "move" : "copy",clipboard_files.path,target);
  }
}

static void transfer_tree_folder(const char *path, enum Request request) {
  const char *name = strrchr(path,'/');
  if (!name || !name[1]) return;
  char directory[PATH_MAX];
  snprintf(directory,sizeof directory,"%.*s",name == path ? 1 : (int)(name-path),path);
  char *item = (char *)name+1;
  const struct Picked selection = {.names=&item,.count=1};
  if (request == BATCH_COPY || request == BATCH_MOVE)
    choose_transfer_folder(request,directory,&selection);
  else start_batch(request,directory,NULL,&selection);
}

void files_folder_action(enum FolderAction action) {
  if (!files_folder_can(action)) return;
  if (workspace.menu_trash) {
    if (action != FOLDER_EMPTY_TRASH) trash_page(0);
    else if (files->view == TRASH) ask_empty_trash();
    else load_trash(0,true);
    return;
  }
  const char *path = workspace.menu_path;
  if (action == FOLDER_SVN) { svn_open(path); return; }
  if (action == FOLDER_GIT_STATUS) { git_view_open(path); return; }
  if (action == FOLDER_REFRESH && (workspace.menu_shortcut || workspace.menu_volume)) {
    queue_folder_refresh(path,NULL);
    return;
  }
  if (workspace.menu_volume && action != FOLDER_COPY_PATH) {
    if (action == FOLDER_UNMOUNT || action == FOLDER_VOLUME_USERS) {
      const struct Volume *volume = find_volume(volumes.items,volumes.count,workspace.menu_volume,path);
      if (action == FOLDER_UNMOUNT) ask_unmount(volume);
      else if (!open_volume_users(volume,false)) notify(volume ? T_files_io : T_io_gone);
    } else open_volume(workspace.menu_volume,path,action == FOLDER_TAB);
    return;
  }
  switch (action) {
  case FOLDER_OPEN: list(path,0); break;
  case FOLDER_TAB: new_tab(path); break;
  case FOLDER_PARENT: open_parent(path); break;
  case FOLDER_TERMINAL: terminal_open_directory(path); break;
  case FOLDER_SEARCH: search_form(path,workspace.menu_label); break;
  case FOLDER_TOGGLE: folder_toggle(workspace.menu_tree_index); break;
  case FOLDER_REFRESH: folder_load(workspace.menu_tree_index,workspace.menu_tree_index+1,0,true); break;
  case FOLDER_FAVORITE: change_favorite(path); break;
  case FOLDER_INFO: open_properties(path,workspace.menu_label,false); break;
  case FOLDER_DUPLICATE: case FOLDER_SYMLINK:
    transfer_tree_folder(path,action == FOLDER_SYMLINK ? BATCH_SYMLINK : BATCH_DUPLICATE);
    break;
  case FOLDER_COPY_TO: case FOLDER_MOVE_TO:
    transfer_tree_folder(path,action == FOLDER_COPY_TO ? BATCH_COPY : BATCH_MOVE);
    break;
  case FOLDER_ZIP_PACK: zip_change(path,false); break;
  case FOLDER_COPY_PATH: clipboard_copy(path); break;
  case FOLDER_NEW: case FOLDER_NEW_FILE: case FOLDER_RENAME:
    snprintf(files->selected_path,sizeof files->selected_path,"%s",path);
    snprintf(files->input,sizeof files->input,"%s",action==FOLDER_RENAME ? workspace.menu_label : "");
    files->form_return = files->view;
    files->view = action==FOLDER_RENAME ? RENAME : action==FOLDER_NEW_FILE ? NEW_FILE : NEW_FOLDER;
    desktop_discard_input();
    notify(0);
    break;
  case FOLDER_COPY: case FOLDER_CUT:
    prepare_transfer(path,workspace.menu_label,action==FOLDER_CUT);
    break;
  case FOLDER_PASTE: paste_into(path,PASTE_NORMAL); break;
  case FOLDER_PASTE_KEEP_BOTH: paste_into(path,PASTE_KEEP_BOTH); break;
  case FOLDER_PASTE_LINK: paste_into(path,PASTE_LINK); break;
  case FOLDER_TRASH:
    snprintf(files->selected_path,sizeof files->selected_path,"%s",path);
    files->transfer_revision = clipboard_files.revision;
    start(TRASH_ITEM,"trash",path,NULL);
    break;
  default: break;
  }
}

static const char *version_folder(char path[PATH_MAX]) {
  if (files->view == BROWSER && files->selection < 0 && !files->picked.count && *files->dir)
    return files->dir;
  if (selected_folder_path(path)) return path;
  if (files->view == SEARCH_RESULTS && one_selected() && files->selection < files->match_count &&
      files->matches[files->selection].kind == 'd') return files->matches[files->selection].path;
  return NULL;
}

static const char *selected_print_item(bool *relative) {
  const bool search=files->view==SEARCH_RESULTS;
  if (files->view==BROWSER && workspace.sidebar.kind!=SIDEBAR_NONE) return NULL;
  if (files->child>0 && !(search && files->request==SEARCH_FILES)) return NULL;
  const int row=files->selection;
  const char *name=NULL;
  *relative=false;
  if (files->view==TEXT || files->view==IMAGE || files->view==PREVIEW_ITEM || files->view==HEX_PREVIEW) {
    name=files->preview_path;
  } else if (one_selected()) {
    if (search && row<files->match_count && previewable(files->matches[row].kind)) {
      name=files->matches[row].path;
    } else if (files->view==BROWSER && row<files->count && previewable(files->entries[row].kind)) {
      name=files->entries[row].name;
      *relative=true;
    }
  }
  return name && print_view_path_supported(name) ? name : NULL;
}

static const char *selected_link(bool *relative) {
  bool search = files->view == SEARCH_RESULTS;
  if (files->child > 0 && !(search && files->request == SEARCH_FILES)) return NULL;
  *relative = false;
  if (files->view == PROPERTIES)
    return files->info->data && !files->info->trashed && files->info->kind == 'l' ? files->info->path : NULL;
  if (!one_selected()) return NULL;
  int row = files->selection;
  if (search && row < files->match_count && files->matches[row].kind == 'l')
    return files->matches[row].path;
  if (files->view == BROWSER && workspace.sidebar.kind == SIDEBAR_NONE &&
      row < files->count && files->entries[row].kind == 'l') {
    *relative = true;
    return files->entries[row].name;
  }
  return NULL;
}

static const struct UsageRankItem *selected_rank_item(void) {
  const struct FileInfo *info = files->info;
  if (files->view != PROPERTIES || !info || !info->show_rank || files->child > 0)
    return NULL;
  const struct UsageRank *rank = file_info_rank(info);
  return rank && rank->selected >= 0 && rank->selected < rank->count ? &rank->items[rank->selected] : NULL;
}

static const char *table_selected_cell(void) {
  const struct TablePreview *table = files->table_preview;
  if (!table || table->row < 0 || table->col < 0 || table->row >= table->rows ||
      table->col >= table->columns) return NULL;
  uint16_t offset = table->offsets[table->row][table->col];
  return offset && table->data[offset] ? table->data+offset : NULL;
}

static bool metadata_selection(enum FileAction action) {
  if (action == FILE_SELECT_DAY || action == FILE_SELECT_NEWER || action == FILE_SELECT_OLDER) return true;
  return action == FILE_SELECT_SIZE || action == FILE_SELECT_LARGER || action == FILE_SELECT_SMALLER;
}

static const char *kind_selection(enum FileAction action) {
  switch (action) {
    case FILE_SELECT_FILES: return "select-files";
    case FILE_SELECT_FOLDERS: return "select-folders";
    case FILE_SELECT_TODAY: return "select-today";
    case FILE_SELECT_YESTERDAY: return "select-yesterday";
    case FILE_SELECT_THIS_WEEK: return "select-thisweek";
    case FILE_SELECT_LAST_WEEK: return "select-lastweek";
    case FILE_SELECT_THIS_MONTH: return "select-thismonth";
    case FILE_SELECT_LAST_MONTH: return "select-lastmonth";
    case FILE_SELECT_EMPTY: return "select-empty";
    case FILE_SELECT_HIDDEN: return "select-hidden";
    case FILE_SELECT_NOEXT: return "select-noext";
    case FILE_SELECT_LINKS: return "select-links";
    default: return NULL;
  }
}

static bool related_selection(enum FileAction action) {
  return action == FILE_SELECT_EXTENSION || action == FILE_SELECT_CATEGORY ||
         metadata_selection(action) || action == FILE_SELECT_STEM;
}

bool files_can_transfer(enum FileAction action) {
  if (!files || files->confirmation || files->view == OPEN_WITH) return false;
  if (action == FILE_OPEN_FOLDER_TAB) return tab_count < FILE_TABS && files_open_folder_tab(false);
  if (action == FILE_OPEN_ENTRY || action == FILE_PREVIEW_ENTRY)
    return files->child <= 0 && one_selected() &&
           ((files->view == BROWSER && files->selection < files->count) ||
            (files->view == SEARCH_RESULTS && files->selection < files->match_count));
  if (action == FILE_CREATE_MANIFEST) {
    if (files->view != BROWSER || files->child > 0 || files->dir[0] != '/') return false;
    if (files->picked.count) return true;
    int row = files->selection;
    return row >= 0 && row < files->count && (files->entries[row].kind == 'd' || files->entries[row].kind == 'f');
  }
  if (action == FILE_COPY_TO || action == FILE_MOVE_TO)
    return files->view == BROWSER && files->child <= 0 && files->dir[0] == '/' &&
           (files->picked.count || (files->selection >= 0 && files->selection < files->count));
  if (action == FILE_SHOW_LINK_TARGET) {
    bool relative;
    return selected_link(&relative) != NULL;
  }
  if (action == FILE_PRINT) {
    bool relative;
    return selected_print_item(&relative) != NULL;
  }
  if (action == FILE_GIT_STATUS || action == FILE_SVN) {
    char path[PATH_MAX];
    return version_folder(path) != NULL;
  }
  if (action == FILE_UNDO_RENAME || action == FILE_REDO_RENAME) return files->view == BROWSER && files->child <= 0 && *files->dir;
  if (files->view == IMAGE)
    return action == FILE_COPY && files->child <= 0 && files->preview_path && *files->preview_path;
  if (files->view == HEX_PREVIEW)
    return action == FILE_COPY && files->child <= 0 && files->hex.ready && files->hex.count && !files->hex.editing;
  if (files->view == TABLE_VIEW)
    return action == FILE_COPY && files->child <= 0 && table_selected_cell();
  if (files->view == PROPERTIES && files->info->comparison.open) {
    const struct TextComparison *text = text_comparison();
    return action == FILE_COPY && text && text->count && files->child <= 0;
  }
  if (files->view == PROPERTIES && files->info->users_open)
    return action == FILE_COPY && selected_file_user()!=NULL;
  if (files->view == PROPERTIES && files->info->show_rank)
    return action == FILE_COPY && selected_rank_item() != NULL;
  if (action == FILE_RESTORE) return can_restore();
  if (action == FILE_RESTORE_TO) return can_restore_to();
  if (files->view == PROPERTIES && files->info->checksum_open) return action == FILE_COPY && checksum_ready();
  if (files->view == SEARCH_RESULTS && (action == FILE_COPY || action == FILE_CUT))
    return one_selected() && files->selection < files->match_count &&
           (files->child <= 0 || files->request == SEARCH_FILES);
  if (action == FILE_NEW_FILE) return files->view == BROWSER && files->child <= 0 && *files->dir;
  if (action == FILE_SELECT_HIDDEN && !files->show_hidden) return false;
  if (kind_selection(action))
    return files->view == BROWSER && files->child <= 0 && files->total;
  if (related_selection(action)) {
    if (files->view != BROWSER || files->child > 0 || !one_selected() || files->selection >= files->count)
      return false;
    const struct Entry *entry = &files->entries[files->selection];
    const char *dot = strrchr(entry->name,'.');
    return entry->kind == 'f' && (metadata_selection(action) || action == FILE_SELECT_STEM || (dot && dot != entry->name && dot[1]));
  }
  if (action == FILE_SELECT_NONE)
    return files->child <= 0 && (files->view == BROWSER || files->view == TRASH) && files->picked.count;
  if (action == FILE_SELECT_ALL || action == FILE_SELECT_INVERT)
    return files->child <= 0 && files->total &&
           (files->view == BROWSER || (files_in_trash() && workspace.trash_api >= TRASH_MULTIPLE));
  if (action == FILE_RENAME)
    return files->view == BROWSER && files->child <= 0 && (files->picked.count > 1 || one_selected());
  if (action == FILE_FAVORITE) {
    char path[PATH_MAX];
    return favorite_available() && selected_folder_path(path);
  }
  if (action == FILE_INFO) {
    if ((files->view == BROWSER || files->view == TRASH) && files->picked.count > 1)
      return files->child <= 0;
    if (!one_selected()) return false;
    if (files->view == SEARCH_RESULTS)
      return files->selection < files->match_count && (files->child <= 0 || files->request == SEARCH_FILES);
    return files->child <= 0 && files->selection < files->count &&
           (files->view == BROWSER || files->view == TRASH);
  }
  if (action == FILE_TAGS) {
    if (files->view == BROWSER && files->picked.count > 1)
      return files->child <= 0 && *files->dir;
    if (!one_selected()) return false;
    int row = files->selection;
    if (files->view == SEARCH_RESULTS)
      return files->child <= 0 && row < files->match_count &&
             (files->matches[row].kind == 'd' || files->matches[row].kind == 'f');
    return files->view == BROWSER && files->child <= 0 && row < files->count &&
           (files->entries[row].kind == 'd' || files->entries[row].kind == 'f');
  }
  if (action == FILE_OPEN_WITH) {
    if (!one_selected()) return false;
    const int row = files->selection;
    if (files->view == SEARCH_RESULTS)
      return row < files->match_count && (files->child <= 0 || files->request == SEARCH_FILES) &&
             previewable(files->matches[row].kind);
    return files->view == BROWSER && files->child <= 0 && row < files->count &&
           previewable(files->entries[row].kind);
  }
  if (action == FILE_ZIP_PACK || action == FILE_ZIP_UNPACK) {
    if (action == FILE_ZIP_PACK && files->view == BROWSER && files->picked.count > 1)
      return files->child <= 0 && *files->dir;
    if (!one_selected() || files->child > 0) return false;
    bool search = files->view == SEARCH_RESULTS;
    if ((!search && files->view != BROWSER) ||
        files->selection >= (search ? files->match_count : files->count)) return false;
    const struct Found *item = search ? &files->matches[files->selection] : NULL;
    const char *name = search ? item->path : files->entries[files->selection].name;
    char kind = search ? item->kind : files->entries[files->selection].kind;
    return action == FILE_ZIP_UNPACK ? kind=='f' && archive_name(name) : kind && strchr("dfl",kind);
  }
  if (files->view != BROWSER || files->child > 0 || !*files->dir) return false;
  if (action == FILE_PASTE) return clipboard_ready();
  if (action == FILE_PASTE_KEEP_BOTH) return clipboard_files_ready();
  if (action == FILE_PASTE_LINK) return clipboard_link_ready();
  return files->picked.count || files->selection >= 0;
}

void files_clear_transfer(void) {
  clipboard_clear_files();
}

void files_transfer(enum FileAction action) {
  if (!files_can_transfer(action)) return;
  if (action == FILE_OPEN_FOLDER_TAB) {
    files_open_folder_tab(true);
    return;
  }
  if (action == FILE_OPEN_ENTRY || action == FILE_PREVIEW_ENTRY) {
    if (files->view == SEARCH_RESULTS) open_match(action == FILE_PREVIEW_ENTRY ? SEARCH_PEEK : SEARCH_OPEN);
    else open_entry_at(files->selection,action == FILE_PREVIEW_ENTRY);
    return;
  }
  if (action == FILE_COPY_TO || action == FILE_MOVE_TO) {
    enum Request request = action == FILE_COPY_TO ? BATCH_COPY : BATCH_MOVE;
    if (files->picked.count) choose_transfer_folder(request,files->dir,&files->picked);
    else {
      char *name = files->entries[files->selection].name;
      const struct Picked item = {.names=&name,.count=1};
      choose_transfer_folder(request,files->dir,&item);
    }
    return;
  }
  if (action == FILE_SHOW_LINK_TARGET) {
    if (files->view == SEARCH_RESULTS) { open_match(SEARCH_LINK_TARGET); return; }
    char path[PATH_MAX];
    bool relative;
    const char *link = selected_link(&relative);
    if (!link) return;
    if (relative && !make_path(link,path,sizeof path)) notify(T_files_invalid);
    else start(RESOLVE_LINK_TARGET,"resolve-link",relative ? path : link,NULL);
    return;
  }
  if (action == FILE_GROUP_SELECTION) {
    begin_form(GROUP_FOLDER);
    return;
  }
  if (action == FILE_PRINT) {
    char path[PATH_MAX];
    bool relative;
    const char *item=selected_print_item(&relative);
    if (!item || (relative && !make_path(item,path,sizeof path))) return;
    if (!print_view_open_path(relative ? path : item)) notify(T_print_stage_failed);
    return;
  }
  if (action == FILE_GIT_STATUS || action == FILE_SVN) {
    char path[PATH_MAX];
    const char *directory = version_folder(path);
    if (directory) { if (action == FILE_SVN) svn_open(directory); else git_view_open(directory); }
    return;
  }
  if (action == FILE_UNDO_RENAME || action == FILE_REDO_RENAME) {
    files->redo_rename = action == FILE_REDO_RENAME;
    start(RENAME_HISTORY_STATUS,files->redo_rename ? "rename-redo-status" : "rename-undo-status",files->dir,NULL);
    return;
  }
  if (files->view == IMAGE) {
    prepare_transfer(files->preview_path,files->preview_label,false);
    return;
  }
  if (files->view == TABLE_VIEW) {
    const char *cell = table_selected_cell();
    if (cell) clipboard_copy(cell);
    return;
  }
  if (files->view == SEARCH_RESULTS && (action == FILE_COPY || action == FILE_CUT)) {
    const struct Found *item = &files->matches[files->selection];
    prepare_transfer(item->path,item->name,action == FILE_CUT);
    return;
  }
  if (files->view == HEX_PREVIEW) {
    static const char digits[] = "0123456789abcdef";
    char text[3*HEX_BYTES], *out = text;
    for (size_t i=0;i<files->hex.count;++i) {
      if (i) *out++ = i%16 == 0 ? '\n' : ' ';
      unsigned value = files->hex.data[i];
      *out++ = digits[value>>4];
      *out++ = digits[value&15];
    }
    *out = 0;
    clipboard_copy(text);
    notify(T_files_hex_copied);
    return;
  }
  if (action == FILE_RESTORE) { restore_entry(); return; }
  if (action == FILE_RESTORE_TO) { choose_restore_folder(); return; }
  if (text_comparison()) {
    clipboard_copy(text_comparison()->patch);
    notify(T_files_diff_copied);
    return;
  }
  if (files->view == PROPERTIES && files->info->users_open) {
    const struct FileUser *row = selected_file_user();
    if (row) {
      char text[224];
      snprintf(text,sizeof text,"%" PRIu64 "\t%s",row->pid,row->name);
      clipboard_copy(text);
    }
    return;
  }
  if (files->view == PROPERTIES && files->info->checksum_open) {
    clipboard_copy(files->info->checksum);
    notify(T_files_checksum_copied);
    return;
  }
  if (action == FILE_COPY) {
    const struct UsageRankItem *copy = selected_rank_item();
    if (copy) {
      char path[PATH_MAX];
      if (path_in(files->info->path,copy->name,path,sizeof path)) clipboard_copy(path);
      return;
    }
  }
  if (action == FILE_NEW_FILE) { begin_form(NEW_FILE); return; }
  if (related_selection(action) ||
      kind_selection(action)) {
    const char *operation = action == FILE_SELECT_EXTENSION ? "select-extension" :
                            action == FILE_SELECT_CATEGORY ? "select-category" :
                            action == FILE_SELECT_NEWER ? "select-newer" :
                            action == FILE_SELECT_OLDER ? "select-older" :
                            action == FILE_SELECT_DAY ? "select-day" :
                            action == FILE_SELECT_LARGER ? "select-larger" :
                            action == FILE_SELECT_SMALLER ? "select-smaller" :
                            action == FILE_SELECT_SIZE ? "select-size" :
                            action == FILE_SELECT_STEM ? "select-stem" :
                            kind_selection(action);
    const char *anchor = (related_selection(action))
                         ? files->entries[files->selection].name : NULL;
    if (start_ordered(SELECT_NAMES,operation,files->dir,anchor,NULL,listing_options(files->order)))
      prepare_selection_request();
    return;
  }
  if (action == FILE_SELECT_ALL) { select_names(NULL,NULL); return; }
  if (action == FILE_SELECT_INVERT) { invert_selection(); return; }
  if (action == FILE_SELECT_NONE) {
    clear_selection();
    files->batch_report = false;
    notify(0);
    return;
  }
  if (action == FILE_RENAME) {
    if (files->picked.count > 1) begin_batch_rename();
    else begin_form(RENAME);
    return;
  }
  if (action == FILE_FAVORITE) {
    char path[PATH_MAX];
    if (selected_folder_path(path)) change_favorite(path);
    return;
  }
  if (action == FILE_INFO) { files_show_info(); return; }
  if (action == FILE_TAGS) {
    if (files->view == BROWSER && files->picked.count > 1) {
      open_batch_tags();
    } else if (files->view == SEARCH_RESULTS) {
      const struct Found *item = &files->matches[files->selection];
      open_tag_editor(item->path,item->name);
    } else {
      const struct Entry *entry = &files->entries[files->selection];
      char path[PATH_MAX];
      if (make_path(entry->name,path,sizeof path)) open_tag_editor(path,entry->label);
    }
    return;
  }
  if (action == FILE_OPEN_WITH) {
    if (files->view == SEARCH_RESULTS) open_match(SEARCH_OPEN_WITH);
    else {
      const struct Entry *entry = &files->entries[files->selection];
      char path[PATH_MAX];
      if (make_path(entry->name,path,sizeof path)) start_open_with(path,entry->label,false);
    }
    return;
  }
  if (action == FILE_ZIP_PACK || action == FILE_ZIP_UNPACK) {
    bool unpack = action == FILE_ZIP_UNPACK;
    if (!unpack && files->view == BROWSER && files->picked.count > 1) zip_selection();
    else if (files->view == SEARCH_RESULTS) zip_change(files->matches[files->selection].path,unpack);
    else {
      char path[PATH_MAX];
      if (make_path(files->entries[files->selection].name,path,sizeof path)) zip_change(path,unpack);
    }
    return;
  }
  if (action == FILE_CREATE_MANIFEST) { create_manifest(); return; }
  switch (action) {
  case FILE_PASTE: paste_into(files->dir,PASTE_NORMAL); return;
  case FILE_PASTE_KEEP_BOTH: paste_into(files->dir,PASTE_KEEP_BOTH); return;
  case FILE_PASTE_LINK: paste_into(files->dir,PASTE_LINK); return;
  default: break;
  }
  if (action == FILE_DUPLICATE || action == FILE_SYMLINK) {
    char *name = files->selection >= 0 ? files->entries[files->selection].name : NULL;
    const struct Picked visible = {.names=&name,.count=1};
    enum Request request = action == FILE_SYMLINK ? BATCH_SYMLINK : BATCH_DUPLICATE;
    start_batch(request,files->dir,NULL,files->picked.count ? &files->picked : &visible);
    return;
  }
  if (files->picked.count > 1 || files->selection < 0) {
    if (action == FILE_TRASH) start_batch(BATCH_TRASH,files->dir,NULL,&files->picked);
    else prepare_group(action == FILE_CUT);
    return;
  }
  const struct Entry *entry = &files->entries[files->selection];
  char path[PATH_MAX];
  if (!make_path(entry->name,path,sizeof path)) return;
  if (action == FILE_TRASH) {
    snprintf(files->selected_path,sizeof files->selected_path,"%s",path);
    files->transfer_revision = clipboard_files.revision;
    start(TRASH_ITEM, "trash", path, NULL);
    return;
  }
  prepare_transfer(path,entry->label,action==FILE_CUT);
}

static struct ControlRect navigation_button(int left,enum NavigationButton index) {
  return (struct ControlRect){left+2*FILE_TOOL_STEP+8+28*index,BROWSER_PATH_Y,28,BROWSER_PATH_HEIGHT};
}
static struct ControlRect favorite_button(int w) {
  return (struct ControlRect){content_left(w)+(content_left(w)>12 ? 0 : 3*FILE_TOOL_STEP),BROWSER_OPTIONS_Y,32,32};
}
static struct ControlRect hidden_button(int w,bool pinned) {
  return (struct ControlRect){favorite_button(w).x+(pinned ? FILE_TOOL_STEP : 0),BROWSER_OPTIONS_Y,32,32};
}
static bool favorite_current(void) {
  return files->view == BROWSER && files->dir[1] && favorite_available() &&
         (!workspace.home || strcmp(files->dir,workspace.home));
}
static struct ControlRect location_button(int w,int left,bool pinned) {
  (void)pinned;
  int start = navigation_button(left,NAV_PARENT).x+32;
  int end = w-12-3*FILE_TOOL_STEP-6;
  return (struct ControlRect){start,BROWSER_PATH_Y,end-start,BROWSER_PATH_HEIGHT};
}

enum { PATH_SEGMENTS = 24, PATH_EDITOR_WIDTH = 32, PATH_MORE_WIDTH = 32, PATH_SEPARATOR = 10 };
struct PathButton { struct ControlRect box; struct PathEnd end; };
struct PathBar {
  struct ControlRect field, editor, more;
  struct PathButton buttons[PATH_SEGMENTS];
  size_t count;
};

static struct PathBar path_bar(int w,int left,bool pinned) {
  struct PathBar bar = {.field=location_button(w,left,pinned)};
  bar.editor = bar.field;
  if (bar.field.w < 120 || !path_ready()) return bar;
  int space = bar.field.w-PATH_EDITOR_WIDTH-8;
  struct PathEnd end = current_path_end();
  for (; bar.count < PATH_SEGMENTS; end = parent_path_end(end)) {
    int gap = bar.count ? PATH_SEPARATOR : 0;
    int reserve = end.raw > 1 ? PATH_MORE_WIDTH+PATH_SEPARATOR : 0;
    int available = space-gap-reserve;
    if (available < 30) break;
    char name[NAME*3];
    path_segment_name(end,name,true);
    int width = text_width(name)+16;
    if (width < 30) width = 30;
    if (width > 154) width = 154;
    if (width > available) {
      if (bar.count) break;
      width = available;
    }
    bar.buttons[bar.count++] = (struct PathButton){.box={0,bar.field.y+2,width,26},.end=end};
    space -= gap+width;
    if (end.raw == 1) break;
  }
  if (!bar.count) return bar;
  bar.editor = (struct ControlRect){bar.field.x+bar.field.w-PATH_EDITOR_WIDTH,
                                  bar.field.y,PATH_EDITOR_WIDTH,bar.field.h};
  int x = bar.field.x+4;
  if (bar.buttons[bar.count-1].end.raw > 1) {
    bar.more = (struct ControlRect){x,bar.field.y+2,PATH_MORE_WIDTH,26};
    x += PATH_MORE_WIDTH+PATH_SEPARATOR;
  }
  for (size_t index = bar.count; index > 0; --index) {
    struct ControlRect *box = &bar.buttons[index-1].box;
    box->x = x;
    x += box->w+PATH_SEPARATOR;
  }
  return bar;
}

static void draw_path_label(struct ControlRect box,const char *text,unsigned ink) {
  int marker = text_width(text) > box.w ? text_width("…") : 0;
  if (marker > box.w) return;
  row_label(box.x,box.y,box.w-marker,box.h,text,ink,1,false);
  if (marker) row_label(box.x+box.w-marker,box.y,marker,box.h,"…",ink,1,false);
}

static void draw_path_bar(int w,int left,bool pinned,bool busy) {
  struct PathBar bar = path_bar(w,left,pinned);
  struct ControlRect field = bar.field;
  control_field(field.x,field.y,field.w,field.h,false);
  if (!bar.count) {
    const char *title = *files->path_label ? files->path_label : tr(T_files_go_to_folder);
    draw_path_label((struct ControlRect){field.x+8,field.y,field.w-16,field.h},title,DIM);
    return;
  }
  if (bar.more.w) {
    linux_icon(IC_MORE,bar.more.x+7,bar.more.y+4,18,busy ? DIM : ACCENT,0);
    control_hint(bar.more,T_files_path_levels);
    linux_icon(IC_FORWARD,bar.more.x+bar.more.w,bar.more.y+7,PATH_SEPARATOR,DIM,0);
  }
  for (size_t i = 0; i < bar.count; ++i) {
    const struct PathButton *button = &bar.buttons[i];
    struct ControlRect box = button->box;
    char name[NAME*3];
    path_segment_name(button->end,name,true);
    if (i) linux_icon(IC_FORWARD,box.x+box.w,box.y+7,PATH_SEPARATOR,DIM,0);
    else if (!busy) control_row(box.x,box.y,box.w,box.h,true);
    unsigned ink = busy ? DIM : (i ? INK : ACCENT);
    draw_path_label((struct ControlRect){box.x+7,box.y,box.w-14,box.h},name,ink);
  }
  rect(bar.editor.x,field.y+6,1,field.h-12,LINE);
  linux_icon(IC_PATH_EDIT,bar.editor.x+8,bar.editor.y+8,18,busy ? DIM : ACCENT,0);
  control_hint(bar.editor,T_files_go_to_folder);
}

static bool path_bar_tap(int x,int y,int w,int left,bool pinned) {
  struct PathBar bar = path_bar(w,left,pinned);
  if (!control_contains(bar.field,x,y)) return false;
  if (files->child > 0) return true;
  if (control_contains(bar.more,x,y)) open_path_levels();
  else {
    for (size_t i = 1; i < bar.count; ++i) {
      if (!control_contains(bar.buttons[i].box,x,y)) continue;
      open_path_prefix(bar.buttons[i].end);
      return true;
    }
    files_location_open();
  }
  return true;
}

static void draw_path_levels(int w,int h) {
  control_detail_title(12,w-12,tr(T_files_path_levels), T_back);
  draw_path_label((struct ControlRect){18,44,w-36,26},files->path_label,DIM);
  struct ListView list = file_rows(w,h);
  files->levels.visible = (size_t)list.rows;
  size_t last = scroll_last(files->levels.count,files->levels.visible);
  if (files->levels.top > last) files->levels.top = last;
  struct PathEnd end = path_level(files->levels.top);
  for (int row = 0; row < list.rows && files->levels.top+(size_t)row < files->levels.count; ++row) {
    struct ControlRect box = list_view_row(list,row);
    size_t index = files->levels.top+(size_t)row;
    list_view_row_draw(box,index == files->levels.selected,index%2 != 0);
    linux_icon(IC_FOLDER,box.x+9,box.y+6,20,ACCENT,0);
    char name[NAME*3];
    path_segment_name(end,name,false);
    draw_path_label((struct ControlRect){box.x+38,box.y,box.w-68,box.h},name,INK);
    linux_icon(index ? IC_FORWARD : IC_CHECK,box.x+box.w-23,box.y+8,16,ACCENT,0);
    if (end.raw > 1) end = parent_path_end(end);
  }
  scroll_bar_draw(file_bar(w,h),&files->main_scroll);
}
static struct ControlRect browser_toolbar_button(int x) {
  return control_quick_button(x,BROWSER_TOOLBAR_Y);
}
static struct ControlRect create_entry_button(int left,bool folder) {
  return (struct ControlRect){left+(folder ? FILE_TOOL_STEP : 0),BROWSER_TOOLBAR_Y,FILE_TOOL_WIDTH,34};
}
static struct ControlRect transfer_button(int left,enum FileAction action) {
  return selection_button(left,3+action);
}
static struct ControlRect toolbar_end(int w,int offset) {
  return (struct ControlRect){w-12-FILE_TOOL_WIDTH-offset*FILE_TOOL_STEP,BROWSER_TOOLBAR_Y,FILE_TOOL_WIDTH,34};
}
static struct ControlRect refresh_button(int w) {
  return files->view==BROWSER ? toolbar_end(w,0) : browser_toolbar_button(w-52);
}
static struct ControlRect selection_mode_button(int w) {
  return files_in_trash() ? browser_toolbar_button(w-100) : toolbar_end(w,1);
}
static struct ControlRect recent_navigation(int w) {
  return content_left(w)>12 ? (struct ControlRect){12,75,content_left(w)-28,34} : narrow_option(1);
}
static struct ControlRect prefix_button(int w) { return toolbar_end(w,2); }

static void refresh_folder_view(void) {
  if (files->view == BROWSER) clear_thumbnails();
  workspace.favorites_checked = false;
  tree_changed();
  if (files->view == TRASH || *files->dir) page(files->start);
  else list(".",0);
}

static int last_row(void) {
  return max_top(files->count,files->visible);
}

static void scroll_zip_to(size_t goal) {
  struct ZipView *zip = files->zip;
  size_t visible = (size_t)(zip->visible > 0 ? zip->visible : 1);
  size_t last = scroll_last(zip->total,visible);
  if (goal > last) goal = last;
  if (files->child > 0 && files->request == ZIP_LIST) {
    files->scroll_pending = true;
    files->scroll_goal = goal;
  } else if (goal >= zip->first && goal-zip->first <= scroll_last((size_t)zip->count,visible)) {
    zip->top = (int)(goal-zip->first);
  } else if (files->child <= 0) {
    zip_list(goal);
  }
}

static void scroll_to(size_t goal) {
  scroll_bar_show(&files->main_scroll,hal.millis());
  struct DirectoryComparison *tree = directory_comparison();
  struct TextComparison *text = text_comparison();
  if (files->view == PATH_LEVELS) {
    size_t last = scroll_last(files->levels.count,files->levels.visible);
    files->levels.top = goal < last ? goal : last;
  } else if (files->view == HEX_PREVIEW) {
    size_t last = hex_last_row();
    files->hex.top = (int)(goal < last ? goal : last);
  } else if (files->view == TABLE_VIEW) {
    struct TablePreview *table = files->table_preview;
    size_t last = scroll_last((size_t)table->rows,(size_t)table->visible_rows);
    table->top = (int)(goal < last ? goal : last);
  } else if (tree) {
    size_t last = scroll_last((size_t)tree->count,(size_t)tree->visible);
    tree->top = (int)(goal < last ? goal : last);
  } else if (text) {
    size_t last = scroll_last(text->count,text->visible);
    text->top = goal < last ? goal : last;
  } else if (files->view == SAVED_SEARCHES) {
    struct SavedSearchList *saved = files->saved_searches;
    size_t last = scroll_last((size_t)saved->count,(size_t)saved->visible);
    saved->top = (int)(goal < last ? goal : last);
  } else if (files->view == RENAME_RESULTS) {
    struct RenameDraft *draft = files->rename_draft;
    size_t last = scroll_last((size_t)draft->count,(size_t)draft->visible);
    draft->top = (int)(goal < last ? goal : last);
  } else if (files->view == ZIP_CONTENT) {
    scroll_zip_to(goal);
  } else if (files->view == PROPERTIES) {
    size_t last = scroll_last((size_t)file_info_count(files->info),(size_t)files->info->visible);
    *file_info_top(files->info) = (int)(goal < last ? goal : last);
    if (files->info->show_rank && file_info_rank(files->info)) {
      struct UsageRank *rank = file_info_rank(files->info);
      if (rank->selected < rank->top || rank->selected-rank->top >= files->info->visible) rank->selected = -1;
    }
  } else if (files->view == SEARCH_RESULTS) {
    int top = (int)goal, last = max_top(files->match_count,files->visible);
    if (top > last) top = last;
    if (top != files->top) { files->top = top; files->selection = -1; }
  } else if (files->view == BROWSER || files->view == TRASH) {
    size_t visible = files->visible > 0 ? (size_t)files->visible : 1;
    size_t last = files->total > visible ? files->total-visible : 0;
    if (goal > last) goal = last;
    if (files->child > 0) {
      files->scroll_pending = true;
      files->scroll_goal = goal;
    } else if (goal >= files->start && goal-files->start <= (size_t)last_row()) {
      int top = (int)(goal-files->start);
      files->top = top;
    } else {
      page(goal);
    }
  }
  desktop_invalidate();
}

static bool file_pane(void) {
  if (files->confirmation) return false;
  if (directory_comparison()) return !files->notice;
  const struct TextComparison *text = text_comparison();
  if (text) return text->count != 0;
  return files->view == BROWSER || files->view == TRASH || files->view == SEARCH_RESULTS ||
         files->view == HEX_PREVIEW || files->view == TABLE_VIEW || files->view == PATH_LEVELS ||
         (files->view == PROPERTIES && (!files->info->editing_mode || files->info->choosing_group) && !files->info->checksum_open &&
          !files->info->comparison.open) ||
         files->view == ZIP_CONTENT || files->view == RENAME_RESULTS || files->view == SAVED_SEARCHES;
}
static bool tree_pane(int w) { return content_left(w) > 12 && (files->view == BROWSER || files->view == TRASH); }

static int sidebar_focus_row(void) {
  switch (workspace.sidebar.kind) {
  case SIDEBAR_TRASH: return SIDEBAR_TRASH_ROW;
  case SIDEBAR_TREE:
    if (workspace.sidebar.tree_index < workspace.tree_count)
      return tree_start()+workspace.sidebar.tree_index;
    break;
  case SIDEBAR_FAVORITE: {
    int index = favorite_index(workspace.sidebar.path);
    if (index >= 0) return index+1;
    break;
  }
  case SIDEBAR_VOLUME: {
    const struct Volume *volume = find_volume(volumes.items,volumes.count,workspace.sidebar.volume,workspace.sidebar.path);
    if (volume) return volume_start()+1+(int)(volume-volumes.items);
    break;
  }
  default: break;
  }
  return SIDEBAR_NO_ROW;
}

static bool sidebar_selectable(int row) {
  if (row == SIDEBAR_TRASH_ROW) return true;
  if (row < 0 || row >= sidebar_count()) return false;
  return (row > 0 && row < shortcut_rows()) || sidebar_volume(row) || sidebar_tree_row(row);
}
static void sidebar_reveal(int row,int height) {
  int visible = folder_rows(height).rows;
  if (row < 0 || !visible) return;
  int top = workspace.tree_top;
  if (row < top) top = row;
  else if (row >= top+visible) top = row-visible+1;
  workspace.tree_top = top;
  scroll_bar_show(&workspace.tree_scroll,hal.millis());
}
static void sidebar_focus_at(int row,int height) {
  if (!sidebar_selectable(row)) return;
  if (row == SIDEBAR_TRASH_ROW) workspace.sidebar.kind = SIDEBAR_TRASH;
  else if (sidebar_tree_row(row)) {
    workspace.sidebar.kind = SIDEBAR_TREE;
    workspace.sidebar.tree_index = row-tree_start();
  } else {
    const struct Volume *volume = sidebar_volume(row);
    workspace.sidebar.kind = volume ? SIDEBAR_VOLUME : SIDEBAR_FAVORITE;
    workspace.sidebar.volume = volume ? volume->id : 0;
    snprintf(workspace.sidebar.path,sizeof workspace.sidebar.path,"%s",
             volume ? volume->path : workspace.favorites[row-1].path);
  }
  sidebar_reveal(row,height);
  desktop_invalidate();
}
static int sidebar_current_folder(void) {
  if (files->view == TRASH) return SIDEBAR_TRASH_ROW;
  int favorite = favorite_index(files->dir);
  if (favorite >= 0) return favorite+1;
  for (int i = 0; i < volumes.count; ++i)
    if (!volumes.items[i].token && !strcmp(volumes.items[i].path,files->dir))
      return volume_start()+1+i;
  for (int i = 0; i < workspace.tree_count; ++i) {
    const char *path = tree_path(&workspace.tree[i]);
    if (path && !strcmp(path,files->dir)) return tree_start()+i;
  }
  return workspace.tree_count ? tree_start() : SIDEBAR_TRASH_ROW;
}
static void sidebar_direction(int row,bool right,int height) {
  int index = row-tree_start();
  if (index < 0 || index >= workspace.tree_count) return;
  const struct FolderNode *node = &workspace.tree[index];
  if (right && node->expanded) {
    if (index+1 < workspace.tree_count && workspace.tree[index+1].depth > node->depth)
      sidebar_focus_at(row+1,height);
  } else if (right || node->expanded) {
    if (files->child <= 0) folder_toggle(index);
  } else if (node->depth) {
    do --index; while (workspace.tree[index].depth >= node->depth);
    sidebar_focus_at(tree_start()+index,height);
  }
}
bool files_sidebar_focused(int width) {
  return files && !files->confirmation && tree_pane(width) && workspace.sidebar.kind != SIDEBAR_NONE;
}
bool files_sidebar_focus_rect(int width,int height,struct ControlRect *rect) {
  if (!files_sidebar_focused(width)) return false;
  int row = sidebar_focus_row();
  if (row == SIDEBAR_TRASH_ROW) {
    *rect = trash_navigation(width,height);
    return true;
  }
  struct ListView list = folder_rows(height);
  if (row < 0 || !list.rows) return false;
  sidebar_reveal(row,height);
  *rect = list_view_row(list,row-workspace.tree_top);
  return true;
}
void files_sidebar_action(enum FolderAction action,int width,int height) {
  struct ControlRect rect;
  int edge;
  if (!files_sidebar_focus_rect(width,height,&rect) ||
      !files_folder_context(rect.x+rect.w/2,rect.y+rect.h/2,width,height,&edge)) return;
  if (action == FOLDER_PASTE_KEEP_BOTH && !files_folder_can(action)) action = FOLDER_PASTE;
  files_folder_action(action);
}
static bool transfer_active(void);

bool files_sidebar_key(unsigned key,bool down,int width,int height) {
  if (!files || files->confirmation || !tree_pane(width) || !folder_rows(height).rows) return false;
  if (key == KEY_F6) {
    if (transfer_active() && files->progress.pausable) return false;
    if (down) {
      if (files_sidebar_focused(width)) {
        workspace.sidebar.kind = SIDEBAR_NONE;
        desktop_invalidate();
      } else {
        tree_roots();
        sidebar_focus_at(sidebar_current_folder(),height);
      }
    }
    return true;
  }
  if (!files_sidebar_focused(width)) return false;
  int row = sidebar_focus_row();
  switch (key) {
  case KEY_ESCAPE:
    if (down) {
      workspace.sidebar.kind = SIDEBAR_NONE;
      desktop_invalidate();
    }
    return true;
  case KEY_ENTER: case KEY_KP_ENTER:
    if (down && files->child <= 0 && sidebar_selectable(row)) sidebar_activate(row);
    return true;
  case KEY_SPACE:
    if (down && files->child <= 0 && row >= tree_start()) folder_toggle(row-tree_start());
    return true;
  case KEY_LEFT: case KEY_RIGHT:
    if (down) sidebar_direction(row,key == KEY_RIGHT,height);
    return true;
  case KEY_UP: case KEY_DOWN: case KEY_HOME: case KEY_END: case KEY_PAGEUP: case KEY_PAGEDOWN:
    if (down) {
      int last = sidebar_count()-1, page = folder_rows(height).rows;
      bool backward = key == KEY_UP || key == KEY_HOME || key == KEY_PAGEUP;
      int step = backward ? -1 : 1;
      if (row == SIDEBAR_NO_ROW) row = sidebar_current_folder();
      int next = key == KEY_HOME ? SIDEBAR_TRASH_ROW : key == KEY_END ? last :
                 row+step*((key == KEY_PAGEUP || key == KEY_PAGEDOWN) ? page : 1);
      if (next < SIDEBAR_TRASH_ROW) next = SIDEBAR_TRASH_ROW;
      if (next > last) next = last;
      while (next >= SIDEBAR_TRASH_ROW && next <= last && !sidebar_selectable(next)) next += step;
      if (sidebar_selectable(next)) sidebar_focus_at(next,height);
    }
    return true;
  default: return false;
  }
}

static void scroll_drag_to(size_t goal) {
  if (files->scroll_target == SCROLL_TREE) {
    workspace.tree_top = (int)goal;
    desktop_invalidate();
  } else {
    scroll_to(goal);
  }
}

static bool scrollbar_press(int x, int y, int w, int h) {
  struct ScrollBar bar = file_bar(w,h);
  enum ScrollTarget target = SCROLL_FILES;
  struct ScrollBarInput *input = &files->main_scroll;
  size_t first = files->view == SEARCH_RESULTS ? (size_t)files->top : files->start+(size_t)files->top;
  struct DirectoryComparison *tree = directory_comparison();
  const struct TextComparison *text = text_comparison();
  if (tree) first = (size_t)tree->top;
  else if (text) first = text->top;
  else if (files->view == PROPERTIES) first = (size_t)*file_info_top(files->info);
  if (files->view == ZIP_CONTENT) first = files->zip->first+(size_t)files->zip->top;
  if (files->view == RENAME_RESULTS) first = (size_t)files->rename_draft->top;
  if (files->view == SAVED_SEARCHES) first = (size_t)files->saved_searches->top;
  if (files->view == HEX_PREVIEW) first = (size_t)files->hex.top;
  if (files->view == TABLE_VIEW) first = (size_t)files->table_preview->top;
  if (files->view == PATH_LEVELS) first = files->levels.top;
  if (tree_pane(w) && x < content_left(w)) {
    bar = folder_bar(folder_rows(h));
    target = SCROLL_TREE;
    input = &workspace.tree_scroll;
    first = (size_t)workspace.tree_top;
  }
  size_t goal = first;
  if (!scroll_bar_press(bar,input,x,y,hal.millis(),&goal)) return false;
  files->scroll_target = target;
  if (goal != first) scroll_drag_to(goal);
  desktop_invalidate();
  return true;
}

bool files_scroll_motion(int y, bool down, int w, int h) {
  if (!files || files->scroll_target == SCROLL_NONE) return false;
  bool tree = files->scroll_target == SCROLL_TREE;
  struct ScrollBarInput *input = tree ? &workspace.tree_scroll : &files->main_scroll;
  if (window_focus() != WIN_FILES || !file_pane()) {
    input->dragging = false;
    files->scroll_target = SCROLL_NONE;
    return false;
  }
  size_t goal = 0;
  struct ScrollBar bar = tree ? folder_bar(folder_rows(h)) : file_bar(w,h);
  if (scroll_bar_motion(bar,input,y,down,hal.millis(),&goal)) scroll_drag_to(goal);
  if (!down) {
    files->scroll_target = SCROLL_NONE;
    desktop_invalidate();
  }
  return true;
}

void files_scroll_hover(int x, int y, int w, int h) {
  if (!files || !file_pane()) return;
  uint64_t now = hal.millis();
  bool tree = tree_pane(w) && x < content_left(w);
  bool changed = tree ? scroll_bar_hover(folder_bar(folder_rows(h)),&workspace.tree_scroll,x,y,now) :
                        scroll_bar_hover(file_bar(w,h),&files->main_scroll,x,y,now);
  if (changed) desktop_invalidate();
}

void files_scroll_tick(uint64_t now) {
  if (!files) return;
  bool tree = scroll_bar_tick(&workspace.tree_scroll,now);
  bool main = scroll_bar_tick(&files->main_scroll,now);
  if ((tree || main) && file_pane() && window_content_visible(WIN_FILES)) desktop_invalidate();
  drag_scroll_tick(now);
}

void files_scroll_at(int x, int y, int w, int h, int lines) {
  if (!files || files->confirmation) return;
  if (tree_pane(w) && hit(x,y,12,100,content_left(w)-24,folder_rows(h).area.h)) {
    size_t last = scroll_last((size_t)sidebar_count(),(size_t)folder_rows(h).rows);
    workspace.tree_top = (int)scroll_step((size_t)workspace.tree_top,last,lines);
    scroll_bar_show(&workspace.tree_scroll,hal.millis());
    desktop_invalidate();
  } else {
    files_scroll(lines*file_items(w,h).columns);
  }
}

void files_scroll(int lines) {
  if (!files || files->confirmation || !lines || (files->child > 0 && files->view != SEARCH_RESULTS &&
      files->view != PROPERTIES && files->view != ZIP_CONTENT && files->view != RENAME_RESULTS)) return;
  struct DirectoryComparison *tree = directory_comparison();
  const struct TextComparison *text = text_comparison();
  if (files->view == PATH_LEVELS) {
    size_t last = scroll_last(files->levels.count,files->levels.visible);
    scroll_to(scroll_step(files->levels.top,last,lines));
  } else if (tree && !files->notice) {
    size_t last = scroll_last((size_t)tree->count,(size_t)tree->visible);
    scroll_to(scroll_step((size_t)tree->top,last,lines));
  } else if (text && text->count) {
    scroll_to(scroll_step(text->top,scroll_last(text->count,text->visible),lines));
  } else if (files->view == SAVED_SEARCHES) {
    const struct SavedSearchList *saved = files->saved_searches;
    size_t last = scroll_last((size_t)saved->count,(size_t)saved->visible);
    scroll_to(scroll_step((size_t)saved->top,last,lines));
  } else if (files->view == RENAME_RESULTS) {
    struct RenameDraft *draft = files->rename_draft;
    size_t last = scroll_last((size_t)draft->count,(size_t)draft->visible);
    scroll_to(scroll_step((size_t)draft->top,last,lines));
  } else if (files->view == HEX_PREVIEW) {
    scroll_to(scroll_step((size_t)files->hex.top,hex_last_row(),lines));
  } else if (files->view == TEXT) {
    files->text_scroll += 20 * lines;
    if (files->text_scroll > files->text_end) files->text_scroll = files->text_end;
    if (files->text_scroll < 0) files->text_scroll = 0;
    desktop_invalidate();
  } else if (files->view == TABLE_VIEW) {
    const struct TablePreview *table = files->table_preview;
    size_t last = scroll_last((size_t)table->rows,(size_t)table->visible_rows);
    scroll_to(scroll_step((size_t)table->top,last,lines));
  } else if (files->view == PROPERTIES && file_pane()) {
    size_t last = scroll_last((size_t)file_info_count(files->info),(size_t)files->info->visible);
    scroll_to(scroll_step((size_t)*file_info_top(files->info),last,lines));
  } else if (files->view == ZIP_CONTENT) {
    const struct ZipView *zip = files->zip;
    size_t first = files->scroll_pending ? files->scroll_goal : zip->first+(size_t)zip->top;
    size_t last = scroll_last(zip->total,(size_t)zip->visible);
    scroll_to(scroll_step(first,last,lines));
  } else if (file_pane()) {
    bool search = files->view == SEARCH_RESULTS;
    size_t first = (search ? 0 : files->start)+(size_t)files->top;
    size_t visible = files->visible > 0 ? (size_t)files->visible : 1;
    size_t count = search ? (size_t)files->match_count : files->total;
    scroll_to(scroll_step(first,scroll_last(count,visible),lines));
  }
}

static void selected_zip_action(void) {
  if (files_can_transfer(FILE_ZIP_UNPACK)) {
    if (files->view == SEARCH_RESULTS) open_match(SEARCH_OPEN);
    else open_entry_at(files->selection,false);
  } else {
    files_transfer(FILE_ZIP_PACK);
  }
}

static void search_tap(int x, int y, int w, int h) {
  if (can_sort_search(w)) {
    for (size_t i = 0; i < sizeof search_sort_buttons/sizeof *search_sort_buttons; ++i) {
      if (!control_contains(search_sort_button(i,w),x,y)) continue;
      if (start_sorted_search(search_sort_buttons[i].column)) show_matches(false);
      return;
    }
  }
  if (control_contains(file_view_back,x,y)) search_action(SEARCH_BACK);
  else if (files->recent_results && control_contains(recent_clear_button(w),x,y)) {
    if (files->child <= 0) start(RECENT_CLEAR,"recent-clear","--yes",NULL);
  } else if (!files->recent_results && control_contains(result_search_button(w),x,y)) {
    if (files->child > 0 && !files->search_stopped) search_action(SEARCH_STAY);
    else if (files->child <= 0) files_find();
  } else if (files->child <= 0 && !files->recent_results && !files->tag_search_results &&
             *files->search_query && control_contains(save_search_button(w),x,y)) {
    save_search_form();
  } else if (files->selection >= 0 && control_contains(selection_button(12,0),x,y)) open_match(SEARCH_OPEN);
  else if (files->selection >= 0 && control_contains(selection_button(12,1),x,y)) open_match(SEARCH_LOCATE);
  else if (control_contains(selection_info_button(w,false),x,y)) files_show_info();
  else if (control_contains(selection_info_button(w,true),x,y)) selected_zip_action();
  else {
    int row = list_view_hit(file_rows(w,h),x,y), index = files->top+row;
    if (row >= 0 && index < files->match_count) {
      uint64_t now = hal.millis();
      if (files->selection == index && now-files->last_pick < 450) open_match(SEARCH_OPEN);
      else { files->selection = index; files->last_pick = now; }
      desktop_invalidate();
    }
  }
}

static void saved_search_tap(int x,int y,int w,int h) {
  if (control_contains(control_detail_back(12),x,y)) { close_saved_searches(); return; }
  if (files->child > 0) return;
  if (control_contains(refresh_button(w),x,y)) {
    start(SAVED_SEARCH_LIST,"saved-search-list",NULL,NULL);
    return;
  }
  struct SavedSearchList *list = files->saved_searches;
  if (list->selected >= 0) {
    const char *name = list->entries[list->selected].name;
    if (control_contains(saved_search_action(w,h,true),x,y)) { run_saved_search(name); return; }
    if (control_contains(saved_search_action(w,h,false),x,y)) {
      start(SAVED_SEARCH_REMOVE,"saved-search-remove",name,NULL);
      return;
    }
  }
  int row = list_view_hit(file_rows(w,h),x,y), index = list->top+row;
  if (row < 0 || index >= list->count) return;
  uint64_t now = hal.millis();
  if (list->selected == index && now-files->last_pick < 450)
    run_saved_search(list->entries[index].name);
  else {
    list->selected = index;
    files->last_pick = now;
    desktop_invalidate();
  }
}

static void saved_search_key(unsigned key) {
  if (key == KEY_ESCAPE || key == KEY_BACKSPACE) { close_saved_searches(); return; }
  if (files->child > 0) return;
  struct SavedSearchList *list = files->saved_searches;
  if (key == KEY_F5) { start(SAVED_SEARCH_LIST,"saved-search-list",NULL,NULL); return; }
  if (key == KEY_ENTER || key == KEY_KP_ENTER) {
    if (list->selected >= 0) run_saved_search(list->entries[list->selected].name);
    return;
  }
  int selection = list->selected;
  switch (key) {
  case KEY_UP: selection--; break;
  case KEY_DOWN: selection++; break;
  case KEY_PAGEUP: selection -= list->visible; break;
  case KEY_PAGEDOWN: selection += list->visible; break;
  case KEY_HOME: selection = 0; break;
  case KEY_END: selection = list->count-1; break;
  default: return;
  }
  if (!list->count) return;
  list->selected = selection < 0 ? 0 : selection >= list->count ? list->count-1 : selection;
  if (list->selected < list->top) scroll_to((size_t)list->selected);
  else if (list->visible && list->selected >= list->top+list->visible)
    scroll_to((size_t)(list->selected-list->visible+1));
  desktop_invalidate();
}

static struct ControlRect rank_action(struct ControlRect row) {
  return (struct ControlRect){row.x+row.w-34,row.y+6,30,32};
}
static struct ControlRect rank_measure_action(struct ControlRect row) {
  struct ControlRect action = rank_action(row);
  action.x -= action.w+6;
  return action;
}

static void open_usage_group(int index) {
  struct UsageGroups *groups = file_info_groups(files->info);
  if (!groups || index < 0 || index >= groups->buckets.count ||
      !groups->files[index] || !groups->files[index]->count) return;
  groups->selected = index;
  groups->open = true;
  show_usage_rank(true);
}

static void choose_usage_rank(enum UsageTab tab) {
  struct FileInfo *info = files->info;
  if (files->child > 0 || info->usage_tab == tab) return;
  if (tab == USAGE_DUPLICATES && !info->duplicates) {
    info->duplicates = calloc(1,sizeof *info->duplicates);
    if (!info->duplicates) { notify(T_files_io); return; }
    info->duplicates->selected = -1;
  }
  info->usage_tab = tab;
  show_usage_rank(true);
  if (tab == USAGE_DUPLICATES && !info->duplicates_ready) scan_duplicates();
}

static void activate_usage_item(const struct UsageRankItem *item,bool measure) {
  if (files->child > 0) return;
  char path[PATH_MAX];
  if (!path_in(files->info->path,item->name,path,sizeof path)) return;
  if (measure) {
    if (files->info->usage_tab == USAGE_EMPTY) {
      clipboard_copy(path);
    } else if (item->kind == 'd') {
      if (files_open_target(path,true)) files->auto_measure = true;
    } else if (files->info->usage_tab != USAGE_DIRECT) files_reveal(path);
  } else if (item->kind == 'd') new_tab(path);
  else clipboard_copy(path);
}

static void tap_usage_rank(int x,int y,int w,int h) {
  int tabs = usage_tabs(files->info);
  const struct UsageTabLayout layout = usage_tab_layout(files->info,w);
  if (tabs > 1) {
    for (int tab = 0; tab < tabs; ++tab) {
      if (control_contains(layout.choices[tab],x,y)) {
        choose_usage_rank(usage_tab_at(files->info,tab));
        return;
      }
    }
  }
  struct ListView list = info_list(w,h);
  int row = list_view_hit(list,x,y);
  if (row < 0) return;
  struct UsageRank *rank = file_info_rank(files->info);
  if (!rank) {
    open_usage_group(*file_info_top(files->info)+row);
    return;
  }
  if (rank->top+row >= rank->count) return;
  const struct UsageRankItem *item = &rank->items[rank->top+row];
  struct ControlRect bounds = list_view_row(list,row);
  bool secondary = control_contains(rank_measure_action(bounds),x,y);
  bool primary = control_contains(rank_action(bounds),x,y);
  if (item->kind != 'd' && !primary && files->info->usage_tab == USAGE_DIRECT) return;
  rank->selected = rank->top+row;
  if (item->kind == 'd' || primary || secondary) activate_usage_item(item,secondary);
  desktop_invalidate();
}

static void select_usage_item(int step) {
  struct FileInfo *info = files->info;
  struct UsageRank *rank = file_info_rank(info);
  int *selected = rank ? &rank->selected : &file_info_groups(info)->selected;
  int top = *file_info_top(info);
  int row = *selected < 0 ? top : *selected+step;
  if (row < 0 || row >= file_info_count(info)) return;
  *selected = row;
  if (row < top) scroll_to((size_t)row);
  else if (info->visible && row-top >= info->visible) scroll_to((size_t)(row-info->visible+1));
  desktop_invalidate();
}

static int empty_trash_width(void) { return label_button_width(tr(T_files_empty_trash),148); }

static struct ControlRect rename_mode_rect(int w,int mode) {
  int columns = rename_columns(w), row = mode/columns;
  int step = (w-30)/(row ? RENAME_MODES-columns : columns);
  return (struct ControlRect){18+(mode%columns)*step,45+row*36,step-6,32};
}

static struct ControlRect rename_button(int w,int h,bool primary) {
  unsigned caption = primary ? (files->view == RENAME_FORM ? T_files_batch_preview : T_files_rename) : T_back;
  int width = label_button_width(tr(caption),106);
  return (struct ControlRect){primary ? w-width-18 : 18,h-45,width,36};
}

static bool rename_can_apply(void) {
  const struct RenameDraft *draft = files->rename_draft;
  return files->child <= 0 && draft->ready && draft->changes && !draft->blocked;
}

static void tap_rename(int x,int y,int w,int h) {
  if (control_contains(rename_button(w,h,false),x,y)) { back_from_rename(); return; }
  if (files->child > 0) return;
  if (control_contains(rename_button(w,h,true),x,y)) {
    if (files->view == RENAME_FORM) files_accept();
    else if (rename_can_apply()) start_rename_batch(true);
    return;
  }
  if (files->view != RENAME_FORM) return;
  struct RenameDraft *draft = files->rename_draft;
  for (int mode = 0; mode < RENAME_MODES; ++mode)
    if (control_contains(rename_mode_rect(w,mode),x,y)) {
      desktop_commit_input();
      draft->mode = (enum RenameMode)mode;
      draft->focus = mode == RENAME_DATE ? RENAME_DATE_SOURCE : 0;
      input_caret_reset();
      notify(0);
      return;
    }
  if (draft->mode == RENAME_DATE) {
    for (int group = RENAME_DATE_SOURCE; group <= RENAME_DATE_FORMAT; ++group) {
      int count = group == RENAME_DATE_SOURCE ? 2 : DATE_FORMATS;
      for (int i=0; i<count; ++i) if (control_contains(rename_date_option(w,group,i),x,y)) {
        if (group == RENAME_DATE_SOURCE) draft->date_created = i != 0;
        else draft->date_format = i;
        focus_rename_field(group);
        notify(0);
        return;
      }
    }
  }
  if (draft->mode == RENAME_NUMBER || draft->mode == RENAME_DATE) {
    bool before = control_contains(rename_position(w,true),x,y);
    if (before || control_contains(rename_position(w,false),x,y)) {
      *rename_before(draft) = before;
      focus_rename_field(RENAME_FOCUS_POSITION);
      notify(0);
      return;
    }
  }
  files_focus_input(x,y+FILES_TAB_STRIP,w);
}

static struct ControlRect empty_trash_button(int w) {
  int width = empty_trash_width();
  return (struct ControlRect){w-114-width,8,width,36};
}

static struct ControlRect confirmation_box(int w,int h) {
  int width = w-36 < 484 ? w-36 : 484;
  int height = files->confirmation == CONFIRM_MOUNT ? 218 : 174;
  return (struct ControlRect){(w-width)/2,(h-height)/2,width,height};
}

static struct ControlRect mount_read_only_switch(int w,int h) {
  struct ControlRect box = confirmation_box(w,h);
  return (struct ControlRect){box.x+16,box.y+110,box.w-32,38};
}

static void toggle_mount_read_only(void) {
  files->confirm_focus = CONFIRM_READ_ONLY;
  files->mount_read_only = !files->mount_read_only;
  desktop_invalidate();
}

static unsigned rename_history_title(void) {
  return files->redo_rename ? T_files_redo_rename : T_files_undo_rename;
}

static struct ControlRect confirmation_choice(int w,int h,bool accept) {
  struct ControlRect box = confirmation_box(w,h);
  int action_width = files->confirmation == CONFIRM_UNMOUNT ? label_button_width(tr(T_files_unmount),132) :
                     files->confirmation == CONFIRM_MOUNT ? label_button_width(tr(T_files_mount),132) :
                     files->confirmation == CONFIRM_RENAME_HISTORY ? label_button_width(tr(rename_history_title()),140) : empty_trash_width();
  int width = accept ? action_width : 106;
  int right = box.x+box.w-16;
  return (struct ControlRect){right-width-(accept ? 0 : action_width+8),box.y+box.h-54,width,36};
}

static void toggle_mode_cell(int index) {
  files->info->permission_focus = index;
  files->info->draft_mode ^= mode_bit(index);
  notify(0);
}

static void tap_permissions(int x,int y,int w,int h) {
  if (files->child > 0) return;
  if (control_contains(control_detail_back(12),x,y) || control_contains(permission_footer(w,h,false),x,y)) {
    cancel_mode_edit();
  } else if (control_contains(permission_footer(w,h,true),x,y)) {
    apply_info_mode();
  } else if (files->info->group_editable && control_contains(info_edit_button(w),x,y)) {
    begin_group_edit();
  } else {
    struct ControlRect grid = permission_grid(w);
    for (int index = 0; index < MODE_CELLS; ++index)
      if (control_contains(permission_cell(grid,index),x,y)) {
        toggle_mode_cell(index);
        break;
      }
  }
}

static void tap_groups(int x,int y,int w,int h) {
  if (control_contains(control_detail_back(12),x,y) || control_contains(permission_footer(w,h,false),x,y)) {
    cancel_group_edit();
  } else if (control_contains(permission_footer(w,h,true),x,y)) {
    apply_info_group();
  } else if (files->child <= 0 && files->info->groups) {
    struct FileGroups *groups = files->info->groups;
    int row = list_view_hit(info_list(w,h),x,y);
    if (row >= 0 && groups->top+row < groups->count) {
      groups->selected = groups->top+row;
      notify(0);
    }
  }
}

static bool transfer_active(void) {
  return files && files->child > 0 && transfer_request(files->request) &&
         (files->progress.total || files->request == CREATE_MANIFEST);
}

static struct ControlRect transfer_cancel_button(int w,int h) {
  return (struct ControlRect){w-120,h-44,104,34};
}

static struct ControlRect transfer_pause_button(struct ControlRect cancel) {
  return (struct ControlRect){cancel.x-CONTROL_QUICK_WIDTH-CONTROL_QUICK_GAP,cancel.y,
                              CONTROL_QUICK_WIDTH,cancel.h};
}

static bool transfer_send(struct Files *tab,char command) {
  if (!tab || tab->stream < 0 || tab->progress.stopping) return false;
  ssize_t sent;
  do sent = send(tab->stream,&command,1,MSG_NOSIGNAL); while (sent < 0 && errno == EINTR);
  if (sent != 1) return false;
  if (command == 'c') tab->progress.stopping = true;
  else tab->progress.pending = command;
  desktop_invalidate();
  return true;
}

static void stop_transfer(struct Files *tab) { transfer_send(tab,'c'); }

static void toggle_transfer_pause(struct Files *tab) {
  if (tab && tab->progress.pausable && !tab->progress.pending)
    transfer_send(tab,tab->progress.paused ? 'r' : 'h');
}

static void draw_transfer_pause(struct ControlRect button,const struct FileTransferProgress *p) {
  if (p->stopping || !p->pausable) return;
  if (p->pending) linux_activity(button.x+10,button.y+7,ACCENT);
  else control_icon_action(button,p->paused ? IC_PLAY : IC_PAUSE,
                           p->paused ? T_files_transfer_resume : T_files_transfer_pause,false);
}

void files_tap(int x, int y, int w, int h) {
  if (!files) return;
  workspace.sidebar.kind = SIDEBAR_NONE;
  if (files->view == PREFIX_FORM && hit(x,y,18,114,112,36)) {
    files_key(KEY_ESCAPE,true);
    return;
  }
  if (files->view == PATH_LEVELS) {
    if (control_contains(control_detail_back(12),x,y)) {
      files->view = BROWSER;
      desktop_invalidate();
    } else if (!scrollbar_press(x,y,w,h)) {
      int row = list_view_hit(file_rows(w,h),x,y);
      if (row >= 0 && files->levels.top+(size_t)row < files->levels.count)
        open_path_prefix(path_level(files->levels.top+(size_t)row));
    }
    return;
  }
  if (files->view == TAG_EDITOR || files->view == TAG_SEARCH) {
    if (control_contains(control_detail_back(12),x,y)) close_tags();
    else if (files->batch_tags.active && control_contains(tag_mode_button(w,0),x,y)) choose_tag(TAG_COUNT);
    else if (files->batch_tags.active && control_contains(tag_mode_button(w,1),x,y)) choose_tag(TAG_COUNT+1);
    else for (int color = 0; color < TAG_COUNT; ++color) {
      if (control_contains(tag_button(w,color),x,y)) { choose_tag(color); break; }
    }
    return;
  }
  if (transfer_active() && control_contains(transfer_cancel_button(w,h),x,y)) {
    stop_transfer(files);
    return;
  }
  if (transfer_active() && files->progress.pausable &&
      control_contains(transfer_pause_button(transfer_cancel_button(w,h)),x,y)) {
    toggle_transfer_pause(files);
    return;
  }
  if (files->view == IMAGE_EXPORT) {
    for (enum ImageExportChoice choice = 0; choice < EXPORT_CHOICES; ++choice)
      if (control_contains(image_export_choice(choice,w,h),x,y)) { select_image_export(choice); break; }
    return;
  }
  if (files->view == OPEN_WITH) {
    if (control_contains(control_detail_back(12),x,y)) close_open_with();
    else for (int row = 0; row < files->chooser.count; ++row)
      if (control_contains(open_with_row(w,h,row),x,y)) { choose_handler(row); break; }
    return;
  }
  if (files->view == DEFAULT_APPS) { tap_default_apps(x,y,w); return; }
  if (files->confirmation) {
    if (files->confirmation == CONFIRM_MOUNT && control_contains(mount_read_only_switch(w,h),x,y))
      toggle_mount_read_only();
    else if (control_contains(confirmation_choice(w,h,false),x,y)) finish_confirmation(false);
    else if (control_contains(confirmation_choice(w,h,true),x,y)) finish_confirmation(true);
    return;
  }
  if (file_pane() && (files->child <= 0 || files->request == SEARCH_FILES ||
      files->view == PROPERTIES || files->view == ZIP_CONTENT || files->view == RENAME_RESULTS) &&
      scrollbar_press(x,y,w,h)) return;
  if (files->view == SAVED_SEARCHES) { saved_search_tap(x,y,w,h); return; }
  if (files->view == RENAME_FORM || files->view == RENAME_RESULTS) { tap_rename(x,y,w,h); return; }
  if (files->view == ZIP_CONTENT) {
    struct ZipView *zip = files->zip;
    if (control_contains(control_detail_back(12),x,y)) { back_from_zip(); return; }
    if (files->child > 0) return;
    if (control_contains(zip_header_button(w),x,y)) {
      if (!zip_list_ready()) zip_list(0);
      else archive_verify();
    } else if (!zip_list_ready()) {
      return;
    } else if (control_contains(zip_unpack_button(w,h),x,y)) {
      zip_change(zip->path,true);
    } else if (control_contains(zip_member_button(w,h),x,y)) {
      zip_extract_member();
    } else {
      int row = list_view_hit(file_rows(w,h),x,y);
      if (row >= 0 && zip->top+row < zip->count) {
        zip->selected = zip->first+(size_t)(zip->top+row)+1;
        desktop_invalidate();
      }
    }
    return;
  }
  if (files->view == PROPERTIES) {
    if (files->info->choosing_group) tap_groups(x,y,w,h);
    else if (files->info->editing_mode) tap_permissions(x,y,w,h);
    else if (control_contains(control_detail_back(12),x,y)) back_from_properties();
    else if (files->info->selected_total) return;
    else if (files->info->users_open) {
      if (!files->request_cancelled && control_contains(info_button(w,h),x,y)) {
        if (files->child > 0) {
          cancel_properties_request();
          if (files->info->users_mount) {
            free(files->info->users);
            files->info->users = NULL;
          }
          notify(T_files_users_cancelled);
        }
        else find_file_users();
      } else if (control_contains(copy_path_button(h),x,y)) {
        files_transfer(FILE_COPY);
      } else if (files->info->users) {
        struct FileUsers *users = files->info->users;
        int row = list_view_hit(info_list(w,h),x,y);
        if (row >= 0 && users->top+row < users->count) {
          users->selected = users->top+row;
          desktop_invalidate();
        }
      }
    }
    else if (text_comparison()) {
      struct TextComparison *text = text_comparison();
      if (files->request_cancelled) return;
      if (control_contains(text_diff_button(w),x,y)) {
        if (files->child > 0) {
          cancel_properties_request();
          notify(T_files_compare_cancelled);
        } else start_text_comparison();
      } else if (control_contains(text_diff_copy(w),x,y)) files_transfer(FILE_COPY);
      else if (text->range_count) {
        if (control_contains(diff_step_button(0),x,y) && text->selected_range)
          diff_select(text,text->selected_range-1,true);
        else if (control_contains(diff_step_button(1),x,y))
          diff_select(text,text->selected_range+1,true);
        else if (control_contains(diff_open_button(w,0),x,y)) diff_open_source(text,0);
        else if (control_contains(diff_open_button(w,1),x,y)) diff_open_source(text,1);
        else {
          int hit_row = list_view_hit(text_diff_table(w,h),x,y);
          if (hit_row < 0 || text->top+(size_t)hit_row >= text->count) return;
          for (size_t i=text->range_count; i>0; --i) {
            if (text->ranges[i-1].row > text->top+(size_t)hit_row) continue;
            diff_select(text,i-1,false);
            break;
          }
        }
      }
    }
    else if (files->info->comparison.open) {
      if (files->request_cancelled) return;
      if (can_text_diff() && control_contains(text_diff_button(w),x,y)) start_text_comparison();
      else if (control_contains(info_button(w,h),x,y)) {
        if (files->child > 0) {
          cancel_properties_request();
          notify(files->info->comparison.manifest ? T_files_checksum_cancelled : T_files_compare_cancelled);
        } else start_comparison();
      } else if (!files->info->comparison.manifest && files->child <= 0 && control_contains(compare_other_button(h),x,y))
        choose_comparison();
    } else if (files->info->checksum_open) {
      files->info->checksum_focus = checksum_ready() && control_contains(checksum_field(w),x,y);
      if (files->info->checksum_focus) input_caret_reset();
      else if (checksum_ready() && control_contains(copy_path_button(h),x,y)) files_transfer(FILE_COPY);
      else if (!files->request_cancelled && control_contains(info_button(w,h),x,y)) {
        if (files->child > 0) {
          cancel_properties_request();
          notify(T_files_checksum_cancelled);
        } else start_checksum();
      }
      desktop_invalidate();
    } else if (can_edit_info_mode() && control_contains(info_edit_button(w),x,y)) begin_mode_edit();
    else if (can_choose_default_app() && control_contains(default_app_button(w),x,y))
      start_open_with(files->info->path,files->info->name,true);
    else if (can_tag_properties() && control_contains(properties_tags_button(w),x,y))
      open_tag_editor(files->info->path,files->info->name);
    else if (can_toggle_acl() && control_contains(acl_button(h),x,y)) toggle_acl();
    else if (can_toggle_xattrs() && control_contains(xattrs_button(h),x,y)) toggle_xattrs();
    else if (!files->info->trashed && control_contains(copy_path_button(h),x,y))
      clipboard_copy(files->info->path);
    else if (files_can_transfer(FILE_SHOW_LINK_TARGET) && control_contains(info_button(w,h),x,y))
      files_transfer(FILE_SHOW_LINK_TARGET);
    else if (can_find_file_users() && control_contains(file_users_button(h),x,y)) find_file_users();
    else if (can_measure_folder() && control_contains(info_button(w,h),x,y)) {
      if (files->child > 0) cancel_properties_request();
      else if (files->info->show_rank && files->info->usage_tab == USAGE_DUPLICATES) scan_duplicates();
      else if (files->info->rank && !files->info->show_rank) show_usage_rank(true);
      else measure_folder();
    } else if (can_verify_manifest() && control_contains(manifest_button(w,h),x,y)) verify_manifest();
    else if (can_compare() && control_contains(compare_button(w,h),x,y)) choose_comparison();
    else if (can_checksum() && control_contains(info_button(w,h),x,y)) start_checksum();
    else if (files->info->show_rank && files->child <= 0) tap_usage_rank(x,y,w,h);
    return;
  }
  if (files->view == SEARCH_RESULTS && (files->child <= 0 || files->request == SEARCH_FILES)) {
    search_tap(x,y,w,h);
    return;
  }
  if (preview_view()) {
    if (control_contains(file_view_back,x,y)) back_from_preview();
    else if (files->child > 0) return;
    else if (hit(x,y,preview_button_x(w,-1),8,PREVIEW_NAV_WIDTH,36)) step_preview(-1);
    else if (hit(x,y,preview_button_x(w,1),8,PREVIEW_NAV_WIDTH,36)) step_preview(1);
    else if ((files->view == TABLE_VIEW || can_preview_table()) &&
             control_contains(table_mode_button(w),x,y)) toggle_table_preview();
    else if (files->view == TABLE_VIEW) table_tap(x,y,w,h);
    else if (files->view == HEX_PREVIEW) {
      if (files->hex.stale && control_contains(hex_reload_button(h),x,y)) start_hex_page(0,true);
      else if (files->hex.ready && control_contains(hex_jump_button(w,h),x,y)) {
        if (files->hex.editing) files_accept();
        else begin_hex_offset();
      } else if (files->hex.editing && *files->input && control_contains(hex_offset_clear(w),x,y)) {
        files->input[0] = 0;
        desktop_discard_input();
        notify(0);
      } else if (can_change_hex_page(-1) && control_contains(hex_change_button(w,h,-1),x,y)) change_hex_page(-1);
      else if (can_change_hex_page(1) && control_contains(hex_change_button(w,h,1),x,y)) change_hex_page(1);
      else if (control_contains(hex_copy_button(h),x,y)) files_transfer(FILE_COPY);
      else if (files->hex.editing) input_caret_reset();
    }
    else if (can_step_preview_page(-1) &&
             control_contains(preview_page_button(h,-1),x,y)) step_preview_page(-1);
    else if (can_step_preview_page(1) &&
             control_contains(preview_page_button(h,1),x,y)) step_preview_page(1);
    else if (can_export_image() && control_contains(image_export_button(w,h),x,y)) {
      files->image_export = (struct ImageExportView){EXPORT_PNG,EXPORT_ORIGINAL,EXPORT_PNG,0,0};
      files->view = IMAGE_EXPORT;
      notify(0);
    } else if (can_switch_hex(w,h) && control_contains(hex_switch_button(w,h),x,y)) start_hex_page(0,true);
    else if (can_edit_preview() && control_contains(text_edit_button(h),x,y)) {
      if (files->preview_line) text_editor_open_match(files->preview_path,files->search_query,files->result_options);
      else text_editor_open(files->preview_path);
    }
    else if (can_edit_preview() && !files->editor_session && terminal_can_open_tab() &&
             control_contains(terminal_edit_button(h),x,y))
      files->editor_session = terminal_open_editor(files->preview_path);
    else if (files->view == TEXT && files->text_scroll && control_contains(text_page_button(w,h,-1),x,y))
      files_key(KEY_PAGEUP,true);
    else if (files->view == TEXT && files->text_scroll < files->text_end && control_contains(text_page_button(w,h,1),x,y))
      files_key(KEY_PAGEDOWN,true);
    return;
  }
  if (files->child > 0) return;
  if (files->view != BROWSER && files->view != TRASH) {
    if (can_select_filter()) {
      for (enum FilterSelection mode=FILTER_REPLACE; mode<FILTER_COUNT; ++mode) {
        if (control_contains(select_filter_button(w,mode),x,y)) {
          apply_selection_filter(mode);
          return;
        }
      }
    }
    if (files->view == SEARCH_FORM && control_contains(saved_searches_button(),x,y)) {
      open_saved_searches();
    } else if (files->view == SEARCH_FORM && control_contains(tag_search_button(),x,y)) {
      if (files->search_mode==SEARCH_NAMES) {
        files->tag_focus = -1;
        files->view = TAG_SEARCH;
        desktop_discard_input();
        notify(0);
      } else {
        files->preset_page=files->preset_page==PRESET_TAG ? PRESET_DATE : PRESET_TAG;
        desktop_invalidate();
      }
    } else if (files->view == SEARCH_FORM && files->search_mode == SEARCH_TEXT &&
               control_contains(search_option_button(TEXT_MATCH_CASE),x,y)) {
      toggle_search_option(TEXT_MATCH_CASE);
    } else if (files->view == SEARCH_FORM && files->search_mode == SEARCH_TEXT &&
               control_contains(search_option_button(TEXT_MATCH_REGEX),x,y)) {
      toggle_search_option(TEXT_MATCH_REGEX);
    } else if (files->view == SEARCH_FORM && files->search_mode == SEARCH_TEXT &&
               control_contains(search_option_button(TEXT_MATCH_WORD),x,y)) {
      toggle_search_option(TEXT_MATCH_WORD);
    } else if (files->view == SEARCH_FORM && files->search_mode == SEARCH_TEXT &&
               control_contains(search_filter_field(w),x,y)) {
      focus_search_field(SEARCH_TEXT,true);
    } else if (trash_preset_tap(x,y,w) || search_preset_tap(x,y,w) || search_mode_tap(x,y,w)) return;
    else if (hit(x,y,18,114,112,36)) files_key(KEY_ESCAPE, true);
    else if (hit(x,y,138,114,112,36)) files_accept();
    else if (hit(x,y,18,64,w-36,38)) {
      if (files->view == SEARCH_FORM) focus_search_field(files->search_mode,false);
      else input_caret_reset();
    }
    return;
  }
  int left = content_left(w);
  bool trash = files->view == TRASH;
  if (directory_has_sort_headers()) {
    struct FileColumns columns = file_columns(w);
    for (enum SortColumn column = SORT_NAME; column < SORT_COLUMNS; ++column) {
      if (!control_contains(sort_column(&columns,column),x,y)) continue;
      sort_files_by(column);
      return;
    }
  }
  struct ControlRect trash_target = trash_navigation(w,h);
  if (airdrop_tap(left,w,x,y)) return;
  struct ControlRect move_to_trash = selection_button(left,2);
  if (trash && control_contains(trash_search_button(w),x,y)) { files_find(); return; }
  if (trash && *files->trash_query && control_contains(trash_clear_search_button(w),x,y)) {
    files_find();
    files->input[0] = 0;
    files_accept();
    return;
  }
  if (can_empty_trash() && control_contains(empty_trash_button(w),x,y)) {
    ask_empty_trash();
    return;
  }
  if (supports_selection_mode() && control_contains(selection_mode_button(w),x,y)) {
    if (files->child <= 0) set_selection_mode(!files->selection_mode);
    return;
  }
  if (control_contains(trash_target,x,y)) { trash_page(0); return; }
  if (!trash && *files->dir) {
    for (int i=0; i<3; ++i) if (control_contains(view_segment(w,i),x,y)) {
      files_set_presentation(view_modes[i]);
      return;
    }
  }
  if (!trash && control_contains(recent_navigation(w),x,y)) { files_recent(); return; }
  if (can_locate_prefix() && control_contains(prefix_button(w),x,y)) { files_prefix_open(); return; }
  if (!trash && control_contains(search_shortcut(w,h),x,y)) { files_find(); return; }
  if (favorite_current() && control_contains(favorite_button(w),x,y)) {
    change_favorite(files->dir);
    return;
  }
  if (!trash) {
    for (enum NavigationButton button = NAV_BACK; button < NAV_BUTTONS; ++button) {
      if (!control_contains(navigation_button(left,button),x,y)) continue;
      if (button == NAV_PARENT) open_parent(files->dir);
      else visit_history(button == NAV_BACK ? -1 : 1);
      return;
    }
    bool pinned = favorite_current();
    if (workspace.listing_api >= LISTING_VISIBILITY && control_contains(hidden_button(w,pinned),x,y)) {
      files_toggle_hidden();
      return;
    }
    if (path_bar_tap(x,y,w,left,pinned)) return;
  }
  if (files_can_transfer(FILE_TRASH) && control_contains(move_to_trash,x,y)) {
    files_transfer(FILE_TRASH);
    return;
  }
  if (files_can_transfer(FILE_NEW_FILE)) {
    if (control_contains(create_entry_button(left,false),x,y)) { files_transfer(FILE_NEW_FILE); return; }
    if (control_contains(create_entry_button(left,true),x,y)) { begin_form(NEW_FOLDER); return; }
  }
  for (enum FileAction action = FILE_COPY; action <= FILE_PASTE; action++) {
    if (files_can_transfer(action) && control_contains(transfer_button(left,action),x,y)) {
      files_transfer(action);
      return;
    }
  }
  if (left > 12 && host_volume_picker() && control_contains(connect_volume_button(left),x,y)) {
    send_frame((char)HOST_VOLUME_PICKER_FRAME,"open");
    return;
  }
  if (left > 12 && list_view_hit(folder_rows(h),x,y) >= 0) folder_tap(x,y,h);
  else if (trash && control_contains(trash_back_shortcut(w),x,y)) list(*files->dir ? files->dir : ".", 0);
  else if (control_contains(refresh_button(w),x,y)) {
    refresh_folder_view();
  }
  else if (control_contains(selection_button(left,0),x,y)) {
    if (can_restore()) restore_entry();
    else if (!trash && one_selected()) open_entry_at(files->selection,false);
    else if (!trash && files->picked.count > 1) files_transfer(FILE_RENAME);
  }
  else if (trash && can_restore_to() && control_contains(selection_button(left,1),x,y))
    choose_restore_folder();
  else if (!trash && one_selected() && control_contains(selection_button(left,1),x,y))
    files_transfer(FILE_RENAME);
  else if (control_contains(selection_info_button(w,false),x,y)) files_show_info();
  else if (control_contains(selection_info_button(w,true),x,y)) selected_zip_action();
  else {
    struct FileItems items = file_items(w,h);
    int row = file_item_hit(items,x,y), index = files->top+row;
    if (row >= 0 && index < files->count) {
      uint64_t now = hal.millis();
      if (!trash && one_selected() && files->selection == index && files->last_pick && now-files->last_pick < 450)
        open_entry_at(index,false);
      else { pick_row(index,false); files->last_pick = now; }
    } else if (control_contains(items.lines.area,x,y)) {
      clear_selection();
      notify(0);
    }
  }
}

static void key_permissions(unsigned key) {
  if (files->child > 0) return;
  struct FileInfo *info = files->info;
  int focus = info->permission_focus, step;
  int controls = MODE_CELLS + info->group_editable;
  switch (key) {
  case KEY_ESCAPE: case KEY_BACKSPACE: cancel_mode_edit(); return;
  case KEY_ENTER: case KEY_KP_ENTER:
    if (focus == MODE_CELLS) begin_group_edit();
    else apply_info_mode();
    return;
  case KEY_SPACE:
    if (focus == MODE_CELLS) begin_group_edit();
    else toggle_mode_cell(focus < 0 ? 0 : focus);
    return;
  case KEY_TAB: case KEY_RIGHT: step = 1; break;
  case KEY_LEFT: step = -1; break;
  case KEY_DOWN: step = MODE_COLUMNS; break;
  case KEY_UP: step = -MODE_COLUMNS; break;
  default: return;
  }
  info->permission_focus = focus < 0 ? 0 : (focus+controls+step)%controls;
  desktop_invalidate();
}

static void key_groups(unsigned key) {
  if (key == KEY_ESCAPE || key == KEY_BACKSPACE) { cancel_group_edit(); return; }
  struct FileInfo *info = files->info;
  struct FileGroups *groups = info->groups;
  if (files->child > 0 || !groups) return;
  if (key == KEY_ENTER || key == KEY_KP_ENTER) { apply_info_group(); return; }
  if (key == KEY_PAGEUP || key == KEY_PAGEDOWN) {
    files_scroll(key == KEY_PAGEUP ? -info->visible : info->visible);
    return;
  }
  if (key != KEY_UP && key != KEY_DOWN) return;
  int selected = groups->selected < 0 ? groups->top : groups->selected+(key == KEY_UP ? -1 : 1);
  if (selected < 0 || selected >= groups->count) return;
  groups->selected = selected;
  if (selected < groups->top) scroll_to((size_t)selected);
  else if (selected >= groups->top+info->visible)
    scroll_to((size_t)(info->visible > 0 ? selected-info->visible+1 : selected));
  notify(0);
}

static void path_levels_key(unsigned key) {
  struct PathLevels *levels = &files->levels;
  int page = levels->visible ? (int)levels->visible : 1;
  size_t last = levels->count-1;
  switch (key) {
  case KEY_ESCAPE: case KEY_BACKSPACE:
    files->view = BROWSER;
    desktop_invalidate();
    return;
  case KEY_ENTER: case KEY_KP_ENTER:
    open_path_prefix(path_level(levels->selected));
    return;
  case KEY_UP: levels->selected = scroll_step(levels->selected,last,-1); break;
  case KEY_DOWN: levels->selected = scroll_step(levels->selected,last,1); break;
  case KEY_PAGEUP: levels->selected = scroll_step(levels->selected,last,-page); break;
  case KEY_PAGEDOWN: levels->selected = scroll_step(levels->selected,last,page); break;
  case KEY_HOME: levels->selected = 0; break;
  case KEY_END: levels->selected = last; break;
  default: return;
  }
  if (levels->selected < levels->top) scroll_to(levels->selected);
  else if (levels->selected >= levels->top+(size_t)page) scroll_to(levels->selected-(size_t)page+1);
  else desktop_invalidate();
}

static void table_key(unsigned key) {
  struct TablePreview *table = files->table_preview;
  if (key == KEY_F5) {
    start(TABLE_PREVIEW,"table-preview-wire",files->preview_path,NULL);
    return;
  }
  if (key == KEY_T) { toggle_table_preview(); return; }
  if (!table->rows) return;
  int row = table->row >= 0 ? table->row : table->top;
  int col = table->col >= 0 ? table->col : table->left;
  int rows = table->visible_rows > 0 ? table->visible_rows : 1;
  int columns = table->visible_columns > 0 ? table->visible_columns : 1;
  switch (key) {
  case KEY_LEFT: if (table->col > 0) --col; break;
  case KEY_RIGHT: if (table->col >= 0 && col+1 < table->columns) ++col; break;
  case KEY_UP: if (table->row > 0) --row; break;
  case KEY_DOWN: if (table->row >= 0 && row+1 < table->rows) ++row; break;
  case KEY_PAGEUP: row = (int)scroll_step((size_t)row,(size_t)table->rows-1,-rows); break;
  case KEY_PAGEDOWN: row = (int)scroll_step((size_t)row,(size_t)table->rows-1,rows); break;
  case KEY_HOME: row = 0; break;
  case KEY_END: row = table->rows-1; break;
  default: return;
  }
  table->row = row;
  table->col = col;
  if (col < table->left) table->left = col;
  else if (col >= table->left+columns) table->left = col-columns+1;
  if (row < table->top) scroll_to((size_t)row);
  else if (row >= table->top+rows) scroll_to((size_t)(row-rows+1));
  else desktop_invalidate();
}

/* 翻頁後保持選取列在視窗中的位置。滑鼠捲動會清除選取，從可見頁重新定位。 */
static void navigate_matches(unsigned key) {
  if (!files->match_count) return;
  int visible = files->visible > 0 ? files->visible : 1;
  int last = files->match_count - 1;
  int index = files->selection;
  bool selected = index >= files->top && index < files->top + visible && index <= last;
  switch (key) {
  case KEY_HOME: index = 0; break;
  case KEY_END: index = last; break;
  case KEY_UP: index = selected ? index - 1 : files->top + visible - 1; break;
  case KEY_DOWN: index = selected ? index + 1 : files->top; break;
  case KEY_PAGEUP:
  case KEY_PAGEDOWN: {
    int delta = key == KEY_PAGEUP ? -visible : visible;
    index = (selected ? index : files->top) + delta;
    scroll_to(scroll_step(files->top,max_top(files->match_count,visible),delta));
    break;
  }
  default: return;
  }
  select_row(index < 0 ? 0 : index > last ? last : index);
}

// 用整個目錄的索引定位，跨批次時等清單載入才移動焦點。
static void navigate_file_rows(unsigned key, bool selection_mode, bool extend) {
  if (!files->count || !files->total) return;
  int columns = file_column_step();
  int visible = files->visible > 0 ? files->visible : columns;
  int cursor = selection_mode ? visible_selection_cursor() : files->selection;
  size_t top = files->start + (size_t)files->top;
  size_t last = files->total - 1;
  size_t target = top;
  bool focused = cursor >= files->top && cursor < files->count && cursor-files->top < visible;
  if (key == KEY_HOME || key == KEY_END) {
    target = key == KEY_HOME ? 0 : last;
    scroll_to(key == KEY_HOME ? 0 : scroll_last(files->total,(size_t)visible));
  } else if (key == KEY_PAGEUP || key == KEY_PAGEDOWN) {
    int delta = key == KEY_PAGEUP ? -visible : visible;
    if (focused)
      target += (size_t)(cursor-files->top);
    target = scroll_step(target,last,delta);
    scroll_to(scroll_step(top,scroll_last(files->total,(size_t)visible),delta));
  } else if (!focused) {
    if (key == KEY_UP || key == KEY_LEFT)
      target = scroll_step(top,last,visible-1);
  } else {
    int delta = key == KEY_LEFT ? -1 : key == KEY_RIGHT ? 1 : key == KEY_UP ? -columns : columns;
    size_t current = files->start + (size_t)cursor;
    target = scroll_step(current,last,delta);
    if (current == target || (key == KEY_UP && current < (size_t)columns)) return;
    if (target < files->start || target-files->start >= (size_t)files->count) {
      size_t overlap = target < files->start && visible > columns ? (size_t)(visible-columns) : 0;
      page(target > overlap ? target-overlap : 0);
    }
  }
  files->last_pick = 0;
  if (files->child > 0) {
    files->pending_pick = target+1;
    files->pending_extend = extend;
  } else if (target >= files->start && target-files->start < (size_t)files->count)
    focus_file_row((int)(target-files->start),extend);
}

bool files_key(unsigned key, bool down) {
  return files_key_modified(key,down,false);
}

bool files_key_modified(unsigned key, bool down, bool extend) {
  if (key == KEY_F6 && transfer_active() && files->progress.pausable) {
    if (down) toggle_transfer_pause(files);
    return true;
  }
  if (key == KEY_ESCAPE && transfer_active()) {
    if (down) stop_transfer(files);
    return true;
  }
  if (key == KEY_ESCAPE && files && files->child > 0 && files->request == RESOLVE_LINK_TARGET) {
    if (down) { cancel_properties_request(); notify(0); }
    return true;
  }
  if (files && files->view == OPEN_WITH) return !down || key_open_with(key);
  if (files && files->view == DEFAULT_APPS) {
    if (!down) return true;
    if (key == KEY_ESCAPE) default_app_back();
    else if (files->child <= 0 && (key == KEY_ENTER || key == KEY_KP_ENTER || key == KEY_SPACE)) {
      if (files->defaults.focus == DEFAULT_CHOOSE) default_app_picker();
      else if (files->defaults.focus == DEFAULT_CHANGE) choose_default_app_for_extension();
      else if (files->defaults.focus == DEFAULT_RESET) default_app_lookup(true);
      else files_accept();
    }
    return true;
  }
  if (files && files->view == IMAGE_EXPORT) {
    if (!down || files->child > 0) return true;
    if (key == KEY_ESCAPE) select_image_export(EXPORT_BACK);
    else if (key == KEY_ENTER || key == KEY_KP_ENTER) select_image_export(files->image_export.focus);
    else if (key == KEY_TAB || key == KEY_LEFT || key == KEY_RIGHT) {
      int step = key == KEY_LEFT ? EXPORT_CHOICES-1 : 1;
      files->image_export.focus = (files->image_export.focus+step)%EXPORT_CHOICES;
      desktop_invalidate();
    }
    return true;
  }
  if (files && files->view == PATH_LEVELS) {
    if (down) path_levels_key(key);
    return true;
  }
  if (files && (files->view == TAG_EDITOR || files->view == TAG_SEARCH)) {
    if (!down) return true;
    if (key == KEY_ESCAPE || key == KEY_BACKSPACE) close_tags();
    else if (key == KEY_ENTER || key == KEY_KP_ENTER || (files->batch_tags.active && key == KEY_SPACE)) {
      if (files->tag_focus >= 0) choose_tag(files->tag_focus);
    } else if (key == KEY_UP || key == KEY_DOWN || key == KEY_LEFT || key == KEY_RIGHT || key == KEY_TAB) {
      int delta = key == KEY_UP ? -2 : key == KEY_DOWN ? 2 : key == KEY_LEFT ? -1 : 1;
      int actions = TAG_COUNT+(files->batch_tags.active ? 2 : 0);
      files->tag_focus = files->tag_focus < 0 ? 0 : (files->tag_focus+delta+actions)%actions;
      desktop_invalidate();
    }
    return true;
  }
  if (files && files->view == SAVED_SEARCHES) {
    if (down) saved_search_key(key);
    return true;
  }
  if (files && files->view == SAVE_SEARCH_FORM && down && key == KEY_ESCAPE) {
    if (files->child <= 0) {
      files->view = SEARCH_RESULTS;
      desktop_discard_input();
      notify(0);
    }
    return true;
  }
  if (files && (files->view == RENAME_FORM || files->view == RENAME_RESULTS)) {
    if (!down) return true;
    if (key == KEY_ESCAPE) { back_from_rename(); return true; }
    if (files->view == RENAME_FORM && files->rename_draft->focus >= RENAME_FOCUS_POSITION) {
      struct RenameDraft *draft = files->rename_draft;
      if (key == KEY_ENTER || key == KEY_KP_ENTER) files_accept();
      else if (key == KEY_LEFT || key == KEY_RIGHT || key == KEY_SPACE) {
        if (draft->focus == RENAME_DATE_FORMAT)
          draft->date_format = (draft->date_format+(key == KEY_LEFT ? DATE_FORMATS-1 : 1))%DATE_FORMATS;
        else if (draft->focus == RENAME_DATE_SOURCE)
          draft->date_created = key == KEY_SPACE ? !draft->date_created : key == KEY_RIGHT;
        else {
          bool *before = rename_before(draft);
          *before = key == KEY_SPACE ? !*before : key == KEY_LEFT;
        }
        notify(0);
      }
    }
    if (files->view == RENAME_RESULTS) {
      struct RenameDraft *draft = files->rename_draft;
      if (key == KEY_TAB && rename_can_apply()) {
        draft->accept_focused = !draft->accept_focused;
        desktop_invalidate();
      } else if (key == KEY_ENTER || key == KEY_KP_ENTER) {
        if (rename_can_apply() && draft->accept_focused) start_rename_batch(true);
      } else if (key == KEY_HOME) scroll_to(0);
      else if (key == KEY_END) scroll_to((size_t)draft->count);
      else if (key == KEY_UP || key == KEY_DOWN) files_scroll(key == KEY_UP ? -1 : 1);
      else if (key == KEY_PAGEUP || key == KEY_PAGEDOWN)
        files_scroll(key == KEY_PAGEUP ? -draft->visible : draft->visible);
    }
    return true;
  }
  if (files && files->confirmation) {
    if (down) {
      bool mount = files->confirmation == CONFIRM_MOUNT;
      if (key == KEY_ESCAPE) finish_confirmation(false);
      else if (files->confirm_focus == CONFIRM_READ_ONLY &&
               (key == KEY_SPACE || key == KEY_ENTER || key == KEY_KP_ENTER))
        toggle_mount_read_only();
      else if (key == KEY_ENTER || key == KEY_KP_ENTER)
        finish_confirmation(files->confirm_focus == CONFIRM_ACCEPT_BUTTON);
      else if (key == KEY_TAB || key == KEY_LEFT || key == KEY_RIGHT) {
        if (key == KEY_TAB && mount && files->confirm_focus == CONFIRM_CANCEL_BUTTON)
          files->confirm_focus = CONFIRM_READ_ONLY;
        else if (key == KEY_RIGHT || (key == KEY_TAB && files->confirm_focus != CONFIRM_ACCEPT_BUTTON))
          files->confirm_focus = CONFIRM_ACCEPT_BUTTON;
        else files->confirm_focus = CONFIRM_CANCEL_BUTTON;
        desktop_invalidate();
      }
    }
    return true;
  }
  if (files && files->view == ZIP_CONTENT && down) {
    struct ZipView *zip = files->zip;
    if (key == KEY_F7) archive_verify();
    else if (key == KEY_ESCAPE || key == KEY_BACKSPACE || (key == KEY_SPACE && files->zip->quick_preview))
      back_from_zip();
    else if (key == KEY_ENTER || key == KEY_KP_ENTER) {
      if (!zip_list_ready() && files->child <= 0) zip_list(0);
      else zip_extract_member();
    } else if (key == KEY_HOME || key == KEY_END) {
      zip->selected = key == KEY_HOME ? (zip->total > 0) : zip->total;
      scroll_to(key == KEY_HOME ? 0 : zip->total);
    } else if ((key == KEY_UP || key == KEY_DOWN) && zip->total && zip_list_ready()) {
      size_t first = zip->first+(size_t)zip->top, last = first+(size_t)zip->visible;
      size_t selected = zip->selected;
      if (selected <= first || selected > last) selected = first+1;
      else if (key == KEY_UP && selected > 1) --selected;
      else if (key == KEY_DOWN && selected < zip->total) ++selected;
      zip->selected = selected;
      if (selected <= first) scroll_to(selected-1);
      else if (selected > last) scroll_to(selected-(size_t)(zip->visible > 0 ? zip->visible : 1));
      else desktop_invalidate();
    }
    else if (key == KEY_PAGEUP || key == KEY_PAGEDOWN)
      files_scroll(key==KEY_PAGEUP ? -files->zip->visible : files->zip->visible);
    return true;
  }
  if (files && files->view == PROPERTIES && down) {
    if (files->info->choosing_group) key_groups(key);
    else if (files->info->editing_mode) key_permissions(key);
    else if (key == KEY_ESCAPE || key == KEY_BACKSPACE) back_from_properties();
    else if (files->info->users_open) {
      if (key == KEY_F5) find_file_users();
      else if (files->info->users && files->info->users->count && (key == KEY_UP || key == KEY_DOWN)) {
        struct FileUsers *users = files->info->users;
        int next = users->selected < 0 ? users->top : users->selected+(key == KEY_UP ? -1 : 1);
        if (next >= 0 && next < users->count) {
          users->selected = next;
          if (next < users->top) scroll_to((size_t)next);
          else if (next >= users->top+files->info->visible)
            scroll_to((size_t)(next-files->info->visible+1));
          else desktop_invalidate();
        }
      }
      else if (key == KEY_PAGEUP || key == KEY_PAGEDOWN)
        files_scroll(key == KEY_PAGEUP ? -files->info->visible : files->info->visible);
      else if (key == KEY_HOME || key == KEY_END)
        scroll_to(key == KEY_HOME ? 0 : (size_t)file_info_count(files->info));
    } else if (text_comparison()) {
      struct TextComparison *text = text_comparison();
      if (key == KEY_F5) start_text_comparison();
      else if (key == KEY_LEFT && text->selected_range) diff_select(text,text->selected_range-1,true);
      else if (key == KEY_RIGHT) diff_select(text,text->selected_range+1,true);
      else if (key == KEY_F8 || key == KEY_F9) diff_open_source(text,key == KEY_F9);
      else if (key == KEY_UP || key == KEY_DOWN) files_scroll(key == KEY_UP ? -1 : 1);
      else if (key == KEY_PAGEUP || key == KEY_PAGEDOWN)
        files_scroll(key == KEY_PAGEUP ? -(int)text->visible : (int)text->visible);
      else if (text->count && (key == KEY_HOME || key == KEY_END)) scroll_to(key == KEY_HOME ? 0 : text->count);
    }
    else if (files->info->comparison.open) {
      struct DirectoryComparison *tree = directory_comparison();
      if (key == KEY_F7 && can_text_diff()) start_text_comparison();
      else if (tree && !files->notice && (key == KEY_UP || key == KEY_DOWN))
        files_scroll(key == KEY_UP ? -1 : 1);
      else if (tree && !files->notice && (key == KEY_PAGEUP || key == KEY_PAGEDOWN))
        files_scroll(key == KEY_PAGEUP ? -tree->visible : tree->visible);
      else if (tree && !files->notice && (key == KEY_HOME || key == KEY_END))
        scroll_to(key == KEY_HOME ? 0 : (size_t)tree->count);
      else if (!files->info->comparison.manifest && files->child <= 0 && key == KEY_TAB) {
        files->info->comparison.choose_focus = !files->info->comparison.choose_focus;
        desktop_invalidate();
      } else if (files->child <= 0 && (key == KEY_ENTER || key == KEY_KP_ENTER) &&
                 files->info->comparison.choose_focus) choose_comparison();
      else if (key == KEY_F5 || key == KEY_ENTER || key == KEY_KP_ENTER) start_comparison();
    } else if (files->info->checksum_open) {
      if (key == KEY_F5) start_checksum();
    } else if (key == KEY_U && can_find_file_users()) {
      find_file_users();
    } else if (key == KEY_PASTE && can_verify_manifest()) {
      verify_manifest();
    } else if (key == KEY_F7 && can_choose_default_app()) {
      start_open_with(files->info->path,files->info->name,true);
    } else if (key == KEY_F6 && can_compare()) {
      choose_comparison();
    } else if (key == KEY_F8 && can_toggle_acl()) {
      toggle_acl();
    } else if (key == KEY_F9 && can_toggle_xattrs()) {
      toggle_xattrs();
    } else if ((key == KEY_ENTER || key == KEY_KP_ENTER) && can_checksum()) {
      start_checksum();
    } else if (files->info->show_rank && key == KEY_F5) {
      if (files->info->usage_tab == USAGE_DUPLICATES) scan_duplicates();
      else measure_folder();
    } else if (files->info->show_rank && key == KEY_TAB) {
      int tabs = usage_tabs(files->info);
      for (int index = 0; index < tabs; ++index) {
        if (usage_tab_at(files->info,index) != files->info->usage_tab) continue;
        choose_usage_rank(usage_tab_at(files->info,(index+1)%tabs));
        break;
      }
    } else if (files->info->show_rank &&
               (key == KEY_ENTER || key == KEY_KP_ENTER || key == KEY_RIGHT)) {
      const struct UsageRank *rank = file_info_rank(files->info);
      if (rank && rank->selected >= rank->top && rank->selected-rank->top < files->info->visible)
        activate_usage_item(&rank->items[rank->selected],key == KEY_RIGHT && files->info->usage_tab != USAGE_EMPTY);
      else if (!rank && file_info_groups(files->info))
        open_usage_group(file_info_groups(files->info)->selected);
    } else if (files->info->show_rank &&
               (key == KEY_UP || key == KEY_DOWN)) {
      select_usage_item(key == KEY_UP ? -1 : 1);
    } else if (key == KEY_HOME) scroll_to(0);
    else if (key == KEY_END) scroll_to((size_t)file_info_count(files->info));
    else if (key == KEY_UP || key == KEY_DOWN) files_scroll(key==KEY_UP ? -1 : 1);
    else if (key == KEY_PAGEUP || key == KEY_PAGEDOWN)
      files_scroll(key==KEY_PAGEUP ? -files->info->visible : files->info->visible);
    return true;
  }
  if (!files || !down || files->request_cancelled) return true;
  if (files->child > 0 && files->request == TRASH_EMPTY) return true;
  if (files->view == HEX_PREVIEW) {
    if (key == KEY_ESCAPE && files->hex.editing) {
      files->hex.editing = false;
      desktop_discard_input();
      notify(0);
      return true;
    }
    if (key == KEY_ESCAPE || key == KEY_SPACE || key == KEY_BACKSPACE) back_from_preview();
    else if (files->child <= 0) {
      struct HexPreview *hex = &files->hex;
      size_t last = hex_last_row();
      if (key == KEY_F5) start_hex_page(0,true);
      else if (key == KEY_LEFT || key == KEY_RIGHT) step_preview(key == KEY_LEFT ? -1 : 1);
      else if (hex->ready) {
        if (key == KEY_G) begin_hex_offset();
        else if (key == KEY_HOME) {
          if (hex->offset) start_hex_page(0,false);
          else scroll_to(0);
        } else if (key == KEY_END) {
          uint64_t end = hex->total ? (hex->total-1)/HEX_BYTES*HEX_BYTES : 0;
          if (end != hex->offset) start_hex_page(end,false);
          else scroll_to(last);
        } else if (key == KEY_PAGEUP || key == KEY_PAGEDOWN) {
          int direction = key == KEY_PAGEUP ? -1 : 1;
          if (direction < 0 ? !hex->top : (size_t)hex->top == last) change_hex_page(direction);
          else files_scroll(direction*hex->visible);
        } else if (key == KEY_UP || key == KEY_DOWN) files_scroll(key == KEY_UP ? -1 : 1);
      }
    }
    return true;
  }
  if (preview_view() || (files->child > 0 && decoding_preview())) {
    if (key == KEY_SPACE || key == KEY_ESCAPE || key == KEY_BACKSPACE) back_from_preview();
    else if (files->view == TABLE_VIEW) {
      if (files->child <= 0) table_key(key);
    }
    else if (key == KEY_T && can_preview_table()) toggle_table_preview();
    else if (preview_view() && (key == KEY_LEFT || key == KEY_RIGHT))
      step_preview(key == KEY_LEFT ? -1 : 1);
    else if (files->view == IMAGE && (key == KEY_PAGEUP || key == KEY_PAGEDOWN))
      step_preview_page(key == KEY_PAGEUP ? -1 : 1);
    else if (files->view == TEXT) {
      if (key == KEY_HOME || key == KEY_END) {
        files->text_scroll = key == KEY_HOME ? 0 : files->text_end;
        desktop_invalidate();
      } else if (key == KEY_UP || key == KEY_DOWN) files_scroll(key == KEY_UP ? -1 : 1);
      else if (key == KEY_PAGEUP || key == KEY_PAGEDOWN)
        files_scroll(key == KEY_PAGEUP ? -files->text_page_lines : files->text_page_lines);
    }
    return true;
  }
  if (files->view == SEARCH_RESULTS && (files->child <= 0 || files->request == SEARCH_FILES)) {
    if (key == KEY_ESCAPE || key == KEY_BACKSPACE) {
      search_action(key == KEY_ESCAPE && files->child > 0 && !files->search_stopped ? SEARCH_STAY : SEARCH_BACK);
    } else if (key == KEY_F5 && files->recent_results) files_recent();
    else if (key == KEY_F5 && *files->saved_search_name) run_saved_search(files->saved_search_name);
    else if (key == KEY_ENTER || key == KEY_KP_ENTER) open_match(SEARCH_OPEN);
    else if (key == KEY_SPACE) open_match(SEARCH_PEEK);
    else navigate_matches(key);
    desktop_invalidate();
    return true;
  }
  if (key == KEY_ESCAPE) {
    if (files->view == LOCATION_FORM || files->view == PREFIX_FORM || files->view == TRASH_SEARCH_FORM) {
      if (files->child > 0) {
        end_stream();
        kill(files->child,SIGTERM);
        files->request_cancelled = true;
      }
      desktop_discard_input();
      files->view = files->view == TRASH_SEARCH_FORM ? TRASH : BROWSER;
      notify(0);
    } else if (supports_selection_mode() && files->selection_mode && files->child <= 0) {
      set_selection_mode(false);
    } else if (files->view == BROWSER && files->child <= 0 && files->picked.count > 1) {
      clear_selection();
      notify(0);
    } else if (files->view == BROWSER || files->child > 0) window_close(WIN_FILES);
    else if (files->view == TRASH) list(*files->dir ? files->dir : ".", 0);
    else if (files->view == SEARCH_FORM) {
      desktop_discard_input();
      files->view = files->search_edit_results ? SEARCH_RESULTS : files->search_from_trash ? TRASH : BROWSER;
      notify(0);
    }
    else { desktop_discard_input(); files->view = files->form_return; notify(0); }
    return true;
  }
  if (files->child > 0) return true;
  if (files->view == BROWSER || files->view == TRASH) {
    bool trash = files->view == TRASH;
    bool selection_mode = supports_selection_mode() && files->selection_mode;
    if (key == KEY_F8 && supports_selection_mode()) set_selection_mode(!selection_mode);
    else if (selection_mode && key == KEY_SPACE) {
      int index = visible_selection_cursor();
      if (index < files->count) {
        files->selection_cursor = index;
        pick_row(index,true);
      }
    } else if (key == KEY_ENTER || key == KEY_KP_ENTER) {
      if (trash) restore_entry();
      else if (one_selected()) open_entry_at(files->selection,false);
    }
    else if (!trash && key == KEY_SPACE && one_selected()) open_entry_at(files->selection,true);
    else if (!trash && key == KEY_DELETE) files_transfer(FILE_TRASH);
    else if (trash && key == KEY_F7) choose_restore_folder();
    else if (!trash && key == KEY_F2) files_transfer(FILE_RENAME);
    else if (!trash && key == KEY_F7) sort_files_by(SORT_KIND);
    else if (key == KEY_F5) refresh_folder_view();
    else if (key == KEY_BACKSPACE) { if (trash) list(*files->dir ? files->dir : ".", 0); else open_parent(files->dir); }
    else if (key == KEY_HOME || key == KEY_END || key == KEY_PAGEUP || key == KEY_PAGEDOWN ||
             key == KEY_UP || key == KEY_DOWN ||
             (!trash && files->icon_view && (key == KEY_LEFT || key == KEY_RIGHT)))
      navigate_file_rows(key,selection_mode,extend && supports_selection_mode());
  } else return false;
  desktop_invalidate();
  return true;
}

/* 以符合視窗的尺寸為基準，平移量用溢出區域的萬分比保存。 */
static const int reader_scales[] = {100,125,150,200,300,400,600,800};

/* PDF 的百分比固定對應解碼尺寸，符合模式則隨可視區域重新計算。 */
enum { PDF_FIT_PAGE, PDF_FIT_WIDTH, PDF_FIXED };
static const int pdf_scales[] = {0,0,25,33,50,67,75,90,100,125,150,200,300,400,600,800};
enum { PDF_SCALE_COUNT = sizeof pdf_scales/sizeof *pdf_scales };

/* 分母用目標寬高，讓每個來源像素依實際覆蓋面積分攤到相鄰格。
   PDF 解碼最多 1600 × 1200，單色通道累加值不超過 255 × 1600 × 1200。 */
static const uint32_t *pdf_reduction(struct ImagePreview *image,unsigned w,unsigned h) {
  unsigned sw=image->width, sh=image->height;
  if (image->pdf.filtered && image->pdf.filtered_w==w && image->pdf.filtered_h==h)
    return image->pdf.filtered;
  if (image->pdf.filtered) discard_pdf_filter(image);
  if (!image->pdf.count || !w || !h || w>sw || h>sh || (w==sw && h==sh) ||
      sw>IMAGE_W || sh>IMAGE_H || w*h>1024*1024) return NULL;
  uint32_t *out=malloc((size_t)w*h*sizeof *out);
  if (!out) return NULL;
  unsigned area=sw*sh;
  /* 先沿直向合併一列，橫向只分配一次權重。暫存空間上限 18.75 KiB。
     用向上取整的倒數做整數除法。area <= 1920000，最大分子 < 256*area，
     乘積不超過 2^61，倒數誤差 < 256*area/2^52 < 1/area，故商不變。 */
  const uint64_t reciprocal=((UINT64_C(1)<<52)+area-1)/area;
  unsigned red[IMAGE_W], green[IMAGE_W], blue[IMAGE_W];
  for (unsigned y=0;y<h;y++) {
    unsigned y0=y*sh, y1=y0+sh;
    unsigned first=y0/h;
    for (unsigned j=first;j*h<y1;j++) {
      unsigned dy=((j+1)*h<y1 ? (j+1)*h : y1)-(j*h>y0 ? j*h : y0);
      const uint32_t *row=image->pixels+j*sw;
      for (unsigned i=0;i<sw;i++) {
        unsigned pixel=row[i];
        red[i]=(j==first ? 0 : red[i])+((pixel>>16)&255)*dy;
        green[i]=(j==first ? 0 : green[i])+((pixel>>8)&255)*dy;
        blue[i]=(j==first ? 0 : blue[i])+(pixel&255)*dy;
      }
    }
    unsigned i=0, available=w;
    for (unsigned x=0;x<w;x++) {
      unsigned r=area/2, g=area/2, b=area/2, needed=sw;
      while (needed) {
        unsigned dx=available<needed ? available : needed;
        r+=red[i]*dx;
        g+=green[i]*dx;
        b+=blue[i]*dx;
        needed-=dx;
        available-=dx;
        if (!available) { i++; available=w; }
      }
      out[y*w+x]=(uint32_t)(((r*reciprocal>>52)<<16)|((g*reciprocal>>52)<<8)|(b*reciprocal>>52));
    }
  }
  image->pdf.filtered_w=w;
  image->pdf.filtered_h=h;
  image->pdf.filtered=out;
  return out;
}

static int reader_axis(int span,int scaled,int pan) {
  int extra = scaled-span;
  return extra <= 0 ? -extra/2 : -(int)((long long)extra*(5000+pan)/10000);
}

static void reader_dimensions(const struct Files *tab,int *width,int *height) {
  int w = tab->image.width, h = tab->image.height;
  if (tab->image.pdf.count && w && h && tab->preview_w > 0 && tab->preview_h > 0) {
    if (tab->reader_zoom >= PDF_FIXED) {
      int scale = pdf_scales[tab->reader_zoom];
      w = (w*scale+50)/100;
      h = (h*scale+50)/100;
    } else if (tab->reader_zoom == PDF_FIT_WIDTH || (int64_t)tab->preview_w*h <= (int64_t)tab->preview_h*w) {
      h = (int)((int64_t)tab->preview_w*h/w);
      w = tab->preview_w;
    } else {
      w = (int)((int64_t)tab->preview_h*w/h);
      h = tab->preview_h;
    }
    *width = w ? w : 1;
    *height = h ? h : 1;
    return;
  }
  if (w > tab->preview_w) { h = h*tab->preview_w/w; w = tab->preview_w; }
  if (h > tab->preview_h) { w = w*tab->preview_h/h; h = tab->preview_h; }
  int scale = reader_scales[tab->reader_zoom];
  *width = (w ? w : 1)*scale/100;
  *height = (h ? h : 1)*scale/100;
}

static struct ControlRect reader_page_box(int w,int h) {
  return (struct ControlRect){112,h-45,w > 350 ? 220 : w-128,36};
}

/* 觸控鍵盤與實體鍵盤共用同一個頁碼編輯狀態，僅確認後啟動解碼。 */
static struct ControlRect page_pad(int w,int h) {
  int width = w < 264 ? w-16 : 248;
  int height = h < 326 ? h-16 : 310;
  return (struct ControlRect){(w-width)/2,(h-height)/2,width,height};
}

static struct ControlRect page_pad_key(struct ControlRect pad,int i) {
  if (i == 12) return (struct ControlRect){pad.x+pad.w-44,pad.y+6,36,32};
  int cell = (pad.w-16)/3, line = (pad.h-86)/4;
  return (struct ControlRect){pad.x+10+i%3*cell,pad.y+76+i/3*line,cell-4,line-4};
}

static const unsigned page_keys[] = {
  KEY_1,KEY_2,KEY_3,KEY_4,KEY_5,KEY_6,KEY_7,KEY_8,KEY_9,KEY_BACKSPACE,KEY_0,KEY_ENTER,KEY_ESCAPE
};

static void draw_page_pad(int w,int h) {
  struct ControlRect pad = page_pad(w,h);
  control_card(pad.x,pad.y,pad.w,pad.h);
  control_fit_caption((struct ControlRect){pad.x+10,pad.y+6,pad.w-58,32},tr(T_reader_jump),INK,15,false);
  char value[80];
  bool invalid = files->page_target > files->image.pdf.count;
  if (!files->page_target || invalid)
    snprintf(value,sizeof value,tr(T_reader_range),files->image.pdf.count);
  else snprintf(value,sizeof value,"%" PRIu64 " / %u",files->page_target,files->image.pdf.count);
  control_fit_caption((struct ControlRect){pad.x+8,pad.y+40,pad.w-16,32},value,
                      invalid ? DANGER_INK : ACCENT,16,true);
  for (int i=0;i<13;++i) {
    struct ControlRect r = page_pad_key(pad,i);
    if (i == 12) control_icon_action(r,IC_CLOSE,T_cancel_action,false);
    else if (i == 11) control_icon_action(r,IC_CHECK,T_files_hex_jump,files->page_target && !invalid);
    else if (i == 9) control_icon_action(r,IC_BACK,T_backspace,false);
    else {
      char text[] = {"123456789 0"[i],0};
      control_face(r.x,r.y,r.w,r.h,false);
      control_fit_caption(r,text,INK,16,true);
    }
  }
}

static const struct {
  enum Icon icon;
  unsigned key, hint;
} reader_actions[] = {
  {IC_TURN_LEFT,KEY_L,T_reader_turn_left},
  {IC_TURN_RIGHT,KEY_R,T_reader_turn_right},
  {IC_MIRROR,KEY_H,T_reader_mirror},
};
enum { READER_ACTIONS = sizeof reader_actions / sizeof *reader_actions };

static struct ControlRect reader_action_box(int w,int h,int i) {
  return (struct ControlRect){w-12-44*(READER_ACTIONS-i),h-45,40,36};
}

static void draw_image(int w, int h) {
  const struct ImagePreview *image = &files->image;
  bool font = image->font.count != 0;
  int inset = font ? 36 : 0;
  int room = files->preview_h-inset;
  control_card(12,PREVIEW_TOP,w-24,h-PREVIEW_TOP-PREVIEW_FOOT);
  if (font) {
    char title[sizeof files->preview_label+sizeof image->font.style+8];
    const char *family = *image->font.family ? image->font.family : files->preview_label;
    snprintf(title,sizeof title,"%s%s%s",family,*image->font.style ? "  ·  " : "",image->font.style);
    row_label(24,PREVIEW_TOP+4,w-48,30,title,INK,1,false);
    if (!image->font.outlines)
      row_label(24,PREVIEW_TOP+inset,w-48,36,tr(T_files_font_no_outline),DIM,1,false);
  }
  if ((files->reader_zoom || files == readers[0]) && files->preview_w > 0 && room > 0 && !font) {
    int dw, dh;
    reader_dimensions(files,&dw,&dh);
    int left = PREVIEW_EDGE, top = PREVIEW_TOP + PREVIEW_EDGE/3;
    int x = left+reader_axis(files->preview_w,dw,files->pan_x);
    int y = top+reader_axis(room,dh,files->pan_y);
    const uint32_t *filtered = image->pdf.count ? pdf_reduction(&files->image,dw,dh) : NULL;
    linux_image_blit_clipped(x,y,dw,dh,filtered ? filtered : image->pixels,
                             filtered ? (unsigned)dw : image->width,filtered ? (unsigned)dh : image->height,
                             left,top,files->preview_w,room,
                             window_focus() == (files==readers[0] ? WIN_PDF_READER : WIN_IMAGE_VIEWER));
  } else if (files->preview_w > 0 && room > 0 && (!font || image->font.outlines)) {
    int dw = (int)image->width, dh = (int)image->height;
    if (dw > files->preview_w) {
      dh = dh * files->preview_w / dw;
      dw = files->preview_w;
    }
    if (dh > room) {
      dw = dw * room / dh;
      dh = room;
    }
    if (!dw) dw = 1;
    if (!dh) dh = 1;
    int x = (w - dw) / 2, y = PREVIEW_TOP + inset + PREVIEW_EDGE / 3 + (room - dh) / 2;
    if (window_focus() == (files==readers[0] ? WIN_PDF_READER : files==readers[1] ? WIN_IMAGE_VIEWER : WIN_FILES)) {
      linux_image_blit_scaled(x,y,dw,dh,image->pixels,image->width,image->height);
    } else {
      linux_blit_rgb(x,y,dw,dh,image->pixels,image->width,image->height);
    }
  }
  if (files->notice) return;
  bool pdf = image->pdf.count != 0;
  bool pages = pdf || image->font.count > 1;
  if (pages) {
    for (int step = -1; step <= 1; step += 2) {
      unsigned previous = pdf ? T_files_pdf_previous : T_files_font_previous;
      unsigned next = pdf ? T_files_pdf_next : T_files_font_next;
      if (can_step_preview_page(step))
        control_icon_action(preview_page_button(h,step),step < 0 ? IC_BACK : IC_FORWARD,
                            step < 0 ? previous : next,false);
    }
    char count[80];
    if (pdf)
      snprintf(count,sizeof count,tr(T_files_pdf_page),image->pdf.number,image->pdf.count);
    else
      snprintf(count,sizeof count,"%u / %u",image->font.index+1,image->font.count);
    if (pdf && files == readers[0] && w >= 200) {
      struct ControlRect box = reader_page_box(w,h);
      control_face(box.x,box.y,box.w,box.h,files->page_edit);
      if (box.w < 180) snprintf(count,sizeof count,"%u / %u",image->pdf.number,image->pdf.count);
      control_fit_caption(box,count,files->page_edit ? PAPER : INK,15,true);
      control_hint(box,T_reader_jump);
    } else row_label(114,h-45,pdf ? w-172 : 96,36,count,DIM,1,false);
  }
  if (font) {
    char glyphs[64];
    snprintf(glyphs,sizeof glyphs,tr(T_files_font_glyphs),image->font.glyphs);
    int x = pages ? 216 : 18;
    row_label(x,h-45,w-x-62,36,glyphs,DIM,1,false);
  } else if (!pdf) {
    char dimensions[40];
    snprintf(dimensions,sizeof dimensions,"%u × %u",image->source_width,image->source_height);
    const char *caption = tr(T_files_image_dimensions);
    int end = w-12;
    if (files == readers[1] && w >= 164) {
      end = reader_action_box(w,h,0).x-8;
      for (int i=0;i<READER_ACTIONS;i++)
        control_icon_action(reader_action_box(w,h,i),reader_actions[i].icon,reader_actions[i].hint,false);
    }
    int start = 18;
    if (files == readers[1] && end >= 110) {
      for (int step=-1;step<=1;step+=2)
        control_icon_action(preview_page_button(h,step),step < 0 ? IC_BACK : IC_FORWARD,
                            step < 0 ? T_files_preview_previous : T_files_preview_next,false);
      start = 110;
    }
    if (files->turn_failed) {
      if (end > start) label(start,h-36,tr(T_out_of_memory),DIM,1,end-start);
      return;
    }
    if (end >= start+12+text_width(caption)+text_width(dimensions)) {
      label(start,h-36,caption,DIM,1,end-start);
      start += 12+text_width(caption);
    }
    if (end > start) label(start,h-36,dimensions,INK,1,end-start);
  }
}

static void draw_preview_button(int w, int step) {
  if (files->selection < 0 || (preview_neighbor(step) < 0 && !preview_has_page(step))) return;
  int x = preview_button_x(w,step);
  enum Icon icon = step < 0 ? IC_BACK : IC_FORWARD;
  control_icon_action((struct ControlRect){x,8,PREVIEW_NAV_WIDTH,36},icon,
                      step < 0 ? T_files_preview_previous : T_files_preview_next,false);
}

static void draw_hex_page(int w,int h) {
  struct HexPreview *hex = &files->hex;
  struct ListView table = hex_table(w,h);
  if (hex->editing) {
    struct ControlRect jump = hex_jump_button(w,h);
    struct ControlRect clear = hex_offset_clear(w);
    bool focused = window_focus() == WIN_FILES;
    control_field(18,65,w-150,36,focused);
    input_draw_line(28,75,*files->input ? clear.x : w-140,files->input,tr(T_files_hex_offset),focused);
    if (*files->input) {
      linux_icon(IC_CLOSE,clear.x+9,clear.y+10,16,DIM,0);
      control_hint(clear,T_hint_reset_field);
    }
    control_action(jump.x,jump.y,jump.w,IC_FORWARD,tr(T_files_hex_jump),true);
  } else if (hex->ready) {
    char range[120];
    snprintf(range,sizeof range,"0x%" PRIx64 " · %" PRIu64 " %s",hex->offset,hex->total,tr(T_files_hex_bytes));
    label(18,64,range,DIM,1,w-16);
  }
  int columns = hex_columns(w);
  hex->columns = columns;
  hex->visible = table.rows;
  size_t row_count = hex->ready ? hex_row_count(columns) : 0, last = hex_last_row();
  if ((size_t)hex->top > last) hex->top = (int)last;
  bool wide_address = hex->total > UINT32_MAX;
  int address = 24, first_byte = address+text_width(wide_address ? "0000000000000000" : "00000000")+20;
  int stride = text_width("00")+8, ascii = first_byte+columns*stride+12;
  int header = table.area.y-23;
  label(address,header,tr(T_files_hex_offset),DIM,1,first_byte-4);
  label(first_byte,header,tr(T_files_hex_preview),DIM,1,ascii-4);
  label(ascii,header,"ASCII",DIM,1,w-38);
  control_card(12,table.area.y-4,w-24,table.area.h+8);
  if (hex->ready && !row_count) label(address,table.area.y+8,tr(T_files_hex_empty),DIM,1,w-38);
  for (int i=0;i<table.rows && hex->top+i<(int)row_count;++i) {
    int row = hex->top+i;
    size_t begin = (size_t)row*(size_t)columns;
    struct ControlRect rect = list_view_row(table,i);
    list_view_row_draw(rect,false,row%2 != 0);
    char position[24], decoded[17];
    snprintf(position,sizeof position,wide_address ? "%016" PRIx64 : "%08" PRIx64,hex->offset+begin);
    label(address,rect.y+3,position,DIM,1,first_byte-4);
    size_t count = hex->count-begin < (size_t)columns ? hex->count-begin : (size_t)columns;
    for (size_t j=0;j<count;++j) {
      unsigned value = hex->data[begin+j];
      char pair[3];
      snprintf(pair,sizeof pair,"%02x",value);
      int x = first_byte+(int)j*stride;
      label(x,rect.y+3,pair,INK,1,x+stride);
      decoded[j] = value >= 32 && value <= 126 ? (char)value : '.';
    }
    decoded[count] = 0;
    label(ascii,rect.y+3,decoded,DIM,1,table.area.x+table.area.w-4);
  }
  scroll_bar_draw(file_bar(w,h),&files->main_scroll);
  if (files_can_transfer(FILE_COPY)) {
    struct ControlRect copy = hex_copy_button(h);
    control_icon_action(copy,IC_COPY,T_clipboard_copy,false);
  }
  if (hex->ready && !hex->editing && files->child <= 0)
    control_icon_action(hex_jump_button(w,h),IC_FORWARD,T_files_hex_offset,false);
  if (hex->stale && files->child <= 0) {
    struct ControlRect reload = hex_reload_button(h);
    control_icon_action(reload,IC_RELOAD,T_hardware_refresh,false);
  }
  for (int step=-1;step<=1;step+=2) {
    if (!can_change_hex_page(step)) continue;
    struct ControlRect button = hex_change_button(w,h,step);
    control_icon_action(button,step < 0 ? IC_UP : IC_DOWN,step < 0 ? T_previous : T_next,false);
  }
  if (files->notice) {
    int x = hex->editing ? 18 : hex->ready ? 112 : 64;
    label(x,h-36,tr(files->notice),DIM,1,w-120);
  }
}

static void table_cell_label(char display[TABLE_CELL_BYTES*3+1],const char *cell) {
  char *out = display;
  while (*cell) {
    if (*cell == '\n' || *cell == '\r') {
      memcpy(out,"↵",3);
      out += 3;
      if (*cell == '\r' && cell[1] == '\n') ++cell;
    } else if (*cell == '\t') {
      memcpy(out,"⇥",3);
      out += 3;
    } else {
      *out++ = *cell;
    }
    ++cell;
  }
  *out = 0;
}

static void draw_table_preview(int w,int h) {
  struct TablePreview *table = files->table_preview;
  struct ListView list = table_rows_view(w,h);
  table->visible_rows = list.rows;
  int columns = table_columns_visible(list);
  if (columns > table->columns) columns = table->columns;
  table->visible_columns = columns;
  int last_row = max_top(table->rows,list.rows), last_col = max_top(table->columns,columns);
  if (table->top > last_row) table->top = last_row;
  if (table->left > last_col) table->left = last_col;
  int grid = list.area.x+TABLE_GUTTER, width = table_column_width(list,table);
  control_card(12,52,w-24,list.area.y+list.area.h-48);
  if (!table->rows) row_label(22,62,w-44,36,tr(T_files_table_empty),DIM,1,false);
  for (int j = 0; j < columns; ++j) {
    char name[] = {(char)('A'+table->left+j),0};
    row_label(grid+j*width,54,width,24,name,DIM,1,true);
  }
  rect(list.area.x,79,list.area.w,1,LINE);
  for (int i = 0; i < list.rows && table->top+i < table->rows; ++i) {
    int row = table->top+i;
    struct ControlRect r = list_view_row(list,i);
    list_view_row_draw(r,false,row%2 != 0);
    char number[16];
    snprintf(number,sizeof number,"%d",row+1);
    row_label(r.x,r.y,TABLE_GUTTER,r.h,number,DIM,1,true);
    for (int j = 0; j < columns; ++j) {
      int col = table->left+j, x = grid+j*width;
      uint16_t offset = table->offsets[row][col];
      bool selected = row == table->row && col == table->col;
      if (selected) control_face(x+1,r.y+1,width-2,r.h-2,true);
      else rect(x,r.y,1,r.h,LINE);
      if (offset) {
        char display[TABLE_CELL_BYTES*3+1];
        table_cell_label(display,table->data+offset);
        row_label(x+8,r.y,width-16,r.h,display,selected ? PAPER : INK,1,false);
      }
    }
  }
  scroll_bar_draw(file_bar(w,h),&files->main_scroll);
  if (files_can_transfer(FILE_COPY))
    control_icon_action(table_copy_button(h),IC_COPY,T_clipboard_copy,false);
  if (table->left > 0)
    control_icon_action(table_column_button(w,h,-1),IC_BACK,T_files_table_previous_column,false);
  if (table->left < last_col)
    control_icon_action(table_column_button(w,h,1),IC_FORWARD,T_files_table_next_column,false);
  char summary[160];
  unsigned status = files->notice ? files->notice : table->limits ? T_files_table_subset : 0;
  snprintf(summary,sizeof summary,"%d × %d%s%s",table->rows,table->columns,
           status ? " · " : "",status ? tr(status) : "");
  row_label(62,h-45,w-170,36,summary,files->notice ? INK : DIM,1,false);
}

static void draw_preview(int w, int h) {
  bool table = files->view == TABLE_VIEW, mode = table || can_preview_table();
  control_icon_action(file_view_back,IC_BACK,T_back,false);
  label(62,20,files->preview_label,INK,1,(mode ? table_mode_button(w).x : preview_button_x(w,-1))-10);
  if (files->child > 0) {
    linux_activity(w-38,15,ACCENT);
  } else {
    draw_preview_button(w,-1);
    draw_preview_button(w,1);
    if (mode) control_icon_action(table_mode_button(w),table ? IC_FILE : IC_APPS,
                                  table ? T_files_table_text : T_files_table_preview,false);
  }
  if (table) { draw_table_preview(w,h); return; }
  if (files->view == HEX_PREVIEW) { draw_hex_page(w,h); return; }
  if (files->view == IMAGE) {
    draw_image(w,h);
    if (can_export_image()) control_icon_action(image_export_button(w,h),IC_UPLOAD,T_files_image_export,false);
  } else {
    control_card(12,52,w-24,h-103);
    if (files->view == TEXT) {
      int bottom = h - 58;
      int top = files->truncated || files->preview_line ? 88 : 62;
      if (files->preview_line) {
        char line[96];
        snprintf(line,sizeof line,tr(T_files_search_line),files->preview_line);
        label(22,60,line,DIM,1,w-22);
        if (files->truncated)
          label(34+text_width(line),60,tr(T_files_search_excerpt),DIM,1,w-22);
      } else if (files->truncated) label(22,60,tr(T_files_truncated),DIM,1,w-22);
      /* 換頁時保留一段重疊，便於接續閱讀。 */
      files->text_page_lines = bottom-top >= 40 ? (bottom-top)/20-1 : 1;
      int height = wrap(22,top-files->text_scroll,w-22,files->text,top,bottom,INK) + files->text_scroll;
      files->text_end = height > bottom ? height-bottom : 0;
      struct ControlRect previous = text_page_button(w,h,-1), next = text_page_button(w,h,1);
      if (can_edit_preview()) {
        control_icon_action(text_edit_button(h),IC_FILE,T_text_edit,false);
        if (!files->editor_session && terminal_can_open_tab()) {
          control_icon_action(terminal_edit_button(h),IC_CONSOLE,T_files_edit_terminal,false);
        }
      }
      if (files->text_scroll) control_icon_action(previous,IC_UP,T_previous,false);
      if (files->text_scroll < files->text_end) control_icon_action(next,IC_DOWN,T_next,false);
    }
  }
  if (can_switch_hex(w,h)) {
    control_icon_action(hex_switch_button(w,h),IC_CONSOLE,T_files_hex_preview,false);
  }
  if (files->notice) {
    int y = files->view == PREVIEW_ITEM ? 76 : h - 36;
    int right = files->view == TEXT ? text_page_button(w,h,-1).x-8 : w-18;
    label(22,y,tr(files->notice),INK,1,right);
  }
}

static void draw_folders(int h, bool trash, bool folder_menu) {
  tree_roots();
  struct ListView list = folder_rows(h);
  const struct FolderNode *target = folder_menu ? folder_menu_node() : NULL;
  int pinned_rows = shortcut_rows(), first_tree = tree_start(), total = sidebar_count();
  bool active_pin = !trash && favorite_index(files->dir) >= 0;
  bool active_volume = false;
  if (!trash)
    for (int i = 0; i < volumes.count; ++i)
      if (!strcmp(volumes.items[i].path,files->dir)) { active_volume = true; break; }
  int last = max_top(total,list.rows);
  int keyboard_row = window_focus() == WIN_FILES && !folder_menu && !files->confirmation ?
                     sidebar_focus_row() : SIDEBAR_NO_ROW;
  if (workspace.tree_top > last) workspace.tree_top = last;
  for (int row = 0; row < list.rows && workspace.tree_top+row < total; row++) {
    int index = workspace.tree_top+row;
    struct ControlRect r = list_view_row(list,row);
    if (index == keyboard_row) control_field(r.x-2,r.y,r.w+4,r.h,true);
    if (index < pinned_rows) {
      if (!index) {
        row_label(r.x+11,r.y,r.w-18,r.h,tr(T_files_favorites),DIM,1,false);
      } else {
        const struct Favorite *pin = &workspace.favorites[index-1];
        bool selected = folder_menu ? workspace.menu_shortcut && !strcmp(pin->path,workspace.menu_path) :
                        active_pin && !strcmp(pin->path,files->dir);
        list_view_row_draw(r,selected,false);
        linux_icon(IC_BOOKMARK,r.x+10,r.y+(r.h-18)/2,18,ACCENT,0);
        row_label(r.x+35,r.y,r.w-38,r.h,pin->label,INK,1,false);
      }
      continue;
    }
    if (index >= volume_start()) {
      const struct Volume *volume = sidebar_volume(index);
      if (!volume) {
        bool header = index == volume_start();
        if (header) rect(r.x+8,r.y+4,r.w-12,1,LINE);
        int gap = header ? 7 : 0;
        row_label(r.x+11,r.y+gap,r.w-18,r.h-gap,tr(header ? T_files_locations : T_files_more_volumes),DIM,1,false);
        continue;
      }
      bool selected = folder_menu ? workspace.menu_volume == volume->id && !strcmp(workspace.menu_path,volume->path) :
                      active_volume && !active_pin && !strcmp(files->dir,volume->path);
      list_view_row_draw(r,selected,false);
      linux_icon(volume->network ? IC_CABLE : IC_DISK,r.x+10,r.y+(r.h-18)/2,18,volume->token ? DIM : ACCENT,0);
      int right = r.x+r.w-3;
      if (volume->token || removable_location(volume->path)) {
        struct ControlRect button = volume_eject(r);
        right = button.x-3;
        linux_icon(volume->token ? IC_ADD : IC_EJECT,button.x+6,button.y+(button.h-16)/2,16,ACCENT,0);
        control_hint(button,volume->token ? T_files_mount : T_files_unmount);
      }
      row_label(r.x+35,r.y,right-r.x-35,r.h,volume->label,INK,1,false);
      continue;
    }
    if (first_tree && index == first_tree) rect(r.x+8,r.y,r.w-12,1,LINE);
    const struct FolderNode *node = &workspace.tree[index-first_tree];
    const char *path = tree_path(node);
    bool selected = folder_menu ? node == target :
                    !active_pin && !active_volume && !trash && path && !strcmp(path,files->dir);
    enum Icon icon = node->title == T_files_root ? IC_DISK : node->next ? IC_DOWN : IC_FOLDER;
    tree_view_draw_row(r,node->depth,node->expanded,!node->next,selected,
                       icon,node->title ? tr(node->title) : node->name);
    if (!node->next)
      control_hint(tree_view_disclosure_box(r,node->depth),
                   node->expanded ? T_files_collapse_folder : T_files_expand_folder);
  }
  scroll_bar_draw(folder_bar(list),&workspace.tree_scroll);
}

static void draw_info_columns(struct ListView list,int index,const char *name,const char *value,int label_percent) {
  int row = index-files->info->top;
  if (row < 0 || row >= list.rows) return;
  struct ControlRect r = list_view_row(list,row);
  list_view_row_draw(r,false,index%2!=0);
  int split = r.w*label_percent/100;
  row_label(r.x+10,r.y,split-16,r.h,name,DIM,1,false);
  row_label(r.x+split,r.y,r.w-split-10,r.h,value ? value : "—",INK,1,false);
}

static void draw_info_row(struct ListView list, int index, unsigned key, const char *value) {
  draw_info_columns(list,index,tr(key),value,40);
}

static void format_info_size(char *output, size_t capacity, uint64_t bytes) {
  static const char *units[] = {"B","KiB","MiB","GiB","TiB","PiB","EiB"};
  size_t unit = 0;
  double scaled = (double)bytes;
  while (scaled >= 1024 && unit+1 < sizeof units/sizeof units[0]) { scaled /= 1024; unit++; }
  if (unit) snprintf(output,capacity,"%.1f %s (%" PRIu64 " B)",scaled,units[unit],bytes);
  else snprintf(output,capacity,"%" PRIu64 " B",bytes);
}

static void format_compact_size(char *output, size_t capacity, uint64_t bytes) {
  format_info_size(output,capacity,bytes);
  char *precise = strstr(output," (");
  if (precise) *precise = 0;
}

static double transfer_fraction(const struct FileTransferProgress *progress) {
  uint64_t done = progress->size ? progress->copied : progress->done;
  uint64_t total = progress->size ? progress->size : progress->total;
  return total ? (double)(done > total ? total : done)/(double)total : 0;
}

static void transfer_meter(int x,int y,int width,double fraction) {
  rounded(x,y,width,7,3,LINE);
  int fill = (int)(fraction*width);
  if (fill) rounded(x,y,fill,7,3,ACCENT);
}

struct TransferRow { const struct TransferRecord *record; struct Files *tab; };

static size_t transfer_rows_count(void) {
  size_t count = transfer_view.count;
  for (int i = 0; i < tab_count; ++i) count += tabs[i]->transfer.id != 0;
  for (const struct Files *tab = closed_tabs; tab; tab = tab->closed_next) count += tab->transfer.id != 0;
  return count;
}

static struct TransferRow transfer_row(size_t index) {
  for (int i = 0; i < tab_count; ++i) {
    if (!tabs[i]->transfer.id) continue;
    if (index == 0) return (struct TransferRow){&tabs[i]->transfer,tabs[i]};
    --index;
  }
  for (struct Files *tab = closed_tabs; tab; tab = tab->closed_next) {
    if (!tab->transfer.id) continue;
    if (index == 0) return (struct TransferRow){&tab->transfer,tab};
    --index;
  }
  return (struct TransferRow){index < transfer_view.count ? &transfer_view.history[index] : NULL,NULL};
}

static struct Files *live_transfer(uint64_t id) {
  if (!id) return NULL;
  for (int i = 0; i < tab_count; ++i)
    if (tabs[i]->transfer.id == id) return tabs[i];
  for (struct Files *tab = closed_tabs; tab; tab = tab->closed_next)
    if (tab->transfer.id == id) return tab;
  return NULL;
}

size_t files_transfers_status(uint64_t offset,char *out,size_t capacity) {
  enum { TRANSFER_PAGE = 16 };
  size_t count = transfer_rows_count(), first = offset < count ? (size_t)offset : count;
  size_t end = count-first > TRANSFER_PAGE ? first+TRANSFER_PAGE : count;
  int bytes = snprintf(out,capacity,"v1\t%zu\n",end < count ? end : 0);
  if (bytes < 0 || (size_t)bytes >= capacity) return 0;
  size_t used = (size_t)bytes;
  for (size_t index = first; index < end; ++index) {
    struct TransferRow row = transfer_row(index);
    const struct TransferRecord *job = row.record;
    const struct FileTransferProgress *p = row.tab ? &row.tab->progress : NULL;
    const char *kind = job->title == T_files_transfer_move ? "move" :
                       job->title == T_files_transfers_title ? "drop" : "copy";
    const char *state = p ? (p->stopping ? "stopping" : p->pending == 'h' ? "pausing" :
                             p->pending == 'r' ? "resuming" : p->paused ? "paused" :
                             p->total ? "running" : "preparing") :
                       job->error == T_files_transfer_cancelled ? "cancelled" :
                       job->error || job->failed ? "failed" : "completed";
    bytes = snprintf(out+used,capacity-used,"%" PRIu64 "\t%s\t%s\t%d\t%" PRIu64 "\t%" PRIu64
                     "\t%u\t%" PRIu64 "\t%" PRIu64 "\t%s\n",
                     job->id,kind,state,p && p->pausable,p ? p->done : job->done,
                     p ? p->total : (uint64_t)job->done+job->failed,job->failed,
                     p ? p->copied : 0,p ? p->size : 0,job->folders);
    if (bytes < 0 || (size_t)bytes >= capacity-used) return 0;
    used += (size_t)bytes;
  }
  return used;
}

unsigned char files_transfers_control(uint64_t id,char action) {
  struct Files *tab = live_transfer(id);
  if (!tab || tab->child <= 0 || tab->stream < 0) return 't';
  struct FileTransferProgress *p = &tab->progress;
  if (action == 'c') return p->stopping ? 's' : transfer_send(tab,action) ? 'q' : 'e';
  if (action != 'h' && action != 'r') return 'e';
  if (p->stopping) return 'b';
  if (p->pending) return p->pending == action ? 'q' : 'b';
  if (!p->pausable) return 'n';
  if (p->paused == (action == 'h')) return 's';
  return transfer_send(tab,action) ? 'q' : 'e';
}

static struct ListView transfer_rows(int w,int h) {
  enum { HEIGHT = 83 };
  int height = h-24;
  if (height > HEIGHT*TRANSFER_VISIBLE) height = HEIGHT*TRANSFER_VISIBLE;
  return list_view((struct ControlRect){12,10,w-42,height},HEIGHT);
}

static struct ScrollBar transfer_scrollbar(int w,int h) {
  struct ListView list = transfer_rows(w,h);
  return scroll_bar((struct ControlRect){w-26,list.area.y,18,list.area.h},
                    transfer_rows_count(),(size_t)list.rows,transfer_view.first);
}

static struct ControlRect transfer_row_cancel(struct ControlRect row) {
  return (struct ControlRect){row.x+row.w-CONTROL_QUICK_WIDTH-7,row.y+8,CONTROL_QUICK_WIDTH,CONTROL_QUICK_HEIGHT};
}

static unsigned transfer_status_title(const struct FileTransferProgress *p) {
  if (p->stopping) return T_files_transfer_stopping;
  if (p->pending == 'h') return T_files_transfer_pausing;
  if (p->pending == 'r') return T_files_transfer_resuming;
  return p->paused ? T_files_transfer_paused : 0;
}

void files_transfers_draw(int w,int h) {
  struct ListView list = transfer_rows(w,h);
  size_t count = transfer_rows_count(), last = scroll_last(count,(size_t)list.rows);
  if (transfer_view.first > last) transfer_view.first = last;
  transfer_view.shown = 0;
  if (!count) {
    control_card(12,12,w-24,54);
    row_label(24,12,w-48,54,tr(T_files_transfers_empty),DIM,1,false);
    return;
  }
  for (int i = 0; i < list.rows && transfer_view.first+(size_t)i < count; ++i) {
    struct TransferRow item = transfer_row(transfer_view.first+(size_t)i);
    const struct TransferRecord *job = item.record;
    struct ControlRect row = list_view_row(list,i), cancel = transfer_row_cancel(row);
    struct ControlRect pause = transfer_pause_button(cancel);
    bool pausable = item.tab && item.tab->progress.pausable && !item.tab->progress.stopping;
    int text_width = (pausable ? pause.x : cancel.x)-row.x-18;
    transfer_view.rendered[transfer_view.shown++] = job->id;
    control_card(row.x,row.y+2,row.w,row.h-6);
    list_view_row_draw(row,job->id == transfer_view.selected,false);
    row_label(row.x+10,row.y+7,text_width,20,tr(job->title),INK,1,false);
    row_label(row.x+10,row.y+28,text_width,20,job->folders,DIM,1,false);
    char status[220];
    if (item.tab) {
      const struct FileTransferProgress *p = &item.tab->progress;
      double fraction = transfer_fraction(p);
      unsigned title = transfer_status_title(p);
      const char *caption = title ? tr(title) : "", *separator = title ? " · " : "";
      if (!p->total) snprintf(status,sizeof status,"%s",title ? caption : tr(T_files_transfer_working));
      else if (p->size) {
        char sent[48], total[48];
        format_compact_size(sent,sizeof sent,p->copied);
        format_compact_size(total,sizeof total,p->size);
        snprintf(status,sizeof status,"%s%s%s / %s  ·  %u%%",caption,separator,sent,total,(unsigned)(fraction*100));
      } else snprintf(status,sizeof status,"%s%s%" PRIu64 " / %" PRIu64,caption,separator,p->done,p->total);
      if (p->total) transfer_meter(row.x+10,row.y+70,row.w-20,fraction);
      if (p->stopping || !p->total) linux_activity(cancel.x+10,cancel.y+7,ACCENT);
      else if (item.tab->stream >= 0) control_icon_action(cancel,IC_CLOSE,T_cancel_action,false);
      if (pausable && item.tab->stream >= 0) draw_transfer_pause(pause,p);
    } else if (job->done || job->failed) {
      unsigned caption = job->error == T_files_transfer_cancelled ? T_files_batch_stopped : T_files_batch_result;
      int used = snprintf(status,sizeof status,tr(caption),job->done,job->failed);
      if (job->error && job->error != T_files_transfer_cancelled && used >= 0 && (size_t)used < sizeof status)
        snprintf(status+used,sizeof status-(size_t)used,"  ·  %s",tr(job->error));
    } else snprintf(status,sizeof status,"%s",tr(job->error));
    row_label(row.x+10,row.y+48,row.w-20,20,status,job->error ? INK : DIM,1,false);
  }
  scroll_bar_draw(transfer_scrollbar(w,h),&transfer_view.scroll);
}

void files_transfers_tap(int x,int y,int w,int h) {
  struct ListView list = transfer_rows(w,h);
  if (scroll_bar_press(transfer_scrollbar(w,h),&transfer_view.scroll,x,y,hal.millis(),&transfer_view.first)) {
    desktop_invalidate();
    return;
  }
  int row = list_view_hit(list,x,y);
  if (row < 0 || (size_t)row >= transfer_view.shown) return;
  transfer_view.selected = transfer_view.rendered[row];
  struct Files *tab = live_transfer(transfer_view.selected);
  if (tab && tab->progress.total) {
    struct ControlRect cancel = transfer_row_cancel(list_view_row(list,row));
    if (control_contains(cancel,x,y)) stop_transfer(tab);
    else if (control_contains(transfer_pause_button(cancel),x,y)) toggle_transfer_pause(tab);
  }
  desktop_invalidate();
}

void files_transfers_scroll(int lines,int w,int h) {
  struct ScrollBar bar = transfer_scrollbar(w,h);
  transfer_view.first = scroll_step(transfer_view.first,bar.last,lines);
  scroll_bar_show(&transfer_view.scroll,hal.millis());
  desktop_invalidate();
}

void files_transfers_hover(int x,int y,int w,int h) {
  if (scroll_bar_hover(transfer_scrollbar(w,h),&transfer_view.scroll,x,y,hal.millis())) desktop_invalidate();
}

bool files_transfers_motion(int y,bool down,int w,int h) {
  if (!transfer_view.scroll.dragging) return false;
  if (scroll_bar_motion(transfer_scrollbar(w,h),&transfer_view.scroll,y,down,hal.millis(),&transfer_view.first))
    desktop_invalidate();
  return true;
}

void files_transfers_tick(uint64_t now) {
  if (scroll_bar_tick(&transfer_view.scroll,now) && window_content_visible(WIN_FILE_TRANSFERS)) desktop_invalidate();
}

void files_transfers_close(void) {
  transfer_view.selected = transfer_view.first = transfer_view.shown = 0;
  transfer_view.scroll = (struct ScrollBarInput){0};
}

bool files_transfers_key(unsigned key,bool down,int w,int h) {
  if (!down) return true;
  if (key == KEY_ESCAPE) { window_close(WIN_FILE_TRANSFERS); return true; }
  if (key == KEY_ENTER || key == KEY_KP_ENTER || key == KEY_SPACE) {
    struct Files *tab = live_transfer(transfer_view.selected);
    if (key == KEY_SPACE) toggle_transfer_pause(tab);
    else if (tab && tab->progress.total) stop_transfer(tab);
    return true;
  }
  if (key != KEY_UP && key != KEY_DOWN && key != KEY_PAGEUP && key != KEY_PAGEDOWN &&
      key != KEY_HOME && key != KEY_END) return false;
  size_t count = transfer_rows_count();
  if (!count) return true;
  size_t index = 0, shown = (size_t)transfer_rows(w,h).rows;
  while (index < count && transfer_row(index).record->id != transfer_view.selected) ++index;
  if (key == KEY_HOME) index = 0;
  else if (key == KEY_END) index = count-1;
  else if (index == count) index = key == KEY_UP || key == KEY_PAGEUP ? count-1 : 0;
  else {
    int step = key == KEY_UP ? -1 : key == KEY_DOWN ? 1 : key == KEY_PAGEUP ? -(int)shown : (int)shown;
    index = scroll_step(index,count-1,step);
  }
  transfer_view.selected = transfer_row(index).record->id;
  if (index < transfer_view.first) transfer_view.first = index;
  else if (shown && index >= transfer_view.first+shown) transfer_view.first = index-shown+1;
  scroll_bar_show(&transfer_view.scroll,hal.millis());
  desktop_invalidate();
  return true;
}

static void draw_transfer_progress(int w,int h) {
  const struct FileTransferProgress *transfer = &files->progress;
  const struct ControlRect cancel = transfer_cancel_button(w,h);
  const struct ControlRect pause = transfer_pause_button(cancel);
  int x = (files->view == SEARCH_RESULTS || files->view == ZIP_CONTENT ||
           files->view == IMAGE_EXPORT ? 12 : content_left(w))+4;
  int right = (transfer->pausable && !transfer->stopping ? pause.x : cancel.x)-16, width = right-x;
  unsigned title = files->request == ZIP_PACK ?
    (transfer->stopping ? T_files_zip_stopping : T_files_zip_compressing) :
    files->request == ZIP_MEMBER ?
    (transfer->stopping ? T_files_transfer_stopping : T_files_zip_extracting) :
    files->request == ZIP_VERIFY ?
    (transfer->stopping ? T_files_transfer_stopping : T_files_archive_verify_running) :
    transfer->stopping ? T_files_transfer_stopping :
    files->request == CREATE_MANIFEST ? T_files_manifest_creating :
    files->request == EXPORT_IMAGE ? T_files_image_export_working :
    files->request == BATCH_DROP ? T_files_transfer_working :
    files->request == MOVE_ITEM || files->request == BATCH_MOVE || files->request == BATCH_GROUP ?
    T_files_transfer_moving : T_files_transfer_copying;
  unsigned state_title = transfer_status_title(transfer);
  if (state_title && !transfer->stopping) title = state_title;
  double fraction = transfer_fraction(transfer);
  if (width > 0) {
    label(x,h-63,tr(title),INK,1,right);
    if (files->request == CREATE_MANIFEST && !transfer->total) {
      if (!transfer->stopping) linux_activity(x+10,h-36,ACCENT);
    } else {
      char size[48], status[180];
      format_compact_size(size,sizeof size,transfer->copied);
      if (transfer->size) {
        char target[48];
        format_compact_size(target,sizeof target,transfer->size);
        snprintf(status,sizeof status,"%s / %s  ·  %u%%",size,target,(unsigned)(fraction*100));
      } else if (files->request == BATCH_GROUP)
        snprintf(status,sizeof status,"%" PRIu64 " / %" PRIu64,transfer->done,transfer->total);
      else if (files->request == EXPORT_IMAGE)
        snprintf(status,sizeof status,"%u%%",(unsigned)(fraction*100));
      else snprintf(status,sizeof status,"%" PRIu64 " / %" PRIu64 "  ·  %s",transfer->done,transfer->total,size);
      label(x,h-43,status,DIM,1,right);
      transfer_meter(x,h-19,width,fraction);
    }
  }
  if (!transfer->stopping) control_action(cancel.x,cancel.y,cancel.w,IC_CLOSE,tr(T_cancel_action),false);
  else linux_activity(cancel.x+cancel.w/2-10,cancel.y+7,ACCENT);
  if (files->stream >= 0) draw_transfer_pause(pause,transfer);
}

static void draw_image_export(int w,int h) {
  const struct ImageExportView *view = &files->image_export;
  bool busy = files->child > 0, progress = transfer_active();
  if (!busy) {
    if (window_focus() == WIN_FILES && view->focus == EXPORT_BACK)
      rounded(file_view_back.x-2,file_view_back.y-2,file_view_back.w+4,file_view_back.h+4,CONTROL_RADIUS,ACCENT);
    control_icon_action(file_view_back,IC_BACK,T_back,false);
  }
  row_label(busy ? 18 : 62,4,w-(busy ? 36 : 78),44,tr(T_files_image_export),INK,2,false);
  label(18,49,files->preview_label,DIM,1,w-(busy ? 50 : 16));
  label(20,71,tr(T_files_image_export_format),DIM,1,w-16);
  label(20,145,tr(T_files_image_export_size),DIM,1,w-16);
  const char *options[] = {"PNG","JPEG","WebP",tr(T_files_image_export_original),"1920 px","1024 px"};
  for (enum ImageExportChoice choice = EXPORT_PNG; choice <= EXPORT_1024; ++choice) {
    struct ControlRect box = image_export_choice(choice,w,h);
    bool selected = choice == view->format || choice == view->size;
    if (!busy && choice == view->focus && window_focus() == WIN_FILES)
      rounded(box.x-2,box.y-2,box.w+4,box.h+4,CONTROL_RADIUS,ACCENT);
    control_row(box.x,box.y,box.w,box.h,selected);
    row_label(box.x,box.y,box.w,box.h,options[choice-EXPORT_PNG],busy ? DIM : INK,1,true);
  }
  if (progress) { draw_transfer_progress(w,h); return; }
  if (busy) {
    linux_activity(16,h-41,ACCENT);
    row_label(44,h-45,w-60,36,tr(T_files_image_export_working),DIM,1,false);
    return;
  }
  struct ControlRect next = image_export_choice(EXPORT_NEXT,w,h);
  label(20,205,tr(T_files_image_export_single),DIM,1,w-20);
  if (view->format == EXPORT_JPEG && !files->notice)
    label(20,225,tr(T_files_image_export_white),DIM,1,next.x-8);
  if (window_focus() == WIN_FILES && view->focus == EXPORT_NEXT)
    rounded(next.x-2,next.y-2,next.w+4,next.h+4,CONTROL_RADIUS,ACCENT);
  control_action(next.x,next.y,next.w,IC_FORWARD,tr(T_next_step),true);
  if (files->notice == T_files_image_export_saved) {
    char status[144];
    snprintf(status,sizeof status,"%s  ·  %" PRIu64 " × %" PRIu64,
             tr(files->notice),view->width,view->height);
    row_label(16,h-45,next.x-26,36,status,INK,1,false);
  } else if (files->notice) row_label(16,h-45,next.x-26,36,tr(files->notice),INK,1,false);
}

static const unsigned column_captions[] = {T_files_name,T_files_info_kind,T_files_size,T_files_info_modified};

static void draw_sort_headers(int w,const struct FileColumns *columns) {
  rect(columns->edge[0],DIRECTORY_TOP-1,columns->edge[SORT_COLUMNS]-columns->edge[0],1,LINE);
  for (enum SortColumn column = SORT_NAME; column < SORT_COLUMNS; ++column) {
    struct ControlRect r = sort_column(columns,column);
    int x = r.x+sort_inset(column), right = r.x+r.w-8;
    bool selected = column == files->order.column;
    const char *caption = tr(column_captions[column]);
    if (column == SORT_KIND) control_hint(r,T_files_sort_kind_hint);
    if (selected) {
      int icon = x+text_width(caption)+5;
      if (icon > right-14) icon = right-14;
      right = icon-3;
      linux_icon(files->order.descending ? IC_DOWN : IC_UP,icon,r.y+8,14,ACCENT,0);
    }
    row_label(x,r.y,right-x,r.h,caption,selected ? ACCENT : DIM,1,false);
  }
  if (adjustable_columns(w))
    for (int boundary = 1; boundary < SORT_COLUMNS; ++boundary) {
      struct ControlRect handle = column_handle(columns,boundary);
      rect(columns->edge[boundary],handle.y+5,1,handle.h-10,LINE);
      control_hint(handle,T_files_resize_column);
    }
}

static void draw_selection_box(int x,int y,bool selected,bool focused) {
  const int size = 18, inset = focused ? 2 : 1;
  rounded(x,y,size,size,4,selected || focused ? ACCENT : LINE);
  if (selected) linux_icon(IC_CHECK,x+1,y+1,size-2,PAPER,0);
  else rounded(x+inset,y+inset,size-2*inset,size-2*inset,3,PAPER);
}

static const char *entry_kind_label(const struct Entry *entry,char extension[NAME*3]) {
  if (entry->kind != 'f') return tr(file_info_kind(entry->kind));
  const char *dot = strrchr(entry->label,'.');
  if (!dot || dot == entry->label || !dot[1]) return tr(T_files_info_file);
  snprintf(extension,NAME*3,"%s",dot+1);
  for (char *c = extension; *c; ++c) if (*c >= 'a' && *c <= 'z') *c -= 'a'-'A';
  return extension;
}

static void column_values(const struct Entry *entry,char size[32],char extension[NAME*3],
                          const char *values[SORT_COLUMNS]) {
  if (entry->kind == 'f') format_compact_size(size,32,entry->size);
  values[SORT_NAME] = entry->label;
  values[SORT_KIND] = entry_kind_label(entry,extension);
  values[SORT_SIZE] = entry->kind == 'f' ? size : "—";
  values[SORT_MODIFIED] = *entry->date ? entry->date : "—";
}

static void visible_column_widths(int widths[SORT_COLUMNS]) {
  for (enum SortColumn column = SORT_NAME; column < SORT_COLUMNS; ++column)
    widths[column] = text_width(tr(column_captions[column]))+sort_inset(column)+30;
  for (int i = files->top; i < files->count && i < files->top+files->visible; ++i) {
    const struct Entry *entry = &files->entries[i];
    char size[32], extension[NAME*3];
    const char *values[SORT_COLUMNS];
    column_values(entry,size,extension,values);
    int tags = 0;
    for (unsigned color = 0; color < TAG_COUNT; ++color)
      if (entry->tags & (1u<<color)) tags += 12;
    for (enum SortColumn column = SORT_NAME; column < SORT_COLUMNS; ++column) {
      int width = text_width(values[column])+sort_inset(column)+14+(column == SORT_NAME ? tags : 0);
      if (width > widths[column]) widths[column] = width;
    }
  }
}

bool files_fit_columns(int w,bool reset) {
  if (!adjustable_columns(w)) return false;
  files_drag_cancel();
  if (reset) {
    memset(column_fractions,0,sizeof column_fractions);
    desktop_invalidate();
    return true;
  }
  struct FileColumns columns = file_columns(w);
  int desired[SORT_COLUMNS];
  visible_column_widths(desired);
  int spare = columns.edge[SORT_COLUMNS]-columns.edge[0]-column_minimum_total();
  // 先讓日期與大小完整可讀，剩餘寬度留給檔名。
  for (int column = SORT_MODIFIED; column > SORT_NAME; --column) {
    int minimum = column_minimum((enum SortColumn)column);
    int extra = desired[column] > minimum ? desired[column]-minimum : 0;
    if (extra > spare) extra = spare;
    columns.edge[column] = columns.edge[column+1]-minimum-extra;
    spare -= extra;
  }
  remember_columns(&columns);
  return true;
}

static void draw_sort_entry(const struct FileColumns *columns,int y,const struct Entry *entry) {
  char size[32], extension[NAME*3];
  const char *values[SORT_COLUMNS];
  column_values(entry,size,extension,values);
  for (enum SortColumn column = SORT_NAME; column < SORT_COLUMNS; ++column) {
    struct ControlRect r = sort_column(columns,column);
    int inset = sort_inset(column);
    int right = r.x+r.w-8;
    if (column == SORT_NAME) {
      for (int color = TAG_COUNT-1; color >= 0 && right-r.x-inset >= 38; --color) {
        if (!(entry->tags & (1u<<color))) continue;
        right -= 12;
        rounded(right,y+(ROW-8)/2,8,8,4,tag_colors[color].color);
      }
    }
    row_label(r.x+inset,y,right-r.x-inset,ROW,values[column],column == SORT_NAME ? INK : DIM,1,false);
  }
}

/* 資料夾先採用使用者標籤。其餘依檔名穩定配色，重新排序仍使用相同封面。 */
static unsigned folder_tone(const struct Entry *entry) {
  static const unsigned tones[] = {0xdfad57,0x589dc9,0x83a774,0x57a9a4,0xad91bf};
  for (int i=0; i<TAG_COUNT; ++i)
    if (entry->tags & (1u<<i)) return tag_colors[i].color;
  uint32_t hash = 2166136261u;
  for (const unsigned char *c=(const unsigned char *)entry->name; *c; ++c) hash=(hash ^ *c)*16777619u;
  return tones[hash%(sizeof tones/sizeof *tones)];
}
static unsigned file_tint(unsigned base,unsigned accent,unsigned weight) {
  unsigned mask=0xff00ff;
  base=theme_resolve(base);
  accent=theme_resolve(accent);
  return ((((base&mask)*(256-weight)+(accent&mask)*weight)>>8)&mask) |
         ((((base&0xff00)*(256-weight)+(accent&0xff00)*weight)>>8)&0xff00);
}
static void draw_folder_cover(int cx,int cy,int size,unsigned tone) {
  int x=cx-size/2, y=cy-size/3, h=size*2/3;
  unsigned shade=file_tint(tone,0x22252b,48);
  rounded(x,y,size*2/5,h/2,4,shade);
  rounded(x,y+h/6,size,h-h/6,5,shade);
  rounded(x+3,y+h/3-2,size-6,h/2,3,file_tint(tone,0xffffff,200));
  rounded(x,y+h/3+2,size,h*2/3,5,tone);
  rect(x+5,y+h-2,size-10,1,file_tint(tone,0xffffff,48));
}
static void draw_document_cover(int cx,int cy,int height,unsigned tone,const struct Entry *entry) {
  if (height>64) height=64;
  int w=height*3/4, x=cx-w/2, y=cy-height/2;
  rounded(x+1,y+2,w,height,4,LINE);
  rounded(x,y,w,height,4,CONTROL_BOUNDARY);
  rounded(x+1,y+1,w-2,height-2,3,PAPER);
  int fold=w/4;
  for (int i=0;i<fold;++i) rect(x+w-fold+i,y+i,fold-i,1,ROW_SURFACE);
  rect(x+w-fold,y+fold,fold-1,1,LINE);
  const char *dot=strrchr(entry->name,'.');
  if (dot && dot[1]) {
    char extension[NAME*3];
    row_label_pixels(x+4,y+height/4,w-8,height/3,entry_kind_label(entry,extension),tone,12,true);
  }
  for (int i=0;i<3;++i)
    rect(x+w/6,y+height*2/3+i*4,w*(i==2 ? 3 : 4)/6,1,DIM);
}
static bool draw_package_icon(const struct Entry *entry,int x,int y,int edge) {
  char path[PATH_MAX];
  return entry->kind=='f' && (has_suffix(entry->name,".apk") || has_suffix(entry->name,".xapk") || has_suffix(entry->name,".android")) &&
         make_path(entry->name,path,sizeof path) && android_icon_draw(path,x,y,edge);
}
static void draw_icon_entry(struct ControlRect r,const struct Entry *entry,bool selected,bool focused,int slot) {
  bool folder = entry->kind == 'd';
  unsigned tone = folder ? folder_tone(entry) : ACCENT;
  int x=r.x+3, y=r.y+3, w=r.w-6, h=r.h-6;
  if (h<64 || w<48) {
    list_view_row_draw(r,selected,false);
    int inset = files->selection_mode ? 29 : 0;
    if (files->selection_mode) draw_selection_box(r.x+5,r.y+5,selected,focused);
    if (!draw_package_icon(entry,r.x+6+inset,r.y+5,18))
      linux_icon(folder ? IC_FOLDER : IC_FILE,r.x+6+inset,r.y+5,18,tone,0);
    row_label(r.x+30+inset,r.y,r.w-36-inset,r.h,entry->label,INK,1,false);
    return;
  }
  int radius=theme_drawing_spec(theme_drawing()).window_radius;
  int info_h=h>=128 ? 65 : h>=100 ? 49 : 26, cover=h-info_h, cx=x+w/2, cy=y+cover/2;
  unsigned bg=folder ? file_tint(PAPER,tone,54) : ROW_SURFACE;
  rounded(x,y,w,h,radius,selected || focused ? ACCENT : LINE);
  rounded(x+1,y+1,w-2,h-2,radius-1,selected ? TINT : PAPER);
  rounded(x+1,y+1,w-2,cover-1,radius-1,bg);
  rect(x+1,y+cover-radius,w-2,radius,bg);
  rect(x+1,y+cover,w-2,1,LINE);
  const struct Thumbnail *image=slot>=0 ? &thumbnails.entries[slot] : NULL;
  if (image && image->w && image->h<=cover-4 && image->w<=w-4) {
    linux_image_blit_region(cx-image->w/2,cy-image->h/2,image->w,image->h,
                            thumbnails.pixels,PAGE*THUMB_PIXELS,(unsigned)slot*THUMB_PIXELS,image->w,
                            window_focus()==WIN_FILES);
  } else if (folder) {
    int size=cover-8;
    if (size>w-16) size=w-16;
    if (size>72) size=72;
    draw_folder_cover(cx,cy,size,tone);
  } else if (entry->kind=='f' && !archive_name(entry->name)) {
    int edge=cover-8;
    if (edge>w-12) edge=w-12;
    if (edge>72) edge=72;
    if (!draw_package_icon(entry,cx-edge/2,cy-edge/2,edge)) draw_document_cover(cx,cy,cover-10,tone,entry);
  } else {
    int icon=cover>56 ? 46 : cover-10;
    linux_icon(entry->kind=='l' ? IC_LINK : IC_ARCHIVE,cx-icon/2,cy-icon/2,icon,tone,0);
  }
  draw_path_label((struct ControlRect){x+8,y+cover+1,w-16,24},entry->label,INK);
  if (info_h>26) {
    char size[32], extension[NAME*3];
    const char *meta=entry_kind_label(entry,extension);
    if (entry->kind=='f') { format_compact_size(size,sizeof size,entry->size); meta=size; }
    int right=x+w-8;
    for (int i=0; i<TAG_COUNT; ++i) if (entry->tags & (1u<<i)) {
      right-=9; rounded(right,y+cover+31,6,6,3,tag_colors[i].color);
    }
    row_label(x+8,y+cover+24,right-x-10,20,meta,DIM,1,false);
    if (info_h>=65 && *entry->date)
      row_label_pixels(x+8,y+cover+44,w-16,18,entry->date,DIM,linux_font_pixels(12),false);
  }
  if (files->selection_mode) draw_selection_box(x+6,y+6,selected,focused);
}

static void draw_zip(int w, int h) {
  struct ZipView *zip = files->zip;
  bool reload = !zip_list_ready() && files->child <= 0;
  bool verify = zip_verify_ready();
  control_detail_title(12,w-(reload || verify || files->child > 0 ? 58 : 12),zip->name, T_back);
  if (files->child > 0) linux_activity(w-36,17,ACCENT);
  else if (reload) control_icon_action(zip_header_button(w),IC_RELOAD,T_hardware_refresh,false);
  else if (verify) control_icon_action(zip_header_button(w),IC_CHECK,T_files_archive_verify,false);
  struct ListView list = file_rows(w,h);
  zip->visible = list.rows;
  size_t last = scroll_last((size_t)zip->count,(size_t)zip->visible);
  if (zip->top > (int)last) zip->top = (int)last;
  bool packed_sizes = !tar_name(zip->path);
  int right = list.area.x+list.area.w, compressed = packed_sizes ? right-list.area.w/5 : right;
  int size = compressed-list.area.w/5;
  row_label(20,50,size-28,26,tr(T_files_name),DIM,1,false);
  row_label(size,50,compressed-size-6,26,tr(T_files_zip_uncompressed),DIM,1,false);
  if (packed_sizes)
    row_label(compressed,50,right-compressed-6,26,tr(T_files_zip_compressed),DIM,1,false);
  for (int line = 0; line < list.rows && zip->top+line < zip->count; ++line) {
    struct ControlRect r = list_view_row(list,line);
    const struct ZipEntry *entry = &zip->rows[zip->top+line];
    size_t index = zip->first+(size_t)zip->top+(size_t)line;
    list_view_row_draw(r,zip->selected == index+1,index%2!=0);
    enum Icon icon = entry->kind=='d' ? IC_FOLDER : entry->kind=='l' ? IC_LINK :
                     entry->kind=='o' ? IC_INFO : IC_FILE;
    linux_icon(icon,r.x+8,r.y+6,20,ACCENT,0);
    row_label(r.x+36,r.y,size-r.x-42,r.h,entry->name,INK,1,false);
    if (entry->kind != 'd') {
      char text[60];
      format_compact_size(text,sizeof text,entry->size);
      row_label(size,r.y,compressed-size-6,r.h,text,DIM,1,false);
      if (packed_sizes) {
        format_compact_size(text,sizeof text,entry->compressed);
        row_label(compressed,r.y,right-compressed-6,r.h,text,DIM,1,false);
      }
    }
  }
  scroll_bar_draw(file_bar(w,h),&files->main_scroll);
  if (transfer_active()) {
    draw_transfer_progress(w,h);
    return;
  }
  if (files->notice) label(12,h-66,tr(files->notice),INK,1,w-12);
  else if (zip->data && !zip->total) label(20,TOP+8,tr(T_files_zip_empty),DIM,1,w-12);
  if (zip->data) {
    char count[68];
    size_t first = zip->first+(size_t)zip->top;
    size_t count_visible = zip->count-zip->top < list.rows ? (size_t)(zip->count-zip->top) : (size_t)list.rows;
    if (zip->total) {
      snprintf(count,sizeof count,"%zu–%zu / %zu",first+(count_visible>0),first+count_visible,zip->total);
      label(12,h-33,count,DIM,1,w-12);
    }
    if (files->child <= 0 && zip_list_ready()) {
      struct ControlRect button = zip_unpack_button(w,h);
      bool member = zip_member_ready();
      control_action(button.x,button.y,button.w,IC_FOLDER,tr(T_files_zip_all),!member);
      if (member) control_icon_action(zip_member_button(w,h),IC_INSTALL,T_files_zip_member,true);
    }
  }
}

static void draw_usage_bar(int x,int y,int width,uint64_t bytes,uint64_t total) {
  if (width <= 0) return;
  int filled = total && bytes ? (int)((double)bytes/(double)total*width) : 0;
  rounded(x,y,width,6,3,LINE);
  if (bytes) rounded(x,y,filled ? filled : 1,6,3,ACCENT);
}

static void draw_usage_types(struct ListView list,const struct UsageTypes *types,uint64_t total,const struct UsageGroups *groups) {
  for (int row = 0; row < list.rows && types->top+row < types->count; ++row) {
    struct ControlRect r = list_view_row(list,row);
    int index = types->top+row;
    uint64_t bytes = types->rows[index].bytes;
    int bar = r.x+r.w/2-20, edge = r.x+r.w-(groups ? 38 : 0);
    int size_x = edge-151, percent_x = edge-58;
    list_view_row_draw(r,groups && groups->selected == index,index%2!=0);
    row_label(r.x+12,r.y+2,bar-r.x-22,22,tr(types->rows[index].title),INK,1,false);
    char items[72], size[60], percent[24];
    snprintf(items,sizeof items,tr(T_files_usage_type_count),(unsigned long long)types->rows[index].items);
    row_label(r.x+12,r.y+23,bar-r.x-22,18,items,DIM,1,false);
    draw_usage_bar(bar,r.y+19,size_x-bar-12,bytes,total);
    format_compact_size(size,sizeof size,bytes);
    row_label(size_x,r.y,percent_x-size_x-5,r.h,size,INK,1,false);
    snprintf(percent,sizeof percent,"%.1f%%",total ? (double)bytes/(double)total*100 : 0.0);
    row_label(percent_x,r.y,52,r.h,percent,DIM,1,true);
    if (groups && groups->files[index] && groups->files[index]->count)
      control_icon_action(rank_action(r),IC_FORWARD,
                          files->info->usage_tab == USAGE_AGES ? T_files_usage_age_open : T_files_info_largest_files,false);
  }
}

static void draw_usage_rank(struct ListView list,int w) {
  const struct FileInfo *info = files->info;
  bool duplicates = info->usage_tab == USAGE_DUPLICATES;
  const struct UsageGroups *groups = file_info_groups(info);
  uint64_t total = groups ? (groups->open ? groups->buckets.rows[groups->selected].bytes : groups->total) : info->usage[USAGE_BYTES];
  char size[60], summary[224];
  const struct UsageRank *rank = file_info_rank(info);
  if (duplicates) {
    const uint64_t *stats = info->duplicate_summary;
    format_compact_size(size,sizeof size,stats[DUP_BYTES]);
    snprintf(summary,sizeof summary,tr(T_files_duplicates_summary),
             (unsigned long long)stats[DUP_SHOWN],(unsigned long long)stats[DUP_GROUPS],size);
  } else {
    format_compact_size(size,sizeof size,total);
    unsigned caption = groups ? (groups->open ? groups->buckets.rows[groups->selected].title : info->usage_tab != USAGE_TYPES ? T_files_usage_ages_total : T_files_info_total) : T_files_info_total;
    snprintf(summary,sizeof summary,"%s  %s",tr(caption),size);
  }
  if (!duplicates || info->duplicates_ready) label(12,55,summary,INK,1,w-(duplicates ? 12 : 148));
  int tabs = usage_tabs(info);
  const struct UsageTabLayout layout = usage_tab_layout(info,w);
  for (int i = 0; i < tabs; ++i) {
    enum UsageTab tab = usage_tab_at(info,i);
    struct ControlRect choice = layout.choices[i];
    control_row(choice.x,choice.y,choice.w,choice.h,info->usage_tab == tab);
    row_label(choice.x+4,choice.y,choice.w-8,choice.h,tr(usage_tab_titles[tab]),INK,1,true);
  }
  const struct UsageTypes *breakdown = file_info_breakdown(info);
  if (breakdown) {
    if (!breakdown->count) label(16,list.area.y+8,tr(T_files_empty),DIM,1,w-38);
    else draw_usage_types(list,breakdown,total,groups);
    return;
  }
  if (!duplicates && rank->count) {
    char count[52];
    snprintf(count,sizeof count,"%d / %" PRIu64,rank->count,rank->total);
    label(w-142,55,count,DIM,1,w-37);
  } else if (!rank->count && (!duplicates || files->child <= 0)) {
    unsigned text = info->usage_tab == USAGE_ZERO_FILES ? T_files_usage_no_zero_files :
                    info->usage_tab == USAGE_EMPTY ? T_files_usage_no_empty : !duplicates ? T_files_empty : info->duplicates_ready ? T_files_duplicates_empty : T_files_duplicates_scan;
    label(16,list.area.y+8,tr(text),DIM,1,w-38);
  }
  for (int row = 0; row < list.rows && rank->top+row < rank->count; ++row) {
    struct ControlRect r = list_view_row(list,row);
    const struct UsageRankItem *item = &rank->items[rank->top+row];
    list_view_row_draw(r,rank->selected==rank->top+row,(rank->top+row)%2!=0);
    struct ControlRect action = rank_action(r);
    bool folder = item->kind == 'd';
    struct ControlRect measure = rank_measure_action(r);
    int number_x = measure.x-122, bar_x = r.x+r.w/2;
    int bar_w = number_x-bar_x-10;
    if (duplicates) bar_x = number_x;
    linux_icon(folder ? IC_FOLDER : item->kind=='l' ? IC_LINK : IC_FILE,r.x+8,r.y+12,20,ACCENT,0);
    if (item->parent) {
      row_label(r.x+36,r.y+2,bar_x-r.x-42,22,item->label,INK,1,false);
      row_label(r.x+36,r.y+23,bar_x-r.x-42,18,item->parent,DIM,1,false);
    } else row_label(r.x+36,r.y,bar_x-r.x-42,r.h,item->label,INK,1,false);
    format_compact_size(size,sizeof size,item->bytes);
    if (duplicates) {
      snprintf(summary,sizeof summary,tr(T_files_duplicates_group),item->group,(unsigned long long)item->copies);
      row_label(number_x,r.y+2,116,22,summary,INK,1,false);
      row_label(number_x,r.y+23,116,18,size,DIM,1,false);
    } else {
      draw_usage_bar(bar_x,r.y+19,bar_w,item->bytes,total);
      row_label(number_x,r.y,116,r.h,size,INK,1,false);
    }
    if (info->usage_tab == USAGE_EMPTY) control_icon_action(measure,IC_COPY,T_files_copy_path,false);
    else if (folder) control_icon_action(measure,IC_USAGE,T_files_info_analyze_child,false);
    else if (info->usage_tab != USAGE_DIRECT) control_icon_action(measure,IC_FOLDER,T_files_info_show_location,false);
    control_icon_action(action,folder ? IC_FORWARD : IC_COPY,
                        folder ? T_files_open_tab : T_files_copy_path,false);
  }
}

static void draw_permissions(int w,int h) {
  const struct FileInfo *info = files->info;
  const struct ControlRect grid = permission_grid(w);
  bool waiting = files->child > 0;
  control_detail_title(12,w-48,tr(T_files_permissions_edit), !waiting ? T_back : 0);
  if (waiting) linux_activity(w-36,17,ACCENT);
  else if (info->group_editable) {
    struct ControlRect group = info_edit_button(w);
    control_icon_action(group,IC_ACCOUNT,T_files_change_group,info->permission_focus == MODE_CELLS);
  }
  row_label(18,44,w-104,22,info->name,DIM,1,false);
  char bits[8];
  snprintf(bits,sizeof bits,"%03o",info->draft_mode);
  row_label(w-82,44,64,22,bits,DIM,1,true);
  control_card(grid.x,grid.y,grid.w,grid.h);
  const unsigned columns[] = {T_files_permissions_read,T_files_permissions_write,
      info->kind == 'd' ? T_files_permissions_traverse : T_files_permissions_execute};
  for (int col = 0; col < MODE_COLUMNS; ++col) {
    struct ControlRect cell = permission_cell(grid,col);
    row_label(cell.x,grid.y+3,cell.w,26,tr(columns[col]),DIM,1,true);
  }
  const unsigned rows[] = {T_files_info_owner,T_files_info_group,T_files_permissions_others};
  for (int row = 0; row < MODE_COLUMNS; ++row) {
    struct ControlRect cell = permission_cell(grid,row*MODE_COLUMNS);
    const char *id = row == 0 ? info->values[INFO_OWNER] : row == 1 ? info->values[INFO_GROUP] : NULL;
    char label[96];
    if (id) snprintf(label,sizeof label,"%s · %s",tr(rows[row]),id);
    row_label(grid.x+12,cell.y,cell.x-grid.x-18,cell.h,id ? label : tr(rows[row]),INK,1,false);
  }
  for (int index = 0; index < MODE_CELLS; ++index) {
    struct ControlRect r = permission_cell(grid,index);
    bool checked = (info->draft_mode & mode_bit(index)) != 0;
    if (info->permission_focus == index && !waiting) control_field(r.x,r.y,r.w,r.h,true);
    else control_row(r.x,r.y,r.w,r.h,checked);
    int x = r.x+r.w/2-9, y = r.y+r.h/2-9;
    if (checked) linux_icon(IC_CHECK,x,y,18,waiting ? DIM : ACCENT,0);
    else control_field(x+1,y+1,16,16,false);
  }
  if (files->notice) row_label(12,h-72,w-24,24,tr(files->notice),INK,1,false);
  struct ControlRect cancel = permission_footer(w,h,false), apply = permission_footer(w,h,true);
  if (!waiting) control_action(cancel.x,cancel.y,cancel.w,IC_CLOSE,tr(T_cancel_action),false);
  if (can_apply_mode()) control_action(apply.x,apply.y,apply.w,IC_CHECK,tr(T_files_permissions_apply),true);
  else {
    control_row(apply.x,apply.y,apply.w,apply.h,false);
    row_label(apply.x,apply.y,apply.w,apply.h,tr(T_files_permissions_apply),DIM,1,true);
  }
}

static void draw_groups(int w,int h) {
  struct FileInfo *info = files->info;
  struct FileGroups *groups = info->groups;
  bool busy = files->child > 0;
  bool can_back = !busy || files->request == INFO_GROUP_CHOICES;
  control_detail_title(12,w-(busy ? 48 : 12),tr(T_files_change_group),can_back ? T_back : 0);
  if (busy) linux_activity(w-36,17,ACCENT);
  if (info->values[INFO_GROUP]) {
    char caption[420];
    snprintf(caption,sizeof caption,"%s · %s",tr(T_files_group_current),info->values[INFO_GROUP]);
    row_label(12,44,w-24,22,caption,DIM,1,false);
  }
  struct ListView list = info_list(w,h);
  info->visible = list.rows;
  if (groups) {
    groups->top = (int)scroll_step((size_t)groups->top,scroll_last((size_t)groups->count,(size_t)list.rows),0);
    for (int i = 0; i < list.rows && i+groups->top < groups->count; ++i) {
      int index = groups->top+i;
      struct ControlRect row = list_view_row(list,i);
      list_view_row_draw(row,index==groups->selected,(index&1)!=0);
      row_label(row.x+10,row.y,row.w-44,row.h,groups->rows[index].name,INK,1,false);
      if (groups->rows[index].id == groups->current)
        linux_icon(IC_CHECK,row.x+row.w-28,row.y+(row.h-18)/2,18,ACCENT,0);
    }
    scroll_bar_draw(file_bar(w,h),&files->main_scroll);
  }
  if (files->notice) row_label(12,h-72,w-24,24,tr(files->notice),INK,1,false);
  else if (groups && groups->total > (uint64_t)groups->count) {
    char partial[120];
    snprintf(partial,sizeof partial,tr(T_files_groups_partial),groups->count);
    row_label(12,h-72,w-24,24,partial,DIM,1,false);
  }
  struct ControlRect cancel = permission_footer(w,h,false), apply = permission_footer(w,h,true);
  if (can_back) control_action(cancel.x,cancel.y,cancel.w,IC_CLOSE,tr(T_cancel_action),false);
  if (can_apply_group()) control_action(apply.x,apply.y,apply.w,IC_CHECK,tr(T_files_permissions_apply),true);
  else {
    control_row(apply.x,apply.y,apply.w,apply.h,false);
    row_label(apply.x,apply.y,apply.w,apply.h,tr(T_files_permissions_apply),DIM,1,true);
  }
}

static unsigned checksum_comparison(const char *expected,const char *actual) {
  expected += strspn(expected," \t");
  if (!*expected) return 0;
  const char *hex = "0123456789abcdefABCDEF";
  if (strspn(expected,hex) != 64 || expected[64+strspn(expected+64," \t")])
    return T_files_checksum_invalid;
  for (int i = 0; i < 64; ++i)
    if (tolower((unsigned char)expected[i]) != actual[i]) return T_files_checksum_mismatch;
  return T_files_checksum_match;
}

static void draw_checksum(int w,int h) {
  const struct FileInfo *info = files->info;
  bool busy = files->child > 0 && !files->request_cancelled;
  bool ready = checksum_ready();
  control_detail_title(12,w-42,tr(T_files_checksum), T_back);
  if (busy) linux_activity(w-36,17,ACCENT);
  row_label(24,42,w-48,24,info->name,DIM,1,false);
  control_card(12,69,w-24,67);
  if (ready) {
    char first[33];
    memcpy(first,info->checksum,32);
    first[32] = 0;
    row_label(24,77,w-48,25,first,INK,1,false);
    row_label(24,101,w-48,25,info->checksum+32,INK,1,false);
  } else if (busy) {
    char percent[12];
    snprintf(percent,sizeof percent,"%u%%",info->checksum_progress);
    label(24,80,tr(T_files_checksum_progress),INK,1,w-76);
    row_label(w-77,75,54,30,percent,DIM,1,true);
    int width = w-48;
    int fill = width*(int)info->checksum_progress/100;
    rounded(24,114,width,8,4,LINE);
    if (fill) rounded(24,114,fill,8,fill < 8 ? fill/2 : 4,ACCENT);
  } else {
    row_label(24,77,w-48,50,tr(files->notice ? files->notice : T_files_io),DIM,1,false);
  }
  if (ready) {
    struct ControlRect field = checksum_field(w);
    bool focused = info->checksum_focus && window_focus() == WIN_FILES;
    label(24,145,tr(T_files_checksum_expected),DIM,1,w-24);
    control_field(field.x,field.y,field.w,field.h,focused);
    input_draw_line(field.x+10,field.y+10,field.x+field.w-10,files->input,NULL,focused);
    unsigned status = checksum_comparison(files->input,info->checksum);
    if (status || files->notice)
      row_label(24,207,w-48,24,tr(status ? status : files->notice),
                status == T_files_checksum_mismatch ? DANGER_INK : status == T_files_checksum_match ? ACCENT : DIM,1,false);
    control_icon_action(copy_path_button(h),IC_COPY,T_files_checksum_copy,false);
  }
  if (!files->request_cancelled)
    control_icon_action(info_button(w,h),busy ? IC_CLOSE : IC_RELOAD,
                        busy ? T_cancel_action : T_hardware_refresh,false);
}

static void compare_file_card(int w,int y,unsigned title,const char *name,uint64_t size,bool ready) {
  control_card(12,y,w-24,52);
  row_label(23,y+2,w-46,21,tr(title),DIM,1,false);
  int end = w-23;
  if (ready) {
    char length[60];
    format_info_size(length,sizeof length,size);
    int width = text_width(length);
    end -= width+18;
    row_label(end+18,y+22,width+2,26,length,DIM,1,false);
  }
  row_label(23,y+22,end-23,26,name ? name : "—",INK,1,false);
}

static void compare_folder_card(int x,int width,unsigned title,const char *path) {
  control_card(x,47,width,53);
  row_label(x+10,49,width-20,21,tr(title),DIM,1,false);
  row_label(x+10,69,width-20,26,path,INK,1,false);
}

static unsigned directory_difference_title(char kind) {
  switch (kind) {
    case 'l': return T_files_compare_left_only;
    case 'r': return T_files_compare_right_only;
    case 'c': return T_files_compare_content_differs;
    case 't': return T_files_compare_type_differs;
    case 's': return T_files_compare_link_differs;
    default: return T_files_compare_unchecked;
  }
}

static unsigned manifest_problem_title(char kind) {
  switch (kind) {
    case 'c': return T_files_manifest_mismatch;
    case 'l': return T_files_manifest_missing;
    case 's': return T_files_manifest_blocked;
    case 't': return T_files_manifest_bad_line;
    default: return T_files_compare_unchecked;
  }
}

static void draw_comparison_rows(struct DirectoryComparison *tree,int w,int h,bool manifest) {
  struct ListView list = comparison_table(w,h);
  tree->visible = list.rows;
  int last = max_top(tree->count,tree->visible);
  if (tree->top > last) tree->top = last;
  for (int i = 0; i < list.rows && tree->top+i < tree->count; ++i) {
    struct ControlRect row = list_view_row(list,i);
    int index = tree->top+i;
    char kind = tree->rows[index].kind;
    const char *status = tr(manifest ? manifest_problem_title(kind) : directory_difference_title(kind));
    int status_width = row.w/3;
    list_view_row_draw(row,false,index%2 != 0);
    row_label(row.x+8,row.y,row.w-status_width-20,row.h,tree->rows[index].path,INK,1,false);
    row_label(row.x+row.w-status_width,row.y,status_width-8,row.h,status,DIM,1,false);
  }
  scroll_bar_draw(file_bar(w,h),&files->main_scroll);
}

static void draw_manifest_verification(int w,int h,bool busy,bool ready) {
  const struct FileComparison *comparison = &files->info->comparison;
  struct DirectoryComparison *tree = comparison->tree;
  row_label(12,46,w-24,32,files->info->name,DIM,1,false);
  if (files->notice) {
    row_label(12,84,w-24,35,tr(files->notice),DIM,1,false);
    return;
  }
  char summary[248];
  if (busy) {
    snprintf(summary,sizeof summary,tr(T_files_manifest_checking),
             (unsigned long long)comparison->scanned,(unsigned long long)comparison->total);
    if (comparison->total) {
      int span = w-24;
      double fraction = ((double)comparison->scanned+(double)comparison->entry_progress/100)/comparison->total;
      int fill = (int)(span*(fraction < 1.0 ? fraction : 1.0));
      rounded(12,116,span,8,4,LINE);
      if (fill) rounded(12,116,fill,8,fill < 8 ? fill/2 : 4,ACCENT);
    }
  } else if (ready) {
    snprintf(summary,sizeof summary,tr(T_files_manifest_summary),
             (unsigned long long)(comparison->scanned-tree->differences-tree->unchecked),
             (unsigned long long)tree->differences,(unsigned long long)tree->unchecked);
  } else return;
  row_label(12,80,w-24,31,summary,INK,1,false);
  if (ready && (uint64_t)tree->count < tree->differences+tree->unchecked)
    row_label(12,116,w-24,29,tr(T_files_compare_rows_limit),DIM,1,false);
  draw_comparison_rows(tree,w,h,true);
}

static void draw_directory_comparison(int w,int h,const char *first,bool busy,bool ready) {
  const struct FileComparison *comparison = &files->info->comparison;
  struct DirectoryComparison *tree = comparison->tree;
  int width = (w-32)/2;
  compare_folder_card(12,width,T_files_compare_first_folder,first);
  compare_folder_card(20+width,width,T_files_compare_second_folder,comparison->label ? comparison->label : "—");
  if (files->notice) {
    row_label(12,108,w-24,33,tr(files->notice),DIM,1,false);
    return;
  }
  char summary[256];
  if (busy) {
    snprintf(summary,sizeof summary,tr(T_files_compare_scanning_folders),(unsigned long long)comparison->scanned);
  } else if (ready && !tree->limited && !tree->unchecked && !tree->differences) {
    snprintf(summary,sizeof summary,"%s",tr(T_files_compare_folders_equal));
  } else {
    snprintf(summary,sizeof summary,tr(T_files_compare_folder_summary),(unsigned long long)comparison->scanned,
             (unsigned long long)tree->differences,(unsigned long long)tree->unchecked);
  }
  row_label(12,102,w-24,27,summary,INK,1,false);
  if (ready && (tree->limited || (uint64_t)tree->count < tree->differences+tree->unchecked)) {
    unsigned title = tree->limited ? T_files_compare_scan_limit : T_files_compare_rows_limit;
    row_label(12,126,w-24,25,tr(title),DIM,1,false);
  }
  draw_comparison_rows(tree,w,h,false);
}

static void draw_regular_comparison(int w,const char *first,bool busy,bool ready) {
  const struct FileComparison *comparison = &files->info->comparison;
  compare_file_card(w,47,T_files_compare_first,first,comparison->left_size,ready);
  compare_file_card(w,107,T_files_compare_second,comparison->label,comparison->right_size,ready);
  if (ready) {
    const bool equal = comparison->outcome == 'e';
    unsigned status = equal ? T_files_compare_equal :
                      comparison->outcome == 'l' ? T_files_compare_first_end :
                      comparison->outcome == 'r' ? T_files_compare_second_end : T_files_compare_different;
    row_label(18,164,w-36,30,tr(status),equal ? ACCENT : INK,1,false);
    if (!equal) {
      char position[256];
      snprintf(position,sizeof position,"%s %" PRIu64 " · %s %" PRIu64,
               tr(T_files_compare_byte),comparison->byte,tr(T_files_compare_line),comparison->line);
      row_label(18,194,w-36,30,position,DIM,1,false);
    }
  } else if (busy) {
    char length[60];
    format_info_size(length,sizeof length,comparison->scanned);
    int width = text_width(length);
    row_label(18,164,w-54-width,30,tr(T_files_compare_reading),INK,1,false);
    row_label(w-18-width,164,width+2,30,length,DIM,1,false);
    if (comparison->total) {
      int span = w-36;
      double fraction = (double)comparison->scanned/(double)comparison->total;
      int fill = (int)(span*(fraction < 0.99 ? fraction : 0.99));
      rounded(18,200,span,8,4,LINE);
      if (fill) rounded(18,200,fill,8,fill < 8 ? fill/2 : 4,ACCENT);
    }
  } else if (files->notice) {
    row_label(18,164,w-36,30,tr(files->notice),DIM,1,false);
  }
}

static void draw_comparison(int w,int h) {
  const struct FileInfo *info = files->info;
  const struct FileComparison *comparison = &info->comparison;
  bool busy = files->child > 0 && !files->request_cancelled;
  bool ready = comparison->outcome && !busy && !files->notice;
  control_detail_title(12,w-48,tr(compare_caption()), T_back);
  if (busy) linux_activity(w-36,17,ACCENT);
  else if (can_text_diff()) control_icon_action(text_diff_button(w),IC_FILE,T_files_text_diff,false);
  const char *first = info->values[INFO_LOCATION] ? info->values[INFO_LOCATION] : info->name;
  if (comparison->manifest) draw_manifest_verification(w,h,busy,ready);
  else if (comparison->tree) draw_directory_comparison(w,h,first,busy,ready);
  else draw_regular_comparison(w,first,busy,ready);
  if (files->request_cancelled) return;
  if (!busy && !comparison->manifest) {
    struct ControlRect choose = compare_other_button(h);
    unsigned title = comparison->tree ? T_files_compare_other_folder : T_files_compare_other;
    control_action(choose.x,choose.y,choose.w,IC_FOLDER,tr(title),comparison->choose_focus);
  }
  control_icon_action(info_button(w,h),busy ? IC_CLOSE : IC_RELOAD,
                      busy ? T_cancel_action : T_hardware_refresh,!comparison->choose_focus && !busy);
}

static void draw_text_comparison(int w,int h,struct TextComparison *text) {
  control_detail_title(12,w-108,tr(T_files_text_diff),T_back);
  bool busy = files->child > 0;
  if (!files->request_cancelled)
    control_icon_action(text_diff_button(w),busy ? IC_CLOSE : IC_RELOAD,
                        busy ? T_cancel_action : T_hardware_refresh,false);
  if (busy && !files->request_cancelled) {
    linux_activity(17,58,ACCENT);
    row_label(46,54,w-62,30,tr(T_files_diff_loading),DIM,1,false);
    return;
  }
  if (!text->count) {
    unsigned message = files->notice ? files->notice : text->patch ? T_files_compare_equal : T_files_io;
    row_label(16,54,w-32,30,tr(message),DIM,1,false);
    return;
  }
  control_icon_action(text_diff_copy(w),IC_COPY,T_clipboard_copy,false);
  if (text->range_count) {
    const struct TextDiffRange *range = &text->ranges[text->selected_range];
    const unsigned nav_titles[] = {T_files_diff_previous,T_files_diff_next};
    const enum Icon nav_icons[] = {IC_UP,IC_DOWN};
    bool enabled[] = {text->selected_range>0,text->selected_range+1<text->range_count};
    for (unsigned i=0; i<2; ++i) {
      struct ControlRect button = diff_step_button(i);
      control_draw_icon(button,nav_icons[i],false,enabled[i]);
      control_hint(button,nav_titles[i]);
    }
    char number[48];
    snprintf(number,sizeof number,"%zu / %zu",text->selected_range+1,text->range_count);
    row_label(112,48,w-313,36,number,DIM,1,false);
    const unsigned open_titles[] = {T_files_diff_open_first,T_files_diff_open_second};
    for (unsigned i=0; i<2; ++i) {
      struct ControlRect button = diff_open_button(w,i);
      if (!range->line[i]) continue;
      snprintf(number,sizeof number,"%c%u",i ? '+' : '-',range->line[i]);
      if (*text->version[i]) {
        control_action(button.x,button.y,button.w,IC_FILE,number,false);
        control_hint(button,open_titles[i]);
      } else row_label(button.x,button.y,button.w,button.h,number,DIM,1,true);
    }
  }
  struct ListView rows = text_diff_table(w,h);
  text->visible = (size_t)rows.rows;
  size_t last = scroll_last(text->count,text->visible);
  if (text->top > last) text->top = last;
  for (int i=0; i<rows.rows && text->top+(size_t)i<text->count; ++i) {
    size_t n = text->top+(size_t)i;
    struct ControlRect r = list_view_row(rows,i);
    char *line = text->patch+text->offsets[n];
    char *end = text->patch+text->offsets[n+1]-1;
    if (end > line && end[-1] == '\r') --end;
    char saved = *end;
    *end = 0;
    unsigned ink = n < 2 ? DIM : INK;
    if (n >= 2 && line[0] == '+') { rect(r.x,r.y,r.w,r.h,SUCCESS_SURFACE); ink = SUCCESS_INK; }
    else if (n >= 2 && line[0] == '-') { rect(r.x,r.y,r.w,r.h,DANGER_SURFACE); ink = DANGER_INK; }
    else if (line[0] == '@') {
      bool selected = text->range_count && text->ranges[text->selected_range].row == n;
      rect(r.x,r.y,r.w,r.h,selected ? ACCENT : TINT);
      ink = selected ? PAPER : ACCENT;
    }
    else list_view_row_draw(r,false,(i&1) == 0);
    row_label(r.x+7,r.y,r.w-14,r.h,line,ink,1,false);
    *end = saved;
  }
  scroll_bar_draw(file_bar(w,h),&files->main_scroll);
  if (text->truncated) row_label(16,h-33,w-32,28,tr(T_files_diff_truncated),DIM,1,false);
  else if (files->notice) row_label(16,h-33,w-32,28,tr(files->notice),DIM,1,false);
}

static void draw_file_users(int w,int h,struct FileInfo *info) {
  bool busy = files->child > 0 && !files->request_cancelled;
  int right = w-(busy ? 48 : 12);
  control_detail_title(12,right,tr(info->users_mount ? T_files_volume_users_title : T_files_users_title),T_back);
  if (busy) linux_activity(w-36,17,ACCENT);
  char volume_status[sizeof workspace.menu_label+256];
  const char *name = info->name;
  if (info->users_after_eject) {
    snprintf(volume_status,sizeof volume_status,"%s · %s",name,tr(T_files_mount_busy));
    name = volume_status;
  }
  row_label(12,49,w-24,23,name,DIM,1,false);
  struct FileUsers *users = info->users;
  struct ListView list = info_list(w,h);
  info->visible = list.rows;
  if (users) {
    users->top = (int)scroll_step((size_t)users->top,scroll_last((size_t)users->count,(size_t)list.rows),0);
    for (int i = 0; i < list.rows && i+users->top < users->count; ++i) {
      int index = i+users->top;
      const struct FileUser *item = &users->rows[index];
      struct ControlRect row = list_view_row(list,i);
      list_view_row_draw(row,index==users->selected,(index&1)!=0);
      char process[224], roles[256];
      snprintf(process,sizeof process,"%" PRIu64 "  %s",item->pid,item->name);
      size_t used = 0;
      roles[0] = 0;
      if (item->descriptors)
        snprintf(roles,sizeof roles,"%s ×%" PRIu64,tr(T_proc_resource_files),item->descriptors);
      const unsigned captions[] = {T_proc_location_cwd,T_proc_location_exe,T_files_users_mapping,T_files_users_root};
      for (unsigned bit = 0; bit < sizeof captions / sizeof captions[0]; ++bit) {
        if (!(item->roles & (1U<<bit))) continue;
        used = strlen(roles);
        snprintf(roles+used,sizeof roles-used,"%s%s",used ? " · " : "",tr(captions[bit]));
      }
      int split = row.w*2/5;
      row_label(row.x+8,row.y,split-14,row.h,process,INK,1,false);
      row_label(row.x+split,row.y,row.w-split-8,row.h,roles,DIM,1,false);
    }
    if (users->count) scroll_bar_draw(file_bar(w,h),&files->main_scroll);
    if (users->inaccessible || users->limited)
      label(12,h-69,tr(T_files_users_partial),DIM,1,w-12);
  }
  if (files->notice || (!users && busy) || (users && !users->count)) {
    unsigned message = files->notice ? files->notice : busy ? T_monitor_loading : T_files_users_empty;
    label(12,88,tr(message),DIM,1,w-12);
  }
  if (selected_file_user()) control_icon_action(copy_path_button(h),IC_COPY,T_clipboard_copy,false);
  if (!files->request_cancelled)
    control_icon_action(info_button(w,h),busy ? IC_CLOSE : IC_RELOAD,busy ? T_cancel_action : T_hardware_refresh,false);
}

static void draw_selection_info(struct FileInfo *info,int w,int h) {
  static const unsigned captions[SELECTED_FIELDS] = {
    T_files_selection_items,T_files_selection_files,T_files_selection_folders,T_files_selection_symlinks,
    T_files_selection_other,T_files_selection_unavailable,T_files_selection_bytes,T_files_selection_allocated,
  };
  bool busy = files->child > 0;
  control_detail_title(12,w-(busy ? 48 : 12),tr(T_files_selection_info),T_back);
  if (busy) linux_activity(w-36,17,ACCENT);
  if (files->notice) label(12,56,tr(files->notice),INK,1,w-24);
  if (!info->selected_ready) return;
  struct ListView list = info_list(w,h);
  info->visible = list.rows;
  info->top = (int)scroll_step((size_t)info->top,scroll_last(SELECTED_FIELDS,(size_t)list.rows),0);
  for (int field = 0; field < SELECTED_FIELDS; ++field) {
    char value[60];
    if (field >= SELECTED_SIZE) format_info_size(value,sizeof value,info->selected[field]);
    else snprintf(value,sizeof value,"%" PRIu64,info->selected[field]);
    draw_info_row(list,field,captions[field],value);
  }
  scroll_bar_draw(file_bar(w,h),&files->main_scroll);
}

static void draw_properties(int w, int h) {
  struct FileInfo *info = files->info;
  if (info->selected_total) { draw_selection_info(info,w,h); return; }
  if (info->comparison.text.open) { draw_text_comparison(w,h,&info->comparison.text); return; }
  if (info->comparison.open) { draw_comparison(w,h); return; }
  if (info->checksum_open) { draw_checksum(w,h); return; }
  if (info->choosing_group) { draw_groups(w,h); return; }
  if (info->editing_mode) { draw_permissions(w,h); return; }
  if (info->users_open) { draw_file_users(w,h,info); return; }
  int right = w-(files->child > 0 ? 48 : 12);
  if (can_edit_info_mode()) {
    struct ControlRect edit = info_edit_button(w);
    control_icon_action(edit,IC_LOCK,T_files_permissions_edit,false);
    right = edit.x-8;
  }
  if (can_choose_default_app()) {
    struct ControlRect choice = default_app_button(w);
    control_icon_action(choice,IC_APPS,T_files_default_app,false);
    right = choice.x-8;
  }
  if (can_tag_properties()) {
    struct ControlRect tags = properties_tags_button(w);
    control_icon_action(tags,IC_TAG,T_files_tags,false);
    right = tags.x-8;
  }
  control_detail_title(12,right,info->name, T_back);
  if (files->child > 0) linux_activity(w-36,17,ACCENT);
  struct ListView list = info_list(w,h);
  info->visible = list.rows;
  int *top = file_info_top(info);
  *top = (int)scroll_step((size_t)*top,scroll_last((size_t)file_info_count(info),(size_t)list.rows),0);
  if (info->show_rank) {
    draw_usage_rank(list,w);
  } else if (info->data) {
    int index = 0;
    draw_info_row(list,index++,T_files_info_kind,tr(file_info_kind(info->kind)));
    for (enum InfoField field = INFO_LOCATION; field < INFO_FIELDS; ++field) {
      if (!file_info_has_field(info,field)) continue;
      const char *value = info->values[field];
      char size[60];
      if (value && (field == INFO_SIZE || field == INFO_ALLOCATED)) {
        format_info_size(size,sizeof size,strtoull(value,NULL,10));
        value = size;
      }
      unsigned key = field == INFO_LOCATION && info->trashed ? T_files_info_original : info_fields[field].title;
      draw_info_row(list,index++,key,value);
      if (field == INFO_MODE && info->acl_rows) {
        const char *entry = info->acl;
        for (int i = 0; i < info->acl_rows; ++i) {
          bool inherited = !strncmp(entry,"default:",8);
          draw_info_row(list,index++,inherited ? T_files_acl_default : T_files_acl_access,
                        inherited ? entry+8 : entry);
          entry += strlen(entry)+1;
        }
      }
      if (field == INFO_ALLOCATED && info->measured) {
        for (int i = 0; i < info->usage_count; ++i) {
          char result[60];
          if (i == USAGE_BYTES || i == USAGE_LOGICAL || i == USAGE_REGULAR_ALLOCATED) format_info_size(result,sizeof result,info->usage[i]);
          else snprintf(result,sizeof result,"%" PRIu64,info->usage[i]);
          draw_info_row(list,index++,usage_fields[i],result);
        }
      }
    }
    if (info->xattrs.data) {
      char summary[45];
      snprintf(summary,sizeof summary,"%d / %" PRIu64,info->xattrs.count,info->xattrs.total);
      draw_info_row(list,index++,T_files_xattrs_title,info->xattrs.total ? summary : tr(T_files_xattrs_empty));
      const char *entry = info->xattrs.data;
      for (int i = 0; i < info->xattrs.count; ++i) {
        const char *name = entry+strlen(entry)+1;
        char bytes[24];
        snprintf(bytes,sizeof bytes,"%s B",entry);
        draw_info_columns(list,index++,name,*entry == '-' ? NULL : bytes,75);
        entry = name+strlen(name)+1;
      }
    }
  }
  if (info->data) scroll_bar_draw(file_bar(w,h),&files->main_scroll);
  if (files->notice) label(12,h-69,tr(files->notice),INK,1,w-12);
  else if (folder_scan_request(files->request) && files->child > 0 && !files->request_cancelled && info->scan.received) {
    char allocated[48], progress[168];
    format_compact_size(allocated,sizeof allocated,info->scan.allocated);
    unsigned title = files->request == INFO_DUPLICATES ? T_files_duplicates_progress : T_files_info_scan_progress;
    snprintf(progress,sizeof progress,tr(title),(unsigned long long)info->scan.checked,allocated);
    label(12,h-69,progress,DIM,1,w-12);
  }
  else if (info->show_rank && info->usage_tab == USAGE_DUPLICATES && info->duplicates_ready) {
    const uint64_t *stats = info->duplicate_summary;
    if (stats[DUP_LIMITED] || stats[DUP_ERRORS] || stats[DUP_MOUNTS]) {
      char detail[256], prefix[96] = "";
      if (stats[DUP_LIMITED]) snprintf(prefix,sizeof prefix,"%s · ",tr(T_files_duplicates_partial));
      snprintf(detail,sizeof detail,tr(T_files_duplicates_details),prefix,
               (unsigned long long)stats[DUP_ERRORS],(unsigned long long)stats[DUP_MOUNTS]);
      label(12,h-69,detail,DIM,1,w-12);
    }
  }
  else if (info->show_rank && info->usage[USAGE_ERRORS]) {
    char errors[144];
    snprintf(errors,sizeof errors,"%s  %" PRIu64,tr(T_files_info_scan_errors),info->usage[USAGE_ERRORS]);
    label(12,h-69,errors,DIM,1,w-12);
  }
  if (!info->trashed) control_icon_action(copy_path_button(h),IC_COPY,T_files_copy_path,false);
  if (can_toggle_acl()) {
    unsigned title = acl_loading() ? T_cancel_action : info->acl ? T_files_acl_hide : T_files_acl_show;
    control_icon_action(acl_button(h),acl_loading() ? IC_CLOSE : IC_VISIBILITY,title,info->acl != NULL);
  }
  if (can_find_file_users()) control_icon_action(file_users_button(h),IC_MONITOR,T_files_users_title,false);
  if (can_toggle_xattrs()) {
    unsigned title = xattrs_loading() ? T_cancel_action : info->xattrs.data ? T_files_xattrs_hide : T_files_xattrs_show;
    control_icon_action(xattrs_button(h),xattrs_loading() ? IC_CLOSE : IC_TOOL_LOG,title,info->xattrs.data!=NULL);
  }
  if (files_can_transfer(FILE_SHOW_LINK_TARGET)) {
    control_icon_action(info_button(w,h),IC_LINK,T_files_show_link_target,false);
  } else if (can_measure_folder()) {
    unsigned caption = measure_caption();
    enum Icon icon = caption == T_cancel_action ? IC_CLOSE : caption == T_hardware_refresh ? IC_RELOAD :
                     caption == T_files_duplicates_scan ? IC_SEARCH : IC_USAGE;
    control_icon_action(info_button(w,h),icon,caption,false);
  } else if (can_checksum()) {
    control_icon_action(info_button(w,h),IC_CHECK,T_files_checksum,false);
  }
  if (can_compare()) control_icon_action(compare_button(w,h),IC_SEARCH,compare_caption(),false);
  if (can_verify_manifest()) control_icon_action(manifest_button(w,h),IC_TOOL_LOG,T_files_verify_manifest,false);
}

static void draw_info_button(int w) {
  if (!files_can_transfer(FILE_INFO)) return;
  control_icon_action(selection_info_button(w,false),IC_INFO,T_files_info,false);
}

static void draw_zip_button(int w) {
  bool unpack = files_can_transfer(FILE_ZIP_UNPACK);
  if (!unpack && !files_can_transfer(FILE_ZIP_PACK)) return;
  struct ControlRect button = selection_info_button(w,true);
  control_icon_action(button,unpack ? IC_INSTALL : IC_ARCHIVE,
                      unpack ? T_files_archive_open : T_files_zip_pack,false);
}

static void draw_batch_rename(int w,int h) {
  struct RenameDraft *draft = files->rename_draft;
  bool form = files->view == RENAME_FORM;
  char summary[160];
  row_label(18,9,w-66,28,tr(form ? T_files_batch_rename : T_files_batch_preview),INK,1,false);
  if (form) {
    static const unsigned captions[] = {T_files_rename_prefix,T_files_rename_suffix,T_files_rename_replace,T_files_rename_number,T_files_rename_extension,T_files_strip_prefix,T_files_strip_suffix,T_files_rename_date};
    for (int mode = 0; mode < RENAME_MODES; ++mode) {
      struct ControlRect button = rename_mode_rect(w,mode);
      bool selected = mode == (int)draft->mode;
      control_face(button.x,button.y,button.w,button.h,selected);
      control_fit_caption((struct ControlRect){button.x+3,button.y,button.w-6,button.h},tr(captions[mode]),selected ? ON_ACCENT : INK,linux_font_pixels(15),true);
    }
    int fields = rename_field_count();
    for (int i = 0; i < fields; ++i) {
      struct ControlRect field = rename_field(w,i);
      unsigned hint = draft->mode == RENAME_DATE ? T_files_rename_separator :
                      draft->mode == RENAME_EXTENSION ? T_files_rename_ext_hint :
                      draft->mode == RENAME_REPLACE ? (i ? T_files_rename_with : T_files_rename_find) :
                      draft->mode == RENAME_NUMBER ? (i == RENAME_START ? T_files_rename_start_number :
                          i == RENAME_SEPARATOR ? T_files_rename_separator : T_files_rename_base) :
                      T_files_rename_text;
      bool focus = window_focus() == WIN_FILES && draft->focus == i;
      row_label(field.x,field.y-24,field.w,22,tr(hint),DIM,1,false);
      control_field(field.x,field.y,field.w,field.h,focus);
      const char *placeholder = draft->mode == RENAME_NUMBER && i == 0 ? tr(T_files_rename_original) : "";
      input_draw_line(field.x+8,field.y+10,field.x+field.w-8,rename_editor(draft,i),placeholder,focus);
    }
    if (draft->mode == RENAME_DATE) {
      const char *labels[] = {tr(T_files_info_modified),tr(T_files_info_created),"2026-01-08","20260108",tr(T_files_rename_datetime)};
      for (int group = RENAME_DATE_SOURCE; group <= RENAME_DATE_FORMAT; ++group) {
        bool source = group == RENAME_DATE_SOURCE;
        int count = source ? 2 : DATE_FORMATS;
        struct ControlRect first = rename_date_option(w,group,0), last = rename_date_option(w,group,count-1);
        row_label(first.x,first.y-24,last.x+last.w-first.x,22,tr(source ? T_files_rename_date_source : T_files_rename_date_format),DIM,1,false);
        for (int i=0; i<count; ++i) {
          struct ControlRect r = rename_date_option(w,group,i);
          bool active = i == (source ? (int)draft->date_created : draft->date_format);
          if (active && draft->focus == group && window_focus() == WIN_FILES) control_focus_outline(r);
          control_row(r.x,r.y,r.w,r.h,active);
          control_fit_caption((struct ControlRect){r.x+3,r.y,r.w-6,r.h},labels[(source ? 0 : 2)+i],INK,linux_font_pixels(15),true);
        }
      }
      control_fit_caption((struct ControlRect){18,rename_field(w,0).y+42,w-36,26},tr(T_files_rename_date_hint),DIM,linux_font_pixels(14),false);
    }
    if (draft->mode == RENAME_NUMBER || draft->mode == RENAME_DATE) {
      bool before = *rename_before(draft);
      struct ControlRect first = rename_position(w,true), last = rename_position(w,false);
      row_label(first.x,first.y-24,last.x+last.w-first.x,22,tr(draft->mode == RENAME_DATE ? T_files_rename_date_position : T_files_rename_number_position),DIM,1,false);
      if (window_focus() == WIN_FILES && draft->focus == RENAME_FOCUS_POSITION)
        control_focus_outline(before ? first : last);
      control_row(first.x,first.y,first.w,first.h,before);
      control_row(last.x,last.y,last.w,last.h,!before);
      row_label(first.x+5,first.y,first.w-10,first.h,tr(T_files_rename_number_before),INK,1,true);
      row_label(last.x+5,last.y,last.w-10,last.h,tr(T_files_rename_number_after),INK,1,true);
    }
    if (draft->mode == RENAME_EXTENSION)
      control_fit_caption((struct ControlRect){18,rename_field(w,0).y+42,w-36,26},tr(T_files_rename_ext_notice),DIM,linux_font_pixels(14),false);
    snprintf(summary,sizeof summary,tr(T_files_selected_count),(unsigned)files->picked.count);
  } else {
    struct ListView list = rename_table(w,h);
    int status = 100, width = (list.area.w-status)/2;
    draft->visible = list.rows;
    draft->top = (int)scroll_step((size_t)draft->top,scroll_last((size_t)draft->count,(size_t)list.rows),0);
    row_label(list.area.x+8,52,width-16,28,tr(T_files_rename_old),DIM,1,false);
    row_label(list.area.x+width+8,52,width-16,28,tr(T_files_rename_new),DIM,1,false);
    for (int i = 0; i < list.rows && draft->top+i < draft->count; ++i) {
      struct ControlRect row = list_view_row(list,i);
      const struct RenameRow *entry = &draft->rows[draft->top+i];
      unsigned state = entry->state == 's' ? T_files_rename_same : entry->state == 'c' ? T_files_rename_conflict :
                       entry->state == 'd' ? T_files_rename_no_date : entry->state == 'i' ? T_files_rename_invalid_name : entry->state == 'm' ? T_io_gone : T_files_rename;
      list_view_row_draw(row,false,(draft->top+i)%2 != 0);
      row_label(row.x+8,row.y,width-16,row.h,entry->old,INK,1,false);
      row_label(row.x+width+8,row.y,width-16,row.h,*entry->new ? entry->new : "—",INK,1,false);
      row_label(row.x+2*width,row.y,status-4,row.h,tr(state),entry->state == 'c' || entry->state == 'd' ? DANGER_INK : DIM,1,true);
    }
    scroll_bar_draw(file_bar(w,h),&files->main_scroll);
    snprintf(summary,sizeof summary,tr(T_files_rename_summary),(unsigned)draft->changes,(unsigned)draft->blocked);
  }
  if (files->child > 0) linux_activity(w-43,15,ACCENT);
  row_label(18,h-74,w-36,25,files->notice ? tr(files->notice) : files->child > 0 && files->request == BATCH_RENAME ?
            tr(T_files_rename_working) : summary,files->notice ? INK : DIM,1,false);
  struct ControlRect back = rename_button(w,h,false), action = rename_button(w,h,true);
  if (files->child <= 0 || files->request == RENAME_PLAN)
    control_action(back.x,back.y,back.w,IC_BACK,tr(form ? T_cancel_action : T_back),!form && !draft->accept_focused);
  if (form || rename_can_apply())
    control_action(action.x,action.y,action.w,form ? IC_SEARCH : IC_CHECK,
                   tr(form ? T_files_batch_preview : T_files_rename),form || draft->accept_focused);
  else row_label(action.x,action.y,action.w,action.h,tr(T_files_rename),DIM,1,true);
}

static void draw_saved_searches(int w,int h) {
  struct SavedSearchList *saved = files->saved_searches;
  bool busy = files->child > 0;
  control_detail_title(12,w-120,tr(T_files_saved_searches), !busy ? T_back : 0);
  if (busy) linux_activity(w-42,15,ACCENT);
  else control_icon_action(refresh_button(w),IC_RELOAD,T_hardware_refresh,false);
  struct ListView list = file_rows(w,h);
  saved->visible = list.rows;
  int last = max_top(saved->count,list.rows);
  if (saved->top > last) saved->top = last;
  int mode_width = label_button_width(tr(T_files_search_content_mode),98);
  int scope_start = list.area.x+list.area.w*2/5;
  int mode_start = list.area.x+list.area.w-mode_width;
  for (int i = 0; i < list.rows && saved->top+i < saved->count; ++i) {
    int index = saved->top+i;
    struct ControlRect row = list_view_row(list,i);
    const struct SavedSearch *entry = &saved->entries[index];
    list_view_row_draw(row,index == saved->selected,index%2 != 0);
    linux_icon(IC_BOOKMARK,row.x+7,row.y+6,20,ACCENT,0);
    row_label(row.x+36,row.y,scope_start-row.x-42,row.h,entry->name,INK,1,false);
    row_label(scope_start,row.y,mode_start-scope_start-8,row.h,entry->scope,DIM,1,false);
    unsigned mode = search_modes[entry->mode].title;
    row_label(mode_start,row.y,mode_width-8,row.h,tr(mode),DIM,1,true);
  }
  scroll_bar_draw(file_bar(w,h),&files->main_scroll);
  if (files->notice) label(12,h-63,tr(files->notice),INK,1,w-12);
  else if (!busy && !saved->count) label(20,TOP+8,tr(T_files_saved_search_empty),DIM,1,w-12);
  if (!busy && saved->selected >= 0) {
    control_icon_action(saved_search_action(w,h,false),IC_DELETE,T_files_saved_search_remove,false);
    control_icon_action(saved_search_action(w,h,true),IC_OPEN,T_open,true);
  }
}

static void draw_tags(int w) {
  bool editing = files->view == TAG_EDITOR;
  const struct BatchTags *batch = &files->batch_tags;
  bool multiple = editing && batch->active;
  bool busy = files->child > 0;
  bool ready = !busy && (!editing || *(multiple ? batch->token : files->tag_token));
  control_detail_title(12,w-(busy ? 48 : 12),tr(editing ? T_files_tags : T_files_tag_search), T_back);
  if (multiple) {
    char count_label[96];
    snprintf(count_label,sizeof count_label,tr(T_files_selected_count),(unsigned)files->picked.count);
    row_label(18,46,tag_mode_button(w,0).x-26,26,count_label,DIM,1,false);
    for (int mode = 0; mode < 2; ++mode) {
      struct ControlRect r = tag_mode_button(w,mode);
      if (files->tag_focus == TAG_COUNT+mode) control_focus_outline(r);
      bool selected = batch->removing == (mode != 0);
      control_face(r.x,r.y,r.w,r.h,selected);
      row_label(r.x+4,r.y,r.w-8,r.h,tr(mode ? T_files_tag_remove : T_files_tag_apply),
                selected ? ON_ACCENT : INK,1,true);
    }
  } else {
    const char *item = editing ? files->preview_label : files->search_path ? files->search_folder : files->path_label;
    row_label(18,46,w-36,26,item,DIM,1,false);
  }
  if (busy) linux_activity(w-36,17,ACCENT);
  for (int color = 0; color < TAG_COUNT; ++color) {
    struct ControlRect r = tag_button(w,color);
    bool selected = multiple ? *batch->token && batch->counts[color] == (unsigned)files->picked.count :
                    editing && (files->tag_mask & (1u<<color));
    if (files->tag_focus == color) rounded(r.x-2,r.y-2,r.w+4,r.h+4,9,ACCENT);
    control_row(r.x,r.y,r.w,r.h,selected);
    rounded(r.x+12,r.y+12,12,12,6,tag_colors[color].color);
    int space = 66;
    if (multiple) {
      char coverage[32] = "—";
      if (*batch->token) snprintf(coverage,sizeof coverage,"%u/%d",batch->counts[color],files->picked.count);
      int width = text_width(coverage);
      space = 52+width;
      row_label(r.x+r.w-12-width,r.y,width,r.h,coverage,selected ? ACCENT : DIM,1,false);
    }
    row_label(r.x+34,r.y,r.w-space,r.h,tr(tag_colors[color].title),ready ? INK : DIM,1,false);
    if (selected && !multiple) linux_icon(IC_CHECK,r.x+r.w-27,r.y+9,18,ACCENT,0);
    else if (!editing) linux_icon(IC_FORWARD,r.x+r.w-26,r.y+10,16,DIM,0);
  }
  int note_y = 248;
  if (multiple && batch->reported) {
    char report[160];
    snprintf(report,sizeof report,tr(T_files_tags_batch_result),batch->changed,batch->unchanged,batch->failed);
    row_label(18,note_y,w-36,24,report,INK,1,false);
    note_y += 24;
  }
  if (files->notice) row_label(18,note_y,w-36,24,tr(files->notice),INK,1,false);
}

static void files_draw_body(int w, int h, bool folder_menu) {
  if (!files) { label(18,20,tr(T_files_io),INK,1,w-18); return; }
  if (files->view == IMAGE_EXPORT) { draw_image_export(w,h); return; }
  if (files->view == PATH_LEVELS) { draw_path_levels(w,h); return; }
  if (files->view == TAG_EDITOR || files->view == TAG_SEARCH) { draw_tags(w); return; }
  if (files->view == OPEN_WITH) { draw_open_with(w,h); return; }
  if (files->view == DEFAULT_APPS) { draw_default_apps(w); return; }
  if (files->view == RENAME_FORM || files->view == RENAME_RESULTS) { draw_batch_rename(w,h); return; }
  /* 文字重新換行或可見高度增加時，舊的捲動位置可能已經超出文末。 */
  if (files->view == TEXT && files->text_scroll > 0 &&
      (files->preview_w != w - 2 * PREVIEW_EDGE || files->preview_h != h - PREVIEW_TOP - PREVIEW_FOOT - 12)) {
    int top = files->truncated || files->preview_line ? 88 : 62;
    int end = wrap(22,top,w-22,files->text,1,0,INK) - (h-58);
    if (files->text_scroll > end) files->text_scroll = end > 0 ? end : 0;
  }
  files->preview_w = w - 2 * PREVIEW_EDGE;
  files->preview_h = h - PREVIEW_TOP - PREVIEW_FOOT - 12;
  bool busy = files->child > 0;
  if (files->view == PROPERTIES) {
    draw_properties(w,h);
    return;
  }
  if (files->view == ZIP_CONTENT) {
    draw_zip(w,h);
    return;
  }
  if (files->view == SAVED_SEARCHES) { draw_saved_searches(w,h); return; }
  if (files->view == SEARCH_RESULTS) {
    control_icon_action(file_view_back,IC_BACK,T_back,false);
    int title_x = files->selection >= 0 ? selection_button(12,2).x : 12;
    int title_right = files->selection >= 0 ? selection_info_button(w,true).x-8 : w-18;
    int title_width = title_right-title_x;
    if (files->recent_results) {
      if (!busy) control_icon_action(recent_clear_button(w),IC_DELETE,T_files_recent_clear,false);
      row_label(title_x,SEARCH_SELECTION_Y,title_width,36,tr(T_files_recent),INK,1,false);
    } else if (!busy) {
      control_icon_action(result_search_button(w),IC_SEARCH,T_files_search,false);
      if (*files->search_query && !files->tag_search_results)
        control_icon_action(save_search_button(w),IC_BOOKMARK,T_files_save_search,false);
      if (can_sort_search(w)) {
        for (size_t i = 0; i < sizeof search_sort_buttons/sizeof *search_sort_buttons; ++i) {
          struct ControlRect button = search_sort_button(i,w);
          const struct SearchSortButton *sort = &search_sort_buttons[i];
          bool selected = sort->column == files->search_sort.column;
          control_icon_action(button,sort->icon,sort->hint,selected);
          if (selected)
            linux_icon(files->search_sort.descending ? IC_DOWN : IC_UP,
                       button.x+button.w-10,button.y+2,9,0xffffff,0);
        }
      }
    }
    else if (files->request == SEARCH_FILES && !files->search_stopped)
      control_icon_action(result_search_button(w),IC_CLOSE,T_files_search_stop,false);
    if (!files->recent_results && files->search_path) {
      int query_width = title_width/2;
      row_label(title_x,SEARCH_SELECTION_Y,query_width-8,36,files->search_query,INK,1,false);
      row_label(title_x+query_width,SEARCH_SELECTION_Y,title_width-query_width,36,files->search_folder,DIM,1,false);
    } else if (!files->recent_results)
      row_label(title_x,SEARCH_SELECTION_Y,title_width,36,files->search_query,INK,1,false);
    struct ListView list = file_rows(w,h);
    files->visible = list.rows;
    int last = max_top(files->match_count,list.rows);
    if (files->top > last) files->top = last;
    int middle = w/2;
    for (int row = 0; row < files->visible && files->top+row < files->match_count; row++) {
      int index = files->top + row;
      struct ControlRect r = list_view_row(list,row);
      const struct Found *entry = &files->matches[index];
      list_view_row_draw(r,index==files->selection,index%2 != 0);
      enum Icon icon = entry->kind=='d'?IC_FOLDER:entry->kind=='l'?IC_LINK:IC_FILE;
      linux_icon(icon,20,r.y+5,22,ACCENT,0);
      row_label(48,r.y,middle-54,ROW,entry->name,INK,1,false);
      row_label(middle+4,r.y,w-middle-(entry->line ? 144 : 48),ROW,entry->folder,DIM,1,false);
      if (entry->line) {
        char line[80];
        snprintf(line,sizeof line,tr(T_files_search_line),(unsigned)entry->line);
        row_label(w-132,r.y,94,ROW,line,DIM,1,true);
      }
    }
    scroll_bar_draw(file_bar(w,h),&files->main_scroll);
    if (transfer_active()) {
      draw_transfer_progress(w,h);
      return;
    }
    if (!busy && !files->match_count && !files->notice && !files->search_stopped)
      label(20,SEARCH_TOP+8,tr(files->recent_results ? T_files_recent_empty : search_modes[files->result_mode].empty),DIM,1,w-12);
    if (files->selection >= 0) {
      control_icon_action(selection_button(12,0),IC_OPEN,T_open,true);
      control_icon_action(selection_button(12,1),IC_FOLDER,T_files_search_locate,false);
    }
    draw_info_button(w);
    draw_zip_button(w);
    char count[80];
    if (files->recent_results)
      snprintf(count,sizeof count,tr(T_files_recent_count),(unsigned)files->match_count);
    else snprintf(count,sizeof count,"%s %d",tr(T_files_search_matches),files->match_count);
    label(12,h-64,count,DIM,1,w-12);
    unsigned status = files->notice ? files->notice : files->search_stopped ? T_files_search_stopped :
                      files->search_timed_out ? T_files_search_timed_out :
                      files->search_limited ? T_files_search_limit : files->search_partial ?
                      search_modes[files->result_mode].partial : 0;
    if (status) label(25+text_width(count),h-64,tr(status),INK,1,w-12);
    if (busy && (files->request != SEARCH_FILES || !files->search_stopped)) linux_activity(w-82,15,ACCENT);
    return;
  }
  if (preview_view()) {
    draw_preview(w,h);
    return;
  }
  if (files->view != BROWSER && files->view != TRASH) {
    bool search = files->view == SEARCH_FORM;
    bool trash_search = files->view == TRASH_SEARCH_FORM;
    bool save_search = files->view == SAVE_SEARCH_FORM;
    bool location = files->view == LOCATION_FORM;
    bool prefix = files->view == PREFIX_FORM;
    unsigned caption = trash_search ? T_files_trash_search : save_search ? T_files_save_search : prefix ? T_files_locate_name :
                       location ? T_files_go_to_folder : files->view == NEW_FOLDER ? T_files_new :
                       files->view == NEW_FILE ? T_files_new_file :
                       files->view == GROUP_FOLDER ? T_files_group_selection : T_files_rename;
    unsigned placeholder = trash_search ? T_files_trash_search_hint : save_search ? T_files_saved_search_name : prefix ? T_files_name_prefix : location ? T_files_folder_path :
                           search ? search_modes[files->search_mode].placeholder : T_files_name;
    const char *title = search ? (files->search_path ? files->search_folder : files->path_label) : tr(caption);
    bool presets=search && !busy && files->search_mode!=SEARCH_NAMES;
    bool switch_presets=presets && search_preset_count(w)<search_preset_total();
    bool dates=presets && files->preset_page==PRESET_DATE;
    bool sizes=presets && files->preset_page==PRESET_SIZE;
    bool tags=presets && files->preset_page==PRESET_TAG;
    struct ControlRect field=search_access_switch(w);
    if (sizes) {
      unsigned label=files->allocated_sizes ? T_files_info_allocated : T_files_info_size;
      control_face(field.x,field.y,field.w,field.h,files->allocated_sizes);
      row_label(field.x,field.y,field.w,field.h,tr(label),files->allocated_sizes ? PAPER : INK,1,true);
      control_hint(field,files->allocated_sizes ? T_files_info_size : T_files_info_allocated);
    }
    if (tags) control_action(field.x,field.y,field.w,IC_TAG,
        tr(files->exclude_tags ? T_files_tag_exclude : T_files_tag_include),files->exclude_tags);
    row_label(18,16,(dates || sizes || tags) ? field.x-26 : presets ? search_type_switch(w).x-26 : w-36,34,title,INK,1,false);
    if (dates) {
      control_action(field.x,field.y,field.w,IC_TIME,
          tr(date_fields[files->date_field].title),files->date_field!=DATE_MODIFIED);
      control_hint(field,date_fields[(files->date_field+1)%DATE_FIELD_COUNT].title);
    }
    if (presets) control_icon_action(search_type_switch(w),files->preset_page==PRESET_TYPE ? IC_CALENDAR : IC_FILE,
        files->preset_page==PRESET_TYPE ? T_files_date_filters : T_files_type_filters,files->preset_page==PRESET_TYPE);
    if (presets) control_icon_action(search_size_switch(w),files->preset_page==PRESET_SIZE ? IC_CALENDAR : IC_DISK,
        files->preset_page==PRESET_SIZE ? T_files_date_filters : T_files_size_filters,files->preset_page==PRESET_SIZE);
    if (switch_presets) control_icon_action(search_date_switch(w),dates ? IC_CALENDAR : IC_FORWARD,
        tags ? T_files_more_tags : !dates ? T_files_more_types :
        next_preset_start(w)==0 ? T_files_recent_ranges : next_preset_start(w)==4 ? T_files_calendar_ranges : T_files_long_ranges,
        search_preset_start(w)!=0);
    bool input_focused = window_focus()==WIN_FILES && !busy && (!search || !files->search_filter_focused);
    control_field(18,64,w-36,38,input_focused);
    input_draw_line(26,75,w-28,files->input,tr(placeholder),input_focused);
    if (!busy || prefix)
      control_action(18,114,112,IC_CLOSE,tr(T_cancel_action),false);
    if (!busy) {
      control_action(138,114,112,search || trash_search ? IC_SEARCH : IC_CHECK,
                     tr(search || trash_search || prefix ? T_files_search : save_search ? T_monitor_save : location ? T_open : T_files_confirm),true);
      if (trash_search) draw_trash_presets(w);
      if (search) {
        for (enum FileSearchMode mode = SEARCH_NAMES; mode < SEARCH_MODES; ++mode) {
          struct ControlRect box = search_mode_button(w,mode);
          control_action(box.x,box.y,box.w,search_modes[mode].icon,tr(search_modes[mode].title),files->search_mode == mode);
        }
        if (files->search_mode!=SEARCH_NAMES) {
          const char *query=files->search_mode==SEARCH_TEXT ? files->search_filter_input : files->input;
          int first=search_preset_start(w);
          int count=search_preset_count(w);
          for (int i=first;i<first+count;++i) {
            struct ControlRect box=search_preset_button(w,i);
            size_t length;
            const char *token=search_preset_token(query,&length,i);
            bool active=search_preset_active(token,length,i);
            control_face(box.x,box.y,box.w,box.h,active);
            const char *label=search_preset_label(box.w,i);
            int inset=tags && i<TAG_COUNT && text_width(label)+24<=box.w ? 14 : 0;
            if (inset) rounded(box.x+7,box.y+14,8,8,4,tag_colors[i].color);
            row_label(box.x+inset,box.y,box.w-inset,box.h,label,active ? PAPER : INK,1,true);
            if (tags) control_hint(box,search_tag_title(i));
            else if (files->preset_page==PRESET_DATE) control_hint(box,search_dates[i].title);
            else if (files->preset_page==PRESET_TYPE) control_hint(box,search_types[i].title);
            else if (!i && !files->allocated_sizes) control_hint(box,T_files_empty_filter);
          }
        }
        control_icon_action(saved_searches_button(),IC_BOOKMARK,T_files_saved_searches,false);
        control_icon_action(tag_search_button(),IC_TAG,presets ? T_files_tag_filters : T_files_tag_search,tags);
        if (files->search_mode == SEARCH_TEXT) {
          const unsigned options[] = {TEXT_MATCH_CASE,TEXT_MATCH_REGEX,TEXT_MATCH_WORD};
          const char *const labels[] = {"Aa",".*","|ab|"};
          const unsigned hints[] = {T_hint_case_sensitive,T_hint_search_regex,T_hint_search_word};
          for (unsigned i = 0; i < sizeof options/sizeof *options; ++i) {
            struct ControlRect box = search_option_button(options[i]);
            bool selected = (files->search_options & options[i]) != 0;
            control_face(box.x,box.y,box.w,box.h,selected);
            row_label(box.x,box.y,box.w,box.h,labels[i],selected ? PAPER : INK,1,true);
            control_hint(box,hints[i]);
          }
          struct ControlRect field = search_filter_field(w);
          bool focused = window_focus()==WIN_FILES && files->search_filter_focused;
          control_field(field.x,field.y,field.w,field.h,focused);
          input_draw_line(field.x+8,field.y+10,field.x+field.w-8,
                          files->search_filter_input ? files->search_filter_input : "",
                          tr(T_files_search_content_filter),focused);
          control_hint(field,T_files_search_content_filter_hint);
        } else if (files->search_mode == SEARCH_CRITERIA) {
          bool selection = can_select_filter();
          struct ControlRect tag = tag_search_button();
          int x = tag.x+tag.w+12;
          int width = w-x-38;
          bool columns = selection && width >= 650;
          int col = columns ? width/2 : width;
          control_card(x,tag.y,w-x-18,selection ? 36 : 72);
          if (!selection || columns || !tags) {
            row_label(x+10,tag.y+1,col,17,tr(T_files_search_criteria_hint),DIM,1,false);
            row_label(x+10,tag.y+18,col,17,search_criteria_examples,DIM,1,false);
          }
          if (!selection || columns || tags) {
            int left = columns ? x+10+col : x+10;
            int top = tag.y+(selection ? 1 : 36);
            row_label(left,top,col,17,tr(tags ? T_files_tag_status_hint : T_files_search_depth_hint),DIM,1,false);
            row_label(left,top+17,col,17,tags ? "tag:red tag:blue -tag:gray ext:pdf" : search_metadata_examples,DIM,1,false);
          }
          if (selection) {
            for (enum FilterSelection mode=FILTER_REPLACE; mode<FILTER_COUNT; ++mode) {
              struct ControlRect box = select_filter_button(w,mode);
              control_card(box.x,box.y,box.w,box.h);
              row_label(box.x,box.y,box.w,box.h,tr(selection_filters[mode].title),INK,1,true);
              control_hint(box,selection_filters[mode].hint);
            }
            struct ControlRect last=select_filter_button(w,FILTER_KEEP);
            int left=last.x+last.w+12;
            char count[96];
            snprintf(count,sizeof count,tr(T_files_selected_count),(unsigned)files->picked.count);
            if (text_width(count)<=w-left-18) row_label(left,last.y,w-left-18,last.h,count,DIM,1,false);
          }
        }
      }
    }
  } else {
    int left = content_left(w);
    bool trash = files->view == TRASH;
    struct FileColumns columns = file_columns(w);
    bool selection_mode = supports_selection_mode() && files->selection_mode;
    int gutter = selection_mode ? SELECTION_GUTTER : 0;
    rect(left,0,w-left,BROWSER_HEADER_Y,TITLE_SURFACE);
    rect(left,BROWSER_HEADER_Y-1,w-left,1,LINE);
    rect(left,h-FILE_LIST_FOOT,w-left,1,LINE);
    struct ControlRect trash_target = trash_navigation(w,h);
    int trash_y = trash_target.y;
    int navigation_width = trash_target.w;
    if (left > 12) {
      rect(0,0,left-6,h,NAV);
      rect(left-7,0,1,h,sidebar_drag.width ? ACCENT : LINE);
      rounded(left-8,h/2-17,3,34,1,sidebar_drag.width ? ACCENT : DIM);
      row_label(18,49,left-38,25,tr(T_files_quick_access),DIM,1,false);
      rect(16,151,left-42,1,LINE);
      bool picker = host_volume_picker();
      row_label(18,161,left-(picker ? 65 : 38),25,tr(T_files_computer),DIM,1,false);
      if (picker) control_icon_action(connect_volume_button(left),IC_ADD,T_files_connect_disk,false);
      draw_folders(h,trash,folder_menu);
      if (!folder_menu && !files->confirmation && window_focus() == WIN_FILES &&
          workspace.sidebar.kind == SIDEBAR_TRASH)
        control_field(trash_target.x-2,trash_y-2,navigation_width+4,trash_target.h+4,true);
    }
    bool trash_selected = folder_menu ? workspace.menu_trash : trash;
    if (left > 12) {
      if (trash_selected) control_row(trash_target.x,trash_y,navigation_width,trash_target.h,true);
      linux_icon(IC_DELETE,trash_target.x+8,trash_y+8,18,trash_selected ? ACCENT : DIM,0);
      row_label(trash_target.x+36,trash_y,navigation_width-42,trash_target.h,tr(T_files_trash),INK,1,false);
      control_hint(trash_target,T_files_trash);
    } else control_icon_action(trash_target,IC_DELETE,T_files_trash,trash_selected);
    if (!trash) {
      struct ControlRect search = search_shortcut(w,h);
      if (left > 12) {
        control_field(search.x,search.y,search.w,search.h,false);
        linux_icon(IC_SEARCH,search.x+10,search.y+9,18,DIM,0);
        row_label(search.x+38,search.y,search.w-48,search.h,tr(T_files_search),DIM,1,false);
        control_hint(search,T_files_search);
      } else control_icon_action(search,IC_SEARCH,T_files_search,false);
    }
    if (files_can_transfer(FILE_TRASH))
      control_icon_action(selection_button(left,2),IC_DELETE,T_files_send_to_trash,false);
    if (trash && !busy) {
      control_icon_action(trash_back_shortcut(w),IC_BACK,T_back,false);
      struct ControlRect search = trash_search_button(w);
      control_icon_action(search,IC_SEARCH,T_files_trash_search,*files->trash_query);
      if (*files->trash_query) {
        struct ControlRect clear = trash_clear_search_button(w);
        int x = search.x+search.w+8;
        row_label(x,search.y,clear.x-x-6,search.h,files->trash_query,INK,1,false);
        control_icon_action(clear,IC_CLOSE,T_files_trash_clear_search,false);
      }
    }
    if (!busy) toolbar_glyph(refresh_button(w),IC_TOOL_RELOAD,T_hardware_refresh,false);
    if (!busy && supports_selection_mode()) {
      struct ControlRect button = selection_mode_button(w);
      if (button.w)
        toolbar_glyph(button,IC_SELECT_FILES,
                            selection_mode ? T_files_selection_mode_off : T_files_selection_mode_on,selection_mode);
    }
    if (!trash && !busy) {
      struct ControlRect recent = recent_navigation(w);
      if (left>12) {
        linux_icon(IC_TIME,recent.x+8,recent.y+8,18,DIM,0);
        row_label(recent.x+36,recent.y,recent.w-42,recent.h,tr(T_files_recent),INK,1,false);
        control_hint(recent,T_files_recent);
      } else if (recent.w) control_icon_action(recent,IC_TIME,T_files_recent,false);
      struct ControlRect prefix = prefix_button(w);
      if (prefix.w && can_locate_prefix()) toolbar_glyph(prefix,IC_LOCATE_FILE,T_files_locate_name,false);
      if (*files->dir) {
        const enum Icon glyphs[]={IC_GRID_VIEW,IC_SMALL_GRID,IC_LIST_VIEW};
        struct ControlRect first=view_segment(w,0);
        control_card(first.x,first.y,first.w*3,first.h);
        for (int i=0;i<3;++i) {
          struct ControlRect r=view_segment(w,i);
          bool active=files->icon_view==view_modes[i];
          if (active) control_row(r.x+2,r.y+2,r.w-4,r.h-4,true);
          bool caption = text_width(tr(view_titles[i]))+31<=r.w;
          int x=caption ? r.x+7 : r.x+(r.w-18)/2;
          linux_icon(glyphs[i],x,r.y+7,18,active ? ACCENT : DIM,0);
          if (caption) row_label(x+23,r.y,r.w-32,r.h,tr(view_titles[i]),active ? ACCENT : DIM,1,false);
          control_hint(r,view_titles[i]);
        }
      }
    }
    if (can_empty_trash()) {
      struct ControlRect button = empty_trash_button(w);
      control_action(button.x,button.y,button.w,IC_DELETE,tr(T_files_empty_trash),false);
    }
    if (files_can_transfer(FILE_NEW_FILE)) {
      toolbar_glyph(create_entry_button(left,false),IC_FILE_PLUS,T_files_new_file,false);
      toolbar_glyph(create_entry_button(left,true),IC_FOLDER_PLUS,T_files_new,false);
    }
    const enum Icon icons[] = {IC_COPY, IC_CUT, IC_PASTE};
    const unsigned captions[] = {T_clipboard_copy, T_clipboard_cut, T_clipboard_paste};
    for (enum FileAction action = FILE_COPY; action <= FILE_PASTE; action++) {
      if (files_can_transfer(action))
        control_icon_action(transfer_button(left,action),icons[action],captions[action],false);
    }
    if (trash) {
      label(left+38+gutter,TRASH_HEADER_Y+7,tr(T_files_name),DIM,1,w-194);
      row_label(w-198,TRASH_HEADER_Y,154,26,tr(T_files_trash_date),DIM,1,true);
      if (!busy && *files->trash_query && !files->total)
        label(left+12,TRASH_HEADER_Y+42,tr(T_files_trash_search_empty),DIM,1,w-18);
    } else {
      bool pin = favorite_current();
      const enum Icon icons[] = {IC_PATH_BACK,IC_PATH_FORWARD,IC_PATH_UP};
      const unsigned titles[] = {T_back,T_hint_forward,T_picker_parent};
      const bool enabled[] = {can_visit(-1),can_visit(1),!busy && files->dir[1]};
      for (enum NavigationButton button = NAV_BACK; button < NAV_BUTTONS; ++button) {
        struct ControlRect r = navigation_button(left,button);
        if (button == NAV_BACK) rect(r.x-4,r.y+6,1,r.h-12,LINE);
        linux_icon(icons[button],r.x+5,r.y+8,18,enabled[button] ? INK : DIM,0);
        control_hint(r,titles[button]);
      }
      draw_path_bar(w,left,pin,busy);
      if (pin) {
        struct ControlRect r = favorite_button(w);
        bool saved = favorite_index(files->dir) >= 0;
        control_row(r.x,r.y,r.w,r.h,saved);
        linux_icon(IC_BOOKMARK,r.x+8,r.y+6,18,saved ? ACCENT : DIM,0);
        control_hint(r,saved ? T_files_favorites_remove : T_files_favorites_add);
      }
      if (workspace.listing_api >= LISTING_VISIBILITY) {
        struct ControlRect r = hidden_button(w,pin);
        control_row(r.x,r.y,r.w,r.h,files->show_hidden);
        linux_icon(IC_VISIBILITY,r.x+8,r.y+6,18,busy ? DIM : ACCENT,files->show_hidden);
        control_hint(r,files->show_hidden ? T_hint_hide_hidden : T_picker_hidden);
      }
      if (directory_has_sort_headers()) draw_sort_headers(w,&columns);
    }
    struct FileItems items = file_items(w,h);
    struct ListView list = items.lines;
    files->visible = file_items_visible(items);
    files->icon_columns = items.columns;
    if (files->top > last_row()) files->top = last_row();
    int thumbnail_slots[PAGE];
    if (!trash && files->icon_view) {
      prepare_thumbnails(items,thumbnail_slots);
      if (thumbnails.stream >= 0)
        linux_activity(w-34,h-FILE_LIST_FOOT+6,ACCENT);
    }
    int cursor = selection_mode && window_focus()==WIN_FILES && workspace.sidebar.kind==SIDEBAR_NONE ?
        visible_selection_cursor() : -1;
    for (int row = 0; row < files->visible && files->top+row < files->count; row++) {
      int index = files->top + row;
      struct ControlRect r = file_item_rect(items,row);
      const struct Entry *entry = &files->entries[index];
      bool selected = pick_index(&files->picked,entry->name) >= 0;
      bool icons = !trash && files->icon_view;
      if (icons) draw_icon_entry(r,entry,selected,index==cursor,thumbnail_slots[row]);
      else list_view_row_draw(r,selected,(files->start+(size_t)index)%2 != 0);
      if (!selection_mode && selected && files->picked.count > 1 && index == files->selection &&
          window_focus() == WIN_FILES && workspace.sidebar.kind == SIDEBAR_NONE)
        rounded(r.x+2,r.y+5,3,r.h-10,1,ACCENT);
      if (icons) continue;
      if (selection_mode) draw_selection_box(left+8,r.y+7,selected,index==cursor);
      if (trash || !draw_package_icon(entry,left+8+gutter,r.y+5,22))
        linux_icon(entry->kind=='d'?IC_FOLDER:entry->kind=='l'?IC_LINK:IC_FILE,left+8+gutter,r.y+5,22,ACCENT,0);
      if (trash) {
        row_label(left+38+gutter,r.y,w-left-244-gutter,ROW,entry->label,INK,1,false);
        char date[sizeof entry->date];
        snprintf(date,sizeof date,"%s",entry->date);
        if (strlen(date) == 19) date[10] = ' ';
        row_label(w-198,r.y,154,ROW,*entry->original ? date : tr(T_files_trash_unknown),DIM,1,true);
      } else if (workspace.listing_api >= LISTING_SORTED) draw_sort_entry(&columns,r.y,entry);
      else {
        row_label(left+38+gutter,r.y,w-left-164-gutter,ROW,entry->label,INK,1,false);
        if (entry->kind == 'f') {
          char size[32];
          format_compact_size(size,sizeof size,entry->size);
          row_label(w-132,r.y,88,ROW,size,DIM,1,true);
        }
      }
    }
    scroll_bar_draw(file_bar(w,h),&files->main_scroll);
    if (column_drag.tab == files && column_drag.width == w && column_drag.moved &&
        adjustable_columns(w)) {
      int bottom = list.area.y+list.rows*ROW;
      rect(column_drag.preview-1,BROWSER_HEADER_Y,2,bottom-BROWSER_HEADER_Y,ACCENT);
    }
    if (!files->count && !busy && (trash || *files->dir) && !files->notice)
      label(left+8,list.area.y+8,tr(trash?T_files_trash_empty:T_files_empty),DIM,1,w-12);
    if (!busy) {
      struct ControlRect first = selection_button(left,0);
      if (can_restore()) control_icon_action(first,IC_RESTORE,T_files_restore,true);
      if (can_restore_to()) control_icon_action(selection_button(left,1),IC_FOLDER,T_files_restore_to,false);
      if (!trash && one_selected()) {
        control_icon_action(first,IC_OPEN,T_open,true);
        control_icon_action(selection_button(left,1),IC_NEW,T_files_rename,false);
      } else if (!trash && files->picked.count > 1)
        control_icon_action(first,IC_NEW,T_files_batch_rename,false);
      draw_info_button(w);
      draw_zip_button(w);
      if (!trash) airdrop_draw(left,w);
    }
  }
  if (!busy && volumes.stream >= 0 && content_left(w) > 12 && (files->view == BROWSER || files->view == TRASH))
    linux_activity(151,20,ACCENT);
  if (busy) {
    if ((files->request == FOLDERS || files->request == FAVORITES) && content_left(w) > 12)
      linux_activity(151,20,ACCENT);
    else linux_activity(w-38,15,ACCENT);
    if (files->request == UNMOUNT_VOLUME || files->request == MOUNT_VOLUME)
      label(content_left(w)+2,h-FILE_LIST_FOOT+6,
            tr(files->request == MOUNT_VOLUME ? T_files_mounting : T_files_unmounting),DIM,1,w-18);
    if (transfer_active()) draw_transfer_progress(w,h);
  } else if (files->notice) {
    bool listing = files->view == BROWSER || files->view == TRASH;
    label(listing?content_left(w)+2:18,h-(listing?FILE_LIST_FOOT-6:64),tr(files->notice),INK,1,w-18);
  } else if (files->batch_report) {
    char report[192];
    unsigned caption = files->rename_result_label ? files->rename_result_label :
                       files->batch_error == T_files_transfer_cancelled ? T_files_batch_stopped : T_files_batch_result;
    snprintf(report,sizeof report,tr(caption),(unsigned)files->batch_done,(unsigned)files->batch_failed);
    int x = content_left(w)+2, y = h-FILE_LIST_FOOT+6;
    label(x,y,report,INK,1,w-18);
    if (files->batch_error) label(x+text_width(report)+12,y,tr(files->batch_error),DIM,1,w-18);
  } else if (files->view == TRASH && files->trash_report) {
    char report[180];
    snprintf(report,sizeof report,"%s %" PRIu64 "  ·  %s %" PRIu64,
             tr(T_files_trash_removed),files->trash_removed,tr(T_files_trash_errors),files->trash_errors);
    label(content_left(w)+2,h-FILE_LIST_FOOT+6,report,INK,1,w-18);
  } else if (files->view == TRASH && files->picked.count > 1) {
    char count[80];
    snprintf(count,sizeof count,tr(T_files_selected_count),(unsigned)files->picked.count);
    label(content_left(w)+2,h-FILE_LIST_FOOT+6,count,INK,1,w-18);
  } else if (can_restore() && files->selection >= 0) {
    int x = content_left(w) + 2;
    label(x,h-FILE_LIST_FOOT+6,files->entries[files->selection].original,DIM,1,w-18);
  } else if (files->view == TRASH && *files->trash_query && files->total) {
    char count[80];
    snprintf(count,sizeof count,tr(T_files_items_count),files->total);
    label(content_left(w)+2,h-FILE_LIST_FOOT+6,count,DIM,1,w-18);
  } else if (files->view == BROWSER) {
    int x = content_left(w)+2, y = h-FILE_LIST_FOOT+6;
    char count[80];
    if (files->picked.count)
      snprintf(count,sizeof count,tr(T_files_selected_count),(unsigned)files->picked.count);
    else snprintf(count,sizeof count,tr(T_files_items_count),files->total);
    label(x,y,count,DIM,1,w-18);
    x += text_width(count)+16;
    if (*clipboard_files.path) {
      const char *verb = tr(clipboard_files.cut ? T_files_pending_move : T_files_pending_copy);
      const char *caption = clipboard_files.label;
      if (clipboard_files.group.count) {
        snprintf(count,sizeof count,tr(T_files_selected_count),(unsigned)clipboard_files.group.count);
        caption = count;
      }
      label(x,y,verb,ACCENT,1,w-18);
      label(x+text_width(verb)+12,y,caption,DIM,1,w-18);
    }
  }
  if (files->confirmation) {
    control_hint_block((struct ControlRect){0,0,w,h});
    bool unmount = files->confirmation == CONFIRM_UNMOUNT;
    bool mount = files->confirmation == CONFIRM_MOUNT;
    bool rename_history = files->confirmation == CONFIRM_RENAME_HISTORY;
    bool sharing=files->confirmation==CONFIRM_DROP_FILES || files->confirmation==CONFIRM_DROP_CLIP;
    const char *title = sharing ? "AirDrop" : tr(mount ? T_files_mount : unmount ? T_files_unmount :
                          rename_history ? rename_history_title() : T_files_empty_trash);
    struct ControlRect box = confirmation_box(w,h);
    struct ControlRect cancel = confirmation_choice(w,h,false), accept = confirmation_choice(w,h,true);
    control_card(box.x,box.y,box.w,box.h);
    label(box.x+16,box.y+17,title,INK,2,box.x+box.w-16);
    if (sharing) {
      static const char *const prompt[]={"Share via AirDrop?","確認透過 AirDrop 分享？","AirDrop で共有しますか？","AirDrop으로 공유할까요?"};
      unsigned lang=desktop_locale();
      row_label(box.x+16,box.y+52,box.w-32,26,prompt[lang<4?lang:0],INK,1,false);
      char count[64];
      snprintf(count,sizeof count,"%s × %d",tr(T_send),files->picked.count);
      const char *detail=files->confirmation==CONFIRM_DROP_CLIP?tr(T_workbench_clipboard):
        files->picked.count>0?count:one_selected()?files->entries[files->selection].name:"";
      control_ellipsis((struct ControlRect){box.x+16,box.y+78,box.w-32,26},detail,DIM,14);
    } else if (unmount || mount) {
      const struct Volume *volume = mount ? find_volume(volumes.items,volumes.count,0,files->selected_path) : NULL;
      row_label(box.x+16,box.y+52,box.w-32,26,volume ? volume->label : files->selected_path,INK,1,false);
      row_label(box.x+16,box.y+78,box.w-32,26,tr(mount ? T_files_mount_prompt : T_files_unmount_prompt),DIM,1,false);
    } else if (rename_history) {
      char detail[180];
      snprintf(detail,sizeof detail,tr(files->redo_rename ? T_files_redo_rename_prompt : T_files_undo_rename_prompt),files->rename_history_count);
      row_label(box.x+16,box.y+52,box.w-32,26,files->path_label,INK,1,false);
      row_label(box.x+16,box.y+78,box.w-32,26,detail,DIM,1,false);
    } else {
      wrap(box.x+16,box.y+60,box.x+box.w-16,tr(T_files_trash_warning),box.y+57,box.y+113,DIM);
    }
    if (mount) control_switch_row(mount_read_only_switch(w,h),tr(T_files_mount_read_only),
                                  files->mount_read_only,files->confirm_focus == CONFIRM_READ_ONLY);
    control_action(cancel.x,cancel.y,cancel.w,IC_CLOSE,tr(T_cancel_action),files->confirm_focus == CONFIRM_CANCEL_BUTTON);
    control_action(accept.x,accept.y,accept.w,mount ? IC_ADD : unmount ? IC_EJECT :
                   sharing ? IC_SEND : rename_history ? (files->redo_rename ? IC_RELOAD : IC_RESTORE) : IC_DELETE,sharing?tr(T_send):title,files->confirm_focus == CONFIRM_ACCEPT_BUTTON);
  }
}

enum { REOPEN_TAB_SPACE = 38 };
static int file_layout_space(int w) { return w >= 340 ? 2*REOPEN_TAB_SPACE : 0; }
static struct ControlRect file_layout_button(int w,bool save) {
  int space = file_layout_space(w);
  return (struct ControlRect){w-46-(save ? space : REOPEN_TAB_SPACE),3,space ? 34 : 0,30};
}
static struct ControlRect reopen_tab_button(int w) {
  return (struct ControlRect){w-46-file_layout_space(w)-REOPEN_TAB_SPACE,3,
                             closed_count && tab_count < FILE_TABS ? 34 : 0,30};
}
static struct ControlRect transfers_button(int w) {
  int left = w-46-file_layout_space(w)-(reopen_tab_button(w).w ? REOPEN_TAB_SPACE : 0)-REOPEN_TAB_SPACE;
  return (struct ControlRect){left,3,34,30};
}
static struct TabStrip tabs_layout(int w) {
  int space = file_layout_space(w)+(reopen_tab_button(w).w ? REOPEN_TAB_SPACE : 0)+REOPEN_TAB_SPACE;
  struct TabStrip strip = tab_strip_layout(w-space,content_left(w),tab_count,active_tab,&tab_start);
  strip.add.x += space;
  return strip;
}

bool files_tab_context_hit(int x,int y,int width) {
  context_tab = NULL;
  history_rows=0;
  if (!files || files->confirmation || y < 0 || y >= FILES_TAB_STRIP) return false;
  if (control_contains(reopen_tab_button(width),x,y) && tab_action_can(FILE_TAB_REOPEN,active_tab)) {
    history_rows=(int)closed_count;
    for (size_t i=0;i<closed_count;++i)
      memcpy(history_ids[i],closed_locations[closed_count-1-i].tab_id,sizeof history_ids[i]);
    return true;
  }
  struct TabStrip strip = tabs_layout(width);
  for (int i = 0; i < strip.shown; ++i) {
    if (!control_contains(tab_rect(strip,i),x,y)) continue;
    context_tab = tabs[strip.first+i];
    return true;
  }
  return false;
}

bool files_tab_context_anchor(int width,struct ControlRect *anchor) {
  if (!files || files->confirmation) return false;
  struct TabStrip strip = tabs_layout(width);
  int slot = active_tab-strip.first;
  *anchor = slot >= 0 && slot < strip.shown ? tab_rect(strip,slot) : strip.add;
  history_rows=0;
  context_tab = files;
  return true;
}
static int tab_drop(struct TabStrip strip,int x,int y) {
  if (strip.first && control_contains(strip.back,x,y)) return strip.first-1;
  if (strip.first+strip.shown < tab_count && control_contains(strip.forward,x,y))
    return strip.first+strip.shown;
  for (int i = 0; i < strip.shown; ++i) {
    struct ControlRect r = tab_rect(strip,i);
    r.w += 4;
    if (control_contains(r,x,y)) return strip.first+i;
  }
  return -1;
}

static int drag_row(int x, int y, int w, int h) {
  int row = file_item_hit(file_items(w,h-FILES_TAB_STRIP),x,y-FILES_TAB_STRIP);
  int index = files->top+row;
  return row >= 0 && index < files->count ? index : -1;
}

// 側欄與表格共用命中判斷，負值代表側欄，正值為欄界索引。
static int files_resize_handle(int x,int y,int w,int h,struct FileColumns *columns) {
  if (!files || files->confirmation || x<0 || x>=w || y<FILES_TAB_STRIP || y>=h) return 0;
  if (tree_pane(w) && abs(x-content_left(w)+7)<=4) return -1;
  y-=FILES_TAB_STRIP;
  if (y<BROWSER_HEADER_Y || y>=DIRECTORY_TOP || !adjustable_columns(w)) return 0;
  *columns=file_columns(w);
  for (int i=1;i<SORT_COLUMNS;++i)
    if (control_contains(column_handle(columns,i),x,y)) return i;
  return 0;
}
enum CursorShape files_cursor_at(int x,int y,int w,int h) {
  struct FileColumns columns;
  return files_resize_handle(x,y,w,h,&columns) ? POINTER_HORIZONTAL : POINTER_ARROW;
}
static enum CursorShape share_cursor=POINTER_ARROW;
void files_share_cursor(enum CursorShape cursor) {
  if (cursor==share_cursor) return;
  if (cursor!=POINTER_ARROW && transfer_drag.active) {
    // 離開檔案總管後，舊的邊緣捲動與資料夾標示都應停止。
    transfer_drag.scroll_at=0;
    transfer_drag.scroll_pane=SCROLL_NONE;
    transfer_drag.scroll_direction=0;
    transfer_drag.target=(struct ControlRect){0};
    transfer_drag.destination[0]=0;
    transfer_drag.mount=0;
  }
  share_cursor=cursor;
  desktop_invalidate();
}
int files_share_selection(const char **dir,const char *const **names) {
  if (!files || files!=transfer_drag.tab || !transfer_drag.active || transfer_drag.paging ||
      files->child>0 || files->confirmation || window_focus()!=WIN_FILES) return 0;
  *dir=files->dir;
  *names=(const char *const *)files->picked.names;
  return files->picked.count;
}
enum CursorShape files_drag_cursor(void) {
  if (share_cursor!=POINTER_ARROW) return share_cursor;
  if (sidebar_drag.width || column_drag.tab) return POINTER_HORIZONTAL;
  if (tab_drag.moved) return tab_drag.to<0 ? POINTER_NO_DROP : POINTER_MOVE;
  if (!transfer_drag.active) return POINTER_ARROW;
  if (transfer_drag.paging || transfer_drag.needs_frame || !*transfer_drag.destination)
    return POINTER_NO_DROP;
  return transfer_drag.copy ? POINTER_COPY : POINTER_MOVE;
}
bool files_drag_press(int x, int y, int w, int h) {
  if (!files || files->confirmation) return false;
  struct FileColumns columns;
  int boundary=files_resize_handle(x,y,w,h,&columns);
  if (boundary<0) {
    sidebar_drag.width=w;
    sidebar_drag.x=x;
    sidebar_drag.start=sidebar_drag.preview=sidebar_fit(w,preferred_sidebar_width());
    desktop_invalidate();
    return true;
  }
  if (boundary>0) {
    column_drag.tab = files;
    column_drag.boundary = boundary;
    column_drag.x = x;
    column_drag.width = w;
    column_drag.start = column_drag.preview = columns.edge[boundary];
    column_drag.moved = false;
    return true;
  }
  column_click.tab = NULL;
  if (y >= 0 && y < FILES_TAB_STRIP && tab_count > 1 && !files_layout_pending()) {
    struct TabStrip strip = tabs_layout(w);
    for (int i = 0; i < strip.shown; ++i) {
      struct ControlRect label = tab_rect(strip,i);
      label.w -= 28;
      if (!control_contains(label,x,y)) continue;
      tab_drag.from = strip.first+i;
      tab_drag.to = -1;
      tab_drag.x = x;
      tab_drag.y = y;
      tab_drag.moved = false;
      return true;
    }
  }
  if (files->view != BROWSER || files->child > 0 ||
      !*files->dir || files->selection_mode) return false;
  int index = drag_row(x,y,w,h);
  if (index < 0) return false;
  transfer_drag.tab = files;
  transfer_drag.origin_x = x;
  transfer_drag.origin_y = y;
  snprintf(transfer_drag.name,sizeof transfer_drag.name,"%s",files->entries[index].name);
  return true;
}

bool files_drag_cancel(void) {
  files_share_cursor(POINTER_ARROW);
  bool dragging = tab_drag.from >= 0 || column_drag.tab || sidebar_drag.width;
  if (tab_drag.moved || column_drag.tab || sidebar_drag.width) desktop_invalidate();
  sidebar_drag.width=0;
  column_click.tab = column_drag.tab = NULL;
  tab_drag.from = tab_drag.to = -1;
  tab_drag.moved = false;
  if (!transfer_drag.tab) return dragging;
  if (transfer_drag.active) desktop_invalidate();
  memset(&transfer_drag,0,sizeof transfer_drag);
  return true;
}

void files_drag_copy(bool copy) {
  if (!transfer_drag.active || transfer_drag.copy == copy) return;
  transfer_drag.copy = copy;
  desktop_invalidate();
}

static const char *drag_destination(int x,int y,int w,int h,struct ControlRect *target,
                                    char path[PATH_MAX],uint64_t *mount) {
  if (y < 0) return NULL;
  if (y < FILES_TAB_STRIP) {
    struct TabStrip strip = tabs_layout(w);
    for (int i = 0; i < strip.shown; ++i) {
      struct ControlRect rect = tab_rect(strip,i);
      struct Files *tab = tabs[strip.first+i];
      if (!control_contains(rect,x,y)) continue;
      if (tab == files || tab->view != BROWSER || tab->child > 0 || !*tab->dir) return NULL;
      *target = rect;
      return tab->dir;
    }
    return NULL;
  }
  int body_y = y-FILES_TAB_STRIP, body_h = h-FILES_TAB_STRIP;
  if (tree_pane(w) && x < content_left(w)) {
    struct ListView list = folder_rows(body_h);
    int row = list_view_hit(list,x,body_y);
    if (row < 0) return NULL;
    int index = workspace.tree_top+row, pinned = shortcut_rows();
    *target = list_view_row(list,row);
    target->y += FILES_TAB_STRIP;
    if (index < pinned) return index ? workspace.favorites[index-1].path : NULL;
    const struct Volume *volume = sidebar_volume(index);
    if (volume) {
      if (volume->token || (removable_location(volume->path) &&
          control_contains(volume_eject(*target),x,y))) return NULL;
      *mount = volume->id;
      return volume->path;
    }
    index -= tree_start();
    if (index < 0 || index >= workspace.tree_count || workspace.tree[index].next) return NULL;
    return tree_path(&workspace.tree[index]);
  }
  int index = drag_row(x,y,w,h);
  if (index < 0 || files->entries[index].kind != 'd' ||
      pick_index(&files->picked,files->entries[index].name) >= 0 ||
      !make_path(files->entries[index].name,path,PATH_MAX)) return NULL;
  *target = file_item_rect(file_items(w,body_h),index-files->top);
  target->y += FILES_TAB_STRIP;
  return path;
}

static const char *drag_target(int x,int y,int w,int h,struct ControlRect *rect,char path[PATH_MAX],uint64_t *mount) {
  *mount = 0;
  const char *target = drag_destination(x,y,w,h,rect,path,mount);
  if (target && strcmp(target,files->dir)) return target;
  *rect = (struct ControlRect){0};
  *mount = 0;
  return NULL;
}

static void drag_remember_target(const char *path,struct ControlRect target,uint64_t mount) {
  transfer_drag.target = target;
  transfer_drag.mount = mount;
  snprintf(transfer_drag.destination,sizeof transfer_drag.destination,"%s",path ? path : "");
}

static void drag_update_edge(int w,int h,uint64_t now) {
  int y = transfer_drag.y-FILES_TAB_STRIP;
  bool sidebar = tree_pane(w) && transfer_drag.x < content_left(w);
  enum ScrollTarget pane = SCROLL_NONE;
  int direction = 0;
  struct ListView list = sidebar ? folder_rows(h-FILES_TAB_STRIP) : file_items(w,h-FILES_TAB_STRIP).lines;
  if (list.rows && control_contains(list.area,transfer_drag.x,y)) {
    if (y-list.area.y < DROP_SCROLL_EDGE) direction = -1;
    else if (list.area.y+list.area.h-y <= DROP_SCROLL_EDGE) direction = 1;
    if (direction) pane = sidebar ? SCROLL_TREE : SCROLL_FILES;
  }
  if (pane == transfer_drag.scroll_pane && direction == transfer_drag.scroll_direction) return;
  transfer_drag.scroll_pane = pane;
  transfer_drag.scroll_direction = direction;
  transfer_drag.scroll_at = direction ? now+DROP_SCROLL_DELAY_MS : 0;
}

static bool drag_current(void) {
  return files && files == transfer_drag.tab && window_focus() == WIN_FILES &&
         files->view == BROWSER && !files->confirmation;
}

static void drag_scroll_tick(uint64_t now) {
  if (!transfer_drag.active) return;
  if (!drag_current() || !files->picked.count || (files->child > 0 && !transfer_drag.paging)) {
    files_drag_cancel();
    return;
  }
  const struct Window *window = window_get(WIN_FILES);
  int w = window->w-4, h = window->h-40;
  if (transfer_drag.paging) {
    if (files->child > 0) return;
    if (files->notice) { files_drag_cancel(); return; }
    transfer_drag.paging = false;
  } else {
    if (transfer_drag.needs_frame || !transfer_drag.scroll_at || now < transfer_drag.scroll_at) return;
    drag_update_edge(w,h,now);
    if (!transfer_drag.scroll_at || now < transfer_drag.scroll_at) return;
    bool sidebar = transfer_drag.scroll_pane == SCROLL_TREE;
    struct FileItems items = sidebar ? (struct FileItems){folder_rows(h-FILES_TAB_STRIP),1} :
                            file_items(w,h-FILES_TAB_STRIP);
    size_t first = sidebar ? (size_t)workspace.tree_top : files->start+(size_t)files->top;
    size_t total = sidebar ? (size_t)sidebar_count() : files->total;
    size_t goal = scroll_step(first,scroll_last(total,(size_t)file_items_visible(items)),
                              transfer_drag.scroll_direction*items.columns);
    if (goal == first) { transfer_drag.scroll_at = 0; return; }
    transfer_drag.scroll_at = now+DROP_SCROLL_STEP_MS;
    transfer_drag.needs_frame = true;
    if (sidebar) {
      workspace.tree_top = (int)goal;
      scroll_bar_show(&workspace.tree_scroll,now);
    } else {
      scroll_to(goal);
    }
    if (files->child > 0) {
      transfer_drag.paging = true;
      drag_remember_target(NULL,(struct ControlRect){0},0);
      return;
    }
  }
  char path[PATH_MAX];
  struct ControlRect rect;
  uint64_t mount;
  const char *target = drag_target(transfer_drag.x,transfer_drag.y,w,h,&rect,path,&mount);
  drag_remember_target(target,rect,mount);
  desktop_invalidate();
}

bool files_drag_motion(int x,int y,int w,int h,bool down,bool copy) {
  if (sidebar_drag.width) {
    if (!files || files->confirmation || sidebar_drag.width!=w || window_focus()!=WIN_FILES || !tree_pane(w)) {
      files_drag_cancel();
      return true;
    }
    int width=sidebar_fit(w,sidebar_drag.start+x-sidebar_drag.x);
    if (width!=sidebar_drag.preview || !down) desktop_invalidate();
    sidebar_drag.preview=width;
    if (!down) {
      sidebar_drag.width=0;
      if (width!=sidebar_drag.start && !files_set_sidebar_width(width)) {
        sidebar_width=width;
        notify(T_files_layout_failed);
      }
    }
    return true;
  }
  if (column_drag.tab) {
    if (column_drag.tab != files || column_drag.width != w || window_focus() != WIN_FILES ||
        !adjustable_columns(w)) {
      files_drag_cancel();
      return true;
    }
    struct FileColumns columns = file_columns(w);
    int boundary = column_drag.boundary;
    int delta = x-column_drag.x;
    bool moved = column_drag.moved || abs(delta) >= 4;
    int position = column_position(&columns,boundary,column_drag.start+delta);
    if (down) {
      if (column_drag.preview != position || column_drag.moved != moved) desktop_invalidate();
      column_drag.preview = position;
      column_drag.moved = moved;
      return true;
    }
    column_drag.tab = NULL;
    if (moved) {
      column_click.tab = NULL;
      columns.edge[boundary] = position;
      remember_columns(&columns);
    } else if (column_click.tab == files && column_click.boundary == boundary &&
               abs(column_click.x-x) <= COLUMN_GRAB && hal.millis()-column_click.at <= 400) {
      column_click.tab = NULL;
      int desired[SORT_COLUMNS];
      visible_column_widths(desired);
      columns.edge[boundary] = column_position(&columns,boundary,
                                               columns.edge[boundary-1]+desired[boundary-1]);
      remember_columns(&columns);
    } else {
      column_click.tab = files;
      column_click.boundary = boundary;
      column_click.x = x;
      column_click.at = hal.millis();
    }
    return true;
  }
  if (tab_drag.from >= 0) {
    if (!files || window_focus() != WIN_FILES || files->confirmation) {
      files_drag_cancel();
      return true;
    }
    bool moved = tab_drag.moved || abs(x-tab_drag.x) >= 7 || abs(y-tab_drag.y) >= 7;
    int to = moved ? tab_drop(tabs_layout(w),x,y) : -1;
    if (!same_tab_group(tab_drag.from,to)) to=-1;
    if (!down) {
      int from = tab_drag.from;
      files_drag_cancel();
      if (!moved) select_tab(from);
      else if (to >= 0) files_reorder_tab(from,to);
    } else if (tab_drag.to != to || tab_drag.moved != moved) {
      tab_drag.to = to;
      tab_drag.moved = moved;
      desktop_invalidate();
    }
    return true;
  }
  if (!transfer_drag.tab) return false;
  if (!drag_current() || (files->child > 0 && !transfer_drag.paging)) {
    files_drag_cancel();
    return true;
  }
  if (!transfer_drag.active) {
    int start_x = transfer_drag.origin_x, start_y = transfer_drag.origin_y;
    bool moved = abs(x-start_x) >= 7 || abs(y-start_y) >= 7;
    if (!moved && down) return true;
    int index = drag_row(start_x,start_y,w,h);
    if (index < 0 || strcmp(transfer_drag.name,files->entries[index].name) || (!down && moved)) {
      files_drag_cancel();
      return true;
    }
    if (!down) {
      files_drag_cancel();
      files_window_tap(start_x,start_y,w,h);
      return true;
    }
    if (pick_index(&files->picked,transfer_drag.name) < 0) pick_row(index,false);
    if (!files->picked.count) { files_drag_cancel(); return true; }
    files->last_pick = 0;
    transfer_drag.active = true;
  }
  bool stationary = transfer_drag.x == x && transfer_drag.y == y;
  transfer_drag.x = x;
  transfer_drag.y = y;
  transfer_drag.copy = copy;
  if (transfer_drag.paging || (!down && transfer_drag.needs_frame)) {
    if (!down) files_drag_cancel();
    return true;
  }
  char path[PATH_MAX];
  struct ControlRect rect;
  uint64_t mount;
  const char *target = drag_target(x,y,w,h,&rect,path,&mount);
  if (!down) {
    if (stationary && target && (mount != transfer_drag.mount ||
        strcmp(target,transfer_drag.destination))) target = NULL;
    files_drag_cancel();
    if (target) start_batch_at_mount(copy ? BATCH_COPY : BATCH_DROP,files->dir,target,&files->picked,mount,false);
    return true;
  }
  drag_remember_target(target,rect,mount);
  drag_update_edge(w,h,hal.millis());
  desktop_invalidate();
  return true;
}

static void draw_drag(int w,int h) {
  if (!transfer_drag.active || transfer_drag.paging || window_focus() != WIN_FILES) return;
  transfer_drag.needs_frame = false;
  struct ControlRect r = transfer_drag.target;
  if (r.w <= 0) return;
  char path[PATH_MAX];
  uint64_t mount;
  const char *target = drag_target(transfer_drag.x,transfer_drag.y,w,h,&r,path,&mount);
  if (!target || mount != transfer_drag.mount || strcmp(transfer_drag.destination,target)) {
    drag_remember_target(NULL,(struct ControlRect){0},0);
    return;
  }
  rect(r.x+2,r.y+1,r.w-4,2,ACCENT);
  rect(r.x+2,r.y+r.h-3,r.w-4,2,ACCENT);
  const char *action = tr(transfer_drag.copy ? T_clipboard_copy : T_files_drop_move);
  char text[128];
  if (files->picked.count > 1) snprintf(text,sizeof text,"%s  ·  %d",action,files->picked.count);
  else snprintf(text,sizeof text,"%s",action);
  int width = label_button_width(text,112);
  if (width > w-8) width = w-8;
  int x = transfer_drag.x+13;
  if (x > w-width-4) x = w-width-4;
  if (x < 4) x = 4;
  int y = transfer_drag.y+16;
  if (y > h-40) y = h-40;
  if (y < 4) y = 4;
  control_action(x,y,width,transfer_drag.copy ? IC_COPY : IC_FORWARD,text,true);
}

static const char *tab_label(const struct Files *tab) {
  if (tab->view == DEFAULT_APPS || (tab->view == OPEN_WITH && tab->chooser.return_view == DEFAULT_APPS))
    return tr(T_files_default_app);
  if (tab->view == ZIP_CONTENT) return tab->zip->name;
  if (tab->view == SEARCH_RESULTS && tab->recent_results) return tr(T_files_recent);
  if (tab->view == SEARCH_RESULTS && *tab->saved_search_name) return tab->saved_search_name;
  if (tab->view == TRASH || tab->view == TRASH_SEARCH_FORM ||
      (tab->view == PROPERTIES && tab->info_return == TRASH)) return tr(T_files_trash);
  if (!*tab->path_label) return tr(T_files_new_tab);
  if (!strcmp(tab->path_label,"/")) return tr(T_files_root);
  const char *end = strrchr(tab->path_label,'/');
  return end ? end+1 : tab->path_label;
}
static const char *tab_view_name(const struct Files *tab) {
  switch (tab->view) {
  case TRASH: case TRASH_SEARCH_FORM: return "trash";
  case SEARCH_FORM: case SEARCH_RESULTS: case SAVED_SEARCHES: case SAVE_SEARCH_FORM: case TAG_SEARCH:
    return tab->recent_results && tab->view == SEARCH_RESULTS ? "recent" : "search";
  case IMAGE: case TEXT: case PREVIEW_ITEM: case HEX_PREVIEW: case IMAGE_EXPORT: case TABLE_VIEW: return "preview";
  case ZIP_CONTENT: return "archive";
  case PROPERTIES: return "properties";
  case DEFAULT_APPS: return "default_apps";
  default: return "folder";
  }
}
// 只檢查仍開啟的分頁。重排保留瀏覽順序，還原配置時未選取的頁面不列入最近使用。
static int tab_neighbor(const char *selector) {
  if (!tab_count) return -1;
  if (!strcmp(selector,"first")) return 0;
  if (!strcmp(selector,"last")) return tab_count-1;
  if (!strcmp(selector,"previous")) return (active_tab+tab_count-1)%tab_count;
  if (!strcmp(selector,"next")) return (active_tab+1)%tab_count;
  int target=-1;
  if (!strcmp(selector,"recent")) {
    for (int i=0;i<tab_count;++i)
      if (i!=active_tab && tabs[i]->last_visit &&
          (target<0 || tabs[i]->last_visit>tabs[target]->last_visit)) target=i;
  }
  return target;
}

size_t files_focus_relative(const char *selector,char *out,size_t capacity) {
  if (!files || !window_get(WIN_FILES)->open || files->confirmation || files->folder_transfer ||
      files_layout_pending() || files_drag_cursor()!=POINTER_ARROW || capacity<64) return 0;
  int before=active_tab, target=tab_neighbor(selector);
  if (target<0) return 0;
  if (target!=before) select_tab(target);
  int n=snprintf(out,capacity,"v3\t%s\t%d\t1\t%d\t%d\t%s\n",files->tab_id,
                 active_tab+1,before+1,tab_count,selector);
  return n>0 && (size_t)n<capacity ? (size_t)n : 0;
}

// 由同一個桌面事件完成 ID 解析、操作與回覆，避免分頁順序變動時誤用舊位置。
size_t files_tab_by_id(char action,int position,const char *id,char *out,size_t capacity) {
  if (!files || !window_get(WIN_FILES)->open || files->confirmation || files->folder_transfer ||
      files_layout_pending() || files_drag_cursor()!=POINTER_ARROW || capacity<64) return 0;
  int index=0;
  while (index<tab_count && strcmp(tabs[index]->tab_id,id)) ++index;
  if (action=='r') {
    if (position || index!=tab_count || !tab_action_can(FILE_TAB_REOPEN,active_tab)) return 0;
    size_t closed=0;
    while (closed<closed_count && strcmp(closed_locations[closed].tab_id,id)) ++closed;
    if (!reopen_closed_at(closed)) return 0;
    index=active_tab;
  } else if (index==tab_count) return 0;
  else if (action=='m') {
    if (!files_reorder_tab(index,position-1)) return 0;
    index=position-1;
  } else if (position) return 0;
  else if (action=='p' || action=='u') {
    index=set_tab_pinned(index,action=='p');
    if (index<0) return 0;
    int n=snprintf(out,capacity,"v4\t%s\t%d\t%d\t%d\n",tabs[index]->tab_id,
                   index+1,index==active_tab,tabs[index]->tab_pinned);
    return n>0 && (size_t)n<capacity ? (size_t)n : 0;
  }
  else if (action=='L' || action=='R' || action=='F' || action=='E') {
    // 同一個桌面事件內定位、移動並確認，避免分頁清單查詢後又有增減。
    enum FileTabAction move=action=='L' ? FILE_TAB_MOVE_LEFT : action=='R' ? FILE_TAB_MOVE_RIGHT :
                            action=='F' ? FILE_TAB_MOVE_FIRST : FILE_TAB_MOVE_LAST;
    int target=tab_move_target(move,index);
    if (!files_apply_tab_action(move,index)) return 0;
    int n=snprintf(out,capacity,"v2\t%s\t%d\t%d\t%d\t%d\n",tabs[target]->tab_id,
                   target+1,target==active_tab,index+1,tab_count);
    return n>0 && (size_t)n<capacity ? (size_t)n : 0;
  }
  else if (action=='c') {
    // 讓遠端操作可還原，保留最後一頁並避免中斷檔案工作。
    if (tab_count<=1 || tabs[index]->tab_pinned || !can_replace_tabs() || tabs[index]->folder_transfer ||
        !remember_closed_tab(tabs[index])) return 0;
    remove_tab(index);
    index=active_tab;
  } else if (action=='f') select_tab(index);
  else if (action=='d') {
    if (!files_apply_tab_action(FILE_TAB_DUPLICATE,index)) return 0;
    index=active_tab;
  } else return 0;
  int n=snprintf(out,capacity,"v1\t%s\t%d\t%d\n",tabs[index]->tab_id,index+1,index==active_tab);
  return n>0 && (size_t)n<capacity ? (size_t)n : 0;
}

size_t files_closed_tabs_status(char *reply,size_t capacity) {
  size_t count=window_get(WIN_FILES)->open ? closed_count : 0;
  int n=snprintf(reply,capacity,"v1\t%zu\n",count);
  if (n<0 || (size_t)n>=capacity) return 0;
  size_t used=(size_t)n;
  while (count) {
    const struct ClosedFileTab *entry=&closed_locations[--count];
    n=snprintf(reply+used,capacity-used,"%s\t%s\t",entry->tab_id,entry->trash ? "trash" : "folder");
    if (n<0 || (size_t)n>=capacity-used) return 0;
    used+=(size_t)n;
    const char *path=entry->trash ? "" : entry->directory;
    if (2*strlen(path)+1>capacity-used) return 0;
    static const char digits[]="0123456789abcdef";
    for (const unsigned char *p=(const unsigned char *)path;*p;++p) {
      reply[used++]=digits[*p>>4];
      reply[used++]=digits[*p&15];
    }
    reply[used++]='\n';
  }
  return used;
}

size_t files_tabs_status(char *reply,size_t capacity,int version) {
  const struct Window *window=window_get(WIN_FILES);
  bool open=window->open, report_presentation=version>=2;
  int w=window->w-4;
  int n=version>=3 ? snprintf(reply,capacity,"v%d\t%d\t%zu\t%s\t%d\t%d\n",
      version,open,open ? closed_count : 0,presentation_names[preferred_presentation()],
      preferred_sidebar_width(),open && files && tree_pane(w) ? content_left(w) : 0)
      : snprintf(reply,capacity,"v%d\t%d\t%zu\n",version,open,open ? closed_count : 0);
  if (n < 0 || (size_t)n >= capacity) return 0;
  size_t used = (size_t)n;
  if (!open) return used;
  static const char digits[] = "0123456789abcdef";
  for (int i = 0; i < tab_count; ++i) {
    const struct Files *tab = tabs[i];
    n = snprintf(reply+used,capacity-used,"%d\t%s\t%d\t%d\t%s\t%d\t",
                 i == active_tab,tab_view_name(tab),tab->child > 0,tab->show_hidden,
                 file_sort_fields[tab->order.column],tab->order.descending);
    if (n < 0 || (size_t)n >= capacity-used) return 0;
    used += (size_t)n;
    size_t length = strlen(tab->dir);
    const char *view = !report_presentation ? "" : tab->icon_view==FILE_SMALL_ICONS ? "\tsmall-icons" :
                       tab->icon_view==FILE_LARGE_ICONS ? "\ticons" : "\tlist";
    size_t suffix = strlen(view);
    if (length*2+suffix+2 > capacity-used) return 0;
    // 十六進位編碼保留 Linux 非 UTF-8 路徑及分隔字元。
    for (size_t offset = 0; offset < length; ++offset) {
      unsigned byte = (unsigned char)tab->dir[offset];
      reply[used++] = digits[byte>>4];
      reply[used++] = digits[byte&15];
    }
    memcpy(reply+used,view,suffix);
    used += suffix;
    if (version>=4) {
      if (capacity-used<(version>=5 ? 21u : 19u)) return 0;
      reply[used++]='\t';
      memcpy(reply+used,tab->tab_id,16);
      used+=16;
      if (version>=5) {
        reply[used++]='\t';
        reply[used++]=tab->tab_pinned ? '1' : '0';
      }
    }
    reply[used++] = '\n';
    reply[used] = 0;
  }
  return used;
}
static void draw_tabs(int w) {
  struct TabStrip strip = tabs_layout(w);
  int left = content_left(w);
  rect(left,FILES_TAB_STRIP-1,w-left-10,1,LINE);
  if (strip.first) { tab_icon(strip.back,IC_BACK); control_hint(strip.back,T_hint_previous_tab); }
  if (strip.first+strip.shown < tab_count) {
    tab_icon(strip.forward,IC_FORWARD);
    control_hint(strip.forward,T_hint_next_tab);
  }
  for (int i = 0; i < strip.shown; i++) {
    int index = strip.first+i;
    struct ControlRect r = tab_rect(strip,i);
    control_row(r.x,r.y,r.w,r.h,index==active_tab);
    bool pinned=tabs[index]->tab_pinned;
    int end = r.x+r.w-(tab_count>1 || pinned ? 30 : 8);
    if (index != active_tab && tabs[index]->child > 0) {
      linux_activity(r.x+5,r.y+5,ACCENT);
      row_label(r.x+29,r.y,end-r.x-29,r.h,tab_label(tabs[index]),INK,1,false);
    } else {
      row_label(r.x+8,r.y,end-r.x-8,r.h,tab_label(tabs[index]),INK,1,false);
    }
    if (pinned) {
      linux_icon(IC_PIN,r.x+r.w-24,r.y+7,16,ACCENT,0);
      control_hint((struct ControlRect){r.x+r.w-28,r.y,28,r.h},T_files_unpin_tab);
    } else if (tab_count>1) {
      linux_icon(IC_CLOSE,r.x+r.w-24,r.y+7,16,DIM,0);
      control_hint((struct ControlRect){r.x+r.w-28,r.y,28,r.h},T_hint_close_tab);
    }
    if (tab_count>1 && !tab_drag.moved) control_hint((struct ControlRect){r.x,r.y,r.w-28,r.h},T_files_drag_tab);
  }
  struct ControlRect reopen = reopen_tab_button(w);
  if (reopen.w) {
    tab_icon(reopen,IC_RESTORE);
    control_hint(reopen,T_files_reopen_history_hint);
  }
  struct ControlRect transfers = transfers_button(w);
  tab_icon(transfers,IC_COPY);
  if (transfer_rows_count() > transfer_view.count) rounded(transfers.x+26,transfers.y+4,5,5,2,ACCENT);
  control_hint(transfers,T_files_transfers_title);
  struct ControlRect save = file_layout_button(w,true), open = file_layout_button(w,false);
  if (save.w) {
    if (files_layout_pending()) linux_activity(open.x+7,open.y+4,ACCENT);
    else {
      tab_icon(save,IC_BOOKMARK);
      tab_icon(open,IC_OPEN);
      control_hint(save,T_files_layout_save);
      control_hint(open,T_files_layout_open);
    }
  }
  if (tab_count < FILE_TABS) { tab_icon(strip.add,IC_ADD); control_hint(strip.add,T_files_new_tab); }
  if (tab_drag.moved && tab_drag.to >= 0 && tab_drag.to != tab_drag.from) {
    int slot = tab_drag.to-strip.first;
    struct ControlRect r = slot < 0 ? strip.back : slot >= strip.shown ? strip.forward : tab_rect(strip,slot);
    int x = tab_drag.to < tab_drag.from ? r.x : r.x+r.w-3;
    rounded(x,r.y+3,3,r.h-6,1,ACCENT);
  }
}

void files_draw(int w, int h, bool folder_menu) {
  const struct Window *p = window_get(WIN_FILES);
  int x = p->x+2, y = p->y+36;
  linux_viewport(x,y+FILES_TAB_STRIP,x,y+FILES_TAB_STRIP,w,h-FILES_TAB_STRIP);
  files_draw_body(w,h-FILES_TAB_STRIP,folder_menu);
  linux_viewport(x,y,x,y,w,h);
  if (files) {
    draw_tabs(w);
    draw_drag(w,h);
  }
}

void files_window_tap(int x, int y, int w, int h) {
  if (!files) return;
  if (y >= FILES_TAB_STRIP) {
    files_tap(x,y-FILES_TAB_STRIP,w,h-FILES_TAB_STRIP);
    return;
  }
  struct TabStrip strip = tabs_layout(w);
  if (control_contains(file_layout_button(w,true),x,y)) {
    files_layout_action(true);
  } else if (control_contains(file_layout_button(w,false),x,y)) {
    files_layout_action(false);
  } else if (control_contains(reopen_tab_button(w),x,y)) {
    files_apply_tab_action(FILE_TAB_REOPEN,-1);
  } else if (control_contains(transfers_button(w),x,y)) {
    window_open(WIN_FILE_TRANSFERS);
  } else if (control_contains(strip.add,x,y) && tab_count < FILE_TABS) {
    new_tab(*files->dir ? files->dir : ".");
  } else if (strip.first && control_contains(strip.back,x,y)) {
    select_tab(strip.first-1);
  } else if (strip.first+strip.shown < tab_count && control_contains(strip.forward,x,y)) {
    select_tab(strip.first+strip.shown);
  } else {
    for (int i = 0; i < strip.shown; i++) {
      struct ControlRect r = tab_rect(strip,i);
      if (!control_contains(r,x,y)) continue;
      int index = strip.first+i;
      if (tabs[index]->tab_pinned && x >= r.x+r.w-28) set_tab_pinned(index,false);
      else if (tab_count>1 && x >= r.x+r.w-28) close_tab(index);
      else select_tab(index);
      return;
    }
  }
}

bool files_tab_key(unsigned key, bool down, bool reverse) {
  if (reverse && key == KEY_P) {
    if (down) files_apply_tab_action(FILE_TAB_PIN,-1);
    return true;
  }
  if (reverse && key == KEY_0) {
    if (down && files) {
      int index=tab_neighbor("recent");
      if (index>=0) select_tab(index);
    }
    return true;
  }
  if (reverse && key >= KEY_1 && key <= KEY_9) {
    int index = key == KEY_9 ? tab_count-1 : (int)(key - KEY_1);
    if (down && files && index < tab_count) select_tab(index);
    return true;
  }
  if (key == KEY_PAGEUP || key == KEY_PAGEDOWN) {
    if (down && files && tab_count > 1) {
      int next = active_tab + (key == KEY_PAGEUP ? -1 : 1);
      if (reverse) files_reorder_tab(active_tab,next);
      else select_tab((next+tab_count)%tab_count);
    }
    return true;
  }
  if (key != KEY_T && key != KEY_W && key != KEY_TAB) return false;
  if (!files || !down) return true;
  if (key == KEY_T) {
    if (reverse) files_apply_tab_action(FILE_TAB_REOPEN,-1);
    else new_tab(*files->dir ? files->dir : ".");
  }
  if (key == KEY_W) close_tab(active_tab);
  if (key == KEY_TAB) select_tab(tab_neighbor(reverse ? "previous" : "next"));
  return true;
}

static struct Files **reader_slot(unsigned id) {
  return &readers[id == WIN_PDF_READER ? 0 : 1];
}

void files_reader_close(unsigned id) {
  struct Files **slot = reader_slot(id);
  if (!*slot) return;
  struct Files *saved = files;
  files = *slot;
  *slot = NULL;
  dispose_tab();
  files = saved;
}

/* 待預設程式解析完成，再將已解碼的畫面移交獨立視窗。 */
static bool reader_adopt(void) {
  if (!files->preview_path || files != tabs[active_tab] || window_focus() != WIN_FILES) return false;
  unsigned id = files->image.pdf.count ? WIN_PDF_READER : WIN_IMAGE_VIEWER;
  if (id == WIN_IMAGE_VIEWER && !has_suffix(files->preview_path,".svg")) return false;
  struct Files *tab = new_file_tab();
  if (!tab) return false;
  tab->stream = tab->selection = -1;
  tab->view = IMAGE;
  tab->preview_path = files->preview_path;
  files->preview_path = NULL;
  snprintf(tab->preview_label,sizeof tab->preview_label,"%s",files->preview_label);
  tab->image = files->image;
  files->image = (struct ImagePreview){0};
  if (preview_view()) files->view = files->search_preview ? SEARCH_RESULTS : BROWSER;
  files_reader_close(id);
  *reader_slot(id) = tab;
  window_open(id);
  notify(0);
  return true;
}

static bool reader_load(unsigned id,const char *path) {
  struct Files *tab = new_file_tab();
  if (!tab) return false;
  tab->stream = -1;
  tab->selection = -1;
  tab->preview_w = IMAGE_W;
  tab->preview_h = IMAGE_H;
  struct Files *saved = files;
  files = tab;
  const char *name = strrchr(path,'/');
  bool ok = start_preview(path,name ? name+1 : path,'f',true);
  if (!ok) dispose_tab();
  files = saved;
  if (!ok) return false;
  files_reader_close(id);
  *reader_slot(id) = tab;
  window_open(id);
  desktop_invalidate();
  return true;
}

static void reader_chosen(const char *path,void *context) {
  if (path && *path) reader_load((unsigned)(uintptr_t)context,path);
}

static const struct ControlRect reader_folder = {12,8,40,36};

static struct ControlRect reader_zoom_box(int w,int step) {
  return (struct ControlRect){w-12-40-(step < 0 ? 116 : step ? 0 : 72),8,step ? 40 : 68,36};
}

static struct ControlRect pdf_zoom_button(int w,int step) {
  int middle = w >= 320 ? 136 : w-170;
  return (struct ControlRect){step > 0 ? w-52 : w-56-middle-(step < 0 ? 44 : 0),8,step ? 40 : middle,36};
}

/* 檔名至少留 100 像素，窄視窗仍可從比例選單選擇符合模式。 */
static struct ControlRect pdf_fit_button(int w,int mode) {
  int left = pdf_zoom_button(w,-1).x-216;
  if (left < 172) return (struct ControlRect){0};
  return (struct ControlRect){left+108*mode,8,104,36};
}

static struct ControlRect pdf_zoom_item(int w,int h,int index) {
  int cell = w >= 320 ? 144 : (w-32)/2;
  int line = (h-72)/8;
  if (line > 40) line = 40;
  if (line < 1) line = 1;
  return (struct ControlRect){w-16-2*cell+(index%2)*cell,56+(index/2)*line,cell-4,line-3};
}

static const char *pdf_scale_label(int index,char value[16]) {
  if (index < PDF_FIXED) return tr(index == PDF_FIT_WIDTH ? T_pdf_fit_width : T_pdf_fit_page);
  snprintf(value,16,"%d%%",pdf_scales[index]);
  return value;
}

static void draw_pdf_zoom(const struct Files *tab,int w,int h) {
  struct ControlRect first = pdf_zoom_item(w,h,0), last = pdf_zoom_item(w,h,PDF_SCALE_COUNT-1);
  control_card(first.x-6,first.y-6,last.x+last.w-first.x+12,last.y+last.h-first.y+12);
  for (int i=0;i<PDF_SCALE_COUNT;++i) {
    struct ControlRect r = pdf_zoom_item(w,h,i);
    bool selected = i == tab->reader_zoom;
    if (selected || i == tab->zoom_cursor)
      control_face(r.x,r.y,r.w,r.h,selected);
    char value[16];
    control_fit_caption(r,pdf_scale_label(i,value),selected ? PAPER : INK,15,true);
  }
}

static void pdf_set_mode(struct Files *tab,int mode) {
  tab->zoom_menu = false;
  tab->reader_zoom = mode;
  tab->pan_x = 0;
  tab->pan_y = mode == PDF_FIT_PAGE ? 0 : -5000;
  desktop_invalidate();
}

static void pdf_zoom_key(struct Files *tab,unsigned key) {
  int next = tab->zoom_cursor;
  switch (key) {
  case KEY_ESCAPE: tab->zoom_menu = false; break;
  case KEY_ENTER: case KEY_KP_ENTER: pdf_set_mode(tab,next); return;
  case KEY_LEFT: --next; break;
  case KEY_RIGHT: ++next; break;
  case KEY_UP: next-=2; break;
  case KEY_DOWN: next+=2; break;
  default: return;
  }
  if (next >= 0 && next < PDF_SCALE_COUNT) tab->zoom_cursor = next;
  desktop_invalidate();
}

static void reader_zoom_change(struct Files *tab,int step) {
  if (tab->image.pdf.count) {
    if (!step) { pdf_set_mode(tab,PDF_FIT_PAGE); return; }
    int dw,dh;
    reader_dimensions(tab,&dw,&dh);
    for (int i=step > 0 ? PDF_FIXED : PDF_SCALE_COUNT-1;i>=PDF_FIXED && i<PDF_SCALE_COUNT;i+=step) {
      int delta = (int)tab->image.width*pdf_scales[i]-dw*100;
      if (delta*step > 50) {
        tab->reader_zoom = i;
        desktop_invalidate();
        break;
      }
    }
    return;
  }
  int next = step ? tab->reader_zoom+step : 0;
  if (next < 0 || next >= (int)(sizeof reader_scales/sizeof *reader_scales)) return;
  tab->reader_zoom = next;
  if (!next) tab->pan_x = tab->pan_y = 0;
  desktop_invalidate();
}

static int reader_pan_axis(int span,int scaled,int pan,int delta) {
  if (scaled <= span) return 0;
  int64_t result = pan + (int64_t)delta*10000/(scaled-span);
  return result < -5000 ? -5000 : result > 5000 ? 5000 : result;
}

static void reader_pan(struct Files *tab,int dx,int dy) {
  int dw, dh;
  reader_dimensions(tab,&dw,&dh);
  tab->pan_x = reader_pan_axis(tab->preview_w,dw,tab->pan_x,dx);
  tab->pan_y = reader_pan_axis(tab->preview_h,dh,tab->pan_y,dy);
  desktop_invalidate();
}

static bool reader_ready(const struct Files *tab) {
  return tab && tab->child <= 0 && tab->view == IMAGE && tab->image.pixels && !tab->image.font.count;
}

/* 僅重新排列已解碼的像素。先解除繪圖層參照，避免仍取樣到舊畫面。 */
static void reader_transform(struct Files *tab,enum Icon action) {
  struct ImagePreview *image=&tab->image;
  unsigned w=image->width,h=image->height;
  if (!w || !h || image->pdf.count || image->font.count) return;
  if (action == IC_MIRROR) {
    linux_image_detach(image->pixels);
    for (unsigned y=0;y<h;y++) {
      uint32_t *row=image->pixels+y*w;
      for (unsigned x=0;x<w/2;x++) {
        uint32_t tmp=row[x];
        row[x]=row[w-1-x];
        row[w-1-x]=tmp;
      }
    }
    tab->pan_x=-tab->pan_x;
  } else {
    uint32_t *out=malloc((size_t)w*h*sizeof *out);
    if (!out) { tab->turn_failed=true; desktop_invalidate(); return; }
    bool right=action==IC_TURN_RIGHT;
    for (unsigned y=0;y<h;y++) for (unsigned x=0;x<w;x++)
      out[right ? x*h+h-1-y : (w-1-x)*h+y]=image->pixels[y*w+x];
    linux_image_detach(image->pixels);
    free(image->pixels);
    image->pixels=out;
    image->width=h;
    image->height=w;
    int old_x=tab->pan_x;
    tab->pan_x=right ? -tab->pan_y : tab->pan_y;
    tab->pan_y=right ? old_x : -old_x;
  }
  tab->turn_failed=false;
  desktop_invalidate();
}

static void reader_step(unsigned id,int step);

/* 一次輸入最多移到頁緣或翻一頁，避免越過頁尾尚未閱讀的文字。 */
static void pdf_scroll(struct Files *tab,int delta) {
  int dw,dh;
  if (!delta || tab->preview_h<=0 || tab->preview_w<=0) return;
  reader_dimensions(tab,&dw,&dh);
  int extra=dh-tab->preview_h;
  int offset=-reader_axis(tab->preview_h,dh,tab->pan_y);
  if (extra>0 && (delta<0 ? offset>0 : offset<extra)) {
    if (delta<=-offset) tab->pan_y=-5000;
    else if (delta>=extra-offset) tab->pan_y=5000;
    else tab->pan_y=reader_pan_axis(tab->preview_h,dh,tab->pan_y,delta);
    desktop_invalidate();
    return;
  }
  reader_step(WIN_PDF_READER,delta<0 ? -1 : 1);
  if (delta<0 && tab->view==PREVIEW_ITEM && tab->reader_zoom) tab->pan_y=5000;
}

void files_reader_scroll(unsigned id,int lines,bool zoom) {
  struct Files *tab = *reader_slot(id);
  if (!reader_ready(tab) || tab->zoom_menu || tab->page_edit || !lines) return;
  if (zoom) reader_zoom_change(tab,lines < 0 ? 1 : -1);
  else {
    int delta=(lines < -50 ? -50 : lines > 50 ? 50 : lines)*32;
    if (id==WIN_PDF_READER && tab->image.pdf.count) pdf_scroll(tab,delta);
    else if (tab->reader_zoom) reader_pan(tab,0,delta);
  }
}

void files_reader_draw(unsigned id,int w,int h) {
  struct Files *tab = *reader_slot(id);
  control_icon_action(reader_folder,IC_FOLDER,T_media_open_file,false);
  bool pdf = id == WIN_PDF_READER;
  bool zoom = reader_ready(tab) && w >= 238;
  if (tab) {
    tab->preview_w = w-2*PREVIEW_EDGE;
    tab->preview_h = h-PREVIEW_TOP-PREVIEW_FOOT-12;
  }
  bool show_fit = pdf && zoom && pdf_fit_button(w,PDF_FIT_PAGE).w;
  if (show_fit) {
    for (int i=0;i<PDF_FIXED;i++) {
      struct ControlRect r = pdf_fit_button(w,i);
      bool active = tab->reader_zoom == i;
      unsigned hint = i == PDF_FIT_PAGE ? T_pdf_fit_page : T_pdf_fit_width;
      control_face(r.x,r.y,r.w,r.h,active);
      control_fit_caption(r,tr(hint),active ? PAPER : INK,15,true);
      control_hint(r,hint);
    }
  }
  if (zoom) {
    for (int step=-1; step<=1; ++step) {
      struct ControlRect box = pdf ? pdf_zoom_button(w,step) : reader_zoom_box(w,step);
      char value[16];
      const char *caption = value;
      if (show_fit && tab->reader_zoom < PDF_FIXED && tab->image.width) {
        int dw,dh;
        reader_dimensions(tab,&dw,&dh);
        int percent = ((int64_t)dw*100+tab->image.width/2)/tab->image.width;
        if (percent) snprintf(value,sizeof value,"%d%%",percent);
        else strcpy(value,"<1%");
      } else if (pdf) caption = pdf_scale_label(tab->reader_zoom,value);
      else snprintf(value,sizeof value,"%d%%",reader_scales[tab->reader_zoom]);
      control_face(box.x,box.y,box.w,box.h,false);
      if (pdf && !step) {
        linux_icon(IC_DOWN,box.x+box.w-19,box.y+11,14,DIM,0);
        box.w-=20;
      }
      control_fit_caption(box,step < 0 ? "−" : step ? "+" : caption,INK,15,true);
      control_hint(box,step < 0 ? T_reader_zoom_out : step ? T_reader_zoom_in : pdf ? T_pdf_zoom_mode : T_reader_fit);
    }
  }
  int label_w = zoom ? (pdf ? pdf_zoom_button(w,-1).x-72 : w-240) : w-80;
  if (show_fit) label_w = pdf_fit_button(w,PDF_FIT_PAGE).x-72;
  if (label_w > 0) row_label(64,8,label_w,36,tab ? tab->preview_label : tr(T_media_open_file),INK,1,false);
  if (!tab) return;
  if ((tab->child > 0 && tab->request != IMAGE_NEIGHBOR) || tab->view != IMAGE || !tab->image.pixels) {
    unsigned message = tab->child > 0 ? T_monitor_loading : tab->notice ? tab->notice : T_files_io;
    row_label(20,64,w-40,36,tr(message),DIM,1,false);
    return;
  }
  struct Files *saved = files;
  files = tab;
  draw_image(w,h);
  if (tab->zoom_menu) draw_pdf_zoom(tab,w,h);
  else if (tab->page_edit) draw_page_pad(w,h);
  else if ((pdf || tab->reader_zoom) && tab->preview_w > 0 && tab->preview_h > 0)
    control_hint(((struct ControlRect){PREVIEW_EDGE,PREVIEW_TOP+PREVIEW_EDGE/3,tab->preview_w,tab->preview_h}),
                 pdf ? T_pdf_scroll_hint : T_reader_pan);
  files = saved;
}

static void reader_step(unsigned id,int step) {
  struct Files *saved = files;
  files = *reader_slot(id);
  if (files && id == WIN_IMAGE_VIEWER) {
    if (files->child <= 0 && files->preview_path)
      start(IMAGE_NEIGHBOR,step < 0 ? "image-previous" : "image-next",files->preview_path,NULL);
  } else if (files) step_preview_page(step);
  files = saved;
}

static void reader_page_key(struct Files *tab,unsigned key) {
  if (key == KEY_G || key == KEY_ESCAPE) {
    tab->page_edit = key == KEY_G;
    tab->page_target = 0;
  } else if (key == KEY_BACKSPACE) tab->page_target /= 10;
  else if (key == KEY_HOME || key == KEY_END || key == KEY_ENTER || key == KEY_KP_ENTER) {
    uint64_t page = key == KEY_HOME ? 1 : key == KEY_END ? tab->image.pdf.count : tab->page_target;
    if (!page || page > tab->image.pdf.count) return;
    tab->page_edit = false;
    tab->page_target = 0;
    struct Files *saved = files;
    files = tab;
    load_preview_page((unsigned)page);
    files = saved;
  } else {
    char digit = key >= KEY_1 && key <= KEY_0 ? "1234567890"[key-KEY_1] : keypad_character(key);
    if (digit < '0' || digit > '9' || tab->page_target > tab->image.pdf.count) return;
    tab->page_target = tab->page_target*10+(unsigned)(digit-'0');
  }
  desktop_invalidate();
}

void files_reader_tap(unsigned id,int x,int y,int h) {
  struct Files *tab = *reader_slot(id);
  if (reader_ready(tab)) {
    int w = tab->preview_w+2*PREVIEW_EDGE;
    if (id==WIN_IMAGE_VIEWER && w>=164 && h>=PREVIEW_TOP+PREVIEW_FOOT)
      for (int i=0;i<READER_ACTIONS;i++) if (control_contains(reader_action_box(w,h,i),x,y)) {
        reader_transform(tab,reader_actions[i].icon);
        return;
      }
    if (tab->zoom_menu) {
      tab->zoom_menu = false;
      for (int i=0;i<PDF_SCALE_COUNT;++i) if (control_contains(pdf_zoom_item(w,h,i),x,y)) {
        pdf_set_mode(tab,i);
        return;
      }
      desktop_invalidate();
      return;
    }
    if (tab->page_edit) {
      struct ControlRect pad = page_pad(w,h);
      if (!control_contains(pad,x,y)) reader_page_key(tab,KEY_ESCAPE);
      else for (int i=0;i<13;++i) if (control_contains(page_pad_key(pad,i),x,y)) {
        reader_page_key(tab,page_keys[i]);
        break;
      }
      return;
    }
    if (id == WIN_PDF_READER && tab->image.pdf.count && w >= 200 && control_contains(reader_page_box(w,h),x,y)) {
      reader_page_key(tab,KEY_G);
      return;
    }
    if (id == WIN_PDF_READER) for (int i=0;i<PDF_FIXED;i++) {
      struct ControlRect r = pdf_fit_button(w,i);
      if (r.w && control_contains(r,x,y)) {
        pdf_set_mode(tab,i);
        return;
      }
    }
    if (w >= 238) for (int step=-1; step<=1; ++step) {
      bool pdf = id == WIN_PDF_READER;
      if (!control_contains(pdf ? pdf_zoom_button(w,step) : reader_zoom_box(w,step),x,y)) continue;
      if (pdf && !step) {
        tab->zoom_menu = true;
        tab->zoom_cursor = tab->reader_zoom;
        desktop_invalidate();
        return;
      }
      reader_zoom_change(tab,step);
      return;
    }
    struct ControlRect area = {PREVIEW_EDGE,PREVIEW_TOP+PREVIEW_EDGE/3,tab->preview_w,tab->preview_h};
    if (tab->reader_zoom && control_contains(area,x,y)) {
      reader_pan(tab,x-area.x-area.w/2,y-area.y-area.h/2);
      return;
    }
  }
  if (control_contains(reader_folder,x,y))
    file_picker_open(id,workspace.home ? workspace.home : ".",
                     id == WIN_PDF_READER ? "pdf" : "svg,png,jpg,jpeg,bmp,gif,webp",
                     reader_chosen,(void *)(uintptr_t)id);
  else if (id == WIN_PDF_READER || (reader_ready(tab) &&
           reader_action_box(tab->preview_w+2*PREVIEW_EDGE,h,0).x-8 >= 110)) {
    for (int step = -1; step <= 1; step += 2)
      if (control_contains(preview_page_button(h,step),x,y)) reader_step(id,step);
  }
}

bool files_reader_key(unsigned id,unsigned key,bool down,bool shift) {
  struct Files *tab = *reader_slot(id);
  if (reader_ready(tab)) {
    if (id==WIN_IMAGE_VIEWER)
      for (int i=0;i<READER_ACTIONS;i++) if (key==reader_actions[i].key) {
        if (down) reader_transform(tab,reader_actions[i].icon);
        return true;
      }
    if (tab->zoom_menu) {
      if (down) pdf_zoom_key(tab,key);
      return true;
    }
    if (id == WIN_PDF_READER && tab->image.pdf.count &&
        (tab->page_edit || key == KEY_G || key == KEY_HOME || key == KEY_END)) {
      if (down) reader_page_key(tab,key);
      return true;
    }
    if (id==WIN_PDF_READER && tab->image.pdf.count && key==KEY_W) {
      if (down) pdf_set_mode(tab,PDF_FIT_WIDTH);
      return true;
    }
    if (id==WIN_PDF_READER && tab->image.pdf.count && key==KEY_SPACE) {
      int distance=tab->preview_h-tab->preview_h/10;
      if (down) pdf_scroll(tab,shift ? -distance : distance);
      return true;
    }
    if (key == KEY_EQUAL || key == KEY_KP_PLUS || key == KEY_MINUS || key == KEY_KP_MINUS || key == KEY_0 || key == KEY_KP_0) {
      if (down) reader_zoom_change(tab,key == KEY_EQUAL || key == KEY_KP_PLUS ? 1 :
                                       key == KEY_MINUS || key == KEY_KP_MINUS ? -1 : 0);
      return true;
    }
    if (tab->reader_zoom && (key == KEY_UP || key == KEY_DOWN || key == KEY_LEFT || key == KEY_RIGHT)) {
      if (down) reader_pan(tab,key == KEY_LEFT ? -64 : key == KEY_RIGHT ? 64 : 0,
                               key == KEY_UP ? -64 : key == KEY_DOWN ? 64 : 0);
      return true;
    }
  }
  switch (key) {
  case KEY_ENTER: case KEY_KP_ENTER:
    if (down) files_reader_tap(id,24,20,0);
    return true;
  case KEY_LEFT: case KEY_PAGEUP: case KEY_RIGHT: case KEY_PAGEDOWN:
    if (down) reader_step(id,key == KEY_LEFT || key == KEY_PAGEUP ? -1 : 1);
    return true;
  default: return false;
  }
}

const char *files_share_source(unsigned id) {
  if (id!=WIN_PDF_READER && id!=WIN_IMAGE_VIEWER) return NULL;
  struct Files *view=*reader_slot(id);
  return view && view->child<=0 ? view->preview_path : NULL;
}
