/* 以 Linux evdev 的單點與多點報告驗證觸控板手勢與按鍵。 */
#undef NDEBUG
#include "../linux/input/touchpad.h"
#include <assert.h>
#include <linux/input.h>
#include <stdio.h>

static struct Touchpad pad;
static unsigned preferences = TOUCHPAD_DEFAULT_PREFERENCES;
static bool typing;

static void event(unsigned type,unsigned code,int value) {
  struct TouchpadReport ignored;
  assert(!touchpad_event(&pad,type,code,value,0,preferences,typing,&ignored));
}
static struct TouchpadReport report(uint64_t time) {
  struct TouchpadReport output;
  assert(touchpad_event(&pad,EV_SYN,SYN_REPORT,0,time,preferences,typing,&output));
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

static void fingers(unsigned count) {
  for (unsigned i=0;i<count;++i) contact(i,100+(int)i,260+100*(int)i,400);
}

static void swipe_motion(unsigned count,int dx,int dy) {
  for (unsigned i=0;i<count;++i) motion(i,260+100*(int)i+dx,400+dy);
}

static void lift(unsigned count,uint64_t time) {
  for (unsigned i=0;i<count;++i) contact(i,-1,0,0);
  struct TouchpadReport result = report(time);
  assert(!result.swipe && !result.tap && !result.context && !result.dx && !result.wheel);
}

static void verify_workspace_swipes(struct input_absinfo axis) {
  touchpad_init(&pad,axis,axis,5,true);
  preferences = TOUCHPAD_DEFAULT_PREFERENCES;
  const int moves[][2] = {{-220,0},{220,0},{0,-220},{0,220}};
  const enum TouchpadSwipe expected[] = {TOUCHPAD_SWIPE_LEFT,TOUCHPAD_SWIPE_RIGHT,
                                        TOUCHPAD_SWIPE_UP,TOUCHPAD_SWIPE_DOWN};
  for (unsigned i=0;i<4;++i) {
    unsigned count = 3+i%2;
    uint64_t time = 2000+200*i;
    fingers(count);
    assert(!report(time).swipe);
    swipe_motion(count,moves[i][0]/2,moves[i][1]/2);
    assert(!report(time+15).swipe);
    swipe_motion(count,moves[i][0],moves[i][1]);
    struct TouchpadReport result = report(time+30);
    assert(result.swipe==expected[i] && !result.dx && !result.dy && !result.wheel);
    swipe_motion(count,moves[i][0]+20,moves[i][1]+20);
    assert(!report(time+40).swipe);
    for (unsigned j=2;j<count;++j) contact(j,-1,0,0);
    assert(!report(time+50).wheel);
    swipe_motion(2,50,70);
    result = report(time+60);
    assert(!result.swipe && !result.wheel && !result.dx && !result.dy);
    lift(2,time+70);
  }

  fingers(3); report(3000);
  contact(3,103,560,400);
  assert(!report(3040).swipe);
  swipe_motion(4,220,0);
  assert(report(3080).swipe==TOUCHPAD_SWIPE_RIGHT);
  lift(4,3090);

  fingers(3); report(3100);
  swipe_motion(3,220,220);
  assert(!report(3140).swipe);
  lift(3,3150);
  fingers(3); report(3200);
  motion(0,860,400);
  assert(!report(3240).swipe);
  lift(3,3250);
  fingers(3); report(3300);
  contact(1,200,580,400);
  swipe_motion(3,220,0);
  assert(!report(3340).swipe);
  lift(3,3350);
  fingers(3); report(3400);
  event(EV_ABS,ABS_MT_TOOL_TYPE,MT_TOOL_PALM);
  swipe_motion(3,220,0);
  assert(!report(3440).swipe);
  lift(3,3450);
  fingers(3); report(3500);
  event(EV_KEY,BTN_LEFT,1);
  swipe_motion(3,220,0);
  struct TouchpadReport result = report(3540);
  assert(result.down && !result.swipe);
  event(EV_KEY,BTN_LEFT,0);
  lift(3,3550);

  preferences &= ~TOUCHPAD_WORKSPACE_SWIPE;
  fingers(3); report(3600);
  swipe_motion(3,220,0);
  assert(!report(3640).swipe);
  lift(3,3650);
  preferences = TOUCHPAD_DEFAULT_PREFERENCES | TOUCHPAD_TYPING_GUARD;
  typing = true;
  fingers(3); report(3700);
  typing = false;
  swipe_motion(3,220,0);
  assert(!report(4040).swipe);
  lift(3,4050);
  fingers(2);
  event(EV_KEY,BTN_TOOL_TRIPLETAP,1);
  report(4100);
  swipe_motion(2,220,0);
  assert(!report(4140).swipe);
  event(EV_KEY,BTN_TOOL_TRIPLETAP,0);
  lift(2,4150);
  fingers(4); report(4200);
  touchpad_resync(&pad,-1);
  fingers(4); report(4240);
  swipe_motion(4,220,0);
  assert(!report(4280).swipe);
  lift(4,4290);

  fingers(3); report(4300);
  contact(0,250,260,400);
  contact(3,103,560,400);
  assert(!report(4340).swipe);
  swipe_motion(4,220,0);
  assert(!report(4380).swipe);
  lift(4,4390);

  fingers(4); report(4400);
  swipe_motion(4,0,220);
  assert(!report(5310).swipe);
  lift(4,5320);
  puts("三指與四指方向、分批落指、重複觸發、掌觸、按鍵、打字和事件重同步檢查通過。");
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

  touchpad_init(&pad,axis,axis,4,true);
  preferences &= ~TOUCHPAD_TAP;
  contact(0,51,300,400);
  report(1100);
  contact(0,-1,0,0);
  assert(!report(1120).tap);
  contact(0,52,300,400);
  contact(1,53,400,400);
  report(1130);
  contact(0,-1,0,0);
  contact(1,-1,0,0);
  assert(report(1150).context);

  preferences = TOUCHPAD_TAP | TOUCHPAD_TYPING_GUARD;
  contact(0,54,300,400);
  contact(1,55,400,400);
  report(1200);
  event(EV_KEY,BTN_LEFT,1);
  result = report(1210);
  assert(result.down && result.button_changed && !result.context);
  event(EV_KEY,BTN_LEFT,0);
  contact(0,-1,0,0);
  contact(1,-1,0,0);
  assert(!report(1230).context);
  event(EV_KEY,BTN_RIGHT,1);
  assert(report(1240).context);
  event(EV_KEY,BTN_RIGHT,0);

  typing = true;
  contact(0,56,300,400);
  report(1300);
  motion(0,310,410);
  result = report(1310);
  assert(!result.dx && !result.dy && !result.tap);
  typing = false;
  motion(0,320,420);
  assert(!report(1700).dx);
  contact(0,-1,0,0);
  assert(!report(1710).tap);
  contact(0,57,300,400);
  report(1720);
  typing = true;
  event(EV_KEY,BTN_LEFT,1);
  assert(report(1730).down);
  motion(0,340,400);
  result = report(1740);
  assert(result.dx == 20 && result.down);
  event(EV_KEY,BTN_LEFT,0);
  contact(0,-1,0,0);
  assert(report(1750).button_changed);
  contact(0,58,300,400);
  contact(1,59,400,400);
  report(1760);
  motion(0,300,460);
  motion(1,400,460);
  assert(!report(1770).wheel);
  contact(0,-1,0,0);
  contact(1,-1,0,0);
  assert(!report(1780).context);
  typing = false;
  contact(0,60,300,400);
  report(1790);
  contact(0,-1,0,0);
  assert(report(1800).tap);
  verify_workspace_swipes(axis);
  puts("觸控板辨識、點按、拖曳、捲動、掌觸過濾及打字防誤觸通過。");
}
