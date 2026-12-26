/* 以 evdev 事件驗證實際輸入路徑，並讓 CLI 對接桌面的控制通道。 */
#undef NDEBUG
#define main mouse_smoke_desktop
#define linux_relative_pointer capture_relative
#define linux_pointer capture_absolute
#define linux_pointer_wheel capture_wheel
#include "../linux/shell/platform.c"
#undef main
#undef linux_relative_pointer
#undef linux_pointer
#undef linux_pointer_wheel
#include "../linux/ui/controls.h"
#include "../linux/ui/font.h"
#include "../linux/shell/shell-menu.h"
#include "strings.h"
#include <assert.h>
#include <linux/uinput.h>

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

static void check_precision_wheel(void) {
  const struct input_event half = {.type=EV_REL,.code=REL_WHEEL_HI_RES,.value=60};
  const struct input_event both[] = {{.type=EV_REL,.code=REL_WHEEL,.value=1},half};
  wheel = 0;
  report(0,both,2);
  report(1,&half,1);
  assert(!wheel);
  report(0,&half,1);
  assert(wheel == LINUX_WHEEL_LINES);
  const struct input_event drop[] = {{.type=EV_SYN,.code=SYN_DROPPED}};
  report(1,drop,1);
  wheel = 0;
  report(1,&half,1);
  assert(!wheel);
  report(1,&half,1);
  assert(wheel == LINUX_WHEEL_LINES);
  const struct input_event reverse = {.type=EV_REL,.code=REL_WHEEL_HI_RES,.value=-240};
  report(1,&reverse,1);
  assert(wheel == -2*LINUX_WHEEL_LINES);

  /* 最後一份報告跨越讀取上限，下輪才收到 SYN_REPORT，不可提前送出。 */
  int stream[2];
  assert(!pipe(stream));
  struct input_event burst[INPUT_BATCH_LIMIT*32+1] = {0};
  burst[INPUT_BATCH_LIMIT*32-1] = reverse;
  assert(write(stream[1],burst,sizeof burst) == (ssize_t)sizeof burst);
  close(stream[1]);
  inputs[0].fd = stream[0];
  inputs[0].readable = true;
  wheel = 0;
  poll_inputs();
  assert(!wheel);
  for (unsigned i=0;i<INPUT_BATCH_LIMIT && !wheel;i++) {
    struct pollfd pending = {stream[0],POLLIN,0};
    assert(poll(&pending,1,0) == 1 && pending.revents & POLLIN);
    inputs[0].readable = true;
    poll_inputs();
  }
  assert(wheel == -2*LINUX_WHEEL_LINES);
  close(stream[0]);
}

