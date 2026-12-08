#define _GNU_SOURCE
#include "client.h"
#include "damage.h"
#include "orb-raster.h"
#include "pixels.h"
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
static size_t capacity;
static bool transfer_used, transfer_released;
static int tmpfs_transfer = -1;
static uint64_t transfer_deadline;
static char name[256];
static enum GraphicsDeviceKind device_kind;
static bool supports_tiles, supports_batch, supports_edges, supports_color_filters, supports_voice_ribbon;
static bool supports_warmth;
enum { STARTUP_TIMEOUT_MS = 5000, BOARD_STARTUP_TIMEOUT_MS = 20000 };
/* 板級啟動器由安裝流程依硬體選取並驗證。 */
static const struct { const char *path; unsigned startup_ms; } workers[] = {
    /* Adreno 506 首次編譯合成管線約需九秒，等候期間桌面可先以軟體繪製。 */
    {"/opt/agenticos/graphics/board-vulkan", BOARD_STARTUP_TIMEOUT_MS},
    {"/opt/agenticos/graphics/vulkan-gnu", STARTUP_TIMEOUT_MS},
    {"/opt/agenticos/graphics/vulkan-musl", STARTUP_TIMEOUT_MS},
};
static pid_t retired[sizeof workers / sizeof *workers];
static unsigned next_worker;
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
enum { TRANSFER_WINDOW = 60 };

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
static void record_transfer(const struct GraphicsRequest *r, size_t input) {
  const struct FrameSpec *f = &r->frame;
  size_t pixels = r->op == GFX_SCENE ? (size_t)f->dw * f->dh : (size_t)f->w * f->h;
  size_t start = 0;
  if (r->op == GFX_ORB_RASTER) {
    struct OrbRaster raster;
    pixels = graphics_orb_layout(f, &raster) ? graphics_orb_samples(&raster) : (size_t)f->dw * f->dh;
    start = input;
  }
  mark_transfer((struct ByteRange){start, input + pixels * sizeof(uint32_t)});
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

/* 呼叫端已複製最後一次提交的結果。下一次提交會完整寫入它需要的資料。 */
void graphics_release_transfer(void) {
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
  stop_worker();
  reap_retired();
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
  supports_voice_ribbon = supports_warmth = false;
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
enum GraphicsState graphics_state(void) {
  if (graphics_device()) return GFX_STATE_VULKAN;
  if (graphics_starting()) return GFX_STATE_STARTING;
  if (worker_lost || recovery_at) return GFX_STATE_RETRY;
  return GFX_STATE_SOFTWARE;
}
enum GraphicsDeviceKind graphics_device_kind(void) { return device_kind; }
bool graphics_supports_tiles(void) { return connection >= 0 && supports_tiles; }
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
  char *env[] = {"PATH=/usr/bin:/bin", NULL};
  execve(args[0], args, env);
  _exit(127);
}
static bool launch_worker(const char *path, int memory) {
  if (access(path, X_OK))
    return false;
  int sockets[2];
  if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sockets))
    return false;
  char a[24], b[24];
  snprintf(a, sizeof a, "%d", sockets[1]);
  snprintf(b, sizeof b, "%d", memory);
  char *args[] = {(char *)path, "--serve", a, b, NULL};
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
  unsigned caps = (unsigned char)reply->device[GFX_CAPABILITIES_BYTE];
  supports_batch = supports_tiles && (caps & GFX_CAP_UI_BATCH);
  supports_edges = supports_tiles && (caps & GFX_CAP_EDGE_PATCHES);
  supports_color_filters = (caps & GFX_CAP_COLOR_FILTERS) != 0;
  supports_warmth = supports_tiles && !reply->device[GFX_EXTENSIONS_BYTE-1] &&
                    (unsigned char)reply->device[GFX_EXTENSIONS_BYTE] == GFX_EXTENSION_WARMTH;
  supports_voice_ribbon = supports_tiles && (caps & GFX_CAP_VOICE_RIBBON);
  unsigned kind = (caps >> GFX_DEVICE_KIND_SHIFT) & GFX_DEVICE_KIND_MASK;
  device_kind = supports_tiles && (caps & GFX_CAP_DEVICE_KIND) && kind <= GFX_DEVICE_CPU ?
                (enum GraphicsDeviceKind)kind : GFX_DEVICE_UNKNOWN;
  snprintf(name, sizeof name, "%.*s", (int)sizeof name - 1, reply->device);
  return true;
}
static bool try_worker(uint64_t now_ms) {
  while (next_worker < sizeof workers / sizeof *workers) {
    unsigned index = next_worker++;
    if (!retired[index] && launch_worker(workers[index].path, startup_memory)) {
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
  frame_extent.sw = sw;
  frame_extent.sh = sh;
  frame_extent.dw = dw;
  frame_extent.dh = dh;
  return start_service(now_ms);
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
static void copy_layer_span(const struct FrameSpec *f, const uint32_t *row, unsigned width,
                            unsigned left, unsigned right, const uint32_t *colors, uint32_t *dest) {
  if (left) memcpy(dest, row, left * sizeof *dest);
  if (right < width) memcpy(dest + right, row + right, (width - right) * sizeof *dest);
  if (f->layer_rgba & GFX_LAYER_RGBA) {
    for (unsigned x = left; x < right; ++x) dest[x] = __builtin_bswap32(colors[x - left]) >> 8;
  } else {
    for (unsigned x = left; x < right; ++x) dest[x] = colors[x - left] & 0xffffffu;
  }
}

/* 重用變更比對已驗證的常見列，並裁掉目前圖層範圍外的索引。 */
static bool copy_known_layer_row(const struct FrameSpec *f, const struct Region *tile,
                                 const struct LayerRow *known, const uint32_t *row,
                                 const uint32_t *layer, uint32_t *dest) {
  unsigned end = tile->x + tile->w;
  if (tile->x < known->right && end > known->left && known->first_index < f->layer_pixels) {
    if (!known->sequential) return false;
    unsigned left = tile->x > known->left ? tile->x : known->left;
    unsigned right = end < known->right ? end : known->right;
    unsigned valid = known->left + f->layer_pixels - known->first_index;
    if (right > valid) right = valid;
    if (left < right) {
      unsigned index = known->first_index + left - known->left;
      copy_layer_span(f, row, tile->w, left - tile->x, right - tile->x, layer + index, dest);
      return true;
    }
  }
  memcpy(dest, row, tile->w * sizeof *dest);
  return true;
}

/* 視窗中的相鄰畫素通常連續引用圖層。核對整列才可順序讀取及轉色。 */
static bool copy_layer_row(const struct FrameSpec *f, const uint32_t *row, unsigned width,
                           const uint32_t *layer, uint32_t *dest) {
  if (width < 16)
    return false;
  unsigned left = row[0] - GFX_LAYER_TAG < f->layer_pixels ? 0 : layer_prefix(row, width, f->layer_pixels);
  if (left == width) {
    memcpy(dest, row, width * sizeof *dest);
    return true;
  }
  unsigned right = row[width - 1] - GFX_LAYER_TAG < f->layer_pixels ? width :
                   layer_end(row, left, width, f->layer_pixels);
  uint32_t index = row[left] - GFX_LAYER_TAG;
  unsigned span = right - left;
  if (span < 16 || span > f->layer_pixels - index || !sequential_layer_refs(row + left, span))
    return false;
  copy_layer_span(f, row, width, left, right, layer + index, dest);
  return true;
}
/* 狀態列保留帶透明度的原始值。其他列只解析有效圖層引用，並保留原生光球標記。 */
static void copy_layer_tile(const struct FrameSpec *f, const struct Region *tile,
                            const uint32_t *source, const uint32_t *layer,
                            const struct LayerRow *rows, uint32_t *dest) {
  for (unsigned y = tile->y; y < tile->y + tile->h; ++y) {
    const uint32_t *row = source + (size_t)y * f->sw + tile->x;
    if (!f->layer_pixels || y < f->bar_height) {
      memcpy(dest, row, tile->w * sizeof *dest);
    } else if ((!rows || !copy_known_layer_row(f, tile, &rows[y], row, layer, dest)) &&
               !copy_layer_row(f, row, tile->w, layer, dest)) {
      for (unsigned x = 0; x < tile->w; ++x) {
        uint32_t pixel = row[x], index = pixel - GFX_LAYER_TAG;
        if (index < f->layer_pixels) {
          uint32_t color = layer[index];
          pixel = (f->layer_rgba & GFX_LAYER_RGBA) ? __builtin_bswap32(color) >> 8 : color & 0xffffffu;
        }
        dest[x] = pixel;
      }
    }
    dest += tile->w;
  }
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

/* 保留索引不變，只從尾端略過確定未取樣的圖層。區域已包含狀態列背景與插值的鄰點。 */
struct LayerTransfer {
  unsigned pixels;
  bool referenced;
};

static struct LayerTransfer layer_transfer_for_tile(const struct FrameSpec *f, struct Region tile,
                                                    const struct LayerRow *rows) {
  if (!f->layer_pixels || !rows) return (struct LayerTransfer){.pixels=f->layer_pixels};
  struct LayerTransfer transfer = {0};
  unsigned right = tile.x + tile.w;
  unsigned top = tile.y > f->bar_height ? tile.y : f->bar_height;
  for (unsigned y = tile.y + tile.h; y > top;) {
    const struct LayerRow *row = &rows[--y];
    if (tile.x >= row->right || right <= row->left || row->first_index >= f->layer_pixels)
      continue;
    unsigned end = row->end_index;
    if (row->sequential) {
      if (tile.x > row->left && row->first_index + tile.x - row->left >= f->layer_pixels)
        continue;
      if (right < row->right) end = row->first_index + right - row->left;
      transfer.referenced = true;
    } else if (tile.x <= row->left && right >= row->right) {
      /* 整段可見時，列的最小索引必定落在區塊內。 */
      transfer.referenced = true;
    }
    if (end > f->layer_pixels) end = f->layer_pixels;
    if (end > transfer.pixels) transfer.pixels = end;
    if (transfer.pixels == f->layer_pixels && transfer.referenced) break;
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
                             struct Region selected[], struct BatchLayout *layout) {
  enum { PARTIAL_BATCH_MAX_BYTES = 128 * 1024 };
  const unsigned all = (1u << count) - 1;
  if (graphics_batch_layout(base, areas, count, layout)) return all;
  if (count == 2) return 0;
  for (unsigned i = 0; i < count; ++i) {
    struct FrameSpec region = *base;
    region.x = areas[i].x; region.y = areas[i].y;
    region.w = areas[i].w; region.h = areas[i].h;
    if (!graphics_region(&region)) return 0;
  }
  for (unsigned size = count - 1; size >= 2; --size) {
    for (unsigned bits = 1; bits < all; ++bits) {
      if ((unsigned)__builtin_popcount(bits) != size) continue;
      select_areas(areas, count, bits, selected);
      if (graphics_batch_layout(base, selected, size, layout) &&
          layout->input_bytes + layout->output_bytes <= PARTIAL_BATCH_MAX_BYTES)
        return bits;
    }
  }
  return 0;
}

unsigned graphics_frame_batch(const struct FrameSpec *base, struct Region *areas, unsigned count,
                              const uint32_t *src, const uint32_t *layer,
                              const struct LayerRow *rows, const uint32_t *pixels[]) {
  struct BatchLayout layout;
  struct Region selected[GFX_DAMAGE_MAX_REGIONS];
  if (connection < 0 || !supports_batch || !src || count < 2 || count > GFX_DAMAGE_MAX_REGIONS ||
      !graphics_extent(base->sw, base->sh) ||
      base->layer_pixels > base->sw * base->sh || (base->layer_pixels && !layer))
    return 0;
  unsigned bits = select_batch(base, areas, count, selected, &layout);
  if (!bits || layout.input_bytes + layout.output_bytes > capacity) return 0;
  unsigned batched = (unsigned)__builtin_popcount(bits);
  memcpy(shared, batched == count ? areas : selected, batched * sizeof *areas);
  for (unsigned i = 0; i < batched; ++i) {
    const struct BatchTile *tile = &layout.tiles[i];
    copy_layer_tile(base, &tile->source, src, layer, rows, (uint32_t *)(shared + tile->input_offset));
  }
  struct GraphicsRequest request = {.op = GFX_UI_BATCH, .count = batched, .frame = *base};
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
    supports_batch = false;
    mark_transfer((struct ByteRange){0, layout.input_bytes});
    return 0;
  }
  mark_transfer((struct ByteRange){0, layout.input_bytes + layout.output_bytes});
  for (unsigned i = 0; i < batched; ++i)
    pixels[i] = (const uint32_t *)(shared + layout.input_bytes + layout.tiles[i].output_offset);
  if (batched < count) {
    select_areas(areas, count, ((1u << count) - 1) ^ bits, selected + batched);
    memcpy(areas, selected, count * sizeof *areas);
  }
  return batched;
}
enum LayerPacking { LAYER_CHECK, LAYER_REFERENCED, LAYER_RESOLVE };

static const uint32_t *submit(struct GraphicsRequest r, const void *data,
                              size_t size, const uint32_t *layer, const struct Region *tile,
                              const struct LayerRow *rows, enum LayerPacking packing,
                              GraphicsEdgeWriter edges, bool *applied) {
  size_t extra = (size_t)r.frame.layer_pixels * 4;
  size_t panel_bytes = (size_t)r.frame.dw * r.frame.dh * 4;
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
        memcpy(dest, row, size);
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
      if (!uses_layer) {
        r.frame.layer_pixels = 0;
        extra = 0;
      }
      if (extra) memcpy(shared + size, layer, extra);
    } else {
      memcpy(shared, data, size);
      if (extra) memcpy(shared + size, layer, extra);
    }
  }
  if (edges && supports_edges) {
    unsigned sx, sy;
    if (graphics_edge_scale(&r.frame, &sx, &sy) && sx <= 4 && sy <= 4) {
      size_t available = capacity - size - extra - panel_bytes;
      size_t update_bytes = (size_t)r.frame.w * r.frame.h * sizeof(uint32_t);
      // 回呼放棄時，已填入的內容仍在下一次輸出會覆寫的範圍內。
      if (available > update_bytes) available = update_bytes;
      available /= sizeof(struct GraphicsEdgePatch);
      unsigned limit = available > GFX_MAX_EDGE_PATCHES ? GFX_MAX_EDGE_PATCHES : (unsigned)available;
      if (limit) {
        unsigned count = edges(&r.frame, (struct GraphicsEdgePatch *)(shared + size + extra), limit);
        if (count <= limit) {
          r.count = count;
          extra += count * sizeof(struct GraphicsEdgePatch);
        }
      }
    }
  }
  uint32_t status = 1;
  r.frame.layer_rgba = graphics_worker_color_flags(r.frame.layer_rgba,supports_color_filters,supports_warmth);
  bool sent = send(connection, &r, sizeof r, MSG_NOSIGNAL) == sizeof r;
  if (sent && transfer_released) {
    size_t output = (size_t)r.frame.w * r.frame.h * sizeof(uint32_t);
    if ((r.op == GFX_COMPOSE || r.op == GFX_UI_TILE) && output >= 4 * 1024 * 1024) {
      /* 大型視窗與全幅合成都會完整寫回提交範圍。在 GPU 工作時先配置已回收的輸出頁。 */
      if (size + extra + output > retained.end)
        (void)fallocate(tmpfs_transfer, 0, (off_t)(size + extra), (off_t)output);
      transfer_released = false;
    }
  }
  if (!sent || !receive(&status, sizeof status, 4000) || status) {
    transfer_failed();
    return NULL;
  }
  record_transfer(&r, size + extra);
  if (applied) *applied = r.count != 0;
  return (const uint32_t *)(shared + size + extra);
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
    struct Region tile = partial ? graphics_source_tile(f) : (struct Region){0, 0, f->sw, f->sh};
    struct LayerTransfer transfer = layer_transfer_for_tile(f, tile, rows);
    r.frame.layer_pixels = transfer.pixels;
    if (partial) {
      size_t count = (size_t)tile.w * tile.h;
      size_t canvas_pixels = (size_t)f->sw * f->sh;
      bool small = count <= canvas_pixels / 2;
      bool resolve = r.frame.layer_pixels &&
                     (small ? count <= f->layer_pixels : prefer_large_layer_tile(f, &tile, src));
      /* 大型區塊仍可交由 Vulkan 解索引。以畫布和圖層的總上傳量判斷是否值得裁切。 */
      bool saves_quarter = count + transfer.pixels <= (canvas_pixels + transfer.pixels) * 3 / 4;
      if (small || resolve || saves_quarter) {
        r.op = GFX_UI_TILE;
        enum LayerPacking packing = resolve ? LAYER_RESOLVE :
                                    transfer.referenced ? LAYER_REFERENCED : LAYER_CHECK;
        return submit(r, src, count * sizeof *src, layer, &tile, rows, packing, edges, applied);
      }
    }
  }
  return submit(r, src, (size_t)r.frame.sw * r.frame.sh * 4, layer, NULL, NULL, LAYER_CHECK, edges, applied);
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
const uint32_t *graphics_scene(unsigned w, unsigned h, const struct Vertex *v,
                               unsigned n) {
  if (!n || n % 3 || n > GFX_MAX_VERTICES)
    return NULL;
  struct GraphicsRequest r = {
      .op = GFX_SCENE, .count = n, .frame = {.dw = w, .dh = h}};
  return submit(r, v, n * sizeof *v, NULL, NULL, NULL, LAYER_CHECK, NULL, NULL);
}
