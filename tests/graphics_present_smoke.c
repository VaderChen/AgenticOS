/* 在記憶體面板執行桌面的提交入口，以測試替身隔離設備。 */
#undef NDEBUG
#define _GNU_SOURCE
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <sys/ioctl.h>
#include <time.h>
#include <stdarg.h>
static int test_ioctl(int fd, unsigned long request, ...);
static FILE *test_fopen(const char *path, const char *mode);
static int test_clock(clockid_t id, struct timespec *time);
static int test_cond_wait(pthread_cond_t *cond, pthread_mutex_t *lock);
static int test_cond_signal(pthread_cond_t *cond);
static int test_affinity(pid_t pid, size_t size, cpu_set_t *set);
#define ioctl test_ioctl
#define fopen test_fopen
#define clock_gettime test_clock
#define pthread_cond_wait test_cond_wait
#define pthread_cond_signal test_cond_signal
#define sched_getaffinity test_affinity
#define main linux_desktop_main
#include "../linux/platform.c"
#undef main
#undef fopen
#undef ioctl
#undef clock_gettime
#undef pthread_cond_wait
#undef pthread_cond_signal
#undef sched_getaffinity
#include <assert.h>

enum { W = 960, H = 600 };
static uint32_t *source;
static uint32_t result[W * H];
static bool gpu_online = true, tile_service = true;
static bool filter_service, ribbon_service, warmth_service, packed_service;
static enum DisplayColorFilter filter_mode;
static unsigned warmth_level;
static unsigned shown_bar = LINUX_STATUS_HEIGHT;
static struct OrbSpec shown_orb;
static bool batch_service;
static unsigned batch_calls;
static uint32_t batch_result[GFX_DAMAGE_MAX_REGIONS][128];
static unsigned calls, fail_on_call, desktop_ready;
static struct GraphicsTransfer mock_transfer;
static atomic_uint pans;
static unsigned clock_reads;
static bool allow_blank;
static struct fb_var_screeninfo reported_mode;
static const char *reported_mode_name, *reported_mdss_fps;
static struct DisplayTiming reported_drm_timing;
struct DisplayTiming display_gpu_timing(int fb_fd,unsigned width,unsigned height) {
  (void)fb_fd;
  assert(width && height);
  return reported_drm_timing;
}
static unsigned transfer_releases;
static _Thread_local bool simulate_panel_wait;
static _Thread_local unsigned simulated_seconds;
static int available_cpus = 2;
static unsigned copies_submitted;
static struct DamageRegions shared_damage;
static bool sharing;
static bool scanout_enabled;
static unsigned scanout_flips,scanout_releases;
static struct DamageRegions scanout_tiles;
static struct DisplayKms { bool open; } scanout;

void display_gpu_output(int fd,char pci[DISPLAY_GPU_PCI_SIZE]) {
  (void)fd;
  strcpy(pci,"0000:01:00.0");
}
void display_gpu_primary_node(const char *pci,char path[DISPLAY_GPU_RENDER_PATH]) {
  assert(!strcmp(pci,"0000:01:00.0"));
  strcpy(path,"/dev/dri/card0");
}
struct DisplayKms *display_kms_open(const char *card,unsigned width,unsigned height) {
  assert(scanout_enabled && !scanout.open && !strcmp(card,"/dev/dri/card0"));
  assert(width == var.xres && height == var.yres);
  scanout.open = true;
  return &scanout;
}
bool display_kms_buffer(struct DisplayKms *output,unsigned slot,int fd,const struct GraphicsScanout *image) {
  assert(output == &scanout && scanout.open && slot < GFX_SCANOUT_SLOTS && fd >= 0);
  return image->format == GFX_SCANOUT_XRGB && image->pitch == var.xres*4;
}
bool display_kms_flip(struct DisplayKms *output,unsigned slot,struct KmsVblank *event) {
  assert(output == &scanout && scanout.open && slot == scanout_flips%GFX_SCANOUT_SLOTS);
  ++scanout_flips;
  *event = (struct KmsVblank){(uint64_t)scanout_flips*16666667,scanout_flips};
  return true;
}
void display_kms_close(struct DisplayKms *output) {
  assert(output == &scanout && scanout.open);
  scanout.open = false;
}
bool graphics_supports_scanout(void) { return scanout_enabled; }
int graphics_scanout_allocate(unsigned slot,unsigned width,unsigned height,struct GraphicsScanout *image) {
  assert(slot < GFX_SCANOUT_SLOTS && width == var.xres && height == var.yres);
  *image = (struct GraphicsScanout){.pitch=width*4,.format=GFX_SCANOUT_XRGB};
  return open("/dev/null",O_RDONLY|O_CLOEXEC);
}
void graphics_scanout_release(void) {
  assert(!scanout.open);
  ++scanout_releases;
}
bool graphics_scanout_tile(unsigned slot,const struct FrameSpec *f,const uint32_t *input,
                           const uint32_t *layer,const struct LayerRow *rows,GraphicsEdgeWriter edges) {
  (void)layer; (void)rows; (void)edges;
  assert(input == source && slot == scanout_flips%GFX_SCANOUT_SLOTS);
  graphics_add_region(&scanout_tiles,(struct Region){f->x,f->y,f->w,f->h});
  ++mock_transfer.requests;
  mock_transfer.input_bytes += (uint64_t)f->w*f->h*4;
  return true;
}

static int test_affinity(pid_t pid, size_t size, cpu_set_t *set) {
  assert(pid == 0 && size == sizeof *set);
  if (available_cpus < 0) return -1;
  CPU_ZERO(set);
  for (int i = 0; i < available_cpus; i++) CPU_SET(i, set);
  return 0;
}
static int test_cond_signal(pthread_cond_t *cond) {
  if (cond == &present_signal && pending_rows.source) copies_submitted++;
  return pthread_cond_signal(cond);
}

