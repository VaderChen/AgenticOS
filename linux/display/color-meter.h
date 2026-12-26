#pragma once
#include "../graphics/damage.h"
#include "../../kernel/boot-splash.h"

enum { COLOR_GRID = 7, COLOR_SAMPLES = COLOR_GRID*COLOR_GRID };
struct ColorSample {
  unsigned x, y;
  uint32_t colors[COLOR_SAMPLES];
  bool valid;
};

bool color_meter_sample(const struct BootPanel *panel,const struct FrameSpec *frame,
                        unsigned x,unsigned y,struct ColorSample *sample);
bool linux_color_meter_sample(unsigned x,unsigned y,struct ColorSample *sample);
bool color_meter_selecting(void);
void color_meter_cancel(bool reopen);
void color_meter_open(void);
void color_meter_prepare(int x,int y,int w,int h);
void color_meter_presented(void);
void color_meter_pointer(int x,int y,bool pressed,int w,int h);
bool color_meter_selection_key(unsigned key,bool down,bool shift,int w,int h);
void color_meter_overlay(int w,int h);
void color_meter_draw(int w,int h);
void color_meter_tap(int x,int y,int w,int h);
bool color_meter_key(unsigned key,bool down,bool shift,bool copy);
size_t color_meter_reading(char *reply,size_t capacity);
