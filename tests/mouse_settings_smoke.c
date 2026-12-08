/* 以 evdev 事件驗證實際輸入路徑，並讓 CLI 對接桌面的控制通道。 */
#undef NDEBUG
#define main mouse_smoke_desktop
#define linux_relative_pointer capture_relative
#define linux_pointer capture_absolute
#define linux_pointer_wheel capture_wheel
#include "../linux/platform.c"
#undef main
#undef linux_relative_pointer
#undef linux_pointer
#undef linux_pointer_wheel
#include "../linux/controls.h"
#include "../linux/font.h"
#include "../linux/shell-menu.h"
#include "strings.h"
#include <assert.h>

enum { WIDTH = 960, HEIGHT = 600 };
static uint32_t canvas[WIDTH*HEIGHT], pixels[WIDTH*HEIGHT];
static int dx, dy, x, y, wheel;
static bool cursor, pressed;
void occlusion_begin(uint32_t *pixels,int w,int h);
void occlusion_draw_scene(void);
void occlusion_finish(uint32_t *pixels);
struct ControlRect occlusion_hint_box(enum WinId owner,unsigned title);

void capture_relative(int next_x,int next_y,bool down) {
  dx = next_x; dy = next_y; pressed = down;
}
void capture_absolute(int next_x,int next_y,bool down,bool show) {
  x = next_x; y = next_y; pressed = down; cursor = show;
}
void capture_wheel(int lines) { wheel = lines; }

static void request(const char *command,const char *expected) {
  char result[32];
  assert(mouse_settings_request(command,result,sizeof result));
  assert(!strcmp(result,expected));
}

static void report(unsigned index,const struct input_event *events,size_t count) {
  int stream[2];
  assert(!pipe(stream));
  const struct input_event sync = {.type=EV_SYN,.code=SYN_REPORT};
  assert(write(stream[1],events,count*sizeof *events) == (ssize_t)(count*sizeof *events));
  assert(write(stream[1],&sync,sizeof sync) == sizeof sync);
  close(stream[1]);
  inputs[index].fd = stream[0];
  inputs[index].readable = true;
  poll_inputs();
  close(stream[0]);
}

static void check_inputs(void) {
  input_count = 3;
  retry_inputs = UINT64_MAX;
  screen.width = panel_w = var.xres = WIDTH;
  screen.height = panel_h = var.yres = HEIGHT;
  const struct input_event move[] = {
    {.type=EV_REL,.code=REL_X,.value=1}, {.type=EV_REL,.code=REL_Y,.value=-1},
    {.type=EV_REL,.code=REL_WHEEL,.value=1},
  };
  report(0,move,3);
  assert(dx == 1 && dy == -1 && wheel == LINUX_WHEEL_LINES);
  request("speed\t50","v1\t50\tnormal\n");
  request("scroll\tnatural","v1\t50\tnatural\n");
  report(0,move,3);
  assert(dx == 0 && dy == 0 && wheel == -LINUX_WHEEL_LINES);
  report(1,move,3);
  assert(dx == 0 && dy == 0);
  report(0,move,3);
  assert(dx == 1 && dy == -1);
  request("speed\t275","v1\t275\tnatural\n");
  report(1,move,3);
  assert(dx == 2 && dy == -2);

  inputs[2].absolute = true;
  inputs[2].show_cursor = true;
  inputs[2].ax.maximum = WIDTH-1;
  inputs[2].ay.maximum = HEIGHT-1;
  const struct input_event absolute[] = {
    {.type=EV_ABS,.code=ABS_X,.value=340}, {.type=EV_ABS,.code=ABS_Y,.value=255},
    {.type=EV_KEY,.code=BTN_LEFT,.value=1}, {.type=EV_REL,.code=REL_WHEEL,.value=-1},
  };
  report(2,absolute,4);
  assert(x == 340 && y == 255 && pressed && cursor && wheel == LINUX_WHEEL_LINES);
  inputs[2].multitouch = true;
  inputs[2].show_cursor = false;
  const struct input_event touch[] = {
    {.type=EV_ABS,.code=ABS_MT_SLOT,.value=0}, {.type=EV_ABS,.code=ABS_MT_TRACKING_ID,.value=1},
    {.type=EV_ABS,.code=ABS_MT_POSITION_X,.value=210}, {.type=EV_ABS,.code=ABS_MT_POSITION_Y,.value=120},
  };
  report(2,touch,4);
  assert(x == 210 && y == 120 && pressed && !cursor);
  request("speed\t301","E\tinvalid\n");
  request("scroll\tinvalid","E\tinvalid\n");
  mouse_settings_load();
  request("status","v1\t275\tnatural\n");
  request("reset","v1\t100\tnormal\n");
  input_count = 0;
}

