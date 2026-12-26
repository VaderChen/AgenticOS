/* 在有間距的記憶體面板上執行正式輸出程式。可選用 Vulkan 工作者。 */
#undef NDEBUG
#define main desktop_platform_main
#include "../linux/shell/platform.c"
#undef main
#include <assert.h>

enum { WIDTH = 800, HEIGHT = 600, PHYSICAL_WIDTH = 1040, PHYSICAL_HEIGHT = 768 };
static uint32_t canvas_pixels[WIDTH*HEIGHT];
static uint8_t output[(PHYSICAL_WIDTH+4)*4*(PHYSICAL_WIDTH+4)];
static uint8_t outside[sizeof output];
static unsigned xmap[PHYSICAL_WIDTH], ymap[PHYSICAL_WIDTH];
void occlusion_begin(uint32_t *,int,int);

static uint32_t panel_sample(const uint8_t *address,unsigned size) {
  uint32_t value = 0;
  memcpy(&value,address,size);
  return value;
}

static void request(const char *command) {
  char reply[48];
  assert(magnifier_request(command,reply,sizeof reply) && !strncmp(reply,"v1\t",3));
}

static void fill(void) {
  for (unsigned y = 0; y < HEIGHT; ++y) for (unsigned x = 0; x < WIDTH; ++x) {
    uint32_t rgb = x < WIDTH/2 ? 0x1771b4u : 0xe98238u;
    if ((y/16)%2) rgb ^= 0x2a1984u;
    canvas_pixels[y*WIDTH+x] = rgb | 0xff000000u;
  }
}

static void verify_outside(struct Region lens,unsigned bytes) {
  for (unsigned y = 0; y < var.yres+2; ++y) for (unsigned x = 0; x < var.xres+2; ++x) {
    if (x > lens.x && x <= lens.x+lens.w && y > lens.y && y <= lens.y+lens.h) continue;
    size_t offset = (size_t)y*fix.line_length+x*bytes;
    assert(!memcmp(output+offset,outside+offset,bytes));
  }
}

static void verify_strided_upload(void) {
  enum { SW=17, SH=11, DW=53, DH=37, STRIDE=SW*4+7 };
  const struct PixelFormat format = {(16u<<4)|8u,(8u<<4)|8u,8u,(24u<<4)|8u};
  const struct FrameSpec frame = {.sw=SW,.sh=SH,.dw=DW,.dh=DH,.format=format,.w=DW,.h=DH};
  uint32_t packed[SW*SH], expected[DW*DH];
  uint8_t rows[STRIDE*SH+1];
  memset(rows,0x6d,sizeof rows);
  for (unsigned y = 0; y < SH; ++y) for (unsigned x = 0; x < SW; ++x) {
    unsigned index = y*SW+x;
    packed[index] = (index * 0x02400713u) & 0xffffffu;
    uint32_t panel_word = packed[index] | (index % 2 ? 0xfe000000u : 0xff000000u);
    memcpy(rows+1+y*STRIDE+4*x,&panel_word,sizeof panel_word);
  }
  const uint32_t *reference = graphics_frame(&frame,packed,NULL,NULL,false);
  assert(reference);
  memcpy(expected,reference,sizeof expected);
  const uint32_t *actual = graphics_scale_panel(rows+1,STRIDE,4,SW,SH,DW,DH,format);
  assert(actual && !memcmp(expected,actual,sizeof expected));
  actual = graphics_scale_panel(packed,SW*4,4,SW,SH,DW,DH,format);
  assert(actual && !memcmp(expected,actual,sizeof expected));
  assert(!graphics_scale_panel(rows+1,SW*4-1,4,SW,SH,DW,DH,format));
  assert(!graphics_scale_panel(rows+1,SIZE_MAX,4,SW,SH,DW,DH,format));
  struct FrameSpec reversed = frame;
  reversed.format.red = format.blue;
  reversed.format.blue = format.red;
  reference = graphics_frame(&reversed,packed,NULL,NULL,false);
  assert(reference);
  memcpy(expected,reference,sizeof expected);
  for (unsigned y = 0; y < SH; ++y) for (unsigned x = 0; x < SW; ++x) {
    uint32_t bgr = (__builtin_bswap32(packed[y*SW+x]) >> 8) | 0xfe000000u;
    memcpy(rows+1+y*STRIDE+4*x,&bgr,sizeof bgr);
  }
  actual = graphics_scale_panel(rows+1,STRIDE,4,SW,SH,DW,DH,reversed.format);
  assert(actual && !memcmp(expected,actual,sizeof expected));
  const struct PixelFormat rgb565 = {(11u<<4)|5u,(5u<<4)|6u,5u,0u};
  assert(!graphics_scale_panel(rows+1,STRIDE,1,SW,SH,DW,DH,rgb565));
  struct FrameSpec packed_frame = frame;
  packed_frame.format = rgb565;
  for (unsigned y = 0; y < SH; ++y) for (unsigned x = 0; x < SW; ++x) {
    unsigned index = y*SW+x;
    uint16_t native = (uint16_t)(index*741u);
    memcpy(rows+1+y*STRIDE+2*x,&native,sizeof native);
    packed[index] = ((((native>>11)*255u+15)/31)<<16) |
                    (((((native>>5)&63u)*255u+31)/63)<<8) | (((native&31u)*255u+15)/31);
  }
  reference = graphics_frame(&packed_frame,packed,NULL,NULL,false);
  assert(reference);
  memcpy(expected,reference,sizeof expected);
  actual = graphics_scale_panel(rows+1,STRIDE,2,SW,SH,DW,DH,rgb565);
  assert(actual && !memcmp(expected,actual,sizeof expected));
  assert(graphics_device());
}

