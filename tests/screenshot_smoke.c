/* 使用正式桌面事件、實際 framebuffer 轉換與非特權 PNG 工作程序。 */
#undef NDEBUG
#define main agenticos_platform_main
#include "../linux/shell/platform.c"
#undef main
#include "../linux/input/clipboard.h"
#include "../linux/apps/app-view.h"
#include "../linux/files/file-picker.h"
#include "../linux/input/keyboard.h"
#include "../linux/shell/shell-menu.h"
#include "strings.h"
#include <assert.h>
#include <sys/wait.h>

enum { W = 960, H = 600, SCALE = 2, STRIDE = (H*SCALE+3)*4 };
static uint32_t logical[W*H];
static uint8_t framebuffer[(W*SCALE+2)*STRIDE];
static unsigned columns[H*SCALE], rows[W*SCALE];
static char captures[6][PATH_MAX];
void occlusion_begin(uint32_t *, int, int);
void occlusion_present(void);
void occlusion_draw_scene(void);
struct ControlRect occlusion_hint_box(enum WinId,unsigned);

static void check_pixels(void) {
  /* RGB565 含列尾留白，轉向後以有方向性的圖案檢查裁切。 */
  uint16_t colors[] = {0xf800,0x07e0,0x001f,0,0x0000,0xffff,0xffe0,0};
  struct BootPanel p = {(uint8_t *)colors,8,3,2,2,0,{11,5},{5,6},{0,5},{0,0},NULL};
  const uint8_t red[] = {255,0,0}, green[] = {0,255,0}, white[] = {255,255,255}, blue[] = {0,0,255};
  struct CaptureImage image = screenshot_pixels(&p,(struct Region){0,0,3,2});
  assert(image.rgb && image.width == 3 && image.height == 2);
  assert(!memcmp(image.rgb,red,3) && !memcmp(image.rgb+3,green,3));
  free(image.rgb);
  p.rotation = 90;
  image = screenshot_pixels(&p,(struct Region){1,0,2,2});
  assert(image.rgb && image.width == 2 && image.height == 2);
  assert(!memcmp(image.rgb,blue,3) && !memcmp(image.rgb+6,green,3) && !memcmp(image.rgb+9,white,3));
  free(image.rgb);
  p.rotation = 180;
  image = screenshot_pixels(&p,(struct Region){0,0,2,2});
  assert(image.rgb && !memcmp(image.rgb,white,3) && !memcmp(image.rgb+9,red,3));
  free(image.rgb);
  p.rotation = 270;
  image = screenshot_pixels(&p,(struct Region){0,0,2,2});
  assert(image.rgb && !memcmp(image.rgb+3,red,3) && !memcmp(image.rgb+6,white,3));
  free(image.rgb);
  assert(!screenshot_pixels(&p,(struct Region){1,0,3,2}).rgb);
  const uint32_t corners[] = {0xff0000,0x0000ff,0xffff00,0x000000};
  for (unsigned i = 0; i < 4; ++i) {
    p.rotation = i*90;
    struct FrameSpec frame = {.sw=i%2 ? 2 : 3,.sh=i%2 ? 3 : 2,.dw=3,.dh=2,.rotation=p.rotation};
    struct ColorSample sample = {0};
    assert(color_meter_sample(&p,&frame,0,0,&sample) && sample.valid);
    assert(sample.colors[COLOR_SAMPLES/2] == corners[i] && sample.colors[0] == corners[i]);
    assert(!color_meter_sample(&p,&frame,frame.sw,0,&sample));
  }
  uint8_t rgb24[] = {0,0,255,0,255,0,0,0};
  p = (struct BootPanel){rgb24,8,2,1,3,0,{16,8},{8,8},{0,8},{0,0},NULL};
  image = screenshot_pixels(&p,(struct Region){0,0,2,1});
  assert(image.rgb && !memcmp(image.rgb,red,3) && !memcmp(image.rgb+3,green,3));
  free(image.rgb);
}

static void setup_panel(void) {
  panel = framebuffer;
  screen.width = W;
  screen.height = H;
  screen.pixels = logical;
  screen.stride = W;
  angle = 90;
  panel_w = W*SCALE;
  panel_h = H*SCALE;
  var = (struct fb_var_screeninfo){
      .xres=H*SCALE,.yres=W*SCALE,.xoffset=1,.yoffset=2,.bits_per_pixel=32,
      .red={16,8,0},.green={8,8,0},.blue={0,8,0},.transp={24,8,0}};
  fix.line_length = STRIDE;
  fb = STDIN_FILENO;
  map_x = columns;
  map_y = rows;
  for (unsigned x = 0; x < var.xres; ++x) map_x[x] = (var.xres-1-x)/SCALE;
  for (unsigned y = 0; y < var.yres; ++y) map_y[y] = y/SCALE;
  occlusion_begin(logical,W,H);
  windows_size(W,H-LINUX_STATUS_HEIGHT);
  desktop_set_language(1);
  on_frame('@',"advanced");
  occlusion_present();
}

