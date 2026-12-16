#pragma once
#include <stdbool.h>
#include <stdint.h>
int linux_font_advance(unsigned cp);
unsigned linux_font_percent(void);
void linux_font_set_percent(unsigned percent);
int linux_font_pixels(int nominal);
int linux_font_load(const char *directory);
void linux_font_release_bitmaps(void);
int linux_font_draw(int x,int y,unsigned cp,unsigned rgb,int scale);
int linux_font_ink(unsigned cp, int scale, int *x, int *y, int *w, int *h);
int linux_font_pixel_ink(unsigned cp, int pixels, int *x, int *y, int *w, int *h);
void linux_font_vertical_ink(int pixels,int baseline,int *top,int *bottom);
int linux_font_size(unsigned cp, int pixels);
bool linux_font_cell(int x,int baseline,unsigned cp,unsigned rgb,int pixels,int width,bool bold);
int linux_font_paint(int x, int baseline, unsigned cp, unsigned rgb, int pixels, unsigned style);
void linux_blend(int x,int y,unsigned rgb,uint8_t alpha);
bool linux_try_blend_bitmap(int x,int y,unsigned rgb,const uint8_t *alpha,int w,int h,int pitch);
bool linux_try_blend_single_pass_bitmap(int x,int y,unsigned rgb,const uint8_t *alpha,int w,int h,int pitch);
void linux_blend_bitmap_pixels(uint32_t *pixels,const uint8_t *alpha,unsigned w,unsigned h,
                               unsigned stride,unsigned pitch,uint32_t solid);
void linux_blend_row(int x, int y, unsigned rgb, const uint8_t *alpha, int count);
void linux_blend_bold_row(int x, int y, unsigned rgb, const uint8_t *alpha, int count);
void linux_blend_glyph_span(uint32_t *pixels, const uint8_t *alpha, unsigned count,
                           uint32_t solid, unsigned previous, bool bold);
