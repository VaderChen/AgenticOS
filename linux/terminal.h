#pragma once
#include <stdbool.h>
#include <stddef.h>
int terminal_fd(bool vault);
void terminal_open(bool vault, const char *request);
void terminal_close(bool vault), terminal_poll(void);
void terminal_draw(bool vault, int w, int h);
void terminal_scroll(bool vault, int delta), terminal_interrupt(bool vault);
void terminal_key(unsigned key, bool shift, bool control, bool alt);
void terminal_bytes(bool vault, const char *s);
void terminal_select(int x, int y, int height);
bool terminal_select_motion(int x, int y, bool down);
bool terminal_has_selection(void);
bool terminal_copy_selection(char *text, size_t capacity);
