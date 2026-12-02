#define _GNU_SOURCE
#include "../kernel/boot-splash.h"
#include "../kernel/system.h"
#include "font.h"
#include "display-size.h"
#include "coverage.h"
#include "audio-control.h"
#include "activity.h"
#include "browser/client.h"
#include <glob.h>
#include "graphics/client.h"
#include "graphics/damage.h"
#include "graphics/orb-raster.h"
#include "surface.h"
#include "webview/client.h"
#include "terminal.h"
#include <errno.h>
#include <dirent.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <arpa/inet.h>
#include <linux/fb.h>
#define on_key linux_headers_on_key
#include <linux/input.h>
#undef on_key
#include <poll.h>
#include <pthread.h>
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
static int fb, angle, volume;
static unsigned panel_w, panel_h, *map_x, *map_y;
struct DesktopInput {
  int fd, slot, x, y, dx, dy;
  char path[64];
  dev_t device;
  ino_t inode;
  struct input_absinfo ax, ay;
  bool down, absolute, multitouch, show_cursor, updated, valid_x, valid_y, power_key;
  bool readable, keys[128];
};
static struct DesktopInput inputs[32];
static unsigned input_count;
static int input_watch = -1;
static bool watch_readable, wire_readable = true;
static uint64_t retry_inputs;
static void update_inputs(void);
static bool screen_awake=true,force_present,has_power_key,power_held;
static uint8_t received[16384], outgoing[20000];
static size_t available, pos, pending;
static BlockDevice disk;