static void render(void) {
  occlusion_begin(canvas,WIDTH,HEIGHT);
  occlusion_draw_scene();
  occlusion_finish(pixels);
}

static void key(unsigned code) {
  assert(linux_surface_key(code,true));
  linux_surface_key(code,false);
}

static void check_panel(void) {
  assert(linux_font_load("/fonts") >= 2);
  render();
  window_close(WIN_WIFI);
  assert(shell_settings_open_page("mouse") && window_focus() == WIN_MOUSE);
  for (unsigned locale = 0; locale < UI_LANGUAGE_COUNT; ++locale) {
    desktop_set_language(locale);
    render();
    assert(text_width(tr(T_mouse_natural_scroll)) + 46 < window_get(WIN_MOUSE)->w-44);
    assert(occlusion_hint_box(WIN_MOUSE,T_mouse_slower).w == 40);
  }
  desktop_set_language(1);
  render();
  struct ControlRect faster = occlusion_hint_box(WIN_MOUSE,T_mouse_faster);
  assert(faster.w == 40 && faster.h == 36);
  assert(linux_surface_tap(faster.x+20,faster.y+18,WIDTH,HEIGHT-LINUX_STATUS_HEIGHT));
  request("status","v1\t125\tnormal\n");
  key(KEY_A);
  key(KEY_RIGHT);
  key(KEY_TAB);
  key(KEY_SPACE);
  request("status","v1\t150\tnatural\n");
  key(KEY_TAB);
  key(KEY_ENTER);
  request("status","v1\t100\tnormal\n");
  key(KEY_ESCAPE);
  assert(!window_get(WIN_MOUSE)->open);
}

static void repeat_request(const char *command,const char *expected) {
  char response[40];
  assert(key_repeat_request(command,response,sizeof response));
  assert(!strcmp(response,expected));
}

static void wait_for_repeat(void) {
  uint64_t deadline = now()+1000;
  while (key_repeat_wait(now(),1) && now() < deadline) {
    const struct timespec tick = {.tv_nsec=5000000};
    nanosleep(&tick,NULL);
  }
  assert(key_repeat_wait(now(),1) == 0);
  poll_inputs();
}

