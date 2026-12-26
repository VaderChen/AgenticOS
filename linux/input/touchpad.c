#include "touchpad.h"
#include <linux/input.h>
#include <stddef.h>
#include <stdlib.h>
#include <sys/ioctl.h>

bool touchpad_is_indirect(bool direct,bool pointer,bool clickpad,bool finger,bool touch,bool buttons,bool stylus) {
  return !direct && !stylus && (clickpad || (pointer && touch) || (finger && buttons));
}

static struct TouchpadAxis touchpad_axis(struct input_absinfo axis,int typical_mm) {
  /* 使用微米保留低速位移，未知的解析度依觸控板常見尺寸換算。 */
  return (struct TouchpadAxis){axis.minimum,axis.maximum,
      axis.resolution > 0 ? 1000 : typical_mm*1000,
      axis.resolution > 0 ? axis.resolution : (int64_t)axis.maximum-axis.minimum};
}

void touchpad_init(struct Touchpad *pad,struct input_absinfo x,struct input_absinfo y,
                   unsigned slots,bool clickpad) {
  *pad = (struct Touchpad){.x=touchpad_axis(x,105),.y=touchpad_axis(y,65),
                          .slots=slots,.clickpad=clickpad};
  for (unsigned i=0; i<TOUCHPAD_MAX_SLOTS; ++i) pad->contacts[i].id = -1;
}

static unsigned finger_count(unsigned code) {
  switch (code) {
  case BTN_TOOL_FINGER: return 1;
  case BTN_TOOL_DOUBLETAP: return 2;
  case BTN_TOOL_TRIPLETAP: return 3;
  case BTN_TOOL_QUADTAP: return 4;
  case BTN_TOOL_QUINTTAP: return 5;
  default: return 0;
  }
}

void touchpad_resync(struct Touchpad *pad,int fd) {
  const struct TouchpadAxis x = pad->x, y = pad->y;
  const unsigned slots = pad->slots;
  const bool clickpad = pad->clickpad;
  *pad = (struct Touchpad){.x=x,.y=y,.slots=slots,.clickpad=clickpad,.suppress=true};
  for (unsigned i=0; i<TOUCHPAD_MAX_SLOTS; ++i) pad->contacts[i].id = -1;
  unsigned long keys[(KEY_MAX+8*sizeof(long))/(8*sizeof(long))] = {0};
  if (ioctl(fd,EVIOCGKEY(sizeof keys),keys) >= 0) {
    unsigned bits = sizeof *keys*8;
    pad->touching = (keys[BTN_TOUCH/bits] & (1ul<<(BTN_TOUCH%bits))) != 0;
    pad->left = (keys[BTN_LEFT/bits] & (1ul<<(BTN_LEFT%bits))) != 0;
    pad->right = (keys[BTN_RIGHT/bits] & (1ul<<(BTN_RIGHT%bits))) != 0;
  }
  struct input_absinfo axis;
  if (!slots) {
    struct TouchpadContact *contact = pad->contacts;
    if ((contact->valid_x = ioctl(fd,EVIOCGABS(ABS_X),&axis) == 0)) contact->x = axis.value;
    if ((contact->valid_y = ioctl(fd,EVIOCGABS(ABS_Y),&axis) == 0)) contact->y = axis.value;
    pad->suppress = pad->touching || pad->left || pad->right;
    return;
  }
  if (ioctl(fd,EVIOCGABS(ABS_MT_SLOT),&axis) == 0) pad->slot = (unsigned)axis.value;
  enum { ID, X, Y, TOOL };
  int32_t values[4][TOUCHPAD_MAX_SLOTS+1] = {{ABS_MT_TRACKING_ID},{ABS_MT_POSITION_X},
                                            {ABS_MT_POSITION_Y},{ABS_MT_TOOL_TYPE}};
  const size_t bytes = (slots+1)*sizeof(int32_t);
  bool valid[4];
  for (unsigned i=0; i<4; ++i) valid[i] = ioctl(fd,EVIOCGMTSLOTS(bytes),values[i]) == 0;
  for (unsigned i=0; i<slots; ++i) {
    pad->contacts[i] = (struct TouchpadContact){
      .x=values[X][i+1],.y=values[Y][i+1],.id=valid[ID] ? values[ID][i+1] : -1,
      .valid_x=valid[X],.valid_y=valid[Y],.palm=valid[TOOL] && values[TOOL][i+1] == MT_TOOL_PALM,
    };
  }
  pad->suppress = !valid[ID] || pad->touching || pad->left || pad->right;
  for (unsigned i=0; i<slots; ++i) pad->suppress |= pad->contacts[i].id >= 0;
}

