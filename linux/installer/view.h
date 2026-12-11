#pragma once
#include <stdbool.h>
bool install_view_active(void);
void install_view_poll(void);
void install_view_draw(int w, int h);
void install_view_tap(int x, int y, int w, int h);
bool install_view_key(unsigned key, bool down);
bool install_view_editing(void);
bool install_view_focus_input(int x, int y, int width);
const char *install_view_copy_text(void);
void install_view_character(char c);
void install_view_paste(const char *text);
void install_view_accept(void);
const char *install_view_caption(void);
