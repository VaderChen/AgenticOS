#include "color-meter.h"
#include "../input/clipboard.h"
#include "../ui/collection.h"
#include "display-color.h"
#include "../input/keyboard.h"
#include "../ui/panel-pixels.h"
#include "../shell/power.h"
#include "screenshot.h"
#include "../shell/shell-menu.h"
#include "strings.h"
#include "../ui/surface.h"
#include "../shell/windows.h"
#include "../../kernel/input.h"
#include <stdio.h>

enum { GRID_RADIUS = COLOR_GRID/2, GRID_CENTER = COLOR_SAMPLES/2 };
enum Phase { CLOSED_PICKER, TRACKING, FREEZING };
enum Control { PICK, COPY_HEX, COPY_RGB, COLOR_CONTROLS };
static struct {
  struct ColorSample preview, confirmed;
  enum Phase phase;
  enum Control focus;
  int x, y;
  bool positioned, pending, copied, unavailable;
} meter;

static int within(int position,int extent) {
  if (position < 0) return 0;
  return position < extent ? position : extent-1;
}

bool color_meter_sample(const struct BootPanel *panel,const struct FrameSpec *frame,
                        unsigned x,unsigned y,struct ColorSample *sample) {
  if (!panel_pixels_readable(panel) || x >= frame->sw || y >= frame->sh ||
      frame->dw != panel->width || frame->dh != panel->height || frame->rotation != panel->rotation)
    return false;
  for (int row = 0; row < COLOR_GRID; ++row) {
    unsigned sy = (unsigned)within((int)y+row-GRID_RADIUS,(int)frame->sh);
    for (int col = 0; col < COLOR_GRID; ++col) {
      unsigned sx = (unsigned)within((int)x+col-GRID_RADIUS,(int)frame->sw);
      struct Region projected = graphics_project(frame,sx,sy,sx+1,sy+1);
      unsigned px = (unsigned)within((int)(projected.x+projected.w/2),(int)panel->width);
      unsigned py = (unsigned)within((int)(projected.y+projected.h/2),(int)panel->height);
      const uint8_t *address = panel->pixels+(size_t)py*panel->stride+(size_t)px*panel->bytes;
      sample->colors[row*COLOR_GRID+col] = panel_pixel_rgb(panel,address);
    }
  }
  sample->x = x;
  sample->y = y;
  sample->valid = true;
  return true;
}

bool color_meter_selecting(void) { return meter.phase != CLOSED_PICKER; }

void color_meter_cancel(bool reopen) {
  if (!color_meter_selecting()) return;
  meter.phase = CLOSED_PICKER;
  meter.preview = (struct ColorSample){0};
  meter.positioned = meter.pending = false;
  if (reopen) window_open(WIN_COLOR_METER);
  desktop_invalidate();
}

void color_meter_open(void) {
  color_meter_cancel(false);
  if (keyboard_visible()) keyboard_toggle();
  window_open(WIN_COLOR_METER);
}

static void begin(void) {
  if (!linux_screen_awake() || screen_guard_active() || power_waiting() ||
      screenshot_selecting() || screenshot_pending()) return;
  window_close(WIN_COLOR_METER);
  shell_menu_close();
  windows_switcher_cancel();
  if (keyboard_visible()) keyboard_toggle();
  meter.phase = TRACKING;
  meter.copied = meter.unavailable = false;
  meter.positioned = meter.pending = false;
  meter.preview = (struct ColorSample){0};
  desktop_invalidate();
}

static void locate(int x,int y,int w,int h) {
  if (w <= 0 || h <= 0) return;
  x = within(x,w);
  y = within(y,h);
  if (meter.positioned && meter.x == x && meter.y == y) return;
  meter.x = x;
  meter.y = y;
  meter.positioned = meter.pending = true;
  desktop_invalidate();
}

void color_meter_prepare(int x,int y,int w,int h) {
  if (color_meter_selecting() && !meter.positioned) locate(x,y,w,h);
}

void color_meter_presented(void) {
  if (!color_meter_selecting() || !meter.pending) return;
  meter.pending = false;
  struct ColorSample sample = {0};
  bool available = linux_color_meter_sample((unsigned)meter.x,(unsigned)meter.y,&sample);
  if (meter.phase == FREEZING) {
    if (available) meter.confirmed = sample;
    meter.unavailable = !available;
    color_meter_cancel(true);
  } else {
    meter.preview = sample;
    desktop_invalidate();
  }
}

