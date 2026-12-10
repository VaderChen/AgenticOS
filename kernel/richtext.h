#pragma once
#include <stdbool.h>
#include <stdint.h>
enum { RT_BOLD = 1, RT_ITALIC = 2, RT_CODE = 4, RT_LINK = 8, RT_STRIKE = 16, RT_BLOCK_CODE = 32 };
enum { RICH_BODY = 15 };
int rich_advance(unsigned cp, int size);
void rich_glyph(int x, int baseline, unsigned cp, int size, unsigned style, uint32_t color);
int rich_height(const char *s, int width, unsigned language, int font);
void rich_draw(const char *s, int x, int y, int width, int top, int bottom, unsigned language,
               int font, bool dark);
/* 非零識別碼代表只會附加文字的區塊，清空重建時需給新識別碼。零表示一般可變字串。 */
int rich_render(const char *s, unsigned bytes, uint64_t block_id, int x, int y, int width,
                int top, int bottom, unsigned lang, int font, bool dark);
