#pragma once
#include <stdbool.h>
#include <stddef.h>
/* 基線上方、下方皆以像素計，與 Markdown 行排版共用基線。 */
typedef struct {
    int width, up, down;
} MathBox;
typedef struct {
    void (*glyph)(void *, int, int, unsigned, int, unsigned);
    void (*rule)(void *, int, int, int, int);
    void *target;
} MathInk;
bool math_layout(const char *s, size_t n, bool display, int size, MathBox *box, const MathInk *ink);
