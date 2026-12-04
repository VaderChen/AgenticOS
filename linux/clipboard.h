#pragma once
#include <stdbool.h>
#include <stddef.h>

enum { CLIPBOARD_CAPACITY = 16385 };
bool clipboard_has_text(void);
void clipboard_copy(const char *text);
bool clipboard_paste(char text[CLIPBOARD_CAPACITY]);
void clipboard_poll(void);
void clipboard_clear(void);
void clipboard_append(char *dst, size_t capacity, const char *text);