static void key(unsigned scan) { on_key(scan,true); on_key(scan,false); }
static unsigned panel_color(unsigned x, unsigned y) {
  struct CaptureImage pixel = linux_capture_panel((struct Region){x,y,1,1});
  assert(pixel.rgb);
  unsigned rgb = (unsigned)pixel.rgb[0]<<16 | (unsigned)pixel.rgb[1]<<8 | pixel.rgb[2];
  free(pixel.rgb);
  return rgb;
}
static void tap(int x, int y) {
  linux_pointer(x,y,false,true);
  linux_pointer(x,y,true,true);
  linux_pointer(x,y,false,true);
}

static void finish_active_capture(void) {
  uint64_t deadline = now()+10000;
  while (screenshot_saving() && now() < deadline) {
    struct pollfd p = {screenshot_fd(),screenshot_events(),0};
    poll(&p,1,10);
    screenshot_poll(p.revents);
  }
  assert(!screenshot_saving() && window_focus() == WIN_SCREENSHOT);
}

static void wait_for_capture(void) {
  assert(screenshot_pending());
  occlusion_present();
  assert(screenshot_saving());
  finish_active_capture();
}

static void verify_png(const char *path, unsigned width, unsigned height) {
  struct stat file;
  assert(!stat(path,&file) && file.st_uid != 0 && (file.st_mode & 0777) == 0600);
  FILE *png = fopen(path,"rb");
  uint8_t info[24];
  assert(png && fread(info,1,sizeof info,png) == sizeof info && !fclose(png));
  assert(!memcmp(info,"\x89PNG\r\n\x1a\n",8));
  assert(((unsigned)info[18]<<8 | info[19]) == width && ((unsigned)info[22]<<8 | info[23]) == height);
}

static void finish_capture(const char *folder, int index, unsigned width, unsigned height) {
  wait_for_capture();
  DIR *root = opendir(folder);
  assert(root);
  struct dirent *entry;
  int count = 0;
  while ((entry = readdir(root))) {
    if (strncmp(entry->d_name,"Screenshot_",11)) continue;
    ++count;
    char path[PATH_MAX];
    int size = snprintf(path,sizeof path,"%s/%s",folder,entry->d_name);
    assert(size > 0 && (size_t)size < sizeof path);
    bool seen = false;
    for (int i = 0; i < index; ++i) if (!strcmp(path,captures[i])) seen = true;
    if (!seen) snprintf(captures[index],sizeof captures[index],"%s",path);
  }
  closedir(root);
  assert(count == index+1 && captures[index][0]);
  verify_png(captures[index],width,height);
}

static void select_area(void) {
  on_key(KEY_LEFT_SUPER,true);
  on_key(KEY_LEFT_SHIFT,true);
  key(KEY_4);
  on_key(KEY_LEFT_SHIFT,false);
  on_key(KEY_LEFT_SUPER,false);
  assert(screenshot_selecting());
}

static void open_capture_panel(void) {
  on_key(KEY_LEFT_SUPER,true);
  on_key(KEY_LEFT_SHIFT,true);
  key(KEY_5);
  on_key(KEY_LEFT_SHIFT,false);
  on_key(KEY_LEFT_SUPER,false);
  assert(window_focus() == WIN_SCREENSHOT);
}

static void panel_tap(int x,int y) {
  const struct Window *window = window_get(WIN_SCREENSHOT);
  tap(window->x+2+x,window->y+36+LINUX_STATUS_HEIGHT+y);
}
static void tap_panel_icon(unsigned hint) {
  occlusion_draw_scene();
  struct ControlRect target = occlusion_hint_box(WIN_SCREENSHOT,hint);
  assert(target.w == 40 && target.h == 36);
  tap(target.x+target.w/2,target.y+target.h/2+LINUX_STATUS_HEIGHT);
}

static void expect_image_preview(void) {
  assert(window_focus() == WIN_FILES);
  uint64_t deadline = now()+7000;
  while (!files_image_visible() && now() < deadline) {
    struct pollfd p = {files_fd(),POLLIN,0};
    poll(&p,1,10);
    files_poll();
  }
  assert(files_image_visible());
}

static void save_timer_preview(void) {
  const char *name = getenv("AOS_TIMER_PREVIEW");
  if (!name) return;
  occlusion_present();
  struct CaptureImage frame = linux_capture_panel((struct Region){0,0,W,H});
  assert(frame.rgb);
  FILE *output = fopen(name,"wb");
  assert(output && fprintf(output,"P6\n%u %u\n255\n",frame.width,frame.height) > 0);
  assert(fwrite(frame.rgb,3,(size_t)frame.width*frame.height,output) == (size_t)frame.width*frame.height);
  assert(!fclose(output));
  free(frame.rgb);
}

