#pragma once
#include <stdbool.h>

void files_open(void);
void files_close(void);
int files_fd(void);
void files_poll(void);
void files_draw(int w, int h);
void files_tap(int x, int y, int w, int h);
bool files_key(unsigned key, bool down);
void files_scroll(int lines);
char *files_editor(void);
void files_accept(void);
