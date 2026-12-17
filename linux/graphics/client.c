#define _GNU_SOURCE
#include "client.h"
#include "damage.h"
#include "orb-raster.h"
#include "pixels.h"
#include "../media/video-frame.h"
#include "../webview/dma-frame.h"
#include <errno.h>
#include <fcntl.h>
#include <linux/magic.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/vfs.h>
#include <sys/wait.h>
#include <unistd.h>
static int connection = -1;
static pid_t child = -1;
static uint8_t *shared;
/* 只保留最近一次成功提交的完整面板輸入。共享區另作他用前一律失效。 */
static struct {
  const uint32_t *pixels;
  unsigned width, height;
} panel_input;
static size_t capacity;
static bool transfer_used, transfer_released;
static int tmpfs_transfer = -1;
static uint64_t transfer_deadline;
static char name[256];
static enum GraphicsDeviceKind device_kind;
static bool supports_tiles, supports_batch, supports_edges, supports_batch_edges, supports_batch_shared, supports_layer_range;
static bool supports_large_batch;
static bool supports_color_filters, supports_voice_ribbon;
static bool supports_warmth, supports_exact_source, supports_packed_output;
static bool supports_theme_effects, supports_theme_glass;
static bool supports_theme_wallpaper, supports_theme_share;
static bool supports_dma, dma_active, supports_scanout, supports_scanout_batch, supports_scanout_patches, supports_scanout_shared;
static bool supports_video, supports_video_effects;
static bool supports_wallpaper_upload, supports_wallpaper_share, supports_dma_panel;
static bool prefer_immediate_reply;
enum { STARTUP_TIMEOUT_MS = 5000, BOARD_STARTUP_TIMEOUT_MS = 20000 };
enum { BOARD_WORKER, NVIDIA_WORKER, GNU_WORKER, MUSL_WORKER };
/* 板級啟動器由安裝流程依硬體選取並驗證。 */
static const struct { const char *path; unsigned startup_ms; } workers[] = {
    /* Adreno 506 首次編譯合成管線約需九秒，等候期間桌面可先以軟體繪製。 */
    [BOARD_WORKER] = {"/opt/agenticos/graphics/board-vulkan", BOARD_STARTUP_TIMEOUT_MS},
    [NVIDIA_WORKER] = {"/opt/agenticos/graphics/vulkan-nvidia", STARTUP_TIMEOUT_MS},
    [GNU_WORKER] = {"/opt/agenticos/graphics/vulkan-gnu", STARTUP_TIMEOUT_MS},
    [MUSL_WORKER] = {"/opt/agenticos/graphics/vulkan-musl", STARTUP_TIMEOUT_MS},
};
enum { WORKERS = sizeof workers / sizeof *workers, GPU_ATTEMPTS = 3 };
static pid_t retired[GPU_ATTEMPTS * WORKERS];
static unsigned next_worker;
static char preferred_pci[16], display_pci[16];
static int startup_memory = -1;
static uint64_t startup_deadline, recovery_at, ready_since;
static unsigned recovery_attempts;
static bool manual_retry;
static bool worker_lost;
static struct { unsigned sw, sh, dw, dh; } frame_extent;
enum { RECOVERY_STABLE_MS = 30000 };
static const unsigned recovery_delays[] = {1000, 5000, 30000};
struct ByteRange { size_t start, end; };
static struct ByteRange retained, recent, keep;
static unsigned recent_requests;
static struct GraphicsTransfer transfer_totals;
enum { TRANSFER_WINDOW = 60 };
enum { GLASS_CACHE_ENTRY_BYTES = 512 * 1024 };
static struct GlassCacheEntry {
  uint32_t *pixels;
  size_t allocation;
  struct Region area;
  unsigned tint;
  uint8_t opacity;
  bool refract, ready;
} glass_cache[2];
static unsigned glass_recent;

struct GraphicsTransfer graphics_transfer_totals(void) { return transfer_totals; }

static void count_transfer(size_t input, size_t output) {
  ++transfer_totals.requests;
  transfer_totals.input_bytes += input;
  transfer_totals.output_bytes += output;
}

static void include_range(struct ByteRange *total, struct ByteRange range) {
  if (!total->end || range.start < total->start) total->start = range.start;
  if (range.end > total->end) total->end = range.end;
}

static void mark_transfer(struct ByteRange used) {
  transfer_used = true;
  transfer_deadline = 0;
  if (tmpfs_transfer < 0) return;
  include_range(&retained, used);
  include_range(&recent, used);
  if (keep.end) include_range(&keep, used);
  if (recent_requests < TRANSFER_WINDOW) recent_requests++;
}

/* 單次提交只會使用一段連續範圍。光球的輸入來自 GPU 常數，只有輸出會碰到共享頁。 */
static void record_transfer(const struct GraphicsRequest *r, size_t input, size_t rejected_edges_end) {
  const struct FrameSpec *f = &r->frame;
  size_t pixels = r->op == GFX_SCENE ? (size_t)f->dw * f->dh : (size_t)f->w * f->h;
  size_t start = 0;
  if (r->op == GFX_ORB_RASTER) {
    struct OrbRaster raster;
    pixels = graphics_orb_layout(f, &raster) ? graphics_orb_samples(&raster) : (size_t)f->dw * f->dh;
    start = input;
  }
  size_t output = r->op == GFX_DMA_PANEL ? 0 : pixels * graphics_output_pixel_bytes(f->layer_rgba);
  size_t end = input + output;
  count_transfer(input, output);
  mark_transfer((struct ByteRange){start, end > rejected_edges_end ? end : rejected_edges_end});
}

static void trim_transfer_window(void) {
  const size_t batch = 1024 * 1024;
  if (recent_requests == TRANSFER_WINDOW) {
    size_t total = retained.end - retained.start, used = recent.end - recent.start;
    if (!keep.end && used <= total / 2 && total - used >= batch) keep = recent;
    recent = (struct ByteRange){0};
    recent_requests = 0;
  }
  if (!keep.end) return;
  panel_input.pixels = NULL;
  /* 每次主迴圈最多回收 1 MiB，保留這段期間新提交的區域。 */
  size_t page = (size_t)getpagesize();
  size_t end = (retained.end + page - 1) / page * page;
  size_t start = (keep.end + page - 1) / page * page;
  if (start < end) {
    if (end - start > batch) start = end - batch;
    if (!madvise(shared + start, end - start, MADV_REMOVE)) {
      retained.end = start;
      transfer_released = true;
      return;
    }
  } else {
    start = retained.start / page * page;
    end = keep.start / page * page;
    if (end > start) {
      if (end - start > batch) end = start + batch;
      if (!madvise(shared + start, end - start, MADV_REMOVE)) {
        retained.start = end;
        return;
      }
    }
  }
  keep = (struct ByteRange){0};
}

static void release_glass_cache(void) {
  for (unsigned i = 0; i < sizeof glass_cache / sizeof *glass_cache; ++i) {
    free(glass_cache[i].pixels);
    glass_cache[i] = (struct GlassCacheEntry){0};
  }
  glass_recent = 0;
}