static void check_countdown(const char *folder) {
  window_close(WIN_FILES);
  occlusion_present();
  unsigned clean = panel_color(W-290,LINUX_STATUS_HEIGHT+33);
  unsigned closed_menu = panel_color(30,LINUX_STATUS_HEIGHT+17);
  open_capture_panel();
  panel_tap(161,96);
  panel_tap(32,26);
  assert(!screenshot_pending() && screenshot_wait(now(),1001) <= 1000);
  occlusion_present();
  assert(panel_color(W-290,LINUX_STATUS_HEIGHT+33) != clean);
  linux_pointer(W-50,LINUX_STATUS_HEIGHT+33,true,false);
  linux_pointer(W-50,LINUX_STATUS_HEIGHT+33,false,false);
  assert(!screenshot_pending() && screenshot_wait(now(),1001) == 1001 && window_focus() == WIN_SCREENSHOT);

  /* 另外兩個選項在截止前仍等待，到期才允許呈現截圖影格。 */
  const unsigned durations[] = {5,10};
  for (unsigned i = 0; i < sizeof durations/sizeof *durations; ++i) {
    panel_tap(270+(int)i*110,96);
    panel_tap(32,26);
    uint64_t started = now();
    screenshot_tick(started+1000*durations[i]-500);
    assert(!screenshot_pending() && screenshot_wait(started+1000*durations[i]-500,1001) <= 500);
    screenshot_tick(started+1000*durations[i]+50);
    assert(screenshot_pending());
    screenshot_cancel();
    open_capture_panel();
  }

  panel_tap(161,96);
  panel_tap(32,26);
  uint64_t began = now();
  linux_status_tap(16,W);
  occlusion_present();
  unsigned menu = panel_color(30,LINUX_STATUS_HEIGHT+17);
  assert(menu != closed_menu);
  while (!screenshot_pending() && now()-began < 4000) {
    screenshot_tick(now());
    if (!screenshot_pending()) poll(NULL,0,10);
  }
  assert(screenshot_pending() && now()-began >= 2950);
  finish_capture(folder,3,W*SCALE,H*SCALE);
  assert(panel_color(W-290,LINUX_STATUS_HEIGHT+33) == clean);
  assert(panel_color(30,LINUX_STATUS_HEIGHT+17) == menu);
  shell_menu_close();

  tap_panel_icon(T_files_copy_path);
  char copied[CLIPBOARD_CAPACITY];
  assert(clipboard_paste(copied) && !strcmp(copied,captures[3]));
  save_timer_preview();
  tap_panel_icon(T_files_search_locate);
  assert(window_focus() == WIN_FILES && !files_image_visible());
  window_close(WIN_FILES);
  tap_panel_icon(T_screenshot_open);
  expect_image_preview();
  window_close(WIN_FILES);
  tap_panel_icon(T_screenshot_edit);
  on_frame(APP_DOCUMENT_FRAME,"!");
  expect_image_preview();
  verify_png(captures[3],W*SCALE,H*SCALE);
  window_close(WIN_FILES);

  open_capture_panel();
  panel_tap(128,26);
  assert(screenshot_selecting() && screenshot_wait(now(),1001) == 1001);
  linux_pointer(325,223,true,false);
  linux_pointer(38,77,false,false);
  assert(!screenshot_selecting() && !screenshot_pending() && screenshot_wait(now(),1001) <= 1000);
  screenshot_tick(now()+3100);
  finish_capture(folder,4,288*SCALE,147*SCALE);

  window_open(WIN_ABOUT);
  open_capture_panel();
  panel_tap(80,26);
  assert(!screenshot_pending() && screenshot_wait(now(),1001) <= 1000);
  window_close(WIN_ABOUT);
  screenshot_tick(now()+3100);
  assert(screenshot_pending());
  occlusion_present();
  assert(!screenshot_saving() && window_focus() == WIN_SCREENSHOT);

  panel_tap(32,26);
  assert(screenshot_wait(now(),1001) <= 1000);
  linux_reset_input_modifiers();
  screenshot_tick(now()+3100);
  assert(!screenshot_pending() && !screenshot_saving());
  key(KEY_PRINT_SCREEN);
  finish_capture(folder,5,W*SCALE,H*SCALE);
  puts("倒數、選單保留、觸控取消、延遲區域、失效視窗、輸入重置和路徑操作通過。");
}

static void wait_picker(void) {
  uint64_t deadline = now()+6000;
  while (file_picker_fd() >= 0 || file_picker_reap_pending()) {
    struct pollfd pending = {file_picker_fd(),POLLIN,0};
    poll(&pending,1,10);
    file_picker_poll();
    assert(now() < deadline);
  }
}

static void check_destination(const char *home) {
  char selected[PATH_MAX], path[PATH_MAX];
  struct stat owner;
  assert(snprintf(selected,sizeof selected,"%s/截圖 工作",home) > 0);
  assert(!stat(home,&owner) && !mkdir(selected,0700) && !chown(selected,owner.st_uid,owner.st_gid));
  open_capture_panel();
  tap_panel_icon(T_screenshot_destination);
  assert(window_focus() == WIN_FILE_PICKER && file_picker_belongs_to(WIN_SCREENSHOT));
  wait_picker();
  assert(file_picker_key(KEY_L,true,true,false) && file_picker_editor());
  snprintf(file_picker_editor(),DESKTOP_EDIT_BYTES,"%s",selected);
  file_picker_submit();
  wait_picker();
  const struct Window *picker = window_get(WIN_FILE_PICKER);
  file_picker_tap(picker->w-90,picker->h-69,picker->w-4,picker->h-40);
  wait_picker();
  assert(window_focus() == WIN_SCREENSHOT);
  panel_tap(30,96);
  panel_tap(32,26);
  wait_for_capture();
  DIR *directory = opendir(selected);
  assert(directory);
  unsigned count = 0;
  for (struct dirent *entry; (entry = readdir(directory));) {
    if (!strncmp(entry->d_name,"Screenshot_",11)) {
      assert(snprintf(path,sizeof path,"%s/%s",selected,entry->d_name) > 0);
      verify_png(path,W*SCALE,H*SCALE);
      count++;
    }
  }
  assert(!closedir(directory) && count == 1);
  tap_panel_icon(T_screenshot_destination_default);
  window_close(WIN_SCREENSHOT);
  puts("截圖面板可透過檔案選擇器切換儲存目錄。");
}

