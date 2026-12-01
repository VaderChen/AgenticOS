#pragma once
#include <stdbool.h>
int terminal_fd(void);
void terminal_open(void), terminal_close(void), terminal_poll(void);
void terminal_draw(int w,int h), terminal_scroll(int delta), terminal_interrupt(void);
bool terminal_key(unsigned key,bool down);
void terminal_bytes(const char *s);