static int test_clock(clockid_t id, struct timespec *time) {
  ++clock_reads;
  int result = clock_gettime(id, time);
  if (!result && id == CLOCK_MONOTONIC) time->tv_sec += simulated_seconds;
  return result;
}
static int test_cond_wait(pthread_cond_t *cond, pthread_mutex_t *lock) {
  if (!simulate_panel_wait) return pthread_cond_wait(cond, lock);
  assert(cond == &present_signal && lock == &present_lock && present_pending);
  ++simulated_seconds;
  simulate_panel_wait = false;
  present_pending = false;
  return 0;
}

static int test_ioctl(int fd, unsigned long request, ...) {
  (void)fd;
  if (request == FBIOBLANK) return allow_blank ? 0 : -1;
  if (request == FBIOGET_VSCREENINFO) {
    va_list args;
    va_start(args,request);
    *va_arg(args,struct fb_var_screeninfo *) = reported_mode;
    va_end(args);
    return 0;
  }
  assert(request == FBIOPAN_DISPLAY);
  atomic_fetch_add(&pans, 1);
  return 0;
}
static FILE *test_fopen(const char *path, const char *mode) {
  const char *value = NULL;
  if (!strcmp(path,"/sys/class/graphics/fb0/mode")) value = reported_mode_name;
  else if (!strcmp(path,"/sys/class/graphics/fb0/dynamic_fps")) value = reported_mdss_fps;
  else {
    assert(!strcmp(path, "/sys/class/graphics/fb0/blank") && !strcmp(mode, "w"));
    return NULL;
  }
  assert(!strcmp(mode,"r"));
  return value ? fmemopen((void *)value,strlen(value),"r") : NULL;
}
void webview_desktop_ready(void) { desktop_ready++; }
const uint32_t *graphics_scale_panel(const void *source,size_t stride,unsigned pixel_bytes,unsigned sw,unsigned sh,
                                     unsigned dw,unsigned dh,struct PixelFormat format) {
  (void)source; (void)stride; (void)pixel_bytes; (void)sw; (void)sh; (void)dw; (void)dh; (void)format;
  assert(false && "畫面送出測試未啟用放大鏡");
  return NULL;
}
void browser_screen_changed(bool awake) { (void)awake; }
void desktop_invalidate(void) {}
void vnc_share_close(void) {}
void yourdesk_host_close(void) {}
bool vnc_share_capturing(void) { return sharing; }
bool yourdesk_host_capturing(void) { return false; }
void vnc_share_presented(const struct DamageRegions *areas) { shared_damage = *areas; }
void yourdesk_host_presented(const struct DamageRegions *areas) { (void)areas; }
bool window_content_visible(enum WinId id) { assert(id == WIN_DISPLAY); return false; }
void desktop_release_pointer(void) {}
void linux_reset_input_modifiers(void) {}
bool power_waiting(void) { return false; }
bool screen_guard_active(void) { return false; }
void graphics_release_transfer(void) { transfer_releases++; }
void linux_font_release_bitmaps(void) {}
void notification_banner_clear(void) {}
void screen_idle_woke(uint64_t now) { (void)now; }
void linux_orb_frame(struct OrbSpec *orb) { *orb = shown_orb; }
unsigned linux_desktop_bar_height(void) { return shown_bar; }
const uint32_t *linux_layer_info(unsigned *count, unsigned *rgba, uint64_t *revision) {
  *count = *rgba = 0;
  *revision = 0;
  return NULL;
}
struct LayerUpdate linux_layer_update(void) { return (struct LayerUpdate){0}; }
bool linux_layer_dma(void) { return false; }
bool linux_layer_dma_needs_pixels(void) { return false; }
bool graphics_dma_active(void) { return false; }
void webview_fallback_dma(void) { assert(false); }
bool wallpaper_video_owns_dma(void) { return false; }
uint64_t wallpaper_video_frame(void) { return 0; }
void wallpaper_video_fallback(void) { assert(false); }
bool linux_upload_video_effects(void) { return true; }
struct DamageRegions linux_dma_frame_regions(void) { return (struct DamageRegions){0}; }
void linux_video_effect_counts(unsigned *glass,unsigned *previews) { *glass = *previews = 0; }
const uint32_t *graphics_frame_dma(const struct FrameSpec *frame,const uint32_t *src,
                                   GraphicsEdgeWriter edges,bool *applied) {
  (void)frame; (void)src; (void)edges; (void)applied;
  assert(false);
  return NULL;
}
const struct EdgePixel *linux_edges(unsigned *count) { *count = 0; return NULL; }
bool linux_visit_edge_rect(unsigned x,unsigned y,unsigned right,unsigned bottom,
                           EdgeVisitor visit,void *context) {
  (void)x; (void)y; (void)right; (void)bottom; (void)visit; (void)context;
  assert(false);
  return true;
}
bool linux_edge_visible(unsigned index) { (void)index; return false; }
void linux_edge_colors(const struct EdgePixel *edge, uint32_t rgb[4]) { (void)edge; (void)rgb; assert(false); }
uint32_t linux_resolve_pixel(unsigned x, unsigned y, uint32_t color) {
  (void)x; (void)y; return color;
}
uint32_t linux_display_pixel(unsigned x, unsigned y) { return source[y * W + x]; }
const char *graphics_device(void) { return gpu_online ? "測試繪圖服務" : NULL; }
enum GraphicsState graphics_state(void) { return gpu_online ? GFX_STATE_VULKAN : GFX_STATE_SOFTWARE; }
enum GraphicsDeviceKind graphics_device_kind(void) { return gpu_online ? GFX_DEVICE_VIRTUAL : GFX_DEVICE_UNKNOWN; }
bool graphics_supports_tiles(void) { return tile_service; }
bool graphics_supports_packed_output(void) { return packed_service; }
bool graphics_supports_color_filters(void) { return filter_service; }
bool graphics_supports_warmth(void) { return warmth_service; }
bool graphics_supports_voice_ribbon(void) { return ribbon_service; }
struct GraphicsTransfer graphics_transfer_totals(void) { return mock_transfer; }
uint32_t display_output_colors(void) { return graphics_color_flags(filter_mode,warmth_level); }

