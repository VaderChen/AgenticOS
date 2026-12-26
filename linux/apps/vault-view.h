#pragma once
#include <stdbool.h>

void vault_view_open(const char *request);
void vault_view_close(void);
void vault_view_poll(void);
int vault_view_fd(void);
void vault_view_draw(int width, int height);
void vault_view_tap(int x, int y, int width, int height);
bool vault_view_key(unsigned key, bool down, bool shift);
bool vault_view_editing(void);
bool vault_view_focus_input(int x, int y, int width);
const char *vault_view_caption(void);
const char *vault_view_copy_text(void);
void vault_view_character(char key);
void vault_view_paste(const char *text);
