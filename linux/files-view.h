#pragma once
#include <stdbool.h>
#include <stdint.h>

enum FileAction { FILE_COPY, FILE_CUT, FILE_PASTE, FILE_TRASH, FILE_ACTIONS };
void files_open(void);
void files_close(void);
int files_fd(void);
bool files_image_visible(void);
void files_poll(void);
void files_draw(int w, int h);
void files_tap(int x, int y, int w, int h);
bool files_key(unsigned key, bool down);
void files_scroll(int lines);
void files_scroll_at(int x, int y, int w, int h, int lines);
bool files_scroll_motion(int y, bool down, int w, int h);
void files_scroll_hover(int x, int y, int w, int h);
void files_scroll_tick(uint64_t now);
char *files_editor(void);
void files_accept(void);
bool files_context(int x, int y, int w, int h);
bool files_can_transfer(enum FileAction action);
void files_transfer(enum FileAction action);
void files_clear_transfer(void);
void files_find(void);
