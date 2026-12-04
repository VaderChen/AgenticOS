#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <sys/types.h>

pid_t monitor_start_cli(char *const args[], int *output);
pid_t desktop_start_helper(const char *path, char *const args[], int *output, bool merge_errors);

void monitor_open(void);
void monitor_close(void);
int monitor_fd(void);
void monitor_poll(void);
bool monitor_local_snapshot(char *output, size_t capacity);
void monitor_draw(int w, int h);
bool monitor_tap(int x, int y, int w, int h);
bool monitor_editing(void);
bool monitor_focus_input(int x, int y, int width);
const char *monitor_copy_text(void);
bool monitor_next(void);
void monitor_character(char ch);
const char *monitor_caption(void);