static void absolute_event(struct Touchpad *pad,unsigned code,int value) {
  if (code == ABS_MT_SLOT && pad->slots) { pad->slot = (unsigned)value; return; }
  if (pad->slots && pad->slot >= pad->slots) return;
  struct TouchpadContact *contact = &pad->contacts[pad->slots ? pad->slot : 0];
  if (code == (pad->slots ? ABS_MT_POSITION_X : ABS_X)) {
    contact->x = value;
    contact->valid_x = true;
  } else if (code == (pad->slots ? ABS_MT_POSITION_Y : ABS_Y)) {
    contact->y = value;
    contact->valid_y = true;
  } else if (pad->slots && code == ABS_MT_TRACKING_ID) {
    if (value >= 0 && contact->id < 0) contact->palm = false;
    if (value != contact->id) pad->changed_slots |= UINT32_C(1)<<pad->slot;
    contact->id = value;
  } else if (pad->slots && code == ABS_MT_TOOL_TYPE) {
    contact->palm = value == MT_TOOL_PALM;
  }
}

static void button_event(struct Touchpad *pad,unsigned code,bool down) {
  if (code == BTN_TOUCH) pad->touching = down;
  else if (code == BTN_LEFT) {
    pad->left = down;
    if (down) pad->cancel_tap = true;
  } else if (code == BTN_RIGHT) {
    if (down && !pad->right) pad->right_press = pad->cancel_tap = true;
    pad->right = down;
  } else {
    unsigned count = finger_count(code);
    if (count && down) pad->reported_fingers = count;
    else if (count && pad->reported_fingers == count) pad->reported_fingers = 0;
  }
}

static int64_t position(struct TouchpadAxis axis,int value) {
  if (value < axis.minimum) value = axis.minimum;
  if (value > axis.maximum) value = axis.maximum;
  return ((int64_t)value-axis.minimum)*axis.numerator/axis.denominator;
}

static int steps(int64_t *pending,unsigned distance,int limit) {
  int64_t count = *pending/distance;
  *pending %= distance;
  return count > limit ? limit : count < -limit ? -limit : (int)count;
}

static void start_swipe(struct Touchpad *pad,uint32_t slots,int64_t x,int64_t y,uint64_t now) {
  struct TouchpadSwipeTrack *swipe = &pad->swipe;
  swipe->state = SWIPE_TRACKING;
  swipe->at = now;
  swipe->slots = slots;
  swipe->center_x = x;
  swipe->center_y = y;
  unsigned point = 0;
  for (uint32_t pending=slots;pending;pending&=pending-1) {
    const struct TouchpadContact *contact = &pad->contacts[__builtin_ctz(pending)];
    swipe->start[point].x = contact->x;
    swipe->start[point++].y = contact->y;
  }
}

