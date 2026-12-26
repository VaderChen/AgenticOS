#pragma once
#include "../display/display-cursor.h"
enum CursorShape files_drag_cursor(void);
enum CursorShape files_cursor_at(int x,int y,int w,int h);
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum FileAction { FILE_COPY, FILE_CUT, FILE_PASTE, FILE_PASTE_KEEP_BOTH, FILE_DUPLICATE, FILE_SYMLINK, FILE_INFO, FILE_ZIP_PACK, FILE_ZIP_UNPACK,
                  FILE_TRASH, FILE_SELECT_ALL, FILE_SELECT_INVERT, FILE_SELECT_NONE, FILE_RENAME, FILE_NEW_FILE, FILE_TAGS,
                  FILE_UNDO_RENAME, FILE_REDO_RENAME, FILE_FAVORITE, FILE_RESTORE, FILE_OPEN_WITH,
                  FILE_GIT_STATUS, FILE_SVN, FILE_PRINT, FILE_GROUP_SELECTION, FILE_SHOW_LINK_TARGET, FILE_RESTORE_TO,
                  FILE_COPY_TO, FILE_MOVE_TO, FILE_PASTE_LINK, FILE_CREATE_MANIFEST, FILE_OPEN_ENTRY, FILE_PREVIEW_ENTRY, FILE_SELECT_FILES, FILE_SELECT_FOLDERS, FILE_SELECT_HIDDEN, FILE_SELECT_TODAY, FILE_SELECT_YESTERDAY, FILE_SELECT_THIS_WEEK, FILE_SELECT_LAST_WEEK, FILE_SELECT_THIS_MONTH, FILE_SELECT_LAST_MONTH, FILE_SELECT_EMPTY, FILE_SELECT_NOEXT, FILE_SELECT_LINKS,
                  FILE_SELECT_NEWER, FILE_SELECT_OLDER, FILE_SELECT_LARGER, FILE_SELECT_SMALLER, FILE_SELECT_DAY, FILE_SELECT_CATEGORY, FILE_SELECT_SIZE, FILE_SELECT_STEM, FILE_SELECT_EXTENSION, FILE_OPEN_FOLDER_TAB, FILE_ACTIONS };
enum FolderAction { FOLDER_OPEN, FOLDER_TAB, FOLDER_PARENT, FOLDER_TERMINAL, FOLDER_SEARCH, FOLDER_TOGGLE, FOLDER_REFRESH,
                    FOLDER_NEW, FOLDER_NEW_FILE, FOLDER_RENAME, FOLDER_CUT, FOLDER_COPY, FOLDER_PASTE,
                    FOLDER_PASTE_KEEP_BOTH, FOLDER_PASTE_LINK, FOLDER_COPY_TO, FOLDER_MOVE_TO, FOLDER_DUPLICATE, FOLDER_SYMLINK, FOLDER_COPY_PATH,
                    FOLDER_INFO, FOLDER_GIT_STATUS, FOLDER_SVN, FOLDER_ZIP_PACK, FOLDER_FAVORITE, FOLDER_TRASH, FOLDER_EMPTY_TRASH,
                    FOLDER_VOLUME_USERS, FOLDER_UNMOUNT,
                    FOLDER_ACTIONS };
enum FolderMenuGroup { FOLDER_MENU_DIRECT, FOLDER_MENU_NAVIGATE, FOLDER_MENU_CREATE,
                       FOLDER_MENU_CLIPBOARD, FOLDER_MENU_MORE, FOLDER_MENU_TRANSFER, FOLDER_MENU_GROUPS };
struct FolderMenuEntry { enum FolderAction action; enum FolderMenuGroup group; };
struct FolderMenu {
  struct FolderMenuEntry rows[FOLDER_ACTIONS];
  enum FolderAction actions[FOLDER_MENU_GROUPS][FOLDER_ACTIONS];
  int count, group_count[FOLDER_MENU_GROUPS];
};
struct ControlRect;
enum { FILES_TAB_STRIP = 38, FILE_TABS = 8 };
enum FileTabAction { FILE_TAB_DUPLICATE, FILE_TAB_CLOSE, FILE_TAB_CLOSE_OTHERS, FILE_TAB_CLOSE_LEFT,
                     FILE_TAB_CLOSE_RIGHT, FILE_TAB_REOPEN, FILE_TAB_PIN, FILE_TAB_MOVE_LEFT, FILE_TAB_MOVE_RIGHT,
                     FILE_TAB_MOVE_FIRST, FILE_TAB_MOVE_LAST, FILE_TAB_ACTIONS };