static bool profile_frames;
static unsigned splash_frames;
static atomic_bool preparing;
static void die(const char *msg) {
  perror(msg);
  exit(1);
}
static uint64_t now(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return (uint64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}
uint64_t linux_retention_ms(void) {
  struct timespec t;
  if (clock_gettime(CLOCK_BOOTTIME, &t)) return now();
  return (uint64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}
uint32_t linux_orb_seed(uint32_t fallback) {
  uint32_t seed;
  /* 僅供光球配色。冷開機時亂數池仍在初始化，也要能立即顯示桌面。 */
  return getrandom(&seed, sizeof seed, GRND_NONBLOCK) == (ssize_t)sizeof seed ? seed : fallback;
}
bool linux_orb_available(void) {
  return graphics_device()!=NULL;
}
static void trace(const char *s) {
  if (!strncmp(s, "input:", 6))
    return;
  fprintf(stderr, "%s\n", s);
}
static void iface(void) {}
static void sync_wire(void) {
  size_t sent = 0;
  while (sent < pending) {
    ssize_t n = write(STDOUT_FILENO, outgoing + sent, pending - sent);
    if (n < 0 && errno == EINTR)
      continue;
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
      struct pollfd p = {STDOUT_FILENO, POLLOUT, 0};
      if (poll(&p, 1, 2000) > 0)
        continue;
    }
    if (n <= 0)
      exit(1);
    sent += (size_t)n;
  }
  pending = 0;
}
static void put(uint8_t b) {
  if (pending == sizeof outgoing)
    sync_wire();
  outgoing[pending++] = b;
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
  sync_wire();
  /* 傳輸工作每輪有讀取上限。已進入使用者空間的後續資料不會再次觸發 POLLIN。 */
  struct pollfd waiters[5 + sizeof inputs / sizeof inputs[0]] = {
      {STDIN_FILENO, POLLIN, 0}, {screen_awake ? webview_descriptor() : -1, POLLIN, 0},
      {screen_awake ? terminal_fd() : -1, POLLIN, 0}, {input_watch, POLLIN, 0},
      {screen_awake ? browser_update_fd() : -1, POLLIN, 0}};
  for (unsigned i = 0; i < input_count; i++)
    waiters[i + 5] = (struct pollfd){inputs[i].fd, POLLIN, 0};
  uint64_t current=now();
  /* 熄屏時只等會被處理的事件，保留輸入裝置重新偵測與臨時對話到期的時限。 */
  unsigned wait_ms = screen_awake ? 80 : 30000;
  if (input_watch < 0 && retry_inputs <= current + wait_ms)
    wait_ms = retry_inputs > current ? (unsigned)(retry_inputs - current) : 0;
  int timeout = pos < available ? 0 : (int)boot_splash_wait(current, desktop_animation_wait(current, wait_ms));
  int ready = poll(waiters, input_count + 5, timeout);
  /* 只讀核心回報有事件的描述符。中斷時保守重查，並讓排程器處理到期工作。 */
  wire_readable = ready < 0 || waiters[0].revents;
  watch_readable = ready < 0 || waiters[3].revents;
  for (unsigned i = 0; i < input_count; i++)
    inputs[i].readable = ready < 0 || waiters[i+5].revents;
}
static unsigned axis(int v, struct input_absinfo a, unsigned size) {
  if (v <= a.minimum)
    return 0;
  if (v >= a.maximum)
    return size - 1;
  return (unsigned)(((int64_t)v - a.minimum) * (size - 1) /
                    (a.maximum - a.minimum));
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
                (int)((uint64_t)sy * screen.height / panel_h), inputs[i].down,
                inputs[i].show_cursor);
}
static void poll_inputs(void) {
  update_inputs();
  struct input_event batch[32];
  for (unsigned i = 0; i < input_count; i++) {
    if (!inputs[i].readable) continue;
    inputs[i].readable = false;
    ssize_t bytes;
    while ((bytes = read(inputs[i].fd, batch, sizeof batch)) > 0)
      for (unsigned j = 0; j < (size_t)bytes / sizeof *batch; j++) {
        struct input_event e = batch[j];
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
              if(e.code==KEY_MUTE)linux_volume_mute();
              else linux_volume_step(e.code==KEY_VOLUMEUP?1:-1);
              linux_volume_feedback();
            }
            continue;
          }
        }
        if(!screen_awake){
          if(!has_power_key && e.type==EV_KEY && e.value==1)linux_set_screen(true);
          continue;
        }
        if (e.type == EV_ABS) {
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
          if (e.code == ABS_MT_TRACKING_ID)
            inputs[i].down = e.value >= 0;
          inputs[i].updated = true;
        } else if (e.type == EV_KEY) {
          if (e.code == BTN_TOUCH || e.code == BTN_LEFT) {
            inputs[i].down = e.value != 0;
            inputs[i].updated = true;
          } else if (e.code < 128) {
            inputs[i].keys[e.code] = e.value != 0;
            on_key(e.code, e.value != 0);
          }
        } else if (e.type == EV_REL) {
          if (e.code == REL_X)
            inputs[i].dx += e.value;
          if (e.code == REL_Y)
            inputs[i].dy += e.value;
          inputs[i].updated = true;
        } else if (e.type == EV_SYN && e.code == SYN_REPORT &&
                   inputs[i].updated) {
          if (inputs[i].absolute) {
            if (inputs[i].valid_x && inputs[i].valid_y)
              touch(i);
          } else
            linux_relative_pointer(inputs[i].dx, inputs[i].dy, inputs[i].down);
          inputs[i].dx = inputs[i].dy = 0;
          inputs[i].updated = false;
        }
      }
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
    for (unsigned key = 0; key < 128; ++key) {
      if (!inputs[i].keys[key]) continue;
      bool held = false;
      for (unsigned j = 0; j < input_count; ++j)
        if (i != j && inputs[j].keys[key]) held = true;
      if (!held) on_key(key, false);
    }
    if (inputs[i].down) desktop_release_pointer();
    if (inputs[i].power_key) power_held = false;
    close(inputs[i].fd);
    inputs[i] = inputs[--input_count];
  }
  DIR *dir = opendir("/dev/input");
  if (!dir) return;
  struct dirent *entry;
  while (input_count < sizeof inputs / sizeof inputs[0] && (entry = readdir(dir))) {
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
    strcpy(inputs[i].path, path);
    ioctl(fd, EVIOCGBIT(EV_KEY,sizeof keys), keys);
    inputs[i].power_key = input_bit(keys, KEY_POWER);
    unsigned long axes[(ABS_MAX+8*sizeof(long))/(8*sizeof(long))]={0};
    ioctl(fd, EVIOCGBIT(EV_ABS,sizeof axes), axes);
    bool mt = input_bit(axes, ABS_MT_POSITION_X) && input_bit(axes, ABS_MT_POSITION_Y);
    inputs[i].multitouch = mt;
    unsigned ax = mt ? ABS_MT_POSITION_X : ABS_X, ay = mt ? ABS_MT_POSITION_Y : ABS_Y;
    inputs[i].absolute = input_bit(axes, ax) && input_bit(axes, ay) &&
        ioctl(fd, EVIOCGABS(ax), &inputs[i].ax) == 0 && ioctl(fd, EVIOCGABS(ay), &inputs[i].ay) == 0;
    if (inputs[i].absolute && inputs[i].ax.maximum > inputs[i].ax.minimum &&
        inputs[i].ay.maximum > inputs[i].ay.minimum) {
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
  closedir(dir);
  has_power_key = false;
  for (unsigned i = 0; i < input_count; ++i)
    if (inputs[i].power_key) has_power_key = true;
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
                      .write_byte = put,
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
/* 將向量輪廓的子畫素覆蓋率對到高密度面板，沿用合成器的裁切與旋轉。 */
static void present_edges(const struct FrameSpec *f) {
  unsigned w=angle%180?f->dh:f->dw,h=angle%180?f->dw:f->dh;
  if(w%f->sw || h%f->sh)return;
  unsigned sx=w/f->sw,sy=h/f->sh;
  if(!sx || !sy || (sx&1) || (sy&1))return;
  unsigned count;
  const struct EdgePixel *edges=linux_edges(&count);
  for(unsigned i=0;i<count;i++){
    if(!linux_edge_visible(i))continue;
    const struct EdgePixel *e=&edges[i];
    for(unsigned q=0;q<4;q++){
      uint32_t rgb=linux_resolve_pixel(e->x,e->y,e->quad[q]);
      uint32_t value=channel(rgb>>16,var.red)|channel((rgb>>8)&255,var.green)|
                     channel(rgb&255,var.blue)|channel(255,var.transp);
      for(unsigned j=0;j<sy/2;j++)for(unsigned k=0;k<sx/2;k++){
        unsigned u=sx*e->x+(q&1)*sx/2+k,v=sy*e->y+(q>>1)*sy/2+j;
        unsigned x=u,y=v;
        if(angle==90){x=f->dw-1-v;y=u;}
        else if(angle==180){x=f->dw-1-u;y=f->dh-1-v;}
        else if(angle==270){x=v;y=f->dh-1-u;}
        if(x<f->x||x>=f->x+f->w||y<f->y||y>=f->y+f->h)continue;
        uint8_t *dest=panel+(size_t)(var.yoffset+y)*fix.line_length+(var.xoffset+x)*4;
        memcpy(dest,&value,sizeof value);
      }
    }
  }
}
static char backlight[256];
static int max_brightness, saved_brightness;
static pthread_mutex_t brightness_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t brightness_changed = PTHREAD_COND_INITIALIZER;
static bool brightness_thread, brightness_thread_tried;
static int queued_level, writing_level;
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
/* 背光驅動可能等到下一次垂直同步。只保留最新的要求，讓輸入與繪圖繼續運作。 */
static void *update_backlight(void *unused) {
  (void)unused;
  pthread_mutex_lock(&brightness_lock);
  for (;;) {
    while (!queued_level)
      pthread_cond_wait(&brightness_changed, &brightness_lock);
    int raw = queued_level;
    writing_level = raw;
    queued_level = 0;
    pthread_mutex_unlock(&brightness_lock);
    bool written = write_number(backlight, raw);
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
int linux_brightness(void) {
  if (!max_brightness)
    return -1;
  pthread_mutex_lock(&brightness_lock);
  int raw = queued_level ? queued_level : writing_level;
  pthread_mutex_unlock(&brightness_lock);
  if (!raw) raw = read_number(backlight);
  if (raw < 0)
    return -1;
  if (raw >= max_brightness)
    return 100;
  int percent = (int)(((int64_t)raw * 100 + max_brightness / 2) / max_brightness);
  return percent > 0 ? percent : 1;
}
bool linux_set_brightness(int percent) {
  if (!screen_awake || !max_brightness)
    return false;
  int raw = brightness_raw(percent);
  if (!brightness_thread_tried) {
    pthread_t worker;
    brightness_thread_tried = true;
    brightness_thread = pthread_create(&worker, NULL, update_backlight, NULL) == 0;
    if (brightness_thread) pthread_detach(worker);
  }
  if (brightness_thread) {
    pthread_mutex_lock(&brightness_lock);
    queued_level = raw == writing_level ? 0 : raw;
    pthread_cond_signal(&brightness_changed);
    pthread_mutex_unlock(&brightness_lock);
    return true;
  }
  if (!write_number(backlight, raw))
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
static void *commit_frames(void *unused) {
  (void)unused;
  struct fb_var_screeninfo mode=var;
  pthread_mutex_lock(&present_lock);
  for(;;){
    while(!present_pending)pthread_cond_wait(&present_signal,&present_lock);
    pthread_mutex_unlock(&present_lock);
    if(pan_panel(&mode)<0 && errno!=ENOTTY && errno!=EINVAL)die("FBIOPAN_DISPLAY");
    pthread_mutex_lock(&present_lock);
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
bool linux_set_screen(bool awake) {
  if(awake==screen_awake)return true;
  wait_for_panel();
  int mode=awake?FB_BLANK_UNBLANK:FB_BLANK_POWERDOWN;
  if (!awake) desktop_release_pointer();
  if (!awake && max_brightness) {
    wait_for_backlight();
    int prior = read_number(backlight);
    if (prior > 0) saved_brightness = prior;
  }
  bool blanked=ioctl(fb,FBIOBLANK,mode)==0;
  if(awake || !blanked)blanked=write_number("/sys/class/graphics/fb0/blank",mode)||blanked;
  bool lit=*backlight && write_number(backlight,awake?saved_brightness:0);
  if(!blanked && !lit)return false;
  screen_awake=awake;
  if(awake){force_present=true;desktop_release_pointer();desktop_invalidate();}
  for(unsigned i=0;i<input_count;i++){
    inputs[i].down=inputs[i].updated=inputs[i].valid_x=inputs[i].valid_y=false;
    inputs[i].dx=inputs[i].dy=0;
    if (awake && inputs[i].show_cursor) {
      struct input_absinfo x, y;
      if (!ioctl(inputs[i].fd, EVIOCGABS(ABS_X), &x) &&
          !ioctl(inputs[i].fd, EVIOCGABS(ABS_Y), &y)) {
        inputs[i].x = x.value;
        inputs[i].y = y.value;
        inputs[i].valid_x = inputs[i].valid_y = true;
      }
    }
  }
  return true;
}
static void commit_panel(bool overlap) {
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
  }else if(pan_panel(&var)<0 && errno!=ENOTTY && errno!=EINVAL)die("FBIOPAN_DISPLAY");
}
static void present_splash(void) {
  /* 有些線性 framebuffer 在寫入後立即顯示，沒有平移 ioctl。 */
  if (pan_panel(&splash_mode) < 0 && errno != ENOTTY && errno != EINVAL)
    return;
  if (!splash_frames++)
    fprintf(stderr, "boot_splash_start_ms=%llu\n", (unsigned long long)now());
}
/* GPU 與字型初始化期間繼續翻幀。交回主迴圈前先會合，面板始終只有一個寫入者。 */
static void *animate_during_setup(void *unused) {
  (void)unused;
  while (atomic_load(&preparing) && boot_splash_tick(now()))
    poll(NULL, 0, (int)boot_splash_wait(now(), 50));
  return NULL;
}
static struct DamageHistory previous;
struct ActivityScale { unsigned x, y, bytes; };
static void present_activity_pixel(unsigned x, unsigned y, void *data) {
  const struct ActivityScale *scale = data;
  y += LINUX_STATUS_HEIGHT;
  size_t offset = (size_t)y * screen.stride + x;
  uint32_t rgb = linux_display_pixel(x, y);
  uint32_t native = channel(rgb >> 16, var.red) | channel((rgb >> 8) & 255, var.green)
                    | channel(rgb & 255, var.blue) | channel(255, var.transp);
  previous.screen[(size_t)y * screen.width + x] = screen.pixels[offset];
  for (unsigned j = 0; j < scale->y; ++j) for (unsigned i = 0; i < scale->x; ++i) {
    unsigned u = x*scale->x+i, v = y*scale->y+j, px=u, py=v;
    if (angle == 90) { px=var.xres-1-v; py=u; }
    else if (angle == 180) { px=var.xres-1-u; py=var.yres-1-v; }
    else if (angle == 270) { px=v; py=var.yres-1-u; }
    uint8_t *dest = panel + (size_t)(var.yoffset+py)*fix.line_length + (var.xoffset+px)*scale->bytes;
    memcpy(dest, &native, scale->bytes);
  }
}
bool linux_surface_activity_frame(void) {
  unsigned bytes = var.bits_per_pixel / 8;
  if (force_present || !previous.screen || previous.width != screen.width ||
      previous.height != screen.height || panel_w % screen.width || panel_h % screen.height ||
      !bytes || bytes > 4) return false;
  struct ActivityScale scale = {panel_w/screen.width, panel_h/screen.height, bytes};
  wait_for_panel();
  activity_visit_pixels(present_activity_pixel, &scale);
  commit_panel(true);
  return true;
}
void linux_surface_frame(bool animation_only) {
  static bool first = true;
  static struct OrbMask mask;
  static bool mask_ready;
  uint64_t started = now();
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
                            LINUX_STATUS_HEIGHT,
                            0,
                            0, 0, 0, 0, 0,{0}};
  linux_orb_frame(&frame.orb);
  const uint32_t *layer =
      linux_layer_info(&frame.layer_pixels, &frame.layer_rgba);
  bool waking=force_present;
  if(force_present)animation_only=false;
  struct Region area=animation_only ? graphics_orb_damage(&previous,&frame)
                                    : graphics_damage(&previous,&frame,screen.pixels,layer);
  if(force_present){area=(struct Region){0,0,frame.dw,frame.dh};force_present=false;}
  if (!animation_only) mask_ready=false;
  if (!area.w || !area.h) return;
  frame.x=area.x; frame.y=area.y; frame.w=area.w; frame.h=area.h;
  struct OrbRaster raster;
  bool compact=animation_only && size==4 && graphics_orb_layout(&frame,&raster);
  if(compact && !mask_ready)mask_ready=graphics_orb_mask(&mask,&frame,screen.pixels,map_x,map_y);
  compact=compact && mask_ready;
  uint64_t submit_ms = profile_frames ? now() : 0;
  const uint32_t *pixels = graphics_device()
      ? graphics_frame(&frame, screen.pixels, layer, compact) : NULL;
  uint64_t blit_ms = profile_frames ? now() : 0;
  if(!pixels && frame.orb.span)desktop_invalidate();
  wait_for_panel();
  if(compact && pixels) {
    graphics_orb_blit(&mask,&frame,&raster,pixels,
                      panel+(size_t)var.yoffset*fix.line_length+var.xoffset*size,fix.line_length);
  } else for (unsigned y = area.y; y < area.y+area.h; y++) {
    uint8_t *line = panel + (size_t)(var.yoffset + y) * fix.line_length +
                    var.xoffset * size;
    if (pixels) {
      uint8_t *dest = line + area.x*size;
      const uint32_t *row = pixels + (size_t)(y-area.y)*area.w;
      if (size == 4) memcpy(dest, row, area.w * sizeof *row);
      else for (unsigned x = 0; x < area.w; x++)
        memcpy(dest + x*size, row+x, size);
      continue;
    }
    for (unsigned x = area.x; x < area.x+area.w; x++) {
      unsigned sx = angle % 180 ? map_y[y] : map_x[x],
               sy = angle % 180 ? map_x[x] : map_y[y];
      uint32_t c = linux_display_pixel(sx, sy);
      uint32_t v = channel(c >> 16, var.red) |
                   channel((c >> 8) & 255, var.green) |
                   channel(c & 255, var.blue) | channel(255, var.transp);
      memcpy(line + x * size, &v, size);
    }
  }
  if(!compact && size==4)present_edges(&frame);
  uint64_t pan_ms = profile_frames ? now() : 0;
  commit_panel(pixels && !first && !waking);
  if(first || waking)light_panel();
  if (first) {
    fprintf(stderr, "boot_splash_frames=%u\n", splash_frames);
    fprintf(stderr, "desktop_first_present_ms=%llu\n", (unsigned long long)now());
    first = false;
    webview_desktop_ready();
  }
  if (profile_frames) {
    uint64_t presented = now();
    fprintf(stderr, "present_ms=%llu at_ms=%llu damage_ms=%u gpu_ms=%u blit_ms=%u pan_ms=%u\n",
            (unsigned long long)(presented-started), (unsigned long long)presented,
            (unsigned)(submit_ms-started), (unsigned)(blit_ms-submit_ms),
            (unsigned)(pan_ms-blit_ms), (unsigned)(presented-pan_ms));
  }
}
int main(int argc, char **argv) {
  if (argc != 2)
    return 2;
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
  panel_w = angle % 180 ? var.yres : var.xres;
  panel_h = angle % 180 ? var.xres : var.yres;
  desktop_extent(panel_w, panel_h, access("/etc/tablet-board", F_OK) == 0,
                 &screen.width, &screen.height);
  if (screen.width < 800 || screen.height < 600)
    return 1;
  screen.stride = screen.width;
  screen.usable_mib = memory_pages(true) / 256;
  screen.pixels = calloc((size_t)screen.width * screen.height, 4);
  map_x = calloc(var.xres, sizeof *map_x);
  map_y = calloc(var.yres, sizeof *map_y);
  if (!screen.pixels || !map_x || !map_y)
    die("calloc");
  for (unsigned x = 0; x < var.xres; x++)
    map_x[x] = (uint64_t)(angle == 90 || angle == 180 ? var.xres - 1 - x : x) *
               (angle % 180 ? screen.height : screen.width) / var.xres;
  for (unsigned y = 0; y < var.yres; y++)
    map_y[y] = (uint64_t)(angle == 180 || angle == 270 ? var.yres - 1 - y : y) *
               (angle % 180 ? screen.width : screen.height) / var.yres;
  ioctl(fb, FBIOBLANK, FB_BLANK_UNBLANK);
  find_backlight();
  light_panel();
  const struct BootPanel target = {
      panel + (size_t)var.yoffset * fix.line_length + (size_t)var.xoffset * bytes,
      fix.line_length, var.xres, var.yres, bytes, (unsigned)angle,
      {var.red.offset, var.red.length}, {var.green.offset, var.green.length},
      {var.blue.offset, var.blue.length}, {var.transp.offset, var.transp.length}, present_splash};
  splash_mode = var;
  boot_splash_start(&target, now());
  pthread_t player;
  atomic_store(&preparing, true);
  bool started_player = pthread_create(&player, NULL, animate_during_setup, NULL) == 0;
  if ((var.bits_per_pixel == 16 || var.bits_per_pixel == 24 || var.bits_per_pixel == 32) &&
      var.red.length <= 8 && var.green.length <= 8 && var.blue.length <= 8 && var.transp.length <= 8 &&
      !var.red.msb_right && !var.green.msb_right && !var.blue.msb_right && !var.transp.msb_right)
    graphics_start(screen.width, screen.height, var.xres, var.yres);
  fprintf(stderr, "系統 TrueType 字型 %d 套\n",
          linux_font_load("/usr/share/fonts/agenticos"));
  update_inputs();
  if (fcntl(STDIN_FILENO, F_SETFL, fcntl(STDIN_FILENO, F_GETFL) | O_NONBLOCK) <
      0)
    die("socket");
  fprintf(stderr, "Linux 桌面 %u x %u；面板 %u x %u；旋轉 %d\n", screen.width,
          screen.height, panel_w, panel_h, angle);
  atomic_store(&preparing, false);
  if (started_player)
    pthread_join(player, NULL);
  desktop(&screen);
}