static enum TouchpadSwipe swipe_direction(const struct Touchpad *pad,int64_t dx,int64_t dy) {
  enum { SWIPE_DISTANCE = 18000, MIN_FINGER_DISTANCE = 8000 };
  const int64_t ax = llabs(dx), ay = llabs(dy);
  const bool horizontal = ax >= SWIPE_DISTANCE && 3*ax >= 5*ay;
  if (!horizontal && (ay < SWIPE_DISTANCE || 3*ay < 5*ax)) return TOUCHPAD_SWIPE_NONE;
  const int sign = (horizontal ? dx : dy) < 0 ? -1 : 1;
  const struct TouchpadSwipeTrack *swipe = &pad->swipe;
  unsigned point = 0;
  for (uint32_t pending=swipe->slots;pending;pending&=pending-1,++point) {
    const struct TouchpadContact *contact = &pad->contacts[__builtin_ctz(pending)];
    int64_t x = position(pad->x,contact->x)-position(pad->x,swipe->start[point].x);
    int64_t y = position(pad->y,contact->y)-position(pad->y,swipe->start[point].y);
    int64_t along = sign*(horizontal ? x : y), across = horizontal ? y : x;
    if (along < MIN_FINGER_DISTANCE || llabs(across) > along)
      return TOUCHPAD_SWIPE_NONE;
  }
  return horizontal ? (sign < 0 ? TOUCHPAD_SWIPE_LEFT : TOUCHPAD_SWIPE_RIGHT) :
                      (sign < 0 ? TOUCHPAD_SWIPE_UP : TOUCHPAD_SWIPE_DOWN);
}

static bool track_workspace_swipe(struct Touchpad *pad,unsigned count,uint32_t slots,int64_t x,int64_t y,
                                  uint64_t now,bool enabled,bool blocked,struct TouchpadReport *out) {
  struct TouchpadSwipeTrack *swipe = &pad->swipe;
  if (swipe->state == SWIPE_CONSUMED) return true;
  if (swipe->state == SWIPE_IDLE && (!enabled || pad->slots < TOUCHPAD_SWIPE_MIN_FINGERS ||
                                    count < TOUCHPAD_SWIPE_MIN_FINGERS))
    return false;
  // 只採用可逐指追蹤的座標。手指少了或出現掌觸後等整次接觸結束。
  if (!enabled || blocked || count < TOUCHPAD_SWIPE_MIN_FINGERS || count > TOUCHPAD_SWIPE_MAX_FINGERS ||
      (unsigned)__builtin_popcount(slots) != count) {
    swipe->state = SWIPE_CONSUMED;
  } else if (swipe->state == SWIPE_IDLE ||
             (count == TOUCHPAD_SWIPE_MAX_FINGERS && pad->previous_count == TOUCHPAD_SWIPE_MIN_FINGERS &&
              (slots & swipe->slots) == swipe->slots && !(pad->changed_slots & swipe->slots) &&
              now-swipe->at <= 140 &&
              llabs(pad->last_x-swipe->center_x)+llabs(pad->last_y-swipe->center_y) <= 4000)) {
    start_swipe(pad,slots,x,y,now);
  } else if (slots != swipe->slots || pad->changed_slots || now-swipe->at > 900) {
    swipe->state = SWIPE_CONSUMED;
  } else {
    out->swipe = swipe_direction(pad,x-swipe->center_x,y-swipe->center_y);
    if (out->swipe != TOUCHPAD_SWIPE_NONE) swipe->state = SWIPE_CONSUMED;
  }
  return true;
}

