#pragma once
#include "../kernel/boot-splash.h"
#include "graphics/damage.h"

struct CaptureImage { uint8_t *rgb; unsigned width, height; };
struct CaptureImage screenshot_pixels(const struct BootPanel *, struct Region);
struct CaptureImage linux_capture_panel(struct Region);

bool screenshot_selecting(void);
bool screenshot_pending(void);
void screenshot_cancel(void);
void screenshot_draw_overlay(int width);
bool screenshot_cancel_at(int x, int y, int width);
void screenshot_pointer(int x, int y, bool down, int width);
bool screenshot_key(unsigned key, bool down, bool command, bool shift, bool alt, bool ctrl);
void screenshot_presented(int width, int height);
void screenshot_tick(uint64_t now);
unsigned screenshot_wait(uint64_t now, unsigned wait_ms);
void screenshot_draw(int width, int height);
void screenshot_tap(int x, int y, int width, int height);
bool screenshot_panel_key(unsigned key, bool down, bool reverse);
int screenshot_fd(void);
short screenshot_events(void);
bool screenshot_saving(void);
bool screenshot_request(const char *command, int reply);
void screenshot_poll(short events);
