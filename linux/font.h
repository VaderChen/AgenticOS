#pragma once
#include <stdint.h>
int linux_font_advance(unsigned cp);
int linux_font_load(const char *directory);
int linux_font_draw(int x,int y,unsigned cp,unsigned rgb,int scale);
int linux_font_ink(unsigned cp, int scale, int *x, int *y, int *w, int *h);
int linux_font_size(unsigned cp, int pixels);
int linux_font_paint(int x, int baseline, unsigned cp, unsigned rgb, int pixels, unsigned style);
void linux_blend(int x,int y,unsigned rgb,uint8_t alpha);