static struct TouchpadReport finish_report(struct Touchpad *pad,uint64_t now,unsigned preferences,bool typing) {
  struct TouchpadReport out = {0};
  unsigned count = 0;
  uint32_t slots = 0;
  int64_t x = 0, y = 0;
  bool physical_contact = pad->touching, palm = false;
  for (unsigned i=0; i<(pad->slots ? pad->slots : 1); ++i) {
    const struct TouchpadContact *contact = &pad->contacts[i];
    if (pad->slots ? contact->id < 0 : !pad->touching) continue;
    physical_contact = true;
    palm |= contact->palm;
    if (contact->palm || !contact->valid_x || !contact->valid_y) continue;
    ++count;
    slots |= UINT32_C(1)<<i;
    x += position(pad->x,contact->x);
    y += position(pad->y,contact->y);
  }
  if (count) {
    x /= count;
    y /= count;
    if (pad->reported_fingers > count && !palm) count = pad->reported_fingers;
  }
  if (pad->suppress) {
    pad->suppress = physical_contact || pad->left || pad->right;
    pad->right_press = false;
    return out;
  }
  out.touching = count != 0;
  if (!pad->left) pad->secondary_press = false;
  else if ((preferences & TOUCHPAD_SECONDARY) && !pad->primary && pad->clickpad && count == 2 && !pad->secondary_press) {
    pad->secondary_press = true;
    out.context = true;
  }
  out.context |= pad->right_press;
  pad->right_press = false;
  out.down = pad->left && !pad->secondary_press;
  out.button_changed = out.down != pad->primary;
  pad->primary = out.down;

  if (typing && !pad->guarded_contact && physical_contact) {
    pad->guarded_contact = true;
    pad->move_x = pad->move_y = pad->scroll = 0;
  }
  if (!physical_contact) {
    if (pad->gesture && !pad->cancel_tap && !pad->guarded_contact && !typing &&
        !pad->left && !pad->right && now-pad->started <= 220) {
      out.tap = pad->tap_fingers == 1 && (preferences & TOUCHPAD_TAP);
      out.context |= pad->tap_fingers == 2 && (preferences & TOUCHPAD_SECONDARY);
    }
    pad->gesture = pad->cancel_tap = pad->guarded_contact = false;
    pad->swipe.state = SWIPE_IDLE;
  } else if (count) {
    if (!pad->gesture) {
      pad->gesture = true;
      pad->started = now;
      pad->tap_travel = 0;
      pad->tap_fingers = count;
    }
    if (count > pad->tap_fingers) pad->tap_fingers = count;
    if (palm || pad->left || pad->right || count > 2) pad->cancel_tap = true;
    bool swipe = track_workspace_swipe(pad,count,slots,x,y,now,preferences & TOUCHPAD_WORKSPACE_SWIPE,
                                       palm || pad->left || pad->right || pad->guarded_contact,&out);
    if ((!pad->guarded_contact || out.down) &&
        !pad->changed_slots && count == pad->previous_count && slots == pad->previous_slots) {
      int64_t dx = x-pad->last_x, dy = y-pad->last_y;
      if (!pad->cancel_tap) {
        pad->tap_travel += llabs(dx)+llabs(dy);
        if (pad->tap_travel > 2500) pad->cancel_tap = true;
      }
      if (out.down || (!swipe && count == 1)) {
        pad->move_x += dx;
        pad->move_y += dy;
        out.dx = steps(&pad->move_x,200,2048);
        out.dy = steps(&pad->move_y,200,2048);
      } else if (!swipe && count == 2) {
        pad->scroll -= dy;
        out.wheel = steps(&pad->scroll,5000,16);
      }
    } else {
      pad->move_x = pad->move_y = pad->scroll = 0;
    }
  } else if (pad->swipe.state == SWIPE_TRACKING) {
    pad->swipe.state = SWIPE_CONSUMED;
  }
  if (palm) pad->cancel_tap = true;
  pad->last_x = x;
  pad->last_y = y;
  pad->previous_count = count;
  pad->previous_slots = slots;
  pad->changed_slots = 0;
  return out;
}

bool touchpad_event(struct Touchpad *pad,unsigned type,unsigned code,int value,uint64_t now,
                    unsigned preferences,bool typing,struct TouchpadReport *out) {
  if (type == EV_ABS) absolute_event(pad,code,value);
  else if (type == EV_KEY && value != 2) button_event(pad,code,value != 0);
  else if (type == EV_SYN && code == SYN_REPORT) {
    *out = finish_report(pad,now,preferences,typing);
    return true;
  }
  return false;
}
