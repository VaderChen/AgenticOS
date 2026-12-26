/* 取代測試建置中的 platform.c，透過管線將 Linux 輸入事件送進正式事件迴圈。 */
#undef NDEBUG
#define main browser_smoke_platform_main
#include "../linux/shell/platform.c"
#undef main
#include <assert.h>

void browser_test_middle(int x, int y, int w, int h, bool dropped) {
  int fds[2];
  assert(!pipe(fds));
  retry_inputs = UINT64_MAX;
  input_count = 1;
  screen.width = panel_w = var.xres = w;
  screen.height = panel_h = var.yres = h;
  inputs[0].fd = fds[0];
  inputs[0].absolute = inputs[0].show_cursor = inputs[0].readable = true;
  inputs[0].ax.maximum = w-1;
  inputs[0].ay.maximum = h-1;
  const struct input_event press[] = {
    {.type=EV_KEY,.code=BTN_MIDDLE,.value=1},
    {.type=EV_ABS,.code=ABS_X,.value=x},
    {.type=EV_ABS,.code=ABS_Y,.value=y}
  };
  const struct input_event loss[] = {
    {.type=EV_KEY,.code=BTN_RIGHT,.value=1},
    {.type=EV_REL,.code=REL_WHEEL,.value=1},
    {.type=EV_SYN,.code=SYN_DROPPED},
    {.type=EV_KEY,.code=BTN_MIDDLE,.value=1}
  };
  const struct input_event finish[] = {
    {.type=EV_SYN,.code=SYN_REPORT},
    {.type=EV_KEY,.code=BTN_MIDDLE,.value=0},
    {.type=EV_SYN,.code=SYN_REPORT}
  };
  /* 負座標模擬只收到按鍵，尚無有效絕對位置。 */
  size_t n = x<0 ? sizeof press[0] : sizeof press;
  assert(write(fds[1],press,n)==(ssize_t)n);
  if (dropped) assert(write(fds[1],loss,sizeof loss)==sizeof loss);
  assert(write(fds[1],finish,sizeof finish)==sizeof finish);
  close(fds[1]);
  poll_inputs();
  assert(!inputs[0].middle_pending && !inputs[0].context_pending && !inputs[0].wheel);
  assert(!inputs[0].updated && !inputs[0].discard_report);
  close(fds[0]);
  input_count = 0;
}