static void verify_zoom(unsigned rotation,unsigned bytes,bool swapped,bool gpu) {
  angle = (int)rotation;
  var = (struct fb_var_screeninfo){
    .xres=rotation%180 ? PHYSICAL_HEIGHT : PHYSICAL_WIDTH,
    .yres=rotation%180 ? PHYSICAL_WIDTH : PHYSICAL_HEIGHT,
    .xoffset=1,.yoffset=1,.bits_per_pixel=bytes*8,
    .red={bytes==2 ? 11u : swapped ? 0u : 16u,bytes==2 ? 5u : 8u,0},
    .green={bytes==2 ? 5u : 8u,bytes==2 ? 6u : 8u,0},
    .blue={swapped ? 16u : 0u,bytes==2 ? 5u : 8u,0},.transp={24,bytes==4 ? 8u : 0u,0}
  };
  fix.line_length = (var.xres+4)*bytes;
  for (unsigned x = 0; x < var.xres; ++x)
    xmap[x] = (rotation==90 || rotation==180 ? var.xres-1-x : x)*(rotation%180 ? HEIGHT : WIDTH)/var.xres;
  for (unsigned y = 0; y < var.yres; ++y)
    ymap[y] = (rotation==180 || rotation==270 ? var.yres-1-y : y)*(rotation%180 ? WIDTH : HEIGHT)/var.yres;
  panel = output;
  map_x = xmap;
  map_y = ymap;
  memset(output,0x42,sizeof output);
  occlusion_begin(canvas_pixels,WIDTH,HEIGHT);
  fill();
  screen = (Display){.pixels=canvas_pixels,.width=WIDTH,.height=HEIGHT,.stride=WIDTH};
  struct FrameSpec spec = {.sw=WIDTH,.sh=HEIGHT,.dw=var.xres,.dh=var.yres,.rotation=rotation,
    .bar_height=LINUX_STATUS_HEIGHT,.format={
      (var.red.offset<<4)|var.red.length,(var.green.offset<<4)|var.green.length,
      (var.blue.offset<<4)|var.blue.length,(var.transp.offset<<4)|var.transp.length}};
  request("set\toff");
  force_present = true;
  linux_surface_frame(false);
  wait_for_panel();
  memcpy(outside,output,sizeof output);
  request("set\t3");
  for (unsigned i = 0; i < 3; ++i) {
    const unsigned x[] = {61,148,731}, y[] = {22,570,130};
    magnifier_follow((int)x[i],(int)y[i]);
    struct MagnifierView view = magnifier_view(&spec,true);
    const struct Region lens = view.lens, source = view.source;
    assert(lens.w && !overlaps_region(lens,source));
    linux_surface_frame(false);
    wait_for_panel();
    verify_outside(lens,bytes);
    assert(!same_region(lens,magnifier_view(&spec,false).lens));
    assert(memcmp(output,outside,sizeof output));
    if (gpu) {
      assert(!magnifier_samples && !magnifier_capacity);
      if (i == 0) {
        /* 模擬繪圖服務恢復前，由軟體放大留下的取樣緩衝區。 */
        assert(magnifier_row(lens.w));
        assert(magnifier_capacity >= lens.w);
      }
      const uint32_t *scaled = scale_magnifier(&spec,view,bytes);
      assert(scaled && last_display_frame == DISPLAY_VULKAN_FRAME);
      assert(!magnifier_samples && !magnifier_capacity);
      unsigned px = lens.w/2, py = lens.h/2;
      assert(panel_sample(panel_at(lens.x+px,lens.y+py,bytes),bytes) == scaled[(size_t)py*lens.w+px]);
    } else {
      assert(magnifier_capacity == lens.w);
      for (unsigned py=2; py<lens.h-2; ++py) for (unsigned px=2; px<lens.w-2; ++px)
        assert(panel_sample(panel_at(lens.x+px,lens.y+py,bytes),bytes) ==
          panel_sample(panel_at(source.x+px*source.w/lens.w,source.y+py*source.h/lens.h,bytes),bytes));
    }
  }
  const struct Region lens = previous_magnifier.lens, source = previous_magnifier.source;
  struct FrameSpec source_frame = spec;
  source_frame.x = source.x;
  source_frame.y = source.y;
  source_frame.w = source.w;
  source_frame.h = source.h;
  const struct Region change = graphics_source_bounds(&source_frame);
  const struct DamageRegions damage = {1,{change}};
  uint8_t *center = panel_at(lens.x+lens.w/2,lens.y+lens.h/2,bytes);
  uint32_t old = panel_sample(center,bytes);
  for (unsigned y = change.y; y < change.y+change.h; ++y)
    for (unsigned x = change.x; x < change.x+change.w; ++x) canvas_pixels[y*WIDTH+x] = 0xff0ca734u;
  linux_surface_changed(&damage,false);
  wait_for_panel();
  assert(same_region(lens,previous_magnifier.lens) && panel_sample(center,bytes) != old);
  fill();
  linux_surface_changed(&damage,false);
  wait_for_panel();
  assert(panel_sample(center,bytes) == old);
  request("set\toff");
  linux_surface_frame(false);
  wait_for_panel();
  assert(!memcmp(output,outside,sizeof output) && !magnifier_samples);
}