enum CaptureTestState { DESKTOP_ACTIVE, DESKTOP_LOCKED, DESKTOP_BLANKING };
enum CaptureTestInput { NO_INPUT, DRAG_AREA, CANCEL_SELECTION, CANCEL_TIMER, STOP_RECORDING };

static int terminal_capture_with_input(char *const args[], enum CaptureTestState desktop,
                                       enum CaptureTestInput input, char path[PATH_MAX]) {
  int output;
  pid_t pid = desktop_start_helper("/opt/agenticos/agenticos",args,&output,false);
  assert(pid > 0 && !fcntl(output,F_SETFL,O_NONBLOCK));
  assert(!shutdown(output,SHUT_WR));
  size_t length = 0;
  uint64_t deadline = now()+10000;
  uint64_t record_started = 0;
  pid_t stopper = -1;
  int status;
  for (;;) {
    struct pollfd fds[DESKTOP_OPEN_FDS+3];
    desktop_open_waiters(fds);
    fds[DESKTOP_OPEN_FDS] = (struct pollfd){screenshot_fd(),screenshot_events(),0};
    fds[DESKTOP_OPEN_FDS+1] = (struct pollfd){output,POLLIN,0};
    fds[DESKTOP_OPEN_FDS+2] = (struct pollfd){screenshot_client_fd(),0,0};
    poll(fds,DESKTOP_OPEN_FDS+3,10);
    screenshot_client_poll(fds[DESKTOP_OPEN_FDS+2].revents);
    desktop_open_poll(fds,now(),desktop != DESKTOP_LOCKED);
    if (screenshot_selecting() && input == DRAG_AREA) {
      linux_pointer(38,77,true,false);
      linux_pointer(148,147,true,false);
      linux_pointer(148,147,false,false);
      input = NO_INPUT;
    } else if ((input == CANCEL_SELECTION && screenshot_selecting()) ||
               (input == CANCEL_TIMER && screenshot_wait(now(),2000) < 2000)) {
      key(KEY_ESCAPE);
      input = NO_INPUT;
    }
    screenshot_tick(now());
    if (screenshot_pending()) {
      if (desktop == DESKTOP_BLANKING) {
        screen_awake = false;
        screenshot_presented(W,H);
        screen_awake = true;
      } else occlusion_present();
    }
    if (input == STOP_RECORDING && screenshot_saving()) {
      if (!record_started) record_started = now();
      if (now()-record_started >= 280) {
        int acknowledgement;
        char *stop[] = {"agenticos","--screen-record","stop",NULL};
        stopper = desktop_start_helper("/opt/agenticos/agenticos",stop,&acknowledgement,false);
        assert(stopper > 0 && !close(acknowledgement));
        input = NO_INPUT;
      } else {
        desktop_invalidate();
        occlusion_present();
      }
    }
    screenshot_poll(fds[DESKTOP_OPEN_FDS].revents);
    ssize_t n = read(output,path+length,PATH_MAX-length-1);
    if (n > 0) length += (size_t)n;
    else if (!n) break;
    else assert(errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR);
    assert(length < PATH_MAX-1 && now() < deadline);
  }
  assert(!close(output) && waitpid(pid,&status,0) == pid && WIFEXITED(status));
  if (stopper > 0) {
    int result;
    assert(waitpid(stopper,&result,0) == stopper && WIFEXITED(result) && !WEXITSTATUS(result));
  }
  path[length] = 0;
  return WEXITSTATUS(status);
}

