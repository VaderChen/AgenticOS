#define _GNU_SOURCE
#include "../../kernel/boot-splash.h"
#include "../../kernel/system.h"
#include "../ui/font.h"
#include "desktop-wire.h"
#include "../../kernel/ui.h"
#include "../display/display-size.h"
#include "../display/display-info.h"
#include "../display/display-gpu.h"
#include "../display/display-kms.h"
#include "../display/host-display.h"
#include "../display/display-timing.h"
#include "../display/display-color.h"
#include "../display/display-motion.h"
#include "../input/mouse-settings.h"
#include "../input/key-repeat.h"
#include "../input/mouse-keys.h"
#include "../input/keyboard-filters.h"
#include "../input/sticky-keys.h"
#include "../apps/app-view.h"
#include "../display/color-meter.h"
#include "../display/magnifier.h"
#include "../input/touchpad.h"
#include "../input/touchpad-settings.h"
#include "../ui/input-text.h"
#include "../ui/coverage.h"
#include "../audio/audio-control.h"
#include "../ui/activity.h"
#include "../browser/client.h"
#include "../browser/image-clipboard.h"
#include <glob.h>
#include "../graphics/client.h"
#include "../graphics/damage.h"
#include "../graphics/pixels.h"
#include "../graphics/orb-raster.h"
#include "../monitor/monitor-view.h"
#include "notification-view.h"
#include "../monitor/process-view.h"
#include "../files/files-view.h"
#include "../apps/svn-view.h"
#include "../apps/git-view.h"
#include "../apps/print-view.h"
#include "desktop-open.h"
#include "desktop-folder.h"
#include "../ui/theme-runtime.h"
#include "../ui/surface.h"
#include "../wallpaper/wallpaper.h"
#include "../display/screenshot.h"
#include "../apps/video-view.h"
#include "../apps/media-view.h"
#include "../sharing/vnc-share.h"
#include "../sharing/vnc-viewer.h"
#include "../sharing/remote-viewer.h"
#include "../android/android-icon.h"
#include "../sharing/screen-share.h"
#include "../sharing/yourdesk.h"
#include "../files/file-picker.h"
#include "../apps/text-editor.h"
#include "power.h"
#include "power-profile-view.h"
#include "../audio/audio-devices-view.h"
#include "screen-idle.h"
#include "shell-menu.h"
#include "../clock/clock-timer.h"
#include "../clock/clock-world.h"
#include "../monitor/hardware-status.h"
#include "../monitor/hardware-view.h"
#include "../webview/client.h"
#include "../chat-web/view.h"
#include "../apps/app-document.h"
#include "../terminal/terminal.h"
#include "../apps/vault-view.h"
#include "windows.h"
#include <errno.h>
#include <dirent.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <arpa/inet.h>
#include <limits.h>
#include <linux/fb.h>
#define on_key linux_headers_on_key
#include <linux/input.h>
#undef on_key
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/inotify.h>
#include <sys/mman.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <sys/stat.h>
#include <sys/sysinfo.h>
#include <sys/utsname.h>
#include <time.h>
#include <unistd.h>

static struct fb_var_screeninfo var, splash_mode;
static struct fb_fix_screeninfo fix;
static uint8_t *panel;
static Display screen;
static struct DamageHistory previous;
static struct LayerCoverage layer_coverage;
static struct DamageRegions pending_edges;
static struct MagnifierView previous_magnifier;
static uint32_t *magnifier_samples;
static size_t magnifier_capacity;

static int fb, angle, volume;
static unsigned panel_w, panel_h, *map_x, *map_y;
static bool resizable_panel, tablet_panel, host_fullscreen;
static struct DisplayKms *kms;
static struct DamageRegions kms_previous_damage;
static struct DamageRegions kms_cached_patches;
static struct DisplayScanoutStats kms_stats;
static uint64_t kms_pending_reused_pixels;
static uint64_t kms_vblank_ns,kms_retry_at;
static bool recording_framebuffer, sharing_framebuffer;
static unsigned kms_next_slot,kms_frames;
static struct KmsProfile { uint64_t video_frame; unsigned glass,previews; bool log; } kms_profile;
static bool cpu_panel_requested;
static volatile sig_atomic_t stop_requested;
/* 只用於實作此協定的 fbdev。實體裝置仍以標準 fbdev 路徑運作。 */
struct PendingPanel { uint32_t width, height; };
#define FBIO_AGENTICOS_PENDING _IOR('F', 0xe2, struct PendingPanel)
#define FBIO_AGENTICOS_FINISH _IOW('F', 0xe3, uint32_t)
#define FBIO_AGENTICOS_HOST_FULLSCREEN _IO('F', 0xe4)
bool linux_host_aquarium(const uint64_t request[8]) {
  return host_fullscreen && ioctl(fb, _IOW('F', 0xe7, uint64_t[8]), request) == 0;
}
bool linux_host_fullscreen_supported(void) { return host_fullscreen; }
enum { PENDING_PANEL_OFFSET = 4096 };
static void apply_pending_panel(uint64_t current);
enum InputKeyState {
  INPUT_KEY_UP, INPUT_KEY_FORWARDED, INPUT_KEY_MOUSE, INPUT_KEY_WAITING, INPUT_KEY_REJECTED,
  INPUT_KEY_MODIFIER, INPUT_KEY_CHORD
};
struct DesktopInput {
  int fd, slot, x, y, wheel;
  int wheel_fraction;
  int64_t wheel_high;
  bool has_high_wheel;
  int64_t dx, dy;
  struct MouseMotion motion;
  struct Touchpad *touchpad;
  char path[64];
  dev_t device;
  ino_t inode;
  struct input_absinfo ax, ay;
  bool down, context_pending, middle_pending, absolute, multitouch, show_cursor, updated, valid_x, valid_y, power_key;
  bool readable, discard_report, monotonic_clock, touchpad_lost;
  uint8_t keys[DESKTOP_SCAN_COUNT];
  uint8_t chord[DESKTOP_SCAN_COUNT];
  uint64_t last_release[DESKTOP_SCAN_COUNT];
};
static struct DesktopInput inputs[32];
static unsigned input_count;
static uint64_t touchpad_typing_until;
static struct SlowPress { uint64_t at; int fd; unsigned code; } slow_presses[32];
static unsigned slow_press_count;
static enum WinId slow_press_focus;
static const unsigned sticky_codes[] = {
  KEY_LEFTSHIFT,KEY_RIGHTSHIFT,KEY_LEFTCTRL,KEY_RIGHTCTRL,
  KEY_LEFTALT,KEY_RIGHTALT,KEY_LEFTMETA,KEY_RIGHTMETA
};
static struct { unsigned waiting, locked, emitting; enum WinId focus; bool guarded; } sticky;
static int input_watch = -1;
static bool watch_readable, wire_readable = true;
static uint64_t retry_inputs;
static void update_inputs(void);
static bool screen_awake=true,force_present,has_power_key,power_held;
static enum DisplayFrame last_display_frame;
static unsigned last_display_flags;
static struct DisplaySubmissions submissions;
static void sample_submit(uint64_t us) {
  if (us == UINT64_MAX) return;
  submissions.us[submissions.next] = us;
  submissions.next = (submissions.next+1) % DISPLAY_SUBMIT_CAPACITY;
  if (submissions.count < DISPLAY_SUBMIT_CAPACITY) ++submissions.count;
}
static uint64_t last_display_submit_us = UINT64_MAX;
static struct DisplayFrameWork last_display_work;
static unsigned display_refresh_millihertz;
static uint64_t display_vblank_ns;
static unsigned host_vblank_lead;
struct HostVblank {
  uint64_t ns;
  uint32_t refresh, lead;
};
#define HOST_VBLANK_INFO _IOR('F',0xe5,struct HostVblank)
static uint64_t refresh_check_at;
static uint8_t received[16384];
static size_t available, pos;
static struct DesktopWire outgoing;
static BlockDevice disk;

