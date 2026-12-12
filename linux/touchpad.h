#pragma once
#include <stdbool.h>
#include <stdint.h>

struct input_absinfo;

enum { TOUCHPAD_MAX_SLOTS = 32, TOUCHPAD_SWIPE_MIN_FINGERS = 3, TOUCHPAD_SWIPE_MAX_FINGERS = 4 };
enum TouchpadPreference {
  TOUCHPAD_TAP = 1, TOUCHPAD_SECONDARY = 2, TOUCHPAD_TYPING_GUARD = 4,
  TOUCHPAD_WORKSPACE_SWIPE = 8,
  TOUCHPAD_DEFAULT_PREFERENCES = TOUCHPAD_TAP | TOUCHPAD_SECONDARY | TOUCHPAD_WORKSPACE_SWIPE,
};
enum TouchpadSwipe { TOUCHPAD_SWIPE_NONE, TOUCHPAD_SWIPE_LEFT, TOUCHPAD_SWIPE_RIGHT,
                     TOUCHPAD_SWIPE_UP, TOUCHPAD_SWIPE_DOWN };

struct TouchpadAxis {
  int minimum, maximum;
  int64_t numerator, denominator;
};
struct TouchpadContact {
  int x, y, id;
  bool valid_x, valid_y, palm;
};
struct TouchpadSwipeTrack {
  enum { SWIPE_IDLE, SWIPE_TRACKING, SWIPE_CONSUMED } state;
  uint64_t at;
  uint32_t slots;
  int64_t center_x, center_y;
  struct { int x, y; } start[TOUCHPAD_SWIPE_MAX_FINGERS];
};
struct Touchpad {
  struct TouchpadContact contacts[TOUCHPAD_MAX_SLOTS];
  struct TouchpadAxis x, y;
  unsigned slots, slot, reported_fingers, previous_count, tap_fingers;
  uint32_t previous_slots, changed_slots;
  uint64_t started;
  int64_t last_x, last_y, move_x, move_y, scroll, tap_travel;
  struct TouchpadSwipeTrack swipe;
  bool clickpad, touching, left, right, primary, secondary_press, right_press;
  bool gesture, cancel_tap, suppress, guarded_contact;
};
struct TouchpadReport {
  int dx, dy, wheel;
  enum TouchpadSwipe swipe;
  bool down, button_changed, tap, context, touching;
};

bool touchpad_is_indirect(bool direct,bool pointer,bool clickpad,bool finger,bool touch,bool buttons,bool stylus);
void touchpad_init(struct Touchpad *pad,struct input_absinfo x,struct input_absinfo y,
                   unsigned slots,bool clickpad);
void touchpad_resync(struct Touchpad *pad,int fd);
bool touchpad_event(struct Touchpad *pad,unsigned type,unsigned code,int value,uint64_t now,
                    unsigned preferences,bool typing,struct TouchpadReport *out);
bool linux_workspace_swipe(enum TouchpadSwipe swipe);