static uint32_t test_rgb(unsigned x,unsigned y,uint32_t flags) {
  unsigned sx = x, sy = y;
  switch (angle) {
  case 90: sx=y; sy=H-1-x; break;
  case 180: sx=W-1-x; sy=H-1-y; break;
  case 270: sx=W-1-y; sy=x; break;
  }
  uint32_t rgb = source[sy * W + sx];
  if (shown_orb.span && rgb == GFX_ORB_PIXEL) rgb = shown_orb.tick & 0xffffffu;
  return graphics_adjust_rgb(rgb,flags);
}

static uint32_t expect_color(unsigned x,unsigned y,bool gpu,uint32_t flags) {
  uint32_t c = test_rgb(x,y,flags);
  /* 以最低位區別繪圖服務與軟體輸出，以便查出部分更新中途失敗時的混用。 */
  return (channel(c >> 16, var.red) | channel((c >> 8) & 255, var.green) |
          channel(c & 255, var.blue) | channel(255, var.transp)) ^ (unsigned)(gpu && !display_output_colors());
}

static uint32_t worker_color(const struct FrameSpec *f,unsigned x,unsigned y) {
  uint32_t flags = graphics_worker_color_flags(f->layer_rgba,filter_service,warmth_service);
  uint32_t rgb = test_rgb(x,y,flags);
  const uint32_t channels[] = {f->format.red,f->format.green,f->format.blue,f->format.alpha};
  const unsigned values[] = {rgb>>16,(rgb>>8)&255,rgb&255,255};
  uint32_t pixel = 0;
  for (unsigned i = 0; i < sizeof channels/sizeof *channels; ++i) {
    struct fb_bitfield format = {.offset=channels[i]>>4,.length=channels[i]&15};
    pixel |= channel(values[i],format);
  }
  return pixel ^ (unsigned)!display_output_colors();
}
static void worker_tile(const struct FrameSpec *f, struct Region area, uint32_t *result) {
  unsigned bytes = graphics_output_pixel_bytes(f->layer_rgba);
  unsigned expected = packed_service && worker_adjusts_colors(display_output_colors()) ?
                      var.bits_per_pixel / 8 : sizeof(uint32_t);
  assert(bytes == expected);
  uint8_t *dest = (uint8_t *)result;
  for (unsigned y = 0; y < area.h; ++y) {
    for (unsigned x = 0; x < area.w; ++x) {
      uint32_t color = worker_color(f,area.x+x,area.y+y);
      for (unsigned byte = 0; byte < bytes; ++byte) *dest++ = color >> (8 * byte);
    }
  }
}
unsigned graphics_frame_batch(const struct FrameSpec *f, struct Region *areas, unsigned count,
                              const uint32_t *src, const uint32_t *layer,
                              const struct LayerRow *rows, const uint32_t *pixels[],
                              GraphicsEdgeWriter edges, bool applied[]) {
  assert(!edges && applied);
  if (!batch_service) return 0;
  assert(gpu_online && src == source && !layer && !rows && f->dw == var.xres && count >= 2 && count <= 3);
  ++batch_calls;
  ++mock_transfer.requests;
  if (count == 3) {
    assert(areas[1].w * areas[1].h > sizeof batch_result[0] / sizeof *batch_result[0]);
    struct Region large = areas[1];
    areas[1] = areas[2];
    areas[2] = large;
  }
  for (unsigned i = 0; i < 2; ++i) {
    const struct Region *area = &areas[i];
    assert(area->w * area->h <= sizeof batch_result[i] / sizeof *batch_result[i]);
    worker_tile(f, *area, batch_result[i]);
    mock_transfer.input_bytes += area->w * area->h * sizeof(uint32_t);
    mock_transfer.output_bytes += area->w * area->h * graphics_output_pixel_bytes(f->layer_rgba);
    pixels[i] = batch_result[i];
  }
  return 2;
}
const uint32_t *graphics_frame(const struct FrameSpec *f, const uint32_t *src,
                               const uint32_t *layer, const struct LayerRow *rows, bool compact) {
  assert(gpu_online && !compact && src == source && !layer && !rows);
  memset(batch_result, 0xa5, sizeof batch_result);
  if (++calls == fail_on_call) {
    gpu_online = false;
    return NULL;
  }
  worker_tile(f, (struct Region){f->x,f->y,f->w,f->h}, result);
  ++mock_transfer.requests;
  mock_transfer.input_bytes += f->sw * f->sh * sizeof(uint32_t);
  mock_transfer.output_bytes += f->w * f->h * graphics_output_pixel_bytes(f->layer_rgba);
  return result;
}
const uint32_t *graphics_frame_edges(const struct FrameSpec *f, const uint32_t *src,
                                     const uint32_t *layer, const struct LayerRow *rows,
                                     GraphicsEdgeWriter writer, bool *applied) {
  (void)writer;
  *applied = false;
  return graphics_frame(f, src, layer, rows, false);
}

