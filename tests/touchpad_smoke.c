/* 以 Linux evdev 的單點與多點報告驗證觸控板手勢與按鍵。 */
#undef NDEBUG
#include "../linux/touchpad.h"
#include <assert.h>
#include <stdio.h>

static struct Touchpad pad;

static void event(unsigned type,unsigned code,int value) {
  struct TouchpadReport ignored;
  assert(!touchpad_event(&pad,type,code,value,0,&ignored));
}
static struct TouchpadReport report(uint64_t time) {
  struct TouchpadReport output;
  assert(touchpad_event(&pad,EV_SYN,SYN_REPORT,0,time,&output));
  return output;
}
static void contact(unsigned slot,int id,int x,int y) {
  event(EV_ABS,ABS_MT_SLOT,(int)slot);
  event(EV_ABS,ABS_MT_TRACKING_ID,id);
  if (id < 0) return;
  event(EV_ABS,ABS_MT_POSITION_X,x);
  event(EV_ABS,ABS_MT_POSITION_Y,y);
}
static void motion(unsigned slot,int x,int y) {
  event(EV_ABS,ABS_MT_SLOT,(int)slot);
  event(EV_ABS,ABS_MT_POSITION_X,x);
  event(EV_ABS,ABS_MT_POSITION_Y,y);
}

int main(void) {
  assert(touchpad_is_indirect(false,true,true,true,true,true,false));
  assert(touchpad_is_indirect(false,false,false,true,true,true,false));
  assert(!touchpad_is_indirect(true,true,false,true,true,false,false));
  assert(!touchpad_is_indirect(false,true,false,true,true,true,true));
  assert(!touchpad_is_indirect(false,false,false,true,true,false,false));
  struct input_absinfo axis = {.minimum=0,.maximum=1000,.resolution=10};

  touchpad_init(&pad,axis,axis,5,true);
  contact(4,17,300,200);
  struct TouchpadReport result = report(10);
  assert(result.touching && !result.dx && !result.down);
  motion(4,340,184);
  result = report(20);
  assert(result.dx == 20 && result.dy == -8 && !result.down);
  contact(4,-1,0,0);
  assert(!report(30).tap);

  contact(1,18,500,420);
  report(100);
  contact(1,-1,0,0);
  assert(report(150).tap);
  contact(1,19,500,420);
  report(200);
  contact(1,-1,0,0);
  assert(!report(500).tap);

  contact(0,23,400,400);
  contact(1,24,490,400);
  result = report(600);
  assert(result.touching && !result.dx && !result.wheel);
  motion(0,400,425);
  motion(1,490,425);
  assert(!report(610).wheel);
  motion(0,400,450);
  motion(1,490,450);
  result = report(620);
  assert(result.wheel == -1 && !result.dy && !result.down);
  contact(1,-1,0,0);
  assert(!report(630).dy);
  contact(0,-1,0,0);
  assert(!report(640).context);

  contact(0,30,400,400);
  contact(1,31,500,400);
  report(700);
  contact(0,-1,0,0);
  contact(1,-1,0,0);
  assert(report(730).context);

  contact(0,32,400,400);
  contact(1,33,500,400);
  report(800);
  event(EV_KEY,BTN_LEFT,1);
  result = report(810);
  assert(result.context && !result.down);
  assert(!report(815).context);
  event(EV_KEY,BTN_LEFT,0);
  contact(0,-1,0,0);
  contact(1,-1,0,0);
  assert(!report(830).context);

  contact(3,42,700,600);
  event(EV_ABS,ABS_MT_TOOL_TYPE,MT_TOOL_PALM);
  assert(!report(900).touching);
  motion(8,100,100);
  assert(!report(910).dx);
  contact(3,-1,0,0);
  assert(!report(920).tap);

  touchpad_init(&pad,axis,axis,0,false);
  event(EV_ABS,ABS_X,300);
  event(EV_ABS,ABS_Y,200);
  event(EV_KEY,BTN_TOUCH,1);
  assert(report(1000).touching);
  event(EV_KEY,BTN_LEFT,1);
  result = report(1010);
  assert(result.button_changed && result.down);
  event(EV_ABS,ABS_X,330);
  result = report(1020);
  assert(result.dx == 15 && result.down);
  event(EV_KEY,BTN_LEFT,0);
  event(EV_KEY,BTN_TOUCH,0);
  result = report(1030);
  assert(result.button_changed && !result.down && !result.tap);
  event(EV_KEY,BTN_RIGHT,1);
  assert(report(1040).context);
  touchpad_resync(&pad,-1);
  result = report(1050);
  assert(!result.down && !result.tap && !result.context && !result.touching);
  puts("觸控板辨識、相對位移、實體點按與拖曳、兩指捲動、輕點及掌觸過濾通過。");
}