static struct ControlRect indicator(int w,int h) {
  int width = w/2-36;
  if (width > 284) width = 284;
  if (width < 182 || h < 126) return (struct ControlRect){0};
  int x = meter.x < w/2 ? w-width-12 : 12;
  return (struct ControlRect){x,12,width,108};
}

static struct ControlRect dismiss_box(int w) {
  return (struct ControlRect){(w-36)/2,12,36,36};
}

static void pick(void) {
  meter.phase = FREEZING;
  meter.pending = true;
  desktop_invalidate();
}

void color_meter_pointer(int x,int y,bool pressed,int w,int h) {
  if (meter.phase != TRACKING) return;
  if (control_contains(dismiss_box(w),x,y-(int)linux_desktop_bar_height())) {
    if (pressed) color_meter_cancel(true);
    return;
  }
  locate(x,y,w,h);
  if (pressed) pick();
}

bool color_meter_selection_key(unsigned key,bool down,bool shift,int w,int h) {
  if (!color_meter_selecting()) return false;
  if (!down || meter.phase == FREEZING) return true;
  if (key == KEY_ESCAPE) color_meter_cancel(true);
  else if (key == KEY_ENTER || key == KEY_KP_ENTER || key == KEY_SPACE) {
    color_meter_prepare(w/2,h/2,w,h);
    pick();
  } else if (key == KEY_LEFT || key == KEY_RIGHT || key == KEY_UP || key == KEY_DOWN) {
    color_meter_prepare(w/2,h/2,w,h);
    int step = shift ? 10 : 1;
    locate(meter.x+step*((key == KEY_RIGHT)-(key == KEY_LEFT)),
           meter.y+step*((key == KEY_DOWN)-(key == KEY_UP)),w,h);
  }
  return true;
}

static void color_text(const struct ColorSample *sample,bool rgb,char text[32]) {
  uint32_t pixel = sample->colors[GRID_CENTER];
  if (rgb) snprintf(text,32,"rgb(%u, %u, %u)",(pixel>>16)&255,(pixel>>8)&255,pixel&255);
  else snprintf(text,32,"#%06X",pixel);
}

size_t color_meter_reading(char *reply,size_t capacity) {
  int used = meter.confirmed.valid ? snprintf(reply,capacity,"v1\t%u\t%u\t%06X\n",
                  meter.confirmed.x,meter.confirmed.y,meter.confirmed.colors[GRID_CENTER]) :
                  snprintf(reply,capacity,"E\tempty\n");
  return used > 0 && (size_t)used < capacity ? (size_t)used : 0;
}

static uint32_t undo_channel(unsigned value,unsigned multiplier) {
  unsigned result = (value*256u+multiplier/2u)/multiplier;
  return result > 255u ? 255u : result;
}

static void draw_grid(const struct ColorSample *sample,int x,int y,int cell) {
  uint32_t flags = display_output_colors();
  enum DisplayColorFilter filter = graphics_color_filter(flags);
  unsigned warmth = graphics_warmth(flags);
  unsigned green = graphics_warm_channel(warmth,GFX_WARM_GREEN_REDUCTION);
  unsigned blue = graphics_warm_channel(warmth,GFX_WARM_BLUE_REDUCTION);
  bool gray = filter == COLOR_FILTER_GRAYSCALE || filter == COLOR_FILTER_GRAYSCALE_INVERT;
  /* 面板樣本已上色。預覽換回可在下一次合成還原為樣本的來源值。 */
  uint32_t inverse = filter == COLOR_FILTER_INVERT || filter == COLOR_FILTER_GRAYSCALE_INVERT ? 0xffffffu : 0;
  int width = cell*COLOR_GRID;
  rect(x-1,y-1,width+2,width+2,LINE);
  for (int row = 0; row < COLOR_GRID; ++row)
    for (int col = 0; col < COLOR_GRID; ++col) {
      uint32_t rgb = sample->colors[row*COLOR_GRID+col];
      if (warmth && gray) rgb = (rgb>>16)*0x010101u;
      else if (warmth) rgb = (rgb&0xff0000u) | (undo_channel((rgb>>8)&255u,green)<<8u) |
                              undo_channel(rgb&255u,blue);
      rect(x+col*cell,y+row*cell,cell,cell,rgb^inverse);
    }
  int cx = x+GRID_RADIUS*cell, cy = y+GRID_RADIUS*cell;
  rect(cx,cy,cell,1,PAPER);
  rect(cx,cy+cell-1,cell,1,PAPER);
  rect(cx,cy,1,cell,PAPER);
  rect(cx+cell-1,cy,1,cell,PAPER);
}

