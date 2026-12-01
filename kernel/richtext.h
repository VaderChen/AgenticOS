#pragma once
#include <stdbool.h>
#include <stdint.h>
enum { RT_BOLD = 1, RT_ITALIC = 2, RT_CODE = 4, RT_LINK = 8, RT_STRIKE = 16, RT_BLOCK_CODE = 32 };
int rich_advance(unsigned cp, int size);
void rich_glyph(int x, int baseline, unsigned cp, int size, unsigned style, uint32_t color);
int rich_height(const char *s, int width, unsigned language);
void rich_draw(const char *s, int x, int y, int width, int top, int bottom, unsigned language,
               bool dark);
