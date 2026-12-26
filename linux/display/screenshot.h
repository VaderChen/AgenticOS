#pragma once
#include "../../kernel/boot-splash.h"
#include "../graphics/damage.h"

struct CaptureImage { uint8_t *rgb; unsigned width, height; };
static inline struct Region screenshot_orient_region(struct Region area,unsigned width,unsigned height,unsigned rotation) {
  switch (rotation) {
  case 90: return (struct Region){area.y,width-area.x-area.w,area.h,area.w};
  case 180: return (struct Region){width-area.x-area.w,height-area.y-area.h,area.w,area.h};
  case 270: return (struct Region){height-area.y-area.h,area.x,area.h,area.w};
  default: return area;
  }
}
struct CaptureImage screenshot_pixels(const struct BootPanel *, struct Region);
bool screenshot_copy_pixels(const struct BootPanel *,struct Region,uint8_t *rgb,size_t bytes);
struct CaptureImage screenshot_record_pixels(const struct BootPanel *, struct Region);
struct CaptureImage linux_capture_panel(struct Region);
struct CaptureImage linux_capture_recording(struct Region);
void linux_recording_prepare(void);
bool linux_recording_frame_ready(void);
struct CaptureImage linux_capture_panel_region(struct Region physical, struct Region *oriented);
bool linux_shared_frame_size(unsigned *width,unsigned *height);
bool linux_read_shared_panel(void (*read_panel)(const struct BootPanel *,void *),void *context);

bool screenshot_selecting(void);
bool screenshot_pending(void);
bool screenshot_recording_active(void);
bool screenshot_recording_capturing(void);
void screenshot_cancel(void);
void screenshot_draw_overlay(int width);
struct ControlRect;
bool screenshot_overlay_hit(int x, int y, int width, struct ControlRect *cancel);
bool screenshot_overlay_press(int x, int y, int width);
void screenshot_pointer(int x, int y, bool down, int width);
bool screenshot_key(unsigned key, bool down, bool command, bool shift, bool alt, bool ctrl);
void screenshot_presented(int width, int height);
void screenshot_record_frame(uint64_t now, int width, int height, bool changed);
bool screenshot_stop_recording(void);
void screenshot_tick(uint64_t now);
unsigned screenshot_wait(uint64_t now, unsigned wait_ms);
void screenshot_draw(int width, int height);
void screenshot_tap(int x, int y, int width, int height);
bool screenshot_panel_key(unsigned key, bool down, bool reverse);
int screenshot_fd(void);
short screenshot_events(void);
int screenshot_client_fd(void);
void screenshot_client_poll(short events);
bool screenshot_saving(void);
bool screenshot_request(const char *command, int reply);
void screenshot_poll(short events);