static void check_recording(const char *home) {
  window_close(WIN_ABOUT);
  open_capture_panel();
  tap_panel_icon(T_screen_record_full);
  assert(screenshot_pending());
  occlusion_present();
  assert(screenshot_saving());
  uint64_t first_frame_deadline = now()+3000;
  while (screenshot_events() & POLLOUT) {
    struct pollfd events = {screenshot_fd(),screenshot_events(),0};
    poll(&events,1,10);
    screenshot_poll(events.revents);
    assert(now() < first_frame_deadline);
  }
  uint64_t sample_at = now()+100;
  force_present = true;
  screenshot_record_frame(sample_at,W,H,true);
  assert(!(screenshot_events() & POLLOUT) && screenshot_wait(sample_at,2000) == 2000);
  force_present = false;
  assert(screenshot_wait(sample_at,2000) == 0);
  screenshot_record_frame(sample_at,W,H,false);
  assert(screenshot_events() & POLLOUT);
  struct ControlRect stop;
  assert(screenshot_overlay_hit(W-42,34,W,&stop));
  poll(NULL,0,150);
  desktop_invalidate();
  occlusion_present();
  tap(stop.x+stop.w/2,stop.y+stop.h/2+LINUX_STATUS_HEIGHT);
  assert(!screenshot_overlay_hit(W-42,34,W,NULL));
  finish_active_capture();
  tap_panel_icon(T_files_copy_path);
  char full[CLIPBOARD_CAPACITY];
  assert(clipboard_paste(full) && strstr(full,"Videos/Recordings/Screen-recording_") && !access(full,R_OK));
  window_close(WIN_SCREENSHOT);

  char path[PATH_MAX], received[PATH_MAX], expected[PATH_MAX];
  assert(snprintf(path,sizeof path,"%s/clip-cli.mkv",home) > 0);
  assert(snprintf(expected,sizeof expected,"%s\n",path) > 0);
  char *region[] = {"agenticos","--screen-record","--area","37,62,180,90","--output",path,NULL};
  assert(!terminal_capture_with_input(region,DESKTOP_ACTIVE,STOP_RECORDING,received));
  assert(!strcmp(received,expected));
  struct stat before, after;
  assert(!stat(path,&before) && before.st_uid != 0 && (before.st_mode & 0777) == 0600);
  assert(terminal_capture_with_input(region,DESKTOP_ACTIVE,STOP_RECORDING,received) != 0);
  assert(!stat(path,&after) && after.st_ino == before.st_ino);
  assert(snprintf(path,sizeof path,"%s/locked.mkv",home) > 0);
  assert(terminal_capture_with_input(region,DESKTOP_LOCKED,NO_INPUT,received) != 0);
  assert(access(path,F_OK) && errno == ENOENT);

  int wire[2];
  char request[PATH_MAX+24];
  assert(snprintf(path,sizeof path,"%s/blanking.mkv",home) > 0);
  assert(snprintf(request,sizeof request,"va37,62,180,90\n%s",path) > 0);
  assert(!socketpair(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0,wire));
  assert(!shutdown(wire[0],SHUT_WR) && screenshot_request(request,wire[1]));
  occlusion_present();
  assert(screenshot_overlay_hit(W-42,34,W,NULL));
  screen_awake = false;
  screenshot_tick(now());
  screen_awake = true;
  assert(!screenshot_overlay_hit(W-42,34,W,NULL));
  uint64_t deadline = now()+10000;
  while (screenshot_saving() && now() < deadline) {
    struct pollfd p = {screenshot_fd(),screenshot_events(),0};
    poll(&p,1,10);
    screenshot_poll(p.revents);
  }
  assert(!screenshot_saving());
  int count = (int)read(wire[0],received,sizeof received);
  assert(count == (int)strlen(path)+2 && received[0] == 0 && !strcmp(received+1,path));
  assert(!close(wire[0]) && !access(path,R_OK));
  puts("螢幕錄影面板、停止控制、區域 CLI、同名保護、權限、鎖定及熄屏自動保存通過。");
}

static int terminal_capture(char *const args[], enum CaptureTestState desktop, char path[PATH_MAX]) {
  return terminal_capture_with_input(args,desktop,NO_INPUT,path);
}

static void check_terminal_capture(const char *home) {
  desktop_open_start();
  char output[PATH_MAX], received[PATH_MAX], expected[PATH_MAX];
  char *full[] = {"agenticos","--screenshot",NULL};
  assert(!terminal_capture(full,DESKTOP_ACTIVE,received));
  char *end = strrchr(received,'\n');
  assert(end && !end[1]);
  *end = 0;
  assert(snprintf(expected,sizeof expected,"%s/Pictures/Screenshots/",home) > 0);
  assert(!strncmp(received,expected,strlen(expected)));
  verify_png(received,W*SCALE,H*SCALE);
  assert(snprintf(output,sizeof output,"%s/指定的 PNG.png",home) > 0);
  assert(snprintf(expected,sizeof expected,"%s\n",output) > 0);
  char *area[] = {"agenticos","--screenshot","--area","37,62,180,90","--output",output,NULL};
  assert(!terminal_capture(area,DESKTOP_ACTIVE,received) && !strcmp(received,expected));
  assert(!window_get(WIN_SCREENSHOT)->open);
  verify_png(output,180*SCALE,90*SCALE);
  struct stat original, remaining;
  assert(!stat(output,&original));
  assert(terminal_capture(area,DESKTOP_ACTIVE,received) != 0 && !*received);
  assert(!stat(output,&remaining) && original.st_ino == remaining.st_ino);
  assert(snprintf(output,sizeof output,"%s/不應建立.png",home) > 0);
  assert(terminal_capture(area,DESKTOP_LOCKED,received) != 0 && !*received);
  assert(access(output,F_OK) && errno == ENOENT);
  assert(terminal_capture(area,DESKTOP_BLANKING,received) != 0 && !*received);
  assert(access(output,F_OK) && errno == ENOENT);
  area[3] = "900,550,100,100";
  assert(terminal_capture(area,DESKTOP_ACTIVE,received) != 0 && !*received);
  assert(access(output,F_OK) && errno == ENOENT);
  window_open(WIN_ABOUT);
  const struct Window *about = window_get(WIN_ABOUT);
  char *window[] = {"agenticos","--screenshot","--window","--output",output,NULL};
  assert(!terminal_capture(window,DESKTOP_ACTIVE,received));
  verify_png(output,(unsigned)about->w*SCALE,(unsigned)about->h*SCALE);
  char *paint[] = {"agenticos","--open-with","paint",output,NULL};
  assert(!terminal_capture(paint,DESKTOP_ACTIVE,received));
  on_frame(APP_DOCUMENT_FRAME,"!");
  expect_image_preview();
  verify_png(output,(unsigned)about->w*SCALE,(unsigned)about->h*SCALE);
  window_close(WIN_FILES);
  puts("終端機擷取、選取區域、視窗、同名防護及鎖定與熄屏限制通過。");
  puts("截圖面板與命令列可將同一份 PNG 交給小畫家，停用時回到預覽。");
}

