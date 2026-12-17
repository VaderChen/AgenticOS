#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
enum { TERMINAL_TAB_STRIP = 38, TERMINAL_CONTENT_TOP = TERMINAL_TAB_STRIP + 46,
       TERMINAL_TABS = 8, TERMINAL_PANES = 2,
       TERMINAL_POLL_FDS = TERMINAL_TABS * TERMINAL_PANES + 4, TERMINAL_TABS_REPLY = 1280,
       TERMINAL_TAB_LAYOUT_LIMIT = 6 + 102 + TERMINAL_PANES * 4098,
       TERMINAL_LAYOUT_LIMIT = 6 + TERMINAL_TABS * (TERMINAL_TAB_LAYOUT_LIMIT - 6) };
struct pollfd;
int terminal_fd(bool vault);
size_t terminal_waiters(struct pollfd *waiters);
bool terminal_reap_pending(void);
void terminal_open(bool vault, const char *request);
unsigned char terminal_open_draft(const char *draft, size_t size);
bool terminal_install_office(void);
enum AirDropAction { DROP_FILES, DROP_CLIPBOARD, DROP_RECEIVE, DROP_CHECK };
bool terminal_airdrop(const char *directory,const char *const *names,int count,enum AirDropAction action);
bool terminal_can_open_tab(void);
void terminal_open_directory(const char *directory);
uint64_t terminal_open_editor(const char *file);
bool terminal_editor_running(uint64_t session);
void terminal_close(bool vault);
void terminal_poll(const struct pollfd *waiters, size_t count, uint64_t now);
bool terminal_repaint_pending(void);
void terminal_flush_repaint(void);
void terminal_draw(bool vault, int w, int h);
void terminal_scroll(bool vault, int delta), terminal_interrupt(bool vault);
enum TerminalTool { TERMINAL_SCROLL_DOWN, TERMINAL_SCROLL_UP, TERMINAL_COPY_OR_INTERRUPT,
                    TERMINAL_KEYBOARD, TERMINAL_TOOLS_END };
enum TerminalTool terminal_tool_at(int x,int y,int w);
void terminal_scroll_at(int x, int y, int width, int height, int delta);
bool terminal_scroll_press(int x,int y,int w,int h);
bool terminal_scroll_motion(int y,int w,int h,bool down);
void terminal_scroll_cancel(void);
void terminal_scroll_hover(int x,int y,int w,int h);
void terminal_scroll_tick(uint64_t now);
enum TerminalMarkAction { TERMINAL_MARK_TOGGLE, TERMINAL_MARK_PREVIOUS, TERMINAL_MARK_NEXT,
                          TERMINAL_MARK_CLEAR, TERMINAL_MARK_ACTIONS };
bool terminal_mark_can(enum TerminalMarkAction action);
bool terminal_mark_is_manual(void);
void terminal_mark_action(enum TerminalMarkAction action);
bool terminal_mark_key(unsigned key);
enum TerminalClearAction { TERMINAL_CLEAR_SCREEN, TERMINAL_CLEAR_SCROLLBACK,
                           TERMINAL_CLEAR_ALL, TERMINAL_CLEAR_ACTIONS };
bool terminal_clear_can(enum TerminalClearAction action);
void terminal_clear_output(enum TerminalClearAction action);
bool terminal_application_keypad(void);
void terminal_key(unsigned key, bool shift, bool control, bool alt);
enum TerminalFontAction { TERMINAL_FONT_SMALLER, TERMINAL_FONT_NORMAL, TERMINAL_FONT_LARGER, TERMINAL_FONT_ACTIONS };
bool terminal_font_can(enum TerminalFontAction action);
void terminal_font_change(enum TerminalFontAction action);
bool terminal_font_key(unsigned key,bool shift);
bool terminal_font_wheel(int x,int y,int w,int h,int lines);
bool terminal_font_hit(int x,int y,int w);
unsigned char terminal_focus_tab(unsigned id,unsigned pane);
unsigned char terminal_focus_relative(const char *selector,unsigned pane);
unsigned char terminal_place_tab(unsigned id,unsigned position);
bool terminal_can_move_tab(unsigned id,bool right);
unsigned char terminal_move_tab(unsigned id,bool right);
bool terminal_move_tab_key(unsigned key);
bool terminal_tab_key(unsigned key, bool open_close, bool switch_tab);
bool terminal_tab_tap(int x, int y, int width);
unsigned terminal_tab_context(int x, int y, int width);
unsigned char terminal_reopen_last_tab(void);
size_t terminal_tabs_status(char *reply,size_t capacity,bool include_recently_closed);
size_t terminal_layout_snapshot(unsigned char *data,size_t capacity);
unsigned char terminal_layout_restore(const unsigned char *data,size_t size);
bool terminal_layout_available(void);
void terminal_layout_action(bool save);
void terminal_rename_open(void), terminal_rename_cancel(void);
bool terminal_rename_accept(void);
char *terminal_rename_editor(void), *terminal_input_editor(void);
bool terminal_rename_tap(int x,int y,int width);
bool terminal_rename_field(int x,int y,int width);
bool terminal_pane_key(unsigned key, bool shift);
enum TerminalPaneAction { TERMINAL_PANE_ZOOM, TERMINAL_PANE_RESTORE, TERMINAL_PANE_SWAP, TERMINAL_PANE_MOVE };
bool terminal_pane_split(void), terminal_pane_zoomed(void);
bool terminal_pane_menu_hit(int x,int y,int width);
unsigned char terminal_pane_action(enum TerminalPaneAction action,unsigned target_id);
bool terminal_pane_focus_at(int x, int y, int width, int height);
bool terminal_body_tap(int x, int y, int width, int height);
bool terminal_body_motion(int x, int y, int width, int height, bool down);
bool terminal_can_use_directory(void);
bool terminal_working_directory(char *path, size_t capacity);
void terminal_directory_action(bool duplicate);
bool terminal_directory_tap(int x, int y, int width);
void terminal_find_toggle_word(void);
void terminal_find_open(void), terminal_find_close(void), terminal_find_move(int direction);
char *terminal_find_editor(void);
bool terminal_find_tap(int x, int y, int width);
bool terminal_find_field(int x, int y, int width);
void terminal_bytes(bool vault, const char *s);
void terminal_paste(const char *text);
void terminal_select(int x, int y, int height);
bool terminal_select_motion(int x, int y, bool down);
bool terminal_has_selection(void);
bool terminal_share_selection(char *out,size_t capacity);
bool terminal_copy_selection(char *text, size_t capacity);
bool terminal_can_export(bool selection);
void terminal_export(bool selection);
bool terminal_export_tap(int x, int y, int width);

void terminal_agent_close(void);
void terminal_agent_retry(void);
bool terminal_agent_link_at(int x,int y,bool open);
bool terminal_agent_copy_link(bool copy);
bool terminal_agent_copied(void);
bool terminal_agent_copy_shortcut(void);
unsigned terminal_agent_notice(void);
bool terminal_agent_cursor(int *x,int *y,int *height);
bool terminal_agent_root(void);
bool terminal_agent_draw(const char *id,int w,int h,int top);
void terminal_agent_key(unsigned key,bool shift,bool control,bool alt);
void terminal_agent_scroll(int delta);
void terminal_agent_text(const char *text,bool paste);
void terminal_agent_login(const char *id);

enum TerminalBarAction { BAR_IGNORE, BAR_HANDLED, BAR_DO_COPY, BAR_DO_PASTE };
enum TerminalBarAction terminal_bar_tap(int x,int y,int w);
bool terminal_settings_hit(int x,int y,int w);