int main(void) {
  fb = open("/dev/null",O_RDWR|O_CLOEXEC);
  assert(fb >= 0);
  bool gpu = getenv("AOS_MAGNIFIER_VULKAN") != NULL;
  if (gpu) {
    assert(graphics_start(WIDTH,HEIGHT,PHYSICAL_WIDTH,PHYSICAL_HEIGHT,now()));
    uint64_t end = now()+7500;
    while (!graphics_device() && now() < end) {
      struct pollfd event = {graphics_event_fd(),POLLIN,0};
      poll(event.fd >= 0 ? &event : NULL,event.fd >= 0 ? 1 : 0,20);
      graphics_event_poll(now(),event.revents,true);
    }
    assert(graphics_device() && graphics_supports_tiles());
    printf("Vulkan 裝置 %s\n",graphics_device());
    verify_strided_upload();
  }
  for (unsigned r = 0; r < 360; r += 90) {
    for (unsigned bytes = 2; bytes <= 4; ++bytes) verify_zoom(r,bytes,false,gpu);
    verify_zoom(r,4,true,gpu);
  }
  if (getenv("AOS_MAGNIFIER_LOCK_SMOKE")) {
    request("set\t2");
    linux_surface_frame(false);
    wait_for_panel();
    assert(previous_magnifier.lens.w);
    const char *marker = "/etc/agenticos/screen-locked";
    int handle = open(marker,O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC,0600);
    assert(handle >= 0 && !close(handle));
    screen_guard_restore();
    assert(screen_guard_active());
    linux_surface_frame(false);
    wait_for_panel();
    assert(!previous_magnifier.lens.w && !magnifier_samples && !memcmp(output,outside,sizeof output));
    assert(!unlink(marker));
    screen_guard_restore();
    linux_surface_frame(false);
    wait_for_panel();
    assert(!screen_guard_active() && previous_magnifier.lens.w);
  }
  graphics_stop();
  puts("放大窗取樣、位置切換、正常畫面還原及 16 種旋轉與像素格式組合通過。");
}