enum { FILE_LAYOUT_LIMIT = 6 + FILE_TABS * (7 + 4095) };
void files_open(void);
void files_open_trash(void);
bool files_open_default_settings(void);
bool files_open_target(const char *path,bool folder);
bool files_reveal(const char *path);
bool files_reader_supported(const char *path);
bool files_open_preview(const char *path);
void files_open_directory(const char *path);
int files_reader_fd(unsigned slot);
void files_reader_close(unsigned id);
void files_reader_scroll(unsigned id,int lines,bool zoom);
void files_reader_draw(unsigned id,int w,int h);
void files_reader_tap(unsigned id,int x,int y,int h);
bool files_reader_key(unsigned id,unsigned key,bool down,bool shift);
void files_open_image(const char *path);
void files_open_mount(const char *id, bool analyze);
bool files_can_unmount(const char *path);
void files_confirm_unmount(const char *id,const char *path);
void files_close(void);
int files_fd(void);
int files_background_fd(void);
bool files_background_pending(void);
void files_background_poll(void);
int files_thumbnail_fd(void);
bool files_thumbnail_pending(void);
int files_layout_fd(void);
bool files_layout_pending(void);
void files_layout_action(bool save);
void files_layout_poll(void);
int files_watch_fd(void);
void files_watch_poll(void);
bool files_image_visible(void);
void files_poll(void);
void files_draw(int w, int h, bool folder_menu);
void files_tap(int x, int y, int w, int h);
void files_window_tap(int x, int y, int w, int h);
bool files_selection_tap(int x, int y, int w, int h, bool toggle, bool range);
bool files_drag_press(int x, int y, int w, int h);
bool files_drag_motion(int x, int y, int w, int h, bool down, bool copy);
bool files_drag_cancel(void);
bool files_fit_columns(int width,bool reset);
void files_drag_copy(bool copy);
bool files_open_folder_tab(bool down);
bool files_tab_key(unsigned key, bool down, bool reverse);
bool files_reorder_tab(int from, int to);
bool files_apply_tab_action(enum FileTabAction action, int index);
int files_tab_history_rows(void);
const char *files_tab_history_label(int row);
size_t files_closed_tabs_status(char *reply,size_t capacity);
bool files_tab_context_hit(int x, int y, int width);
bool files_tab_context_anchor(int width, struct ControlRect *anchor);
bool files_tab_context_pinned(void);
bool files_tab_context_can(enum FileTabAction action);
void files_tab_context_run(enum FileTabAction action);
bool files_set_sidebar_width(int width);
size_t files_focus_relative(const char *selector,char *out,size_t capacity);
size_t files_tab_by_id(char action,int position,const char *id,char *out,size_t capacity);
size_t files_tabs_status(char *reply, size_t capacity, int version);
enum FilePresentation { FILE_LIST_VIEW, FILE_LARGE_ICONS, FILE_SMALL_ICONS };
bool files_set_presentation(enum FilePresentation mode);
bool files_set_icon_view(bool icons);
size_t files_layout_snapshot(unsigned char *data, size_t capacity);
unsigned char files_layout_restore(const unsigned char *data, size_t size);
size_t files_selected_page(unsigned offset, char *reply, size_t capacity);
size_t files_selection_request(const char *action, char *reply, size_t capacity);
bool files_navigation_key(unsigned key, bool down, bool alt, bool command);
bool files_key(unsigned key, bool down);
bool files_key_modified(unsigned key, bool down, bool extend);
bool files_sidebar_focused(int width);
bool files_sidebar_focus_rect(int width, int height, struct ControlRect *rect);
bool files_sidebar_key(unsigned key, bool down, int width, int height);
void files_sidebar_action(enum FolderAction action, int width, int height);
void files_scroll(int lines);
void files_scroll_at(int x, int y, int w, int h, int lines);
bool files_scroll_motion(int y, bool down, int w, int h);
void files_scroll_hover(int x, int y, int w, int h);
void files_scroll_tick(uint64_t now);
char *files_editor(void);
bool files_focus_input(int x, int y, int w);
bool files_editor_tab(bool down,bool reverse);
void files_accept(void);
bool files_context(int x, int y, int w, int h);
bool files_in_trash(void);
bool files_folder_context(int x, int y, int w, int h, int *sidebar_right);
bool files_folder_offered(enum FolderAction action);
void files_folder_menu(struct FolderMenu *menu);
bool files_folder_can(enum FolderAction action);
void files_folder_action(enum FolderAction action);
const char *files_folder_label(void);
const char *files_folder_path(void);
bool files_folder_expanded(void);
unsigned files_favorite_caption(bool folder);
bool files_can_transfer(enum FileAction action);
void files_transfer(enum FileAction action);
void files_transfers_draw(int w,int h);
void files_transfers_tap(int x,int y,int w,int h);
void files_transfers_scroll(int lines,int w,int h);
void files_transfers_hover(int x,int y,int w,int h);
bool files_transfers_motion(int y,bool down,int w,int h);
void files_transfers_tick(uint64_t now);
void files_transfers_close(void);
bool files_transfers_key(unsigned key,bool down,int w,int h);
enum { FILE_TRANSFERS_REPLY_LIMIT = 16384 };
size_t files_transfers_status(uint64_t offset,char *out,size_t capacity);
unsigned char files_transfers_control(uint64_t id,char action);
void files_clear_transfer(void);
void files_find(void);
bool files_search_shortcut(unsigned key,bool down);
void files_find_content(void);
void files_recent(void);
void files_toggle_hidden(void);
void files_location_open(void);
bool files_prefix_open(void);
void files_show_info(void);
void files_text_saved(const char *path);
void files_text_created(const char *path);
const char *files_share_source(unsigned id);
int files_share_selection(const char **dir,const char *const **names);
void files_share_cursor(enum CursorShape cursor);
