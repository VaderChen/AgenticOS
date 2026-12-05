#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
enum { TERMINAL_TAB_STRIP = 38, TERMINAL_TABS = 8, TERMINAL_POLL_FDS = TERMINAL_TABS+1 };
struct pollfd;
int terminal_fd(bool vault);
size_t terminal_waiters(struct pollfd *waiters);
bool terminal_reap_pending(void);
void terminal_open(bool vault, const char *request);
bool terminal_can_open_tab(void);
void terminal_open_directory(const char *directory);
uint64_t terminal_open_editor(const char *file);
bool terminal_editor_running(uint64_t session);
void terminal_close(bool vault), terminal_poll(void);
void terminal_draw(bool vault, int w, int h);
void terminal_scroll(bool vault, int delta), terminal_interrupt(bool vault);
void terminal_key(unsigned key, bool shift, bool control, bool alt);
bool terminal_tab_key(unsigned key, bool open_close, bool switch_tab);
bool terminal_tab_tap(int x, int y, int width);
void terminal_find_open(void), terminal_find_close(void), terminal_find_move(int direction);
char *terminal_find_editor(void);
bool terminal_find_tap(int x, int y, int width, int height);
bool terminal_find_field(int x, int y, int width, int height);
void terminal_bytes(bool vault, const char *s);
void terminal_select(int x, int y, int height);
bool terminal_select_motion(int x, int y, bool down);
bool terminal_has_selection(void);
bool terminal_copy_selection(char *text, size_t capacity);