static void verify_clipboard_png(unsigned width,unsigned height) {
  const char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  size_t length;
  const char *encoded = clipboard_image(&length);
  assert(encoded && length >= 32);
  uint8_t header[24];
  for (size_t i = 0; i < 8; ++i) {
    unsigned group = 0;
    for (size_t j = 0; j < 4; ++j) {
      const char *value = strchr(alphabet,encoded[i*4+j]);
      assert(value && *value);
      group = (group<<6)|(unsigned)(value-alphabet);
    }
    header[i*3] = (uint8_t)(group>>16);
    header[i*3+1] = (uint8_t)(group>>8);
    header[i*3+2] = (uint8_t)group;
  }
  assert(!memcmp(header,"\x89PNG\r\n\x1a\n",8));
  assert(((unsigned)header[18]<<8 | header[19]) == width);
  assert(((unsigned)header[22]<<8 | header[23]) == height);
}

static void check_interactive_terminal_capture(const char *home) {
  char output[PATH_MAX], received[PATH_MAX], expected[PATH_MAX];
  assert(snprintf(output,sizeof output,"%s/選區.png",home) > 0);
  assert(snprintf(expected,sizeof expected,"%s\n",output) > 0);
  char *select[] = {"agenticos","--screenshot","--select","--delay","1","--output",output,NULL};
  uint64_t began = now();
  assert(!terminal_capture_with_input(select,DESKTOP_ACTIVE,DRAG_AREA,received));
  assert(now()-began >= 1000 && !strcmp(received,expected));
  verify_png(output,111*SCALE,71*SCALE);

  assert(snprintf(output,sizeof output,"%s/倒數.png",home) > 0);
  window_open(WIN_ABOUT);
  const struct Window *about = window_get(WIN_ABOUT);
  char *window[] = {"agenticos","--screenshot","--window","--delay","1","--output",output,NULL};
  began = now();
  assert(!terminal_capture(window,DESKTOP_ACTIVE,received) && now()-began >= 1000);
  verify_png(output,(unsigned)about->w*SCALE,(unsigned)about->h*SCALE);

  assert(snprintf(output,sizeof output,"%s/取消.png",home) > 0);
  assert(terminal_capture_with_input(select,DESKTOP_ACTIVE,CANCEL_SELECTION,received) != 0);
  assert(terminal_capture_with_input(window,DESKTOP_ACTIVE,CANCEL_TIMER,received) != 0);
  assert(access(output,F_OK) && errno == ENOENT);
  assert(!window_get(WIN_SCREENSHOT)->open && window_focus() == WIN_ABOUT);
  window[4] = "61";
  assert(terminal_capture(window,DESKTOP_ACTIVE,received) != 0);
  assert(access(output,F_OK) && errno == ENOENT);

  char *clipboard[] = {"agenticos","--screenshot","--select","--clipboard",NULL};
  assert(!terminal_capture_with_input(clipboard,DESKTOP_ACTIVE,DRAG_AREA,received) && !*received);
  verify_clipboard_png(111*SCALE,71*SCALE);
  window_close(WIN_ABOUT);
  puts("命令列選區、倒數後擷取、取消、時間限制與剪貼簿通過。");
}

static void check_disconnected_capture(const char *home) {
  const char *modes[] = {"i","d3:f","f"};
  for (unsigned i = 0; i < sizeof modes/sizeof *modes; ++i) {
    int wire[2];
    assert(!socketpair(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0,wire));
    char command[PATH_MAX+24], output[PATH_MAX];
    assert(snprintf(output,sizeof output,"%s/中斷.png",home) > 0);
    assert(snprintf(command,sizeof command,"%s\n%s",modes[i],output) > 0);
    assert(!shutdown(wire[0],SHUT_WR) && screenshot_request(command,wire[1]));
    assert(screenshot_client_fd() == wire[1]);
    struct pollfd waiting = {screenshot_client_fd(),0,0};
    assert(poll(&waiting,1,0) == 0);
    assert(!close(wire[0]));
    if (screenshot_pending()) {
      screenshot_presented(W,H);
    } else {
      assert(poll(&waiting,1,1000) == 1 && (waiting.revents & POLLHUP));
      screenshot_client_poll(waiting.revents);
    }
    assert(screenshot_client_fd() == -1 && !screenshot_pending() && !screenshot_selecting() && !screenshot_saving());
    assert(screenshot_wait(now(),2000) == 2000 && access(output,F_OK) && errno == ENOENT);
  }
  puts("命令離開後可取消選區、倒數與尚未擷取的影格。");
}