/* 呼叫端已複製最後一次提交的結果。下一次提交會完整寫入它需要的資料。 */
void graphics_release_transfer(void) {
  panel_input.pixels = NULL;
  release_glass_cache();
  if (!transfer_used) return;
  if (madvise(shared, capacity, MADV_REMOVE) == 0)
    transfer_released = tmpfs_transfer >= 0;
  else
    madvise(shared, capacity, MADV_DONTNEED);
  transfer_used = false;
  transfer_deadline = 0;
  retained = recent = keep = (struct ByteRange){0};
  recent_requests = 0;
}
static pid_t reap_worker(pid_t pid, int flags) {
  pid_t result;
  do {
    result = waitpid(pid, NULL, flags);
  } while (result < 0 && errno == EINTR);
  return result;
}
static void reap_retired(void) {
  for (unsigned i = 0; i < sizeof retired / sizeof *retired; ++i)
    if (retired[i] > 0 && reap_worker(retired[i], WNOHANG) != 0) retired[i] = 0;
}
void graphics_idle(uint64_t now_ms) {
  reap_retired();
  if (!transfer_used) return;
  if (!transfer_deadline) transfer_deadline = now_ms + 2000;
  else if (now_ms >= transfer_deadline) graphics_release_transfer();
  if (recent_requests == TRANSFER_WINDOW || keep.end) trim_transfer_window();
}
static bool receive(void *dest, size_t size, int ms) {
  /* 內嵌服務常在 send 返回前就已回覆，非同步 GPU 工作仍須等候。 */
  if (prefer_immediate_reply) {
    ssize_t bytes = recv(connection, dest, size, MSG_DONTWAIT);
    if (bytes >= 0) return bytes == (ssize_t)size;
    if (errno != EAGAIN && errno != EINTR) return false;
  }
  struct pollfd p = {connection, POLLIN, 0};
  int ready;
  do {
    ready = poll(&p, 1, ms);
  } while (ready < 0 && errno == EINTR);
  return ready > 0 && recv(connection, dest, size, 0) == (ssize_t)size;
}
static void stop_worker(void) {
  if (connection >= 0) {
    close(connection);
    connection = -1;
  }
  if (child > 0) {
    kill(child, SIGKILL);
    /* 驅動可能仍等候核心，後續迴圈再回收子程序。 */
    if (!reap_worker(child, WNOHANG)) retired[next_worker - 1] = child;
    child = -1;
  }
}
static void close_service(void) {
  panel_input.pixels = NULL;
  stop_worker();
  reap_retired();
  release_glass_cache();
  if (startup_memory >= 0) close(startup_memory);
  startup_memory = -1;
  if (shared) {
    munmap(shared, capacity);
    shared = NULL;
  }
  if (tmpfs_transfer >= 0) close(tmpfs_transfer);
  tmpfs_transfer = -1;
  transfer_released = false;
  name[0] = 0;
  device_kind = GFX_DEVICE_UNKNOWN;
  supports_tiles = supports_batch = supports_edges = supports_color_filters = false;
  supports_batch_edges = false;
  supports_batch_shared = false;
  supports_large_batch = false;
  supports_layer_range = false;
  supports_voice_ribbon = supports_warmth = supports_exact_source = false;
  supports_theme_effects = false;
  supports_theme_glass = false;
  supports_theme_wallpaper = supports_theme_share = false;
  supports_packed_output = false;
  supports_dma = dma_active = false;
  supports_wallpaper_upload = supports_wallpaper_share = false;
  supports_scanout = supports_scanout_batch = supports_scanout_patches = supports_scanout_shared = supports_dma_panel = false;
  transfer_used = false;
  transfer_deadline = 0;
  retained = recent = keep = (struct ByteRange){0};
  recent_requests = 0;
}
void graphics_stop(void) {
  close_service();
  worker_lost = manual_retry = false;
  recovery_at = ready_since = 0;
  recovery_attempts = 0;
}
const char *graphics_device(void) { return name[0] ? name : NULL; }
bool graphics_gpu_fallback(void) {
  return graphics_device() && (next_worker-1)/WORKERS > (preferred_pci[0] ? 0u : display_pci[0] ? 1u : 2u);
}
enum GraphicsState graphics_state(void) {
  if (graphics_device()) return GFX_STATE_VULKAN;
  if (graphics_starting()) return GFX_STATE_STARTING;
  if (worker_lost || recovery_at) return GFX_STATE_RETRY;
  return GFX_STATE_SOFTWARE;
}
enum GraphicsDeviceKind graphics_device_kind(void) { return device_kind; }
bool graphics_supports_tiles(void) { return connection >= 0 && supports_tiles; }
bool graphics_supports_dma(void) { return connection >= 0 && supports_dma; }
bool graphics_supports_dma_panel(void) { return connection >= 0 && supports_dma_panel; }
bool graphics_supports_video(void) { return graphics_supports_dma() && supports_video; }
bool graphics_supports_wallpaper_upload(void) { return connection >= 0 && supports_wallpaper_upload; }
bool graphics_supports_theme_share(void) {
  return supports_theme_share && supports_theme_wallpaper && graphics_supports_wallpaper_share();
}
bool graphics_supports_wallpaper_share(void) { return graphics_supports_wallpaper_upload() && supports_wallpaper_share; }
bool graphics_supports_video_effects(void) {
  return graphics_supports_wallpaper_upload() || (graphics_supports_video() && supports_video_effects);
}
bool graphics_supports_scanout(void) { return connection >= 0 && supports_scanout; }
bool graphics_dma_active(void) { return connection >= 0 && dma_active; }
bool graphics_supports_packed_output(void) { return connection >= 0 && supports_packed_output; }
bool graphics_supports_color_filters(void) { return connection >= 0 && supports_color_filters; }
bool graphics_supports_warmth(void) { return connection >= 0 && supports_warmth; }
bool graphics_supports_voice_ribbon(void) { return connection >= 0 && supports_voice_ribbon; }
static void launch(char *const args[], int socket, int memory) {
  if (prctl(PR_SET_PDEATHSIG, SIGTERM) || getppid() == 1)
    _exit(2);
  int nullfd = open("/dev/null", O_RDWR);
  if (nullfd < 0 || dup2(nullfd, 0) < 0 || dup2(nullfd, 1) < 0)
    _exit(2);
  if (nullfd > 2)
    close(nullfd);
  if (fcntl(socket, F_SETFD, 0) || fcntl(memory, F_SETFD, 0))
    _exit(2);
  char *env[] = {"PATH=/usr/bin:/bin", NULL, NULL, NULL};
  struct statfs fs;
  const char *cache = "/run/.agenticos-cache/root";
  if (!statfs(cache, &fs) && fs.f_type == TMPFS_MAGIC && fs.f_bavail * fs.f_bsize >= 8ULL * 1024 * 1024 &&
      !access(cache, W_OK | X_OK)) {
    env[1] = "MESA_SHADER_CACHE_DIR=/run/.agenticos-cache/root";
    env[2] = "MESA_SHADER_CACHE_MAX_SIZE=8M";
  }
  execve(args[0], args, env);
  _exit(127);
}
static bool launch_worker(const char *path, int memory, const char *pci) {
  if (access(path, X_OK))
    return false;
  int sockets[2];
  if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sockets))
    return false;
  char a[24], b[24];
  snprintf(a, sizeof a, "%d", sockets[1]);
  snprintf(b, sizeof b, "%d", memory);
  char *args[] = {(char *)path, "--serve", a, b, (char *)pci, NULL};
  child = fork();
  if (!child) {
    close(sockets[0]);
    launch(args, sockets[1], memory);
  }
  close(sockets[1]);
  if (child < 0) {
    close(sockets[0]);
    return false;
  }
  connection = sockets[0];
  return true;
}
static bool accept_worker(const struct GraphicsReply *reply) {
  if ((reply->abi != GRAPHICS_ABI && reply->abi != 6) || reply->status || !reply->device[0])
    return false;
  supports_tiles = reply->abi == GRAPHICS_ABI;
  supports_packed_output = supports_tiles && !reply->device[GFX_PACKED_OUTPUT_BYTE-1] &&
      (unsigned char)reply->device[GFX_PACKED_OUTPUT_BYTE] == GFX_EXTENSION_PACKED_OUTPUT;
  supports_theme_effects = supports_tiles && !reply->device[GFX_THEME_EFFECTS_BYTE-1] &&
      (unsigned char)reply->device[GFX_THEME_EFFECTS_BYTE] == GFX_EXTENSION_THEME_EFFECTS;
  supports_theme_glass = supports_theme_effects && !reply->device[GFX_THEME_GLASS_BYTE-1] &&
      (unsigned char)reply->device[GFX_THEME_GLASS_BYTE] == GFX_EXTENSION_THEME_GLASS;
  supports_theme_wallpaper = !reply->device[GFX_THEME_ART_BYTE-1] &&
      (unsigned char)reply->device[GFX_THEME_ART_BYTE] == GFX_EXTENSION_THEME_ART &&
      !reply->device[GFX_THEME_WALLPAPER_BYTE-1] &&
      (unsigned char)reply->device[GFX_THEME_WALLPAPER_BYTE] == GFX_EXTENSION_THEME_WALLPAPER;
  supports_exact_source = supports_tiles && !reply->device[GFX_EXACT_SOURCE_BYTE-1] &&
      (unsigned char)reply->device[GFX_EXACT_SOURCE_BYTE] == GFX_EXTENSION_EXACT_SOURCE;
  unsigned caps = (unsigned char)reply->device[GFX_CAPABILITIES_BYTE];
  supports_batch = supports_tiles && (caps & GFX_CAP_UI_BATCH);
  supports_large_batch = supports_batch && !reply->device[GFX_LARGE_BATCH_BYTE-1] &&
      (unsigned char)reply->device[GFX_LARGE_BATCH_BYTE] == GFX_EXTENSION_LARGE_BATCH;
  supports_edges = supports_tiles && (caps & GFX_CAP_EDGE_PATCHES);
  supports_batch_edges = supports_batch && supports_edges && !reply->device[GFX_BATCH_EDGES_BYTE-1] &&
      (unsigned char)reply->device[GFX_BATCH_EDGES_BYTE] == GFX_EXTENSION_BATCH_EDGES;
  supports_batch_shared = supports_batch && !reply->device[GFX_BATCH_SHARED_BYTE-1] &&
      (unsigned char)reply->device[GFX_BATCH_SHARED_BYTE] == GFX_EXTENSION_BATCH_SHARED;
  supports_layer_range = supports_tiles && !reply->device[GFX_LAYER_RANGE_BYTE-1] &&
      (unsigned char)reply->device[GFX_LAYER_RANGE_BYTE] == GFX_EXTENSION_LAYER_RANGE;
  supports_color_filters = (caps & GFX_CAP_COLOR_FILTERS) != 0;
  supports_warmth = supports_tiles && !reply->device[GFX_EXTENSIONS_BYTE-1] &&
                    (unsigned char)reply->device[GFX_EXTENSIONS_BYTE] == GFX_EXTENSION_WARMTH;
  supports_voice_ribbon = supports_tiles && (caps & GFX_CAP_VOICE_RIBBON);
  supports_dma = supports_tiles && !reply->device[GFX_DMA_BYTE-1] &&
                 (unsigned char)reply->device[GFX_DMA_BYTE] == GFX_EXTENSION_DMA;
  supports_video = supports_dma && !reply->device[GFX_VIDEO_BYTE-1] &&
                   (unsigned char)reply->device[GFX_VIDEO_BYTE] == GFX_EXTENSION_VIDEO;
  supports_video_effects = supports_video && !reply->device[GFX_VIDEO_EFFECTS_BYTE-1] &&
                           (unsigned char)reply->device[GFX_VIDEO_EFFECTS_BYTE] == GFX_EXTENSION_VIDEO_EFFECTS;
  supports_wallpaper_upload = supports_tiles && !reply->device[GFX_WALLPAPER_UPLOAD_BYTE-1] &&
    (unsigned char)reply->device[GFX_WALLPAPER_UPLOAD_BYTE] == GFX_EXTENSION_WALLPAPER_UPLOAD;
  supports_wallpaper_share = !reply->device[GFX_WALLPAPER_SHARE_BYTE-1] &&
    (unsigned char)reply->device[GFX_WALLPAPER_SHARE_BYTE] == GFX_EXTENSION_WALLPAPER_SHARE;
  supports_theme_share = !reply->device[GFX_THEME_SHARE_BYTE-1] &&
    (unsigned char)reply->device[GFX_THEME_SHARE_BYTE] == GFX_EXTENSION_THEME_SHARE;
  supports_dma_panel = supports_wallpaper_upload && !reply->device[GFX_DMA_PANEL_BYTE-1] &&
    (unsigned char)reply->device[GFX_DMA_PANEL_BYTE] == GFX_EXTENSION_DMA_PANEL;
  supports_scanout = supports_tiles && !reply->device[GFX_SCANOUT_BYTE-1] &&
                     (unsigned char)reply->device[GFX_SCANOUT_BYTE] == GFX_EXTENSION_SCANOUT;
  supports_scanout_batch = supports_scanout && !reply->device[GFX_SCANOUT_BATCH_BYTE-1] &&
                     (unsigned char)reply->device[GFX_SCANOUT_BATCH_BYTE] == GFX_EXTENSION_SCANOUT_BATCH;
  supports_scanout_shared = supports_scanout_batch && !reply->device[GFX_SCANOUT_SHARED_BYTE-1] &&
                     (unsigned char)reply->device[GFX_SCANOUT_SHARED_BYTE] == GFX_EXTENSION_SCANOUT_SHARED;
  supports_scanout_patches = supports_scanout_batch && !reply->device[GFX_SCANOUT_PATCH_BYTE-1] &&
                     (unsigned char)reply->device[GFX_SCANOUT_PATCH_BYTE] == GFX_EXTENSION_SCANOUT_PATCH;
  unsigned kind = (caps >> GFX_DEVICE_KIND_SHIFT) & GFX_DEVICE_KIND_MASK;
  device_kind = supports_tiles && (caps & GFX_CAP_DEVICE_KIND) && kind <= GFX_DEVICE_CPU ?
                (enum GraphicsDeviceKind)kind : GFX_DEVICE_UNKNOWN;
  snprintf(name, sizeof name, "%.*s", (int)sizeof name - 1, reply->device);
  return true;
}
static bool try_worker(uint64_t now_ms) {
  while (next_worker < GPU_ATTEMPTS * WORKERS) {
    unsigned attempt = next_worker++, index = attempt % WORKERS;
    unsigned pass = attempt / WORKERS;
    const char *pci = pass == 0 ? preferred_pci : pass == 1 ? display_pci : NULL;
    if (pci && (!*pci || (pass == 1 && !strcmp(pci, preferred_pci)) || index == BOARD_WORKER)) continue;
    if (!pci && index == NVIDIA_WORKER) continue;
    if (!retired[attempt] && launch_worker(workers[index].path, startup_memory, pci)) {
      startup_deadline = now_ms + workers[index].startup_ms;
      return true;
    }
  }
  close_service();
  return false;
}
static bool start_service(uint64_t now_ms) {
  int fd = memfd_create("agenticos-frame", MFD_CLOEXEC);
  if (fd < 0) {
    char file[] = "/run/agenticos-frame.XXXXXX";
    fd = mkostemp(file, O_CLOEXEC);
    if (fd < 0) return false;
    unlink(file);
  }
  size_t source = (size_t)frame_extent.sw * frame_extent.sh * 4;
  if (source < GFX_MAX_VERTICES * sizeof(struct Vertex))
    source = GFX_MAX_VERTICES * sizeof(struct Vertex);
  capacity = 2 * source + (size_t)frame_extent.dw * frame_extent.dh * 4;
  if (ftruncate(fd, capacity)) {
    close(fd);
    return false;
  }
  void *p = mmap(NULL, capacity, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  if (p == MAP_FAILED) {
    close(fd);
    return false;
  }
  shared = p;
  startup_memory = fd;
  next_worker = 0;
  reap_retired();
  if (!try_worker(now_ms)) return false;
  static bool registered;
  if (!registered) registered = atexit(graphics_stop) == 0;
  return true;
}
bool graphics_start(unsigned sw, unsigned sh, unsigned dw, unsigned dh, uint64_t now_ms) {
  if (shared || !graphics_extent(sw, sh) || !graphics_extent(dw, dh))
    return false;
  graphics_stop();
  const char *immediate = getenv("AGENTICOS_GRAPHICS_TRY_RECEIVE");
  prefer_immediate_reply = immediate && !strcmp(immediate, "1");
  frame_extent.sw = sw;
  frame_extent.sh = sh;
  frame_extent.dw = dw;
  frame_extent.dh = dh;
  return start_service(now_ms);
}
void graphics_gpu_preference(const char *selected, const char *display) {
  snprintf(preferred_pci, sizeof preferred_pci, "%s", selected ? selected : "");
  snprintf(display_pci, sizeof display_pci, "%s", display ? display : "");
}
void graphics_restart(uint64_t now_ms) {
  graphics_stop();
  if (frame_extent.sw) start_service(now_ms);
}
bool graphics_can_retry(void) {
  return frame_extent.sw && !graphics_device() && !graphics_starting();
}
bool graphics_retry_failed(void) {
  return manual_retry && graphics_state() == GFX_STATE_SOFTWARE;
}
enum GraphicsRetry graphics_retry(uint64_t now_ms) {
  if (graphics_device()) return GFX_RETRY_ACTIVE;
  if (graphics_starting()) return GFX_RETRY_STARTING;
  if (!graphics_can_retry()) return GFX_RETRY_UNAVAILABLE;
  graphics_stop();
  manual_retry = true;
  return start_service(now_ms) ? GFX_RETRY_STARTED : GFX_RETRY_UNAVAILABLE;
}
bool graphics_starting(void) { return startup_memory >= 0; }
int graphics_event_fd(void) { return connection; }
unsigned graphics_event_wait(uint64_t now_ms, unsigned idle_ms, bool active) {
  if (worker_lost) return 0;
  uint64_t deadline = graphics_starting() ? startup_deadline : active ? recovery_at : 0;
  if (!deadline) return idle_ms;
  if (now_ms >= deadline) return 0;
  uint64_t remaining = deadline - now_ms;
  return remaining < idle_ms ? (unsigned)remaining : idle_ms;
}
static bool poll_startup(uint64_t now_ms, short events) {
  if (!(events & (POLLERR | POLLHUP | POLLNVAL))) {
    if (events & POLLIN) {
      struct GraphicsReply reply;
      ssize_t size = recv(connection, &reply, sizeof reply, MSG_DONTWAIT | MSG_TRUNC);
      if (size == sizeof reply && accept_worker(&reply)) {
        struct statfs fs;
        if (fstatfs(startup_memory, &fs) == 0 && fs.f_type == TMPFS_MAGIC)
          tmpfs_transfer = startup_memory;
        else
          close(startup_memory);
        startup_memory = -1;
        ready_since = now_ms;
        manual_retry = false;
        fprintf(stderr, "Vulkan 合成器 %s\n", name);
        return true;
      }
      if (size < 0 && (errno == EINTR || errno == EAGAIN) && now_ms < startup_deadline)
        return false;
    } else if (now_ms < startup_deadline) {
      return false;
    }
  }
  stop_worker();
  return !try_worker(now_ms);
}

static void transfer_failed(void) {
  fprintf(stderr, "Vulkan 合成器失去回應，已切換至軟體畫面\n");
  close_service();
  worker_lost = true;
}
int graphics_scanout_allocate(unsigned slot,unsigned width,unsigned height,struct GraphicsScanout *reply) {
  if (!graphics_supports_scanout() || slot >= GFX_SCANOUT_SLOTS || !graphics_extent(width,height)) return -1;
  struct GraphicsRequest request = {.op=GFX_SCANOUT_ALLOCATE,.count=slot,.frame={.dw=width,.dh=height}};
  struct pollfd wait = {connection,POLLIN,0};
  int fd = -1, ready = -1;
  if (send(connection,&request,sizeof request,MSG_NOSIGNAL) == sizeof request)
    do { ready = poll(&wait,1,4000); } while (ready < 0 && errno == EINTR);
  if (ready <= 0 || dma_recv_fd(connection,reply,sizeof *reply,MSG_DONTWAIT,&fd) != sizeof *reply) {
    if (fd >= 0) close(fd);
    transfer_failed();
    return -1;
  }
  if (reply->status == GFX_OK && fd >= 0) return fd;
  if (fd >= 0) close(fd);
  return -1;
}

void graphics_scanout_release(void) {
  if (!graphics_supports_scanout()) return;
  struct GraphicsRequest request = {.op=GFX_SCANOUT_RELEASE};
  uint32_t status;
  if (send(connection,&request,sizeof request,MSG_NOSIGNAL) != sizeof request ||
      !receive(&status,sizeof status,4000) || status != GFX_OK) transfer_failed();
}
bool graphics_import_dma(const struct DmaFrame *frame,int fd) {
  if (!graphics_supports_dma() || !dma_frame_valid(frame)) return false;
  struct { struct GraphicsRequest request; struct DmaFrame metadata; } packet = {
      .request={.op=GFX_DMA_IMPORT},.metadata=*frame};
  struct iovec part = {&packet,sizeof packet};
  uint32_t status;
  if (dma_send_fd(connection,&part,1,fd,0) != sizeof packet ||
      !receive(&status,sizeof status,4000) || status == GFX_ERROR) {
    transfer_failed();
    return false;
  }
  if (status != GFX_OK) return false;
  dma_active = true;
  return true;
}
int graphics_allocate_video(struct VideoMemory *memory) {
  if (!graphics_supports_video() || graphics_dma_active()) return -1;
  struct GraphicsRequest request = {.op=GFX_VIDEO_ALLOCATE};
  struct pollfd wait = {connection,POLLIN,0};
  int fd = -1, ready = -1;
  if (send(connection,&request,sizeof request,MSG_NOSIGNAL) == sizeof request)
    do { ready = poll(&wait,1,4000); } while (ready < 0 && errno == EINTR);
  if (ready <= 0 || dma_recv_fd(connection,memory,sizeof *memory,MSG_DONTWAIT,&fd) != sizeof *memory) {
    if (fd >= 0) close(fd);
    transfer_failed();
    return -1;
  }
  if (fd >= 0 && memory->status == GFX_OK) {
    dma_active = true; /* 未收到第一幀時，仍須能釋放 CUDA 共用顯存。 */
    return fd;
  }
  if (fd >= 0) close(fd);
  return -1;
}
bool graphics_import_video(const struct VideoFrame *frame,int fd) {
  if (!graphics_supports_video() || !video_frame_valid(frame)) return false;
  struct { struct GraphicsRequest request; struct VideoFrame video; } packet = {
      .request={.op=GFX_VIDEO_IMPORT},.video=*frame};
  struct iovec part = {&packet,sizeof packet};
  ssize_t sent = fd >= 0 ? dma_send_fd(connection,&part,1,fd,0) :
                          send(connection,&packet,sizeof packet,MSG_NOSIGNAL);
  uint32_t status;
  if (sent != sizeof packet || !receive(&status,sizeof status,4000) || status == GFX_ERROR) {
    transfer_failed();
    return false;
  }
  if (status != GFX_OK) return false;
  dma_active = true;
  return true;
}
static bool submit_wallpaper(struct GraphicsRequest request) {
  uint32_t status;
  if (send(connection,&request,sizeof request,MSG_NOSIGNAL) != sizeof request ||
      !receive(&status,sizeof status,4000) || status == GFX_ERROR) {
    transfer_failed();
    return false;
  }
  if (status != GFX_OK) return false;
  dma_active = true;
  return true;
}
bool graphics_share_wallpaper(unsigned w,unsigned h,unsigned ticket) {
  return graphics_supports_wallpaper_share() &&
         submit_wallpaper((struct GraphicsRequest){.op=GFX_WALLPAPER_SHARE,.frame={.sw=w,.sh=h,.x=ticket}});
}
bool graphics_upload_wallpaper(const uint32_t *pixels,unsigned w,unsigned h,unsigned first,unsigned length) {
  size_t bytes = (size_t)length*sizeof *pixels;
  if (!graphics_supports_wallpaper_upload() || bytes > capacity) return false;
  panel_input.pixels = NULL;
  memcpy(shared,pixels,bytes);
  if (!submit_wallpaper((struct GraphicsRequest){.op=GFX_WALLPAPER_UPLOAD,.frame={.sw=w,.sh=h,.x=first,.w=length}}))
    return false;
  count_transfer(bytes,0);
  mark_transfer((struct ByteRange){0,bytes});
  return true;
}
bool graphics_set_video_effects(const struct GraphicsVideoEffect *effects,unsigned count,
                                const uint32_t *pixels,unsigned words,unsigned outputs) {
  if (!graphics_supports_video_effects() || !graphics_dma_active() || count > GFX_VIDEO_EFFECT_MAX ||
      words > GFX_VIDEO_EFFECT_WORDS || outputs > GFX_VIDEO_EFFECT_WORDS) return false;
  const size_t header = count*sizeof *effects, bytes = words*sizeof *pixels;
  if (header+bytes > capacity) return false;
  panel_input.pixels = NULL;
  if (header) memcpy(shared,effects,header);
  if (bytes) memcpy(shared+header,pixels,bytes);
  struct GraphicsRequest request = {.op=GFX_VIDEO_EFFECTS,.count=count,.frame={.sw=words,.sh=outputs}};
  uint32_t status;
  if (send(connection,&request,sizeof request,MSG_NOSIGNAL) != sizeof request ||
      !receive(&status,sizeof status,4000) || status == GFX_ERROR) {
    transfer_failed();
    return false;
  }
  if (status != GFX_OK) return false;
  count_transfer(header+bytes,0);
  if (header+bytes) mark_transfer((struct ByteRange){0,header+bytes});
  return true;
}
void graphics_release_dma(void) {
  panel_input.pixels = NULL;
  if (!graphics_dma_active()) return;
  struct GraphicsRequest request = {.op=GFX_DMA_RELEASE};
  uint32_t status;
  if (send(connection,&request,sizeof request,MSG_NOSIGNAL) != sizeof request ||
      !receive(&status,sizeof status,4000) || status != GFX_OK) transfer_failed();
  dma_active = false;
}
static void schedule_recovery(uint64_t now_ms) {
  if (recovery_attempts < sizeof recovery_delays / sizeof *recovery_delays)
    recovery_at = now_ms + recovery_delays[recovery_attempts];
}
bool graphics_event_poll(uint64_t now_ms, short events, bool active) {
  /* 就緒後的回覆由提交端接收。閒置時的錯誤、斷線或多餘資料都需要重建連線。 */
  if (graphics_device() && (events & (POLLIN | POLLERR | POLLHUP | POLLNVAL)))
    transfer_failed();
  if (worker_lost) {
    worker_lost = false;
    if (now_ms - ready_since >= RECOVERY_STABLE_MS) recovery_attempts = 0;
    schedule_recovery(now_ms);
    return true;
  }
  if (graphics_starting()) {
    if (!poll_startup(now_ms, events)) return false;
    if (!graphics_device() && recovery_attempts) schedule_recovery(now_ms);
    return true;
  }
  if (active && recovery_at && now_ms >= recovery_at) {
    recovery_at = 0;
    recovery_attempts++;
    if (start_service(now_ms)) return true;
    schedule_recovery(now_ms);
    return true;
  }
  return false;
}
static void copy_layer_border(const uint32_t *row, unsigned width, unsigned left,
                              unsigned right, uint32_t *dest) {
  if (left) memcpy(dest, row, left * sizeof *dest);
  if (right < width) memcpy(dest + right, row + right, (width - right) * sizeof *dest);
}

static void copy_layer_span(const struct FrameSpec *f, const uint32_t *row, unsigned width,
                            unsigned left, unsigned right, const uint32_t *colors, uint32_t *dest) {
  copy_layer_border(row, width, left, right, dest);
  if (f->layer_rgba & GFX_LAYER_RGBA) {
    for (unsigned x = left; x < right; ++x) dest[x] = __builtin_bswap32(colors[x - left]) >> 8;
  } else {
    for (unsigned x = left; x < right; ++x) dest[x] = colors[x - left] & 0xffffffu;
  }
}

static void copy_ordered_layer_span(const struct FrameSpec *f, const uint32_t *row, unsigned width,
                                    unsigned left, unsigned right, const uint32_t *layer, uint32_t *dest) {
  copy_layer_border(row, width, left, right, dest);
  if (f->layer_rgba & GFX_LAYER_RGBA) {
    for (unsigned x = left; x < right; ++x)
      dest[x] = __builtin_bswap32(layer[row[x] - GFX_LAYER_TAG]) >> 8;
  } else {
    for (unsigned x = left; x < right; ++x)
      dest[x] = layer[row[x] - GFX_LAYER_TAG] & 0xffffffu;
  }
}

/* 重用變更比對已驗證的常見列，並裁掉目前圖層範圍外的索引。 */
static bool copy_known_layer_row(const struct FrameSpec *f, const struct Region *tile,
                                 const struct LayerRow *known, const uint32_t *row,
                                 const uint32_t *layer, uint32_t *dest) {
  unsigned end = tile->x + tile->w;
  if (tile->x < known->right && end > known->left && known->first_index < f->layer_pixels) {
    if (!known->ordered) return false;
    unsigned left = tile->x > known->left ? tile->x : known->left;
    unsigned right = end < known->right ? end : known->right;
    if (known->sequential) {
      unsigned valid = known->left + f->layer_pixels - known->first_index;
      if (right > valid) right = valid;
      if (left < right) {
        unsigned index = known->first_index + left - known->left;
        copy_layer_span(f, row, tile->w, left - tile->x, right - tile->x, layer + index, dest);
        return true;
      }
    } else {
      left -= tile->x;
      right -= tile->x;
      if (left < right && row[right - 1] - GFX_LAYER_TAG >= f->layer_pixels)
        right = layer_lower_bound(row, left, right, f->layer_pixels);
      if (left < right) {
        copy_ordered_layer_span(f, row, tile->w, left, right, layer, dest);
        return true;
      }
    }
  }
  memcpy(dest, row, tile->w * sizeof *dest);
  return true;
}

/* 視窗中的相鄰畫素通常連續引用圖層。核對整列才可順序讀取及轉色。 */
static void copy_layer_row(const struct FrameSpec *f, const uint32_t *row, unsigned width,
                           const uint32_t *layer, uint32_t *dest) {
  unsigned left = 0, right = width;
  if (width >= 16) {
    if (row[0] - GFX_LAYER_TAG >= f->layer_pixels)
      left = layer_prefix(row, width, f->layer_pixels);
    if (left == width) {
      memcpy(dest, row, width * sizeof *dest);
      return;
    }
    if (row[width - 1] - GFX_LAYER_TAG >= f->layer_pixels)
      right = layer_end(row, left, width, f->layer_pixels);
    uint32_t index = row[left] - GFX_LAYER_TAG;
    unsigned span = right - left;
    if (span >= 16 && span <= f->layer_pixels - index && sequential_layer_refs(row + left, span)) {
      copy_layer_span(f, row, width, left, right, layer + index, dest);
      return;
    }
    /* 兩端已確認不含圖層。混合索引只需逐像素解析中間的範圍。 */
    if (left < 16) left = 0;
    if (width - right < 16) right = width;
    copy_layer_border(row, width, left, right, dest);
  }
  /* 避免為不足一個快取列的邊界額外呼叫 memcpy。交錯索引分組讀取。 */
  const uint32_t limit = f->layer_pixels;
  const bool rgba = (f->layer_rgba & GFX_LAYER_RGBA) != 0;
#ifdef __clang__
#pragma clang loop unroll_count(4)
#endif
  for (unsigned x = left; x < right; ++x) {
    uint32_t pixel = row[x], index = pixel - GFX_LAYER_TAG;
    if (index < limit) {
      uint32_t color = layer[index];
      pixel = rgba ? __builtin_bswap32(color) >> 8 : color & 0xffffffu;
    }
    dest[x] = pixel;
  }
}
/* 狀態列保留帶透明度的原始值。其他列只解析有效圖層引用，並保留原生光球標記。 */
static void copy_layer_tile(const struct FrameSpec *f, const struct Region *tile,
                            const uint32_t *source, const uint32_t *layer,
                            const struct LayerRow *rows, uint32_t *dest) {
  unsigned y = tile->y, end = y + tile->h;
  if (tile->w == f->sw && (!f->layer_pixels || y < f->bar_height)) {
    /* 整寬且無須解析的連續列一次複製，包含跨越狀態列的區塊。 */
    unsigned stop = f->layer_pixels && f->bar_height < end ? f->bar_height : end;
    size_t count = (size_t)(stop - y) * tile->w;
    memcpy(dest, source + (size_t)y * f->sw, count * sizeof *dest);
    dest += count;
    y = stop;
  }
  for (; y < end; ++y) {
    const uint32_t *row = source + (size_t)y * f->sw + tile->x;
    if (!f->layer_pixels || y < f->bar_height) {
      memcpy(dest, row, tile->w * sizeof *dest);
    } else if (!rows || !copy_known_layer_row(f, tile, &rows[y], row, layer, dest)) {
      copy_layer_row(f, row, tile->w, layer, dest);
    }
    dest += tile->w;
  }
}

static unsigned scanout_edge_limit(const struct FrameSpec *f,size_t input,GraphicsEdgeWriter edges) {
  unsigned sx,sy;
  if (!edges || !supports_edges || !graphics_edge_scale(f,&sx,&sy) || sx > 4 || sy > 4) return 0;
  size_t available = (capacity-input)/sizeof(struct GraphicsEdgePatch);
  return available > GFX_MAX_EDGE_PATCHES ? GFX_MAX_EDGE_PATCHES : (unsigned)available;
}

bool graphics_scanout_tile(unsigned slot,const struct FrameSpec *frame,const uint32_t *source,
                           const uint32_t *layer,const struct LayerRow *rows,GraphicsEdgeWriter edges) {
  panel_input.pixels = NULL;
  if (!graphics_supports_scanout() || !source || slot >= GFX_SCANOUT_SLOTS ||
      !graphics_extent(frame->sw,frame->sh) || !graphics_extent(frame->dw,frame->dh) ||
      !graphics_region(frame) || !graphics_layer_range(frame)) return false;
  bool dma = frame->layer_pixels && !layer;
  if (dma && !graphics_dma_active()) return false;
  struct GraphicsScanoutRequest packet = {.request={.op=GFX_SCANOUT_TILE,.frame=*frame},.slot=slot,
    .flags=dma ? GFX_SCANOUT_DMA : 0};
  struct FrameSpec *f = &packet.request.frame;
  f->format = (struct PixelFormat){264,136,8,0};
  if (supports_exact_source) f->layer_rgba |= GFX_EXACT_SOURCE;
  struct Region tile = graphics_source_tile(f);
  size_t input = (size_t)tile.w * tile.h * sizeof *source;
  if (input > capacity) return false;
  if (dma) {
    struct FrameSpec indices = *f;
    indices.layer_pixels = 0;
    copy_layer_tile(&indices,&tile,source,NULL,NULL,(uint32_t *)shared);
  } else {
    copy_layer_tile(f,&tile,source,layer,rows,(uint32_t *)shared);
    f->layer_pixels = 0;
  }
  unsigned limit = scanout_edge_limit(f,input,edges);
  if (limit) packet.request.count = edges(f,(struct GraphicsEdgePatch *)(shared+input),limit);
  if (packet.request.count > limit) return false;
  uint32_t status;
  if (send(connection,&packet,sizeof packet,MSG_NOSIGNAL) != sizeof packet || !receive(&status,sizeof status,4000) ||
      (status && status != GFX_DMA_UNSUPPORTED)) {
    transfer_failed();
    return false;
  }
  if (status) return false;
  input += packet.request.count*sizeof(struct GraphicsEdgePatch);
  count_transfer(input,0);
  mark_transfer((struct ByteRange){0,input});
  return true;
}

static bool scanout_batch(unsigned slot,const struct FrameSpec *frame,const struct Region *areas,unsigned count,
                          const uint32_t *source,const uint32_t *layer,const struct LayerRow *rows,GraphicsEdgeWriter edges,
                          unsigned operation,bool reuse_previous) {
  panel_input.pixels = NULL;
  bool patches = operation == GFX_SCANOUT_PATCHES;
  if (!graphics_supports_scanout() || !supports_scanout_batch || !source || slot >= GFX_SCANOUT_SLOTS ||
      (patches ? !supports_scanout_patches : count < 2) ||
      !graphics_extent(frame->sw,frame->sh) || !graphics_layer_range(frame) ||
      graphics_layer_start(frame->layer_rgba)) return false;
  bool dma = frame->layer_pixels && !layer;
  if (dma && !graphics_dma_active()) return false;
  struct FrameSpec base = *frame;
  base.format = (struct PixelFormat){264,136,8,0};
  if (supports_exact_source) base.layer_rgba |= GFX_EXACT_SOURCE;
  struct BatchLayout layout;
  if (!graphics_scanout_batch_layout(&base,areas,count,NULL,SIZE_MAX,&layout) ||
      (patches && layout.gpu_output_bytes > GFX_SCANOUT_PATCH_BYTES)) return false;
  uint32_t edge_counts[GFX_DAMAGE_MAX_REGIONS] = {0};
  size_t inserted = 0, touched = 0;
  bool has_edges = false;
  /* 先讓輪廓寫入各自的尾端，所有區塊都沒有輪廓時才合併來源。
     回傳零的寫入器可能留下暫存資料，像素必須最後才複製。 */
  if (scanout_edge_limit(&base,0,edges)) {
    if (layout.input_bytes > capacity) return false;
    for (unsigned i = 0; i < count; ++i) {
      struct BatchTile *tile = &layout.tiles[i];
      struct Region area = areas[i];
      struct FrameSpec region = base;
      region.x = area.x; region.y = area.y; region.w = area.w; region.h = area.h;
      size_t input = (size_t)tile->source.w*tile->source.h*sizeof(uint32_t);
      tile->input_offset += inserted;
      unsigned limit = scanout_edge_limit(&region,input,edges);
      size_t offset = tile->input_offset+input;
      size_t end = offset+limit*sizeof(struct GraphicsEdgePatch);
      /* 使用與逐區提交相同的輪廓容量，維持小區域和容量不足時的畫面。 */
      if (end > capacity) goto retry;
      if (end > touched) touched = end;
      if (limit) edge_counts[i] = edges(&region,(struct GraphicsEdgePatch *)(shared+offset),limit);
      if (edge_counts[i] > limit) goto retry;
      has_edges |= edge_counts[i] != 0;
      inserted += graphics_batch_align(input+edge_counts[i]*sizeof(struct GraphicsEdgePatch))-graphics_batch_align(input);
    }
  }
  bool packed = supports_scanout_shared && !has_edges && graphics_scanout_share_sources(&layout,count);
  size_t input_bytes = layout.input_bytes+inserted;
  if (input_bytes > capacity) goto retry;
  struct FrameSpec source_frame = base;
  if (dma) source_frame.layer_pixels = 0;
  for (unsigned i = 0; i < count; ++i) {
    if (!(layout.source_copies & (1u << i))) continue;
    const struct BatchTile *tile = &layout.tiles[i];
    copy_layer_tile(&source_frame,&tile->source,source,layer,rows,(uint32_t *)(shared+tile->input_offset));
  }
  memcpy(shared,areas,count*sizeof *areas);
  memcpy(shared+count*sizeof *areas,edge_counts,count*sizeof *edge_counts);
  if (!dma) base.layer_pixels = 0;
  struct GraphicsScanoutRequest packet = {.request={.op=operation,.count=count,.frame=base},
    .slot=slot,.flags=(dma ? GFX_SCANOUT_DMA : 0) | (reuse_previous ? GFX_SCANOUT_REUSE : 0) |
                          (packed ? GFX_SCANOUT_SHARED : 0)};
  uint32_t status;
  if (send(connection,&packet,sizeof packet,MSG_NOSIGNAL) != sizeof packet || !receive(&status,sizeof status,4000) ||
      (status != GFX_OK && status != GFX_RETRY_TILES && status != GFX_DMA_UNSUPPORTED)) {
    transfer_failed();
    return false;
  }
  if (status != GFX_OK) goto retry;
  count_transfer(input_bytes,0);
  mark_transfer((struct ByteRange){0,input_bytes > touched ? input_bytes : touched});
  return true;
retry:
  if (touched) mark_transfer((struct ByteRange){0,touched});
  return false;
}

bool graphics_scanout_batch(unsigned slot,const struct FrameSpec *frame,const struct Region *areas,unsigned count,
                            const uint32_t *source,const uint32_t *layer,const struct LayerRow *rows,GraphicsEdgeWriter edges) {
  return scanout_batch(slot,frame,areas,count,source,layer,rows,edges,GFX_SCANOUT_BATCH,false);
}

bool graphics_scanout_patches(unsigned slot,const struct FrameSpec *frame,const struct Region *areas,unsigned count,
                              const uint32_t *source,const uint32_t *layer,const struct LayerRow *rows,GraphicsEdgeWriter edges,
                              bool reuse_previous) {
  return scanout_batch(slot,frame,areas,count,source,layer,rows,edges,GFX_SCANOUT_PATCHES,reuse_previous);
}
/* 大型更新只在圖層佔大部分區域且適合順序讀取時才於主機轉色。
   中間列用來估計成本，每列實際複製前仍完整驗證索引。 */
static bool prefer_large_layer_tile(const struct FrameSpec *f, const struct Region *tile,
                                    const uint32_t *source) {
  if (!f->layer_pixels || tile->w < 2) return false;
  /* 兩次座標換算在一般放大畫面的每側各保留一個取樣像素。 */
  unsigned w = tile->w > 4 ? tile->w - 4 : tile->w;
  unsigned h = tile->h > 4 ? tile->h - 4 : tile->h;
  if ((size_t)w * h > f->layer_pixels) return false;
  const uint32_t *row = source + (size_t)(tile->y + tile->h / 2) * f->sw + tile->x;
  unsigned pairs = 0;
  for (unsigned x = 1; x < tile->w; ++x) {
    uint32_t p = row[x - 1];
    if ((p >> 24) == 254 && (p & 0xffffffu) + 1 < f->layer_pixels && row[x] == p + 1)
      pairs++;
  }
  return pairs >= tile->w / 2;
}

/* 來源範圍已包含狀態列背景與插值的鄰點。以列索引保守地界定可能被取樣的圖層。 */
struct LayerTransfer {
  unsigned first, end;
  bool referenced;
};

static struct LayerTransfer layer_transfer_for_tile(const struct FrameSpec *f, struct Region tile,
                                                    const uint32_t *source,
                                                    const struct LayerRow *rows, bool track_start) {
  if (!f->layer_pixels || !rows) return (struct LayerTransfer){.end=f->layer_pixels};
  struct LayerTransfer transfer = {.first=track_start ? f->layer_pixels : 0};
  unsigned right = tile.x + tile.w;
  unsigned top = tile.y > f->bar_height ? tile.y : f->bar_height;
  for (unsigned y = tile.y + tile.h; y > top;) {
    const struct LayerRow *row = &rows[--y];
    if (tile.x >= row->right || right <= row->left || row->first_index >= f->layer_pixels)
      continue;
    unsigned first = row->first_index, end = row->end_index;
    if (row->sequential) {
      if (tile.x > row->left) first += tile.x - row->left;
      if (first >= f->layer_pixels) continue;
      if (right < row->right) end = row->first_index + right - row->left;
      transfer.referenced = true;
    } else if (row->ordered) {
      const uint32_t *pixels = source + (size_t)y * f->sw;
      unsigned left = tile.x > row->left ? tile.x : row->left;
      first = pixels[left] - GFX_LAYER_TAG;
      if (first >= f->layer_pixels) continue;
      if (right < row->right) end = pixels[right - 1] - GFX_LAYER_TAG + 1;
      transfer.referenced = true;
    } else if (tile.x <= row->left && right >= row->right) {
      /* 整段可見時，列的最小索引必定落在區塊內。 */
      transfer.referenced = true;
    }
    if (end > f->layer_pixels) end = f->layer_pixels;
    if (first < transfer.first) transfer.first = first;
    if (end > transfer.end) transfer.end = end;
    if (transfer.end == f->layer_pixels && transfer.referenced && !transfer.first) break;
  }
  return transfer;
}

static void select_areas(const struct Region *areas, unsigned count, unsigned bits,
                         struct Region selected[]) {
  unsigned used = 0;
  for (unsigned i = 0; i < count; ++i)
    if (bits & (1u << i)) selected[used++] = areas[i];
}

/* 整批過大時，只合併旁邊的小區域，避免較大的批次增加讀回時間。 */
static unsigned select_batch(const struct FrameSpec *base, const struct Region *areas, unsigned count,
                             size_t limit, struct Region selected[], struct BatchLayout *layout) {
  enum { PARTIAL_BATCH_MAX_BYTES = 128 * 1024 };
  const size_t partial_limit = limit < PARTIAL_BATCH_MAX_BYTES ? limit : PARTIAL_BATCH_MAX_BYTES;
  const unsigned all = (1u << count) - 1;
  if (!graphics_batch_layout(base, areas, count, SIZE_MAX, layout)) return 0;
  if (layout->input_bytes + layout->output_bytes <= limit) return all;
  if (count == 2) return 0;

  /* 所有批次的標頭都佔一個對齊單位。從相鄰偏移取得各區的實際配置成本，
     只替選中的子集重新排列，避免逐組重算旋轉、縮放與取樣邊界。 */
  size_t cost[GFX_DAMAGE_MAX_REGIONS];
  unsigned eligible = 0;
  for (unsigned i = 0; i < count; ++i) {
    const struct BatchTile *tile = &layout->tiles[i];
    size_t input_end = i+1 < count ? tile[1].input_offset : layout->input_bytes;
    size_t output_end = i+1 < count ? tile[1].output_offset : layout->output_bytes;
    cost[i] = (input_end - tile->input_offset) + (output_end - tile->output_offset);
    if (GFX_BATCH_ALIGNMENT + cost[i] <= partial_limit) eligible |= 1u << i;
  }
  unsigned best = 0, used = 1;
  for (unsigned bits = 1; bits <= eligible; ++bits) {
    if (bits & ~eligible) continue;
    unsigned size = (unsigned)__builtin_popcount(bits);
    if (size <= used) continue;
    size_t bytes = GFX_BATCH_ALIGNMENT;
    for (unsigned mask = bits; mask; mask &= mask - 1)
      bytes += cost[__builtin_ctz(mask)];
    if (bytes <= partial_limit) {
      best = bits;
      used = size;
    }
  }
  if (!best) return 0;
  select_areas(areas, count, best, selected);
  return graphics_batch_layout(base, selected, used, partial_limit, layout) ? best : 0;
}

static bool collect_batch_edges(const struct FrameSpec *base, const struct Region *areas,
                                unsigned count, size_t limit, struct BatchLayout *layout,
                                GraphicsEdgeWriter edges, uint32_t edge_counts[],
                                size_t *touched_end) {
  unsigned sx, sy;
  if (!edges || !supports_batch_edges || !graphics_edge_scale(base,&sx,&sy) || sx > 4 || sy > 4)
    return false;
  const size_t budget = limit-layout->input_bytes-layout->output_bytes;
  size_t inserted = 0;
  bool any = false;
  for (unsigned i = 0; i < count; ++i) {
    struct Region area = areas[i];
    const struct BatchTile *tile = &layout->tiles[i];
    struct FrameSpec f = *base;
    f.x=area.x; f.y=area.y; f.w=area.w; f.h=area.h;
    size_t source = (size_t)tile->source.w * tile->source.h * sizeof(uint32_t);
    size_t aligned = graphics_batch_align(source);
    size_t available = (budget-inserted)/GFX_BATCH_ALIGNMENT*GFX_BATCH_ALIGNMENT + aligned-source;
    size_t output = (size_t)area.w * area.h * sizeof(uint32_t);
    if (available > output) available = output;
    unsigned slots = available / sizeof(struct GraphicsEdgePatch);
    if (!slots) continue;
    /* 直接填寫展開後的共用輸入。收集不足的區塊會被後續資料覆寫，且不提交給 GPU。 */
    size_t offset = tile->input_offset + inserted + source;
    size_t end = offset + slots * sizeof(struct GraphicsEdgePatch);
    if (end > *touched_end) *touched_end = end;
    unsigned found = edges(&f,(struct GraphicsEdgePatch *)(shared+offset),slots);
    if (!found || found > slots) continue;
    edge_counts[i] = found;
    inserted += graphics_batch_align(source + found * sizeof(struct GraphicsEdgePatch)) - aligned;
    any = true;
  }
  struct BatchLayout expanded;
  if (any && graphics_batch_edge_layout(base,areas,count,edge_counts,limit,&expanded)) {
    *layout = expanded;
    return true;
  }
  return false;
}

unsigned graphics_frame_batch(const struct FrameSpec *base, struct Region *areas, unsigned count,
                              const uint32_t *src, const uint32_t *layer,
                              const struct LayerRow *rows, const uint32_t *pixels[],
                              GraphicsEdgeWriter edges, bool applied[]) {
  panel_input.pixels = NULL;
  struct BatchLayout layout;
  struct Region selected[GFX_DAMAGE_MAX_REGIONS];
  if (connection < 0 || !supports_batch || !src || count < 2 || count > GFX_DAMAGE_MAX_REGIONS ||
      !graphics_extent(base->sw, base->sh) ||
      base->layer_pixels > base->sw * base->sh || (base->layer_pixels && !layer))
    return 0;
  struct FrameSpec transfer_frame = *base;
  if (supports_exact_source) transfer_frame.layer_rgba |= GFX_EXACT_SOURCE;
  if (!supports_packed_output) transfer_frame.layer_rgba &= ~GFX_OUTPUT_PACK_MASK;
  base = &transfer_frame;
  size_t limit = capacity < GFX_BATCH_MAX_BYTES ? capacity : GFX_BATCH_MAX_BYTES;
  unsigned bits = select_batch(base, areas, count, limit, selected, &layout);
  const unsigned all = (1u << count) - 1;
  bool shared_input = false;
  struct BatchLayout packed;
  /* 來源縮小後，如果能讓原本放不下的更新留在同一次提交，就優先使用完整批次。 */
  if (supports_batch_shared && bits != all && (!bits || !edges || !supports_batch_edges) &&
      graphics_batch_shared_layout(base,areas,count,limit,&packed)) {
    layout = packed;
    bits = all;
    shared_input = true;
  }
  bool large_batch = false;
  if (supports_large_batch && bits != all && capacity > limit) {
    size_t larger = capacity < GFX_LARGE_BATCH_MAX_BYTES ? capacity : GFX_LARGE_BATCH_MAX_BYTES;
    bool fits = graphics_batch_layout(base,areas,count,larger,&packed);
    bool shared_large = !fits && supports_batch_shared &&
                         graphics_batch_shared_layout(base,areas,count,larger,&packed);
    /* 只有整批能取代原本分開送出的區域，才增加這次提交的上限。 */
    if (fits || shared_large) {
      layout = packed;
      bits = all;
      limit = larger;
      shared_input = shared_large;
      large_batch = true;
    }
  }
  if (!bits) return 0;
  unsigned batched = (unsigned)__builtin_popcount(bits);
  const struct Region *submitted = batched == count ? areas : selected;
  uint32_t edge_counts[GFX_DAMAGE_MAX_REGIONS] = {0};
  size_t touched_end = 0;
  bool patched = !shared_input && applied &&
      collect_batch_edges(base,submitted,batched,limit,&layout,edges,edge_counts,&touched_end);
  /* 輪廓資料仍與各區塊獨立綁定。其餘區塊可共用重疊的來源像素。 */
  if (!patched && !shared_input && supports_batch_shared)
    shared_input = graphics_batch_share_sources(&layout,batched,limit);
  memcpy(shared,submitted,batched * sizeof *areas);
  if (patched) memcpy(shared + batched * sizeof *areas,edge_counts,batched * sizeof *edge_counts);
  for (unsigned i = 0; i < batched; ++i) {
    if (!(layout.source_copies & (1u << i))) continue;
    const struct BatchTile *tile = &layout.tiles[i];
    copy_layer_tile(base, &tile->source, src, layer, rows, (uint32_t *)(shared + tile->input_offset));
  }
  struct GraphicsRequest request = {.op = patched ? GFX_UI_BATCH_EDGES :
                                          shared_input ? GFX_UI_BATCH_SHARED : GFX_UI_BATCH,
                                    .count = batched, .frame = *base};
  request.frame.layer_pixels = 0;  /* 圖層索引已在來源小區塊解析。 */
  request.frame.layer_rgba = graphics_worker_color_flags(request.frame.layer_rgba,
                                                        supports_color_filters,supports_warmth);
  uint32_t status;
  if (send(connection, &request, sizeof request, MSG_NOSIGNAL) != sizeof request ||
      !receive(&status, sizeof status, 4000) ||
      (status != GFX_OK && status != GFX_RETRY_TILES)) {
    transfer_failed();
    return 0;
  }
  if (status == GFX_RETRY_TILES) {
    if (large_batch) supports_large_batch = false;
    else if (patched) supports_batch_edges = false;
    else if (shared_input) supports_batch_shared = false;
    else supports_batch = false;
    mark_transfer((struct ByteRange){0, layout.input_bytes > touched_end ? layout.input_bytes : touched_end});
    return 0;
  }
  size_t presented_bytes = layout.input_bytes + layout.output_bytes;
  count_transfer(layout.input_bytes, layout.output_bytes);
  mark_transfer((struct ByteRange){0, presented_bytes > touched_end ? presented_bytes : touched_end});
  for (unsigned i = 0; i < batched; ++i) {
    pixels[i] = (const uint32_t *)(shared + layout.input_bytes + layout.tiles[i].output_offset);
    if (applied) applied[i] = layout.tiles[i].edges != 0;
  }
  if (batched < count) {
    select_areas(areas, count, ((1u << count) - 1) ^ bits, selected + batched);
    memcpy(areas, selected, count * sizeof *areas);
  }
  return batched;
}
enum LayerPacking { LAYER_CHECK, LAYER_REFERENCED, LAYER_RESOLVE, LAYER_REUSE_PANEL };
struct SourceRows { size_t stride; unsigned pixel_bytes; };

static unsigned expand_channel(uint32_t native, unsigned field) {
  const unsigned maximum = (1u << (field & 15u)) - 1;
  return (((native >> (field >> 4)) & maximum)*255u + maximum/2)/maximum;
}

static void stage_panel(const struct FrameSpec *frame, const uint8_t *source, struct SourceRows rows) {
  const struct PixelFormat format = frame->format;
  const bool rgb = format.red == 0x108 && format.green == 0x88 && format.blue == 8;
  const bool bgr = format.red == 8 && format.green == 0x88 && format.blue == 0x108;
  const bool rgb32 = rows.pixel_bytes == 4 && rgb;
  const bool rgb565 = rows.pixel_bytes == 2 && format.green == 86 &&
      ((format.red == 181 && format.blue == 5) || (format.red == 5 && format.blue == 181));
  const bool bgr32 = rows.pixel_bytes == 4 && bgr;
  size_t row_bytes = (size_t)frame->sw * sizeof(uint32_t);
  if (rgb32 && rows.stride == row_bytes) {
    memcpy(shared, source, row_bytes * frame->sh);
    return;
  }
  for (unsigned y = 0; y < frame->sh; ++y) {
    const uint8_t *row = source + y * rows.stride;
    uint32_t *dest = (uint32_t *)(shared + y * row_bytes);
    if (rgb32) {
      memcpy(dest, row, row_bytes);
    } else if (rgb565) {
      graphics_expand_panel_565(dest,row,frame->sw,format.red == 5);
    } else if (rows.pixel_bytes == 3 && (rgb || bgr)) {
      graphics_expand_panel_24(dest,row,frame->sw,bgr);
    } else if (bgr32) {
      for (unsigned x = 0; x < frame->sw; ++x) {
        uint32_t color;
        __builtin_memcpy(&color, row + x * sizeof color, sizeof color);
        dest[x] = __builtin_bswap32(color) >> 8;
      }
    } else {
      for (unsigned x = 0; x < frame->sw; ++x) {
        uint32_t pixel = 0;
        memcpy(&pixel,row+x*rows.pixel_bytes,rows.pixel_bytes);
        dest[x] = (expand_channel(pixel,format.red)<<16) |
                  (expand_channel(pixel,format.green)<<8) | expand_channel(pixel,format.blue);
      }
    }
  }
}

static const uint32_t *submit(struct GraphicsRequest r, const void *data,
                              size_t size, struct SourceRows source_rows, const uint32_t *layer,
                              const struct Region *tile,
                              const struct LayerRow *rows, enum LayerPacking packing,
                              GraphicsEdgeWriter edges, bool *applied) {
  bool reuse = packing == LAYER_REUSE_PANEL && panel_input.pixels && panel_input.pixels == data &&
               panel_input.width == r.frame.sw && panel_input.height == r.frame.sh;
  panel_input.pixels = NULL;
  if (!supports_packed_output || r.op == GFX_ORB_RASTER || r.op == GFX_SCENE)
    r.frame.layer_rgba &= ~GFX_OUTPUT_PACK_MASK;
  unsigned pixel_bytes = graphics_output_pixel_bytes(r.frame.layer_rgba);
  bool panel = r.op == GFX_DMA_PANEL;
  bool full_panel = panel && tile && !tile->x && !tile->y &&
                    tile->w == r.frame.sw && tile->h == r.frame.sh;
  bool dma = panel || r.op == GFX_DMA_COMPOSE;
  size_t extra = dma ? 0 : (size_t)r.frame.layer_pixels * 4;
  size_t panel_bytes = panel ? 0 : (size_t)r.frame.dw * r.frame.dh * pixel_bytes;
  if ((extra && !layer) || connection < 0 || startup_memory >= 0 ||
      !graphics_extent(r.frame.dw, r.frame.dh) ||
      size + extra + panel_bytes > capacity)
    return NULL;
  if(r.op!=GFX_ORB_RASTER) {
    if (packing == LAYER_RESOLVE) {
      /* 以 RGB 取代區塊內的引用，GPU 可直接取樣這份來源。 */
      copy_layer_tile(&r.frame, tile, data, layer, rows, (uint32_t *)shared);
      r.frame.layer_pixels = 0;
      extra = 0;
    } else if (tile) {
      const uint32_t *row = (const uint32_t *)data + (size_t)tile->y * r.frame.sw + tile->x;
      uint32_t *dest = (uint32_t *)shared;
      bool uses_layer = packing == LAYER_REFERENCED;
      unsigned first_body_row = r.frame.bar_height > tile->y ? r.frame.bar_height - tile->y : 0;
      if (tile->w == r.frame.sw) {
        if (!full_panel || !reuse) memcpy(dest, row, size);
        if (extra && !uses_layer && first_body_row < tile->h) {
          unsigned body_pixels = (tile->h - first_body_row) * tile->w;
          uses_layer = layer_prefix(dest + (size_t)first_body_row * tile->w, body_pixels,
                                    r.frame.layer_pixels) < body_pixels;
        }
      } else {
        for (unsigned y = 0; y < tile->h; y++) {
          memcpy(dest, row, tile->w * sizeof *dest);
          if (extra && !uses_layer && y >= first_body_row)
            uses_layer = layer_prefix(dest, tile->w, r.frame.layer_pixels) < tile->w;
          dest += tile->w;
          if (y + 1 < tile->h) row += r.frame.sw;
        }
      }
      if (!dma && !uses_layer) {
        r.frame.layer_pixels = 0;
        extra = 0;
      }
      if (extra) memcpy(shared + size, layer + graphics_layer_start(r.frame.layer_rgba), extra);
    } else if (source_rows.stride) {
      stage_panel(&r.frame, data, source_rows);
    } else {
      memcpy(shared, data, size);
      if (extra) memcpy(shared + size, layer, extra);
    }
  }
  size_t rejected_edges_end = 0;
  if (edges && supports_edges) {
    unsigned sx, sy;
    if (graphics_edge_scale(&r.frame, &sx, &sy) && sx <= 4 && sy <= 4) {
      size_t available = capacity - size - extra - panel_bytes;
      /* 維持輪廓數量上限。緊密輸出可能少於放棄的輪廓暫存範圍。 */
      size_t update_bytes = (size_t)r.frame.w * r.frame.h * sizeof(uint32_t);
      if (available > update_bytes) available = update_bytes;
      available /= sizeof(struct GraphicsEdgePatch);
      unsigned limit = available > GFX_MAX_EDGE_PATCHES ? GFX_MAX_EDGE_PATCHES : (unsigned)available;
      if (limit) {
        unsigned count = edges(&r.frame, (struct GraphicsEdgePatch *)(shared + size + extra), limit);
        if (count && count <= limit) {
          r.count = count;
          extra += count * sizeof(struct GraphicsEdgePatch);
        } else {
          rejected_edges_end = size + extra + limit * sizeof(struct GraphicsEdgePatch);
        }
      }
    }
  }
  uint32_t status = 1;
  r.frame.layer_rgba = graphics_worker_color_flags(r.frame.layer_rgba,supports_color_filters,supports_warmth);
  bool sent = send(connection, &r, sizeof r, MSG_NOSIGNAL) == sizeof r;
  if (sent && transfer_released && !panel) {
    size_t output = (size_t)r.frame.w * r.frame.h * pixel_bytes;
    if ((r.op == GFX_COMPOSE || r.op == GFX_UI_TILE || dma) && output >= 4 * 1024 * 1024) {
      /* 大型視窗與全幅合成都會完整寫回提交範圍。在 GPU 工作時先配置已回收的輸出頁。 */
      if (size + extra + output > retained.end)
        (void)fallocate(tmpfs_transfer, 0, (off_t)(size + extra), (off_t)output);
      transfer_released = false;
    }
  }
  if (!sent || !receive(&status, sizeof status, 4000) || (status && status != GFX_DMA_UNSUPPORTED)) {
    transfer_failed();
    return NULL;
  }
  if (status) return NULL;
  record_transfer(&r, size + extra, rejected_edges_end);
  if (full_panel) {
    panel_input.pixels = data;
    panel_input.width = r.frame.sw;
    panel_input.height = r.frame.sh;
  }
  if (applied) *applied = r.count != 0;
  return (const uint32_t *)(shared + size + extra);
}
static const uint32_t *frame_dma(const struct FrameSpec *f,const uint32_t *src, unsigned op,
                                 GraphicsEdgeWriter edges,bool *applied,bool unchanged) {
  if (!graphics_dma_active() || !f->layer_pixels || !graphics_region(f) ||
      !graphics_extent(f->sw,f->sh) || !graphics_extent(f->dw,f->dh)) {
    panel_input.pixels = NULL;
    return NULL;
  }
  struct GraphicsRequest request = {.op=op,.frame=*f};
  if (supports_exact_source) request.frame.layer_rgba |= GFX_EXACT_SOURCE;
  struct Region tile = graphics_source_tile(&request.frame);
  return submit(request,src,(size_t)tile.w*tile.h*4,(struct SourceRows){0},NULL,&tile,NULL,
                unchanged ? LAYER_REUSE_PANEL : LAYER_REFERENCED,edges,applied);
}
const uint32_t *graphics_frame_dma(const struct FrameSpec *f,const uint32_t *src,
                                   GraphicsEdgeWriter edges,bool *applied) {
  *applied = false;
  return frame_dma(f,src,GFX_DMA_COMPOSE,edges,applied,false);
}
bool graphics_frame_dma_panel(const struct FrameSpec *f,const uint32_t *src,bool unchanged) {
  return frame_dma(f,src,GFX_DMA_PANEL,NULL,NULL,unchanged) != NULL;
}
static const uint32_t *frame(const struct FrameSpec *f, const uint32_t *src, const uint32_t *layer,
                             const struct LayerRow *rows, bool compact_orb,
                             GraphicsEdgeWriter edges, bool *applied) {
  if (!graphics_extent(f->sw, f->sh) || !graphics_extent(f->dw, f->dh) ||
      f->layer_pixels > f->sw * f->sh || (f->layer_pixels && !layer) ||
      (!compact_orb && !src))
    return NULL;
  struct GraphicsRequest r = {.op = compact_orb ? GFX_ORB_RASTER : GFX_COMPOSE, .frame = *f};
  if (!graphics_region(f) || f->bar_height >= f->sh) return NULL;
  if (!compact_orb && supports_tiles) {
    bool partial = f->w < f->dw || f->h < f->dh;
    if (partial && supports_exact_source) r.frame.layer_rgba |= GFX_EXACT_SOURCE;
    struct Region tile = partial ? graphics_source_tile(&r.frame) : (struct Region){0, 0, f->sw, f->sh};
    struct LayerTransfer transfer = layer_transfer_for_tile(f, tile, src, rows, partial && supports_layer_range);
    r.frame.layer_pixels = transfer.end;
    if (partial) {
      size_t count = (size_t)tile.w * tile.h;
      size_t canvas_pixels = (size_t)f->sw * f->sh;
      bool small = count <= canvas_pixels / 2;
      bool resolve = r.frame.layer_pixels &&
                     (small ? count <= f->layer_pixels : prefer_large_layer_tile(f, &tile, src));
      /* 來源標記維持原值，支援範圍的工作程序用起點解索引。 */
      unsigned first_block = transfer.referenced && !resolve ? transfer.first >> GFX_LAYER_BLOCK_SHIFT : 0;
      unsigned layer_start = first_block << GFX_LAYER_BLOCK_SHIFT;
      bool saves_quarter = count + transfer.end - layer_start <= (canvas_pixels + transfer.end) * 3 / 4;
      if (small || resolve || saves_quarter) {
        r.op = GFX_UI_TILE;
        r.frame.layer_pixels -= layer_start;
        r.frame.layer_rgba |= first_block << GFX_LAYER_START_SHIFT;
        enum LayerPacking packing = resolve ? LAYER_RESOLVE :
                                    transfer.referenced ? LAYER_REFERENCED : LAYER_CHECK;
        return submit(r, src, count * sizeof *src, (struct SourceRows){0},
                      layer, &tile, rows, packing, edges, applied);
      }
      r.frame.layer_rgba &= ~GFX_EXACT_SOURCE;
    }
  }
  return submit(r, src, (size_t)r.frame.sw * r.frame.sh * 4, (struct SourceRows){0},
                layer, NULL, NULL, LAYER_CHECK, edges, applied);
}
const uint32_t *graphics_frame(const struct FrameSpec *f, const uint32_t *src,
                               const uint32_t *layer, const struct LayerRow *rows, bool compact_orb) {
  return frame(f, src, layer, rows, compact_orb, NULL, NULL);
}
const uint32_t *graphics_frame_edges(const struct FrameSpec *f, const uint32_t *src,
                                     const uint32_t *layer, const struct LayerRow *rows,
                                     GraphicsEdgeWriter edges, bool *applied) {
  *applied = false;
  return frame(f, src, layer, rows, false, edges, applied);
}
const uint32_t *graphics_scale_panel(const void *source, size_t stride, unsigned pixel_bytes,
                                     unsigned sw, unsigned sh, unsigned dw, unsigned dh, struct PixelFormat format) {
  if (!source || !graphics_extent(sw,sh) || !graphics_extent(dw,dh)) return NULL;
  if (!pixel_bytes || pixel_bytes > 4) return NULL;
  const unsigned fields[] = {format.red,format.green,format.blue};
  for (unsigned i = 0; i < sizeof fields/sizeof *fields; ++i) {
    unsigned bits = fields[i] & 15u, shift = fields[i] >> 4;
    if (!bits || bits > 8 || shift + bits > pixel_bytes*8) return NULL;
  }
  size_t row_bytes = (size_t)sw * pixel_bytes;
  if (stride < row_bytes || (sh > 1 && stride > (SIZE_MAX - row_bytes) / (sh - 1))) return NULL;
  struct GraphicsRequest r = {.op=GFX_COMPOSE,
    .frame={.sw=sw,.sh=sh,.dw=dw,.dh=dh,.format=format,.w=dw,.h=dh}};
  return submit(r, source, (size_t)sw * sh * sizeof(uint32_t), (struct SourceRows){stride,pixel_bytes},
                NULL, NULL, NULL, LAYER_CHECK, NULL, NULL);
}
bool graphics_supports_theme_effects(void) {
  return connection >= 0 && supports_theme_effects && device_kind != GFX_DEVICE_CPU;
}
bool graphics_share_theme(unsigned w,unsigned h,unsigned style,unsigned phase,unsigned ground,unsigned horizon,unsigned light) {
  if (!graphics_supports_theme_share()) return false;
  return submit_wallpaper((struct GraphicsRequest){.op=GFX_WALLPAPER_SHARE,
    .frame={.sw=1,.sh=1,.dw=w,.dh=h,.w=w,.h=h,.layer_rgba=GFX_THEME_WALLPAPER,
            .orb={.tick=phase,.level=style,.left=ground,.middle=horizon,.right=light}}});
}
const uint32_t *graphics_theme_wallpaper(unsigned w,unsigned h,unsigned style,unsigned phase,unsigned ground,
                                         unsigned horizon,unsigned light) {
  if (!supports_theme_wallpaper || device_kind == GFX_DEVICE_CPU) return NULL;
  struct GraphicsRequest request = {.op=GFX_COMPOSE,
    .frame={.sw=1,.sh=1,.dw=w,.dh=h,.w=w,.h=h,
            .format={0x108,0x88,0x08,0x188},.layer_rgba=GFX_THEME_WALLPAPER,
            .orb={.tick=phase,.level=style,.left=ground,.middle=horizon,.right=light}}};
  const uint32_t unused = 0;
  return submit(request,&unused,sizeof unused,(struct SourceRows){0},
                NULL,NULL,NULL,LAYER_CHECK,NULL,NULL);
}
const uint32_t *graphics_theme_backdrop(const uint32_t *samples,unsigned cols,unsigned rows,
                                        unsigned tint,uint8_t opacity) {
  if (!graphics_supports_theme_effects() || !samples ||
      cols < 3 || rows < 3 || !graphics_extent(cols,rows))
    return NULL;
  struct GraphicsRequest request = {.op=GFX_COMPOSE,
    .frame={.sw=cols,.sh=rows,.dw=cols-2,.dh=rows-2,.w=cols-2,.h=rows-2,
            .format={0x108,0x88,0x08,0x188},.layer_rgba=GFX_THEME_BACKDROP,
            .orb={.level=opacity,.left=tint}}};
  return submit(request,samples,(size_t)cols*rows*sizeof *samples,(struct SourceRows){0},
                NULL,NULL,NULL,LAYER_CHECK,NULL,NULL);
}
const uint32_t *graphics_theme_glass(const uint32_t *samples,unsigned cols,unsigned rows,
                                    struct Region area,unsigned tint,uint8_t opacity,bool refract) {
  if (!supports_theme_glass || !graphics_supports_theme_effects() || !samples ||
      !graphics_extent(cols,rows) || !graphics_extent(area.w,area.h)) return NULL;
  struct GraphicsRequest request = {.op=GFX_COMPOSE,
    .frame={.sw=cols,.sh=rows,.dw=area.w,.dh=area.h,.w=area.w,.h=area.h,
            .layer_rgba=GFX_THEME_GLASS_PIXELS,
            .orb={.cx=area.x,.cy=area.y,.tick=refract,.level=opacity,.left=tint}}};
  if (!graphics_theme_effect_frame(&request.frame)) return NULL;
  size_t input_words = (size_t)cols * rows;
  size_t input_bytes = input_words * sizeof *samples;
  size_t output_bytes = (size_t)area.w * area.h * sizeof *samples;
  size_t total_bytes = input_bytes + output_bytes;
  unsigned index = 1 - glass_recent;
  bool repeated = false;
  /* 只有折射顆粒使用畫面座標，其餘效果可以在相同背景的不同位置重用。 */
  struct Region key = area;
  if (!refract) key.x = key.y = 0;
  if (total_bytes <= GLASS_CACHE_ENTRY_BYTES) {
    for (unsigned i = 0; i < sizeof glass_cache / sizeof *glass_cache; ++i) {
      const struct GlassCacheEntry *entry = &glass_cache[i];
      if (!entry->pixels || entry->area.w != key.w || entry->area.h != key.h ||
          entry->area.x != key.x || entry->area.y != key.y || entry->tint != tint ||
          entry->opacity != opacity || entry->refract != refract ||
          memcmp(entry->pixels, samples, input_bytes)) continue;
      if (entry->ready) {
        glass_recent = i;
        return entry->pixels + input_words;
      }
      index = i;
      repeated = true;
      break;
    }
  }
  const uint32_t *result = submit(request,samples,input_bytes,(struct SourceRows){0},
                                  NULL,NULL,NULL,LAYER_CHECK,NULL,NULL);
  if (!result || total_bytes > GLASS_CACHE_ENTRY_BYTES) return result;
  /* 相同背景再次出現時才複製 GPU 輸出，動態背景只留下下一次比對所需的樣本。 */
  struct GlassCacheEntry *entry = &glass_cache[index];
  size_t stored_bytes = repeated ? total_bytes : input_bytes;
  if (stored_bytes > entry->allocation) {
    uint32_t *pixels = realloc(entry->pixels, stored_bytes);
    if (!pixels) return result;
    entry->pixels = pixels;
    entry->allocation = stored_bytes;
  }
  if (repeated) {
    memcpy(entry->pixels + input_words, result, output_bytes);
  } else {
    memcpy(entry->pixels, shared, input_bytes);
    entry->area = key;
    entry->tint = tint;
    entry->opacity = opacity;
    entry->refract = refract;
  }
  entry->ready = repeated;
  glass_recent = index;
  return result;
}
const uint32_t *graphics_theme_shadow(unsigned radius) {
  if (!graphics_supports_theme_effects() || radius > GFX_THEME_SHADOW_RADIUS) return NULL;
  unsigned side = radius+GFX_THEME_SHADOW_SPREAD+1;
  struct GraphicsRequest request = {.op=GFX_COMPOSE,
    .frame={.sw=1,.sh=1,.dw=side,.dh=side,.w=side,.h=side,
            .format={0x108,0x88,0x08,0x188},.layer_rgba=GFX_THEME_SHADOW,.orb={.level=radius}}};
  const uint32_t unused = 0;
  return submit(request,&unused,sizeof unused,(struct SourceRows){0},
                NULL,NULL,NULL,LAYER_CHECK,NULL,NULL);
}
const uint32_t *graphics_scene(unsigned w, unsigned h, const struct Vertex *v,
                               unsigned n) {
  if (!n || n % 3 || n > GFX_MAX_VERTICES)
    return NULL;
  struct GraphicsRequest r = {
      .op = GFX_SCENE, .count = n, .frame = {.dw = w, .dh = h}};
  return submit(r, v, n * sizeof *v, (struct SourceRows){0},
                NULL, NULL, NULL, LAYER_CHECK, NULL, NULL);
}
