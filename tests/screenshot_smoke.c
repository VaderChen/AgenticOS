/* 使用正式桌面事件、實際 framebuffer 轉換與非特權 PNG 工作程序。 */
#undef NDEBUG
#define main agenticos_platform_main
#include "../linux/platform.c"
#undef main
#include <assert.h>

enum { W = 960, H = 600, SCALE = 2, STRIDE = (H*SCALE+3)*4 };
static uint32_t logical[W*H];
static uint8_t framebuffer[(W*SCALE+2)*STRIDE];
static unsigned columns[H*SCALE], rows[W*SCALE];
static char captures[3][PATH_MAX];
void occlusion_begin(uint32_t *, int, int);
void occlusion_present(void);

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

static void finish_capture(const char *folder, int index, unsigned width, unsigned height) {
  assert(screenshot_pending());
  occlusion_present();
  assert(screenshot_saving());
  uint64_t deadline = now()+10000;
  while (screenshot_saving() && now() < deadline) {
    struct pollfd p = {screenshot_fd(),screenshot_events(),0};
    poll(&p,1,10);
    screenshot_poll(p.revents);
  }
  assert(!screenshot_saving() && window_focus() == WIN_SCREENSHOT);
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
  struct stat file;
  assert(!stat(captures[index],&file) && file.st_uid != 0 && (file.st_mode & 0777) == 0600);
  FILE *png = fopen(captures[index],"rb");
  uint8_t info[24];
  assert(png && fread(info,1,sizeof info,png) == sizeof info && !fclose(png));
  assert(!memcmp(info,"\x89PNG\r\n\x1a\n",8));
  assert(((unsigned)info[18]<<8 | info[19]) == width && ((unsigned)info[22]<<8 | info[23]) == height);
}

static void select_area(void) {
  on_key(KEY_LEFT_SUPER,true);
  on_key(KEY_LEFT_SHIFT,true);
  key(KEY_4);
  on_key(KEY_LEFT_SHIFT,false);
  on_key(KEY_LEFT_SUPER,false);
  assert(screenshot_selecting());
}

int main(int argc, char **argv) {
  assert(argc == 2 && linux_font_load("/usr/share/fonts/agenticos") >= 2);
  check_pixels();
  setup_panel();
  window_open(WIN_ABOUT);
  linux_pointer(850,315,false,true);
  occlusion_present();
  assert(panel_color(851,321) == INK);
  linux_status_tap(16,W);
  key(KEY_UP);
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
  tap(640,60);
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
  assert(window_focus() == WIN_FILES);
  uint64_t deadline = now()+7000;
  while (!files_image_visible() && now() < deadline) {
    struct pollfd p = {files_fd(),POLLIN,0};
    poll(&p,1,10);
    files_poll();
  }
  assert(files_image_visible());
  key(KEY_ESCAPE);
  assert(!files_image_visible() && window_focus() == WIN_FILES);
  for (int i = 0; i < 3; ++i) puts(captures[i]);
}