static void paste_clipboard_png(const char *directory) {
  size_t bytes;
  const char *encoded = clipboard_image(&bytes);
  assert(encoded && bytes);
  char length[24];
  snprintf(length,sizeof length,"%zu",bytes);
  char *args[] = {"agenticos","--paint-file","paste",(char *)directory,length,NULL};
  int stream;
  pid_t worker = desktop_start_helper("/opt/agenticos/agenticos",args,&stream,false);
  assert(worker > 0);
  size_t sent = 0;
  while (sent < bytes) {
    ssize_t n = send(stream,encoded+sent,bytes-sent,MSG_NOSIGNAL);
    assert(n > 0);
    sent += (size_t)n;
  }
  assert(!shutdown(stream,SHUT_WR));
  char reply[128] = {0};
  size_t received = 0;
  while (received < sizeof reply-1) {
    ssize_t n = read(stream,reply+received,sizeof reply-1-received);
    assert(n >= 0);
    if (!n) break;
    received += (size_t)n;
  }
  int status;
  assert(!close(stream) && waitpid(worker,&status,0) == worker && WIFEXITED(status) && !WEXITSTATUS(status));
  assert(!strcmp(reply,"S\tClipboard.png\n") || !strcmp(reply,"U\tClipboard.png\n"));
  char path[PATH_MAX];
  assert(snprintf(path,sizeof path,"%s/Clipboard.png",directory) > 0);
  verify_png(path,W*SCALE,H*SCALE);
}

static unsigned count_png_files(const char *folder) {
  DIR *dir = opendir(folder);
  assert(dir);
  unsigned count = 0;
  for (struct dirent *entry; (entry = readdir(dir));)
    if (!strncmp(entry->d_name,"Screenshot_",11)) ++count;
  assert(!closedir(dir));
  return count;
}

static void check_clipboard_capture(const char *home,const char *folder) {
  unsigned saved = count_png_files(folder);
  open_capture_panel();
  tap_panel_icon(T_screenshot_copy_image);
  panel_tap(32,26);
  wait_for_capture();
  verify_clipboard_png(W*SCALE,H*SCALE);
  paste_clipboard_png(home);
  assert(count_png_files(folder) == saved);

  char output[PATH_MAX];
  char *area[] = {"agenticos","--screenshot","--area","37,62,180,90","--clipboard",NULL};
  assert(!terminal_capture(area,DESKTOP_ACTIVE,output) && !*output);
  verify_clipboard_png(180*SCALE,90*SCALE);
  char *conflict[] = {"agenticos","--screenshot","--clipboard","--output","should-not-exist.png",NULL};
  assert(terminal_capture(conflict,DESKTOP_ACTIVE,output) != 0 && !*output);
  assert(terminal_capture(area,DESKTOP_LOCKED,output) != 0 && !*output);
  assert(terminal_capture(area,DESKTOP_BLANKING,output) != 0 && !*output);
  verify_clipboard_png(180*SCALE,90*SCALE);
  assert(count_png_files(folder) == saved);

  /* 畫面已送交編碼後就鎖定再解鎖，舊畫面不可回寫至新的剪貼簿。 */
  on_key(KEY_LEFT_CTRL,true);
  key(KEY_PRINT_SCREEN);
  on_key(KEY_LEFT_CTRL,false);
  assert(screenshot_pending());
  occlusion_present();
  assert(screenshot_saving());
  keyboard_reset();
  clipboard_copy("解鎖後的新內容");
  uint64_t deadline = now()+10000;
  while (screenshot_saving() && now() < deadline) {
    struct pollfd p = {screenshot_fd(),screenshot_events(),0};
    poll(&p,1,10);
    screenshot_poll(p.revents);
  }
  char text[CLIPBOARD_CAPACITY];
  assert(!screenshot_saving() && !clipboard_image(NULL));
  assert(clipboard_paste(text) && !strcmp(text,"解鎖後的新內容"));
  assert(count_png_files(folder) == saved);
  puts("直接複製截圖、終端機、原始尺寸貼上與鎖定期間取消通過。");
}

static void wait_color_confirmation(void) {
  uint64_t deadline = now()+1000;
  while (color_meter_selecting() && now() < deadline) {
    occlusion_present();
    if (color_meter_selecting()) usleep(1000);
  }
  assert(!color_meter_selecting() && window_focus() == WIN_COLOR_METER);
}

