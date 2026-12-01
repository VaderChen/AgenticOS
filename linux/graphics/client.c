#define _GNU_SOURCE
#include "client.h"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
static int connection = -1;
static pid_t child = -1;
static uint8_t *shared;
static size_t capacity;
static char name[256];
static bool receive(void *dest, size_t size, int ms) {
  struct pollfd p = {connection, POLLIN, 0};
  int ready;
  do {
    ready = poll(&p, 1, ms);
  } while (ready < 0 && errno == EINTR);
  return ready > 0 && recv(connection, dest, size, 0) == (ssize_t)size;
}
void graphics_stop(void) {
  if (connection >= 0) {
    close(connection);
    connection = -1;
  }
  if (child > 0) {
    kill(child, SIGKILL);
    while (waitpid(child, NULL, 0) < 0 && errno == EINTR) {
    }
    child = -1;
  }
  if (shared) {
    munmap(shared, capacity);
    shared = NULL;
  }
  name[0] = 0;
}
const char *graphics_device(void) { return name[0] ? name : NULL; }
static void launch(const char *path, int socket, int memory) {
  if (prctl(PR_SET_PDEATHSIG, SIGTERM) || getppid() == 1)
    _exit(2);
  int nullfd = open("/dev/null", O_RDWR);
  if (nullfd < 0 || dup2(nullfd, 0) < 0 || dup2(nullfd, 1) < 0)
    _exit(2);
  if (nullfd > 2)
    close(nullfd);
  if (fcntl(socket, F_SETFD, 0) || fcntl(memory, F_SETFD, 0))
    _exit(2);
  char a[24], b[24];
  snprintf(a, sizeof a, "%d", socket);
  snprintf(b, sizeof b, "%d", memory);
  char *args[] = {(char *)path, "--serve", a, b, NULL};
  char *env[] = {"PATH=/usr/bin:/bin", NULL};
  execve(path, args, env);
  _exit(127);
}
static bool attach(const char *path, int memory) {
  if (access(path, X_OK))
    return false;
  int sockets[2];
  if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sockets))
    return false;
  child = fork();
  if (!child) {
    close(sockets[0]);
    launch(path, sockets[1], memory);
  }
  close(sockets[1]);
  connection = sockets[0];
  struct GraphicsReply reply = {0};
  if (child > 0 && receive(&reply, sizeof reply, 5000) &&
      reply.abi == GRAPHICS_ABI && !reply.status && reply.device[0]) {
    snprintf(name, sizeof name, "%.*s", (int)sizeof name - 1, reply.device);
    return true;
  }
  close(connection);
  connection = -1;
  if (child > 0) {
    kill(child, SIGKILL);
    while (waitpid(child, NULL, 0) < 0 && errno == EINTR) {
    }
  }
  child = -1;
  return false;
}
bool graphics_start(unsigned sw, unsigned sh, unsigned dw, unsigned dh) {
  if (!graphics_extent(sw, sh) || !graphics_extent(dw, dh))
    return false;
  char file[] = "/run/agenticos-frame.XXXXXX";
  int fd = mkostemp(file, O_CLOEXEC);
  if (fd < 0)
    return false;
  unlink(file);
  size_t source = (size_t)sw * sh * 4;
  if (source < GFX_MAX_VERTICES * sizeof(struct Vertex))
    source = GFX_MAX_VERTICES * sizeof(struct Vertex);
  capacity = 2 * source + (size_t)dw * dh * 4;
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
  /* 板級啟動器只會在明確選取並驗證該板型的安裝流程中存在。 */
  bool ok = attach("/opt/agenticos/graphics/board-vulkan", fd) ||
            attach("/opt/agenticos/graphics/vulkan-gnu", fd) ||
            attach("/opt/agenticos/graphics/vulkan-musl", fd);
  close(fd);
  if (!ok) {
    graphics_stop();
    return false;
  }
  fprintf(stderr, "Vulkan 合成器 %s\n", name);
  atexit(graphics_stop);
  return true;
}
static const uint32_t *submit(struct GraphicsRequest r, const void *data,
                              size_t size, const uint32_t *layer) {
  size_t extra = (size_t)r.frame.layer_pixels * 4;
  if ((extra && !layer) || connection < 0 ||
      !graphics_extent(r.frame.dw, r.frame.dh) ||
      size + extra + (size_t)r.frame.dw * r.frame.dh * 4 > capacity)
    return NULL;
  if(r.op!=GFX_ORB_RASTER) {
    memcpy(shared, data, size);
    if (extra) memcpy(shared + size, layer, extra);
  }
  uint32_t status = 1;
  if (send(connection, &r, sizeof r, MSG_NOSIGNAL) != sizeof r ||
      !receive(&status, sizeof status, 4000) || status) {
    fprintf(stderr, "Vulkan 合成器失去回應，已切換至軟體畫面\n");
    graphics_stop();
    return NULL;
  }
  return (const uint32_t *)(shared + size + extra);
}
/* 原生元件局部更新只上傳涉及的列，兩側各保留一列供雙線性取樣。 */
static const uint32_t *crop_ui_rows(struct FrameSpec *f, const uint32_t *src) {
  bool quarter = f->rotation == 90 || f->rotation == 270;
  bool reverse = f->rotation == 90 || f->rotation == 180;
  unsigned extent = quarter ? f->dw : f->dh;
  if (!graphics_region(f) || extent < f->sh || extent % f->sh)
    return src;
  unsigned scale = extent / f->sh;
  /* 取樣間距需能用二進位精確表示，平移後才能保留原來的顏色捨入。 */
  if (scale & (scale - 1))
    return src;
  unsigned at = quarter ? f->x : f->y, length = quarter ? f->w : f->h;
  unsigned first = reverse ? extent - at - length : at;
  unsigned top = first / scale, bottom = (first + length + scale - 1) / scale;
  if (top) top--;
  if (bottom < f->sh) bottom++;
  if (top < f->bar_height || bottom - top > f->sh / 2)
    return src;
  const uint32_t *rows = src + (size_t)top * f->sw;
  if (f->orb.span || f->layer_pixels) {
    size_t count = (size_t)(bottom - top) * f->sw;
    for (size_t i = 0; i < count; i++)
      if ((f->orb.span && rows[i] == GFX_ORB_PIXEL) ||
          (f->layer_pixels && (rows[i] >> 24) == 254))
        return src;
  }
  unsigned origin = (reverse ? f->sh - bottom : top) * scale;
  f->sh = bottom - top;
  if (quarter) { f->x -= origin; f->dw = f->sh * scale; }
  else { f->y -= origin; f->dh = f->sh * scale; }
  f->bar_height = f->layer_pixels = f->layer_rgba = f->orb.span = 0;
  return rows;
}
const uint32_t *graphics_frame(const struct FrameSpec *f, const uint32_t *src,
                               const uint32_t *layer, bool compact_orb) {
  if (!graphics_extent(f->sw, f->sh) || !graphics_extent(f->dw, f->dh) ||
      f->layer_pixels > f->sw * f->sh || (f->layer_pixels && !layer) ||
      (!compact_orb && !src))
    return NULL;
  struct GraphicsRequest r = {.op = compact_orb ? GFX_ORB_RASTER : GFX_COMPOSE, .frame = *f};
  if (!compact_orb) src = crop_ui_rows(&r.frame, src);
  return submit(r, src, (size_t)r.frame.sw * r.frame.sh * 4, layer);
}
const uint32_t *graphics_scene(unsigned w, unsigned h, const struct Vertex *v,
                               unsigned n) {
  if (!n || n % 3 || n > GFX_MAX_VERTICES)
    return NULL;
  struct GraphicsRequest r = {
      .op = GFX_SCENE, .count = n, .frame = {.dw = w, .dh = h}};
  return submit(r, v, n * sizeof *v, NULL);
}
