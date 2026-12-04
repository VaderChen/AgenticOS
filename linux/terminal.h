#pragma once
#include <stdbool.h>
int terminal_fd(bool vault);
void terminal_open(bool vault, const char *request);
void terminal_request(const char *request);
void terminal_close(bool vault), terminal_poll(void);
void terminal_draw(bool vault, int w, int h);
void terminal_scroll(bool vault, int delta), terminal_interrupt(bool vault);
bool terminal_key(bool vault, unsigned key, bool down);
void terminal_bytes(bool vault, const char *s);