static void check_color_meter(void) {
  window_close(WIN_SCREENSHOT);
  window_close(WIN_FILES);
  window_close(WIN_ABOUT);
  char output[PATH_MAX];
  char *sample[] = {"agenticos","--color-meter",NULL};
  char *json[] = {"agenticos","--color-meter","--json",NULL};
  char *open[] = {"agenticos","--color-meter","--open",NULL};
  assert(terminal_capture(sample,DESKTOP_ACTIVE,output) != 0 && !*output);
  assert(!terminal_capture(open,DESKTOP_ACTIVE,output) && window_focus() == WIN_COLOR_METER);
  key(KEY_ENTER);
  assert(color_meter_selecting() && !window_get(WIN_COLOR_METER)->open);

  const unsigned x = 318, y = 226;
  linux_pointer(x,y,false,true);
  occlusion_present();
  unsigned expected = panel_color(x,y);
  // 預覽已繪製，中心仍是面板原色，命令列也尚未取得確認值。
  occlusion_present();
  assert(panel_color(x,y) == expected);
  assert(terminal_capture(sample,DESKTOP_ACTIVE,output) != 0 && !*output);
  tap(x,y);
  wait_color_confirmation();
  char hex[24], rgb[32], coordinate[32];
  snprintf(hex,sizeof hex,"#%06X",expected);
  snprintf(rgb,sizeof rgb,"rgb(%u, %u, %u)",expected>>16,(expected>>8)&255,expected&255);
  assert(!terminal_capture(json,DESKTOP_ACTIVE,output) && strstr(output,hex));
  snprintf(coordinate,sizeof coordinate,"\"x\":%u",x);
  assert(strstr(output,coordinate));
  snprintf(coordinate,sizeof coordinate,"\"y\":%u",y);
  assert(strstr(output,coordinate));
  assert(terminal_capture(json,DESKTOP_LOCKED,output) != 0 && !*output);
  on_key(KEY_LEFT_CTRL,true);
  key(KEY_C);
  on_key(KEY_LEFT_CTRL,false);
  char copied[CLIPBOARD_CAPACITY];
  assert(clipboard_paste(copied) && !strcmp(copied,hex));

  const struct Window *window = window_get(WIN_COLOR_METER);
  tap(window->x+window->w-36,window->y+LINUX_STATUS_HEIGHT+36+140);
  assert(clipboard_paste(copied) && !strcmp(copied,rgb));

  tap(window->x+70,window->y+LINUX_STATUS_HEIGHT+36+27);
  assert(color_meter_selecting());
  tap(W/2,LINUX_STATUS_HEIGHT+30);
  assert(!color_meter_selecting() && window_focus() == WIN_COLOR_METER);
  assert(!terminal_capture(sample,DESKTOP_ACTIVE,output) && !strncmp(output,hex,strlen(hex)));

  assert(display_color_request("set\tinvert",output,sizeof output) && !strncmp(output,"v1\tinvert",9));
  key(KEY_ENTER);
  assert(color_meter_selecting());
  linux_pointer(x,y,false,false);
  key(KEY_RIGHT);
  usleep(25000);
  occlusion_present();
  unsigned inverted = panel_color(x+1,y);
  key(KEY_ENTER);
  wait_color_confirmation();
  assert(!terminal_capture(json,DESKTOP_ACTIVE,output));
  snprintf(hex,sizeof hex,"#%06X",inverted);
  assert(strstr(output,hex));
  snprintf(coordinate,sizeof coordinate,"\"x\":%u",x+1);
  assert(strstr(output,coordinate));
  assert(display_color_request("set\toff",output,sizeof output) && !strncmp(output,"v1\toff",6));
  char *preview = getenv("AOS_COLOR_METER_PREVIEW");
  if (preview) {
    char *capture[] = {"agenticos","--screenshot","--window","--output",preview,NULL};
    assert(!terminal_capture(capture,DESKTOP_ACTIVE,output));
  }
  puts("實際面板取色、反相、游標排除、放大預覽、鍵盤定位、剪貼簿與終端機確認值通過。");
}

int main(int argc, char **argv) {
  assert(argc == 2 && linux_font_load("/usr/share/fonts/agenticos") >= 2);
  check_pixels();
  setup_panel();
  if (getenv("AOS_SCREEN_RECORD_SMOKE")) {
    desktop_open_start();
    check_recording(argv[1]);
    return 0;
  }
  window_open(WIN_ABOUT);
  linux_pointer(850,315,false,true);
  occlusion_present();
  assert(panel_color(851,321) == INK);
  linux_status_tap(16,W);
  key(KEY_END);
  key(KEY_UP);
  key(KEY_UP);
  key(KEY_RIGHT);
  key(KEY_END);
  key(KEY_UP);
  key(KEY_ENTER);
  assert(window_focus() == WIN_SCREENSHOT);
  key(KEY_DOWN);
  key(KEY_ENTER);
  char folder[PATH_MAX];
  assert(snprintf(folder,sizeof folder,"%s/Pictures/Screenshots",argv[1]) > 0);
  finish_capture(folder,0,W*SCALE,H*SCALE);
  assert(panel_color(851,321) != INK);

  on_key(KEY_LEFT_ALT,true);
  key(KEY_PRINT_SCREEN);
  on_key(KEY_LEFT_ALT,false);
  const struct Window *about = window_get(WIN_ABOUT);
  finish_capture(folder,1,(unsigned)about->w*SCALE,(unsigned)about->h*SCALE);

  select_area();
  key(KEY_ESCAPE);
  assert(!screenshot_selecting() && !screenshot_pending());
  select_area();
  struct ControlRect cancel;
  assert(screenshot_overlay_hit(W/2,30,W,&cancel));
  tap(cancel.x+cancel.w/2,cancel.y+cancel.h/2+LINUX_STATUS_HEIGHT);
  assert(!screenshot_selecting() && !screenshot_pending());
  select_area();
  linux_pointer(700,220,true,false);
  linux_pointer(650,180,true,false);
  desktop_release_pointer();
  assert(!screenshot_selecting() && !screenshot_pending());
  select_area();
  linux_pointer(325,223,true,false);
  linux_pointer(38,77,true,false);
  linux_pointer(38,77,false,false);
  finish_capture(folder,2,288*SCALE,147*SCALE);

  key(KEY_ENTER);
  expect_image_preview();
  key(KEY_ESCAPE);
  assert(!files_image_visible() && window_focus() == WIN_FILES);
  check_countdown(folder);
  check_destination(argv[1]);
  check_terminal_capture(argv[1]);
  check_clipboard_capture(argv[1],folder);
  check_interactive_terminal_capture(argv[1]);
  check_disconnected_capture(argv[1]);
  check_recording(argv[1]);
  check_color_meter();
  for (int i = 0; i < 6; ++i) puts(captures[i]);
}
