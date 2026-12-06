#define _GNU_SOURCE
#include "files-view.h"
#include "app-review.h"
#include "desktop-open.h"
#include "media-view.h"
#include "text-editor.h"
#include "clipboard.h"
#include "terminal.h"
#include "collection.h"
#include "file-info.h"
#include "file-picker.h"
#include "file-wire.h"
#include "git-view.h"
#include "input-text.h"
#include "keyboard.h"
#include "monitor-view.h"
#include "strings.h"
#include "surface.h"
#include "tab-strip.h"
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/netlink.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

enum { PAGE = 24, ROW = 32, TOP = 76, DIRECTORY_TOP = 106, OUTPUT_BYTES = 64 * 1024, NAME = 256 };
enum { PREVIEW_TOP = 52, PREVIEW_EDGE = 18, PREVIEW_FOOT = 56, IMAGE_W = 1600, IMAGE_H = 1200 };
enum { HEX_BYTES = 256, HEX_ROW = 22, HEX_TOP = 112 };
enum Request { LIST, TAG_READ, TAG_CHANGE, MOUNT_LOCATION, MOUNT_VOLUME, UNMOUNT_VOLUME, FOLDERS, PREVIEW, PREVIEW_MATCH, OPEN_ITEM, OPEN_HANDLERS, SAVE_DEFAULT_APP, ADJACENT_PAGE, CHANGE, CREATE_FILE, PASTE_IMAGE, COPY_ITEM, MOVE_ITEM, TRASH_LIST,
               TRASH_LIST_FOR_EMPTY, TRASH_ITEM, TRASH_EMPTY, RESTORE_ITEM, SEARCH_FILES, INFO_ITEM, INFO_MODE_CHANGE, INFO_USAGE, INFO_CHECKSUM, INFO_COMPARE, INFO_TEXT_DIFF, ZIP_LIST, ZIP_PACK, ZIP_UNPACK, ZIP_MEMBER,
               FAVORITES, RECENT_TOUCH, RECENT_CLEAR, SAVED_SEARCH_LIST, SAVED_SEARCH_ADD, SAVED_SEARCH_REMOVE,
               SELECT_NAMES, BATCH_COPY, BATCH_MOVE, BATCH_TRASH, BATCH_RESTORE, BATCH_DROP, BATCH_DUPLICATE, BATCH_SYMLINK,
               RENAME_PLAN, BATCH_RENAME, RENAME_UNDO_STATUS, RENAME_UNDO, HEX_PAGE };
static bool batch_creates_sibling(enum Request request) {
  return request == BATCH_DUPLICATE || request == BATCH_SYMLINK;
}
static bool transfer_request(enum Request request) {
  return request == COPY_ITEM || request == MOVE_ITEM || request == BATCH_COPY ||
         request == BATCH_MOVE || request == BATCH_DROP || request == BATCH_DUPLICATE ||
         request == ZIP_PACK || request == ZIP_MEMBER;
}
static bool batch_request(enum Request request) {
  return request == BATCH_COPY || request == BATCH_MOVE || request == BATCH_TRASH ||
         request == BATCH_RESTORE || request == BATCH_DROP || batch_creates_sibling(request) || request == BATCH_RENAME;
}
enum View { BROWSER, TEXT, IMAGE, PREVIEW_ITEM, OPEN_WITH, NEW_FOLDER, NEW_FILE, RENAME, LOCATION_FORM, TRASH, SEARCH_FORM, SEARCH_RESULTS, SAVED_SEARCHES, SAVE_SEARCH_FORM,
            PROPERTIES, ZIP_CONTENT, RENAME_FORM, RENAME_RESULTS, HEX_PREVIEW, TAG_EDITOR, TAG_SEARCH, PATH_LEVELS };