static void check_profile(FILE *log, const char *renderer, unsigned async_pan, bool waited) {
  char line[512], actual_renderer[48];
  unsigned reports = 0;
  rewind(log);
  while (fgets(line, sizeof line, log)) {
    fputs(line, stderr);
    if (strncmp(line, "present_ms=", 11)) continue;
    unsigned long long duration, at;
    unsigned damage, gpu, blit, pan, wait, work, submit, async;
    assert(renderer);
    assert(sscanf(line, "present_ms=%llu at_ms=%llu damage_ms=%u gpu_ms=%u blit_ms=%u pan_ms=%u"
                  " renderer=%47s panel_wait_ms=%u blit_work_ms=%u pan_submit_ms=%u async_pan=%u",
                  &duration, &at, &damage, &gpu, &blit, &pan, actual_renderer, &wait, &work,
                  &submit, &async) == 11);
    assert(!strcmp(actual_renderer, renderer) && async == async_pan);
    assert(at >= duration && duration == (unsigned long long)damage + gpu + blit + pan);
    assert(wait + work <= blit && submit <= pan);
    if (waited) assert(wait >= 1000);
    if (!strcmp(renderer, "software")) assert(gpu == 0);
    ++reports;
  }
  assert(reports == (renderer != NULL));
}
static void show(unsigned expected_pans, const char *renderer, unsigned async_pan) {
  unsigned before = atomic_load(&pans);
  calls = 0;
  bool waited = simulate_panel_wait;
  FILE *log = tmpfile();
  int saved_error = dup(STDERR_FILENO);
  assert(log && saved_error >= 0);
  fflush(stderr);
  assert(dup2(fileno(log), STDERR_FILENO) == STDERR_FILENO);
  clock_reads = 0;
  uint64_t previous_submit = linux_display_info().last_submit_us;
  struct DisplayFrameWork previous_work = linux_display_info().last_work;
  struct GraphicsTransfer previous_transfer = mock_transfer;
  linux_surface_frame(false);
  struct DisplayInfo info = linux_display_info();
  if (expected_pans) {
    assert(info.last_submit_us != UINT64_MAX && info.last_work.regions && info.last_work.pixels);
    assert(info.last_work.vulkan.requests == mock_transfer.requests - previous_transfer.requests);
    assert(info.last_work.vulkan.input_bytes == mock_transfer.input_bytes - previous_transfer.input_bytes);
    assert(info.last_work.vulkan.output_bytes == mock_transfer.output_bytes - previous_transfer.output_bytes);
  } else {
    assert(info.last_submit_us == previous_submit && info.last_work.regions == previous_work.regions);
    assert(info.last_work.pixels == previous_work.pixels &&
           info.last_work.vulkan.requests == previous_work.vulkan.requests);
  }
  if (waited) assert(info.last_submit_us >= 1000000);
  if (renderer) {
    assert(info.last_frame == (gpu_online ? DISPLAY_VULKAN_FRAME : DISPLAY_SOFTWARE_FRAME));
    assert(info.state == graphics_state() && info.kind == graphics_device_kind());
    assert(info.output_width == var.xres && info.output_height == var.yres);
    assert(info.rotation == (unsigned)angle && info.bits == var.bits_per_pixel);
  }
  if (!profile_frames) assert(clock_reads == (expected_pans ? 2 : 0));
  fflush(stderr);
  assert(dup2(saved_error, STDERR_FILENO) == STDERR_FILENO);
  close(saved_error);
  assert(!simulate_panel_wait);
  check_profile(log, renderer, async_pan, waited);
  fclose(log);
  wait_for_panel();
  assert(atomic_load(&pans) == before + expected_pans);
  unsigned bytes = var.bits_per_pixel / 8;
  for (unsigned y = 0; y < var.yres; y++) {
    const uint8_t *row = panel + (size_t)(y + var.yoffset) * fix.line_length;
    assert(row[0] == 0xa5 && row[fix.line_length - 1] == 0xa5);
    for (unsigned x = 0; x < var.xres; x++) {
      uint32_t value = expect_color(x,y,gpu_online,display_output_colors());
      assert(!memcmp(row + (var.xoffset + x) * bytes, &value, bytes));
    }
  }
}
static void change_apart(unsigned color) {
  source[6 * W + 32] = color;
  source[(H - 12) * W + W - 28] = color;
}
static size_t frame_resident_bytes(void) {
  long page_size = sysconf(_SC_PAGESIZE);
  assert(page_size > 0);
  size_t pages = (desktop_frame_bytes() + (size_t)page_size - 1) / (size_t)page_size;
  unsigned char *resident = malloc(pages);
  assert(resident && mincore(source, desktop_frame_bytes(), resident) == 0);
  size_t bytes = 0;
  for (size_t i = 0; i < pages; ++i)
    if (resident[i] & 1) bytes += (size_t)page_size;
  free(resident);
  return bytes;
}
static void assert_shared_pixels(void) {
  struct CaptureImage full = linux_capture_panel((struct Region){0,0,W,H});
  assert(full.rgb && full.width == W && full.height == H);
  for (unsigned i = 0; i < shared_damage.count; ++i) {
    struct Region r;
    struct CaptureImage tile = linux_capture_panel_region(shared_damage.areas[i],&r);
    assert(tile.rgb && r.w == tile.width && r.h == tile.height);
    assert(r.x+r.w <= full.width && r.y+r.h <= full.height);
    for (unsigned y = 0; y < r.h; ++y)
      assert(!memcmp(tile.rgb+(size_t)y*r.w*3,full.rgb+((size_t)(r.y+y)*W+r.x)*3,r.w*3));
    free(tile.rgb);
  }
  free(full.rgb);
}
static void change_mixed(unsigned color) {
  change_apart(color);
  for (unsigned y = H / 2; y < H / 2 + 96; ++y)
    for (unsigned x = W / 2; x < W / 2 + 128; ++x)
      source[y * W + x] = color;
}
static void packed_panel(unsigned bytes) {
  enum { PITCH = 127, HEIGHT = 6 };
  struct FrameSpec region = {.sw=40, .sh=HEIGHT, .dw=40, .dh=HEIGHT,
                             .x=2, .y=1, .h=3};
  uint32_t pixels[3 * 35];
  uint8_t actual[PITCH * HEIGHT], reference[sizeof actual];
  angle = 0;
  var.xoffset = 1;
  var.yoffset = 1;
  fix.line_length = PITCH;
  panel = actual;
  for (unsigned i = 0; i < sizeof pixels / sizeof *pixels; i++)
    pixels[i] = 0xfedcab89u + i * 0x5d5d5d5du;
  for (region.w = 1; region.w <= 35; region.w++) {
    memset(actual, 0xa5, sizeof actual);
    memset(reference, 0xa5, sizeof reference);
    for (unsigned y = 0; y < region.h; y++) {
      for (unsigned x = 0; x < region.w; x++) {
        size_t offset = (var.yoffset + region.y + y) * PITCH +
                        (var.xoffset + region.x + x) * bytes;
        uint32_t color = pixels[y * region.w + x];
        for (unsigned b = 0; b < bytes; b++) reference[offset + b] = color >> (b * 8);
      }
    }
    blit_region(&region, pixels, bytes);
    assert(!memcmp(actual, reference, sizeof actual));
    uint32_t packed[3 * 35];
    memset(actual, 0xa5, sizeof actual);
    graphics_store_panel_pixels((uint8_t *)packed, pixels, region.w * region.h, bytes);
    region.layer_rgba = bytes << GFX_OUTPUT_PACK_SHIFT;
    blit_region(&region, packed, bytes);
    assert(!memcmp(actual, reference, sizeof actual));
    region.layer_rgba = 0;
  }
}
static void packed_rgb24_boundaries(void) {
  size_t page = (size_t)sysconf(_SC_PAGESIZE);
  assert(page >= 4096 && page <= 65536);
  uint8_t *source = mmap(NULL,2*page,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
  uint8_t *output = mmap(NULL,2*page,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
  assert(source != MAP_FAILED && output != MAP_FAILED);
  assert(!mprotect(source+page,page,PROT_NONE) && !mprotect(output+page,page,PROT_NONE));
  // 每次讓輸入與輸出緊鄰不可存取的頁面，涵蓋向量邊界與未對齊尾端。
  for (size_t count = 0; count <= 65; ++count) {
    uint32_t *colors = (uint32_t *)(source+page-count*4);
    uint8_t *bytes = output+page-count*3;
    for (size_t i = 0; i < count; ++i) colors[i] = 0xfedcab89u + i*0x5d5d5d5du;
    memset(bytes-16,0xa5,count*3+16);
    graphics_store_panel_pixels(bytes,colors,count,3);
    for (size_t i = 0; i < count; ++i)
      for (unsigned c = 0; c < 3; ++c) assert(bytes[3*i+c] == (uint8_t)(colors[i] >> (8*c)));
    for (unsigned i = 0; i < 16; ++i) assert((bytes-16)[i] == 0xa5);
  }
  assert(!munmap(source,2*page) && !munmap(output,2*page));
  puts("24 位元輸出在保護頁前核對 66 種像素長度，無越界讀寫。");
}
static void large_panel(bool contiguous, unsigned size) {
  struct FrameSpec region = {.sw=1107, .sh=1093, .dw=1107, .dh=1093,
                             .x=5, .y=9, .w=1089, .h=1007};
  if (size < 4) {
    region.layer_rgba = size << GFX_OUTPUT_PACK_SHIFT;
    region.sh *= 2;
    region.dh *= 2;
    region.h *= 2;
  }
  if (contiguous) {
    region.x = 0;
    region.w = region.dw;
  }
  size_t row_bytes = (size_t)region.w * size;
  uint8_t *pixels = malloc(row_bytes * region.h);
  var.xoffset = contiguous ? 0 : 2;
  var.yoffset = 1;
  angle = 0;
  fix.line_length = (region.dw + (contiguous ? 0 : 4)) * size;
  size_t bytes = (region.dh + var.yoffset) * fix.line_length;
  panel = malloc(bytes);
  uint8_t *expected_panel = malloc(bytes);
  assert(pixels && panel && expected_panel && present_worker);
  unsigned before_pan = atomic_load(&pans);
  const int cpus[] = {2, 1, -1, 2};
  for (unsigned k = 0; k < sizeof cpus / sizeof cpus[0]; k++) {
    available_cpus = cpus[k];
    memset(panel, 0xa5, bytes);
    memset(expected_panel, 0xa5, bytes);
    for (size_t i = 0; i < row_bytes * region.h; ++i) pixels[i] = i * 661u + k;
    for (unsigned y = 0; y < region.h; y++)
      memcpy(expected_panel + (size_t)(var.yoffset + region.y + y) * fix.line_length +
             (var.xoffset + region.x) * size, pixels + (size_t)y * row_bytes, row_bytes);
    unsigned before = copies_submitted;
    blit_region(&region, (const uint32_t *)pixels, size);
    memset(pixels, 0, row_bytes * region.h);
    assert(!memcmp(panel, expected_panel, bytes));
    assert(copies_submitted - before == (unsigned)(available_cpus > 1));
    assert(!present_pending && !pending_rows.source);
  }
  assert(atomic_load(&pans) == before_pan);
  free(expected_panel); free(panel); free(pixels);
}
static void check_refresh(void) {
  struct fb_var_screeninfo mode = {.xres=1280,.yres=800,.left_margin=80,.right_margin=120,
    .hsync_len=120,.upper_margin=16,.lower_margin=12,.vsync_len=7};
  assert(framebuffer_refresh_millihertz(&mode) == 0);
  mode.pixclock = 12500;
  assert(framebuffer_refresh_millihertz(&mode) == 59880);
  mode.vmode = FB_VMODE_DOUBLE;
  assert(framebuffer_refresh_millihertz(&mode) == 29940);
  mode.yres++;
  mode.vmode = FB_VMODE_INTERLACED;
  assert(framebuffer_refresh_millihertz(&mode) == 119617);
  mode.xres = 0;
  assert(framebuffer_refresh_millihertz(&mode) == 0);
  assert(linux_display_info().last_submit_us == UINT64_MAX);
  assert(linux_ui_refresh_millihertz() == DISPLAY_FALLBACK_MILLIHERTZ);
  var = (struct fb_var_screeninfo){.xres=1280,.yres=800};
  reported_mode = var;
  reported_mode_name = "U:1280x800p-120\n";
  poll_display_refresh(50);
  assert(linux_display_info().refresh_millihertz == 120000);
  assert(linux_ui_refresh_millihertz() == 120000);
  assert(framebuffer_mode_refresh("U:1280x801p-120\n",1280,800) == 0);
  assert(framebuffer_mode_refresh("U:1280x800p-1001\n",1280,800) == 0);
  assert(framebuffer_mode_refresh("U:1280x800p-120\nU:1280x800p-60\n",1280,800) == 0);
  reported_mode = (struct fb_var_screeninfo){.xres=1280,.yres=800,.left_margin=80,.right_margin=120,
    .hsync_len=120,.upper_margin=16,.lower_margin=12,.vsync_len=7,.pixclock=12500};
  poll_display_refresh(100);
  assert(linux_ui_refresh_millihertz() == 120000);
  poll_display_refresh(2050);
  assert(linux_display_info().refresh_millihertz == 59880 && linux_ui_refresh_millihertz() == 59880);
  strcpy(fix.id,"mdssfb_80000");
  reported_mdss_fps = "60\n";
  poll_display_refresh(4050);
  assert(linux_display_info().refresh_millihertz == 60000 && linux_ui_refresh_millihertz() == 60000);
  reported_mdss_fps = "0\n";
  poll_display_refresh(6050);
  assert(linux_display_info().refresh_millihertz == 59880);
  reported_mode = var;
  reported_mode_name = NULL;
  memset(fix.id,0,sizeof fix.id);
  poll_display_refresh(8050);
  assert(!linux_display_info().refresh_millihertz && linux_ui_refresh_millihertz() == 60000);
  reported_drm_timing = (struct DisplayTiming){120000,10049800000ull};
  poll_display_refresh(10050);
  assert(linux_display_info().refresh_millihertz == 120000);
  assert(linux_ui_next_frame(10050) == 10059);
  assert(linux_ui_next_frame(10059) == 10067);
  reported_drm_timing = (struct DisplayTiming){0};
}

static void check_scanout(void) {
  sharing = false;
  scanout_enabled = true;
  force_present = true;
  const uint64_t output_bytes = mock_transfer.output_bytes;
  unsigned before = atomic_load(&pans);
  linux_surface_frame(false);
  assert(scanout_flips == 1 && scanout_tiles.count == 1 && scanout_tiles.areas[0].w == W);
  scanout_tiles.count = 0;
  source[40*W+50] ^= 0xffffff;
  linux_surface_frame(false);
  assert(scanout_flips == 2 && scanout_tiles.count == 1 && scanout_tiles.areas[0].w == W);
  scanout_tiles.count = 0;
  source[(H-40)*W+(W-50)] ^= 0xffffff;
  linux_surface_frame(false);
  assert(scanout_flips == 3 && scanout_tiles.count == 2);
  assert(mock_transfer.output_bytes == output_bytes && atomic_load(&pans) == before);
  assert(linux_display_info().frame_flags == DISPLAY_FRAME_DRM_KMS);
  assert(linux_display_info().last_work.vulkan.output_bytes == 0);
  sharing = true;
  linux_surface_frame(false);
  wait_for_panel();
  assert(scanout_releases == 1 && !scanout.open && atomic_load(&pans) == before+1);
  assert(linux_display_info().last_work.vulkan.output_bytes > 0);
}

int main(int argc, char **argv) {
  assert(argc == 3 || (argc == 4 && !strcmp(argv[3], "startup")));
  check_refresh();
  assert(linux_orb_available(false) && !linux_orb_available(true));
  ribbon_service=true;
  assert(linux_orb_available(true));
  gpu_online=false;
  assert(!linux_orb_available(true));
  gpu_online=true;
  var.bits_per_pixel = (unsigned)atoi(argv[1]);
  angle = atoi(argv[2]);
  assert((angle == 0 || angle == 90 || angle == 180 || angle == 270) &&
         (var.bits_per_pixel == 16 || var.bits_per_pixel == 24 || var.bits_per_pixel == 32));
  packed_service = var.bits_per_pixel < 32;
  var.xres = angle % 180 ? H : W; var.yres = angle % 180 ? W : H;
  var.xoffset = 2; var.yoffset = 1;
  var.red = (struct fb_bitfield){16, 8, 0};
  var.green = (struct fb_bitfield){8, 8, 0};
  var.blue = (struct fb_bitfield){0, 8, 0};
  if (var.bits_per_pixel == 16) {
    var.red = (struct fb_bitfield){11, 5, 0}; var.green = (struct fb_bitfield){5, 6, 0};
    var.blue.length = 5;
  } else if (var.bits_per_pixel == 32) var.transp = (struct fb_bitfield){24, 8, 0};
  fix.line_length = (var.xres + 4) * (var.bits_per_pixel / 8);
  size_t bytes = (var.yres + 1) * fix.line_length;
  panel = malloc(bytes); map_x = malloc(var.xres * sizeof *map_x); map_y = malloc(var.yres * sizeof *map_y);
  assert(panel && map_x && map_y);
  memset(panel, 0xa5, bytes);
  screen.width = screen.stride = W; screen.height = H;
  panel_w = W; panel_h = H;
  assert(allocate_desktop_frame());
  source = screen.pixels;
  for (unsigned x = 0; x < var.xres; x++) map_x[x] = (angle == 90 || angle == 180) ? var.xres - 1 - x : x;
  for (unsigned y = 0; y < var.yres; y++) map_y[y] = (angle == 180 || angle == 270) ? var.yres - 1 - y : y;
  profile_frames = true;
  if (argc == 4) {
    gpu_online = false;
    show(1, "software", 0); assert(!calls && desktop_ready == 1);
    gpu_online = true;
    /* 軟體第一幀後沒有內容變更，GPU 仍須以新取樣重畫整張面板。 */
    show(1, "vulkan", 1); assert(calls == 1 && desktop_ready == 1);
    show(0, NULL, 0); assert(!calls);
    /* 閒置時 GPU 退出，像素內容沒變也要完整切換至軟體取樣。 */
    gpu_online = false;
    show(1, "software", 0); assert(!calls && desktop_ready == 1);
    show(0, NULL, 0); assert(!calls);
    gpu_online = true;
    show(1, "vulkan", 1); assert(calls == 1 && desktop_ready == 1);
    show(0, NULL, 0); assert(!calls);
    free(previous.screen); free(map_x); free(map_y); free(panel);
    assert(munmap(source, desktop_frame_bytes()) == 0);
    puts("軟體先送首幀，失去 Vulkan 及重新就緒時都重畫完整面板。");
    return 0;
  }
  show(1, "vulkan", 0); assert(calls == 1);
  char display_line[640], work_suffix[160];
  struct DisplayFrameWork full_work = linux_display_info().last_work;
  assert(full_work.regions == 1 && full_work.pixels == (uint64_t)W * H);
  snprintf(work_suffix,sizeof work_suffix,"\t1\t%u\t1\t%u\t%u\n",W*H,W*H*4,
           W*H*(var.bits_per_pixel/8));
  assert(display_info_line(display_line,sizeof display_line,4) && !strncmp(display_line,"v4\t",3));
  assert(strlen(display_line) > strlen(work_suffix) &&
         !strcmp(display_line+strlen(display_line)-strlen(work_suffix),work_suffix));
  assert(display_info_line(display_line,sizeof display_line,3) && !strstr(display_line,work_suffix));
  sharing = true;
  show(0, NULL, 0); assert(calls == 0);
  assert(shared_damage.count == 0);
  /* 在第一個真正的面板工作執行緒啟動前，以可控制的時計模擬前幀延遲。 */
  assert(!present_worker && !present_pending);
  present_worker = present_pending = simulate_panel_wait = true;
  fputs("下一幀模擬前次面板提交等待 1000 ms，以驗證計時區間。\n", stderr);
  change_apart(0x3ab6cc); show(1, "vulkan", 1); assert(calls > 1);
  assert(shared_damage.count == 2);
  assert(linux_display_info().last_work.regions == 2);
  assert_shared_pixels();
  batch_service = true;
  change_apart(0x3bc6dc); show(1, "vulkan", 1); assert(batch_calls == 1 && calls == 0);
  assert(linux_display_info().last_work.vulkan.requests == 1);
  change_mixed(0x97b8cb); show(1, "vulkan", 1); assert(batch_calls == 2 && calls == 1);
  fail_on_call = 1;
  change_mixed(0x14a8cd);
  show(1, "vulkan_then_software", 0); assert(batch_calls == 3 && calls == 1 && !gpu_online);
  assert(shared_damage.count == 1 && shared_damage.areas[0].w == var.xres &&
         shared_damage.areas[0].h == var.yres);
  assert(linux_display_info().last_work.pixels == (uint64_t)var.xres * var.yres);
  assert(linux_display_info().last_work.vulkan.requests == 1);
  batch_service = false;
  gpu_online = true;
  fail_on_call = 0;
  show(1, "vulkan", 1); assert(calls == 1);
  tile_service = false;
  packed_service = false;
  change_apart(0xf46285); show(1, "vulkan", 1); assert(calls == 1);
  tile_service = true;
  packed_service = var.bits_per_pixel < 32;
  fail_on_call = 2;
  change_apart(0xa8c382); show(1, "vulkan_then_software", 0); assert(calls == 2 && !gpu_online);
  change_apart(0x387e11); show(1, "software", 0); assert(calls == 0);
  memset(panel + var.yoffset * fix.line_length + var.xoffset * (var.bits_per_pixel / 8),
         0xff, var.bits_per_pixel / 8);
  force_present = true;
  show(1, "software", 0); assert(!force_present && desktop_ready == 1);
  gpu_online = true;
  show(1, "vulkan", 1); assert(calls == 1);
  fail_on_call = 0;
  change_apart(0x5a47c1); show(1, "vulkan", 1); assert(calls > 1);
  fail_on_call = 1;
  change_apart(0xe539af); show(1, "software_after_vulkan_error", 0); assert(calls == 1 && !gpu_online);
  assert(last_display_flags == DISPLAY_FRAME_VULKAN_FALLBACK);
  profile_frames = false;
  change_apart(0xd93716); show(1, NULL, 0); assert(calls == 0);
  fail_on_call = 0;
  gpu_online = true;
  change_apart(0x742b8d); show(1, NULL, 0); assert(calls == 1);
  show(0, NULL, 0); assert(calls == 0);
  shown_bar = 0;
  show(1, NULL, 0); assert(calls == 1 && previous.bar == 0);
  shown_bar = LINUX_STATUS_HEIGHT;
  show(1, NULL, 0); assert(calls == 1 && previous.bar == LINUX_STATUS_HEIGHT);
  uint32_t *content = source + LINUX_STATUS_HEIGHT * W;
  activity_begin(0,false,linux_ui_refresh_millihertz());
  activity_place(content, W, 30, 40, 0, 0, W, H - LINUX_STATUS_HEIGHT, 0x176ae0);
  activity_finish(content, W);
  show(1, NULL, 0);
  assert(activity_animate(content, W, 35));
  calls = 0;
  assert(linux_surface_activity_frame());
  wait_for_panel();
  assert(calls == 1);
  assert(shared_damage.count == 1 && shared_damage.areas[0].w < var.xres);
  assert_shared_pixels();
  /* 一般刷新再次檢查整張畫面時，應已完整包含 GPU 畫出的動畫。 */
  show(0, NULL, 0);
  gpu_online = false;
  show(1, NULL, 0);
  assert(activity_animate(content, W, 70));
  clock_reads = 0;
  assert(linux_surface_activity_frame());
  assert(clock_reads == 2 && linux_display_info().last_frame == DISPLAY_SOFTWARE_FRAME);
  assert(linux_display_info().last_submit_us != UINT64_MAX);
  assert(linux_display_info().last_work.pixels && !linux_display_info().last_work.vulkan.requests);
  assert(shared_damage.count == 1 && shared_damage.areas[0].w < var.xres);
  assert_shared_pixels();
  magnifier_toggle();
  assert(magnifier_follow(100,150));
  linux_surface_frame(false);
  assert(shared_damage.count == 1 && same_region(shared_damage.areas[0],previous_magnifier.lens));
  assert_shared_pixels();
  struct Region old_lens = previous_magnifier.lens;
  assert(magnifier_follow(800,150));
  linux_surface_frame(false);
  assert(shared_damage.count == 2 && same_region(shared_damage.areas[0],old_lens) &&
         same_region(shared_damage.areas[1],previous_magnifier.lens));
  assert_shared_pixels();
  magnifier_toggle();
  show(1, NULL, 0);
  gpu_online = true;
  size_t frame_bytes = desktop_frame_bytes();
  /* 寫回同一份場景，確保測試涵蓋畫布上所有頁面。 */
  uint32_t *redrawn = malloc(frame_bytes);
  assert(redrawn);
  memcpy(redrawn, source, frame_bytes);
  memcpy(source, redrawn, frame_bytes);
  size_t resident_before = frame_resident_bytes();
  assert(resident_before >= frame_bytes);
  previous.layer = malloc(sizeof *previous.layer);
  previous.count = 1;
  assert(previous.screen && previous.layer && linux_set_screen(false));
  assert(!previous.screen && !previous.layer && transfer_releases == 1);
  size_t resident_asleep = frame_resident_bytes();
  assert(!resident_asleep);
  assert(linux_set_screen(true) && force_present);
  assert(screen.pixels == source && !frame_resident_bytes());
  memcpy(source, redrawn, frame_bytes);
  show(1, NULL, 0);
  assert(calls == 1 && previous.screen);
  allow_blank = true;
  assert(linux_set_screen(false) && !previous.screen && !previous.layer && transfer_releases == 2);
  assert(!frame_resident_bytes());
  assert(linux_set_screen(false) && transfer_releases == 2);
  allow_blank = false;
  assert(!linux_set_screen(true));
  allow_blank = true;
  assert(linux_set_screen(true) && force_present);
  memcpy(source, redrawn, frame_bytes);
  show(1, NULL, 0);
  assert(calls == 1 && previous.screen);
  show(0, NULL, 0);
  gpu_online = false;
  assert(linux_set_screen(false) && !previous.screen);
  assert(linux_set_screen(true));
  memcpy(source, redrawn, frame_bytes);
  free(redrawn);
  show(1, NULL, 0);
  assert(!calls && previous.screen);
  printf("frame_resident_bytes=%zu/%zu/%zu\n",resident_before,resident_asleep,frame_resident_bytes());
  filter_mode = COLOR_FILTER_GRAYSCALE;
  show(1,NULL,0);
  assert(calls == 0 && last_display_frame == DISPLAY_SOFTWARE_FRAME);
  show(0,NULL,0);
  gpu_online = true;
  filter_mode = COLOR_FILTER_INVERT;
  show(1,NULL,0);
  assert(calls == 1 && last_display_frame == DISPLAY_VULKAN_FRAME);
  assert(last_display_flags == DISPLAY_FRAME_CPU_COLOR);
  batch_service = true;
  unsigned prior_batches = batch_calls;
  change_apart(0x1259ab);
  show(1,NULL,0);
  assert(batch_calls == prior_batches+1 && calls == 0);
  assert(last_display_flags == DISPLAY_FRAME_CPU_COLOR);
  batch_service = false;
  filter_service = true;
  filter_mode = COLOR_FILTER_GRAYSCALE_INVERT;
  show(1,NULL,0);
  assert(calls == 1 && last_display_frame == DISPLAY_VULKAN_FRAME);
  change_apart(0x476de0);
  show(1,NULL,0);
  assert(calls == 2);
  warmth_level = 54;
  show(1,NULL,0);
  assert(calls == 1 && last_display_frame == DISPLAY_VULKAN_FRAME);
  assert(last_display_flags == DISPLAY_FRAME_CPU_COLOR);
  warmth_service = true;
  warmth_level = 100;
  show(1,NULL,0);
  assert(calls == 1 && last_display_frame == DISPLAY_VULKAN_FRAME);
  assert(!last_display_flags);
  show(0,NULL,0);
  warmth_level = 0;
  filter_mode = COLOR_FILTER_OFF;
  show(1,NULL,0);
  assert(calls == 1);
  shown_orb = (struct OrbSpec){.cx=W/2,.cy=H/2,.span=42,.tick=0x173849};
  unsigned radius=shown_orb.span*92/240;
  for (unsigned y=shown_orb.cy-radius;y<=shown_orb.cy+radius;y++)
    for (unsigned x=shown_orb.cx-shown_orb.span;x<=shown_orb.cx+shown_orb.span;x++)
      source[y*W+x]=GFX_ORB_PIXEL;
  force_present=true;
  show(1,NULL,0);
  unsigned before=atomic_load(&pans);
  shown_orb.tick=0x44a5a2;
  source[47*W+5]=0x44cc11u;
  struct DamageRegions overlay={.count=1,.areas={{5,47,1,1}}};
  calls=0;
  linux_surface_changed(&overlay,true);
  wait_for_panel();
  assert(atomic_load(&pans)==before+1 && previous.orb.tick==shown_orb.tick);
  assert(calls==2 && shared_damage.count==2);
  assert_shared_pixels();
  if (var.bits_per_pixel == 32 && angle == 0) check_scanout();
  free(previous.screen); free(map_x); free(map_y); free(panel);
  assert(munmap(source, desktop_frame_bytes()) == 0);
  printf("面板 %u 位元、旋轉 %d 度，局部繪圖、夜間暖色、相容服務、失敗回復與喚醒通過。\n",
         var.bits_per_pixel, angle);
  unsigned pixel_bytes = var.bits_per_pixel / 8;
  if (pixel_bytes < 4) {
    packed_panel(pixel_bytes);
    puts("緊密色彩格式的非對齊列、裁切及尾端像素通過。");
  }
  if (pixel_bytes == 3) packed_rgb24_boundaries();
  large_panel(false, pixel_bytes);
  large_panel(true, pixel_bytes);
  puts("大型面板並行寫入、單核心與無法查詢核心數的回退、來源畫格生命週期通過。");
  return 0;
}