void color_meter_overlay(int w,int h) {
  if (!color_meter_selecting() || !meter.positioned) return;
  int x = meter.x, y = meter.y-(int)linux_desktop_bar_height();
  rect(x-14,y-1,6,4,INK);
  rect(x+8,y-1,6,4,INK);
  rect(x-1,y-14,4,6,INK);
  rect(x-1,y+8,4,6,INK);
  rect(x-13,y,4,2,PAPER);
  rect(x+9,y,4,2,PAPER);
  rect(x,y-13,2,4,PAPER);
  rect(x,y+9,2,4,PAPER);
  control_icon_action(dismiss_box(w),IC_CLOSE,T_cancel_action,false);
  struct ControlRect box = indicator(w,h);
  if (!box.w) return;
  control_card(box.x,box.y,box.w,box.h);
  int left = box.x+13;
  if (meter.preview.valid) {
    draw_grid(&meter.preview,left,box.y+22,9);
    left += 76;
    char text[32];
    color_text(&meter.preview,false,text);
    label(left,box.y+52,text,INK,1,box.x+box.w-10);
  }
  label(left,box.y+76,tr(T_color_meter_select),DIM,1,box.x+box.w-10);
}

static struct ControlRect control(enum Control action,int w) {
  if (action == PICK) return (struct ControlRect){15,9,w-30,36};
  return control_quick_button(w-56,action == COPY_HEX ? 77 : 122);
}

static void activate(enum Control action) {
  if (action == PICK) { begin(); return; }
  if (!meter.confirmed.valid) return;
  char text[32];
  color_text(&meter.confirmed,action == COPY_RGB,text);
  clipboard_copy(text);
  meter.copied = true;
  desktop_invalidate();
}

void color_meter_draw(int w,int h) {
  const struct ColorSample *sample = &meter.confirmed;
  if (sample->valid) {
    draw_grid(sample,18,57,17);
    const unsigned captions[] = {T_color_meter_copy_hex,T_color_meter_copy_rgb};
    for (enum Control action = COPY_HEX; action <= COPY_RGB; ++action) {
      struct ControlRect box = control(action,w);
      char text[32];
      color_text(sample,action == COPY_RGB,text);
      label(154,box.y+10,text,INK,1,box.x-6);
      control_icon_action(box,IC_COPY,captions[action-COPY_HEX],meter.focus == action);
    }
    char position[56];
    snprintf(position,sizeof position,"X %u    Y %u",sample->x,sample->y);
    label(154,166,position,DIM,1,w-14);
  } else label(18,61,tr(T_color_meter_empty),DIM,1,w-14);
  if (meter.unavailable || meter.copied) {
    unsigned status = meter.unavailable ? T_color_meter_unavailable : T_color_meter_copied;
    label(18,h-29,tr(status),DIM,1,w-14);
  }
  struct ControlRect button = control(PICK,w);
  control_action(button.x,button.y,button.w,IC_COLOR_METER,tr(T_color_meter_start),meter.focus == PICK);
}

void color_meter_tap(int x,int y,int w,int h) {
  (void)h;
  for (enum Control action = PICK; action < COLOR_CONTROLS; ++action) {
    if (!control_contains(control(action,w),x,y)) continue;
    if (action != PICK && !meter.confirmed.valid) return;
    meter.focus = action;
    activate(action);
    return;
  }
}

bool color_meter_key(unsigned key,bool down,bool shift,bool copy) {
  if (!down) return true;
  if (copy && key == KEY_COPY) activate(COPY_HEX);
  else if (key == KEY_ESCAPE) window_close(WIN_COLOR_METER);
  else if (key == KEY_TAB && meter.confirmed.valid) {
    meter.focus = (meter.focus+(shift ? COLOR_CONTROLS-1 : 1))%COLOR_CONTROLS;
    desktop_invalidate();
  } else if (key == KEY_ENTER || key == KEY_KP_ENTER || key == KEY_SPACE) activate(meter.focus);
  return true;
}
