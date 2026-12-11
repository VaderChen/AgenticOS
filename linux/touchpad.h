#pragma once
#include <linux/input.h>
#include <stdbool.h>
#include <stdint.h>

enum { TOUCHPAD_MAX_SLOTS = 32 };

struct TouchpadAxis {
  int minimum, maximum;
  int64_t numerator, denominator;
};
struct TouchpadContact {
  int x, y, id;
  bool valid_x, valid_y, palm;
};
struct Touchpad {
  struct TouchpadContact contacts[TOUCHPAD_MAX_SLOTS];
  struct TouchpadAxis x, y;
  unsigned slots, slot, reported_fingers, previous_count, tap_fingers;
  uint32_t previous_slots;
  uint64_t started;
  int64_t last_x, last_y, move_x, move_y, scroll, tap_travel;
  bool clickpad, touching, left, right, primary, secondary_press, right_press;
  bool tracking_changed, gesture, cancel_tap, suppress;
};
struct TouchpadReport {
  int dx, dy, wheel;
  bool down, button_changed, tap, context, touching;
};

bool touchpad_is_indirect(bool direct,bool pointer,bool clickpad,bool finger,bool touch,bool buttons,bool stylus);
void touchpad_init(struct Touchpad *pad,struct input_absinfo x,struct input_absinfo y,
                   unsigned slots,bool clickpad);
void touchpad_resync(struct Touchpad *pad,int fd);
bool touchpad_event(struct Touchpad *pad,unsigned type,unsigned code,int value,uint64_t now,
                    struct TouchpadReport *out);