static void check_inputs(void) {
  input_count = 3;
  retry_inputs = UINT64_MAX;
  screen.width = panel_w = var.xres = WIDTH;
  screen.height = panel_h = var.yres = HEIGHT;
  check_precision_wheel();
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

static void capture_touchpad(const char *destination) {
  desktop_set_language(1);
  assert(shell_settings_open_page("touchpad"));
  render();
  FILE *file = fopen(destination,"wb");
  assert(file && fprintf(file,"P6\n%d %d\n255\n",WIDTH,HEIGHT)>0);
  for (size_t i=0;i<sizeof pixels/sizeof *pixels;++i) {
    fputc((pixels[i]>>16)&255,file);
    fputc((pixels[i]>>8)&255,file);
    fputc(pixels[i]&255,file);
  }
  assert(!fclose(file));
  window_close(WIN_TOUCHPAD);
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

static void touchpad_request(const char *command,const char *expected) {
  char result[32];
  assert(touchpad_settings_request(command,result,sizeof result));
  assert(!strcmp(result,expected));
}

static void check_touchpad_panel(void) {
  touchpad_request("status","v1\t1\t1\t0\t0\n");
  touchpad_request("v2\tstatus","v2\t1\t1\t0\t1\t0\t0\n");
  assert(shell_settings_open_page("touchpad") && window_focus() == WIN_TOUCHPAD);
  for (unsigned locale=0; locale<UI_LANGUAGE_COUNT; ++locale) {
    desktop_set_language(locale);
    render();
    assert(occlusion_hint_box(WIN_TOUCHPAD,T_touchpad_typing_guard).w > 300);
    assert(text_width(tr(T_touchpad_typing_guard))+56 < window_get(WIN_TOUCHPAD)->w-44);
    assert(occlusion_hint_box(WIN_TOUCHPAD,T_touchpad_workspace_swipe).w > 300);
    assert(text_width(tr(T_touchpad_workspace_swipe))+56 < window_get(WIN_TOUCHPAD)->w-44);
    assert(text_width(tr(T_touchpad_swipe_horizontal)) < window_get(WIN_TOUCHPAD)->min_w-44);
    assert(text_width(tr(T_touchpad_swipe_vertical)) < window_get(WIN_TOUCHPAD)->min_w-44);
  }
  struct ControlRect tap = occlusion_hint_box(WIN_TOUCHPAD,T_touchpad_tap);
  assert(linux_surface_tap(tap.x+tap.w-5,tap.y+tap.h/2,WIDTH,HEIGHT-LINUX_STATUS_HEIGHT));
  key(KEY_TAB);
  key(KEY_SPACE);
  key(KEY_TAB);
  key(KEY_ENTER);
  touchpad_request("status","v1\t0\t0\t1\t0\n");
  touchpad_request("typing-guard\ton\tinvalid","E\tinvalid\n");
  touchpad_settings_load();
  touchpad_settings_devices(2,1);
  touchpad_request("status","v1\t0\t0\t1\t2\n");
  touchpad_request("v2\tstatus","v2\t0\t0\t1\t1\t2\t1\n");
  touchpad_typing_until = 0;
  note_touchpad_typing(KEY_F5);
  assert(!touchpad_typing_until);
  note_touchpad_typing(KEY_A);
  assert(touchpad_typing_until > now());
  key(KEY_TAB);
  key(KEY_SPACE);
  touchpad_settings_load();
  touchpad_request("v2\tstatus","v2\t0\t0\t1\t0\t2\t1\n");
  key(KEY_TAB);
  key(KEY_ENTER);
  touchpad_request("status","v1\t1\t1\t0\t2\n");
  touchpad_request("v2\tstatus","v2\t1\t1\t0\t1\t2\t1\n");
  touchpad_settings_devices(0,0);
  key(KEY_ESCAPE);
}

static int workspace_uinput = -1;
static unsigned workspace_input;

static void workspace_event(unsigned type,unsigned code,int value,uint64_t at) {
  const struct input_event event = {.type=(uint16_t)type,.code=(uint16_t)code,.value=value};
  if (workspace_uinput < 0) {
    dispatch_touchpad(&inputs[0],&event,at);
  } else {
    assert(write(workspace_uinput,&event,sizeof event)==sizeof event);
    if (type != EV_SYN) return;
    struct pollfd ready = {inputs[workspace_input].fd,POLLIN,0};
    assert(poll(&ready,1,1000)==1 && (ready.revents & POLLIN));
    inputs[workspace_input].readable = true;
    poll_inputs();
  }
}

static void attach_workspace_touchpad(void) {
  const char name[] = "AgenticOS Gesture Smoke";
  workspace_uinput = open("/dev/uinput",O_WRONLY|O_CLOEXEC);
  assert(workspace_uinput>=0);
  const int fd = workspace_uinput;
  assert(!ioctl(fd,UI_SET_EVBIT,EV_ABS) && !ioctl(fd,UI_SET_EVBIT,EV_KEY));
  assert(!ioctl(fd,UI_SET_PROPBIT,INPUT_PROP_POINTER) && !ioctl(fd,UI_SET_PROPBIT,INPUT_PROP_BUTTONPAD));
  const unsigned keys[] = {BTN_TOUCH,BTN_TOOL_FINGER,BTN_LEFT};
  for (unsigned i=0;i<sizeof keys/sizeof *keys;++i) assert(!ioctl(fd,UI_SET_KEYBIT,keys[i]));
  struct uinput_abs_setup axes[] = {
    {.code=ABS_MT_SLOT,.absinfo={.maximum=4}},
    {.code=ABS_MT_TRACKING_ID,.absinfo={.maximum=65535}},
    {.code=ABS_MT_POSITION_X,.absinfo={.maximum=1000,.resolution=10}},
    {.code=ABS_MT_POSITION_Y,.absinfo={.maximum=1000,.resolution=10}},
  };
  for (unsigned i=0;i<sizeof axes/sizeof *axes;++i)
    assert(!ioctl(fd,UI_SET_ABSBIT,axes[i].code) && !ioctl(fd,UI_ABS_SETUP,&axes[i]));
  struct uinput_setup device = {.id={.bustype=BUS_VIRTUAL,.vendor=1,.product=1}};
  memcpy(device.name,name,sizeof name);
  assert(!ioctl(fd,UI_DEV_SETUP,&device) && !ioctl(fd,UI_DEV_CREATE));
  enumerate_inputs();
  for (workspace_input=0;workspace_input<input_count;++workspace_input) {
    char actual[80] = "";
    if (ioctl(inputs[workspace_input].fd,EVIOCGNAME(sizeof actual),actual)>=0 && !strcmp(actual,name)) break;
  }
  assert(workspace_input<input_count && inputs[workspace_input].touchpad &&
         inputs[workspace_input].touchpad->slots==5);
}

static void workspace_gesture(unsigned count,int x,int y) {
  uint64_t at = now();
  for (unsigned slot=0; slot<count; ++slot) {
    workspace_event(EV_ABS,ABS_MT_SLOT,(int)slot,at);
    workspace_event(EV_ABS,ABS_MT_TRACKING_ID,20+(int)slot,at);
    workspace_event(EV_ABS,ABS_MT_POSITION_X,260+100*(int)slot,at);
    workspace_event(EV_ABS,ABS_MT_POSITION_Y,400,at);
  }
  workspace_event(EV_SYN,SYN_REPORT,0,at);
  for (unsigned slot=0; slot<count; ++slot) {
    workspace_event(EV_ABS,ABS_MT_SLOT,(int)slot,at+30);
    workspace_event(EV_ABS,ABS_MT_POSITION_X,260+100*(int)slot+x,at+30);
    workspace_event(EV_ABS,ABS_MT_POSITION_Y,400+y,at+30);
  }
  workspace_event(EV_SYN,SYN_REPORT,0,at+30);
  for (unsigned slot=0; slot<count; ++slot) {
    workspace_event(EV_ABS,ABS_MT_SLOT,(int)slot,at+60);
    workspace_event(EV_ABS,ABS_MT_TRACKING_ID,-1,at+60);
  }
  workspace_event(EV_SYN,SYN_REPORT,0,at+60);
}

static void check_touchpad_workspaces(void) {
  struct Touchpad pad;
  const bool kernel_events = getenv("AOS_TOUCHPAD_UINPUT_SMOKE") != NULL;
  if (kernel_events) {
    attach_workspace_touchpad();
    touchpad_request("v2\tstatus","v2\t1\t1\t0\t1\t1\t1\n");
  } else {
    struct input_absinfo axis = {.minimum=0,.maximum=1000,.resolution=10};
    touchpad_init(&pad,axis,axis,5,true);
    input_count = 1;
    inputs[0] = (struct DesktopInput){.fd=-1,.touchpad=&pad};
  }
  screen_awake = true;
  const char *capture = getenv("AOS_TOUCHPAD_SCREENSHOT");
  if (capture) capture_touchpad(capture);
  dx = dy = wheel = 0;
  assert(windows_desktop_count()==1);
  window_open(WIN_CALCULATOR);
  assert(windows_desktop_create() && windows_desktop_switch(1));
  workspace_gesture(3,-220,0);
  assert(windows_desktop_current()==2 && !dx && !dy && !wheel);
  workspace_gesture(4,-220,0);
  assert(windows_desktop_current()==2);
  workspace_gesture(4,220,0);
  assert(windows_desktop_current()==1 && window_focus()==WIN_CALCULATOR);
  workspace_gesture(3,0,-220);
  assert(shell_menu_active());
  workspace_gesture(4,0,220);
  assert(windows_desktop_showing() && !shell_menu_active());
  workspace_gesture(3,0,220);
  assert(!windows_desktop_showing() && window_focus()==WIN_CALCULATOR);
  window_open(WIN_FILE_PICKER);
  workspace_gesture(3,-220,0);
  assert(windows_desktop_current()==1 && window_get(WIN_FILE_PICKER)->open);
  window_close(WIN_FILE_PICKER);
  screen_awake = false;
  assert(!linux_workspace_swipe(TOUCHPAD_SWIPE_UP));
  assert(!shell_menu_active());
  screen_awake = true;
  touchpad_request("v2\tworkspace-swipe\toff",kernel_events ? "v2\t1\t1\t0\t0\t1\t1\n" : "v2\t1\t1\t0\t0\t0\t0\n");
  workspace_gesture(4,-220,0);
  assert(windows_desktop_current()==1 && !dx && !dy && !wheel);
  if (kernel_events) {
    assert(!ioctl(workspace_uinput,UI_DEV_DESTROY) && !close(workspace_uinput));
    workspace_uinput = -1;
    enumerate_inputs();
  } else input_count = 0;
  touchpad_request("v2\tworkspace-swipe\ton","v2\t1\t1\t0\t1\t0\t0\n");
  assert(windows_desktop_close(2));
  window_close(WIN_CALCULATOR);
  puts("evdev 三指與四指可切換桌面、開啟選單和顯示桌面，選檔及熄屏期間保留當前畫面。");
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
  assert(shell_settings_open_page("keyboard-repeat") && window_focus() == WIN_INPUT);
  for (unsigned locale = 0; locale < UI_LANGUAGE_COUNT; ++locale) {
    desktop_set_language(locale);
    render();
    assert(occlusion_hint_box(WIN_INPUT,T_key_repeat_more_delay).w == 40);
  }
  desktop_set_language(0);
  render();
  key(KEY_RIGHT);
  key(KEY_ENTER);
  repeat_request("status","v1\tcustom\t500\t25\n");
  struct ControlRect decrease = occlusion_hint_box(WIN_INPUT,T_key_repeat_less_delay);
  assert(linux_surface_tap(decrease.x+20,decrease.y+18,WIDTH,HEIGHT-LINUX_STATUS_HEIGHT));
  repeat_request("status","v1\tcustom\t250\t25\n");
  repeat_request("custom\t5000\t10","E\tinvalid\n");
  key_repeat_load();
  repeat_request("status","v1\tcustom\t250\t25\n");
  key_repeat_arm(90,KEY_A,WIN_INPUT,1000);
  assert(!key_repeat_due(1249,WIN_INPUT));
  assert(key_repeat_due(1250,WIN_INPUT) == KEY_A);
  assert(!key_repeat_due(1289,WIN_INPUT));
  assert(key_repeat_due(1290,WIN_INPUT) == KEY_A);
  assert(key_repeat_due(1700,WIN_INPUT) == KEY_A);
  assert(!key_repeat_due(1700,WIN_INPUT));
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
  input_key(&inputs[0],KEY_A,1,0);
  input_key(&inputs[0],KEY_A,2,0);
  assert(!strcmp(text,"a") && key_repeat_pending());
  assert(key_repeat_wait(now(),1000) <= 250);
  input_key(&inputs[1],KEY_A,0,0);
  wait_for_repeat();
  assert(!strcmp(text,"aa"));
  input_key(&inputs[0],KEY_A,0,0);
  assert(!key_repeat_pending());

  repeat_request("off","v1\toff\t250\t25\n");
  input_key(&inputs[0],KEY_B,1,0);
  input_key(&inputs[0],KEY_B,2,0);
  input_key(&inputs[0],KEY_B,0,0);
  assert(!strcmp(text,"aab") && !key_repeat_pending());
  repeat_request("device","v1\tdevice\t250\t25\n");
  input_key(&inputs[0],KEY_A,1,0);
  input_key(&inputs[0],KEY_A,2,0);
  input_key(&inputs[0],KEY_A,0,0);
  assert(!strcmp(text,"aabaa") && !key_repeat_pending());

  repeat_request("custom\t250\t20","v1\tcustom\t250\t20\n");
  input_key(&inputs[0],KEY_A,1,0);
  key_repeat_detach(inputs[0].fd);
  assert(!key_repeat_pending());
  input_key(&inputs[0],KEY_A,0,0);
  input_key(&inputs[0],KEY_A,1,0);
  window_close(WIN_QUICK_LAUNCH);
  poll_inputs();
  assert(!key_repeat_pending());
  input_key(&inputs[0],KEY_A,0,0);
  input_count = 0;
  repeat_request("custom\t500\t25","v1\tcustom\t500\t25\n");
  repeat_request("device","v1\tdevice\t500\t25\n");
  key_repeat_load();
}

static void filter_request(const char *command,const char *expected) {
  char response[24];
  assert(keyboard_filter_request(command,response,sizeof response));
  assert(!strcmp(response,expected));
}

static void check_slow_keys(void) {
  filter_request("status","v1\t0\t300\n");
  assert(shell_settings_open_page("slow-keys") && window_focus() == WIN_INPUT);
  for (unsigned locale = 0; locale < UI_LANGUAGE_COUNT; ++locale) {
    desktop_set_language(locale);
    render();
    assert(text_width(tr(T_slow_keys_hint)) < window_get(WIN_INPUT)->w-38);
    assert(occlusion_hint_box(WIN_INPUT,T_key_repeat_more_delay).w == 40);
  }
  struct ControlRect less = occlusion_hint_box(WIN_INPUT,T_key_repeat_less_delay);
  assert(linux_surface_tap(less.x+less.w/2,less.y+less.h/2,WIDTH,HEIGHT-LINUX_STATUS_HEIGHT));
  filter_request("status","v1\t0\t200\n");
  key(KEY_RIGHT);
  key(KEY_UP);
  key(KEY_SPACE);
  filter_request("status","v1\t1\t300\n");
  filter_request("set\t250","E\tinvalid\n");
  keyboard_filters_load();
  filter_request("status","v1\t1\t300\n");
  key(KEY_ESCAPE);
  linux_open_panel(WIN_QUICK_LAUNCH);
  desktop_select_input(0);
  char *text = desktop_clipboard_editor();
  input_count = 2;
  inputs[0] = (struct DesktopInput){.fd=90};
  inputs[1] = (struct DesktopInput){.fd=91};

  input_key(&inputs[0],KEY_A,1,0);
  uint64_t at = slow_presses[0].at;
  assert(slow_input_wait(at-1,80) == 1 && slow_input_wait(at,80) == 0);
  slow_input_tick(at-1);
  input_key(&inputs[0],KEY_A,2,0);
  assert(!*text && !linux_physical_key_held(KEY_A));
  input_key(&inputs[0],KEY_A,0,0);
  slow_input_tick(at);
  assert(!*text && slow_input_wait(at,80) == 80);

  input_key(&inputs[1],KEY_LEFTSHIFT,1,0);
  input_key(&inputs[0],KEY_B,1,0);
  slow_input_tick(slow_presses[1].at);
  assert(!strcmp(text,"B"));
  input_key(&inputs[0],KEY_B,0,0);
  input_key(&inputs[1],KEY_LEFTSHIFT,0,0);

  assert(!mouse_keys_enabled());
  input_key(&inputs[1],KEY_LEFTCTRL,1,0);
  input_key(&inputs[1],KEY_LEFTMETA,1,0);
  input_key(&inputs[0],KEY_F6,1,0);
  slow_input_tick(slow_presses[2].at);
  assert(mouse_keys_enabled());
  input_key(&inputs[0],KEY_F6,0,0);
  input_key(&inputs[1],KEY_LEFTMETA,0,0);
  input_key(&inputs[1],KEY_LEFTCTRL,0,0);
  mouse_keys_toggle();
  assert(!mouse_keys_enabled());

  repeat_request("custom\t250\t25","v1\tcustom\t250\t25\n");
  input_key(&inputs[0],KEY_C,1,0);
  assert(!key_repeat_pending());
  slow_input_tick(slow_presses[0].at);
  assert(!strcmp(text,"Bc") && key_repeat_pending());
  wait_for_repeat();
  input_key(&inputs[0],KEY_C,0,0);
  assert(!strcmp(text,"Bcc") && !key_repeat_pending());

  input_key(&inputs[0],KEY_D,1,0);
  at = slow_presses[0].at;
  slow_input_forget(inputs[0].fd,-1);
  slow_input_tick(at);
  input_key(&inputs[0],KEY_D,0,0);
  assert(!strcmp(text,"Bcc"));
  input_key(&inputs[1],KEY_E,1,0);
  at = slow_presses[0].at;
  linux_reset_input_modifiers();
  slow_input_tick(at);
  input_key(&inputs[1],KEY_E,0,0);
  assert(!strcmp(text,"Bcc"));
  input_key(&inputs[0],KEY_F,1,0);
  at = slow_presses[0].at;
  assert(shell_settings_open_page("slow-keys"));
  slow_input_tick(at);
  window_close(WIN_INPUT);
  input_key(&inputs[0],KEY_F,0,0);
  assert(!strcmp(text,"Bcc"));

  input_key(&inputs[0],KEY_G,1,0);
  at = slow_presses[0].at;
  filter_request("off","v1\t0\t300\n");
  slow_input_tick(at);
  input_key(&inputs[0],KEY_G,2,0);
  input_key(&inputs[0],KEY_G,0,0);
  assert(!strcmp(text,"Bcc"));
  input_key(&inputs[0],KEY_G,1,0);
  input_key(&inputs[0],KEY_G,0,0);
  assert(!strcmp(text,"Bccg"));
  input_count = 0;
  window_close(WIN_QUICK_LAUNCH);
}

static void check_bounce_keys(void) {
  filter_request("bounce\tstatus","v1\t0\t300\n");
  assert(shell_settings_open_page("bounce-keys") && window_focus() == WIN_INPUT);
  for (unsigned locale = 0; locale < UI_LANGUAGE_COUNT; ++locale) {
    desktop_set_language(locale);
    render();
    assert(text_width(tr(T_bounce_keys_hint)) < window_get(WIN_INPUT)->w-38);
    assert(occlusion_hint_box(WIN_INPUT,T_key_repeat_more_delay).w == 40);
  }
  struct ControlRect more = occlusion_hint_box(WIN_INPUT,T_key_repeat_more_delay);
  assert(linux_surface_tap(more.x+more.w/2,more.y+more.h/2,WIDTH,HEIGHT-LINUX_STATUS_HEIGHT));
  key(KEY_UP);
  key(KEY_UP);
  key(KEY_SPACE);
  filter_request("bounce\tstatus","v1\t1\t400\n");
  filter_request("bounce\tset\t99","E\tinvalid\n");
  keyboard_filters_load();
  filter_request("status","v1\t0\t300\n");
  filter_request("bounce\tstatus","v1\t1\t400\n");
  key(KEY_ESCAPE);
  linux_open_panel(WIN_QUICK_LAUNCH);
  desktop_select_input(0);
  const char *text = desktop_clipboard_editor();
  assert(text && !*text);
  repeat_request("device","v1\tdevice\t250\t25\n");
  input_count = 2;
  inputs[0] = (struct DesktopInput){.fd=90,.monotonic_clock=true};
  inputs[1] = (struct DesktopInput){.fd=91};

  /* 整批資料一次讀取，應以裝置時間分辨誤觸、正常輸入及長按重複。 */
  const struct input_event events[] = {
    {.type=EV_KEY,.code=KEY_A,.value=1,.input_event_sec=1},
    {.type=EV_KEY,.code=KEY_A,.value=0,.input_event_sec=1,.input_event_usec=50000},
    {.type=EV_KEY,.code=KEY_A,.value=1,.input_event_sec=1,.input_event_usec=100000},
    {.type=EV_KEY,.code=KEY_B,.value=1,.input_event_sec=1,.input_event_usec=150000},
    {.type=EV_KEY,.code=KEY_B,.value=0,.input_event_sec=1,.input_event_usec=160000},
    {.type=EV_KEY,.code=KEY_A,.value=2,.input_event_sec=1,.input_event_usec=500000},
    {.type=EV_KEY,.code=KEY_A,.value=0,.input_event_sec=1,.input_event_usec=550000},
    {.type=EV_KEY,.code=KEY_A,.value=1,.input_event_sec=1,.input_event_usec=600000},
    {.type=EV_KEY,.code=KEY_A,.value=2,.input_event_sec=2},
    {.type=EV_KEY,.code=KEY_A,.value=0,.input_event_sec=2,.input_event_usec=50000},
  };
  report(0,events,sizeof events/sizeof events[0]);
  assert(!strcmp(text,"abaa"));
  input_key(&inputs[1],KEY_A,1,2100);
  input_key(&inputs[1],KEY_A,0,2110);
  assert(!strcmp(text,"abaaa"));

  filter_request("on","v1\t1\t300\n");
  input_key(&inputs[0],KEY_A,1,2449);
  assert(inputs[0].keys[KEY_A] == INPUT_KEY_REJECTED && !slow_press_count);
  input_key(&inputs[0],KEY_A,0,2449);
  input_key(&inputs[0],KEY_A,1,2450);
  assert(slow_press_count == 1 && !strcmp(text,"abaaa"));
  slow_input_tick(slow_presses[0].at);
  input_key(&inputs[0],KEY_A,0,2750);
  assert(!strcmp(text,"abaaaa"));
  filter_request("off","v1\t0\t300\n");

  input_key(&inputs[0],KEY_A,1,2800);
  assert(inputs[0].keys[KEY_A] == INPUT_KEY_REJECTED);
  filter_request("bounce\toff","v1\t0\t400\n");
  input_key(&inputs[0],KEY_A,2,3200);
  input_key(&inputs[0],KEY_A,0,3210);
  assert(!strcmp(text,"abaaaa"));
  filter_request("bounce\ton","v1\t1\t400\n");
  input_key(&inputs[0],KEY_A,1,3220);
  input_key(&inputs[0],KEY_A,0,3230);
  linux_reset_input_modifiers();
  input_key(&inputs[0],KEY_A,1,3240);
  input_key(&inputs[0],KEY_A,0,3250);
  assert(!strcmp(text,"abaaaaaa"));
  input_key(&inputs[0],KEY_A,1,3260);
  assert(inputs[0].keys[KEY_A] == INPUT_KEY_REJECTED);
  const struct input_event dropped = {.type=EV_SYN,.code=SYN_DROPPED};
  report(0,&dropped,1);
  input_key(&inputs[0],KEY_A,1,3270);
  input_key(&inputs[0],KEY_A,0,3280);
  assert(!strcmp(text,"abaaaaaaa"));
  filter_request("bounce\toff","v1\t0\t400\n");
  input_count = 0;
  window_close(WIN_QUICK_LAUNCH);
}

static void sticky_request(const char *command,const char *expected) {
  char response[24];
  assert(sticky_keys_request(command,response,sizeof response));
  assert(!strcmp(response,expected));
}

static void physical_tap(unsigned device,unsigned code) {
  input_key(&inputs[device],code,1,0);
  input_key(&inputs[device],code,0,0);
}

static void check_sticky_keys(void) {
  sticky_request("status","v1\t0\t0\n");
  assert(shell_settings_open_page("sticky-keys") && window_focus() == WIN_INPUT);
  for (unsigned locale = 0; locale < UI_LANGUAGE_COUNT; ++locale) {
    desktop_set_language(locale);
    render();
    assert(text_width(tr(T_sticky_keys_hint)) < window_get(WIN_INPUT)->w-38);
    assert(text_width(tr(T_sticky_keys_lock_hint)) < window_get(WIN_INPUT)->w-38);
  }
  key(KEY_SPACE);
  sticky_request("status","v1\t1\t0\n");
  key(KEY_TAB);
  key(KEY_ENTER);
  sticky_request("status","v1\t1\t1\n");
  key(KEY_SPACE);
  sticky_keys_load();
  sticky_request("status","v1\t1\t0\n");
  key(KEY_ESCAPE);
  linux_open_panel(WIN_QUICK_LAUNCH);
  desktop_set_language(1);
  desktop_select_input(0);
  const char *text = desktop_clipboard_editor();
  assert(text && !*text);
  input_count = 2;
  inputs[0] = (struct DesktopInput){.fd=90};
  inputs[1] = (struct DesktopInput){.fd=91};
  physical_tap(0,KEY_LEFTSHIFT);
  assert(desktop_input_option() != 0 && !linux_sticky_keys_state());
  physical_tap(0,KEY_RIGHTSHIFT);
  assert(!desktop_input_option() && !linux_sticky_keys_state());

  assert(!mouse_keys_enabled());
  physical_tap(0,KEY_LEFTCTRL);
  assert(linux_sticky_keys_state() == STICKY_KEYS_WAITING && !linux_physical_key_held(KEY_LEFTCTRL));
  physical_tap(1,KEY_RIGHTMETA);
  physical_tap(0,KEY_F6);
  assert(mouse_keys_enabled() && !linux_sticky_keys_state());
  mouse_keys_toggle();
  assert(!mouse_keys_enabled());

  sticky_request("shift\ton","v1\t1\t1\n");
  physical_tap(0,KEY_LEFTSHIFT);
  assert(linux_sticky_keys_state() == STICKY_KEYS_WAITING && !desktop_input_option());
  physical_tap(1,KEY_A);
  physical_tap(1,KEY_B);
  assert(!strcmp(text,"Ab") && !linux_sticky_keys_state());
  physical_tap(0,KEY_RIGHTSHIFT);
  physical_tap(0,KEY_RIGHTSHIFT);
  assert(linux_sticky_keys_state() == STICKY_KEYS_LOCKED);
  physical_tap(1,KEY_C);
  physical_tap(1,KEY_D);
  physical_tap(0,KEY_RIGHTSHIFT);
  physical_tap(1,KEY_E);
  assert(!strcmp(text,"AbCDe") && !linux_sticky_keys_state());

  /* 同時按住修飾鍵仍會在實體鍵盤放開時結束。 */
  input_key(&inputs[0],KEY_LEFTSHIFT,1,0);
  physical_tap(1,KEY_F);
  assert(linux_physical_key_held(KEY_LEFTSHIFT));
  input_key(&inputs[0],KEY_LEFTSHIFT,0,0);
  assert(!strcmp(text,"AbCDeF") && !linux_sticky_keys_state());

  repeat_request("custom\t250\t25","v1\tcustom\t250\t25\n");
  physical_tap(0,KEY_LEFTSHIFT);
  input_key(&inputs[1],KEY_G,1,0);
  assert(!strcmp(text,"AbCDeFG") && key_repeat_pending());
  wait_for_repeat();
  input_key(&inputs[1],KEY_G,0,0);
  assert(!strcmp(text,"AbCDeFGG") && !key_repeat_pending());

  physical_tap(0,KEY_LEFTSHIFT);
  physical_tap(1,KEY_ESC);
  assert(!linux_sticky_keys_state() && window_focus() == WIN_QUICK_LAUNCH);
  physical_tap(0,KEY_LEFTCTRL);
  assert(shell_settings_open_page("sticky-keys"));
  poll_inputs();
  assert(!linux_sticky_keys_state());
  window_close(WIN_INPUT);
  physical_tap(0,KEY_LEFTSHIFT);
  linux_reset_input_modifiers();
  assert(!linux_sticky_keys_state());

  filter_request("on","v1\t1\t300\n");
  physical_tap(0,KEY_LEFTSHIFT);
  assert(!linux_sticky_keys_state() && !slow_press_count);
  input_key(&inputs[0],KEY_LEFTSHIFT,1,0);
  slow_input_tick(slow_presses[0].at);
  input_key(&inputs[0],KEY_LEFTSHIFT,0,0);
  assert(linux_sticky_keys_state() == STICKY_KEYS_WAITING);
  filter_request("off","v1\t0\t300\n");
  linux_reset_input_modifiers();
  linux_open_panel(WIN_CALCULATOR);
  assert(window_focus() == WIN_CALCULATOR);
  physical_tap(0,KEY_LEFTALT);
  physical_tap(1,KEY_TAB);
  assert(window_focus() == WIN_QUICK_LAUNCH && !windows_switcher_active() && !linux_sticky_keys_state());
  window_close(WIN_CALCULATOR);
  sticky_request("off","v1\t0\t1\n");
  assert(!linux_sticky_keys_state());
  input_count = 0;
  window_close(WIN_QUICK_LAUNCH);
}

int main(int argc,char **argv) {
  mouse_settings_load();
  touchpad_settings_load();
  key_repeat_load();
  keyboard_filters_load();
  sticky_keys_load();
  if (argc == 2) {
    const bool available = strcmp(argv[1],"--locked") != 0;
    if (!strcmp(argv[1],"--touchpad")) touchpad_settings_devices(2,1);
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
  check_touchpad_panel();
  check_touchpad_workspaces();
  check_repeat();
  check_slow_keys();
  check_bounce_keys();
  check_sticky_keys();
  puts("滑鼠、按鍵重複、慢速鍵、防連按、暫留按鍵、四語介面與偏好保存通過。");
}