static bool profile_frames;
static unsigned splash_frames;
static atomic_bool preparing;
static const char boot_timing_file[] = "/run/agenticos-boot-timing";
static const char initial_boot_timing_file[] = "/run/agenticos-first-desktop";
static struct {
  char boot_id[37];
  uint64_t launch, splash, desktop, vulkan;
  enum DisplayFrame first_renderer;
} startup;
static struct FrameSpec panel_frame(void) {
  return (struct FrameSpec){.sw=screen.width,.sh=screen.height,.dw=var.xres,.dh=var.yres,.rotation=(unsigned)angle};
}
bool linux_surface_uses_edge_patches(void) {
  const struct FrameSpec frame = panel_frame();
  unsigned sx, sy;
  return graphics_edge_scale(&frame,&sx,&sy);
}
const uint32_t *linux_surface_edge_baseline(void) {
  if (force_present || !previous.screen || previous.width!=screen.width ||
      previous.height!=screen.height || !linux_surface_uses_edge_patches()) return NULL;
  return previous.screen;
}
void linux_surface_edge_damage(const struct DamageRegions *logical) {
  for (unsigned i=0;i<logical->count;i++) graphics_add_region(&pending_edges,logical->areas[i]);
}
static void die(const char *msg) {
  perror(msg);
  exit(1);
}
static size_t desktop_frame_bytes(void) {
  return (size_t)screen.stride * screen.height * sizeof *screen.pixels;
}
static bool allocate_desktop_frame(void) {
  void *frame = mmap(NULL, desktop_frame_bytes(), PROT_READ | PROT_WRITE,
                     MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if (frame == MAP_FAILED) return false;
  screen.pixels = frame;
  return true;
}
static uint64_t now(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return (uint64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}
/* 已取消的按鍵維持等待狀態，直到實體放開為止。 */
void linux_cancel_slow_keys(void) { slow_press_count = 0; }

void linux_clear_key_releases(void) {
  for (unsigned i = 0; i < input_count; ++i)
    memset(inputs[i].last_release,0,sizeof inputs[i].last_release);
}

enum StickyKeysState linux_sticky_keys_state(void) {
  return sticky.locked ? STICKY_KEYS_LOCKED : sticky.waiting ? STICKY_KEYS_WAITING : STICKY_KEYS_NONE;
}

static void sticky_status_changed(void) {
  if (screen_guard_active()) desktop_invalidate();
  else desktop_status_invalidate(STATUS_KEYBOARD);
}

void linux_reset_sticky_keys(void) {
  if (sticky.waiting || sticky.locked) sticky_status_changed();
  sticky.waiting = sticky.locked = 0;
  for (unsigned i = 0; i < input_count; ++i) {
    memset(inputs[i].chord,0,sizeof inputs[i].chord);
    for (unsigned key = 0; key < sizeof sticky_codes/sizeof sticky_codes[0]; ++key) {
      unsigned code = sticky_codes[key];
      if (inputs[i].keys[code] == INPUT_KEY_MODIFIER) inputs[i].keys[code] = INPUT_KEY_REJECTED;
    }
  }
}

static unsigned slow_input_wait(uint64_t current,unsigned wait) {
  if (!slow_press_count) return wait;
  uint64_t at = slow_presses[0].at;
  if (at <= current) return 0;
  return at-current < wait ? (unsigned)(at-current) : wait;
}
static uint64_t monotonic_us(void) {
  struct timespec t;
  if (clock_gettime(CLOCK_MONOTONIC, &t)) return UINT64_MAX;
  return (uint64_t)t.tv_sec * 1000000 + t.tv_nsec / 1000;
}
uint64_t linux_retention_ms(void) {
  struct timespec t;
  if (clock_gettime(CLOCK_BOOTTIME, &t)) return now();
  return (uint64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}
static void startup_begin(void) {
  startup.launch = linux_retention_ms();
  FILE *file = fopen("/proc/sys/kernel/random/boot_id","r");
  if (!file) return;
  char boot_id[38] = "";
  if (fgets(boot_id,sizeof boot_id,file) && boot_id[36] == '\n') {
    memcpy(startup.boot_id,boot_id,36);
    startup.boot_id[36] = 0;
    // 保留上一個桌面程序的快照。首次啟動時沒有舊檔，後續重啟不覆寫最早量測。
    (void)link(boot_timing_file,initial_boot_timing_file);
  }
  fclose(file);
}
static void startup_present(enum DisplayFrame renderer) {
  if (!startup.boot_id[0] || (startup.desktop && (startup.vulkan || renderer != DISPLAY_VULKAN_FRAME)))
    return;
  uint64_t presented = linux_retention_ms();
  if (!startup.desktop) {
    startup.desktop = presented;
    startup.first_renderer = renderer;
  }
  if (renderer == DISPLAY_VULKAN_FRAME) startup.vulkan = presented;
  // 只記錄首幀與第一次 Vulkan 提交。讀者可在重新啟動時取用完整快照。
  char temp[] = "/run/.agenticos-boot-timing.XXXXXX";
  int fd = mkstemp(temp);
  if (fd < 0) return;
  bool written = dprintf(fd,"v1\t%s\t%llu\t%llu\t%llu\t%llu\t%u\t%s\n",startup.boot_id,
                         (unsigned long long)startup.launch,(unsigned long long)startup.splash,
                         (unsigned long long)startup.desktop,(unsigned long long)startup.vulkan,
                         splash_frames,startup.first_renderer == DISPLAY_VULKAN_FRAME ? "vulkan" : "software") > 0 &&
                 fchmod(fd,0644) == 0;
  bool closed = close(fd) == 0;
  if (!written || !closed || rename(temp,boot_timing_file)) unlink(temp);
}
uint32_t linux_orb_seed(uint32_t fallback) {
  uint32_t seed;
  /* 僅供光球配色。冷開機時亂數池仍在初始化，也要能立即顯示桌面。 */
  return getrandom(&seed, sizeof seed, GRND_NONBLOCK) == (ssize_t)sizeof seed ? seed : fallback;
}
bool linux_orb_available(bool ribbon) {
  return graphics_device()!=NULL && (!ribbon || graphics_supports_voice_ribbon());
}

static uint64_t framebuffer_refresh_millihertz(const struct fb_var_screeninfo *mode) {
  if (!mode->pixclock || !mode->xres || !mode->yres) return 0;
  uint64_t horizontal = (uint64_t)mode->xres + mode->left_margin + mode->right_margin + mode->hsync_len;
  uint64_t vertical = (uint64_t)mode->yres + mode->upper_margin + mode->lower_margin + mode->vsync_len;
  /* fbdev reports field frequency for interlaced modes. */
  if (mode->vmode & FB_VMODE_INTERLACED) vertical /= 2;
  if (mode->vmode & FB_VMODE_DOUBLE) vertical *= 2;
  return vertical ? 1000000000000000ull / mode->pixclock / horizontal / vertical : 0;
}

static unsigned framebuffer_mode_refresh(const char *line, unsigned width, unsigned height) {
  char origin, scan;
  unsigned mode_width, mode_height, hz;
  int end = 0;
  if (sscanf(line,"%c:%ux%u%c-%u %n",&origin,&mode_width,&mode_height,&scan,&hz,&end) != 5 ||
      !end || line[end] || !strchr("USVD",origin) || !strchr("pid",scan) ||
      mode_width != width || mode_height != height ||
      hz < DISPLAY_MIN_MILLIHERTZ / 1000 || hz > DISPLAY_MAX_MILLIHERTZ / 1000) return 0;
  return hz * 1000;
}

static unsigned framebuffer_current_refresh(const struct fb_var_screeninfo *mode) {
  char line[64];
  /* Qualcomm MDSS 的動態更新率可能先於通用 framebuffer 時序更新。 */
  if (!strncmp(fix.id,"mdssfb",6)) {
    FILE *file = fopen("/sys/class/graphics/fb0/dynamic_fps","r");
    if (file) {
      unsigned hz = 0;
      int end = 0;
      bool read = fgets(line,sizeof line,file) != NULL;
      fclose(file);
      if (read && sscanf(line,"%u %n",&hz,&end) == 1 && end && !line[end] &&
          hz >= DISPLAY_MIN_MILLIHERTZ / 1000 && hz <= DISPLAY_MAX_MILLIHERTZ / 1000)
        return hz * 1000;
    }
  }
  uint64_t refresh = framebuffer_refresh_millihertz(mode);
  if (refresh < DISPLAY_MIN_MILLIHERTZ || refresh > DISPLAY_MAX_MILLIHERTZ) {
    refresh = 0;
    FILE *file = fopen("/sys/class/graphics/fb0/mode","r");
    if (file) {
      if (fgets(line,sizeof line,file))
        refresh = framebuffer_mode_refresh(line,mode->xres,mode->yres);
      fclose(file);
    }
  }
  return (unsigned)refresh;
}

static void update_display_refresh(const struct fb_var_screeninfo *mode,uint64_t current) {
  refresh_check_at = current + 2000;
  struct DisplayTiming timing = display_gpu_timing(fb,mode->xres,mode->yres);
  display_vblank_ns = timing.vblank_ns;
  unsigned refresh = timing.refresh_millihertz ? timing.refresh_millihertz : framebuffer_current_refresh(mode);
  unsigned previous_lead = host_vblank_lead;
  host_vblank_lead = 0;
  struct HostVblank host = {0};
  if (!display_vblank_ns && host_fullscreen && !ioctl(fb, HOST_VBLANK_INFO, &host) &&
      host.ns && host.refresh >= DISPLAY_MIN_MILLIHERTZ && host.refresh <= DISPLAY_MAX_MILLIHERTZ &&
      host.lead && host.lead < 1000000u / host.refresh) {
    uint64_t anchor = host.ns / 1000000;
    if (anchor <= current && current-anchor <= 2000) {
      refresh = host.refresh;
      display_vblank_ns = host.ns;
      host_vblank_lead = host.lead;
    }
  }
  if (previous_lead != host_vblank_lead)
    fprintf(stderr,"display_guest_vblank rate=%u lead_ms=%u\n",refresh,host_vblank_lead);
  if (display_refresh_millihertz == refresh) return;
  /* 不混合不同更新週期的樣本。 */
  submissions.count = submissions.next = 0;
  display_refresh_millihertz = refresh;
  desktop_invalidate();
}

static void poll_display_refresh(uint64_t current) {
  if (current < refresh_check_at) return;
  struct fb_var_screeninfo mode;
  if (ioctl(fb,FBIOGET_VSCREENINFO,&mode) == 0 && mode.xres == var.xres && mode.yres == var.yres)
    update_display_refresh(&mode,current);
  else
    refresh_check_at = current + 2000;
}

unsigned linux_ui_refresh_millihertz(void) {
  return display_refresh_millihertz ? display_refresh_millihertz : DISPLAY_FALLBACK_MILLIHERTZ;
}
uint64_t linux_ui_next_frame(uint64_t current) {
  unsigned refresh = linux_ui_refresh_millihertz();
  if (!kms_vblank_ns) {
    uint64_t anchor = display_vblank_ns / 1000000;
    unsigned lead = anchor <= current && current-anchor < 2900 ? host_vblank_lead : 0;
    return display_next_vblank(current+lead,refresh,display_vblank_ns)-lead;
  }
  /* 安排合成在垂直同步前開始，避免同一格點醒來才送件。 */
  unsigned lead_ms = refresh > 120000 ? 2 : 4;
  return display_next_vblank(current+lead_ms,refresh,kms_vblank_ns)-lead_ms;
}

struct DisplayInfo linux_display_info(void) {
  struct DisplayInfo info = {
    .width=screen.width, .height=screen.height, .output_width=var.xres, .output_height=var.yres,
    .bits=var.bits_per_pixel, .rotation=(unsigned)angle, .state=graphics_state(),
    .kind=graphics_device_kind(), .last_frame=last_display_frame, .frame_flags=last_display_flags,
    .refresh_millihertz=display_refresh_millihertz, .last_submit_us=last_display_submit_us,
    .submissions=&submissions, .last_work=last_display_work,.scanout=kms_stats,
    .awake=screen_awake,
    .device=graphics_device(),
  };
  _Static_assert(sizeof info.output > sizeof fix.id,"framebuffer 名稱須以 NUL 結尾");
  memcpy(info.output,fix.id,sizeof fix.id);
  return info;
}

enum GraphicsRetry linux_retry_graphics(void) {
  if (!screen_awake || screen_guard_active() || power_waiting()) return GFX_RETRY_UNAVAILABLE;
  enum GraphicsRetry result = graphics_retry(now());
  if (result == GFX_RETRY_STARTED || result == GFX_RETRY_UNAVAILABLE) desktop_invalidate();
  return result;
}

static void set_graphics_preference(const char *selected) {
  char output[DISPLAY_GPU_PCI_SIZE], render[DISPLAY_GPU_RENDER_PATH];
  display_gpu_output(fb,output);
  const char *automatic = *output ? output : display_gpu_site_default();
  graphics_gpu_preference(selected,automatic);
  const char *target = *selected ? selected : automatic;
  display_gpu_render_node(target,render);
  if (*selected && !*render) {
    target = automatic;
    display_gpu_render_node(target,render);
  }
  webview_set_render_node(render);
  wallpaper_video_set_gpu(render,target);
}

static void close_kms(void) {
  if (!kms) return;
  if (screenshot_recording_capturing()) recording_framebuffer = true;
  display_kms_close(kms);
  kms = NULL;
  kms_vblank_ns = 0;
  kms_frames = 0;
  kms_cached_patches = (struct DamageRegions){0};
  kms_pending_reused_pixels = 0;
  kms_profile = (struct KmsProfile){0};
  graphics_scanout_release();
  force_present = true;
}

static void kms_fallback(const char *operation);
static void kms_flip_completed(struct KmsVblank vblank);

bool linux_surface_busy(void) { return display_kms_pending_fd(kms) >= 0; }

static void poll_kms(short events,uint64_t current) {
  if (!linux_surface_busy()) return;
  struct KmsVblank vblank;
  enum KmsFlipStatus status = display_kms_process(kms,events,current,&vblank);
  if (status == KMS_FLIP_DONE) kms_flip_completed(vblank);
  else if (status == KMS_FLIP_ERROR) kms_fallback("頁面翻轉通知");
}

static void request_desktop_stop(int sig) {
  (void)sig;
  stop_requested = 1;
}

bool linux_select_display_gpu(const char *pci) {
  if (!screen_awake || screen_guard_active() || power_waiting()) return false;
  bool changed = strcmp(pci,display_gpu_load()) != 0;
  if (changed && !display_gpu_save(pci)) return false;
  if (!changed && !graphics_gpu_fallback() && !graphics_can_retry()) return true;
  close_kms();
  kms_retry_at = 0;
  set_graphics_preference(pci);
  graphics_restart(now());
  force_present = true;
  desktop_invalidate();
  return true;
}

static void record_display_frame(enum DisplayFrame frame,unsigned flags,uint64_t started_us,
                                 struct DisplayFrameWork work) {
  uint64_t submitted_us = monotonic_us();
  last_display_submit_us = submitted_us != UINT64_MAX && started_us <= submitted_us ?
    submitted_us - started_us : UINT64_MAX;
  sample_submit(last_display_submit_us);
  last_display_work = work;
  if (last_display_frame == frame && last_display_flags == flags) return;
  last_display_frame = frame;
  last_display_flags = flags;
  if (window_content_visible(WIN_DISPLAY)) desktop_invalidate();
}
static void trace(const char *s) {
  if (!strncmp(s, "input:", 6))
    return;
  fprintf(stderr, "%s\n", s);
}
static void iface(void) {}
static void sync_wire(void) {
  if (!wire_flush(&outgoing,STDOUT_FILENO)) die("agent socket");
}
static void queue_frame(const uint8_t *header,unsigned h,const char *body,unsigned n) {
  if (!wire_enqueue(&outgoing,header,h,body,n)) {
    int error = errno;
    perror("桌面訊息未送出");
    set_status(error == ENOBUFS ? "busy" : "out_of_memory");
  }
}
static int get(void) {
  if (pos == available) {
    if (!wire_readable) return -1;
    ssize_t n = read(STDIN_FILENO, received, sizeof received);
    if (!n)
      exit(0);
    if (n < 0) {
      if (errno == EAGAIN) wire_readable = false;
      if (errno == EAGAIN || errno == EINTR)
        return -1;
      die("agent socket");
    }
    pos = 0;
    available = (size_t)n;
  }
  return received[pos++];
}
static void idle(void) {
  if (stop_requested) exit(0);
  /* 傳輸工作每輪有讀取上限。已進入使用者空間的後續資料不會再次觸發 POLLIN。 */
  bool desktop_active = screen_awake && !power_waiting();
  if (!desktop_active) close_kms();
  bool clock_visible = desktop_active && !screen_guard_active();
  struct RemoteViewer *android=remote_viewer(WIN_ANDROID);
  struct RemoteViewer *vnc=remote_viewer(WIN_VNC_VIEWER), *yourdesk=remote_viewer(WIN_YOURDESK);
  if (!clock_visible) {
    remote_viewer_poll(android,0,false);
    remote_viewer_poll(vnc,0,false);
    remote_viewer_poll(yourdesk,0,false);
    yourdesk_host_poll(0,false);
  }
  clock_timer_poll(clock_visible);
  uint64_t current=now();
  enum WinId saved_content=app_view_owner();
  app_view_bind(WIN_CONTENT);
  int webview_fd = desktop_active ? webview_descriptor() : -1;
  enum { INPUT_WATCH = 2, GRAPHICS = 6, SCREENSHOT = 10,
         DIRECTORY_WATCH = 18, LOG_EXPORT = 20, OPENER = LOG_EXPORT + 1, VNC_SHARE = OPENER + DESKTOP_OPEN_FDS,
         VNC_VIEWER = VNC_SHARE + VNC_SHARE_WAITERS, ANDROID_VIEW = VNC_VIEWER + 1, YOURDESK = ANDROID_VIEW + 1,
         YOURDESK_HOST = YOURDESK + 1, CAPTURE_CLIENT = YOURDESK_HOST + 1,
         FILE_LAYOUT = CAPTURE_CLIENT + 1, WORLD_CLOCK = FILE_LAYOUT + 1,
         BATTERY_ESTIMATE = WORLD_CLOCK + 1, HARDWARE_EVENTS = BATTERY_ESTIMATE + 1,
         HARDWARE_QUERY = HARDWARE_EVENTS + 1, FILE_THUMBNAILS = HARDWARE_QUERY + 1,
         POWER_PROFILE = FILE_THUMBNAILS + 1, FILE_BACKGROUND = POWER_PROFILE + 1,
         READER_FD = FILE_BACKGROUND + 1, WALLPAPER = READER_FD + 2, AUDIO_DEVICES = WALLPAPER + 1,
         AUDIO_HOTPLUG = AUDIO_DEVICES + 1, PANEL_MODE = AUDIO_HOTPLUG + 1,
         DESKTOP_FOLDER = PANEL_MODE + 1, THEME = DESKTOP_FOLDER + DESKTOP_FOLDER_WAITERS,
         WALLPAPER_VIDEO = THEME + 1, KMS_FLIP = WALLPAPER_VIDEO + 1, SVN = KMS_FLIP + 1, EXTRA_CONTENT = SVN + 1, WIRE_OUTPUT = EXTRA_CONTENT + 2*(CONTENT_LIMIT-1), CHAT_WEB_FD = WIRE_OUTPUT + 1, CHAT_PREVIEW = CHAT_WEB_FD + 1, BASE_WAITERS = CHAT_PREVIEW + 1 };
  struct pollfd waiters[BASE_WAITERS + TERMINAL_POLL_FDS + sizeof inputs / sizeof inputs[0]] = {
      {STDIN_FILENO, POLLIN, 0}, {webview_fd, webview_events(), 0},
      {input_watch, POLLIN, 0},
      {screen_awake ? browser_update_fd() : -1, POLLIN, 0},
      {desktop_active ? monitor_fd() : -1, POLLIN, 0},
      {desktop_active ? vault_view_fd() : -1, POLLIN, 0},
      {graphics_event_fd(), POLLIN, 0}, {desktop_active ? files_fd() : -1, POLLIN, 0},
      {process_view_action_fd(), POLLIN, 0}, {process_view_resources_fd(), POLLIN, 0},
      {screenshot_fd(), screenshot_events(), 0}, {video_view_fd(), POLLIN, 0}, {file_picker_fd(), POLLIN, 0},
      {text_editor_fd(), text_editor_events(), 0},
      {app_document_fd(), app_document_events(), 0},
      {media_view_fd(), media_view_events(), 0},
      {desktop_active ? browser_image_fd() : -1, browser_image_events(), 0},
      {git_view_fd(), POLLIN, 0}, {clock_visible ? files_watch_fd() : -1, POLLIN, 0},
      {print_view_fd(), POLLIN, 0}, {monitor_log_export_fd(), POLLIN, 0}};
  for (unsigned i=1;i<CONTENT_LIMIT;++i) {
    app_view_bind(content_window(i));
    size_t index=EXTRA_CONTENT+2*(i-1);
    waiters[index]=(struct pollfd){desktop_active ? webview_descriptor() : -1,webview_events(),0};
    waiters[index+1]=(struct pollfd){app_document_fd(),app_document_events(),0};
  }
  webview_bind(CONTENT_LIMIT);
  waiters[CHAT_WEB_FD]=(struct pollfd){desktop_active ? webview_descriptor() : -1,webview_events(),0};
  app_view_bind(saved_content);
  waiters[SVN]=(struct pollfd){svn_fd(),POLLIN,0};
  desktop_open_waiters(waiters+OPENER);
  vnc_share_waiters(waiters+VNC_SHARE);
  waiters[ANDROID_VIEW]=(struct pollfd){remote_viewer_fd(android),POLLIN,0};
  waiters[VNC_VIEWER]=(struct pollfd){remote_viewer_fd(vnc),POLLIN,0};
  waiters[YOURDESK]=(struct pollfd){remote_viewer_fd(yourdesk),POLLIN,0};
  waiters[YOURDESK_HOST]=yourdesk_host_waiter();
  waiters[CAPTURE_CLIENT]=(struct pollfd){screenshot_client_fd(),0,0};
  waiters[FILE_LAYOUT]=(struct pollfd){files_layout_fd(),POLLIN,0};
  waiters[WORLD_CLOCK]=(struct pollfd){clock_world_fd(),POLLIN,0};
  waiters[BATTERY_ESTIMATE]=(struct pollfd){linux_battery_estimate_fd(),POLLIN,0};
  waiters[HARDWARE_EVENTS]=(struct pollfd){hardware_event_fd(clock_visible && window_content_visible(WIN_HARDWARE),current),POLLIN,0};
  waiters[HARDWARE_QUERY]=(struct pollfd){desktop_active ? hardware_query_fd() : -1,POLLIN,0};
  waiters[CHAT_PREVIEW]=(struct pollfd){desktop_chat_preview_fd(),POLLIN,0};
  waiters[FILE_THUMBNAILS]=(struct pollfd){clock_visible ? files_thumbnail_fd() : -1,POLLIN,0};
  waiters[POWER_PROFILE]=(struct pollfd){power_profile_fd(),POLLIN,0};
  for (int i=0;i<2;++i) waiters[READER_FD+i]=(struct pollfd){desktop_active ? files_reader_fd(i) : -1,POLLIN,0};
  waiters[FILE_BACKGROUND]=(struct pollfd){files_background_fd(),POLLIN,0};
  waiters[WALLPAPER]=(struct pollfd){wallpaper_fd(),POLLIN,0};
  waiters[WALLPAPER_VIDEO]=(struct pollfd){wallpaper_video_fd(),POLLIN,0};
  waiters[AUDIO_DEVICES]=(struct pollfd){audio_devices_fd(),POLLIN,0};
  waiters[AUDIO_HOTPLUG]=(struct pollfd){audio_devices_hotplug_fd(),POLLIN,0};
  waiters[PANEL_MODE]=(struct pollfd){desktop_active && resizable_panel ? fb : -1,POLLPRI,0};
  desktop_folder_prepare(clock_visible && desktop_mode() == HOME_DESKTOP &&
                         window_fullscreen_id() == WIN_NONE && windows_desktop_available(),
                         current,waiters+DESKTOP_FOLDER);
  waiters[THEME] = theme_waiter(current);
  waiters[KMS_FLIP] = (struct pollfd){display_kms_pending_fd(kms),POLLIN,0};
  size_t terminal_count = terminal_waiters(waiters+BASE_WAITERS);
  size_t first_input = BASE_WAITERS+terminal_count;
  for (unsigned i = 0; i < input_count; i++)
    waiters[first_input+i] = (struct pollfd){inputs[i].fd, POLLIN, 0};
  if (desktop_active) poll_display_refresh(current);
  graphics_idle(current);
  /* 熄屏時只等會被處理的事件，保留輸入裝置重新偵測與臨時對話到期的時限。 */
  /* 事件描述符會立即喚醒桌面。只有需要回收子程序或沒有描述符的工作維持短輪詢。
     計時器、按鍵重複及畫面更新仍由下方各自的期限提前喚醒。 */
  unsigned wait_ms = screen_awake ? 80 : 30000;
  if (clock_visible && screen_idle_quiet(current)) wait_ms = 1000;
  bool files_need_poll = !desktop_active && files_background_pending();
  if (wait_ms > 80 && (screenshot_saving() || terminal_reap_pending() || process_view_action_pending() ||
                       process_view_resources_pending() || video_view_reap_pending() || media_view_reap_pending() ||
                       file_picker_reap_pending() || text_editor_pending() || monitor_service_action_pending() ||
                       monitor_health_reap_pending() || svn_reaping() || git_view_reaping() || print_view_reaping() ||
                       android_icon_pending() || remote_viewer_reaping(android) || remote_viewer_reaping(vnc) || remote_viewer_reaping(yourdesk) ||
                       yourdesk_host_reaping() || files_layout_pending() || files_thumbnail_pending() || desktop_chat_preview_pending() || clock_world_pending() ||
                       linux_battery_estimate_pending() || power_profile_pending() || files_need_poll ||
                       wallpaper_reap_pending() || audio_devices_reap_pending())) wait_ms = 80;
  wait_ms = power_idle_wait(wait_ms);
  wait_ms = browser_idle_wait(current,wait_ms);
  for (unsigned i=0;i<CONTENT_LIMIT;++i) {
    app_view_bind(content_window(i));
    wait_ms=webview_idle_wait(current,wait_ms);
  }
  webview_bind(CONTENT_LIMIT);
  wait_ms=webview_idle_wait(current,wait_ms);
  app_view_bind(saved_content);
  wait_ms = media_view_idle_wait(current, wait_ms);
  wait_ms = wallpaper_video_wait(current,wait_ms);
  wait_ms = desktop_open_wait(current,wait_ms);
  wait_ms = display_kms_wait_ms(kms,current,wait_ms);
  wait_ms = desktop_folder_wait(current,wait_ms);
  wait_ms = theme_wait(current,wait_ms);
  wait_ms = clock_timer_wait(wait_ms,clock_visible);
  wait_ms = hardware_event_wait(current,wait_ms);
  wait_ms = key_repeat_wait(current,wait_ms);
  wait_ms = mouse_keys_wait(current,wait_ms);
  wait_ms = slow_input_wait(current,wait_ms);
  unsigned graphics_ms = graphics_event_wait(current, UINT_MAX, desktop_active);
  if (graphics_ms < wait_ms) wait_ms = graphics_ms;
  if (input_watch < 0 && retry_inputs <= current + wait_ms)
    wait_ms = retry_inputs > current ? (unsigned)(retry_inputs - current) : 0;
  unsigned splash_ms = boot_splash_wait(current,UINT_MAX);
  if (splash_ms == UINT_MAX) wait_ms = desktop_animation_wait(current,wait_ms);
  else if (splash_ms < wait_ms) wait_ms = splash_ms;
  int timeout = pos < available ? 0 : (int)wait_ms;
  waiters[WIRE_OUTPUT] = wire_waiter(&outgoing,STDOUT_FILENO);
  int ready = poll(waiters, first_input+input_count, timeout);
  if (ready > 0 && waiters[WIRE_OUTPUT].revents) sync_wire();
  if ((ready > 0 && waiters[WALLPAPER].revents) || wallpaper_reap_pending()) wallpaper_poll();
  uint64_t awakened = now();
  poll_kms(ready > 0 ? waiters[KMS_FLIP].revents : 0,awakened);
  bool input_ready = false;
  for (unsigned i=0; ready > 0 && i<input_count; ++i)
    input_ready |= (waiters[first_input+i].revents & POLLIN) != 0;
  if (input_ready) screen_saver_input(awakened);
  wallpaper_video_poll(ready > 0 ? waiters[WALLPAPER_VIDEO].revents : 0,awakened,input_ready);
  android_icon_poll();
  desktop_folder_poll(ready > 0 ? waiters+DESKTOP_FOLDER : NULL,awakened);
  theme_poll(ready > 0 ? waiters[THEME].revents : 0,awakened);
  short graphics_events = ready > 0 ? waiters[GRAPHICS].revents : 0;
  if ((graphics_events || graphics_ms != UINT_MAX) &&
      graphics_event_poll(awakened, graphics_events, desktop_active)) {
    if (!graphics_device()) close_kms();
    kms_retry_at = 0;
    desktop_invalidate();
  }
  if (ready > 0 && (waiters[PANEL_MODE].revents & POLLPRI))
    apply_pending_panel(awakened);
  /* 只讀核心回報有事件的描述符。中斷時保守重查，並讓排程器處理到期工作。 */
  wire_readable = ready < 0 || waiters[0].revents;
  watch_readable = ready < 0 || waiters[INPUT_WATCH].revents;
  if (ready > 0 && (waiters[DIRECTORY_WATCH].revents & POLLIN)) files_watch_poll();
  if (!desktop_active && (files_need_poll || (ready > 0 && (waiters[FILE_BACKGROUND].revents & POLLIN))))
    files_background_poll();
  for (unsigned i = 0; i < input_count; i++)
    inputs[i].readable = ready < 0 || waiters[first_input+i].revents;
  /* 分頁與螢幕熄滅時仍須讀取 PTY，避免工作程序卡在輸出。 */
  terminal_poll(ready >= 0 ? waiters+BASE_WAITERS : NULL,terminal_count,awakened);
  process_view_poll_action();
  monitor_poll_service_action();
  monitor_poll_log_export();
  monitor_poll_health_reap();
  process_view_poll_resources();
  screenshot_poll(ready > 0 ? waiters[SCREENSHOT].revents : 0);
  if (ready > 0) screenshot_client_poll(waiters[CAPTURE_CLIENT].revents);
  video_view_poll();
  media_view_poll();
  vnc_share_poll(waiters+VNC_SHARE,desktop_active && !screen_guard_active());
  remote_viewer_poll(android,ready>0 ? waiters[ANDROID_VIEW].revents : 0,desktop_active && !screen_guard_active());
  remote_viewer_poll(vnc,ready>0 ? waiters[VNC_VIEWER].revents : 0,desktop_active && !screen_guard_active());
  remote_viewer_poll(yourdesk,ready>0 ? waiters[YOURDESK].revents : 0,desktop_active && !screen_guard_active());
  yourdesk_host_poll(ready>0 ? waiters[YOURDESK_HOST].revents : 0,desktop_active && !screen_guard_active());
  if (ready >= 0)
    desktop_open_poll(waiters+OPENER,awakened,desktop_active && !screen_guard_active());
  file_picker_poll();
  files_layout_poll();
  clock_world_poll(ready > 0 ? waiters[WORLD_CLOCK].revents : 0);
  hardware_event_poll(awakened,ready > 0 ? waiters[HARDWARE_EVENTS].revents : 0);
  if (linux_battery_estimate_poll(awakened,clock_visible && window_content_visible(WIN_POWER),
                                  ready > 0 ? waiters[BATTERY_ESTIMATE].revents : 0))
    desktop_invalidate();
  power_profile_poll(awakened,ready > 0 ? waiters[POWER_PROFILE].revents : 0);
  audio_devices_poll(awakened,ready > 0 ? waiters[AUDIO_DEVICES].revents : 0,
                    ready > 0 ? waiters[AUDIO_HOTPLUG].revents : 0);
  text_editor_poll();
  svn_poll();
  git_view_poll();
  print_view_poll();
}
static unsigned axis(int v, struct input_absinfo a, unsigned size) {
  if (v <= a.minimum)
    return 0;
  if (v >= a.maximum)
    return size - 1;
  return (unsigned)(((int64_t)v - a.minimum) * (size - 1) /
                    (a.maximum - a.minimum));
}
static bool touchpad_button_held(void) {
  for (unsigned i=0; i<input_count; ++i)
    if (inputs[i].touchpad && inputs[i].touchpad->primary) return true;
  return false;
}
static void touch(unsigned i) {
  unsigned x = axis(inputs[i].x, inputs[i].ax, var.xres),
           y = axis(inputs[i].y, inputs[i].ay, var.yres);
  int sx, sy;
  switch (angle) {
  case 90:
    sx = y;
    sy = var.xres - 1 - x;
    break;
  case 180:
    sx = var.xres - 1 - x;
    sy = var.yres - 1 - y;
    break;
  case 270:
    sx = var.yres - 1 - y;
    sy = x;
    break;
  default:
    sx = x;
    sy = y;
  }
  linux_pointer((int)((uint64_t)sx * screen.width / panel_w),
                (int)((uint64_t)sy * screen.height / panel_h),
                inputs[i].down || touchpad_button_held() || mouse_keys_dragging(),
                inputs[i].show_cursor);
}
bool linux_physical_key_held(unsigned key) {
  if (!desktop_scan_supported(key)) return false;
  for (unsigned i=0; i<input_count; ++i)
    if (inputs[i].keys[key] == INPUT_KEY_FORWARDED) return true;
  return false;
}

static bool forwarded_keyboard(enum WinId focus) {
  return focus == WIN_BROWSER || focus == WIN_ANDROID || focus == WIN_VNC_VIEWER || focus == WIN_YOURDESK;
}

static bool native_repeat_allowed(unsigned key,enum WinId focus) {
  if (!screen_awake || screen_guard_active() || power_waiting() || shell_menu_active() ||
      linux_context_menu_active() || windows_switcher_active() || windows_adjusting() ||
      (focus == WIN_INPUT && !linux_keyboard_editor()) ||
      forwarded_keyboard(focus)) return false;
  static const unsigned modifiers[] = {KEY_LEFTCTRL,KEY_RIGHTCTRL,KEY_LEFTALT,KEY_RIGHTALT,
                                       KEY_LEFTMETA,KEY_RIGHTMETA};
  for (size_t i = 0; i < sizeof modifiers / sizeof modifiers[0]; ++i) {
    if (linux_physical_key_held(modifiers[i]) || screen_share_key_held(modifiers[i])) return false;
  }
  if (key >= KEY_HOME && key <= KEY_PAGEDOWN) return true;
  if (!window_is_content(focus) && !linux_keyboard_text_focused()) return false;
  return (key >= KEY_1 && key <= KEY_BACKSPACE) || (key >= KEY_Q && key <= KEY_RIGHTBRACE) ||
         (key >= KEY_A && key <= KEY_GRAVE) || (key >= KEY_BACKSLASH && key <= KEY_SLASH) ||
         (key >= KEY_KP7 && key <= KEY_KPDOT) || key == KEY_KPASTERISK || key == KEY_KPSLASH ||
         key == KEY_102ND || key == KEY_SPACE || key == KEY_DELETE;
}

static unsigned sticky_bit(unsigned code) {
  for (unsigned i = 0; i < sizeof sticky_codes/sizeof sticky_codes[0]; ++i)
    if (sticky_codes[i] == code) return 1u<<i;
  return 0;
}

static bool key_pair(unsigned left,unsigned right) {
  return linux_physical_key_held(left) || linux_physical_key_held(right) ||
         screen_share_key_held(left) || screen_share_key_held(right) ||
         (sticky.emitting && (sticky.emitting & (sticky_bit(left)|sticky_bit(right))));
}

static bool pointer_key(struct DesktopInput *input,unsigned code) {
  if (!mouse_keys_enabled() && code != KEY_F6) return false;
  if (screen_guard_active() || power_waiting()) return false;
  bool ctrl = key_pair(KEY_LEFTCTRL,KEY_RIGHTCTRL), super = key_pair(KEY_LEFTMETA,KEY_RIGHTMETA);
  if (key_pair(KEY_LEFTSHIFT,KEY_RIGHTSHIFT) || key_pair(KEY_LEFTALT,KEY_RIGHTALT)) return false;
  if (ctrl && super && code == KEY_F6) mouse_keys_toggle();
  else if (ctrl || super || !mouse_keys_press(input->fd,code,now())) return false;
  screen_idle_activity(now());
  desktop_cancel_input_shift();
  key_repeat_cancel();
  return true;
}

static void note_touchpad_typing(unsigned code) {
  if (!(touchpad_preferences() & TOUCHPAD_TYPING_GUARD)) return;
  if (text_key(code,false) < 32 && code != KEY_BACKSPACE && code != KEY_DELETE &&
      code != KEY_ENTER && code != KEY_KPENTER) return;
  if (key_pair(KEY_LEFTCTRL,KEY_RIGHTCTRL) || key_pair(KEY_LEFTALT,KEY_RIGHTALT) ||
      key_pair(KEY_LEFTMETA,KEY_RIGHTMETA)) return;
  touchpad_typing_until = now()+350;
}

static void forward_input_key(struct DesktopInput *input,unsigned code,bool down) {
  input->keys[code] = down ? INPUT_KEY_FORWARDED : INPUT_KEY_UP;
  if (!down) key_repeat_release(input->fd,code);
  if (screen_share_key_held(code) || (!down && linux_physical_key_held(code))) return;
  if (down) note_touchpad_typing(code);
  if (!down || key_repeat_uses_device()) {
    on_key(code,down);
    return;
  }
  enum WinId focus = window_focus();
  bool eligible = native_repeat_allowed(code,focus);
  key_repeat_cancel();
  on_key(code,true);
  if (eligible && focus == window_focus()) key_repeat_arm(input->fd,code,focus,now());
}

static void sticky_watch_context(void) {
  if (!sticky_keys_enabled()) return;
  enum WinId focus = window_focus();
  bool guarded = screen_guard_active();
  if (focus != sticky.focus || guarded != sticky.guarded || power_waiting() || !screen_awake)
    linux_reset_sticky_keys();
  sticky.focus = focus;
  sticky.guarded = guarded;
}

static void sticky_promote_modifiers(void) {
  if (!sticky_keys_enabled()) return;
  for (unsigned index = 0; index < sizeof sticky_codes/sizeof sticky_codes[0]; ++index) {
    const unsigned code = sticky_codes[index];
    for (unsigned i = 0; i < input_count; ++i) {
      if (inputs[i].keys[code] != INPUT_KEY_MODIFIER) continue;
      if (linux_physical_key_held(code)) inputs[i].keys[code] = INPUT_KEY_FORWARDED;
      else forward_input_key(&inputs[i],code,true);
    }
  }
}

static void sticky_modifier_released(unsigned code) {
  for (unsigned i = 0; i < input_count; ++i)
    if (inputs[i].keys[code] == INPUT_KEY_MODIFIER || inputs[i].keys[code] == INPUT_KEY_FORWARDED) return;
  unsigned bit = sticky_bit(code), pair = bit & 0x55u ? bit<<1 : bit>>1;
  if (sticky.locked & bit) sticky.locked &= ~bit;
  else if (sticky.waiting & bit) {
    sticky.waiting &= ~bit;
    sticky.locked |= bit;
  } else {
    sticky.locked &= ~pair;
    sticky.waiting = (sticky.waiting & ~pair)|bit;
  }
  sticky_status_changed();
}

/* 暫留修飾鍵只在派送這個按鍵期間生效，依序送出成對的按下與放開。 */
static void sticky_send(struct DesktopInput *input,unsigned code,unsigned mask,bool initial) {
  enum WinId owner = window_focus();
  bool guarded = screen_guard_active();
  unsigned emit = mask;
  if (!(mask & ~3u)) note_touchpad_typing(code);
  for (unsigned i = 0; i < sizeof sticky_codes/sizeof sticky_codes[0]; i += 2) {
    if (key_pair(sticky_codes[i],sticky_codes[i+1])) emit &= ~(3u<<i);
  }
  sticky.emitting = emit;
  for (unsigned i = 0; i < sizeof sticky_codes/sizeof sticky_codes[0]; ++i)
    if (emit & (1u<<i)) on_key(sticky_codes[i],true);
  if (initial && pointer_key(input,code)) input->keys[code] = INPUT_KEY_MOUSE;
  else if (!screen_share_key_held(code)) {
    on_key(code,true);
    on_key(code,false);
  }
  desktop_cancel_input_shift();
  struct RemoteViewer *remote = guarded ? NULL : remote_viewer(owner);
  for (unsigned i = sizeof sticky_codes/sizeof sticky_codes[0]; i > 0; --i) {
    if (!(emit & (1u<<(i-1)))) continue;
    unsigned modifier = sticky_codes[i-1];
    on_key(modifier,false);
    /* 系統快捷鍵可能先換焦點或攔截放開，仍要結束原視窗的修飾鍵。 */
    if (!guarded && owner == WIN_BROWSER) browser_release_sticky_modifier(modifier);
    else if (remote) remote_viewer_key(remote,modifier,false,false,false);
  }
  if (!guarded && window_is_content(owner) && (emit & 3u)) { app_view_bind(owner); app_view_clear_shift(); }
  sticky.emitting = 0;
  sticky_watch_context();
}

static void accept_input_key(struct DesktopInput *input,unsigned code) {
  if (sticky_keys_enabled()) {
    sticky_watch_context();
    const unsigned bit = sticky_bit(code);
    if (bit && (!(bit & 3u) || sticky_keys_shift())) {
      input->keys[code] = INPUT_KEY_MODIFIER;
      screen_idle_activity(now());
      return;
    }
    sticky_promote_modifiers();
    unsigned mask = sticky.waiting|sticky.locked;
    if (!bit && mask) {
      if (code == KEY_ESC && !screen_guard_active()) {
        linux_reset_sticky_keys();
        input->keys[code] = INPUT_KEY_REJECTED;
        return;
      }
      if (sticky.waiting) sticky_status_changed();
      sticky.waiting = 0;
      input->keys[code] = INPUT_KEY_CHORD;
      input->chord[code] = (uint8_t)mask;
      enum WinId focus = window_focus();
      bool repeat = !(mask & ~3u) && native_repeat_allowed(code,focus);
      key_repeat_cancel();
      sticky_send(input,code,mask,true);
      if (repeat && input->keys[code] == INPUT_KEY_CHORD && input->chord[code] && focus == window_focus())
        key_repeat_arm(input->fd,code,focus,now());
      return;
    }
  }
  if (pointer_key(input,code)) input->keys[code] = INPUT_KEY_MOUSE;
  else forward_input_key(input,code,true);
}

static void slow_input_remove(unsigned index) {
  --slow_press_count;
  memmove(slow_presses+index,slow_presses+index+1,(slow_press_count-index)*sizeof slow_presses[0]);
}

static void slow_input_forget(int fd,int code) {
  for (unsigned i = 0; i < slow_press_count;) {
    if (slow_presses[i].fd == fd && (code < 0 || slow_presses[i].code == (unsigned)code))
      slow_input_remove(i);
    else ++i;
  }
}

static void slow_input_tick(uint64_t current) {
  while (slow_press_count) {
    if (!screen_awake || power_waiting() || slow_press_focus != window_focus()) {
      linux_cancel_slow_keys();
      return;
    }
    if (slow_presses[0].at > current) return;
    struct SlowPress press = slow_presses[0];
    slow_input_remove(0);
    for (unsigned i = 0; i < input_count; ++i) {
      if (inputs[i].fd == press.fd && inputs[i].keys[press.code] == INPUT_KEY_WAITING) {
        accept_input_key(&inputs[i],press.code);
        break;
      }
    }
  }
}

static void input_key(struct DesktopInput *input,unsigned code,int value,uint64_t event_at) {
  sticky_watch_context();
  uint8_t previous = input->keys[code];
  if (previous == INPUT_KEY_REJECTED) {
    if (!value) input->keys[code] = INPUT_KEY_UP;
    return;
  }
  unsigned bounce_delay = keyboard_filter_delay(KEY_FILTER_BOUNCE);
  if (bounce_delay && !event_at) event_at = now();
  if (previous == INPUT_KEY_MODIFIER || previous == INPUT_KEY_CHORD) {
    if (!value) {
      input->keys[code] = INPUT_KEY_UP;
      if (bounce_delay) input->last_release[code] = event_at;
      if (previous == INPUT_KEY_MODIFIER) sticky_modifier_released(code);
      else { input->chord[code] = 0; key_repeat_release(input->fd,code); }
    } else if (previous == INPUT_KEY_CHORD && value == 2 && !screen_guard_active() &&
               (key_repeat_uses_device() || forwarded_keyboard(window_focus())) &&
               input->chord[code] && !(input->chord[code] & ~3u)) {
      sticky_promote_modifiers();
      sticky_send(input,code,input->chord[code],false);
    }
    return;
  }
  if (previous == INPUT_KEY_MOUSE || previous == INPUT_KEY_WAITING) {
    if (!value) {
      input->keys[code] = INPUT_KEY_UP;
      if (previous == INPUT_KEY_MOUSE) {
        if (bounce_delay) input->last_release[code] = event_at;
        mouse_keys_release(input->fd,code);
      }
      else slow_input_forget(input->fd,(int)code);
    }
    return;
  }
  if (value == 2) {
    if (previous == INPUT_KEY_FORWARDED && !screen_guard_active() &&
        (key_repeat_uses_device() || forwarded_keyboard(window_focus()))) {
      sticky_promote_modifiers();
      note_touchpad_typing(code);
      on_key(code,true);
    }
    return;
  }
  if (!value) {
    if (previous == INPUT_KEY_FORWARDED) {
      if (bounce_delay) input->last_release[code] = event_at;
      forward_input_key(input,code,false);
    }
    return;
  }
  if (value != 1 || previous != INPUT_KEY_UP) return;
  uint64_t last = input->last_release[code];
  if (bounce_delay && last && event_at-last < bounce_delay) {
    input->keys[code] = INPUT_KEY_REJECTED;
    screen_idle_activity(now());
    return;
  }
  unsigned delay = keyboard_filter_delay(KEY_FILTER_SLOW);
  if (!delay) {
    accept_input_key(input,code);
    return;
  }
  uint64_t current = now();
  screen_idle_activity(current);
  enum WinId active = window_focus();
  if (active != slow_press_focus) linux_cancel_slow_keys();
  slow_press_focus = active;
  input->keys[code] = INPUT_KEY_WAITING;
  /* 整批按鍵的接受延遲相同，依按下順序等待。 */
  if (slow_press_count < sizeof slow_presses/sizeof slow_presses[0])
    slow_presses[slow_press_count++] = (struct SlowPress){current+delay,input->fd,code};
}

static bool another_pointer_pressed(const struct DesktopInput *device) {
  if (mouse_keys_dragging()) return true;
  for (unsigned i=0; i<input_count; ++i)
    if (&inputs[i] != device && (inputs[i].touchpad ? inputs[i].touchpad->primary : inputs[i].down))
      return true;
  return false;
}

static void release_touchpad(struct DesktopInput *device) {
  if (device->touchpad->primary && screen_awake && !another_pointer_pressed(device))
    desktop_release_pointer();
  device->touchpad->primary = false;
}

static void dispatch_touchpad(struct DesktopInput *device,const struct input_event *event,uint64_t at) {
  struct TouchpadReport report;
  unsigned preferences = touchpad_preferences();
  bool typing = (preferences & TOUCHPAD_TYPING_GUARD) && at < touchpad_typing_until;
  if (!touchpad_event(device->touchpad,event->type,event->code,event->value,at,preferences,typing,&report)) return;
  if (report.touching) screen_idle_activity(now());
  if (!report.dx && !report.dy && !report.wheel && !report.button_changed && !report.tap && !report.context &&
      report.swipe == TOUCHPAD_SWIPE_NONE)
    return;
  if (report.tap || report.context || (report.button_changed && report.down)) {
    sticky_promote_modifiers();
    key_repeat_cancel();
    mouse_keys_cancel();
    linux_cancel_slow_keys();
  }
  bool other_pressed = another_pointer_pressed(device);
  if (report.swipe != TOUCHPAD_SWIPE_NONE && !other_pressed && !report.down && !mouse_keys_dragging() &&
      linux_workspace_swipe(report.swipe)) {
    key_repeat_cancel();
    linux_cancel_slow_keys();
  }
  if (report.dx || report.dy || report.button_changed) {
    int dx, dy;
    mouse_scale_motion(&device->motion,report.dx,report.dy,screen.width,screen.height,&dx,&dy);
    linux_relative_pointer(dx,dy,report.down || other_pressed);
  }
  if (report.tap && !other_pressed) {
    linux_relative_pointer(0,0,true);
    linux_relative_pointer(0,0,false);
  }
  if (report.context && !other_pressed) linux_pointer_context();
  if (report.wheel) {
    sticky_promote_modifiers();
    linux_pointer_wheel(mouse_wheel_direction(report.wheel)*LINUX_WHEEL_LINES);
  }
}

static void reset_pointer_report(struct DesktopInput *device, bool refresh) {
  device->down = device->updated = device->valid_x = device->valid_y = false;
  device->dx = device->dy = device->wheel = 0;
  device->wheel_fraction = device->wheel_high = 0;
  device->has_high_wheel = false;
  device->context_pending = device->middle_pending = false;
  if (refresh && device->absolute && device->show_cursor && !device->multitouch) {
    struct input_absinfo x, y;
    if (!ioctl(device->fd, EVIOCGABS(ABS_X), &x) && !ioctl(device->fd, EVIOCGABS(ABS_Y), &y)) {
      device->x = x.value;
      device->y = y.value;
      device->valid_x = device->valid_y = true;
    }
  }
}

/* 每格 120 單位。同一份報告若也有舊式刻度，只採用精細值，保留每個裝置自己的餘數。 */
static int take_wheel(struct DesktopInput *device) {
  int steps = device->wheel;
  if (device->has_high_wheel) {
    int64_t units = device->wheel_high + device->wheel_fraction;
    device->wheel_fraction = (int)(units % 120);
    int64_t ticks = units / 120;
    steps = ticks > LINUX_WHEEL_STEPS_MAX ? LINUX_WHEEL_STEPS_MAX :
            ticks < -LINUX_WHEEL_STEPS_MAX ? -LINUX_WHEEL_STEPS_MAX : (int)ticks;
  } else if (steps) {
    device->wheel_fraction = 0;
  }
  device->wheel = device->wheel_high = 0;
  device->has_high_wheel = false;
  return steps;
}

enum { INPUT_BATCH_LIMIT = 4 };
static void poll_inputs(void) {
  update_inputs();
  sticky_watch_context();
  struct input_event batch[32];
  for (unsigned i = 0; i < input_count; i++) {
    if (!inputs[i].readable) continue;
    inputs[i].readable = false;
    /* 高頻滑鼠不可佔住整輪。保留跨批報告，下一輪 poll 仍能看見尚未讀完的事件。 */
    uint64_t until = now() + 2;
    ssize_t bytes = 0;
    for (unsigned round = 0; round < INPUT_BATCH_LIMIT && (!round || now() < until) &&
         (bytes = read(inputs[i].fd, batch, sizeof batch)) > 0; ++round)
      for (unsigned j = 0; j < (size_t)bytes / sizeof *batch; j++) {
        struct input_event e = batch[j];
        struct DesktopInput *device = &inputs[i];
        if (device->touchpad && e.type == EV_SYN && e.code == SYN_DROPPED) {
          release_touchpad(device);
          device->touchpad_lost = true;
          continue;
        }
        if (device->touchpad_lost) continue;
        if (e.type == EV_SYN && e.code == SYN_DROPPED) {
          /* 佇列溢位後，未完成的位移、滾輪或按鍵不可套用到下一次指標位置。 */
          device->discard_report = true;
          key_repeat_detach(inputs[i].fd);
          mouse_keys_detach(inputs[i].fd);
          slow_input_forget(inputs[i].fd,-1);
          if (sticky_keys_enabled()) linux_reset_sticky_keys();
          memset(inputs[i].last_release,0,sizeof inputs[i].last_release);
          for (unsigned code = 0; code < sizeof inputs[i].keys; ++code)
            if (inputs[i].keys[code] == INPUT_KEY_REJECTED) inputs[i].keys[code] = INPUT_KEY_UP;
        }
        if (inputs[i].discard_report) {
          if (e.type == EV_SYN && e.code == SYN_REPORT) {
            if (device->touchpad) device->touchpad_lost = true;
            else reset_pointer_report(device,screen_awake);
            inputs[i].discard_report = false;
          }
          continue;
        }
        if(e.type==EV_KEY){
          if(e.code==KEY_POWER || e.code==KEY_SLEEP || e.code==KEY_WAKEUP){
            if(e.code==KEY_POWER){
              if(e.value==1 && !power_held)linux_set_screen(!screen_awake);
              if(e.value!=2)power_held=e.value!=0;
            }else if(e.value==1)linux_set_screen(e.code==KEY_WAKEUP);
            continue;
          }
          if(e.code==KEY_VOLUMEUP||e.code==KEY_VOLUMEDOWN||e.code==KEY_MUTE){
            if(e.value==1 || (e.value==2 && e.code!=KEY_MUTE)){
              if (screen_awake) screen_idle_activity(now());
              if(e.code==KEY_MUTE)linux_volume_mute();
              else linux_volume_step(e.code==KEY_VOLUMEUP?1:-1);
              linux_volume_feedback();
            }
            continue;
          }
        }
        if(screen_saver_active() && ((e.type==EV_KEY && e.value==1) ||
           (e.type==EV_REL && e.value) || (e.type==EV_ABS &&
           ((e.code==ABS_MT_TRACKING_ID && e.value>=0) ||
            (device->show_cursor && (e.code==ABS_X || e.code==ABS_Y)))))){
          screen_idle_activity(now());
          device->discard_report=true;
          continue;
        }
        if(!screen_awake){
          /* 自動熄屏可由滑鼠移動或觸控喚醒。喚醒事件不送進原先的視窗。 */
          bool auto_wake = screen_idle_was_automatic() &&
            ((e.type == EV_REL && e.value && (e.code == REL_X || e.code == REL_Y || e.code == REL_WHEEL || e.code == REL_WHEEL_HI_RES)) ||
             (e.type == EV_ABS && ((e.code == ABS_MT_TRACKING_ID && e.value >= 0) ||
              (inputs[i].show_cursor && (e.code == ABS_X || e.code == ABS_Y)))));
          if (((e.type == EV_KEY && e.value == 1) || auto_wake) && linux_set_screen(true))
            inputs[i].discard_report = true;
          continue;
        }
        if (device->touchpad && (e.type == EV_ABS || e.type == EV_SYN ||
                                (e.type == EV_KEY && e.code >= BTN_MISC))) {
          uint64_t at = device->monotonic_clock
              ? (uint64_t)e.input_event_sec*1000+(uint64_t)e.input_event_usec/1000 : now();
          dispatch_touchpad(device,&e,at);
        } else if (e.type == EV_ABS) {
          if (e.code == ABS_MT_SLOT)
            inputs[i].slot = e.value;
          if (inputs[i].slot)
            continue;
          if (e.code == (inputs[i].multitouch ? ABS_MT_POSITION_X : ABS_X)) {
            inputs[i].x = e.value;
            inputs[i].valid_x = true;
          }
          if (e.code == (inputs[i].multitouch ? ABS_MT_POSITION_Y : ABS_Y)) {
            inputs[i].y = e.value;
            inputs[i].valid_y = true;
          }
          if (e.code == ABS_MT_TRACKING_ID) {
            if (e.value >= 0) { sticky_promote_modifiers(); mouse_keys_cancel(); linux_cancel_slow_keys(); }
            inputs[i].down = e.value >= 0;
          }
          inputs[i].updated = true;
        } else if (e.type == EV_KEY) {
          if (e.code == BTN_TOUCH || e.code == BTN_LEFT) {
            if (e.value == 1) { sticky_promote_modifiers(); key_repeat_cancel(); mouse_keys_cancel(); linux_cancel_slow_keys(); }
            inputs[i].down = e.value != 0;
            inputs[i].updated = true;
          } else if ((e.code == BTN_RIGHT || e.code == BTN_MIDDLE) && e.value == 1) {
            sticky_promote_modifiers();
            key_repeat_cancel();
            mouse_keys_cancel();
            linux_cancel_slow_keys();
            if (e.code == BTN_RIGHT) inputs[i].context_pending = true;
            else inputs[i].middle_pending = true;
            inputs[i].updated = true;
          } else if (desktop_scan_supported(e.code)) {
            /* 同一批 evdev 資料內的按鍵間隔仍以核心事件時間為準。 */
            uint64_t event_at = inputs[i].monotonic_clock
                ? (uint64_t)e.input_event_sec * 1000 + (uint64_t)e.input_event_usec / 1000 : 0;
            input_key(&inputs[i],e.code,e.value,event_at);
          }
        } else if (e.type == EV_REL) {
          if (e.code == REL_X)
            inputs[i].dx += e.value;
          if (e.code == REL_Y)
            inputs[i].dy += e.value;
          if (e.code == REL_WHEEL_HI_RES) {
            device->wheel_high += e.value;
            device->has_high_wheel = true;
          }
          if (e.code == REL_WHEEL) {
            int64_t wheel = (int64_t)inputs[i].wheel+e.value;
            inputs[i].wheel = wheel > LINUX_WHEEL_STEPS_MAX ? LINUX_WHEEL_STEPS_MAX
                : wheel < -LINUX_WHEEL_STEPS_MAX ? -LINUX_WHEEL_STEPS_MAX : (int)wheel;
          }
          inputs[i].updated = true;
        } else if (e.type == EV_SYN && e.code == SYN_REPORT &&
                   inputs[i].updated) {
          if (inputs[i].absolute) {
            if (!device->valid_x || !device->valid_y) {
              /* 座標未齊全時不可在共用游標的舊位置點擊或捲動。 */
              device->context_pending = device->middle_pending = device->updated = false;
              take_wheel(device);
              device->wheel_fraction = 0;
              continue;
            }
            touch(i);
          } else {
            int dx, dy;
            mouse_scale_motion(&inputs[i].motion,inputs[i].dx,inputs[i].dy,screen.width,screen.height,&dx,&dy);
            if (!dx && !dy && (inputs[i].dx || inputs[i].dy)) screen_idle_activity(now());
            linux_relative_pointer(dx,dy,inputs[i].down || touchpad_button_held() || mouse_keys_dragging());
          }
          if (inputs[i].middle_pending) {
            linux_pointer_middle();
            inputs[i].middle_pending = false;
          }
          if (inputs[i].context_pending) {
            linux_pointer_context();
            inputs[i].context_pending = false;
          }
          /* 同一份報告內的捲動使用更新後的絕對或相對指標位置。 */
          int steps = take_wheel(device);
          if (steps) {
            sticky_promote_modifiers();
            linux_pointer_wheel(mouse_wheel_direction(steps)*LINUX_WHEEL_LINES);
          }
          inputs[i].dx = inputs[i].dy = 0;
          inputs[i].updated = false;
        }
      }
    if (bytes < 0 && errno == EAGAIN && inputs[i].touchpad_lost) {
      /* 核心快照可能已包含多筆報告，排空佇列後才讀取一次。 */
      touchpad_resync(inputs[i].touchpad,inputs[i].fd);
      inputs[i].touchpad_lost = false;
    } else if (bytes < 0 && (errno == ENODEV || errno == EIO)) {
      if (inputs[i].touchpad) release_touchpad(&inputs[i]);
      slow_input_forget(inputs[i].fd,-1);
      if (sticky_keys_enabled()) linux_reset_sticky_keys();
    }
  }
  slow_input_tick(now());
  mouse_keys_tick(now(),screen_awake && !screen_guard_active() && !power_waiting());
  if (key_repeat_pending()) {
    enum WinId focus = window_focus();
    unsigned code = key_repeat_due(now(),focus);
    if (code && native_repeat_allowed(code,focus)) {
      unsigned i = 0;
      while (i < input_count && inputs[i].fd != key_repeat_owner()) ++i;
      if (i == input_count) key_repeat_cancel();
      else if (inputs[i].keys[code] == INPUT_KEY_CHORD && inputs[i].chord[code])
        sticky_send(&inputs[i],code,inputs[i].chord[code],false);
      else if (inputs[i].keys[code] == INPUT_KEY_FORWARDED) {
        note_touchpad_typing(code);
        on_key(code,true);
      }
      else key_repeat_cancel();
    } else if (code) key_repeat_cancel();
  }
}
static bool input_bit(const unsigned long *bits, unsigned code) {
  unsigned width = sizeof(*bits) * 8;
  return (bits[code / width] & (1ul << (code % width))) != 0;
}
static void enumerate_inputs(void) {
  /* 即使新裝置沿用剛拔除的 event 編號，也要重新開啟它。 */
  for (unsigned i = 0; i < input_count;) {
    struct stat st;
    if (!stat(inputs[i].path, &st) && inputs[i].inode == st.st_ino && inputs[i].device == st.st_rdev) {
      ++i;
      continue;
    }
    desktop_cancel_input_shift();
    if (sticky_keys_enabled()) linux_reset_sticky_keys();
    mouse_keys_detach(inputs[i].fd);
    if (inputs[i].keys[KEY_LEFT_ALT] || inputs[i].keys[KEY_RIGHT_ALT]) windows_switcher_cancel();
    for (unsigned key = 0; key < DESKTOP_SCAN_COUNT; ++key) {
      if (inputs[i].keys[key] != INPUT_KEY_FORWARDED) continue;
      bool held = false;
      for (unsigned j = 0; j < input_count; ++j)
        if (i != j && inputs[j].keys[key] == INPUT_KEY_FORWARDED) held = true;
      if (!held && !screen_share_key_held(key)) on_key(key, false);
    }
    if (inputs[i].down && !touchpad_button_held()) desktop_release_pointer();
    if (inputs[i].power_key) power_held = false;
    key_repeat_detach(inputs[i].fd);
    slow_input_forget(inputs[i].fd,-1);
    if (inputs[i].touchpad) {
      release_touchpad(&inputs[i]);
      free(inputs[i].touchpad);
    }
    close(inputs[i].fd);
    inputs[i] = inputs[--input_count];
  }
  DIR *dir = opendir("/dev/input");
  struct dirent *entry;
  while (dir && input_count < sizeof inputs / sizeof inputs[0] && (entry = readdir(dir))) {
    char path[64], name[96] = {0};
    if (strncmp(entry->d_name, "event", 5) || !entry->d_name[5] ||
        strspn(entry->d_name + 5, "0123456789") != strlen(entry->d_name + 5)) continue;
    if (snprintf(path, sizeof path, "/dev/input/%s", entry->d_name) >= (int)sizeof path) continue;
    bool known = false;
    for (unsigned i = 0; i < input_count; ++i)
      if (!strcmp(inputs[i].path, path)) known = true;
    if (known) continue;
    int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0)
      continue;
    struct stat st;
    int version;
    if (fstat(fd, &st) || ioctl(fd, EVIOCGVERSION, &version) < 0) { close(fd); continue; }
    unsigned long keys[(KEY_MAX+8*sizeof(long))/(8*sizeof(long))]={0};
    unsigned i = input_count++;
    inputs[i] = (struct DesktopInput){.fd=fd,.device=st.st_rdev,.inode=st.st_ino,.readable=true};
    int event_clock = CLOCK_MONOTONIC;
    inputs[i].monotonic_clock = ioctl(fd, EVIOCSCLOCKID, &event_clock) == 0;
    strcpy(inputs[i].path, path);
    ioctl(fd, EVIOCGBIT(EV_KEY,sizeof keys), keys);
    inputs[i].power_key = input_bit(keys, KEY_POWER);
    unsigned long axes[(ABS_MAX+8*sizeof(long))/(8*sizeof(long))]={0};
    ioctl(fd, EVIOCGBIT(EV_ABS,sizeof axes), axes);
    bool mt = input_bit(axes, ABS_MT_POSITION_X) && input_bit(axes, ABS_MT_POSITION_Y);
    unsigned long props[(INPUT_PROP_MAX+8*sizeof(long))/(8*sizeof(long))]={0};
    ioctl(fd,EVIOCGPROP(sizeof props),props);
    bool clickpad = input_bit(props,INPUT_PROP_BUTTONPAD);
    bool pad = touchpad_is_indirect(input_bit(props,INPUT_PROP_DIRECT),input_bit(props,INPUT_PROP_POINTER),
                                   clickpad,input_bit(keys,BTN_TOOL_FINGER),input_bit(keys,BTN_TOUCH),
                                   input_bit(keys,BTN_LEFT) || input_bit(keys,BTN_RIGHT),
                                   input_bit(keys,BTN_TOOL_PEN) || input_bit(keys,BTN_STYLUS));
    unsigned slots = 0;
    struct input_absinfo slot_axis;
    if (pad && mt && input_bit(axes,ABS_MT_TRACKING_ID) &&
        ioctl(fd,EVIOCGABS(ABS_MT_SLOT),&slot_axis) == 0 && slot_axis.minimum == 0 &&
        slot_axis.maximum >= 0 && slot_axis.maximum < TOUCHPAD_MAX_SLOTS)
      slots = (unsigned)slot_axis.maximum+1;
    if (pad) mt = slots != 0;
    inputs[i].multitouch = mt;
    unsigned ax = mt ? ABS_MT_POSITION_X : ABS_X, ay = mt ? ABS_MT_POSITION_Y : ABS_Y;
    inputs[i].absolute = input_bit(axes, ax) && input_bit(axes, ay) &&
        ioctl(fd, EVIOCGABS(ax), &inputs[i].ax) == 0 && ioctl(fd, EVIOCGABS(ay), &inputs[i].ay) == 0;
    if (inputs[i].absolute && inputs[i].ax.maximum > inputs[i].ax.minimum &&
        inputs[i].ay.maximum > inputs[i].ay.minimum) {
      if (pad) {
        struct Touchpad *touchpad = calloc(1,sizeof *touchpad);
        if (touchpad) {
          touchpad_init(touchpad,inputs[i].ax,inputs[i].ay,slots,clickpad);
          inputs[i].touchpad = touchpad;
          touchpad_resync(touchpad,fd);
          ioctl(fd,EVIOCGNAME(sizeof name),name);
          fprintf(stderr,"觸控板 %s（%u 個多點槽）\n",name,slots);
        }
        inputs[i].absolute = false;
        continue;
      }
      inputs[i].show_cursor = !mt && input_bit(keys, BTN_LEFT) && !input_bit(keys, BTN_TOUCH);
      if (!mt) {
        inputs[i].x = inputs[i].ax.value;
        inputs[i].y = inputs[i].ay.value;
        inputs[i].valid_x = inputs[i].valid_y = true;
      }
      ioctl(fd, EVIOCGNAME(sizeof name), name);
      fprintf(stderr, "指標 %s %d..%d × %d..%d\n", name, inputs[i].ax.minimum,
              inputs[i].ax.maximum, inputs[i].ay.minimum, inputs[i].ay.maximum);
    } else
      inputs[i].absolute = false;
  }
  if (dir) closedir(dir);
  has_power_key = false;
  unsigned touchpads = 0, swipe_touchpads = 0;
  for (unsigned i = 0; i < input_count; ++i) {
    if (inputs[i].power_key) has_power_key = true;
    if (inputs[i].touchpad) {
      ++touchpads;
      if (inputs[i].touchpad->slots >= TOUCHPAD_SWIPE_MIN_FINGERS) ++swipe_touchpads;
    }
  }
  touchpad_settings_devices(touchpads,swipe_touchpads);
}
static void update_inputs(void) {
  if (input_watch < 0) {
    uint64_t current = now();
    if (current < retry_inputs) return;
    retry_inputs = current + 2000;
    input_watch = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (input_watch >= 0 && inotify_add_watch(input_watch, "/dev/input", IN_CREATE | IN_DELETE |
        IN_MOVED_FROM | IN_MOVED_TO | IN_ATTRIB | IN_DELETE_SELF | IN_MOVE_SELF) < 0) {
      close(input_watch);
      input_watch = -1;
    }
    enumerate_inputs();
    return;
  }
  if (!watch_readable) return;
  watch_readable = false;
  _Alignas(struct inotify_event) char events[4096];
  bool changed = false, lost = false;
  ssize_t len;
  while ((len = read(input_watch, events, sizeof events)) > 0) {
    changed = true;
    for (size_t pos = 0; pos < (size_t)len;) {
      const struct inotify_event *event = (const void *)(events + pos);
      lost |= (event->mask & (IN_IGNORED | IN_MOVE_SELF | IN_DELETE_SELF)) != 0;
      pos += sizeof *event + event->len;
    }
  }
  if (lost) { close(input_watch); input_watch = -1; retry_inputs = 0; }
  if (changed) enumerate_inputs();
}
static void cpu(char *out, unsigned cap) {
  struct utsname u;
  if (!uname(&u))
    append(out, cap, u.machine);
}
#if defined(__aarch64__)
#define NATIVE_ARCH "ARM64"
#elif defined(__x86_64__)
#define NATIVE_ARCH "X64"
#else
#error 僅支援 ARM64 與 X64
#endif
const Hardware hal = {.arch = NATIVE_ARCH,
                      .keyboard = "Linux evdev",
                      .serial = "Unix socket",
                      .init = iface,
                      .poll_input = poll_inputs,
                      .read_byte = get,
                      .write_frame = queue_frame,
                      .idle = idle,
                      .trace = trace,
                      .cpu_info = cpu,
                      .millis = now};
uint64_t memory_pages(bool free_only) {
  struct sysinfo s;
  if (sysinfo(&s))
    return 0;
  return (uint64_t)(free_only ? s.freeram : s.totalram) * s.mem_unit / 4096;
}
void *allocate_pages(size_t pages) { return calloc(pages, 4096); }
bool release_pages(void *p) {
  free(p);
  return true;
}
static bool transfer(bool write_op, uint64_t lba, unsigned n, void *b) {
  size_t len = (size_t)n * SECTOR;
  if (lba > disk.sectors || n > disk.sectors - lba)
    return false;
  ssize_t done = write_op ? pwrite(volume, b, len, (off_t)lba * SECTOR)
                          : pread(volume, b, len, (off_t)lba * SECTOR);
  return done == (ssize_t)len;
}
static bool flush(void) { return fsync(volume) == 0; }
const BlockDevice *platform_disk(void) { return &disk; }
const char *linux_system_value(const char *cmd, char *out) {
  if (!strcmp(cmd, "uname") || !strcmp(cmd, "cpuinfo")) {
    struct utsname u;
    uname(&u);
    snprintf(out, RESULT_BYTES, "AgenticOS / %s %s %s  online_cpus=%ld",
             u.sysname, u.release, u.machine, sysconf(_SC_NPROCESSORS_ONLN));
  } else if (!strcmp(cmd,"netinfo")) {
    struct ifaddrs *all=NULL;
    if(getifaddrs(&all)) return NULL;
    out[0]=0;
    for(struct ifaddrs *p=all;p;p=p->ifa_next){
      if(!p->ifa_addr) continue;
      int af=p->ifa_addr->sa_family;
      if(af!=AF_INET && af!=AF_INET6) continue;
      const void *addr=af==AF_INET?(const void*)&((struct sockaddr_in*)p->ifa_addr)->sin_addr:(const void*)&((struct sockaddr_in6*)p->ifa_addr)->sin6_addr;
      char ip[INET6_ADDRSTRLEN];
      if(inet_ntop(af,addr,ip,sizeof ip)){append(out,RESULT_BYTES,p->ifa_name);append(out,RESULT_BYTES," ");append(out,RESULT_BYTES,ip);append(out,RESULT_BYTES,"\n");}
    }
    freeifaddrs(all);
  } else if (!strcmp(cmd, "memtest")) {
    unsigned char *p = allocate_pages(2);
    if (!p)
      return NULL;
    memset(p, 0x5a, 8192);
    volatile unsigned char *q = p;
    bool ok = true;
    for (size_t i = 0; i < 8192; i++)
      if (q[i] != 0x5a)
        ok = false;
    release_pages(p);
    snprintf(out, RESULT_BYTES, "%s",
             ok ? "allocated_verified_released_pages=2" : "memory_test_failed");
  } else
    return NULL;
  return out;
}
static unsigned channel(unsigned value, struct fb_bitfield c) {
  return c.length && c.length <= 8 ? (value >> (8 - c.length)) << c.offset : 0;
}
/* 面板的列起點可能未對齊。固定長度的複製可直接產生儲存指令。 */
static inline void write_panel_pixel(uint8_t *dest, uint32_t value, unsigned bytes) {
  switch (bytes) {
    case 4: __builtin_memcpy(dest, &value, 4); break;
    case 3: __builtin_memcpy(dest, &value, 3); break;
    case 2: __builtin_memcpy(dest, &value, 2); break;
    case 1: __builtin_memcpy(dest, &value, 1); break;
  }
}
static inline void write_panel_pair(uint8_t *dest, uint32_t value, unsigned bytes) {
  if (bytes == 4) {
    uint64_t pair = value | ((uint64_t)value << 32);
    __builtin_memcpy(dest, &pair, 8);
  } else if (bytes == 3) {
    value &= 0xffffff;
    uint64_t pair = value | ((uint64_t)value << 24);
    __builtin_memcpy(dest, &pair, 6);
  } else {
    uint32_t pair = (value & 0xffff) * 0x10001u;
    __builtin_memcpy(dest, &pair, 4);
  }
}
static inline uint32_t panel_rgb(uint32_t c,uint32_t alpha) {
  return channel((c >> 16) & 255, var.red) | channel((c >> 8) & 255, var.green) |
         channel(c & 255, var.blue) | alpha;
}

static inline uint32_t software_panel_color(unsigned x,unsigned y,bool rotated,uint32_t alpha,
                                            uint32_t flags) {
  uint32_t c = rotated ? linux_display_pixel(y, x) : linux_display_pixel(x, y);
  return panel_rgb(graphics_adjust_rgb(c,flags),alpha);
}

static bool worker_adjusts_colors(uint32_t flags) {
  if (!(flags & GFX_OUTPUT_COLOR_MASK)) return true;
  return flags == graphics_worker_color_flags(flags,graphics_supports_color_filters(),
                                               graphics_supports_warmth());
}

enum CursorOutput linux_surface_cursor(const struct DesktopCursor *cursor,bool defer) {
  /* AppKit 已在面板外顯示原生箭頭。純移動不必再合成一份游標和完整桌面。
     其他形狀、放大鏡及需將游標錄入的串流仍交由桌面繪製。 */
  if (!kms && host_fullscreen && cursor && cursor->shape == POINTER_ARROW &&
      !angle && magnifier_zoom() <= 1 && !screenshot_recording_capturing() &&
      !vnc_share_capturing() && !yourdesk_host_capturing())
    return CURSOR_HARDWARE;
  if (!kms) return CURSOR_SOFTWARE;
  uint32_t colors = display_output_colors();
  bool native = screen_awake && !power_waiting() && !resizable_panel && !angle &&
      screen.width == var.xres && screen.height == var.yres && !cpu_panel_requested &&
      worker_adjusts_colors(colors) && graphics_supports_scanout() && magnifier_zoom() <= 1 &&
      !screenshot_recording_capturing() && !vnc_share_capturing() && !yourdesk_host_capturing();
  struct DesktopCursor output;
  const struct DesktopCursor *image = NULL;
  if (cursor && native) {
    output = *cursor;
    output.outline = graphics_adjust_rgb(output.outline,colors);
    output.fill = graphics_adjust_rgb(output.fill,colors);
    image = &output;
  }
  enum CursorOutput result = display_kms_cursor(kms,image,defer);
  if (result != CURSOR_FAILED) return result;
  kms_fallback("停用硬體游標");
  return CURSOR_SOFTWARE;
}

static void present_edge(const struct FrameSpec *f, const struct EdgePixel *e,
                         unsigned sx, unsigned sy, unsigned bytes) {
  /* 面板的左上、右上、左下、右下分別取自哪個邏輯象限。 */
  static const uint8_t order[4][4] = {{0, 1, 2, 3}, {2, 0, 3, 1}, {3, 2, 1, 0}, {1, 3, 0, 2}};
  unsigned u = e->x * sx, v = e->y * sy;
  unsigned left = u, top = v, w = sx, h = sy;
  if (f->rotation == 90 || f->rotation == 270) {
    left = f->rotation == 90 ? f->dw - v - sy : v;
    top = f->rotation == 90 ? u : f->dh - u - sx;
    w = sy;
    h = sx;
  } else if (f->rotation == 180) {
    left = f->dw - u - sx;
    top = f->dh - v - sy;
  }
  unsigned right = f->x + f->w, bottom = f->y + f->h;
  if (left >= right || top >= bottom || left + w <= f->x || top + h <= f->y) return;
  uint32_t rgb[4], value[4], alpha = channel(255, var.transp);
  linux_edge_colors(e, rgb);
  const uint8_t *quadrants = order[f->rotation / 90];
  for (unsigned i = 0; i < 4; i++) {
    uint32_t c = graphics_adjust_rgb(rgb[quadrants[i]],f->layer_rgba);
    value[i] = panel_rgb(c,alpha);
  }
  uint8_t *first = panel + (size_t)(var.yoffset + top) * fix.line_length + (var.xoffset + left) * bytes;
  if (bytes == 4 && w == 2 && h == 2 && left >= f->x && top >= f->y && left + 2 <= right && top + 2 <= bottom) {
    __builtin_memcpy(first, value, 2 * sizeof *value);
    __builtin_memcpy(first + fix.line_length, value + 2, 2 * sizeof *value);
    return;
  }
  for (unsigned y = top < f->y ? f->y : top; y < top + h && y < bottom; ++y) {
    uint8_t *row = first + (size_t)(y - top) * fix.line_length;
    unsigned quadrant = y - top >= h / 2 ? 2 : 0;
    for (unsigned x = left < f->x ? f->x : left; x < left + w && x < right; ++x) {
      write_panel_pixel(row + (x - left) * bytes, value[quadrant + (x - left >= w / 2)], bytes);
    }
  }
}
struct EdgeTarget {
  const struct FrameSpec *frame;
  unsigned sx, sy, bytes;
  struct GraphicsEdgePatch *patches;
  unsigned used, capacity;
};
static bool draw_edge(const struct EdgePixel *edge, void *context) {
  struct EdgeTarget *target = context;
  if (!target->patches) {
    present_edge(target->frame, edge, target->sx, target->sy, target->bytes);
    return true;
  }
  if (target->used == target->capacity) return false;
  struct GraphicsEdgePatch *patch = &target->patches[target->used++];
  patch->position = (uint32_t)edge->x | (uint32_t)edge->y << 16;
  linux_edge_colors(edge, patch->rgb);
  return true;
}
/* GPU 和面板回退共用裁切範圍及可見性規則。 */
static bool draw_visible_edges(const struct FrameSpec *f, struct EdgeTarget *target) {
  unsigned count;
  const struct EdgePixel *edges=linux_edges(&count);
  if(!count)return true;
  target->frame = f;
  bool partial=f->w<f->dw || f->h<f->dh;
  struct Region tile = partial ? graphics_source_bounds(f) : (struct Region){0, 0, f->sw, f->sh};
  /* 小區域只走訪相交的輪廓圖塊。整頁或輪廓稀疏時，走現有清單。 */
  if (partial && (size_t)tile.w * tile.h < count)
    return linux_visit_edge_rect(tile.x,tile.y,tile.x+tile.w,tile.y+tile.h,draw_edge,target);
  for (unsigned i = 0; i < count; ++i) {
    const struct EdgePixel *edge = &edges[i];
    if (partial && ((unsigned)edge->x-tile.x >= tile.w || (unsigned)edge->y-tile.y >= tile.h)) continue;
    if (linux_edge_visible(i) && !draw_edge(edge, target)) return false;
  }
  return true;
}
static void present_edges(const struct FrameSpec *f, unsigned bytes) {
  struct EdgeTarget target = {.bytes = bytes};
  if (graphics_edge_scale(f, &target.sx, &target.sy)) draw_visible_edges(f, &target);
}
enum { MIN_GPU_EDGE_PATCHES = 384 };
static unsigned collect_gpu_edges(const struct FrameSpec *f, struct GraphicsEdgePatch *patches,
                                  unsigned capacity) {
  unsigned count;
  linux_edges(&count);
  if (count < MIN_GPU_EDGE_PATCHES || capacity < MIN_GPU_EDGE_PATCHES || (size_t)f->w * f->h < 64 * 64)
    return 0;
  struct EdgeTarget target = {.patches = patches, .capacity = capacity};
  if (!draw_visible_edges(f, &target) || target.used < MIN_GPU_EDGE_PATCHES) return 0;
  return target.used;
}
static char backlight[256];
static int max_brightness, saved_brightness;
static pthread_mutex_t brightness_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t brightness_changed = PTHREAD_COND_INITIALIZER;
static bool brightness_thread, brightness_thread_tried;
static int queued_level, writing_level;
static unsigned queued_commit, stored_percent;
static int read_number(const char *path) {
  FILE *f=fopen(path,"r");int n=-1;
  if(f){if(fscanf(f,"%d",&n)!=1)n=-1;fclose(f);}
  return n;
}
static bool write_number(const char *path,int n) {
  FILE *f=fopen(path,"w");if(!f)return false;
  bool wrote=fprintf(f,"%d\n",n)>0;
  return fclose(f)==0 && wrote;
}
static bool select_backlight(const char *directory) {
  char path[sizeof backlight];
  int len = snprintf(path, sizeof path, "%s/max_brightness", directory);
  if (len < 0 || (size_t)len >= sizeof path)
    return false;
  int maximum = read_number(path);
  snprintf(path, sizeof path, "%s/brightness", directory);
  if (maximum <= 0 || read_number(path) < 0 || access(path, W_OK) != 0)
    return false;
  strcpy(backlight, path);
  max_brightness = maximum;
  return true;
}
static void find_backlight(void) {
  glob_t matches = {0};
  if (glob("/sys/class/backlight/*", 0, NULL, &matches) == 0) {
    for (size_t i = 0; i < matches.gl_pathc; i++)
      if (select_backlight(matches.gl_pathv[i]))
        break;
  }
  globfree(&matches);
  if (!max_brightness)
    select_backlight("/sys/class/leds/lcd-backlight");
}
static int brightness_raw(int percent) {
  if (percent < 1) percent = 1;
  if (percent > 100) percent = 100;
  int raw = (int)(((int64_t)max_brightness * percent + 50) / 100);
  return raw > 0 ? raw : 1;
}
static bool write_brightness(int raw,unsigned commit) {
  if (!write_number(backlight,raw)) return false;
  if (commit && commit != stored_percent) {
    if (display_brightness_save(commit)) stored_percent = commit;
    else fputs("無法儲存螢幕亮度\n",stderr);
  }
  return true;
}
/* 背光驅動可能等到下一次垂直同步。只保留最新的要求，讓輸入與繪圖繼續運作。 */
static void *update_backlight(void *unused) {
  (void)unused;
  pthread_mutex_lock(&brightness_lock);
  for (;;) {
    while (!queued_level)
      pthread_cond_wait(&brightness_changed, &brightness_lock);
    int raw = queued_level;
    unsigned commit = queued_commit;
    writing_level = raw;
    queued_level = 0;
    queued_commit = 0;
    pthread_mutex_unlock(&brightness_lock);
    bool written = write_brightness(raw,commit);
    pthread_mutex_lock(&brightness_lock);
    if (written) saved_brightness = raw;
    writing_level = 0;
    pthread_cond_broadcast(&brightness_changed);
  }
  return NULL;
}
static void wait_for_backlight(void) {
  pthread_mutex_lock(&brightness_lock);
  while (queued_level || writing_level)
    pthread_cond_wait(&brightness_changed, &brightness_lock);
  pthread_mutex_unlock(&brightness_lock);
}
int linux_brightness_status(bool *pending) {
  if (pending) *pending = false;
  if (!max_brightness)
    return -1;
  pthread_mutex_lock(&brightness_lock);
  int raw = queued_level ? queued_level : writing_level;
  pthread_mutex_unlock(&brightness_lock);
  if (pending) *pending = raw != 0;
  if (!raw) raw = read_number(backlight);
  if (raw < 0)
    return -1;
  if (raw >= max_brightness)
    return 100;
  int percent = (int)(((int64_t)raw * 100 + max_brightness / 2) / max_brightness);
  return percent > 0 ? percent : 1;
}
int linux_brightness(void) { return linux_brightness_status(NULL); }
bool linux_set_brightness(int percent,bool persist) {
  if (!screen_awake || !max_brightness || percent < 1 || percent > 100)
    return false;
  int raw = brightness_raw(percent);
  unsigned commit = persist ? (unsigned)percent : 0;
  if (!brightness_thread_tried) {
    pthread_t worker;
    brightness_thread_tried = true;
    brightness_thread = pthread_create(&worker, NULL, update_backlight, NULL) == 0;
    if (brightness_thread) pthread_detach(worker);
  }
  if (brightness_thread) {
    pthread_mutex_lock(&brightness_lock);
    if (commit || !queued_commit || queued_level != raw) {
      queued_level = !commit && raw == writing_level ? 0 : raw;
      queued_commit = commit;
    }
    pthread_cond_signal(&brightness_changed);
    pthread_mutex_unlock(&brightness_lock);
    return true;
  }
  if (!write_brightness(raw,commit))
    return false;
  saved_brightness = raw;
  return true;
}
static void light_panel(void) {
  write_number("/sys/class/graphics/fb0/blank", FB_BLANK_UNBLANK);
  if (!max_brightness)
    return;
  wait_for_backlight();
  if (saved_brightness <= 0) {
    saved_brightness = read_number(backlight);
    if (saved_brightness <= 0)
      saved_brightness = brightness_raw(57);
  }
  write_number(backlight, saved_brightness);
}
bool linux_screen_awake(void){return screen_awake;}
bool linux_has_power_key(void){return has_power_key;}
static int pan_panel(struct fb_var_screeninfo *mode) {
  mode->activate = FB_ACTIVATE_NOW | FB_ACTIVATE_FORCE;
  return ioctl(fb, FBIOPAN_DISPLAY, mode);
}
/* GPU 可在上一幀等待垂直同步時開始算下一幀。面板寫入前仍等待上一次提交完成。 */
static pthread_mutex_t present_lock=PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t present_signal=PTHREAD_COND_INITIALIZER;
static bool present_worker, present_pending;
struct PanelRows {
  uint8_t *dest;
  const uint8_t *source;
  size_t row_bytes;
  unsigned height;
};
static struct PanelRows pending_rows;
static void copy_panel_rows(struct PanelRows rows) {
  const size_t row_bytes = rows.row_bytes;
  if (row_bytes == fix.line_length) {
    memcpy(rows.dest, rows.source, row_bytes * rows.height);
    return;
  }
  for (unsigned y = 0; y < rows.height; y++)
    memcpy(rows.dest + (size_t)y * fix.line_length,
           rows.source + (size_t)y * row_bytes, row_bytes);
}
static void *commit_frames(void *unused) {
  (void)unused;
  struct fb_var_screeninfo mode=var;
  pthread_mutex_lock(&present_lock);
  for(;;){
    while(!present_pending)pthread_cond_wait(&present_signal,&present_lock);
    struct PanelRows rows = pending_rows;
    pthread_mutex_unlock(&present_lock);
    if (rows.source) copy_panel_rows(rows);
    else if(pan_panel(&mode)<0 && errno!=ENOTTY && errno!=EINVAL)die("FBIOPAN_DISPLAY");
    pthread_mutex_lock(&present_lock);
    pending_rows = (struct PanelRows){0};
    present_pending=false;
    pthread_cond_broadcast(&present_signal);
  }
  return NULL;
}
static void wait_for_panel(void) {
  if(!present_worker)return;
  pthread_mutex_lock(&present_lock);
  while(present_pending)pthread_cond_wait(&present_signal,&present_lock);
  pthread_mutex_unlock(&present_lock);
}
static void release_magnifier_samples(void) {
  free(magnifier_samples);
  magnifier_samples = NULL;
  magnifier_capacity = 0;
}
static void map_panel_axes(void) {
  for (unsigned x = 0; x < var.xres; x++)
    map_x[x] = (uint64_t)(angle == 90 || angle == 180 ? var.xres - 1 - x : x) *
               (angle % 180 ? screen.height : screen.width) / var.xres;
  for (unsigned y = 0; y < var.yres; y++)
    map_y[y] = (uint64_t)(angle == 180 || angle == 270 ? var.yres - 1 - y : y) *
               (angle % 180 ? screen.width : screen.height) / var.yres;
}

static void apply_pending_panel(uint64_t current) {
  struct PendingPanel mode;
  if (ioctl(fb, FBIO_AGENTICOS_PENDING, &mode)) return;
  struct DesktopOutput output = desktop_output(mode.width, mode.height, (unsigned)angle, tablet_panel);
  uint32_t decide = 0;
  if (!graphics_extent(mode.width,mode.height) || output.logical_width < 800 || output.logical_height < 600) {
    ioctl(fb, FBIO_AGENTICOS_FINISH, &decide);
    return;
  }

  size_t panel_bytes = (size_t)mode.width * mode.height * 4;
  size_t logical_bytes = (size_t)output.logical_width * output.logical_height * 4;
  uint32_t *pixels = mmap(NULL,logical_bytes,PROT_READ | PROT_WRITE,MAP_PRIVATE | MAP_ANONYMOUS,-1,0);
  uint8_t *next_panel = mmap(NULL,panel_bytes,PROT_READ | PROT_WRITE,MAP_SHARED,fb,PENDING_PANEL_OFFSET);
  unsigned *next_x = calloc(mode.width,sizeof *next_x), *next_y = calloc(mode.height,sizeof *next_y);
  if (pixels != MAP_FAILED && next_panel != MAP_FAILED && next_x && next_y) {
    close_kms();
    kms_retry_at = 0;
    wait_for_panel();
    decide = 1;
    if (!ioctl(fb, FBIO_AGENTICOS_FINISH, &decide)) {
      desktop_release_pointer();
      graphics_stop();
      munmap(panel,fix.smem_len);
      munmap(screen.pixels,desktop_frame_bytes());
      free(map_x);
      free(map_y);
      panel = next_panel;
      map_x = next_x;
      map_y = next_y;
      fix.smem_len = (uint32_t)panel_bytes;
      fix.line_length = mode.width * 4;
      var.xres = var.xres_virtual = mode.width;
      var.yres = var.yres_virtual = mode.height;
      panel_w = output.width;
      panel_h = output.height;
      screen.width = screen.stride = output.logical_width;
      screen.height = output.logical_height;
      screen.pixels = pixels;
      map_panel_axes();
      free(previous.screen);
      free(previous.layer);
      previous = (struct DamageHistory){0};
      pending_edges.count = 0;
      previous_magnifier = (struct MagnifierView){0};
      release_magnifier_samples();
      force_present = true;
      refresh_check_at = 0;
      for (unsigned i = 0; i < input_count; ++i) {
        ioctl(inputs[i].fd, EVIOCGABS(ABS_X), &inputs[i].ax);
        ioctl(inputs[i].fd, EVIOCGABS(ABS_Y), &inputs[i].ay);
        inputs[i].valid_x = inputs[i].valid_y = false;
      }
      if (graphics_start(screen.width,screen.height,var.xres,var.yres,current)) {
        /* 快速後端可能已送出就緒訊息。先取用已到達的回覆，讓新尺寸的首幀也能走硬體合成。 */
        struct pollfd startup = {graphics_event_fd(), POLLIN, 0};
        if (poll(&startup, 1, 0) > 0)
          graphics_event_poll(now(), startup.revents, true);
      }
      linux_desktop_relayout();
      fprintf(stderr,"display_mode_changed width=%u height=%u\n",var.xres,var.yres);
      return;
    }
  } else {
    ioctl(fb, FBIO_AGENTICOS_FINISH, &decide);
  }
  if (pixels != MAP_FAILED) munmap(pixels,logical_bytes);
  if (next_panel != MAP_FAILED) munmap(next_panel,panel_bytes);
  free(next_x);
  free(next_y);
}
bool linux_set_screen(bool awake) {
  static bool hardware_blanked;
  if (!awake && power_waiting()) return false;
  if(awake==screen_awake)return true;
  close_kms();
  wait_for_panel();
  int mode=awake?FB_BLANK_UNBLANK:FB_BLANK_POWERDOWN;
  if (!awake) {
    vnc_share_close();
    yourdesk_host_close();
    linux_reset_input_modifiers();
    desktop_release_pointer();
    notification_banner_clear();
    /* 有些 EFI 或虛擬顯示器接受 blank 卻持續掃描最後一幀。先清除可見範圍。 */
    size_t bytes = var.bits_per_pixel / 8;
    uint8_t *row = panel + (size_t)var.yoffset * fix.line_length + var.xoffset * bytes;
    for (unsigned y = 0; y < var.yres; ++y)
      memset(row + (size_t)y * fix.line_length, 0, var.xres * bytes);
    pan_panel(&var);
  }
  if (!awake && max_brightness) {
    wait_for_backlight();
    int prior = read_number(backlight);
    if (prior > 0) saved_brightness = prior;
  }
  bool blanked=ioctl(fb,FBIOBLANK,mode)==0;
  if(awake || !blanked)blanked=write_number("/sys/class/graphics/fb0/blank",mode)||blanked;
  bool lit=*backlight && write_number(backlight,awake?saved_brightness:0);
  if (!awake) hardware_blanked = blanked || lit;
  if (awake && hardware_blanked && !blanked && !lit) return false;
  screen_awake=awake;
  if (awake) refresh_check_at = 0;
  browser_screen_changed(awake);
  if (!awake) {
    linux_font_release_bitmaps();
    graphics_release_transfer();
    free(previous.screen);
    free(previous.layer);
    previous = (struct DamageHistory){0};
    pending_edges.count = 0;
    previous_magnifier = (struct MagnifierView){0};
    release_magnifier_samples();
    /* 視窗內容有自己的狀態。喚醒會重繪整張底圖，畫布的位址仍可沿用。 */
    (void)madvise(screen.pixels, desktop_frame_bytes(), MADV_DONTNEED);
  }
  if(awake){screen_idle_woke(now());force_present=true;desktop_release_pointer();desktop_invalidate();}
  for(unsigned i=0;i<input_count;i++){
    reset_pointer_report(&inputs[i],awake);
  }
  return true;
}
static bool commit_panel(bool overlap) {
  static bool attempted;
  if(overlap && !attempted){
    pthread_t worker;
    attempted=true;
    present_worker=pthread_create(&worker,NULL,commit_frames,NULL)==0;
    if(present_worker)pthread_detach(worker);
  }
  if(overlap && present_worker){
    pthread_mutex_lock(&present_lock);
    present_pending=true;
    pthread_cond_signal(&present_signal);
    pthread_mutex_unlock(&present_lock);
    return true;
  }
  if(pan_panel(&var)<0 && errno!=ENOTTY && errno!=EINVAL)die("FBIOPAN_DISPLAY");
  return false;
}
static bool draw_host_splash(const struct BootFrameRequest *request) {
  return ioctl(fb, _IOW('F', 0xe6, struct BootFrameRequest), request) == 0;
}
static void present_splash(void) {
  /* 有些線性 framebuffer 在寫入後立即顯示，沒有平移 ioctl。 */
  if (pan_panel(&splash_mode) < 0 && errno != ENOTTY && errno != EINVAL)
    return;
  if (!splash_frames++) {
    if (startup.boot_id[0]) startup.splash = linux_retention_ms();
    fprintf(stderr, "boot_splash_start_ms=%llu\n", (unsigned long long)now());
  }
}
/* GPU 與字型初始化期間繼續翻幀。交回主迴圈前先會合，面板始終只有一個寫入者。 */
static void *animate_during_setup(void *unused) {
  (void)unused;
  while (atomic_load(&preparing) && boot_splash_tick(now()))
    poll(NULL, 0, (int)boot_splash_wait(now(), 50));
  return NULL;
}
struct ActivityScale { unsigned x, y, bytes, bar; uint64_t pixels; };
static void present_activity_pixel(unsigned x, unsigned y, void *data) {
  struct ActivityScale *scale = data;
  scale->pixels += scale->x * scale->y;
  y += scale->bar;
  size_t offset = (size_t)y * screen.stride + x;
  uint32_t rgb = graphics_adjust_rgb(linux_display_pixel(x,y),display_output_colors());
  uint32_t native = channel(rgb >> 16, var.red) | channel((rgb >> 8) & 255, var.green)
                    | channel(rgb & 255, var.blue) | channel(255, var.transp);
  previous.screen[(size_t)y * screen.width + x] = screen.pixels[offset];
  for (unsigned j = 0; j < scale->y; ++j) for (unsigned i = 0; i < scale->x; ++i) {
    unsigned u = x*scale->x+i, v = y*scale->y+j, px=u, py=v;
    if (angle == 90) { px=var.xres-1-v; py=u; }
    else if (angle == 180) { px=var.xres-1-u; py=var.yres-1-v; }
    else if (angle == 270) { px=v; py=var.yres-1-u; }
    uint8_t *dest = panel + (size_t)(var.yoffset+py)*fix.line_length + (var.xoffset+px)*scale->bytes;
    write_panel_pixel(dest, native, scale->bytes);
  }
}
bool linux_surface_activity_frame(void) {
  struct DamageRegions source = activity_regions();
  if (!source.count) return false;
  if (graphics_device() || magnifier_zoom() > 1) {
    const unsigned bar = linux_desktop_bar_height();
    for (unsigned i = 0; i < source.count; i++) source.areas[i].y += bar;
    linux_surface_changed(&source,false);
    return true;
  }
  unsigned bytes = var.bits_per_pixel / 8;
  if (force_present || !previous.screen || previous.width != screen.width ||
      previous.height != screen.height || panel_w % screen.width || panel_h % screen.height ||
      !bytes || bytes > 4) return false;
  struct ActivityScale scale = {panel_w/screen.width,panel_h/screen.height,bytes,linux_desktop_bar_height(),0};
  uint64_t started_us = monotonic_us();
  wait_for_panel();
  layer_coverage.revision = 0;
  activity_visit_pixels(present_activity_pixel, &scale);
  commit_panel(true);
  record_display_frame(DISPLAY_SOFTWARE_FRAME,0,started_us,
                       (struct DisplayFrameWork){.regions=source.count,.pixels=scale.pixels});
  if (vnc_share_capturing() || yourdesk_host_capturing()) {
    const struct FrameSpec frame = panel_frame();
    for (unsigned i = 0; i < source.count; ++i) {
      struct Region area = source.areas[i];
      area.y += scale.bar;
      source.areas[i] = graphics_project(&frame,area.x,area.y,area.x+area.w,area.y+area.h);
    }
    vnc_share_presented(&source);
    yourdesk_host_presented(&source);
  }
  return true;
}

static void blit_scaled_software(const struct FrameSpec *frame, unsigned size, bool rotated) {
  unsigned right = frame->x + frame->w, bottom = frame->y + frame->h;
  uint32_t alpha = channel(255, var.transp);
  /* 兩個面板像素映射到同一來源時，只解析及轉色一次。直接寫入兩列，避免讀回面板。 */
  for (unsigned y = frame->y; y < bottom;) {
    unsigned sample_y = map_y[y];
    bool two_rows = y + 1 < bottom && map_y[y + 1] == sample_y;
    uint8_t *dest = panel + (size_t)(var.yoffset + y) * fix.line_length +
                    (size_t)(var.xoffset + frame->x) * size;
    for (unsigned x = frame->x; x < right;) {
      unsigned sample_x = map_x[x];
      bool two_columns = x + 1 < right && map_x[x + 1] == sample_x;
      uint32_t value = software_panel_color(sample_x,sample_y,rotated,alpha,frame->layer_rgba);
      if (two_columns) {
        write_panel_pair(dest, value, size);
        if (two_rows) write_panel_pair(dest + fix.line_length, value, size);
      } else {
        write_panel_pixel(dest, value, size);
        if (two_rows) write_panel_pixel(dest + fix.line_length, value, size);
      }
      unsigned step = 1 + two_columns;
      x += step;
      dest += step * size;
    }
    y += 1 + two_rows;
  }
}

static void blit_pixels(const struct FrameSpec *frame, const uint32_t *pixels, unsigned size) {
  bool cpu_colors = pixels && !worker_adjusts_colors(frame->layer_rgba);
  if (pixels && !cpu_colors && graphics_output_pixel_bytes(frame->layer_rgba) == size) {
    uint8_t *dest = panel + (size_t)(var.yoffset + frame->y) * fix.line_length +
                    (size_t)(var.xoffset + frame->x) * size;
    struct PanelRows rows = {dest, (const uint8_t *)pixels, (size_t)frame->w * size, frame->h};
    cpu_set_t allowed;
    if (present_worker && rows.height >= 2 && rows.row_bytes * rows.height >= 4 * 1024 * 1024 &&
        sched_getaffinity(0, sizeof allowed, &allowed) == 0 && CPU_COUNT(&allowed) > 1) {
      /* 前次 pan 已結束。背景複製下半部，兩段完成後才能覆畫輪廓及使用下一份共享畫格。 */
      unsigned top = rows.height / 2;
      pthread_mutex_lock(&present_lock);
      pending_rows = (struct PanelRows){dest + (size_t)top * fix.line_length,
                                        rows.source + top * rows.row_bytes, rows.row_bytes, rows.height - top};
      present_pending = true;
      pthread_cond_signal(&present_signal);
      pthread_mutex_unlock(&present_lock);
      rows.height = top;
      copy_panel_rows(rows);
      wait_for_panel();
    } else {
      copy_panel_rows(rows);
    }
    return;
  }
  bool rotated = angle % 180 != 0;
  if (!pixels && (frame->dw > (rotated ? frame->sh : frame->sw) ||
                  frame->dh > (rotated ? frame->sw : frame->sh))) {
    blit_scaled_software(frame, size, rotated);
    return;
  }
  uint32_t alpha = channel(255, var.transp);
  for (unsigned y = frame->y; y < frame->y + frame->h; y++) {
    uint8_t *dest = panel + (size_t)(var.yoffset + y) * fix.line_length +
                    (var.xoffset + frame->x) * size;
    if (pixels) {
      const uint32_t *row = pixels + (size_t)(y - frame->y) * frame->w;
      if (cpu_colors) {
        // 舊工作程序傳回未調色的 RGB888，調色後才量化為面板格式。
        for (unsigned x = 0; x < frame->w; ++x)
          write_panel_pixel(dest+x*size,panel_rgb(graphics_adjust_rgb(row[x],frame->layer_rgba),alpha),size);
      } else {
        graphics_store_panel_pixels(dest, row, frame->w, size);
      }
      continue;
    }
    for (unsigned x = frame->x; x < frame->x + frame->w; x++) {
      uint32_t v = software_panel_color(map_x[x],map_y[y],rotated,alpha,frame->layer_rgba);
      write_panel_pixel(dest + (x - frame->x) * size, v, size);
    }
  }
}
static void blit_region(const struct FrameSpec *frame, const uint32_t *pixels, unsigned size) {
  blit_pixels(frame, pixels, size);
  present_edges(frame, size);
}

static bool same_region(struct Region a,struct Region b) {
  return a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h;
}
static bool overlaps_region(struct Region a,struct Region b) {
  return a.w && a.h && b.w && b.h && a.x < b.x+b.w && b.x < a.x+a.w &&
         a.y < b.y+b.h && b.y < a.y+a.h;
}

static bool magnifier_damage(struct MagnifierView next,struct DamageRegions *updates) {
  bool moved = !same_region(previous_magnifier.lens,next.lens);
  if (moved) graphics_add_region(updates,previous_magnifier.lens);
  if (!next.lens.w) return false;
  if (moved || !same_region(previous_magnifier.source,next.source)) return true;
  for (unsigned i = 0; i < updates->count; ++i) {
    if (overlaps_region(updates->areas[i],next.lens) ||
        overlaps_region(updates->areas[i],next.source)) return true;
  }
  return false;
}

static uint8_t *panel_at(unsigned x,unsigned y,unsigned size) {
  return panel+(size_t)(var.yoffset+y)*fix.line_length+(size_t)(var.xoffset+x)*size;
}
static uint8_t *magnifier_row(unsigned width) {
  if (width > magnifier_capacity) {
    uint32_t *larger = realloc(magnifier_samples,width*sizeof *larger);
    if (!larger) return NULL;
    magnifier_samples = larger;
    magnifier_capacity = width;
  }
  return (uint8_t *)magnifier_samples;
}

static const uint32_t *scale_magnifier(const struct FrameSpec *base,struct MagnifierView view,unsigned size) {
  struct Region source = view.source, lens = view.lens;
  /* 來源已由主合成器解析並上色，放大窗只需以畫面座標取樣。 */
  const uint32_t *pixels = graphics_scale_panel(panel_at(source.x,source.y,size),fix.line_length,size,
                                                source.w,source.h,lens.w,lens.h,base->format);
  if (pixels && magnifier_capacity) release_magnifier_samples();
  return pixels;
}

static void magnifier_outline(struct Region lens,unsigned size,unsigned inset,uint32_t color) {
  unsigned left = lens.x+inset, right = lens.x+lens.w-1-inset;
  unsigned top = lens.y+inset, bottom = lens.y+lens.h-1-inset;
  uint32_t native = channel(color>>16,var.red) | channel((color>>8)&255,var.green) |
                    channel(color&255,var.blue) | channel(255,var.transp);
  uint8_t *first = panel_at(left,top,size), *last = panel_at(left,bottom,size);
  for (unsigned x = 0; x <= right-left; ++x) {
    write_panel_pixel(first+x*size,native,size);
    write_panel_pixel(last+x*size,native,size);
  }
  for (unsigned y = top+1; y < bottom; ++y) {
    write_panel_pixel(panel_at(left,y,size),native,size);
    write_panel_pixel(panel_at(right,y,size),native,size);
  }
}

static bool blit_magnifier(const struct FrameSpec *base,struct MagnifierView view,unsigned size,bool gpu) {
  struct Region lens = view.lens, source = view.source;
  const uint32_t *pixels = gpu ? scale_magnifier(base,view,size) : NULL;
  if (pixels) {
    struct FrameSpec target = {.format=base->format,.x=lens.x,.y=lens.y,.w=lens.w,.h=lens.h};
    blit_pixels(&target,pixels,size);
  } else {
    graphics_zoom_panel(panel_at(lens.x,lens.y,size),panel_at(source.x,source.y,size),
                        fix.line_length,size,source.w,source.h,lens.w,lens.h,magnifier_row(lens.w));
  }
  magnifier_outline(lens,size,0,graphics_adjust_rgb(0x162235,base->layer_rgba));
  magnifier_outline(lens,size,1,graphics_adjust_rgb(0xf5f9ff,base->layer_rgba));
  return pixels != NULL;
}

static void kms_fallback(const char *operation) {
  fprintf(stderr,"DRM/KMS 切回 framebuffer（%s）\n",operation);
  close_kms();
  /* 保留 fbdev；切換繪圖程序或面板時再重新協商掃描輸出。 */
  kms_retry_at = UINT64_MAX;
  desktop_invalidate();
}

static bool open_kms(const struct FrameSpec *frame) {
  char pci[DISPLAY_GPU_PCI_SIZE], card[DISPLAY_GPU_RENDER_PATH];
  display_gpu_output(fb,pci);
  display_gpu_primary_node(pci,card);
  if (!*card) {
    kms_retry_at = UINT64_MAX;
    return false;
  }
  wait_for_panel();
  kms = display_kms_open(card,frame->dw,frame->dh);
  if (!kms) {
    /* 其他桌面可能暫時握有 DRM 主控權。 */
    kms_retry_at = now()+10000;
    return false;
  }
  for (unsigned slot=0; slot<GFX_SCANOUT_SLOTS; ++slot) {
    struct GraphicsScanout image;
    int fd = graphics_scanout_allocate(slot,frame->dw,frame->dh,&image);
    bool imported = fd >= 0 && display_kms_buffer(kms,slot,fd,&image);
    if (fd >= 0) close(fd);
    if (!imported) {
      kms_fallback("建立掃描緩衝區");
      return false;
    }
  }
  kms_next_slot = 0;
  kms_previous_damage = (struct DamageRegions){0};
  return true;
}

static uint64_t scanout_pixels(const struct DamageRegions *updates) {
  uint64_t pixels = 0;
  for (unsigned i=0; i<updates->count; ++i)
    pixels += (uint64_t)updates->areas[i].w*updates->areas[i].h;
  return pixels;
}

static struct DamageRegions scanout_redraw_tiles(const struct FrameSpec *frame,
                                                   const struct DamageRegions *updates) {
  struct DamageRegions tiles = *updates;
  /* 翻轉採雙緩衝，寫入前補上此緩衝區未顯示的上一幀變更。 */
  if (kms_frames < GFX_SCANOUT_SLOTS)
    tiles = (struct DamageRegions){.count=1,.areas={{0,0,frame->dw,frame->dh}}};
  else
    for (unsigned i=0; i<kms_previous_damage.count; ++i)
      graphics_add_region(&tiles,kms_previous_damage.areas[i]);
  /* 四區上限會讓合併結果受順序影響。對大型更新也試反向合併，
     保留兩幀的聯集且不增加傳輸量。 */
  if (kms_frames >= GFX_SCANOUT_SLOTS && updates->count + kms_previous_damage.count > GFX_DAMAGE_MAX_REGIONS &&
      scanout_pixels(&tiles) >= 128*1024) {
    struct DamageRegions reverse = kms_previous_damage;
    for (unsigned i=0; i<updates->count; ++i) graphics_add_region(&reverse,updates->areas[i]);
    if (scanout_pixels(&reverse) < scanout_pixels(&tiles)) tiles = reverse;
  }
  return tiles;
}

static bool present_kms(struct FrameSpec frame,const struct DamageRegions *updates,
                        const uint32_t *layer,const struct LayerRow *rows,uint64_t started_us) {
  struct GraphicsTransfer prior = graphics_transfer_totals();
  /* 極小區域沿用既有批次。較大的舊區塊才值得多送一次 GPU 內複製。 */
  enum { SCANOUT_REUSE_MIN_PIXELS = 4096 };
  uint64_t cached_pixels = scanout_pixels(&kms_cached_patches);
  bool cached = cached_pixels >= SCANOUT_REUSE_MIN_PIXELS;
  bool reuse = cached && !graphics_regions_cover(updates,&kms_cached_patches);
  /* 已保留上一幀的區塊時，只有送件失敗才需要計算雙緩衝的補畫範圍。 */
  struct DamageRegions tiles;
  if (!cached) tiles = scanout_redraw_tiles(&frame,updates);
  const struct DamageRegions *painted = cached ? updates : &tiles;
  bool retained = kms_frames >= GFX_SCANOUT_SLOTS &&
    (reuse || scanout_pixels(painted) >= SCANOUT_REUSE_MIN_PIXELS) &&
    graphics_scanout_patches(kms_next_slot,&frame,painted->areas,painted->count,screen.pixels,
                              layer,rows,collect_gpu_edges,reuse);
  if (!retained) {
    if (cached) tiles = scanout_redraw_tiles(&frame,updates);
    painted = &tiles;
    bool batched = tiles.count > 1 && graphics_scanout_batch(kms_next_slot,&frame,tiles.areas,tiles.count,
                                                             screen.pixels,layer,rows,collect_gpu_edges);
    /* 批次本來就只送件一次。僅在舊服務或批次失敗時才以額外像素換取較少送件。 */
    if (!batched && tiles.count>1 && scanout_pixels(&tiles)>=(uint64_t)frame.dw*frame.dh/4)
      graphics_merge_dense_tiles(&tiles,0);
    for (unsigned i=0; !batched && i<tiles.count; ++i) {
      struct Region tile = tiles.areas[i];
      frame.x=tile.x; frame.y=tile.y; frame.w=tile.w; frame.h=tile.h;
      if (!graphics_scanout_tile(kms_next_slot,&frame,screen.pixels,layer,rows,collect_gpu_edges)) {
        kms_fallback("Vulkan 合成");
        return false;
      }
    }
  }
  struct DisplayFrameWork work = {.regions=painted->count,.pixels=scanout_pixels(painted)};
  if (retained && reuse) {
    work.regions += kms_cached_patches.count;
    work.pixels += cached_pixels;
    work.reused_pixels = cached_pixels;
  }
  if (!display_kms_queue(kms,kms_next_slot)) {
    kms_fallback("頁面翻轉");
    return false;
  }
  bool first = !kms_frames;
  if (kms_frames < GFX_SCANOUT_SLOTS) ++kms_frames;
  kms_next_slot = (kms_next_slot+1)%GFX_SCANOUT_SLOTS;
  kms_previous_damage = *updates;
  kms_cached_patches = retained ? *painted : (struct DamageRegions){0};
  kms_pending_reused_pixels = work.reused_pixels;
  struct GraphicsTransfer current = graphics_transfer_totals();
  work.vulkan = (struct GraphicsTransfer){current.requests-prior.requests,
    current.input_bytes-prior.input_bytes,current.output_bytes-prior.output_bytes};
  kms_profile = (struct KmsProfile){.log=first || profile_frames};
  if (kms_profile.log && frame.layer_pixels && wallpaper_video_owns_dma()) {
    kms_profile.video_frame = wallpaper_video_frame();
    linux_video_effect_counts(&kms_profile.glass,&kms_profile.previews);
  }
  record_display_frame(DISPLAY_VULKAN_FRAME,DISPLAY_FRAME_DRM_KMS,started_us,work);
  if (first) {
    /* 首幀就緒通知仍在畫面真正顯示後發送。 */
    struct KmsVblank vblank;
    if (!display_kms_finish(kms,&vblank)) {
      kms_fallback("首幀翻轉");
      return false;
    }
    kms_flip_completed(vblank);
  }
  return true;
}

static void kms_flip_completed(struct KmsVblank vblank) {
  /* 部分驅動只提供完成通知，未提供可當作垂直同步基準的計數。 */
  if (vblank.sequence && vblank.timestamp_ns) kms_vblank_ns = vblank.timestamp_ns;
  ++kms_stats.presented_frames;
  if (kms_pending_reused_pixels) {
    ++kms_stats.reused_frames;
    kms_stats.reused_pixels += kms_pending_reused_pixels;
    kms_pending_reused_pixels = 0;
  }
  if (vnc_share_capturing() || yourdesk_host_capturing()) {
    vnc_share_presented(&kms_previous_damage);
    yourdesk_host_presented(&kms_previous_damage);
  }
  if (kms_profile.log) {
    fprintf(stderr,"scanout=drm-kms gpu=\"%s\" vblank=%u timestamp_ns=%llu output_bytes=%llu requests=%llu pixels=%llu reused_pixels=%llu wallpaper_frame=%llu wallpaper_glass=%u wallpaper_preview=%u\n",
            graphics_device(),vblank.sequence,(unsigned long long)vblank.timestamp_ns,
            (unsigned long long)last_display_work.vulkan.output_bytes,
            (unsigned long long)last_display_work.vulkan.requests,(unsigned long long)last_display_work.pixels,
            (unsigned long long)last_display_work.reused_pixels,
            (unsigned long long)kms_profile.video_frame,kms_profile.glass,kms_profile.previews);
    kms_profile.log = false;
  }
}

static void finish_desktop_frame(enum DisplayFrame renderer,bool *first) {
  startup_present(renderer);
  if (!*first) return;
  fprintf(stderr,"boot_splash_frames=%u\n",splash_frames);
  fprintf(stderr,"desktop_first_present_ms=%llu\n",(unsigned long long)now());
  *first = false;
  desktop_chat_install(&chat_web_driver);
  webview_desktop_ready();
}

static void surface_frame(bool animate_orb, const struct DamageRegions *source) {
  if (linux_surface_busy()) return;
  if (sharing_framebuffer && !vnc_share_capturing() && !yourdesk_host_capturing()) {
    sharing_framebuffer = false;
    force_present = true;
  }
  static bool first = true, last_gpu_frame;
  static uint64_t last_video_frame, last_web_frame;
  static uint32_t last_colors;
  static struct OrbMask mask;
  static bool mask_ready;
  uint64_t started = profile_frames ? now() : 0;
  const unsigned size = var.bits_per_pixel / 8;
  struct FrameSpec frame = {screen.width,
                            screen.height,
                            var.xres,
                            var.yres,
                            (unsigned)angle,
                            {(var.red.offset << 4) | var.red.length,
                             (var.green.offset << 4) | var.green.length,
                             (var.blue.offset << 4) | var.blue.length,
                             (var.transp.offset << 4) | var.transp.length},
                            linux_desktop_bar_height(),
                            0,
                            0, 0, 0, 0, 0,{0}};
  linux_orb_frame(&frame.orb);
  uint64_t layer_revision;
  const uint32_t *layer =
      linux_layer_info(&frame.layer_pixels, &frame.layer_rgba, &layer_revision);
  unsigned dma_count = linux_layer_dma() ? frame.layer_pixels : 0;
  if (dma_count) {
    if (linux_layer_dma_needs_pixels() || !graphics_dma_active() ||
        (wallpaper_video_owns_dma() && !linux_upload_video_effects())) {
      if (wallpaper_video_owns_dma()) wallpaper_video_fallback();
      else webview_fallback_dma();
      force_present = true;
      return;
    }
    /* 傷害比對只保存畫布索引。WebView 的畫格更換直接排入區域更新。 */
    frame.layer_pixels = 0;
    layer_revision = 0;
  }
  uint32_t colors = display_output_colors();
  frame.layer_rgba |= colors;
  bool waking = force_present;
  bool gpu = graphics_device() != NULL;
  bool cpu_colors = gpu && !worker_adjusts_colors(colors);
  bool refresh = waking || gpu != last_gpu_frame || colors != last_colors;
  struct LayerUpdate layer_update = linux_layer_update();
  bool animation_only = animate_orb && !source && !refresh && !pending_edges.count;
  struct Region glow = animate_orb && source && !refresh ?
                       graphics_orb_overlay_damage(&previous,&frame) : (struct Region){0};
  struct DamageRegions updates = {0};
  if (animation_only || refresh || (gpu && !graphics_supports_tiles())) layer_coverage.revision = 0;
  if (animation_only) {
    updates.areas[0] = graphics_orb_damage(&previous, &frame);
    updates.count = 1;
  } else if (refresh) {
    updates.areas[0] = graphics_damage_refresh(&previous, &frame, screen.pixels, layer,
                                               layer_revision, layer_update);
    updates.count = 1;
    force_present = false;
  } else if (gpu && !graphics_supports_tiles()) {
    /* 舊服務每次接收整張來源畫面，只提交一次。 */
    updates.areas[0] = graphics_damage_with_layer_update(&previous, &frame, screen.pixels, layer,
                                                        NULL, source, layer_revision, layer_update);
    updates.count = 1;
  } else {
    graphics_frame_regions(&previous, &frame, screen.pixels, layer, &updates, source,
                           layer_revision, layer_update, &layer_coverage);
  }
  if (updates.count && (!updates.areas[0].w || !updates.areas[0].h)) updates.count = 0;
  bool video_dma = dma_count && wallpaper_video_owns_dma();
  uint64_t video_frame = video_dma ? wallpaper_video_frame() : 0;
  uint64_t web_frame = dma_count && !video_dma ? graphics_dma_generation() : 0;
  if ((video_frame && video_frame != last_video_frame) || (web_frame && web_frame != last_web_frame)) {
    /* 同位置的 DMA 畫格只更換 GPU 內容，CPU 索引逐位元相同，須獨立投影可見區域。 */
    const struct DamageRegions dma_areas = linux_dma_frame_regions();
    for (unsigned i=0; i<dma_areas.count; ++i) {
      struct Region r = dma_areas.areas[i];
      graphics_add_region(&updates,graphics_project(&frame,r.x,r.y,r.x+r.w,r.y+r.h));
    }
  }
  if (glow.w) graphics_add_region(&updates,glow);
  if (pending_edges.count) {
    for (unsigned i=0;i<pending_edges.count;i++) {
      struct Region p=pending_edges.areas[i];
      graphics_add_region(&updates,graphics_project(&frame,p.x,p.y,p.x+p.w,p.y+p.h));
    }
    pending_edges.count=0;
  }
  struct MagnifierView lens = magnifier_view(&frame,screen_awake && !screen_guard_active() && !power_waiting());
  bool draw_lens = magnifier_damage(lens,&updates);
  if (!same_region(lens.lens,previous_magnifier.lens)) animation_only = false;
  previous_magnifier = lens;
  if (!lens.lens.w && magnifier_capacity) release_magnifier_samples();
  if (gpu && !graphics_supports_tiles() && updates.count > 1) {
    for (unsigned i = 1; i < updates.count; ++i)
      updates.areas[0] = graphics_bounds(updates.areas[0],updates.areas[i]);
    updates.count = 1;
    /* 合併後可能會覆畫原本位於兩個更新區域之間的放大窗。 */
    draw_lens |= overlaps_region(lens.lens,updates.areas[0]) || overlaps_region(lens.source,updates.areas[0]);
  }
  if (!animation_only) mask_ready=false;
  bool use_kms = screen_awake && !power_waiting() && !resizable_panel && size == 4 &&
    !cpu_colors && !lens.lens.w && !cpu_panel_requested && graphics_supports_scanout() &&
    !(recording_framebuffer && screenshot_recording_capturing()) && !sharing_framebuffer;
  if (kms && !use_kms) {
    close_kms();
    updates = (struct DamageRegions){.count=1,.areas={{0,0,frame.dw,frame.dh}}};
    draw_lens = lens.lens.w != 0;
  }
  if (!updates.count && !draw_lens) return;
  uint64_t started_us = monotonic_us();
  struct GraphicsTransfer prior = graphics_transfer_totals();
  struct FrameSpec job = frame;
  if (dma_count) job.layer_pixels = dma_count;
  if (cpu_colors)
    job.format = (struct PixelFormat){(16u<<4)|8u,(8u<<4)|8u,8u,0};
  else if (gpu && size < 4 && graphics_supports_packed_output()) {
    job.layer_rgba |= size << GFX_OUTPUT_PACK_SHIFT;
    frame.layer_rgba = job.layer_rgba;
  }
  uint64_t submit_ms = profile_frames ? now() : 0, gpu_ms = 0;
  uint64_t panel_wait_ms = 0, blit_work_ms = 0;
  const char *renderer = gpu ? "vulkan" : "software";
  unsigned frame_flags = 0;
  const uint32_t *batch[GFX_DAMAGE_MAX_REGIONS] = {0};
  bool batch_edges[GFX_DAMAGE_MAX_REGIONS] = {0};
  unsigned batched = 0;
  uint64_t direct_panel_bytes = 0;
  const struct LayerRow *rows = gpu && !animation_only ? graphics_layer_rows(&previous, &frame) : NULL;
  if (use_kms && (kms || (now() >= kms_retry_at && open_kms(&job)))) {
    if (present_kms(job,&updates,layer,rows,started_us)) {
      last_video_frame = video_frame;
      last_web_frame = web_frame;
      last_gpu_frame = true;
      last_colors = colors;
      if (first || waking) light_panel();
      finish_desktop_frame(DISPLAY_VULKAN_FRAME,&first);
      return;
    }
    updates = (struct DamageRegions){.count=1,.areas={{0,0,frame.dw,frame.dh}}};
    animation_only = false;
  }
  if (gpu && !graphics_device()) {
    gpu = false;
    frame_flags |= DISPLAY_FRAME_VULKAN_FALLBACK;
    renderer = "software_after_vulkan_error";
    if (dma_count) {
      if (wallpaper_video_owns_dma()) wallpaper_video_fallback();
      else webview_fallback_dma();
      force_present = true;
      return;
    }
  }
  bool panel_ready = gpu && !cpu_colors && size == sizeof(uint32_t) &&
    !var.xoffset && !var.yoffset && fix.line_length == frame.dw * size;
  bool dma_panel = panel_ready && dma_count && graphics_supports_dma_panel();
  bool ui_panel = panel_ready && !dma_count && !animation_only && graphics_supports_ui_panel() &&
    job.format.red == 0x108 && job.format.green == 0x88 && job.format.blue == 8 && !job.format.alpha;
  bool batch_panel = false, panel_waited = false;
  if (gpu && !dma_count && !animation_only && updates.count > 1) {
    if (ui_panel && graphics_supports_ui_panel_batch()) {
      uint64_t before_wait = profile_frames ? now() : 0;
      wait_for_panel();
      panel_waited = true;
      if (profile_frames) panel_wait_ms = now() - before_wait;
    }
    uint64_t before_gpu = profile_frames ? now() : 0;
    batch_panel = panel_waited && graphics_frame_ui_panel_batch(&job,updates.areas,updates.count,screen.pixels,layer,rows);
    if (batch_panel) batched = updates.count;
    else {
      unsigned edges;
      linux_edges(&edges);
      batched = graphics_frame_batch(&job,updates.areas,updates.count,screen.pixels,layer,rows,batch,
                                     edges >= MIN_GPU_EDGE_PATCHES ? collect_gpu_edges : NULL,batch_edges);
    }
    /* 保留成功批次的輸出位置，放大鏡開啟時也不能擴大覆寫面積。 */
    if (!lens.lens.w) graphics_merge_dense_tiles(&updates,batched);
    if (profile_frames) gpu_ms += now() - before_gpu;
  }
  for (unsigned i = 0; i < updates.count; i++) {
    struct Region area = updates.areas[i];
    frame.x=area.x; frame.y=area.y; frame.w=area.w; frame.h=area.h;
    struct OrbRaster raster;
    /* 壓縮光球會先量化色階再插值。色彩調整啟用時使用原生像素的 Vulkan 合成。 */
    /* 光帶的細線直接取樣到面板像素，避免從格點放大時形成鋸齒。 */
    bool compact = animation_only && gpu && !dma_count && size == 4 && !colors && !(frame.orb.level & ORB_RIBBON) &&
                   graphics_orb_layout(&frame, &raster);
    if (compact && !mask_ready)
      mask_ready = graphics_orb_mask(&mask, &frame, screen.pixels, map_x, map_y);
    compact = compact && mask_ready;
    const uint32_t *pixels = batch[i];
    bool gpu_edges = batch_edges[i], panel_written = batch_panel;
    bool direct = dma_panel || (ui_panel && i >= batched);
    if (i == 0 && !panel_waited && direct) {
      // 翻頁進行中仍在讀取 framebuffer，先等候再交由 Metal 原地寫入。
      uint64_t before_wait = profile_frames ? now() : 0;
      wait_for_panel();
      if (profile_frames) panel_wait_ms = now() - before_wait;
    }
    if (gpu && i >= batched) {
      job.x=area.x; job.y=area.y; job.w=area.w; job.h=area.h;
      /* gpu_ms 是工作程序往返時間，包含畫素複製、IPC 與 Vulkan 完成等待。 */
      uint64_t before_gpu = profile_frames ? now() : 0;
      if (dma_count) {
        if (dma_panel) {
          bool unchanged = host_fullscreen && video_frame && !refresh && source && !source->count;
          panel_written = graphics_frame_dma_panel(&job,screen.pixels,unchanged);
        }
        if (!panel_written) pixels = graphics_frame_dma(&job,screen.pixels,collect_gpu_edges,&gpu_edges);
      } else if (animation_only) pixels = graphics_frame(&job, screen.pixels, layer, rows, compact);
      else {
        if (ui_panel) panel_written = graphics_frame_ui_panel(&job,screen.pixels,layer,rows);
        if (!panel_written)
          pixels = graphics_frame_edges(&job, screen.pixels, layer, rows, collect_gpu_edges, &gpu_edges);
      }
      if (profile_frames) gpu_ms += now() - before_gpu;
    }
    if (i == 0 && !panel_waited && !direct) {
      uint64_t before_wait = profile_frames ? now() : 0;
      wait_for_panel();
      if (profile_frames) panel_wait_ms = now() - before_wait;
    }
    if (gpu && !pixels && !panel_written) {
      if (dma_count) {
        if (wallpaper_video_owns_dma()) wallpaper_video_fallback();
        else webview_fallback_dma();
        force_present = true;
        return;
      }
      /* 即使先前的區域已成功，也用同一個軟體取樣方式補畫整張畫面。 */
      gpu = false;
      frame_flags |= DISPLAY_FRAME_VULKAN_FALLBACK;
      renderer = i ? "vulkan_then_software" : "software_after_vulkan_error";
      frame.x=0; frame.y=0; frame.w=frame.dw; frame.h=frame.dh;
      updates = (struct DamageRegions){.count=1,.areas={{0,0,frame.dw,frame.dh}}};
      draw_lens = lens.lens.w != 0;
    }
    if (!pixels && !panel_written && frame.orb.span) desktop_invalidate();
    uint64_t before_blit = profile_frames ? now() : 0;
    if (panel_written) {
      direct_panel_bytes += (uint64_t)frame.w * frame.h * size;
      present_edges(&frame,size);
    } else if (compact && pixels) {
      graphics_orb_blit(&mask, &frame, &raster, pixels,
                        panel+(size_t)var.yoffset*fix.line_length+var.xoffset*size,fix.line_length);
    } else if (gpu_edges) {
      blit_pixels(&frame, pixels, size);
    } else {
      blit_region(&frame, pixels, size);
    }
    if (profile_frames) blit_work_ms += now() - before_blit;
  }
  bool lens_gpu = false;
  if (draw_lens) {
    if (!updates.count) wait_for_panel();
    lens_gpu = blit_magnifier(&frame,lens,size,gpu);
    if (gpu && !lens_gpu) frame_flags |= DISPLAY_FRAME_CPU_MAGNIFIER;
  }
  if (gpu && updates.count && cpu_colors) frame_flags |= DISPLAY_FRAME_CPU_COLOR;
  last_gpu_frame = gpu;
  last_colors = colors;
  uint64_t pan_ms = profile_frames ? now() : 0;
  last_video_frame = video_frame;
  last_web_frame = web_frame;
  bool async_pan = commit_panel(gpu && !first && !waking);
  enum DisplayFrame presented = (updates.count ? gpu : lens_gpu) ? DISPLAY_VULKAN_FRAME : DISPLAY_SOFTWARE_FRAME;
  struct GraphicsTransfer current = graphics_transfer_totals();
  struct DisplayFrameWork work = {
      .regions = updates.count + draw_lens,
      .direct_panel_bytes = direct_panel_bytes,
      .pixels = draw_lens ? (uint64_t)lens.lens.w * lens.lens.h : 0,
      .vulkan = {current.requests - prior.requests, current.input_bytes - prior.input_bytes,
                 current.output_bytes - prior.output_bytes},
  };
  for (unsigned i = 0; i < updates.count; i++)
    work.pixels += (uint64_t)updates.areas[i].w * updates.areas[i].h;
  record_display_frame(presented,frame_flags,started_us,work);
  if (vnc_share_capturing() || yourdesk_host_capturing()) {
    if (draw_lens) graphics_add_region(&updates,lens.lens);
    vnc_share_presented(&updates);
    yourdesk_host_presented(&updates);
  }
  uint64_t pan_submit_ms = profile_frames ? now() - pan_ms : 0;
  if(first || waking)light_panel();
  finish_desktop_frame(presented,&first);
  if (profile_frames) {
    uint64_t presented = now();
    /* 保留舊欄位的區間。blit_ms 包含準備與面板等待，pan_ms 包含喚醒工作。
       非同步的 pan_submit_ms 計到排入佇列，同步時則計入面板 ioctl 的耗時。 */
    fprintf(stderr, "present_ms=%llu at_ms=%llu damage_ms=%u gpu_ms=%u blit_ms=%u pan_ms=%u"
            " renderer=%s panel_wait_ms=%u blit_work_ms=%u pan_submit_ms=%u async_pan=%u\n",
            (unsigned long long)(presented-started), (unsigned long long)presented,
            (unsigned)(submit_ms-started), (unsigned)gpu_ms,
            (unsigned)(pan_ms-submit_ms-gpu_ms), (unsigned)(presented-pan_ms), renderer,
            (unsigned)panel_wait_ms, (unsigned)blit_work_ms, (unsigned)pan_submit_ms, (unsigned)async_pan);
  }
}
void linux_surface_frame(bool animation_only) { surface_frame(animation_only, NULL); }
static bool finish_kms_flip(void) {
  if (!linux_surface_busy()) return true;
  struct KmsVblank vblank;
  if (!display_kms_finish(kms,&vblank)) return false;
  kms_flip_completed(vblank);
  return true;
}
void linux_surface_sync(void) {
  if (!finish_kms_flip()) kms_fallback("等候面板");
  wait_for_panel();
}
void linux_surface_changed(const struct DamageRegions *source, bool animate_orb) {
  surface_frame(animate_orb,source);
}

static struct BootPanel front_panel(void) {
  if (kms) {
    cpu_panel_requested = true;
    close_kms();
    surface_frame(false,NULL);
    cpu_panel_requested = false;
  }
  const unsigned bytes = var.bits_per_pixel/8;
  return (struct BootPanel){
    panel+(size_t)var.yoffset*fix.line_length+(size_t)var.xoffset*bytes,
    fix.line_length,var.xres,var.yres,bytes,(unsigned)angle,
    {var.red.offset,var.red.length},{var.green.offset,var.green.length},{var.blue.offset,var.blue.length},
    {var.transp.offset,var.transp.length},NULL
  };
}

static bool read_scanout(void (*read_panel)(const struct BootPanel *,void *),void *context) {
  return kms && finish_kms_flip() && display_kms_read(kms,(unsigned)angle,read_panel,context);
}

static struct Region capture_panel_area(struct Region area) {
  if (area.x >= screen.width || area.y >= screen.height) return (struct Region){0};
  unsigned right = area.w > screen.width-area.x ? screen.width : area.x+area.w;
  unsigned bottom = area.h > screen.height-area.y ? screen.height : area.y+area.h;
  const struct FrameSpec frame = panel_frame();
  return graphics_project(&frame,area.x,area.y,right,bottom);
}

struct CaptureImage linux_capture_panel(struct Region area) {
  return linux_capture_panel_region(capture_panel_area(area),NULL);
}

bool linux_recording_frame_ready(void) {
  return !force_present && !linux_surface_busy() && !display_kms_cursor_visible(kms);
}

void linux_recording_prepare(void) { recording_framebuffer = false; }

struct ScanoutCapture { struct Region area; struct CaptureImage image; bool recording; };
static void capture_scanout(const struct BootPanel *display,void *context) {
  struct ScanoutCapture *capture = context;
  capture->image = capture->recording ? screenshot_record_pixels(display,capture->area) :
                                        screenshot_pixels(display,capture->area);
}

static struct CaptureImage capture_display_region(struct Region area,bool recording) {
  if (!screen_awake || !panel || !area.w || !area.h || area.x >= var.xres || area.y >= var.yres ||
      area.w > var.xres-area.x || area.h > var.yres-area.y) return (struct CaptureImage){0};
  struct ScanoutCapture capture = {.area=area,.recording=recording};
  if ((!recording || !recording_framebuffer) && read_scanout(capture_scanout,&capture)) return capture.image;
  free(capture.image.rgb);
  if (recording) recording_framebuffer = true;
  const struct BootPanel display = front_panel();
  if (recording && force_present) return (struct CaptureImage){0};
  wait_for_panel();
  capture_scanout(&display,&capture);
  return capture.image;
}

struct CaptureImage linux_capture_recording(struct Region area) {
  if (display_kms_cursor_visible(kms)) return (struct CaptureImage){0};
  return capture_display_region(capture_panel_area(area),true);
}

struct CaptureImage linux_capture_panel_region(struct Region area,struct Region *oriented) {
  struct CaptureImage image = capture_display_region(area,false);
  if (image.rgb && oriented) *oriented = screenshot_orient_region(area,var.xres,var.yres,(unsigned)angle);
  return image;
}

bool linux_shared_frame_size(unsigned *width,unsigned *height) {
  if (!screen_awake || !panel || !linux_recording_frame_ready()) return false;
  const bool quarter = angle==90 || angle==270;
  *width = quarter ? var.yres : var.xres;
  *height = quarter ? var.xres : var.yres;
  return *width && *height;
}

bool linux_read_shared_panel(void (*read_panel)(const struct BootPanel *,void *),void *context) {
  unsigned width,height;
  if (!linux_shared_frame_size(&width,&height)) return false;
  if (kms) {
    if (display_kms_read(kms,(unsigned)angle,read_panel,context)) return true;
    sharing_framebuffer = true;
  }
  const struct BootPanel display = front_panel();
  if (force_present) return false;
  wait_for_panel();
  read_panel(&display,context);
  return true;
}

struct ScanoutSample {
  const struct FrameSpec *frame;
  unsigned x,y;
  struct ColorSample value;
};
static void sample_scanout(const struct BootPanel *display,void *context) {
  struct ScanoutSample *sample = context;
  color_meter_sample(display,sample->frame,sample->x,sample->y,&sample->value);
}

bool linux_color_meter_sample(unsigned x,unsigned y,struct ColorSample *sample) {
  if (!screen_awake || !panel) return false;
  const struct FrameSpec frame = panel_frame();
  if (x >= frame.sw || y >= frame.sh) return false;
  struct ScanoutSample scanout = {.frame=&frame,.x=x,.y=y};
  if (read_scanout(sample_scanout,&scanout)) {
    if (scanout.value.valid) *sample = scanout.value;
    return scanout.value.valid;
  }
  const struct BootPanel display = front_panel();
  wait_for_panel();
  return color_meter_sample(&display,&frame,x,y,sample);
}

int main(int argc, char **argv) {
  if (argc != 2)
    return 2;
  startup_begin();
  profile_frames = access("/run/agenticos-profile-frames", F_OK) == 0 ||
                   access("/etc/agenticos/profile-frames", F_OK) == 0;
  struct stat st;
  volume = open(argv[1], O_RDWR | O_CLOEXEC | O_NOFOLLOW);
  if (volume < 0 || fstat(volume, &st) || !S_ISREG(st.st_mode))
    die("AgenticFS");
  disk = (BlockDevice){(uint64_t)st.st_size / 512, transfer, flush};
  fb = open("/dev/fb0", O_RDWR | O_CLOEXEC);
  if (fb < 0)
    fb = open("/dev/graphics/fb0", O_RDWR | O_CLOEXEC);
  if (fb < 0 || ioctl(fb, FBIOGET_VSCREENINFO, &var) ||
      ioctl(fb, FBIOGET_FSCREENINFO, &fix))
    die("fbdev");
  update_display_refresh(&var,now());
  unsigned bytes = var.bits_per_pixel / 8;
  if (bytes < 2 || bytes > 4 || !var.xres || !var.yres ||
      (uint64_t)(var.yoffset + var.yres - 1) * fix.line_length +
              (uint64_t)(var.xoffset + var.xres) * bytes >
          fix.smem_len)
    return 1;
  panel = mmap(NULL, fix.smem_len, PROT_READ | PROT_WRITE, MAP_SHARED, fb, 0);
  if (panel == MAP_FAILED)
    die("mmap framebuffer");
  FILE *r = fopen("/etc/tablet-rotation", "r");
  if (r) {
    if (fscanf(r, "%d", &angle) != 1)
      angle = 0;
    fclose(r);
  }
  if (angle != 90 && angle != 180 && angle != 270)
    angle = 0;
  tablet_panel = access("/etc/tablet-board", F_OK) == 0;
  struct DesktopOutput output = desktop_output(var.xres, var.yres, (unsigned)angle, tablet_panel);
  panel_w = output.width;
  panel_h = output.height;
  screen.width = output.logical_width;
  screen.height = output.logical_height;
  if (screen.width < 800 || screen.height < 600)
    return 1;
  screen.stride = screen.width;
  screen.usable_mib = memory_pages(true) / 256;
  if (!allocate_desktop_frame())
    die("mmap desktop frame");
  map_x = calloc(var.xres, sizeof *map_x);
  map_y = calloc(var.yres, sizeof *map_y);
  if (!map_x || !map_y)
    die("calloc");
  map_panel_axes();
  if (!strncmp(fix.id,"AgenticOS fbdev",sizeof fix.id)) {
    struct PendingPanel pending;
    resizable_panel = ioctl(fb, FBIO_AGENTICOS_PENDING, &pending) == 0 || errno == EAGAIN;
    host_fullscreen = ioctl(fb, FBIO_AGENTICOS_HOST_FULLSCREEN, 0) == 0;
  }
  ioctl(fb, FBIOBLANK, FB_BLANK_UNBLANK);
  find_backlight();
  if (max_brightness && (stored_percent = display_brightness_load()))
    saved_brightness = brightness_raw((int)stored_percent);
  light_panel();
  const struct BootPanel target = {
      panel + (size_t)var.yoffset * fix.line_length + (size_t)var.xoffset * bytes,
      fix.line_length, var.xres, var.yres, bytes, (unsigned)angle,
      {var.red.offset, var.red.length}, {var.green.offset, var.green.length},
      {var.blue.offset, var.blue.length}, {var.transp.offset, var.transp.length}, present_splash};
  splash_mode = var;
  if (host_fullscreen && !angle && bytes == 4 && !var.xoffset && !var.yoffset &&
      fix.line_length == 4 * var.xres && var.red.offset == 16 && var.green.offset == 8 &&
      !var.blue.offset && var.red.length == 8 && var.green.length == 8 && var.blue.length == 8 &&
      !var.transp.length)
    boot_splash_set_renderer(draw_host_splash);
  boot_splash_start(&target, now());
  pthread_t player;
  atomic_store(&preparing, true);
  bool started_player = pthread_create(&player, NULL, animate_during_setup, NULL) == 0;
  set_graphics_preference(display_gpu_load());
  if ((var.bits_per_pixel == 16 || var.bits_per_pixel == 24 || var.bits_per_pixel == 32) &&
      var.red.length <= 8 && var.green.length <= 8 && var.blue.length <= 8 && var.transp.length <= 8 &&
      !var.red.msb_right && !var.green.msb_right && !var.blue.msb_right && !var.transp.msb_right)
    graphics_start(screen.width, screen.height, var.xres, var.yres, now());
  fprintf(stderr, "系統字型 %d 套\n",
          linux_font_load("/usr/share/fonts/agenticos"));
  update_inputs();
  if (fcntl(STDIN_FILENO, F_SETFL, fcntl(STDIN_FILENO, F_GETFL) | O_NONBLOCK) < 0 ||
      fcntl(STDOUT_FILENO, F_SETFL, fcntl(STDOUT_FILENO, F_GETFL) | O_NONBLOCK) < 0)
    die("socket");
  fprintf(stderr, "Linux 桌面 %u x %u；面板 %u x %u；旋轉 %d\n", screen.width,
          screen.height, panel_w, panel_h, angle);
  atomic_store(&preparing, false);
  if (started_player)
    pthread_join(player, NULL);
  screen_guard_restore();
  screen_idle_start(now());
  mouse_settings_load();
  touchpad_settings_load();
  mouse_keys_load();
  key_repeat_load();
  keyboard_filters_load();
  sticky_keys_load();
  display_color_load();
  display_text_load(output);
  night_light_load();
  display_motion_load();
  clock_timer_init();
  desktop_open_start();
  struct sigaction stop = {.sa_handler=request_desktop_stop};
  sigemptyset(&stop.sa_mask);
  if (sigaction(SIGTERM,&stop,NULL) || atexit(close_kms)) die("DRM/KMS");
  desktop(&screen);
}