static void check_repeat(void) {
  repeat_request("status","v1\tdevice\t500\t25\n");
  assert(shell_settings_open_page("keyboard-repeat") && window_focus() == WIN_KEY_REPEAT);
  for (unsigned locale = 0; locale < UI_LANGUAGE_COUNT; ++locale) {
    desktop_set_language(locale);
    render();
    assert(occlusion_hint_box(WIN_KEY_REPEAT,T_key_repeat_more_delay).w == 40);
  }
  desktop_set_language(0);
  render();
  key(KEY_RIGHT);
  key(KEY_ENTER);
  repeat_request("status","v1\tcustom\t500\t25\n");
  struct ControlRect decrease = occlusion_hint_box(WIN_KEY_REPEAT,T_key_repeat_less_delay);
  assert(linux_surface_tap(decrease.x+20,decrease.y+18,WIDTH,HEIGHT-LINUX_STATUS_HEIGHT));
  repeat_request("status","v1\tcustom\t250\t25\n");
  repeat_request("custom\t5000\t10","E\tinvalid\n");
  key_repeat_load();
  repeat_request("status","v1\tcustom\t250\t25\n");
  key_repeat_arm(90,KEY_A,WIN_KEY_REPEAT,1000);
  assert(!key_repeat_due(1249,WIN_KEY_REPEAT));
  assert(key_repeat_due(1250,WIN_KEY_REPEAT) == KEY_A);
  assert(!key_repeat_due(1289,WIN_KEY_REPEAT));
  assert(key_repeat_due(1290,WIN_KEY_REPEAT) == KEY_A);
  assert(key_repeat_due(1700,WIN_KEY_REPEAT) == KEY_A);
  assert(!key_repeat_due(1700,WIN_KEY_REPEAT));
  assert(key_repeat_wait(1700,100) == 40);
  key_repeat_cancel();
  key(KEY_ESCAPE);
  linux_open_panel(WIN_QUICK_LAUNCH);
  desktop_select_input(0);
  char *text = desktop_clipboard_editor();
  assert(text && !*text);
  input_count = 2;
  inputs[0] = (struct DesktopInput){.fd=90};
  inputs[1] = (struct DesktopInput){.fd=91};
  input_key(&inputs[0],KEY_A,1);
  input_key(&inputs[0],KEY_A,2);
  assert(!strcmp(text,"a") && key_repeat_pending());
  assert(key_repeat_wait(now(),1000) <= 250);
  input_key(&inputs[1],KEY_A,0);
  wait_for_repeat();
  assert(!strcmp(text,"aa"));
  input_key(&inputs[0],KEY_A,0);
  assert(!key_repeat_pending());

  repeat_request("off","v1\toff\t250\t25\n");
  input_key(&inputs[0],KEY_B,1);
  input_key(&inputs[0],KEY_B,2);
  input_key(&inputs[0],KEY_B,0);
  assert(!strcmp(text,"aab") && !key_repeat_pending());
  repeat_request("device","v1\tdevice\t250\t25\n");
  input_key(&inputs[0],KEY_A,1);
  input_key(&inputs[0],KEY_A,2);
  input_key(&inputs[0],KEY_A,0);
  assert(!strcmp(text,"aabaa") && !key_repeat_pending());

  repeat_request("custom\t250\t20","v1\tcustom\t250\t20\n");
  input_key(&inputs[0],KEY_A,1);
  key_repeat_detach(inputs[0].fd);
  assert(!key_repeat_pending());
  input_key(&inputs[0],KEY_A,0);
  input_key(&inputs[0],KEY_A,1);
  window_close(WIN_QUICK_LAUNCH);
  poll_inputs();
  assert(!key_repeat_pending());
  input_key(&inputs[0],KEY_A,0);
  input_count = 0;
  repeat_request("custom\t500\t25","v1\tcustom\t500\t25\n");
  repeat_request("device","v1\tdevice\t500\t25\n");
  key_repeat_load();
}

int main(int argc,char **argv) {
  mouse_settings_load();
  key_repeat_load();
  if (argc == 2) {
    const bool available = strcmp(argv[1],"--locked") != 0;
    desktop_open_start();
    struct pollfd ready[DESKTOP_OPEN_FDS];
    desktop_open_waiters(ready);
    assert(ready[0].fd >= 0);
    puts("ready");
    fflush(stdout);
    for (;;) {
      desktop_open_waiters(ready);
      assert(poll(ready,DESKTOP_OPEN_FDS,desktop_open_wait(now(),1000)) >= 0);
      desktop_open_poll(ready,now(),available);
    }
  }
  request("status","v1\t100\tnormal\n");
  check_inputs();
  check_panel();
  check_repeat();
  puts("滑鼠、按鍵重複、四語介面、觸控座標與偏好保存通過。");
}