enum FileConfirmation { CONFIRM_NONE, CONFIRM_TRASH, CONFIRM_UNMOUNT, CONFIRM_MOUNT, CONFIRM_RENAME_UNDO };
enum SearchAction { SEARCH_STAY, SEARCH_BACK, SEARCH_EDIT, SEARCH_EDIT_CONTENT, SEARCH_OPEN, SEARCH_OPEN_WITH, SEARCH_PEEK, SEARCH_LOCATE, SEARCH_INFO };
enum ScrollTarget { SCROLL_NONE, SCROLL_FILES, SCROLL_TREE };
enum { DROP_SCROLL_EDGE = ROW/3, DROP_SCROLL_DELAY_MS = 280, DROP_SCROLL_STEP_MS = 100 };
enum SortColumn { SORT_NAME, SORT_SIZE, SORT_MODIFIED, SORT_COLUMNS };
enum NavigationButton { NAV_BACK, NAV_FORWARD, NAV_PARENT, NAV_BUTTONS };
enum ListFormat { LIST_LEGACY, LIST_DETAILS, LIST_BADGES, LIST_TRASH };
enum ListingAPI { LISTING_UNCHECKED, LISTING_LEGACY, LISTING_SORTED, LISTING_VISIBILITY, LISTING_TAGS };
enum { TAG_COUNT = 7 };
static const struct { const char *key; unsigned title; uint32_t color; } tag_colors[TAG_COUNT] = {
  {"red",T_files_tag_red,0xe44554}, {"orange",T_files_tag_orange,0xe68218},
  {"yellow",T_files_tag_yellow,0xd7a611}, {"green",T_files_tag_green,0x39a269},
  {"blue",T_files_tag_blue,0x2b81de}, {"purple",T_files_tag_purple,0x8e66cb},
  {"gray",T_files_tag_gray,0x767e8c}
};
enum TrashAPI { TRASH_UNCHECKED, TRASH_SINGLE, TRASH_MULTIPLE };
enum { TREE_LIMIT = 512, FILE_TABS = 8, FAVORITES_LIMIT = 32, HISTORY_LIMIT = 32 };
enum { VOLUME_LIMIT = 128 };
enum { SELECTION_LIMIT = 1024 };
struct FileOrder { enum SortColumn column; bool descending; };
struct ListingOptions { struct FileOrder order; enum ListingAPI api; bool show_hidden; };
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
struct Favorite { char *path, *label; };
enum { SAVED_SEARCH_LIMIT = 32, SAVED_SEARCH_NAME = 97, SAVED_SEARCH_SCOPE = 260 };
struct SavedSearch {
  char name[SAVED_SEARCH_NAME], scope[SAVED_SEARCH_SCOPE];
  bool content;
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
enum RenameMode { RENAME_PREFIX, RENAME_SUFFIX, RENAME_REPLACE, RENAME_MODES };
struct RenameRow { char *old, *new; char state; };
struct RenameDraft {
  char input[2][PATH_MAX], token[65];
  struct RenameRow *rows;
  int count, expected, changes, blocked, top, visible, focus;
  enum RenameMode mode;
  bool ready, accept_focused;
};
enum FileHandler { HANDLER_PREVIEW, HANDLER_TEXT, HANDLER_DOCUMENT, HANDLER_MEDIA, HANDLER_SYSTEM, FILE_HANDLERS };
static const struct { char code; const char *id; unsigned title; enum Icon icon; } file_handlers[FILE_HANDLERS] = {
  [HANDLER_PREVIEW] = {'p',"preview",T_files_open_with_preview,IC_VISIBILITY},
  [HANDLER_TEXT] = {'t',"text-editor",T_text_title,IC_NEW},
  [HANDLER_DOCUMENT] = {'d',"document-editor",T_files_open_with_document,IC_FILE},
  [HANDLER_MEDIA] = {'m',"media-player",T_media_title,IC_PLAY},
  [HANDLER_SYSTEM] = {'s',"system",T_files_default_app_system,IC_SETTINGS},
};
struct FileChooser {
  char *path;
  enum View return_view;
  enum FileHandler choices[FILE_HANDLERS];
  enum FileHandler current, pending;
  char extension[NAME*3];
  bool setting_default;
  int count, focus;
};
struct FileTransferProgress {
  uint64_t done, total, copied, size;
  bool stopping;
};
struct Files {
  struct Files *closed_next;
  pid_t child;
  int stream;
  char dir[PATH_MAX], path_label[PATH_MAX * 3], input[PATH_MAX], selected_path[PATH_MAX];
  char search_query[PATH_MAX], search_folder[NAME * 3];
  char saved_search_name[SAVED_SEARCH_NAME];
  char preview_label[NAME * 3];
  char output[OUTPUT_BYTES];
  struct Entry entries[PAGE];
  struct Found *matches;
  struct SavedSearchList *saved_searches;
  struct FileInfo *info;
  struct ZipView *zip;
  struct RenameDraft *rename_draft;
  struct FileChooser chooser;
  struct Picked picked, pending_picks;
  struct FileTransferProgress progress;
  char *batch_source, *batch_target;
  char anchor[NAME];
  int expected_picks, batch_count, batch_done, batch_failed, rename_skipped;
  unsigned batch_error;
  bool batch_report, batch_selection, batch_on_mount, refresh_listing, disposed;
  char undo_rename_id[33];
  unsigned undo_rename_count;
  bool undo_rename_report;
  struct ImagePreview image;
  struct HexPreview hex;
  size_t bytes, start, total;
  size_t list_offset, search_return_top;
  uint64_t last_pick, transfer_revision, trash_revision, recent_revision, trash_removed, trash_errors, editor_session;
  int count, selection, top, visible, text_scroll, text_end, preview_w, preview_h;
  unsigned notice, list_notice, preview_line;
  char tag_token[48];
  enum View tag_return;
  uint8_t tag_mask;
  int tag_focus;
  bool finished, truncated, request_cancelled, home_request, mount_scan;
  bool search_stopped, search_done, search_limited, search_partial, search_edit_results, search_preview;
  bool search_content_choice, search_content_results, recent_results;
  bool tag_search_results, search_timed_out;
  bool search_show_hidden, saved_search_wait;
  bool search_from_trash, tree_refresh, show_hidden;
  bool trash_empty_supported, trash_multiple_request, picked_from_trash, confirm_accept, trash_report;
  uint64_t unmount_id;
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
  struct FileOrder order;
  struct ListingOptions list_options;
  struct DirectoryVisit history[HISTORY_LIMIT];
  int history_count, history_index, history_target;
  struct PathLevels levels;
};
static struct Files *files, *tabs[FILE_TABS], *closed_tabs;
static int tab_count, active_tab, tab_start;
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
bool files_image_visible(void) { return files && files->view == IMAGE; }

static bool preview_view(void) {
  return files->view == IMAGE || files->view == TEXT || files->view == PREVIEW_ITEM || files->view == HEX_PREVIEW;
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

static void end_stream(void) {
  if (files->stream >= 0) close(files->stream);
  files->stream = -1;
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
static void clear_image(void) {
  free(files->image.pixels);
  files->image = (struct ImagePreview){0};
}

static void clear_preview(void) {
  clear_image();
  files->hex = (struct HexPreview){0};
  free(files->text);
  files->text = NULL;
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
  files->progress = (struct FileTransferProgress){0};
  if (!transfer_request(request) || send(files->stream,"p",1,MSG_NOSIGNAL) != 1)
    shutdown(files->stream, SHUT_WR);
  if (fcntl(files->stream, F_SETFL, O_NONBLOCK) != 0) {
    end_stream();
    files->request_cancelled = true;
    notify(T_files_io);
    return false;
  }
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
  return begin_request(request);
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

static struct ListingOptions listing_options(struct FileOrder order) {
  enum ListingAPI api = workspace.listing_api == LISTING_UNCHECKED ? LISTING_TAGS : workspace.listing_api;
  return (struct ListingOptions){order,api,files->show_hidden};
}

static bool start_ordered(enum Request request, const char *op, const char *first, const char *second,
                          const char *anchor, struct ListingOptions view) {
  if (view.api == LISTING_LEGACY && request != SELECT_NAMES) return start(request,op,first,second);
  static const char *const fields[] = {"name","size","modified"};
  char option[24];
  snprintf(option,sizeof option,"%s:%s",fields[view.order.column],view.order.descending ? "desc" : "asc");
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

static void select_names(const char *anchor, const char *target) {
  bool started = files->view == TRASH ? start(SELECT_NAMES,"trash-select",anchor,target) :
                 start_ordered(SELECT_NAMES,"select-entries",files->dir,anchor,target,listing_options(files->order));
  if (!started) return;
  free_picks(&files->pending_picks);
  files->expected_picks = -1;
  files->last_pick = 0;
  files->batch_report = false;
}

static void list_with_options(const char *dir, size_t start_at, struct ListingOptions view) {
  bool probe = workspace.listing_api == LISTING_UNCHECKED && view.api != LISTING_LEGACY;
  char *pending = probe ? strdup(dir) : NULL;
  if (probe && !pending) { notify(T_files_io); return; }
  char position[24];
  snprintf(position, sizeof position, "%zu", start_at);
  if (start_ordered(LIST,"list",dir,position,NULL,view)) {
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

static void list(const char *dir, size_t start_at) {
  list_ordered(dir,start_at,files->order);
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

static void load_trash(size_t start_at, bool confirm_empty) {
  char position[24];
  snprintf(position, sizeof position, "%zu", start_at);
  bool multiple = workspace.trash_api != TRASH_SINGLE;
  if (start(confirm_empty ? TRASH_LIST_FOR_EMPTY : TRASH_LIST,
            multiple ? "trash-list-v2" : "trash-list",position,NULL)) {
    files->trash_revision = workspace.trash_revision;
    files->trash_multiple_request = multiple;
    files->list_offset = start_at;
    files->trash_report = false;
    files->list_notice = 0;
    if (!start_at) scroll_bar_show(&files->main_scroll,hal.millis());
    if (files->view != TRASH) {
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
    if (reader->stream >= 0) close(reader->stream);
    reader->stream = -1;
    reader->request_cancelled = true;
    kill(reader->child,SIGTERM);
    workspace.tree_reader = NULL;
  }
  workspace.tree_show_hidden = files->show_hidden;
  clear_tree();
}

static void select_tab(int index) {
  if (files && files != tabs[index]) {
    files_drag_cancel();
    desktop_discard_input();
  }
  active_tab = index;
  files = tabs[index];
  sync_tree_visibility();
  files->main_scroll.dragging = workspace.tree_scroll.dragging = false;
  files->scroll_target = SCROLL_NONE;
  scroll_bar_show(&files->main_scroll,hal.millis());
  desktop_invalidate();
}

static bool append_tab(void) {
  if (tab_count == FILE_TABS) { notify(T_files_tab_limit); return false; }
  struct Files *tab = calloc(1,sizeof *tab);
  if (!tab) {
    if (files) notify(T_files_io);
    return false;
  }
  if (files) {
    tab->order = files->order;
    tab->show_hidden = files->show_hidden;
  }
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

bool files_open_target(const char *path,bool folder) {
  return open_in_tab(path,folder,false);
}
void files_open_directory(const char *path) {
  files_open_target(path,true);
}
void files_open_image(const char *path) {
  files_open_preview(path);
}
bool files_open_preview(const char *path) { return open_in_tab(path,false,true); }

static void start_mount(const char *id, const char *expected, bool analyze) {
  char *args[] = {"agenticos-monitor","mount-path",(char *)id,"--ui",(char *)expected,NULL};
  if (run_request(MOUNT_LOCATION,MONITOR_CLI_PATH,args)) files->mount_scan = analyze;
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
  if (transfer_drag.tab == files) files_drag_cancel();
  if (workspace.tree_reader == files) workspace.tree_reader = NULL;
  free_rename();
  free(files->saved_searches);
  free(files->lost_volume);
  free(files->chooser.path);
  files->lost_volume = NULL;
  if (files->child > 0) {
    switch (files->request) {
    case LIST: case MOUNT_LOCATION: case TRASH_LIST: case TRASH_LIST_FOR_EMPTY: case SEARCH_FILES: case SELECT_NAMES:
    case PREVIEW: case OPEN_ITEM: case OPEN_HANDLERS: case RENAME_PLAN:
    case ADJACENT_PAGE: case FOLDERS: case INFO_ITEM: case INFO_USAGE: case INFO_CHECKSUM: case INFO_COMPARE:
    case INFO_TEXT_DIFF: case ZIP_LIST:
    case SAVED_SEARCH_LIST: case HEX_PAGE: case RENAME_UNDO_STATUS:
      kill(files->child,SIGTERM);
      break;
    case FAVORITES:
      workspace.favorites_checked = false;
      break;
    case TRASH_EMPTY: case INFO_MODE_CHANGE: case MOUNT_VOLUME: case UNMOUNT_VOLUME: case BATCH_SYMLINK: case CREATE_FILE: case PASTE_IMAGE:
    case SAVE_DEFAULT_APP: case RECENT_TOUCH: case RECENT_CLEAR: case SAVED_SEARCH_ADD: case SAVED_SEARCH_REMOVE:
    case RENAME_UNDO:
      break;
    default:
      workspace.tree_dirty = true;
      break;
    }
  }
  if (files->child <= 0 || (files->request != FAVORITES && files->request != CREATE_FILE &&
      files->request != RECENT_CLEAR && files->request != PASTE_IMAGE &&
      files->request != RENAME_UNDO &&
      !batch_request(files->request) && !transfer_request(files->request)))
    end_stream();
  clear_matches();
  free_picks(&files->picked);
  free_picks(&files->pending_picks);
  clear_preview();
  free(files->search_path);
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
    free(files);
  }
  files = NULL;
}

static void close_tab(int index) {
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

static void clear_volumes(void) {
  for (int i = 0; i < volumes.count; ++i) free(volumes.items[i].path);
  volumes.count = 0;
  volumes.more = false;
}

void files_close(void) {
  for (int i = 0; i < tab_count; i++) {
    files = tabs[i];
    dispose_tab();
  }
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
  int previous = volume_rows();
  if (!more)
    for (int i = 0; i < volumes.count; ++i) {
      const struct Volume *old = &volumes.items[i];
      if (old->id && !find_volume(next,count,old->id,old->path)) mount_location_lost(old->path);
    }
  clear_volumes();
  memcpy(volumes.items,next,(size_t)count*sizeof *next);
  volumes.count = count;
  volumes.more = more;
  if (workspace.tree_top > 0 && workspace.tree_top >= shortcut_rows()+previous)
    workspace.tree_top += volume_rows()-previous;
  return true;
}

static int watch_external_volumes(void) {
  int fd = socket(AF_NETLINK,SOCK_DGRAM|SOCK_CLOEXEC|SOCK_NONBLOCK,NETLINK_KOBJECT_UEVENT);
  if (fd < 0) return -1;
  struct sockaddr_nl address = {.nl_family=AF_NETLINK,.nl_groups=1};
  if (!bind(fd,(const struct sockaddr *)&address,sizeof address)) return fd;
  close(fd);
  return -1;
}

static bool block_hotplug(int fd) {
  bool changed = false;
  for (int attempt = 0; attempt < 32; ++attempt) {
    char message[4096];
    struct sockaddr_nl source = {0};
    socklen_t length = sizeof source;
    ssize_t bytes = recvfrom(fd,message,sizeof message,MSG_DONTWAIT,(struct sockaddr *)&source,&length);
    if (bytes < 0) return changed || errno == ENOBUFS;
    if (!bytes || source.nl_pid) continue;
    const char subsystem[] = "SUBSYSTEM=block";
    for (char *entry = message, *end = message+bytes; entry < end;) {
      char *next = memchr(entry,0,(size_t)(end-entry));
      if (!next) break;
      if (next-entry == sizeof subsystem-1 && !memcmp(entry,subsystem,sizeof subsystem)) {
        changed = true;
        break;
      }
      entry = next+1;
    }
  }
  return changed;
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
    volumes.hotplug = watch_external_volumes();
    volumes.watching = volumes.refresh = true;
  }
  struct pollfd watch = {volumes.watch,POLLPRI,0};
  if (volumes.watch >= 0 && poll(&watch,1,0) > 0 && (watch.revents & POLLPRI)) volumes.refresh = true;
  if (volumes.hotplug >= 0 && block_hotplug(volumes.hotplug)) volumes.refresh = true;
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
  return true;
}

static bool directory_listing(char *header, char *body) {
  if (!strncmp(header,"L3\t",3) && listing(header+3,body,LIST_BADGES)) {
    if (files->request == LIST) workspace.listing_api = LISTING_TAGS;
    return true;
  }
  if (!strncmp(header,"L2\t",3) && listing(header+3,body,LIST_DETAILS)) {
    if (files->request == LIST) workspace.listing_api = files->list_options.api;
    return true;
  }
  if (!strncmp(header,"L\t",2) && listing(header+2,body,LIST_LEGACY)) {
    if (files->request == LIST) workspace.listing_api = LISTING_LEGACY;
    return true;
  }
  return false;
}

static unsigned error_message(const char *code) {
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
  if (files->request == OPEN_HANDLERS && !strcmp(code,"unsupported"))
    return files->chooser.setting_default ? T_files_default_app_unsupported : T_files_open_with_none;
  if (files->request == SAVE_DEFAULT_APP && !strcmp(code,"unsupported")) return T_files_open_with_none;
  if (files->request == SAVE_DEFAULT_APP && !strcmp(code,"changed")) return T_files_permissions_stale;
  if (files->request == BATCH_RENAME && !strcmp(code,"changed")) return T_files_rename_stale;
  if (files->batch_on_mount && (files->request == BATCH_COPY || files->request == BATCH_DROP) && !strcmp(code,"changed"))
    return T_io_gone;
  if (files->request == RENAME_UNDO_STATUS || files->request == RENAME_UNDO) {
    if (!strcmp(code,"changed")) return T_files_undo_rename_changed;
    if (!strcmp(code,"exists")) return T_files_undo_rename_conflict;
    if (!strcmp(code,"invalid")) return T_files_undo_rename_unavailable;
  }
  if (files->request == PREVIEW_MATCH && !strcmp(code,"preview_limits")) return T_files_search_match_limit;
  if ((files->request == MOUNT_LOCATION || files->request == MOUNT_VOLUME ||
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
    if (!strcmp(code,"missing")) return T_files_restore_missing;
    if (!strcmp(code,"unsupported")) return T_files_trash_unknown;
  }
  if ((files->request == TRASH_ITEM || files->request == BATCH_TRASH) && !strcmp(code, "cross_device"))
    return T_files_trash_unavailable;
  static const struct { const char *code; unsigned text; } errors[] = {
    {"permission", T_files_permission}, {"missing", T_files_missing}, {"exists", T_files_exists},
    {"not_directory", T_files_not_directory},
    {"cross_device", T_files_cross_device},
    {"cancelled", T_files_transfer_cancelled},
    {"preview_limits", T_files_preview_limits},
    {"invalid_image", T_files_invalid_image},
    {"match_gone", T_files_search_match_gone},
    {"app_manifest_limit", T_app_review_limit}, {"app_manifest_invalid", T_app_error},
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
static bool path_in(const char *directory, const char *name, char *output, size_t cap);
static void open_zip(const char *path, const char *name, bool quick_preview);
static void measure_folder(void);

static void select_row(int index) {
  files->selection = index;
  int visible = files->visible > 0 ? files->visible : 1;
  if (index < files->top) files->top = index;
  if (index >= files->top + visible) files->top = index - visible + 1;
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
  for (uint64_t i = 0; i < totals[1]; ++i) {
    char *line = strsep(&body,"\n");
    char *index = strsep(&line,"\t");
    uint64_t number;
    if (!body || !line || !*line || !file_wire_numbers(index,&number,1) ||
        number >= (uint64_t)files->batch_count || failed[number]) return false;
    failed[number] = true;
    if (!first_error || !strcmp(line,"cancelled")) first_error = error_message(line);
  }
  if (*body) return false;
  if (files->request == BATCH_MOVE && files->transfer_revision == clipboard_files.revision) {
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
  if ((batch_creates_sibling(files->request) || files->request == BATCH_RENAME) &&
      files->batch_selection && totals[0] && (totals[1] || files->request == BATCH_RENAME)) {
    keep_failed(&files->picked,failed);
    files->anchor[0] = 0;
  }
  files->batch_done = (int)totals[0];
  files->batch_failed = (int)totals[1];
  files->batch_error = first_error;
  files->batch_report = true;
  files->undo_rename_report = false;
  if (files->request == BATCH_RENAME) {
    files->batch_done -= files->rename_skipped;
    free_rename();
    files->view = BROWSER;
  }
  bool reload = !batch_creates_sibling(files->request) ||
                (files->batch_source && !strcmp(files->dir,files->batch_source));
  invalidate_batch_paths(totals[0] > 0);
  if (files->request != BATCH_SYMLINK && files->request != BATCH_RESTORE) tree_changed();
  if (files->request == BATCH_RESTORE && !files->disposed) trash_page(files->start);
  else if (reload && !files->disposed && files->view != TRASH) list(files->dir,files->start);
  else desktop_invalidate();
  return true;
}

static void report_batch_failure(void) {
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

static bool read_usage_rank(struct UsageRank *rank, uint64_t entries, uint64_t total) {
  char *cursor = rank->data;
  if (strcmp(strsep(&cursor,"\n"),"R")) return false;
  while (cursor && *cursor && rank->count < USAGE_RANK_LIMIT) {
    char *line = strsep(&cursor,"\n");
    char *kind = strsep(&line,"\t"), *size = strsep(&line,"\t"), *name = strsep(&line,"\t");
    uint64_t bytes;
    if (strlen(kind) != 1 || !strchr("dflo",*kind) || !size || !name || !line || !*line ||
        !file_wire_numbers(size,&bytes,1) || bytes > total ||
        !file_wire_decode_path(name,name,NAME) || !*name || strchr(name,'/') || !strcmp(name,".") || !strcmp(name,".."))
      return false;
    if (rank->count && bytes > rank->items[rank->count-1].bytes) return false;
    rank->items[rank->count++] = (struct UsageRankItem){bytes,name,line,*kind};
  }
  return (!cursor || !*cursor) && (uint64_t)rank->count == (entries < USAGE_RANK_LIMIT ? entries : USAGE_RANK_LIMIT);
}

static bool read_usage(char *header, const char *body) {
  uint64_t usage[USAGE_FIELDS];
  if (strncmp(header,"U\t",2) || !file_wire_numbers(header+2,usage,USAGE_FIELDS)) return false;
  struct UsageRank *rank = NULL;
  if (body && *body) {
    rank = calloc(1,sizeof *rank);
    if (rank) {
      rank->data = strdup(body);
      rank->selected = -1;
    }
    if (!rank || !rank->data || !read_usage_rank(rank,usage[USAGE_ITEMS],usage[USAGE_BYTES])) {
      usage_rank_free(rank);
      return false;
    }
  }
  struct FileInfo *info = files->info;
  usage_rank_free(info->rank);
  info->rank = rank;
  info->show_rank = rank != NULL;
  memcpy(info->usage,usage,sizeof usage);
  info->measured = true;
  scroll_bar_show(&files->main_scroll,hal.millis());
  return true;
}

static bool handler_available(enum FileHandler handler) {
  return handler != HANDLER_MEDIA || media_view_available() || media_view_can_install();
}

static int handler_for_code(char code) {
  for (int i = 0; i < FILE_HANDLERS; ++i)
    if (code == file_handlers[i].code) return i;
  return -1;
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
  for (int i = 0; i < chooser->count; ++i) {
    if (!handler_available(chooser->choices[i])) continue;
    if (chooser->focus < 0 || (chooser->setting_default && chooser->choices[i] == chooser->current))
      chooser->focus = i;
  }
  notify(0);
}

static bool receive_saved_searches(char *body) {
  struct SavedSearchList result = {.selected=-1};
  while (body && *body) {
    char *row = strsep(&body,"\n");
    char *name = strsep(&row,"\t"), *mode = strsep(&row,"\t");
    if (result.count >= SAVED_SEARCH_LIMIT || !*name || strlen(name) >= SAVED_SEARCH_NAME ||
        !mode || (strcmp(mode,"name") && strcmp(mode,"content")) || !row || *row != '/' ||
        strlen(row) >= SAVED_SEARCH_SCOPE || strchr(row,'\t')) return false;
    struct SavedSearch *entry = &result.entries[result.count++];
    snprintf(entry->name,sizeof entry->name,"%s",name);
    snprintf(entry->scope,sizeof entry->scope,"%s",row);
    entry->content = !strcmp(mode,"content");
  }
  *files->saved_searches = result;
  return true;
}

static bool read_hex_page(char *header,const char *body) {
  char *offset = strsep(&header,"\t");
  char *total = strsep(&header,"\t");
  struct HexPreview result = {.ready=true,.columns=16};
  if (!body || !header || !*header || strlen(header) >= sizeof result.revision ||
      strspn(header,"0123456789abcdef:") != strlen(header) ||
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

static void rename_undo_status(char *header) {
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
  else if (counts[1]) notify(T_files_undo_rename_conflict);
  else if (!counts[0]) notify(T_files_undo_rename_empty);
  else if (strlen(id) != 32 || id[strspn(id,"0123456789abcdef")]) notify(T_files_io);
  else if (!files->disposed) {
    strcpy(files->undo_rename_id,id);
    files->undo_rename_count = (unsigned)counts[0];
    files->confirmation = CONFIRM_RENAME_UNDO;
    files->confirm_accept = false;
    notify(0);
  }
}

static void rename_undo_result(char *header) {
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
    files->batch_report = files->undo_rename_report = true;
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

static bool receive_text_comparison(const char *header,const char *body) {
  if (!body || (strcmp(header,"D\t0") && strcmp(header,"D\t1"))) return false;
  size_t bytes = files->bytes-(size_t)(body-files->output);
  if (bytes >= CLIPBOARD_CAPACITY || strlen(body) != bytes || (bytes && body[bytes-1] != '\n'))
    return false;
  struct TextComparison *text = &files->info->comparison.text;
  size_t rows = 0;
  for (size_t i=0; i<bytes; ++i) if (body[i] == '\n') ++rows;
  char *patch = strdup(body);
  uint16_t *offsets = malloc((rows+1)*sizeof *offsets);
  if (!patch || !offsets) { free(patch); free(offsets); return false; }
  offsets[0] = 0;
  size_t row = 0;
  for (size_t i=0; i<bytes; ++i)
    if (body[i] == '\n') offsets[++row] = (uint16_t)(i+1);
  text->patch = patch;
  text->offsets = offsets;
  text->count = rows;
  text->truncated = header[2] == '1';
  return true;
}

static void response(void) {
  if (decoding_preview() && files->image.pixels) {
    if (!preview_view()) files->search_preview = files->view == SEARCH_RESULTS;
    files->view = IMAGE;
    notify(0);
    return;
  }
  char *body = files->output;
  char *header = strsep(&body, "\n");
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
  if (files->request == RENAME_UNDO_STATUS) { rename_undo_status(header); return; }
  if (files->request == RENAME_UNDO) { rename_undo_result(header); return; }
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
      if (files->child <= 0 || files->request_cancelled) files->mount_scan = false;
      free(path);
      return;
    }
    free(path);
  }
  if ((files->request == TRASH_LIST || files->request == TRASH_LIST_FOR_EMPTY) &&
      files->trash_multiple_request && !strcmp(header,"E\tinvalid")) {
    workspace.trash_api = TRASH_SINGLE;
    load_trash(files->list_offset,files->request == TRASH_LIST_FOR_EMPTY);
    return;
  }
  if (!strncmp(header, "E\t", 2)) {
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
    files->mount_scan = false;
    unsigned message = error_message(header+2);
    if (files->request == ZIP_MEMBER && message == T_files_transfer_cancelled)
      message = T_files_zip_member_cancelled;
    if (files->zip && (files->request == ZIP_LIST || files->request == ZIP_MEMBER) &&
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
    if (files->request == INFO_MODE_CHANGE && message == T_files_info_changed) {
      files->info->permission_stamp = NULL;
      files->info->editing_mode = false;
      message = T_files_permissions_stale;
    }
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
    if (!strcmp(header,"D")) {
      files->chooser.current = files->chooser.pending;
      notify(T_files_default_app_saved);
    } else notify(T_files_io);
  } else if (files->request == MOUNT_LOCATION || files->request == MOUNT_VOLUME) {
    char path[PATH_MAX];
    if (strncmp(header,"V\t",2) || !file_wire_decode_path(header+2,path,sizeof path) || *path != '/') {
      files->mount_scan = false;
      notify(T_files_io);
      return;
    }
    if (files->request == MOUNT_VOLUME) volumes.refresh = true;
    list(path,0);
    if (files->child <= 0 || files->request_cancelled) files->mount_scan = false;
  } else if (files->request == UNMOUNT_VOLUME) {
    if (!strcmp(header,"D")) {
      mount_location_lost(files->selected_path);
      volumes.refresh = true;
      notify(T_files_unmounted);
    } else notify(T_files_io);
  } else if (files->request == INFO_ITEM) {
    bool loaded = !strncmp(header,"I\t",2) && file_info_read(files->info,header+2,body);
    if (loaded) scroll_bar_show(&files->main_scroll,hal.millis());
    notify(loaded ? 0 : T_files_io);
    bool analyze = files->mount_scan;
    files->mount_scan = false;
    if (loaded && analyze) measure_folder();
  } else if (files->request == INFO_MODE_CHANGE) {
    bool loaded = !strncmp(header,"I\t",2) && file_info_read(files->info,header+2,body);
    if (loaded) files->info->editing_mode = false;
    notify(loaded ? T_files_permissions_saved : T_files_io);
  } else if (files->request == INFO_USAGE) {
    notify(read_usage(header,body) ? 0 : T_files_io);
  } else if (files->request == ZIP_LIST) {
    bool loaded = !strncmp(header,"Z\t",2) && read_zip_page(header+2,body);
    if (loaded) scroll_bar_show(&files->main_scroll,hal.millis());
    notify(loaded ? 0 : T_files_zip_invalid);
  } else if (files->request == ZIP_PACK || files->request == ZIP_UNPACK || files->request == ZIP_MEMBER) {
    notify(!strncmp(header,"A\t",2) ? finish_zip(header+2) : T_files_io);
  } else if (files->request == FOLDERS) {
    unsigned message = strncmp(header,"F\t",2) ? T_files_io : folders_received(header+2,body);
    notify(message);
    if (!message && files->tree_refresh) {
      const char *directory = tree_path(&workspace.tree[files->tree_parent]);
      queue_folder_refresh(directory,files);
      if (files->view == BROWSER && !strcmp(files->dir,directory)) page(files->start+(size_t)files->top);
    }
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
    bool valid = header[2] && strchr("dmtz",header[2]) && header[3] == '\t' &&
                 file_wire_decode_path(header+4,path,sizeof path) && path[0] == '/';
    if (preview_view()) files->view = files->search_preview ? SEARCH_RESULTS : BROWSER;
    clear_preview();
    notify(valid ? 0 : T_files_io);
    if (valid && header[2] == 'z') open_zip(path,files->preview_label,files->request == PREVIEW);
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
    } else if (files->request == LIST && files->mount_scan) {
      open_properties(files->dir,files->path_label,false);
      files->mount_scan = files->child > 0 && !files->request_cancelled;
    }
  } else if ((files->request == TRASH_LIST || files->request == TRASH_LIST_FOR_EMPTY) &&
             !strncmp(header,"T\t",2) && listing(header+2,body,LIST_TRASH)) {
    if (files->trash_multiple_request) workspace.trash_api = TRASH_MULTIPLE;
    unsigned notice = files->list_notice;
    files->list_notice = 0;
    notify(notice);
    if (files->request == TRASH_LIST_FOR_EMPTY && files->trash_revision == workspace.trash_revision)
      ask_empty_trash();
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
    files->mount_scan = false;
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
  if (!record || !encoded_query || !scope || !hidden || strlen(hidden) != 1 ||
      !strchr("01",*hidden) || (strcmp(mode,"name") && strcmp(mode,"content")) ||
      !file_wire_decode_path(scope,path,sizeof path) || *path != '/' ||
      !file_wire_decode_path(encoded_query,query,sizeof query) || strchr(record,'\t') ||
      strlen(record) >= sizeof files->search_folder) return false;
  char *copy = strdup(path);
  if (!copy) return false;
  free(files->search_path);
  files->search_path = copy;
  snprintf(files->search_query,sizeof files->search_query,"%s",query);
  snprintf(files->search_folder,sizeof files->search_folder,"%s",record);
  files->search_content_results = !strcmp(mode,"content");
  files->search_show_hidden = *hidden == '1';
  files->saved_search_wait = false;
  return true;
}

static bool search_record(char *record) {
  char *type = strsep(&record, "\t");
  if (!record || files->search_done) return false;
  if (files->saved_search_wait && strcmp(type,"E"))
    return !strcmp(type,"G") && saved_search_header(record);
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
  if ((!content && strcmp(type,"R")) || content != files->search_content_results ||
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
  if (strlen(state) != 1 || !strchr("rscim",state[0]) || !old || !*old || !line || strchr(line,'\t') ||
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
    notify(!strcmp(line+2,"changed") ? T_files_compare_changed : error_message(line+2));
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

static bool image_header(void) {
  if (files->bytes < 2) return false;
  bool font = !memcmp(files->output,"F\t",2);
  if (!font && memcmp(files->output,"I\t",2)) return false;
  char *end = memchr(files->output, '\n', files->bytes);
  size_t limit = font ? 640 : 63;
  if (!end && files->bytes <= limit) return false;
  struct ImagePreview image = {0};
  if (end && (size_t)(end-files->output) <= limit) {
    *end++ = 0;
    int consumed = 0;
    bool valid = font ? font_header(files->output+2,&image) :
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
  while (files->bytes >= 2 && !memcmp(files->output,"P\t",2)) {
    char *end = memchr(files->output,'\n',files->bytes);
    if (!end) return;
    *end++ = 0;
    uint64_t parts[4];
    struct FileTransferProgress *progress = &files->progress;
    if (file_wire_numbers(files->output+2,parts,4) && parts[1] &&
        parts[1] <= SELECTION_LIMIT && parts[0] <= parts[1] &&
        (!progress->total || progress->total == parts[1]) &&
        parts[0] >= progress->done && parts[2] >= progress->copied &&
        (!progress->size || progress->size == parts[3])) {
      progress->done = parts[0];
      progress->total = parts[1];
      progress->copied = parts[2];
      progress->size = parts[3];
      if (!files->disposed) desktop_invalidate();
    }
    files->bytes -= (size_t)(end-files->output);
    memmove(files->output,end,files->bytes);
  }
}

static void poll_tab(void) {
  if (files->child <= 0) return;
  if (files->stream >= 0 && (files->request == INFO_CHECKSUM || files->request == INFO_COMPARE)) {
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
    size_t cap = sizeof files->output - 1;
    while (files->bytes < cap) {
      ssize_t count = read(files->stream, files->output + files->bytes, cap - files->bytes);
      if (count > 0) {
        files->bytes += (size_t)count;
        if (transfer_request(files->request)) read_transfer_progress();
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
      files->output[files->bytes] = 0;
      end_stream();
    }
  }
  int status;
  pid_t result = waitpid(files->child, &status, WNOHANG);
  if (!result || (result < 0 && errno == EINTR)) return;
  files->child = 0;
  if (files->request == LIST && (files->request_cancelled || result < 0 || !WIFEXITED(status) ||
                                 WEXITSTATUS(status) || !files->finished)) free(take_pending_open());
  bool tree = workspace.tree_reader == files;
  if (files->request_cancelled) {
    files->request_cancelled = false;
    files->mount_scan = false;
    if (files->request == LIST) { free(files->list_path); files->list_path = NULL; }
    if (files->request == TRASH_EMPTY) finish_empty_trash(NULL,T_files_io);
    desktop_invalidate();
  } else if (files->request == RECENT_TOUCH) {
    /* 開啟請求已交給應用程式，歷史寫入失敗不會中斷操作。 */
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
      files->picked = files->pending_picks;
      files->pending_picks = (struct Picked){0};
      find_picked_row();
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
  } else if (result > 0 && WIFEXITED(status) && WEXITSTATUS(status) == 0 && files->finished) {
    response();
  } else if (files->request == TRASH_EMPTY) {
    finish_empty_trash(NULL,T_files_io);
  } else if (files->request == RENAME_UNDO) {
    char error[] = "E\tio";
    rename_undo_result(error);
  } else if (batch_request(files->request)) {
    report_batch_failure();
  } else {
    if (files->request == LIST) { free(files->list_path); files->list_path = NULL; }
    files->history_target = 0;
    files->mount_scan = false;
    if (decoding_preview()) clear_preview();
    notify(T_files_io);
  }
  if (tree) workspace.tree_reader = NULL;
  if (!files->child && files->scroll_pending) {
    files->scroll_pending = false;
    if (!files->notice) scroll_to(files->scroll_goal);
  }
}

void files_poll(void) {
  poll_volumes(tab_count > 0 && window_content_visible(WIN_FILES));
  struct Files **next = &closed_tabs;
  while (*next) {
    struct Files *tab = *next;
    if (batch_request(tab->request) || transfer_request(tab->request) ||
        tab->request == CREATE_FILE || tab->request == RECENT_CLEAR || tab->request == PASTE_IMAGE ||
        tab->request == RENAME_UNDO) {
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
      if (tab->stream >= 0) close(tab->stream);
      free(tab);
    } else {
      next = &tab->closed_next;
    }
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
        files != transfer_drag.tab) {
      files->refresh_listing = false;
      clear_selection();
      page(files->start+(size_t)files->top);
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
  if (files) sync_tree_visibility();
  if (!workspace.tree_reader && workspace.tree_dirty && !closed_tabs && files) {
    workspace.tree_dirty = false;
    clear_tree();
    desktop_invalidate();
  }
  if (files && files != transfer_drag.tab && files->child <= 0 && !files->notice &&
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
  return has_suffix(name,".tar") || has_suffix(name,".tar.gz") || has_suffix(name,".tgz");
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
  show_usage_rank(false);
}

static bool can_measure_folder(void) {
  return files->info->kind == 'd' && !files->info->trashed;
}

static bool can_edit_info_mode(void) {
  const struct FileInfo *info = files->info;
  return files->child <= 0 && info->permission_stamp && (info->kind == 'f' || info->kind == 'd') &&
         !info->trashed && !info->show_rank;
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

static void measure_folder(void) {
  if (files->child > 0 || !can_measure_folder()) return;
  char identity[48];
  snprintf(identity,sizeof identity,"%" PRIu64 ":%" PRIu64,files->info->device,files->info->inode);
  char *args[] = {"agenticos-monitor","disk-usage",files->info->path,"--ui-summary",identity,NULL};
  run_request(INFO_USAGE,MONITOR_CLI_PATH,args);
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

static unsigned compare_caption(void) {
  return files->info->kind == 'd' ? T_files_compare_folders : T_files_compare;
}

static void start_comparison(void) {
  struct FileInfo *info = files->info;
  struct FileComparison *comparison = &info->comparison;
  if (!can_compare() || !comparison->path) return;
  char identity[48];
  snprintf(identity,sizeof identity,"%" PRIu64 ":%" PRIu64,info->device,info->inode);
  free(comparison->label);
  comparison->label = NULL;
  comparison->scanned = comparison->total = 0;
  comparison->outcome = 0;
  directory_comparison_clear(comparison->tree);
  char *args[] = {"agenticos","--files","--ui",comparison->tree ? "compare-tree" : "compare",
                  info->path,comparison->path,identity,NULL};
  run_request(INFO_COMPARE,"/opt/agenticos/agenticos",args);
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
  char *args[] = {"agenticos","--files","--ui","text-diff",info->path,c->path,identity,NULL};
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
  char *target = strdup(path);
  if (!target) { notify(T_files_io); return false; }
  bool replacing = preview_view();
  bool from_search = replacing ? files->search_preview : files->view == SEARCH_RESULTS;
  bool match = from_search && files->search_content_results;
  char fit[32];
  snprintf(fit, sizeof fit, "%dx%d", files->preview_w > 0 ? files->preview_w : 800,
           files->preview_h > 0 ? files->preview_h : 480);
  const char *operation = !preview_only ? "open" : kind == 'l' ? "preview-link" : "preview";
  bool started = match ? start(PREVIEW_MATCH,"preview-match",path,files->search_query) :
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

static bool can_change_font_face(int step) {
  const struct ImagePreview *image = &files->image;
  return files->view == IMAGE && files->child <= 0 && files->preview_path && image->font.count > 1 &&
         (step < 0 ? image->font.index > 0 : image->font.index+1 < image->font.count);
}

static void change_font_face(int step) {
  if (!can_change_font_face(step)) return;
  unsigned index = files->image.font.index;
  char fit[32], position[16];
  snprintf(position,sizeof position,"%u",step < 0 ? index-1 : index+1);
  snprintf(fit,sizeof fit,"%dx%d",files->preview_w > 0 ? files->preview_w : 800,
           files->preview_h > 0 ? files->preview_h : 480);
  char *args[] = {"agenticos","--files","--ui","font-preview",files->preview_path,position,fit,NULL};
  if (!run_request(PREVIEW,"/opt/agenticos/agenticos",args)) return;
  clear_image();
  files->view = PREVIEW_ITEM;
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
}

static bool open_with_enabled(int row) {
  return row >= 0 && row < files->chooser.count && handler_available(files->chooser.choices[row]);
}

static void choose_handler(int row) {
  if (!open_with_enabled(row) || files->child > 0) return;
  const enum FileHandler handler = files->chooser.choices[row];
  if (files->chooser.setting_default) {
    if (handler != files->chooser.current &&
        start(SAVE_DEFAULT_APP,"default-app",files->chooser.path,file_handlers[handler].id))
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
  files->search_content_choice = editing && files->search_content_results;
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
  files->tag_search_results = files->search_timed_out = false;
  files->search_stopped = files->search_done = files->search_limited = files->search_partial = false;
  files->after_search = SEARCH_STAY;
  scroll_bar_show(&files->main_scroll,hal.millis());
}

static void open_tag_editor(const char *path, const char *title) {
  if (!start(TAG_READ,"tags",path,NULL)) return;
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

static void choose_tag(int color) {
  if (files->child > 0) return;
  if (files->view == TAG_EDITOR) {
    if (!*files->tag_token) return;
    char *args[] = {"agenticos","--files","--ui","tag-change",files->selected_path,
      (char *)tag_colors[color].key,files->tag_mask & (1u<<color) ? "remove" : "add",
      files->tag_token,NULL};
    run_request(TAG_CHANGE,"/opt/agenticos/agenticos",args);
    return;
  }
  const char *scope = files->search_path ? files->search_path : files->dir;
  if (*scope && start_visible(SEARCH_FILES,"search-tag",scope,tag_colors[color].key)) {
    files->search_content_results = false;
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
  files->search_content_results = false;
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
  char *args[] = {"agenticos","--files","--ui","saved-search-add",(char *)name,
    files->search_content_results ? "content" : "name",files->search_path ? files->search_path : files->dir,
    files->search_query,files->search_show_hidden ? "all" : "visible",NULL};
  run_request(SAVED_SEARCH_ADD,"/opt/agenticos/agenticos",args);
}

bool files_search_shortcut(unsigned key,bool down) {
  if (!files) return false;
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
  files->search_content_results = false;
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
    if (action == SEARCH_EDIT_CONTENT) files->search_content_choice = true;
    return;
  }
  if (action == SEARCH_BACK || action == SEARCH_LOCATE || files->search_kind == 'd') {
    if (action != SEARCH_BACK) list(files->selected_path,0);
    else if (files->search_from_trash) trash_page(files->search_return_top);
    else list(files->dir,files->search_return_top);
    if (files->view == BROWSER || files->view == TRASH) clear_matches();
  } else {
    start_preview(files->selected_path, files->preview_label, files->search_kind, action == SEARCH_PEEK);
  }
}

void files_find(void) {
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
  if (action == SEARCH_LOCATE) {
    char *slash = strrchr(files->selected_path,'/');
    if (slash == files->selected_path) slash++;
    *slash = 0;
  }
  search_action(action);
}

void files_show_info(void) {
  if (!files_can_transfer(FILE_INFO)) return;
  if (files->view == SEARCH_RESULTS) {
    open_match(SEARCH_INFO);
    return;
  }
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

static int preview_button_width(int w) {
  if (w < 540) return 44;
  int previous = label_button_width(tr(T_files_preview_previous),116);
  return label_button_width(tr(T_files_preview_next),previous);
}
static int preview_button_x(int w, int step) {
  int width = preview_button_width(w);
  return w - 12 - width - (step < 0 ? width + 6 : 0);
}

static void begin_form(enum View view) {
  if (files->child > 0 || (!*files->dir && view != LOCATION_FORM)) return;
  files->input[0] = 0;
  if (view == RENAME) {
    if (!one_selected()) return;
    const struct Entry *entry = &files->entries[files->selection];
    if (!make_path(entry->name, files->selected_path, sizeof files->selected_path)) return;
    snprintf(files->input, sizeof files->input, "%s", entry->label);
  } else if (view == NEW_FOLDER || view == NEW_FILE) {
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
  if (!apply && (!*draft->input[0] || strlen(draft->input[0]) >= NAME || strchr(draft->input[0],'/') ||
      (draft->mode == RENAME_REPLACE && (strlen(draft->input[1]) >= NAME || strchr(draft->input[1],'/'))))) {
    notify(T_files_invalid);
    return;
  }
  static const char *rules[] = {"prefix","suffix","replace"};
  char *args[SELECTION_LIMIT+10] = {"agenticos","--files","--ui",apply ? "rename-apply" : "rename-preview",files->dir};
  int count = 5;
  if (apply) args[count++] = draft->token;
  args[count++] = (char *)rules[draft->mode];
  args[count++] = draft->input[0];
  if (draft->mode == RENAME_REPLACE) args[count++] = draft->input[1];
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

char *files_editor(void) {
  if (files && checksum_ready() && files->info->checksum_focus) return files->input;
  if (files && files->view == HEX_PREVIEW && files->hex.editing && files->child <= 0)
    return files->input;
  if (files && files->child <= 0 && files->view == RENAME_FORM)
    return files->rename_draft->input[files->rename_draft->focus];
  return files && files->child <= 0 && (files->view == NEW_FOLDER || files->view == NEW_FILE || files->view == RENAME ||
                                 files->view == SEARCH_FORM || files->view == SAVE_SEARCH_FORM ||
                                 files->view == LOCATION_FORM) ? files->input : NULL;
}

static struct ControlRect rename_field(int w,int field) {
  return (struct ControlRect){18,105+field*60,w-36,36};
}

static void focus_rename_field(int field) {
  if (files->rename_draft->focus != field) desktop_commit_input();
  files->rename_draft->focus = field;
  input_caret_reset();
  desktop_invalidate();
}

bool files_focus_input(int x,int y,int w) {
  if (files && checksum_ready() && control_contains(checksum_field(w),x,y-FILES_TAB_STRIP)) {
    files->info->checksum_focus = true;
    input_caret_reset();
    return true;
  }
  if (!files_editor()) return false;
  y -= FILES_TAB_STRIP;
  if (files->view == HEX_PREVIEW) return control_contains((struct ControlRect){18,65,w-150,36},x,y);
  if (files->view != RENAME_FORM) return control_contains((struct ControlRect){18,64,w-36,38},x,y);
  int fields = files->rename_draft->mode == RENAME_REPLACE ? 2 : 1;
  for (int field = 0; field < fields; ++field)
    if (control_contains(rename_field(w,field),x,y)) {
      focus_rename_field(field);
      return true;
    }
  return false;
}

bool files_editor_tab(bool down) {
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
      files->search_content_choice = !files->search_content_choice;
      desktop_invalidate();
    }
    return true;
  }
  if (!files_editor() || files->view != RENAME_FORM || files->rename_draft->mode != RENAME_REPLACE) return false;
  if (down) focus_rename_field(1-files->rename_draft->focus);
  return true;
}

void files_location_open(void) {
  if (!files || (files->view != BROWSER && files->view != PATH_LEVELS) || files->child > 0) return;
  files->view = BROWSER;
  remember_position();
  begin_form(LOCATION_FORM);
}

void files_accept(void) {
  char *name = files_editor();
  if (!name || desktop_commit_input()) return;
  if (files->view == HEX_PREVIEW) { apply_hex_offset(); return; }
  if (checksum_ready()) {
    files->info->checksum_focus = false;
    desktop_invalidate();
    return;
  }
  if (files->view == RENAME_FORM) { start_rename_batch(false); return; }
  if (files->view == SAVE_SEARCH_FORM) { save_search(name); return; }
  if (files->view == LOCATION_FORM) {
    char path[PATH_MAX];
    if (!*name) { notify(T_files_invalid); return; }
    if (*name == '/') list(name,0);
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
    if (!*name) { notify(T_files_invalid); return; }
    const char *op = files->search_content_choice ? "search-content" : "search";
    if (start_visible(SEARCH_FILES,op,files->search_path ? files->search_path : files->dir,name)) {
      files->search_content_results = files->search_content_choice;
      files->search_show_hidden = workspace.listing_api < LISTING_VISIBILITY || files->show_hidden;
      files->saved_search_name[0] = 0;
      files->saved_search_wait = false;
      snprintf(files->search_query,sizeof files->search_query,"%s",name);
      show_matches(false);
    }
    return;
  }
  if (!*name || strlen(name) >= NAME || strchr(name, '/') || !strcmp(name, ".") || !strcmp(name, "..")) {
    notify(T_files_invalid);
    return;
  }
  if (files->view == RENAME) {
    start(CHANGE, "rename", files->selected_path, name);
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

static struct ControlRect search_mode_button(int w,bool content) {
  int width = (w-44)/2;
  return (struct ControlRect){content ? 26+width : 18,160,width,36};
}

static struct ControlRect saved_searches_button(void) {
  return (struct ControlRect){18,207,label_button_width(tr(T_files_saved_searches),170),36};
}
static struct ControlRect tag_search_button(void) {
  struct ControlRect saved = saved_searches_button();
  return (struct ControlRect){saved.x+saved.w+8,saved.y,label_button_width(tr(T_files_tag_search),124),saved.h};
}
static struct ControlRect tag_button(int w, int color) {
  int width = (w-44)/2;
  return (struct ControlRect){18+(width+8)*(color%2),78+color/2*42,width,36};
}

static struct ControlRect save_search_button(int w) {
  int width = label_button_width(tr(T_files_save_search),134);
  return (struct ControlRect){w-154-width,8,width,36};
}

static struct ControlRect saved_search_action(int w,int h,bool open) {
  unsigned caption = open ? T_open : T_files_saved_search_remove;
  int width = label_button_width(tr(caption),108);
  return (struct ControlRect){open ? w-12-width : 12,h-45,width,36};
}

static struct ControlRect text_page_button(int w, int h, int step) {
  int next = label_button_width(tr(T_next),88);
  int width = step < 0 ? label_button_width(tr(T_previous),88) : next;
  return (struct ControlRect){w-12-width-(step<0 ? next+8 : 0),h-45,width,36};
}
static struct ControlRect text_edit_button(int w, int h) {
  int width = label_button_width(tr(T_text_edit),120);
  int available = text_page_button(w,h,-1).x-20;
  return (struct ControlRect){12,h-45,width < available ? width : available,36};
}
static bool can_edit_preview(void) {
  return files->view == TEXT && files->child <= 0 && files->preview_path;
}
static struct ControlRect terminal_edit_button(int w,int h) {
  struct ControlRect edit = text_edit_button(w,h);
  return (struct ControlRect){edit.x+edit.w+8,edit.y,43,36};
}
static struct ControlRect font_face_button(int h,int step) {
  return (struct ControlRect){step < 0 ? 16 : 62,h-45,40,36};
}
static struct ControlRect hex_switch_button(int w,int h) {
  int x = files->view == TEXT ? terminal_edit_button(w,h).x+52 : 12;
  int right = files->view == TEXT ? text_page_button(w,h,-1).x-8 : w-12;
  if (files->view == IMAGE && files->image.font.count) return (struct ControlRect){w-52,h-45,40,36};
  int available = right-x, preferred = label_button_width(tr(T_files_hex_preview),126);
  int width = preferred < available ? preferred : available;
  return (struct ControlRect){x,h-45,width,36};
}
static bool can_switch_hex(int w,int h) {
  return (files->view == TEXT || files->view == IMAGE) && files->child <= 0 &&
         files->preview_path && hex_switch_button(w,h).w >= 36;
}
static struct ControlRect hex_jump_button(int w,int h) {
  return files->hex.editing ? (struct ControlRect){w-120,65,102,36} : (struct ControlRect){128,h-45,112,36};
}
static struct ControlRect hex_offset_clear(int w) { return (struct ControlRect){w-166,65,34,36}; }
static struct ControlRect hex_change_button(int w,int h,int direction) {
  return (struct ControlRect){w-(direction < 0 ? 112 : 58),h-45,46,36};
}
static struct ControlRect hex_copy_button(int h) { return (struct ControlRect){12,h-45,106,36}; }
static struct ControlRect hex_reload_button(int h) { return (struct ControlRect){12,h-45,148,36}; }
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
  int width = label_button_width(tr(T_files_info),106);
  return (struct ControlRect){w-12-width,h-45,width,36};
}
static struct ControlRect zip_unpack_button(int w, int h) {
  int width = label_button_width(tr(T_files_zip_all),126);
  return (struct ControlRect){w-12-width,h-45,width,36};
}
static struct ControlRect zip_member_button(int w, int h) {
  return (struct ControlRect){zip_unpack_button(w,h).x-46,h-45,40,36};
}
static struct ControlRect zip_reload_button(int w) {
  return (struct ControlRect){w-54,9,40,36};
}
static struct ControlRect zip_action_button(int w, int h) {
  return (struct ControlRect){info_button(w,h).x-62,h-45,56,36};
}
static unsigned measure_caption(void) {
  if (files->child > 0) return T_cancel_action;
  if (!files->info->rank) return T_files_info_calculate;
  return files->info->show_rank ? T_hardware_refresh : T_files_info_largest;
}
static struct ControlRect measure_button(int w, int h) {
  int width = label_button_width(tr(measure_caption()),108);
  return (struct ControlRect){w-12-width,h-45,width,36};
}
static struct ControlRect checksum_button(int w,int h) {
  int width = label_button_width(tr(T_files_checksum),114);
  return (struct ControlRect){w-12-width,h-45,width,36};
}
static struct ControlRect checksum_copy_button(int h) {
  return (struct ControlRect){12,h-45,label_button_width(tr(T_files_checksum_copy),114),36};
}
static int copy_path_width(void) { return label_button_width(tr(T_files_copy_path),114); }
static struct ControlRect compare_button(int w,int h) {
  int width = label_button_width(tr(compare_caption()),112);
  int right = files->info->kind == 'd' ? measure_button(w,h).x : checksum_button(w,h).x;
  return (struct ControlRect){right-8-width,h-45,width,36};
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

static int content_left(int w) { return w >= 700 ? 192 : 12; }
static int footer_space(int w) { return content_left(w) == 12 ? 112 : 70; }
static struct ControlRect trash_navigation(int w,int h) {
  bool sidebar = content_left(w) > 12;
  return (struct ControlRect){12,sidebar ? 52 : h-87,sidebar ? 168 : 128,36};
}
static struct ControlRect recent_clear_button(int w) {
  int width = label_button_width(tr(T_files_recent_clear),134);
  return (struct ControlRect){w-12-width,8,width,36};
}
static struct ControlRect sort_column(int w, enum SortColumn column) {
  int right = w-38;
  int edge[] = {content_left(w),right-260,right-164,right};
  return (struct ControlRect){edge[column],TOP,edge[column+1]-edge[column],DIRECTORY_TOP-TOP};
}
static int sort_inset(enum SortColumn column) { return column == SORT_NAME ? 38 : 8; }
static struct ListView file_rows(int w, int h) {
  if (files->view == PATH_LEVELS)
    return list_view((struct ControlRect){14,TOP,w-48,h-TOP-14},ROW);
  bool full = files->view == SEARCH_RESULTS || files->view == ZIP_CONTENT || files->view == SAVED_SEARCHES;
  int left = full ? 12 : content_left(w);
  int top = files->view == BROWSER && workspace.listing_api >= LISTING_SORTED ? DIRECTORY_TOP : TOP;
  int height = h-top-(full ? 70 : footer_space(w));
  if (files->view != SEARCH_RESULTS && height > PAGE*ROW) height = PAGE*ROW;
  return list_view((struct ControlRect){left,top,w-left-38,height},ROW);
}
static struct ListView folder_rows(int h) {
  return list_view((struct ControlRect){12,100,148,h-155},ROW);
}
static int shortcut_rows(void) { return workspace.favorite_count ? workspace.favorite_count+1 : 0; }
static int tree_start(void) { return shortcut_rows()+volume_rows(); }
static int sidebar_count(void) { return tree_start()+workspace.tree_count; }
static const struct Volume *sidebar_volume(int row) {
  int index = row-shortcut_rows()-1;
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
  snprintf(files->selected_path,sizeof files->selected_path,"%s",volume->path);
  files->confirmation = CONFIRM_UNMOUNT;
  files->confirm_accept = false;
  desktop_invalidate();
}
static void ask_mount(const struct Volume *volume) {
  if (!volume || !volume->token || files->child > 0) return;
  snprintf(files->selected_path,sizeof files->selected_path,"%s",volume->path);
  snprintf(files->mount_token,sizeof files->mount_token,"%s",volume->token);
  files->confirmation = CONFIRM_MOUNT;
  files->confirm_accept = false;
  desktop_invalidate();
}
static struct ListView info_list(int w, int h) {
  if (files->info->show_rank)
    return list_view((struct ControlRect){12,105,w-48,h-178},44);
  return list_view((struct ControlRect){12,52,w-48,h-134},34);
}
enum { MODE_COLUMNS = 3, MODE_CELLS = 9 };
static struct ControlRect info_edit_button(int w) {
  int width = label_button_width(tr(T_files_permissions_edit),128);
  return (struct ControlRect){w-12-width,8,width,36};
}
static struct ControlRect default_app_button(int w) {
  int width = label_button_width(tr(T_files_default_app),112);
  int right = can_edit_info_mode() ? info_edit_button(w).x-8 : w-12;
  return (struct ControlRect){right-width,8,width,36};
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
  int right = w-12;
  if (can_edit_info_mode()) right = info_edit_button(w).x-8;
  if (can_choose_default_app()) right = default_app_button(w).x-8;
  int width = label_button_width(tr(T_files_tags),96);
  if (right-width < 102) width = 36;
  return (struct ControlRect){right-width,8,width,36};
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
  return list_view((struct ControlRect){12,54,w-47,h-91},22);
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
static struct ScrollBar file_bar(int w, int h) {
  if (files->view == HEX_PREVIEW) {
    struct ListView table = hex_table(w,h);
    return scroll_bar((struct ControlRect){w-34,table.area.y,22,table.area.h},
                      files->hex.ready ? hex_row_count(hex_columns(w)) : 0,(size_t)table.rows,(size_t)files->hex.top);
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
  struct ListView list = file_rows(w,h);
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
                    search ? (size_t)files->match_count : files->total,(size_t)list.rows,first);
}
static struct ScrollBar folder_bar(struct ListView list) {
  return scroll_bar((struct ControlRect){160,list.area.y,20,list.area.h},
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

static void folder_tap(int x, int y, int h) {
  struct ListView rows = folder_rows(h);
  int row = list_view_hit(rows,x,y);
  if (row < 0) return;
  int sidebar = workspace.tree_top+row;
  if (sidebar < shortcut_rows()) {
    int favorite = sidebar-1;
    if (favorite >= 0) list(workspace.favorites[favorite].path,0);
    return;
  }
  const struct Volume *volume = sidebar_volume(sidebar);
  if (volume) {
    if (volume->token) ask_mount(volume);
    else if (removable_location(volume->path) && control_contains(volume_eject(list_view_row(rows,row)),x,y))
      ask_unmount(volume);
    else open_volume(volume->id,volume->path,false);
    return;
  }
  int index = sidebar-tree_start();
  if (index < 0 || index >= workspace.tree_count) return;
  const struct FolderNode *node = &workspace.tree[index];
  if (node->next || tree_view_disclosure_hit(list_view_row(rows,row),node->depth,x)) {
    folder_toggle(index);
  } else {
    const char *path = tree_path(node);
    if (path) list(path,0);
    else if (node->title == T_files_home) list(".",0);
  }
}

bool files_in_trash(void) {
  return files && files->view == TRASH;
}

static bool can_restore(void) {
  return files_in_trash() && files->child <= 0 &&
         ((workspace.trash_api == TRASH_MULTIPLE && files->picked.count > 0 &&
            (files->picked.count > 1 || files->selection < 0)) ||
          (files->selection >= 0 && *files->entries[files->selection].original));
}

static bool can_empty_trash(void) {
  if (!files || files->view != TRASH || files->child > 0 || !files->total || !files->trash_empty_supported)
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
  files->confirm_accept = false;
  desktop_invalidate();
}

static void finish_confirmation(bool accept) {
  enum FileConfirmation pending = files->confirmation;
  files->confirmation = CONFIRM_NONE;
  if (accept && pending == CONFIRM_UNMOUNT && files->child <= 0) {
    const char *path = files->selected_path;
    if (!find_volume(volumes.items,volumes.count,files->unmount_id,path)) {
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
      files->child = desktop_mount_volume(volume->path,volume->token,&files->stream);
      begin_request(MOUNT_VOLUME);
    }
  } else if (accept && pending == CONFIRM_TRASH && can_empty_trash()) {
    if (start(TRASH_EMPTY,"trash-empty","--yes",NULL)) {
      files->trash_report = false;
      for (int i = 0; i < tab_count; ++i)
        if (tabs[i]->confirmation == CONFIRM_TRASH) tabs[i]->confirmation = CONFIRM_NONE;
    }
  } else if (accept && pending == CONFIRM_RENAME_UNDO && files->child <= 0) {
    char *directory = strdup(files->dir);
    if (!directory) notify(T_files_io);
    else if (start(RENAME_UNDO,"rename-undo",directory,files->undo_rename_id)) {
      files->batch_source = directory;
      files->batch_report = false;
    } else free(directory);
  }
  desktop_invalidate();
}

static void restore_entry(void) {
  if (!can_restore()) return;
  if (workspace.trash_api == TRASH_MULTIPLE && (files->picked.count > 1 || files->selection < 0)) {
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

bool files_context(int x, int y, int w, int h) {
  if (!files || files->confirmation) return false;
  bool search = files->view == SEARCH_RESULTS;
  bool browser = files->view == BROWSER;
  if ((!search && !browser && files->view != TRASH) ||
      (files->child > 0 && !(search && files->request == SEARCH_FILES))) return false;
  struct ListView list = file_rows(w,h);
  int bottom = h-(search ? 70 : footer_space(w));
  if (!hit(x,y,list.area.x,list.area.y,list.area.w,bottom-list.area.y)) return false;
  int row = list_view_hit(list,x,y), index = files->top+row;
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
  if ((!toggle && !range) || !files || files->confirmation ||
      (files->view != BROWSER && !(files_in_trash() && workspace.trash_api == TRASH_MULTIPLE)) ||
      files->child > 0 || y < FILES_TAB_STRIP) return false;
  int row = list_view_hit(file_rows(w,h-FILES_TAB_STRIP),x,y-FILES_TAB_STRIP);
  int index = files->top+row;
  if (row < 0 || index >= files->count) return false;
  if (range && *files->anchor)
    select_names(files->anchor,files->entries[index].name);
  else
    pick_row(index,toggle);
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
unsigned files_favorite_caption(bool folder) {
  char path[PATH_MAX];
  bool saved = folder ? workspace.menu_shortcut || favorite_index(workspace.menu_path) >= 0 :
               selected_folder_path(path) && favorite_index(path) >= 0;
  return saved ? T_files_favorites_remove : T_files_favorites_add;
}

bool files_folder_offered(enum FolderAction action) {
  if (!files || files->confirmation) return false;
  if (workspace.menu_trash)
    return action == (files->view == TRASH ? FOLDER_REFRESH : FOLDER_OPEN) || action == FOLDER_EMPTY_TRASH;
  if (!*workspace.menu_path || action == FOLDER_EMPTY_TRASH) return false;
  if (action == FOLDER_GIT_STATUS) return workspace.menu_path[0] == '/';
  if (workspace.menu_volume)
    return action == FOLDER_OPEN || action == FOLDER_TAB || action == FOLDER_REFRESH || action == FOLDER_COPY_PATH ||
           (action == FOLDER_UNMOUNT && removable_location(workspace.menu_path));
  if (action == FOLDER_UNMOUNT) return false;
  if (action == FOLDER_PARENT) return workspace.menu_path[0] == '/' && workspace.menu_path[1];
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
    [FOLDER_COPY_PATH]=FOLDER_MENU_CLIPBOARD,
    [FOLDER_DUPLICATE]=FOLDER_MENU_MORE,[FOLDER_SYMLINK]=FOLDER_MENU_MORE,
    [FOLDER_ZIP_PACK]=FOLDER_MENU_MORE,[FOLDER_FAVORITE]=FOLDER_MENU_MORE,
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
    if (tabs[i]->child > 0 && (tabs[i]->request == MOVE_ITEM || tabs[i]->request == BATCH_MOVE) &&
        tabs[i]->transfer_revision == clipboard_files.revision) return false;
  for (const struct Files *tab = closed_tabs; tab; tab = tab->closed_next)
    if ((tab->request == MOVE_ITEM || tab->request == BATCH_MOVE) &&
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
    return files->child<=0;
  case FOLDER_PASTE: case FOLDER_PASTE_KEEP_BOTH:
    return folder_can_paste(action == FOLDER_PASTE_KEEP_BOTH);
  case FOLDER_OPEN: case FOLDER_PARENT: case FOLDER_SEARCH: case FOLDER_NEW: case FOLDER_NEW_FILE:
  case FOLDER_GIT_STATUS:
  case FOLDER_INFO: case FOLDER_UNMOUNT: return files->child<=0;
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

static void start_batch_at_mount(enum Request request,const char *directory,const char *target,
                                 const struct Picked *items,uint64_t mount,bool keep_both) {
  const char *op;
  switch (request) {
  case BATCH_COPY: op = mount ? "copy-mounted-set" : keep_both ? "copy-keep-both-set" : "copy-set"; break;
  case BATCH_MOVE: op = keep_both ? "move-keep-both-set" : "move-set"; break;
  case BATCH_DROP: op = mount ? "drop-mounted-set" : "drop-set"; break;
  case BATCH_DUPLICATE: op = "duplicate-set"; break;
  case BATCH_SYMLINK: op = "symlink-set"; break;
  case BATCH_TRASH: op = "trash-set"; break;
  default: return;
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
  char *destination = target ? strdup(target) : NULL;
  if ((request != BATCH_COPY && !source) || (target && !destination)) {
    notify(T_files_io);
  } else if (run_request(request,"/opt/agenticos/agenticos",args)) {
    files->batch_source = source;
    files->batch_target = destination;
    files->batch_count = items->count;
    files->batch_selection = items == &files->picked;
    files->batch_on_mount = mount != 0;
    files->batch_report = false;
    return;
  }
  free(source);
  free(destination);
}

static void start_batch(enum Request request,const char *directory,const char *target,const struct Picked *items) {
  start_batch_at_mount(request,directory,target,items,0,false);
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

static void paste_into(const char *target,bool keep_both) {
  if (!keep_both) {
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
  files->transfer_revision = clipboard_files.revision;
  if (clipboard_files.group.count) {
    start_batch_at_mount(clipboard_files.cut ? BATCH_MOVE : BATCH_COPY,clipboard_files.path,target,
                         &clipboard_files.group,0,keep_both);
  } else if (keep_both) {
    const char *path = clipboard_files.path, *slash = strrchr(path,'/');
    if (!slash || !slash[1]) { notify(T_files_io); return; }
    char directory[PATH_MAX];
    snprintf(directory,sizeof directory,"%.*s",slash == path ? 1 : (int)(slash-path),path);
    char *name = clipboard_files.path+(slash-path)+1;
    const struct Picked item = {.names=&name,.count=1};
    start_batch_at_mount(clipboard_files.cut ? BATCH_MOVE : BATCH_COPY,directory,target,&item,0,true);
  } else {
    enum Request request = clipboard_files.cut ? MOVE_ITEM : COPY_ITEM;
    start(request,clipboard_files.cut ? "move" : "copy",clipboard_files.path,target);
  }
}

static void create_folder_sibling(const char *path, enum Request request) {
  const char *name = strrchr(path,'/');
  if (!name || !name[1]) return;
  char directory[PATH_MAX];
  snprintf(directory,sizeof directory,"%.*s",name == path ? 1 : (int)(name-path),path);
  char *item = (char *)name+1;
  const struct Picked selection = {.names=&item,.count=1};
  start_batch(request,directory,NULL,&selection);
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
  if (action == FOLDER_GIT_STATUS) { git_view_open(path); return; }
  if (action == FOLDER_REFRESH && (workspace.menu_shortcut || workspace.menu_volume)) {
    queue_folder_refresh(path,NULL);
    return;
  }
  if (workspace.menu_volume && action != FOLDER_COPY_PATH) {
    if (action == FOLDER_UNMOUNT) ask_unmount(find_volume(volumes.items,volumes.count,workspace.menu_volume,path));
    else open_volume(workspace.menu_volume,path,action == FOLDER_TAB);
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
    create_folder_sibling(path,action == FOLDER_SYMLINK ? BATCH_SYMLINK : BATCH_DUPLICATE);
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
  case FOLDER_PASTE: case FOLDER_PASTE_KEEP_BOTH:
    paste_into(path,action == FOLDER_PASTE_KEEP_BOTH);
    break;
  case FOLDER_TRASH:
    snprintf(files->selected_path,sizeof files->selected_path,"%s",path);
    files->transfer_revision = clipboard_files.revision;
    start(TRASH_ITEM,"trash",path,NULL);
    break;
  default: break;
  }
}

static const char *git_folder(char path[PATH_MAX]) {
  if (files->view == BROWSER && files->selection < 0 && !files->picked.count && *files->dir)
    return files->dir;
  if (selected_folder_path(path)) return path;
  if (files->view == SEARCH_RESULTS && one_selected() && files->selection < files->match_count &&
      files->matches[files->selection].kind == 'd') return files->matches[files->selection].path;
  return NULL;
}

bool files_can_transfer(enum FileAction action) {
  if (!files || files->confirmation || files->view == OPEN_WITH) return false;
  if (action == FILE_GIT_STATUS) {
    char path[PATH_MAX];
    return git_folder(path) != NULL;
  }
  if (action == FILE_UNDO_RENAME) return files->view == BROWSER && files->child <= 0 && *files->dir;
  if (files->view == IMAGE)
    return action == FILE_COPY && files->child <= 0 && files->preview_path && *files->preview_path;
  if (files->view == HEX_PREVIEW)
    return action == FILE_COPY && files->child <= 0 && files->hex.ready && files->hex.count && !files->hex.editing;
  if (files->view == PROPERTIES && files->info->comparison.open) {
    const struct TextComparison *text = text_comparison();
    return action == FILE_COPY && text && text->count && files->child <= 0;
  }
  if (action == FILE_RESTORE) return can_restore();
  if (files->view == PROPERTIES && files->info->checksum_open) return action == FILE_COPY && checksum_ready();
  if (files->view == SEARCH_RESULTS && (action == FILE_COPY || action == FILE_CUT))
    return one_selected() && files->selection < files->match_count &&
           (files->child <= 0 || files->request == SEARCH_FILES);
  if (action == FILE_NEW_FILE) return files->view == BROWSER && files->child <= 0 && *files->dir;
  if (action == FILE_SELECT_ALL)
    return files->child <= 0 && files->total &&
           (files->view == BROWSER || (files_in_trash() && workspace.trash_api == TRASH_MULTIPLE));
  if (action == FILE_RENAME)
    return files->view == BROWSER && files->child <= 0 && (files->picked.count > 1 || one_selected());
  if (action == FILE_FAVORITE) {
    char path[PATH_MAX];
    return favorite_available() && selected_folder_path(path);
  }
  if (action == FILE_INFO) {
    if (!one_selected()) return false;
    if (files->view == SEARCH_RESULTS)
      return files->selection < files->match_count && (files->child <= 0 || files->request == SEARCH_FILES);
    return files->child <= 0 && files->selection < files->count &&
           (files->view == BROWSER || files->view == TRASH);
  }
  if (action == FILE_TAGS) {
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
  return files->picked.count || files->selection >= 0;
}

void files_clear_transfer(void) {
  clipboard_clear_files();
}

void files_transfer(enum FileAction action) {
  if (!files_can_transfer(action)) return;
  if (action == FILE_GIT_STATUS) {
    char path[PATH_MAX];
    const char *directory = git_folder(path);
    if (directory) git_view_open(directory);
    return;
  }
  if (action == FILE_UNDO_RENAME) {
    start(RENAME_UNDO_STATUS,"rename-undo-status",files->dir,NULL);
    return;
  }
  if (files->view == IMAGE) {
    prepare_transfer(files->preview_path,files->preview_label,false);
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
  if (text_comparison()) {
    clipboard_copy(text_comparison()->patch);
    notify(T_files_diff_copied);
    return;
  }
  if (files->view == PROPERTIES && files->info->checksum_open) {
    clipboard_copy(files->info->checksum);
    notify(T_files_checksum_copied);
    return;
  }
  if (action == FILE_NEW_FILE) { begin_form(NEW_FILE); return; }
  if (action == FILE_SELECT_ALL) { select_names(NULL,NULL); return; }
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
    if (files->view == SEARCH_RESULTS) {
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
  if (action == FILE_PASTE || action == FILE_PASTE_KEEP_BOTH) {
    paste_into(files->dir,action == FILE_PASTE_KEEP_BOTH);
    return;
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
  return (struct ControlRect){left+38*index,45,34,30};
}
static struct ControlRect favorite_button(int w) { return (struct ControlRect){w-46,45,34,30}; }
static struct ControlRect hidden_button(int w,bool pinned) {
  return (struct ControlRect){w-(pinned ? 84 : 46),45,34,30};
}
static bool favorite_current(void) {
  return files->view == BROWSER && files->dir[1] && favorite_available() &&
         (!workspace.home || strcmp(files->dir,workspace.home));
}
static struct ControlRect location_button(int w,int left,bool pinned) {
  int start = left+38*NAV_BUTTONS+4;
  int end = w-(pinned ? 52 : 12);
  if (workspace.listing_api >= LISTING_VISIBILITY) end = hidden_button(w,pinned).x-6;
  return (struct ControlRect){start,45,end-start,30};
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
  if (!busy) control_row(field.x,field.y,field.w,field.h,false);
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
  linux_icon(IC_NEW,bar.editor.x+8,bar.editor.y+6,18,busy ? DIM : ACCENT,0);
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
static int transfer_x(int left, enum FileAction action) { return left+46*action; }
static struct ControlRect transfer_button(int left,enum FileAction action) {
  return (struct ControlRect){transfer_x(left,action),8,38,36};
}
static struct ControlRect refresh_button(int w) {
  return (struct ControlRect){w-50,8,38,36};
}
static struct ControlRect recent_navigation(int w) {
  int x = refresh_button(w).x-46;
  int first = transfer_x(content_left(w),FILE_PASTE)+46;
  return (struct ControlRect){x,8,x >= first ? 38 : 0,36};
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
    if (files->info->show_rank) {
      struct UsageRank *rank = files->info->rank;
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
         files->view == HEX_PREVIEW || files->view == PATH_LEVELS ||
         (files->view == PROPERTIES && !files->info->editing_mode && !files->info->checksum_open &&
          !files->info->comparison.open) ||
         files->view == ZIP_CONTENT || files->view == RENAME_RESULTS || files->view == SAVED_SEARCHES;
}
static bool tree_pane(int w) { return content_left(w) > 12 && (files->view == BROWSER || files->view == TRASH); }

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
  if (tree_pane(w) && hit(x,y,12,100,168,folder_rows(h).area.h)) {
    size_t last = scroll_last((size_t)sidebar_count(),(size_t)folder_rows(h).rows);
    workspace.tree_top = (int)scroll_step((size_t)workspace.tree_top,last,lines);
    scroll_bar_show(&workspace.tree_scroll,hal.millis());
    desktop_invalidate();
  } else {
    files_scroll(lines);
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
  if (hit(x,y,12,8,106,36)) search_action(SEARCH_BACK);
  else if (files->recent_results && control_contains(recent_clear_button(w),x,y)) {
    if (files->child <= 0) start(RECENT_CLEAR,"recent-clear","--yes",NULL);
  } else if (!files->recent_results && hit(x,y,w-146,8,134,36)) {
    if (files->child > 0 && !files->search_stopped) search_action(SEARCH_STAY);
    else if (files->child <= 0) files_find();
  } else if (!files->recent_results && !files->tag_search_results && control_contains(save_search_button(w),x,y)) {
    save_search_form();
  } else if (hit(x,y,12,h-45,88,36)) open_match(SEARCH_OPEN);
  else if (hit(x,y,106,h-45,166,36)) open_match(SEARCH_LOCATE);
  else if (control_contains(info_button(w,h),x,y)) files_show_info();
  else if (control_contains(zip_action_button(w,h),x,y)) selected_zip_action();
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
  if (hit(x,y,12,4,34,44)) { close_saved_searches(); return; }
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

static void activate_usage_item(const struct UsageRankItem *item) {
  if (files->child > 0) return;
  char path[PATH_MAX];
  if (!path_in(files->info->path,item->name,path,sizeof path)) return;
  if (item->kind == 'd') new_tab(path);
  else clipboard_copy(path);
}

static void tap_usage_rank(int x,int y,int w,int h) {
  struct UsageRank *rank = files->info->rank;
  struct ListView list = info_list(w,h);
  int row = list_view_hit(list,x,y);
  if (row < 0 || rank->top+row >= rank->count) return;
  const struct UsageRankItem *item = &rank->items[rank->top+row];
  if (item->kind != 'd' && !control_contains(rank_action(list_view_row(list,row)),x,y)) return;
  rank->selected = rank->top+row;
  activate_usage_item(item);
  desktop_invalidate();
}

static void select_usage_item(int step) {
  struct FileInfo *info = files->info;
  struct UsageRank *rank = info->rank;
  int row = rank->selected < 0 ? rank->top : rank->selected+step;
  if (row < 0 || row >= rank->count) return;
  rank->selected = row;
  if (row < rank->top) scroll_to((size_t)row);
  else if (info->visible && row-rank->top >= info->visible) scroll_to((size_t)(row-info->visible+1));
  desktop_invalidate();
}

static int empty_trash_width(void) { return label_button_width(tr(T_files_empty_trash),148); }

static struct ControlRect rename_mode_rect(int w,int mode) {
  int step = (w-36)/RENAME_MODES;
  return (struct ControlRect){18+mode*step,45,step-6,32};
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
      draft->focus = 0;
      input_caret_reset();
      notify(0);
      return;
    }
  files_focus_input(x,y+FILES_TAB_STRIP,w);
}

static struct ControlRect empty_trash_button(int w) {
  int width = empty_trash_width();
  return (struct ControlRect){w-114-width,8,width,36};
}

static struct ControlRect confirmation_box(int w,int h) {
  int width = w-36 < 484 ? w-36 : 484;
  return (struct ControlRect){(w-width)/2,(h-174)/2,width,174};
}

static struct ControlRect confirmation_choice(int w,int h,bool accept) {
  struct ControlRect box = confirmation_box(w,h);
  int action_width = files->confirmation == CONFIRM_UNMOUNT ? label_button_width(tr(T_files_unmount),132) :
                     files->confirmation == CONFIRM_MOUNT ? label_button_width(tr(T_files_mount),132) :
                     files->confirmation == CONFIRM_RENAME_UNDO ? label_button_width(tr(T_files_undo_rename),140) : empty_trash_width();
  int width = accept ? action_width : 106;
  int right = box.x+box.w-16;
  return (struct ControlRect){right-width-(accept ? 0 : action_width+8),box.y+120,width,36};
}

static void toggle_mode_cell(int index) {
  files->info->permission_focus = index;
  files->info->draft_mode ^= mode_bit(index);
  notify(0);
}

static void tap_permissions(int x,int y,int w,int h) {
  if (files->child > 0) return;
  if (hit(x,y,12,4,34,44) || control_contains(permission_footer(w,h,false),x,y)) {
    cancel_mode_edit();
  } else if (control_contains(permission_footer(w,h,true),x,y)) {
    apply_info_mode();
  } else {
    struct ControlRect grid = permission_grid(w);
    for (int index = 0; index < MODE_CELLS; ++index)
      if (control_contains(permission_cell(grid,index),x,y)) {
        toggle_mode_cell(index);
        break;
      }
  }
}

static bool transfer_active(void) {
  return files && files->child > 0 && transfer_request(files->request) && files->progress.total;
}

static struct ControlRect transfer_cancel_button(int w,int h) {
  return (struct ControlRect){w-120,h-44,104,34};
}

static void stop_transfer(void) {
  if (files->stream < 0 || files->progress.stopping) return;
  ssize_t sent;
  do sent = send(files->stream,"c",1,MSG_NOSIGNAL); while (sent < 0 && errno == EINTR);
  if (sent == 1) {
    files->progress.stopping = true;
    desktop_invalidate();
  }
}

void files_tap(int x, int y, int w, int h) {
  if (!files) return;
  if (files->view == PATH_LEVELS) {
    if (hit(x,y,12,4,34,44)) {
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
    if (hit(x,y,12,4,34,44)) close_tags();
    else for (int color = 0; color < TAG_COUNT; ++color) {
      if (control_contains(tag_button(w,color),x,y)) { choose_tag(color); break; }
    }
    return;
  }
  if (transfer_active() && control_contains(transfer_cancel_button(w,h),x,y)) {
    stop_transfer();
    return;
  }
  if (files->view == OPEN_WITH) {
    if (hit(x,y,12,4,34,44)) close_open_with();
    else for (int row = 0; row < files->chooser.count; ++row)
      if (control_contains(open_with_row(w,h,row),x,y)) { choose_handler(row); break; }
    return;
  }
  if (files->confirmation) {
    if (control_contains(confirmation_choice(w,h,false),x,y)) finish_confirmation(false);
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
    if (hit(x,y,12,4,34,44)) { back_from_zip(); return; }
    if (files->child > 0) return;
    if (!zip_list_ready()) {
      if (control_contains(zip_reload_button(w),x,y)) zip_list(0);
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
    if (files->info->editing_mode) tap_permissions(x,y,w,h);
    else if (hit(x,y,12,4,34,44)) back_from_properties();
    else if (text_comparison()) {
      if (files->request_cancelled) return;
      if (control_contains(text_diff_button(w),x,y)) {
        if (files->child > 0) {
          cancel_properties_request();
          notify(T_files_compare_cancelled);
        } else start_text_comparison();
      } else if (control_contains(text_diff_copy(w),x,y)) files_transfer(FILE_COPY);
    }
    else if (files->info->comparison.open) {
      if (files->request_cancelled) return;
      if (can_text_diff() && control_contains(text_diff_button(w),x,y)) start_text_comparison();
      else if (control_contains(checksum_button(w,h),x,y)) {
        if (files->child > 0) {
          cancel_properties_request();
          notify(T_files_compare_cancelled);
        } else start_comparison();
      } else if (files->child <= 0 && control_contains(compare_other_button(h),x,y))
        choose_comparison();
    } else if (files->info->checksum_open) {
      files->info->checksum_focus = checksum_ready() && control_contains(checksum_field(w),x,y);
      if (files->info->checksum_focus) input_caret_reset();
      else if (checksum_ready() && control_contains(checksum_copy_button(h),x,y)) files_transfer(FILE_COPY);
      else if (!files->request_cancelled && control_contains(checksum_button(w,h),x,y)) {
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
    else if (!files->info->trashed && hit(x,y,12,h-45,copy_path_width(),36))
      clipboard_copy(files->info->path);
    else if (can_measure_folder() && control_contains(measure_button(w,h),x,y)) {
      if (files->child > 0) cancel_properties_request();
      else if (files->info->rank && !files->info->show_rank) show_usage_rank(true);
      else measure_folder();
    } else if (can_compare() && control_contains(compare_button(w,h),x,y)) choose_comparison();
    else if (can_checksum() && control_contains(checksum_button(w,h),x,y)) start_checksum();
    else if (files->info->show_rank && files->child <= 0) tap_usage_rank(x,y,w,h);
    return;
  }
  if (files->view == SEARCH_RESULTS && (files->child <= 0 || files->request == SEARCH_FILES)) {
    search_tap(x,y,w,h);
    return;
  }
  if (preview_view()) {
    if (hit(x,y,12,8,108,36)) back_from_preview();
    else if (files->child > 0) return;
    else if (hit(x,y,preview_button_x(w,-1),8,preview_button_width(w),36)) step_preview(-1);
    else if (hit(x,y,preview_button_x(w,1),8,preview_button_width(w),36)) step_preview(1);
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
    else if (files->view == IMAGE && files->image.font.count &&
             control_contains(font_face_button(h,-1),x,y)) change_font_face(-1);
    else if (files->view == IMAGE && files->image.font.count &&
             control_contains(font_face_button(h,1),x,y)) change_font_face(1);
    else if (can_switch_hex(w,h) && control_contains(hex_switch_button(w,h),x,y)) start_hex_page(0,true);
    else if (can_edit_preview() && control_contains(text_edit_button(w,h),x,y)) {
      if (files->preview_line) text_editor_open_match(files->preview_path,files->search_query);
      else text_editor_open(files->preview_path);
    }
    else if (can_edit_preview() && !files->editor_session && terminal_can_open_tab() &&
             control_contains(terminal_edit_button(w,h),x,y))
      files->editor_session = terminal_open_editor(files->preview_path);
    else if (files->view == TEXT && files->text_scroll && control_contains(text_page_button(w,h,-1),x,y))
      files_key(KEY_PAGEUP,true);
    else if (files->view == TEXT && files->text_scroll < files->text_end && control_contains(text_page_button(w,h,1),x,y))
      files_key(KEY_PAGEDOWN,true);
    return;
  }
  if (files->child > 0) return;
  if (files->view != BROWSER && files->view != TRASH) {
    if (files->view == SEARCH_FORM && control_contains(saved_searches_button(),x,y)) {
      open_saved_searches();
    } else if (files->view == SEARCH_FORM && control_contains(tag_search_button(),x,y)) {
      files->tag_focus = -1;
      files->view = TAG_SEARCH;
      desktop_discard_input();
      notify(0);
    } else if (files->view == SEARCH_FORM && control_contains(search_mode_button(w,false),x,y)) {
      files->search_content_choice = false;
      desktop_invalidate();
    } else if (files->view == SEARCH_FORM && control_contains(search_mode_button(w,true),x,y)) {
      files->search_content_choice = true;
      desktop_invalidate();
    } else if (hit(x,y,18,114,112,36)) files_key(KEY_ESCAPE, true);
    else if (hit(x,y,138,114,112,36)) files_accept();
    else if (hit(x,y,18,64,w-36,38)) input_caret_reset();
    return;
  }
  int left = content_left(w);
  int footer = h - 45;
  bool trash = files->view == TRASH;
  if (!trash && *files->dir && workspace.listing_api >= LISTING_SORTED) {
    for (enum SortColumn column = SORT_NAME; column < SORT_COLUMNS; ++column) {
      if (!control_contains(sort_column(w,column),x,y)) continue;
      bool descending = column == files->order.column ? !files->order.descending : column != SORT_NAME;
      list_ordered(files->dir,0,(struct FileOrder){column,descending});
      return;
    }
  }
  struct ControlRect trash_target = trash_navigation(w,h);
  int trash_y = trash_target.y;
  int trash_action_x = left > 12 ? 12 : 146;
  int trash_action_y = left > 12 ? footer : trash_y;
  int navigation_width = trash_target.w;
  if (can_empty_trash() && control_contains(empty_trash_button(w),x,y)) {
    ask_empty_trash();
    return;
  }
  if (control_contains(trash_target,x,y)) { trash_page(0); return; }
  if (!trash && control_contains(recent_navigation(w),x,y)) { files_recent(); return; }
  if (!trash && hit(x,y,left>12?12:280,left>12?8:trash_y,navigation_width,36)) { files_find(); return; }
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
  if (files_can_transfer(FILE_TRASH) && hit(x,y,trash_action_x,trash_action_y,128,36)) {
    files_transfer(FILE_TRASH);
    return;
  }
  for (enum FileAction action = FILE_COPY; action <= FILE_PASTE; action++) {
    if (files_can_transfer(action) && control_contains(transfer_button(left,action),x,y)) {
      files_transfer(action);
      return;
    }
  }
  if (left > 12 && hit(x,y,12,100,148,folder_rows(h).area.h)) folder_tap(x,y,h);
  else if (trash && hit(x,y,left,8,108,36)) list(*files->dir ? files->dir : ".", 0);
  else if (control_contains(refresh_button(w),x,y)) {
    workspace.favorites_checked = false;
    tree_changed();
    if (trash || *files->dir) page(files->start); else list(".",0);
  }
  else if (trash && hit(x,y,left,footer,118,36)) restore_entry();
  else if (!trash && files->selection < 0 && !files->picked.count &&
           hit(x,y,left,footer,label_button_width(tr(T_files_new_file),116),36)) files_transfer(FILE_NEW_FILE);
  else if (!trash && hit(x,y,left,footer,88,36)) {
    if (one_selected()) open_entry_at(files->selection,false);
  }
  else if (!trash && files->picked.count > 1 && hit(x,y,left,footer,170,36)) files_transfer(FILE_RENAME);
  else if (!trash && hit(x,y,left+94,footer,94,36)) files_transfer(FILE_RENAME);
  else if (!trash && hit(x,y,left+194,footer,116,36)) begin_form(NEW_FOLDER);
  else if (control_contains(info_button(w,h),x,y)) files_show_info();
  else if (control_contains(zip_action_button(w,h),x,y)) selected_zip_action();
  else {
    struct ListView list = file_rows(w,h);
    int row = list_view_hit(list,x,y), index = files->top+row;
    if (row >= 0 && index < files->count) {
      uint64_t now = hal.millis();
      if (!trash && one_selected() && files->selection == index && files->last_pick && now-files->last_pick < 450)
        open_entry_at(index,false);
      else { pick_row(index,false); files->last_pick = now; }
    } else if (control_contains(list.area,x,y)) {
      clear_selection();
      notify(0);
    }
  }
}

static void key_permissions(unsigned key) {
  if (files->child > 0) return;
  struct FileInfo *info = files->info;
  int focus = info->permission_focus, step;
  switch (key) {
  case KEY_ESCAPE: case KEY_BACKSPACE: cancel_mode_edit(); return;
  case KEY_ENTER: case KEY_KP_ENTER: apply_info_mode(); return;
  case KEY_SPACE: toggle_mode_cell(focus < 0 ? 0 : focus); return;
  case KEY_TAB: case KEY_RIGHT: step = 1; break;
  case KEY_LEFT: step = -1; break;
  case KEY_DOWN: step = MODE_COLUMNS; break;
  case KEY_UP: step = -MODE_COLUMNS; break;
  default: return;
  }
  info->permission_focus = focus < 0 ? 0 : (focus+MODE_CELLS+step)%MODE_CELLS;
  desktop_invalidate();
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

bool files_key(unsigned key, bool down) {
  if (key == KEY_ESCAPE && transfer_active()) {
    if (down) stop_transfer();
    return true;
  }
  if (files && files->view == OPEN_WITH) return !down || key_open_with(key);
  if (files && files->view == PATH_LEVELS) {
    if (down) path_levels_key(key);
    return true;
  }
  if (files && (files->view == TAG_EDITOR || files->view == TAG_SEARCH)) {
    if (!down) return true;
    if (key == KEY_ESCAPE || key == KEY_BACKSPACE) close_tags();
    else if (key == KEY_ENTER || key == KEY_KP_ENTER) {
      if (files->tag_focus >= 0) choose_tag(files->tag_focus);
    } else if (key == KEY_UP || key == KEY_DOWN || key == KEY_LEFT || key == KEY_RIGHT || key == KEY_TAB) {
      int delta = key == KEY_UP ? -2 : key == KEY_DOWN ? 2 : key == KEY_LEFT ? -1 : 1;
      files->tag_focus = files->tag_focus < 0 ? 0 : (files->tag_focus+delta+TAG_COUNT)%TAG_COUNT;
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
      if (key == KEY_ESCAPE) finish_confirmation(false);
      else if (key == KEY_ENTER || key == KEY_KP_ENTER) finish_confirmation(files->confirm_accept);
      else if (key == KEY_TAB || key == KEY_LEFT || key == KEY_RIGHT) {
        files->confirm_accept = key == KEY_TAB ? !files->confirm_accept : key == KEY_RIGHT;
        desktop_invalidate();
      }
    }
    return true;
  }
  if (files && files->view == ZIP_CONTENT && down) {
    struct ZipView *zip = files->zip;
    if (key == KEY_ESCAPE || key == KEY_BACKSPACE || (key == KEY_SPACE && files->zip->quick_preview))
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
    if (files->info->editing_mode) key_permissions(key);
    else if (key == KEY_ESCAPE || key == KEY_BACKSPACE) back_from_properties();
    else if (text_comparison()) {
      struct TextComparison *text = text_comparison();
      if (key == KEY_F5) start_text_comparison();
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
      else if (files->child <= 0 && key == KEY_TAB) {
        files->info->comparison.choose_focus = !files->info->comparison.choose_focus;
        desktop_invalidate();
      } else if (files->child <= 0 && (key == KEY_ENTER || key == KEY_KP_ENTER) &&
                 files->info->comparison.choose_focus) choose_comparison();
      else if (key == KEY_F5 || key == KEY_ENTER || key == KEY_KP_ENTER) start_comparison();
    } else if (files->info->checksum_open) {
      if (key == KEY_F5) start_checksum();
    } else if (key == KEY_F7 && can_choose_default_app()) {
      start_open_with(files->info->path,files->info->name,true);
    } else if (key == KEY_F6 && can_compare()) {
      choose_comparison();
    } else if ((key == KEY_ENTER || key == KEY_KP_ENTER) && can_checksum()) {
      start_checksum();
    } else if (files->info->show_rank && (key == KEY_ENTER || key == KEY_KP_ENTER)) {
      const struct UsageRank *rank = files->info->rank;
      if (rank->selected >= rank->top && rank->selected-rank->top < files->info->visible)
        activate_usage_item(&rank->items[rank->selected]);
    } else if (files->info->show_rank && (key == KEY_UP || key == KEY_DOWN)) {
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
    else if (preview_view() && (key == KEY_LEFT || key == KEY_RIGHT))
      step_preview(key == KEY_LEFT ? -1 : 1);
    else if (files->view == IMAGE && files->image.font.count && (key == KEY_PAGEUP || key == KEY_PAGEDOWN))
      change_font_face(key == KEY_PAGEUP ? -1 : 1);
    else if (files->view == TEXT) {
      if (key == KEY_UP || key == KEY_PAGEUP) files_scroll(key == KEY_UP ? -1 : -11);
      if (key == KEY_DOWN || key == KEY_PAGEDOWN) files_scroll(key == KEY_DOWN ? 1 : 11);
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
    else if (key == KEY_PAGEUP || key == KEY_PAGEDOWN) files_scroll(key==KEY_PAGEUP?-files->visible:files->visible);
    else if (key == KEY_UP || key == KEY_DOWN) {
      int index = files->selection + (key==KEY_DOWN?1:-1);
      if (index >= 0 && index < files->match_count) select_row(index);
    }
    desktop_invalidate();
    return true;
  }
  if (key == KEY_ESCAPE) {
    if (files->view == LOCATION_FORM) {
      if (files->child > 0) {
        end_stream();
        kill(files->child,SIGTERM);
        files->request_cancelled = true;
      }
      desktop_discard_input();
      files->view = BROWSER;
      notify(0);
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
    if (key == KEY_ENTER || key == KEY_KP_ENTER) {
      if (trash) restore_entry();
      else if (one_selected()) open_entry_at(files->selection,false);
    }
    else if (!trash && key == KEY_SPACE && one_selected()) open_entry_at(files->selection,true);
    else if (!trash && key == KEY_DELETE) files_transfer(FILE_TRASH);
    else if (!trash && key == KEY_F2) files_transfer(FILE_RENAME);
    else if (key == KEY_BACKSPACE) { if (trash) list(*files->dir ? files->dir : ".", 0); else open_parent(files->dir); }
    else if (key == KEY_HOME) list(".", 0);
    else if (key == KEY_PAGEUP) files_scroll(-files->visible);
    else if (key == KEY_PAGEDOWN) files_scroll(files->visible);
    else if (key == KEY_UP || key == KEY_DOWN) {
      int index = files->selection + (key == KEY_DOWN ? 1 : -1);
      if (index >= 0 && index < files->count) {
        pick_row(index,false);
      }
    }
  } else return false;
  desktop_invalidate();
  return true;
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
  if (files->preview_w > 0 && room > 0 && (!font || image->font.outlines)) {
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
    unsigned count, alpha;
    uint64_t revision;
    if (dw == (int)image->width && dh == (int)image->height &&
        window_focus() == WIN_FILES && !linux_layer_info(&count,&alpha,&revision)) {
      linux_image_blit(x,y,dw,dh,image->pixels,image->width,false);
    } else {
      linux_blit_rgb(x,y,dw,dh,image->pixels,image->width,image->height);
    }
  }
  if (font && !files->notice) {
    char glyphs[64];
    snprintf(glyphs,sizeof glyphs,tr(T_files_font_glyphs),image->font.glyphs);
    int x = 18;
    if (image->font.count > 1) {
      for (int step = -1; step <= 1; step += 2)
        if (can_change_font_face(step))
          control_icon_action(font_face_button(h,step),step < 0 ? IC_BACK : IC_FORWARD,
                              step < 0 ? T_files_font_previous : T_files_font_next,false);
      char count[48];
      snprintf(count,sizeof count,"%u / %u",image->font.index+1,image->font.count);
      row_label(114,h-45,96,36,count,DIM,1,false);
      x = 216;
    }
    row_label(x,h-45,w-x-62,36,glyphs,DIM,1,false);
  } else if (!files->notice) {
    char dimensions[40];
    snprintf(dimensions,sizeof dimensions,"%u × %u",image->source_width,image->source_height);
    const char *caption = tr(T_files_image_dimensions);
    label(18,h-36,caption,DIM,1,w-18);
    label(30+text_width(caption),h-36,dimensions,INK,1,w-18);
  }
}

static void draw_preview_button(int w, int step) {
  if (files->selection < 0 || (preview_neighbor(step) < 0 && !preview_has_page(step))) return;
  int x = preview_button_x(w, step), width = preview_button_width(w);
  enum Icon icon = step < 0 ? IC_BACK : IC_FORWARD;
  if (width < 80) {
    control_icon_action((struct ControlRect){x,8,width,36},icon,
                        step < 0 ? T_files_preview_previous : T_files_preview_next,false);
  } else {
    control_action(x,8,width,icon,tr(step < 0 ? T_files_preview_previous : T_files_preview_next),false);
  }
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
    control_action(copy.x,copy.y,copy.w,IC_COPY,tr(T_clipboard_copy),false);
  }
  if (hex->ready && !hex->editing && files->child <= 0) {
    struct ControlRect jump = hex_jump_button(w,h);
    control_action(jump.x,jump.y,jump.w,IC_FORWARD,tr(T_files_hex_jump),false);
  }
  if (hex->stale && files->child <= 0) {
    struct ControlRect reload = hex_reload_button(h);
    control_action(reload.x,reload.y,reload.w,IC_RELOAD,tr(T_hardware_refresh),false);
  }
  for (int step=-1;step<=1;step+=2) {
    if (!can_change_hex_page(step)) continue;
    struct ControlRect button = hex_change_button(w,h,step);
    control_icon_action(button,step < 0 ? IC_UP : IC_DOWN,step < 0 ? T_previous : T_next,false);
  }
  if (files->notice) {
    int x = hex->stale ? 172 : hex->editing ? 18 : 252;
    label(x,h-36,tr(files->notice),DIM,1,w-120);
  }
}

static void draw_preview(int w, int h) {
  control_action(12,8,108,IC_BACK,tr(T_back),false);
  label(135,20,files->preview_label,INK,1,preview_button_x(w,-1)-10);
  if (files->child > 0) {
    linux_activity(w-38,15,ACCENT);
  } else {
    draw_preview_button(w,-1);
    draw_preview_button(w,1);
  }
  if (files->view == HEX_PREVIEW) { draw_hex_page(w,h); return; }
  if (files->view == IMAGE) {
    draw_image(w,h);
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
      int height = wrap(22,top-files->text_scroll,w-22,files->text,top,bottom,INK) + files->text_scroll;
      files->text_end = height > bottom ? height-bottom : 0;
      struct ControlRect previous = text_page_button(w,h,-1), next = text_page_button(w,h,1);
      if (can_edit_preview()) {
        struct ControlRect edit = text_edit_button(w,h);
        control_action(edit.x,edit.y,edit.w,IC_FILE,tr(T_text_edit),false);
        if (!files->editor_session && terminal_can_open_tab()) {
          struct ControlRect terminal = terminal_edit_button(w,h);
          control_face(terminal.x,terminal.y,terminal.w,terminal.h,false);
          linux_icon(IC_CONSOLE,terminal.x+11,terminal.y+8,20,INK,0);
        }
      }
      if (files->text_scroll) control_action(previous.x,previous.y,previous.w,IC_UP,tr(T_previous),false);
      if (files->text_scroll < files->text_end) control_action(next.x,next.y,next.w,IC_DOWN,tr(T_next),false);
    }
  }
  if (can_switch_hex(w,h)) {
    struct ControlRect hex = hex_switch_button(w,h);
    if (hex.w < 100) {
      control_face(hex.x,hex.y,hex.w,hex.h,false);
      linux_icon(IC_CONSOLE,hex.x+(hex.w-20)/2,hex.y+8,20,INK,0);
    } else control_action(hex.x,hex.y,hex.w,IC_CONSOLE,tr(T_files_hex_preview),false);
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
  if (workspace.tree_top > last) workspace.tree_top = last;
  for (int row = 0; row < list.rows && workspace.tree_top+row < total; row++) {
    int index = workspace.tree_top+row;
    struct ControlRect r = list_view_row(list,row);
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
    if (index < first_tree) {
      const struct Volume *volume = sidebar_volume(index);
      if (!volume) {
        if (pinned_rows && index == pinned_rows) rect(r.x+8,r.y,r.w-12,1,LINE);
        row_label(r.x+11,r.y,r.w-18,r.h,tr(index == pinned_rows ? T_files_locations : T_files_more_volumes),DIM,1,false);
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
  }
  scroll_bar_draw(folder_bar(list),&workspace.tree_scroll);
}

static void draw_info_row(struct ListView list, int index, unsigned key, const char *value) {
  int row = index-files->info->top;
  if (row < 0 || row >= list.rows) return;
  struct ControlRect r = list_view_row(list,row);
  list_view_row_draw(r,false,index%2!=0);
  int split = r.w*2/5;
  row_label(r.x+10,r.y,split-16,r.h,tr(key),DIM,1,false);
  row_label(r.x+split,r.y,r.w-split-10,r.h,value ? value : "—",INK,1,false);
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

static void draw_transfer_progress(int w,int h) {
  const struct FileTransferProgress *transfer = &files->progress;
  const struct ControlRect cancel = transfer_cancel_button(w,h);
  int x = (files->view == SEARCH_RESULTS || files->view == ZIP_CONTENT ? 12 : content_left(w))+4;
  int right = cancel.x-16, width = right-x;
  unsigned title = files->request == ZIP_PACK ?
    (transfer->stopping ? T_files_zip_stopping : T_files_zip_compressing) :
    files->request == ZIP_MEMBER ?
    (transfer->stopping ? T_files_transfer_stopping : T_files_zip_extracting) :
    transfer->stopping ? T_files_transfer_stopping :
    files->request == BATCH_DROP ? T_files_transfer_working :
    files->request == MOVE_ITEM || files->request == BATCH_MOVE ?
    T_files_transfer_moving : T_files_transfer_copying;
  uint64_t done = transfer->size ? transfer->copied : transfer->done;
  uint64_t total = transfer->size ? transfer->size : transfer->total;
  double fraction = (double)(done > total ? total : done)/(double)total;
  if (width > 0) {
    char size[48], status[180];
    format_compact_size(size,sizeof size,transfer->copied);
    label(x,h-63,tr(title),INK,1,right);
    if (transfer->size) {
      char target[48];
      format_compact_size(target,sizeof target,transfer->size);
      snprintf(status,sizeof status,"%s / %s  ·  %u%%",size,target,(unsigned)(fraction*100));
    } else snprintf(status,sizeof status,"%" PRIu64 " / %" PRIu64 "  ·  %s",transfer->done,transfer->total,size);
    label(x,h-43,status,DIM,1,right);
    rounded(x,h-19,width,7,3,LINE);
    int fill = (int)(fraction*width);
    if (fill > 0) rounded(x,h-19,fill,7,3,ACCENT);
  }
  if (!transfer->stopping) control_action(cancel.x,cancel.y,cancel.w,IC_CLOSE,tr(T_cancel_action),false);
  else linux_activity(cancel.x+cancel.w/2-10,cancel.y+7,ACCENT);
}

static void draw_sort_headers(int w) {
  static const unsigned captions[] = {T_files_name,T_files_size,T_files_info_modified};
  rect(content_left(w),DIRECTORY_TOP-1,w-content_left(w)-38,1,LINE);
  for (enum SortColumn column = SORT_NAME; column < SORT_COLUMNS; ++column) {
    struct ControlRect r = sort_column(w,column);
    int inset = sort_inset(column), right = r.x+r.w-8;
    int x = r.x+inset;
    bool selected = column == files->order.column;
    const char *caption = tr(captions[column]);
    if (selected) {
      int icon = x+text_width(caption)+5;
      if (icon > right-14) icon = right-14;
      right = icon-3;
      linux_icon(files->order.descending ? IC_DOWN : IC_UP,icon,r.y+8,14,ACCENT,0);
    }
    row_label(x,r.y,right-x,r.h,caption,selected ? ACCENT : DIM,1,false);
  }
}

static void draw_sort_entry(int w, int y, const struct Entry *entry) {
  char size[32];
  if (entry->kind == 'f') format_compact_size(size,sizeof size,entry->size);
  const char *values[] = {entry->label,entry->kind == 'f' ? size : "—",*entry->date ? entry->date : "—"};
  for (enum SortColumn column = SORT_NAME; column < SORT_COLUMNS; ++column) {
    struct ControlRect r = sort_column(w,column);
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

static void draw_zip(int w, int h) {
  struct ZipView *zip = files->zip;
  bool reload = !zip_list_ready() && files->child <= 0;
  control_detail_title(12,w-(reload || files->child > 0 ? 58 : 12),zip->name, T_back);
  if (files->child > 0) linux_activity(w-36,17,ACCENT);
  else if (reload) control_icon_action(zip_reload_button(w),IC_RELOAD,T_hardware_refresh,false);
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

static void draw_usage_rank(struct ListView list,int w) {
  const struct FileInfo *info = files->info;
  const struct UsageRank *rank = info->rank;
  uint64_t total = info->usage[USAGE_BYTES];
  char size[60], summary[144];
  format_compact_size(size,sizeof size,total);
  snprintf(summary,sizeof summary,"%s  %s",tr(T_files_info_total),size);
  label(12,55,summary,INK,1,w-12);
  label(12,84,tr(T_files_info_largest),DIM,1,w-134);
  if (rank->count) {
    char count[52];
    snprintf(count,sizeof count,"%d / %" PRIu64,rank->count,info->usage[USAGE_ITEMS]);
    label(w-142,84,count,DIM,1,w-37);
  } else {
    label(16,list.area.y+8,tr(T_files_empty),DIM,1,w-38);
  }
  for (int row = 0; row < list.rows && rank->top+row < rank->count; ++row) {
    struct ControlRect r = list_view_row(list,row);
    const struct UsageRankItem *item = &rank->items[rank->top+row];
    list_view_row_draw(r,rank->selected==rank->top+row,(rank->top+row)%2!=0);
    struct ControlRect action = rank_action(r);
    int number_x = action.x-122, bar_x = r.x+r.w/2;
    int bar_w = number_x-bar_x-10;
    bool folder = item->kind == 'd';
    linux_icon(folder ? IC_FOLDER : item->kind=='l' ? IC_LINK : IC_FILE,r.x+8,r.y+12,20,ACCENT,0);
    row_label(r.x+36,r.y,bar_x-r.x-42,r.h,item->label,INK,1,false);
    if (bar_w > 0) {
      int filled = total && item->bytes ? (int)((double)item->bytes/(double)total*bar_w) : 0;
      rounded(bar_x,r.y+19,bar_w,6,3,LINE);
      if (item->bytes) rounded(bar_x,r.y+19,filled ? filled : 1,6,3,ACCENT);
    }
    format_compact_size(size,sizeof size,item->bytes);
    row_label(number_x,r.y,116,r.h,size,INK,1,false);
    control_row(action.x,action.y,action.w,action.h,false);
    linux_icon(folder ? IC_FORWARD : IC_COPY,action.x+6,action.y+7,18,ACCENT,0);
  }
}

static void draw_permissions(int w,int h) {
  const struct FileInfo *info = files->info;
  const struct ControlRect grid = permission_grid(w);
  bool waiting = files->child > 0;
  control_detail_title(12,w-48,tr(T_files_permissions_edit), !waiting ? T_back : 0);
  if (waiting) linux_activity(w-36,17,ACCENT);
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
                status == T_files_checksum_mismatch ? 0xb14a43 : status == T_files_checksum_match ? ACCENT : DIM,1,false);
    struct ControlRect copy = checksum_copy_button(h);
    control_action(copy.x,copy.y,copy.w,IC_COPY,tr(T_files_checksum_copy),false);
  }
  struct ControlRect button = checksum_button(w,h);
  if (!files->request_cancelled)
    control_action(button.x,button.y,button.w,busy ? IC_CLOSE : IC_RELOAD,
                   tr(busy ? T_cancel_action : T_hardware_refresh),false);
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
  struct ListView list = comparison_table(w,h);
  tree->visible = list.rows;
  int last = max_top(tree->count,tree->visible);
  if (tree->top > last) tree->top = last;
  for (int i = 0; i < list.rows && tree->top+i < tree->count; ++i) {
    struct ControlRect row = list_view_row(list,i);
    int index = tree->top+i;
    const char *status = tr(directory_difference_title(tree->rows[index].kind));
    int status_width = row.w/3;
    list_view_row_draw(row,false,index%2 != 0);
    row_label(row.x+8,row.y,row.w-status_width-20,row.h,tree->rows[index].path,INK,1,false);
    row_label(row.x+row.w-status_width,row.y,status_width-8,row.h,status,DIM,1,false);
  }
  scroll_bar_draw(file_bar(w,h),&files->main_scroll);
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
  if (comparison->tree) draw_directory_comparison(w,h,first,busy,ready);
  else draw_regular_comparison(w,first,busy,ready);
  if (files->request_cancelled) return;
  if (!busy) {
    struct ControlRect choose = compare_other_button(h);
    unsigned title = comparison->tree ? T_files_compare_other_folder : T_files_compare_other;
    control_action(choose.x,choose.y,choose.w,IC_FOLDER,tr(title),comparison->choose_focus);
  }
  struct ControlRect action = checksum_button(w,h);
  control_action(action.x,action.y,action.w,busy ? IC_CLOSE : IC_RELOAD,
                 tr(busy ? T_cancel_action : T_hardware_refresh),!comparison->choose_focus && !busy);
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
    if (n >= 2 && line[0] == '+') { rect(r.x,r.y,r.w,r.h,0xe0f3e6); ink = 0x205636; }
    else if (n >= 2 && line[0] == '-') { rect(r.x,r.y,r.w,r.h,0xf9e3e3); ink = 0x8c3333; }
    else if (line[0] == '@') { rect(r.x,r.y,r.w,r.h,TINT); ink = ACCENT; }
    else list_view_row_draw(r,false,(i&1) == 0);
    row_label(r.x+7,r.y,r.w-14,r.h,line,ink,1,false);
    *end = saved;
  }
  scroll_bar_draw(file_bar(w,h),&files->main_scroll);
  if (text->truncated) row_label(16,h-33,w-32,28,tr(T_files_diff_truncated),DIM,1,false);
  else if (files->notice) row_label(16,h-33,w-32,28,tr(files->notice),DIM,1,false);
}

static void draw_properties(int w, int h) {
  struct FileInfo *info = files->info;
  if (info->comparison.text.open) { draw_text_comparison(w,h,&info->comparison.text); return; }
  if (info->comparison.open) { draw_comparison(w,h); return; }
  if (info->checksum_open) { draw_checksum(w,h); return; }
  if (info->editing_mode) { draw_permissions(w,h); return; }
  int right = w-(files->child > 0 ? 48 : 12);
  if (can_edit_info_mode()) {
    struct ControlRect edit = info_edit_button(w);
    control_action(edit.x,edit.y,edit.w,IC_LOCK,tr(T_files_permissions_edit),false);
    right = edit.x-8;
  }
  if (can_choose_default_app()) {
    struct ControlRect choice = default_app_button(w);
    control_action(choice.x,choice.y,choice.w,IC_APPS,tr(T_files_default_app),false);
    right = choice.x-8;
  }
  if (can_tag_properties()) {
    struct ControlRect tags = properties_tags_button(w);
    if (tags.w > 36) control_action(tags.x,tags.y,tags.w,IC_BOOKMARK,tr(T_files_tags),false);
    else {
      control_face(tags.x,tags.y,tags.w,tags.h,false);
      linux_icon(IC_BOOKMARK,tags.x+8,tags.y+8,20,ACCENT,0);
    }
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
      if (field == INFO_ALLOCATED && info->measured) {
        for (int i = 0; i < USAGE_FIELDS; ++i) {
          char result[60];
          if (i == USAGE_BYTES) format_info_size(result,sizeof result,info->usage[i]);
          else snprintf(result,sizeof result,"%" PRIu64,info->usage[i]);
          draw_info_row(list,index++,usage_fields[i],result);
        }
      }
    }
  }
  if (info->data) scroll_bar_draw(file_bar(w,h),&files->main_scroll);
  if (files->notice) label(12,h-69,tr(files->notice),INK,1,w-12);
  else if (info->show_rank && info->usage[USAGE_ERRORS]) {
    char errors[144];
    snprintf(errors,sizeof errors,"%s  %" PRIu64,tr(T_files_info_scan_errors),info->usage[USAGE_ERRORS]);
    label(12,h-69,errors,DIM,1,w-12);
  }
  if (!info->trashed) control_action(12,h-45,copy_path_width(),IC_COPY,tr(T_files_copy_path),false);
  if (can_measure_folder()) {
    struct ControlRect button = measure_button(w,h);
    unsigned caption = measure_caption();
    enum Icon icon = caption == T_cancel_action ? IC_CLOSE : caption == T_hardware_refresh ? IC_RELOAD : IC_USAGE;
    control_action(button.x,button.y,button.w,icon,tr(caption),false);
  } else if (can_checksum()) {
    struct ControlRect button = checksum_button(w,h);
    control_action(button.x,button.y,button.w,IC_CHECK,tr(T_files_checksum),false);
  }
  if (can_compare()) {
    struct ControlRect button = compare_button(w,h);
    control_action(button.x,button.y,button.w,IC_SEARCH,tr(compare_caption()),false);
  }
}

static void draw_info_button(int w, int h) {
  if (!files_can_transfer(FILE_INFO)) return;
  struct ControlRect button = info_button(w,h);
  control_action(button.x,button.y,button.w,IC_INFO,tr(T_files_info),false);
}

static void draw_zip_button(int w, int h) {
  if (!files_can_transfer(FILE_ZIP_PACK) && !files_can_transfer(FILE_ZIP_UNPACK)) return;
  struct ControlRect button = zip_action_button(w,h);
  control_face(button.x,button.y,button.w,button.h,false);
  if (files_can_transfer(FILE_ZIP_UNPACK))
    linux_icon(IC_INSTALL,button.x+(button.w-20)/2,button.y+(button.h-20)/2,20,ACCENT,0);
  else row_label(button.x,button.y,button.w,button.h,"ZIP",INK,1,true);
}

static void draw_batch_rename(int w,int h) {
  struct RenameDraft *draft = files->rename_draft;
  bool form = files->view == RENAME_FORM;
  char summary[160];
  row_label(18,9,w-66,28,tr(form ? T_files_batch_rename : T_files_batch_preview),INK,1,false);
  if (form) {
    static const unsigned captions[] = {T_files_rename_prefix,T_files_rename_suffix,T_files_rename_replace};
    for (int mode = 0; mode < RENAME_MODES; ++mode) {
      struct ControlRect button = rename_mode_rect(w,mode);
      bool selected = mode == (int)draft->mode;
      control_face(button.x,button.y,button.w,button.h,selected);
      row_label(button.x+6,button.y,button.w-12,button.h,tr(captions[mode]),selected ? PAPER : INK,1,true);
    }
    int fields = draft->mode == RENAME_REPLACE ? 2 : 1;
    for (int i = 0; i < fields; ++i) {
      struct ControlRect field = rename_field(w,i);
      unsigned hint = draft->mode == RENAME_REPLACE ? (i ? T_files_rename_with : T_files_rename_find) : T_files_rename_text;
      bool focus = window_focus() == WIN_FILES && draft->focus == i;
      row_label(field.x,field.y-24,field.w,22,tr(hint),DIM,1,false);
      control_field(field.x,field.y,field.w,field.h,focus);
      input_draw_line(field.x+8,field.y+10,field.x+field.w-8,draft->input[i],"",focus);
    }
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
                       entry->state == 'i' ? T_files_rename_invalid_name : entry->state == 'm' ? T_io_gone : T_files_rename;
      list_view_row_draw(row,false,(draft->top+i)%2 != 0);
      row_label(row.x+8,row.y,width-16,row.h,entry->old,INK,1,false);
      row_label(row.x+width+8,row.y,width-16,row.h,*entry->new ? entry->new : "—",INK,1,false);
      row_label(row.x+2*width,row.y,status-4,row.h,tr(state),entry->state == 'c' ? 0x9b2922 : DIM,1,true);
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
    unsigned mode = entry->content ? T_files_search_content_mode : T_files_search_name_mode;
    row_label(mode_start,row.y,mode_width-8,row.h,tr(mode),DIM,1,true);
  }
  scroll_bar_draw(file_bar(w,h),&files->main_scroll);
  if (files->notice) label(12,h-63,tr(files->notice),INK,1,w-12);
  else if (!busy && !saved->count) label(20,TOP+8,tr(T_files_saved_search_empty),DIM,1,w-12);
  if (!busy && saved->selected >= 0) {
    struct ControlRect remove = saved_search_action(w,h,false), open = saved_search_action(w,h,true);
    control_action(remove.x,remove.y,remove.w,IC_DELETE,tr(T_files_saved_search_remove),false);
    control_action(open.x,open.y,open.w,IC_OPEN,tr(T_open),true);
  }
}

static void draw_tags(int w) {
  bool editing = files->view == TAG_EDITOR;
  bool busy = files->child > 0;
  bool ready = !busy && (!editing || *files->tag_token);
  control_detail_title(12,w-(busy ? 48 : 12),tr(editing ? T_files_tags : T_files_tag_search), T_back);
  const char *item = editing ? files->preview_label : files->search_path ? files->search_folder : files->path_label;
  row_label(18,46,w-36,26,item,DIM,1,false);
  if (busy) linux_activity(w-36,17,ACCENT);
  for (int color = 0; color < TAG_COUNT; ++color) {
    struct ControlRect r = tag_button(w,color);
    bool selected = editing && (files->tag_mask & (1u<<color));
    if (files->tag_focus == color) rounded(r.x-2,r.y-2,r.w+4,r.h+4,9,ACCENT);
    control_row(r.x,r.y,r.w,r.h,selected);
    rounded(r.x+12,r.y+12,12,12,6,tag_colors[color].color);
    row_label(r.x+34,r.y,r.w-66,r.h,tr(tag_colors[color].title),ready ? INK : DIM,1,false);
    if (selected) linux_icon(IC_CHECK,r.x+r.w-27,r.y+9,18,ACCENT,0);
    else if (!editing) linux_icon(IC_FORWARD,r.x+r.w-26,r.y+10,16,DIM,0);
  }
  if (files->notice) label(18,252,tr(files->notice),INK,1,w-18);
}

static void files_draw_body(int w, int h, bool folder_menu) {
  if (!files) { label(18,20,tr(T_files_io),INK,1,w-18); return; }
  if (files->view == PATH_LEVELS) { draw_path_levels(w,h); return; }
  if (files->view == TAG_EDITOR || files->view == TAG_SEARCH) { draw_tags(w); return; }
  if (files->view == OPEN_WITH) { draw_open_with(w,h); return; }
  if (files->view == RENAME_FORM || files->view == RENAME_RESULTS) { draw_batch_rename(w,h); return; }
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
    control_action(12,8,106,IC_BACK,tr(T_back),false);
    if (files->recent_results) {
      struct ControlRect button = recent_clear_button(w);
      if (!busy) control_action(button.x,button.y,button.w,IC_DELETE,tr(T_files_recent_clear),false);
      label(12,52,tr(T_files_recent),INK,1,w-18);
    } else if (!busy) {
      control_action(w-146,8,134,IC_SEARCH,tr(T_files_search),false);
      if (*files->search_query && !files->tag_search_results) {
        struct ControlRect button = save_search_button(w);
        control_action(button.x,button.y,button.w,IC_BOOKMARK,tr(T_files_save_search),false);
      }
    }
    else if (files->request == SEARCH_FILES && !files->search_stopped)
      control_action(w-146,8,134,IC_CLOSE,tr(T_files_search_stop),false);
    if (!files->recent_results && files->search_path) {
      row_label(12,44,(w-30)/2,30,files->search_query,INK,1,false);
      row_label(w/2,44,w/2-12,30,files->search_folder,DIM,1,false);
    } else if (!files->recent_results) label(12,52,files->search_query,INK,1,w-18);
    struct ListView list = file_rows(w,h);
    files->visible = list.rows;
    int last = max_top(files->match_count,list.rows);
    if (files->top > last) files->top = last;
    int middle = w/2, footer = h-45;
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
      label(20,TOP+8,tr(files->recent_results ? T_files_recent_empty : files->search_content_results ?
                       T_files_search_content_empty : T_files_search_empty),DIM,1,w-12);
    if (files->selection >= 0) {
      control_action(12,footer,88,IC_OPEN,tr(T_open),true);
      control_action(106,footer,166,IC_FOLDER,tr(T_files_search_locate),false);
    }
    draw_info_button(w,h);
    draw_zip_button(w,h);
    char count[80];
    if (files->recent_results)
      snprintf(count,sizeof count,tr(T_files_recent_count),(unsigned)files->match_count);
    else snprintf(count,sizeof count,"%s %d",tr(T_files_search_matches),files->match_count);
    label(12,h-64,count,DIM,1,w-12);
    unsigned status = files->notice ? files->notice : files->search_stopped ? T_files_search_stopped :
                      files->search_timed_out ? T_files_search_timed_out :
                      files->search_limited ? T_files_search_limit : files->search_partial ?
                      (files->search_content_results ? T_files_search_content_partial : T_files_search_partial) : 0;
    if (status) label(25+text_width(count),h-64,tr(status),INK,1,w-12);
    if (busy && (files->request != SEARCH_FILES || !files->search_stopped)) linux_activity(w-175,15,ACCENT);
    return;
  }
  if (preview_view()) {
    draw_preview(w,h);
    return;
  }
  if (files->view != BROWSER && files->view != TRASH) {
    bool search = files->view == SEARCH_FORM;
    bool save_search = files->view == SAVE_SEARCH_FORM;
    bool location = files->view == LOCATION_FORM;
    unsigned caption = save_search ? T_files_save_search : location ? T_files_go_to_folder : files->view == NEW_FOLDER ? T_files_new :
                       files->view == NEW_FILE ? T_files_new_file : T_files_rename;
    unsigned placeholder = save_search ? T_files_saved_search_name : location ? T_files_folder_path : search ?
        (files->search_content_choice ? T_files_search_content : T_files_search_name) : T_files_name;
    const char *title = search ? (files->search_path ? files->search_folder : files->path_label) : tr(caption);
    row_label(18,16,w-36,34,title,INK,1,false);
    control_field(18,64,w-36,38,window_focus()==WIN_FILES && !busy);
    input_draw_line(26,75,w-28,files->input,tr(placeholder),window_focus()==WIN_FILES && !busy);
    if (!busy) {
      control_action(18,114,112,IC_CLOSE,tr(T_cancel_action),false);
      control_action(138,114,112,search ? IC_SEARCH : IC_CHECK,
                     tr(search ? T_files_search : save_search ? T_monitor_save : location ? T_open : T_files_confirm),true);
      if (search) {
        struct ControlRect names = search_mode_button(w,false), text = search_mode_button(w,true);
        control_action(names.x,names.y,names.w,IC_FILE,tr(T_files_search_name_mode),!files->search_content_choice);
        control_action(text.x,text.y,text.w,IC_SEARCH,tr(T_files_search_content_mode),files->search_content_choice);
        struct ControlRect saved = saved_searches_button();
        control_action(saved.x,saved.y,saved.w,IC_BOOKMARK,tr(T_files_saved_searches),false);
        struct ControlRect tags = tag_search_button();
        control_action(tags.x,tags.y,tags.w,IC_BOOKMARK,tr(T_files_tag_search),false);
      }
    }
  } else {
    int left = content_left(w);
    bool trash = files->view == TRASH;
    int footer = h - 45;
    struct ControlRect trash_target = trash_navigation(w,h);
    int trash_y = trash_target.y;
    int navigation_width = trash_target.w;
    if (left > 12) {
      rounded(8,4,176,h-12,12,NAV);
      rect(20,94,148,1,LINE);
      draw_folders(h,trash,folder_menu);
    }
    control_action(trash_target.x,trash_y,navigation_width,IC_DELETE,tr(T_files_trash),
                   folder_menu ? workspace.menu_trash : trash);
    if (!trash)
      control_action(left>12?12:280,left>12?8:trash_y,navigation_width,IC_SEARCH,tr(T_files_search),false);
    if (files_can_transfer(FILE_TRASH))
      control_action(left>12?12:146,left>12?footer:trash_y,128,IC_DELETE,tr(T_files_send_to_trash),false);
    if (trash && !busy) control_action(left,8,108,IC_BACK,tr(T_back),false);
    if (!busy) control_icon_action(refresh_button(w),IC_RELOAD,T_hardware_refresh,false);
    if (!trash && !busy) {
      struct ControlRect recent = recent_navigation(w);
      if (recent.w) control_icon_action(recent,IC_TIME,T_files_recent,false);
    }
    if (can_empty_trash()) {
      struct ControlRect button = empty_trash_button(w);
      control_action(button.x,button.y,button.w,IC_DELETE,tr(T_files_empty_trash),false);
    }
    const enum Icon icons[] = {IC_COPY, IC_CUT, IC_PASTE};
    const unsigned captions[] = {T_clipboard_copy, T_clipboard_cut, T_clipboard_paste};
    for (enum FileAction action = FILE_COPY; action <= FILE_PASTE; action++) {
      if (files_can_transfer(action))
        control_icon_action(transfer_button(left,action),icons[action],captions[action],false);
    }
    if (trash) {
      label(left+38,52,tr(T_files_name),DIM,1,w-194);
      row_label(w-198,45,154,26,tr(T_files_trash_date),DIM,1,true);
    } else {
      bool pin = favorite_current();
      const enum Icon icons[] = {IC_BACK,IC_FORWARD,IC_UP};
      const unsigned titles[] = {T_back,T_hint_forward,T_picker_parent};
      const bool enabled[] = {can_visit(-1),can_visit(1),!busy && files->dir[1]};
      for (enum NavigationButton button = NAV_BACK; button < NAV_BUTTONS; ++button) {
        struct ControlRect r = navigation_button(left,button);
        if (enabled[button]) control_row(r.x,r.y,r.w,r.h,false);
        linux_icon(icons[button],r.x+8,r.y+6,18,enabled[button] ? ACCENT : DIM,0);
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
        control_hint(r,T_picker_hidden);
      }
      if (workspace.listing_api >= LISTING_SORTED) draw_sort_headers(w);
    }
    struct ListView list = file_rows(w,h);
    files->visible = list.rows;
    if (files->top > last_row()) files->top = last_row();
    for (int row = 0; row < files->visible && files->top+row < files->count; row++) {
      int index = files->top + row;
      struct ControlRect r = list_view_row(list,row);
      const struct Entry *entry = &files->entries[index];
      bool selected = pick_index(&files->picked,entry->name) >= 0;
      list_view_row_draw(r,selected,(files->start+(size_t)index)%2 != 0);
      linux_icon(entry->kind=='d'?IC_FOLDER:entry->kind=='l'?IC_LINK:IC_FILE,left+8,r.y+5,22,ACCENT,0);
      if (trash) {
        row_label(left+38,r.y,w-left-244,ROW,entry->label,INK,1,false);
        char date[sizeof entry->date];
        snprintf(date,sizeof date,"%s",entry->date);
        if (strlen(date) == 19) date[10] = ' ';
        row_label(w-198,r.y,154,ROW,*entry->original ? date : tr(T_files_trash_unknown),DIM,1,true);
      } else if (workspace.listing_api >= LISTING_SORTED) draw_sort_entry(w,r.y,entry);
      else {
        row_label(left+38,r.y,w-left-164,ROW,entry->label,INK,1,false);
        if (entry->kind == 'f') {
          char size[32];
          format_compact_size(size,sizeof size,entry->size);
          row_label(w-132,r.y,88,ROW,size,DIM,1,true);
        }
      }
    }
    scroll_bar_draw(file_bar(w,h),&files->main_scroll);
    if (!files->count && !busy && (trash || *files->dir) && !files->notice)
      label(left+8,list.area.y+8,tr(trash?T_files_trash_empty:T_files_empty),DIM,1,w-12);
    if (!busy) {
      if (can_restore()) control_action(left,footer,118,IC_RESTORE,tr(T_files_restore),true);
      if (!trash && one_selected()) {
        control_action(left,footer,88,IC_OPEN,tr(T_open),true);
        control_action(left+94,footer,94,IC_NEW,tr(T_files_rename),false);
      }
      if (!trash && files->picked.count > 1)
        control_action(left,footer,170,IC_NEW,tr(T_files_batch_rename),false);
      if (!trash && *files->dir && files->selection < 0 && !files->picked.count)
        control_action(left,footer,label_button_width(tr(T_files_new_file),116),IC_FILE,tr(T_files_new_file),false);
      if (!trash && *files->dir) control_action(left+194,footer,116,IC_FOLDER,tr(T_files_new),false);
      draw_info_button(w,h);
      draw_zip_button(w,h);
    }
  }
  if (!busy && volumes.stream >= 0 && content_left(w) > 12 && (files->view == BROWSER || files->view == TRASH))
    linux_activity(151,20,ACCENT);
  if (busy) {
    if ((files->request == FOLDERS || files->request == FAVORITES) && content_left(w) > 12)
      linux_activity(151,20,ACCENT);
    else linux_activity(w-38,15,ACCENT);
    if (files->request == UNMOUNT_VOLUME || files->request == MOUNT_VOLUME)
      label(content_left(w)+2,h-footer_space(w)+6,
            tr(files->request == MOUNT_VOLUME ? T_files_mounting : T_files_unmounting),DIM,1,w-18);
    if (transfer_active()) draw_transfer_progress(w,h);
  } else if (files->notice) {
    bool listing = files->view == BROWSER || files->view == TRASH;
    label(listing?content_left(w)+2:18,h-(listing?footer_space(w)-6:64),tr(files->notice),INK,1,w-18);
  } else if (files->batch_report) {
    char report[192];
    unsigned caption = files->undo_rename_report ? T_files_undo_rename_result :
                       files->batch_error == T_files_transfer_cancelled ? T_files_batch_stopped : T_files_batch_result;
    snprintf(report,sizeof report,tr(caption),(unsigned)files->batch_done,(unsigned)files->batch_failed);
    int x = content_left(w)+2, y = h-footer_space(w)+6;
    label(x,y,report,INK,1,w-18);
    if (files->batch_error) label(x+text_width(report)+12,y,tr(files->batch_error),DIM,1,w-18);
  } else if (files->view == TRASH && files->trash_report) {
    char report[180];
    snprintf(report,sizeof report,"%s %" PRIu64 "  ·  %s %" PRIu64,
             tr(T_files_trash_removed),files->trash_removed,tr(T_files_trash_errors),files->trash_errors);
    label(content_left(w)+2,h-footer_space(w)+6,report,INK,1,w-18);
  } else if (files->view == TRASH && files->picked.count > 1) {
    char count[80];
    snprintf(count,sizeof count,tr(T_files_selected_count),(unsigned)files->picked.count);
    label(content_left(w)+2,h-footer_space(w)+6,count,INK,1,w-18);
  } else if (can_restore() && files->selection >= 0) {
    int x = content_left(w) + 2;
    label(x,h-footer_space(w)+6,files->entries[files->selection].original,DIM,1,w-18);
  } else if (files->view == BROWSER) {
    int x = content_left(w)+2, y = h-footer_space(w)+6;
    char count[80];
    if (files->picked.count > 1) {
      snprintf(count,sizeof count,tr(T_files_selected_count),(unsigned)files->picked.count);
      label(x,y,count,INK,1,w-18);
      x += text_width(count)+16;
    }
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
    bool unmount = files->confirmation == CONFIRM_UNMOUNT;
    bool mount = files->confirmation == CONFIRM_MOUNT;
    bool undo_rename = files->confirmation == CONFIRM_RENAME_UNDO;
    const char *title = tr(mount ? T_files_mount : unmount ? T_files_unmount :
                          undo_rename ? T_files_undo_rename : T_files_empty_trash);
    struct ControlRect box = confirmation_box(w,h);
    struct ControlRect cancel = confirmation_choice(w,h,false), accept = confirmation_choice(w,h,true);
    control_card(box.x,box.y,box.w,box.h);
    label(box.x+16,box.y+17,title,INK,2,box.x+box.w-16);
    if (unmount || mount) {
      const struct Volume *volume = mount ? find_volume(volumes.items,volumes.count,0,files->selected_path) : NULL;
      row_label(box.x+16,box.y+52,box.w-32,26,volume ? volume->label : files->selected_path,INK,1,false);
      row_label(box.x+16,box.y+78,box.w-32,26,tr(mount ? T_files_mount_prompt : T_files_unmount_prompt),DIM,1,false);
    } else if (undo_rename) {
      char detail[180];
      snprintf(detail,sizeof detail,tr(T_files_undo_rename_prompt),files->undo_rename_count);
      row_label(box.x+16,box.y+52,box.w-32,26,files->path_label,INK,1,false);
      row_label(box.x+16,box.y+78,box.w-32,26,detail,DIM,1,false);
    } else {
      wrap(box.x+16,box.y+60,box.x+box.w-16,tr(T_files_trash_warning),box.y+57,box.y+113,DIM);
    }
    control_action(cancel.x,cancel.y,cancel.w,IC_CLOSE,tr(T_cancel_action),!files->confirm_accept);
    control_action(accept.x,accept.y,accept.w,mount ? IC_ADD : unmount ? IC_EJECT :
                   undo_rename ? IC_RESTORE : IC_DELETE,title,files->confirm_accept);
  }
}

static struct TabStrip tabs_layout(int w) {
  return tab_strip_layout(w,content_left(w),tab_count,active_tab,&tab_start);
}

static int drag_row(int x, int y, int w, int h) {
  int row = list_view_hit(file_rows(w,h-FILES_TAB_STRIP),x,y-FILES_TAB_STRIP);
  int index = files->top+row;
  return row >= 0 && index < files->count ? index : -1;
}

bool files_drag_press(int x, int y, int w, int h) {
  if (!files || files->confirmation || files->view != BROWSER || files->child > 0 || !*files->dir) return false;
  int index = drag_row(x,y,w,h);
  if (index < 0) return false;
  transfer_drag.tab = files;
  transfer_drag.origin_x = x;
  transfer_drag.origin_y = y;
  snprintf(transfer_drag.name,sizeof transfer_drag.name,"%s",files->entries[index].name);
  return true;
}

bool files_drag_cancel(void) {
  if (!transfer_drag.tab) return false;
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
  *target = list_view_row(file_rows(w,body_h),index-files->top);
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
  struct ListView list = sidebar ? folder_rows(h-FILES_TAB_STRIP) : file_rows(w,h-FILES_TAB_STRIP);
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
    struct ListView list = sidebar ? folder_rows(h-FILES_TAB_STRIP) : file_rows(w,h-FILES_TAB_STRIP);
    size_t first = sidebar ? (size_t)workspace.tree_top : files->start+(size_t)files->top;
    size_t total = sidebar ? (size_t)sidebar_count() : files->total;
    size_t goal = scroll_step(first,scroll_last(total,(size_t)list.rows),transfer_drag.scroll_direction);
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
  if (tab->view == ZIP_CONTENT) return tab->zip->name;
  if (tab->view == SEARCH_RESULTS && tab->recent_results) return tr(T_files_recent);
  if (tab->view == SEARCH_RESULTS && *tab->saved_search_name) return tab->saved_search_name;
  if (!*tab->path_label) return tr(T_files_new_tab);
  if (tab->view == TRASH || (tab->view == PROPERTIES && tab->info_return == TRASH)) return tr(T_files_trash);
  if (!strcmp(tab->path_label,"/")) return tr(T_files_root);
  const char *end = strrchr(tab->path_label,'/');
  return end ? end+1 : tab->path_label;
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
    int end = r.x+r.w-(tab_count>1 ? 30 : 8);
    if (index != active_tab && tabs[index]->child > 0) {
      linux_activity(r.x+5,r.y+5,ACCENT);
      row_label(r.x+29,r.y,end-r.x-29,r.h,tab_label(tabs[index]),INK,1,false);
    } else {
      row_label(r.x+8,r.y,end-r.x-8,r.h,tab_label(tabs[index]),INK,1,false);
    }
    if (tab_count>1) {
      linux_icon(IC_CLOSE,r.x+r.w-24,r.y+7,16,DIM,0);
      control_hint((struct ControlRect){r.x+r.w-28,r.y,28,r.h},T_hint_close_tab);
    }
  }
  if (tab_count < FILE_TABS) { tab_icon(strip.add,IC_ADD); control_hint(strip.add,T_files_new_tab); }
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
  if (control_contains(strip.add,x,y) && tab_count < FILE_TABS) {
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
      if (tab_count>1 && x >= r.x+r.w-28) close_tab(index);
      else select_tab(index);
      return;
    }
  }
}

bool files_tab_key(unsigned key, bool down, bool reverse) {
  if (key != KEY_T && key != KEY_W && key != KEY_TAB) return false;
  if (!files || !down) return true;
  if (key == KEY_T) new_tab(*files->dir ? files->dir : ".");
  if (key == KEY_W) close_tab(active_tab);
  if (key == KEY_TAB) select_tab((active_tab+tab_count+(reverse ? -1 : 1))%tab_count);
  return true;
}
