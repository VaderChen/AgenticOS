/* 獨立的暫存目錄與可控制的開機時鐘，驗證原生倒數及桌面命令。 */
#define CLOCK_TIMER_DIR "."
#include "../linux/clock/clock-timer.c"
#undef NDEBUG
#include <assert.h>

static uint64_t sample=1000;
uint64_t linux_retention_ms(void) { return sample; }
void desktop_invalidate(void) {}

static void request(const char *input,const char *expected) {
  char reply[CLOCK_TIMER_REPLY];
  assert(clock_timer_request(input,reply,sizeof reply));
  assert(strstr(reply,expected));
}

int main(void) {
  char dir[]="/tmp/countdown-XXXXXX";
  assert(mkdtemp(dir) && !chdir(dir));
  request("start\t300\t泡茶","1\t300\t300000\trunning\t泡茶");
  request("start\t60\t","2\t60\t60000\trunning");
  request("pause\t1","paused");
  request("restart\t1","E\tstate");
  request("restart\t2","E\tstate");
  sample+=60000;
  state.timers[1].signaled=true;
  request("restart\t2","2\t60\t60000\trunning");
  assert(state.count==2 && !state.timers[1].signaled && state.timers[1].wall_end);
  request("resume\t1","running\t泡茶");
  sample+=300000;
  request("restart\t1","1\t300\t300000\trunning\t泡茶");
  sample+=125;
  request("restart\t1","E\tstate");
  request("list","1\t300\t299875\trunning\t泡茶");
  selected=1;
  request("cancel\t1","2\t60\t0\tfinished");
  assert(selected==0 && state.count==1);
  for (int h=300;h<=720;++h) {
    for (int mode=0;mode<3;++mode) {
      show_presets=mode!=0;
      error=mode==2 ? TIMER_INVALID : TIMER_OK;
      struct ListView rows=list(330,h);
      struct TimerLayout l=timer_layout(h);
      assert(rows.rows>=1 && rows.area.y+rows.area.h<=h-12);
      assert(control(START_BUTTON,330,h).y+control(START_BUTTON,330,h).h<=l.panel_y);
      if (presets_visible()) assert(preset_box(4,330,h).y+27<=rows.area.y);
    }
  }
  assert(!unlink(TIMER_FILE) && !chdir("/") && !rmdir(dir));
  return 0;
}
