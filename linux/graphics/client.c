#define _GNU_SOURCE
#include "client.h"
#include "damage.h"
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
static bool supports_tiles;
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
      (reply.abi == GRAPHICS_ABI || reply.abi == 6) && !reply.status && reply.device[0]) {
    supports_tiles = reply.abi == GRAPHICS_ABI;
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
  int fd = memfd_create("agenticos-frame", MFD_CLOEXEC);
  if (fd < 0) {
    char file[] = "/run/agenticos-frame.XXXXXX";
    fd = mkostemp(file, O_CLOEXEC);
    if (fd < 0) return false;
    unlink(file);
  }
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
                              size_t size, const uint32_t *layer, const struct Region *tile) {
  size_t extra = (size_t)r.frame.layer_pixels * 4;
  if ((extra && !layer) || connection < 0 ||
      !graphics_extent(r.frame.dw, r.frame.dh) ||
      size + extra + (size_t)r.frame.dw * r.frame.dh * 4 > capacity)
    return NULL;
  if(r.op!=GFX_ORB_RASTER) {
    if (tile) {
      const uint32_t *row = (const uint32_t *)data + (size_t)tile->y * r.frame.sw + tile->x;
      uint32_t *dest = (uint32_t *)shared;
      bool uses_layer = false;
      for (unsigned y = 0; y < tile->h; y++) {
        memcpy(dest, row, tile->w * sizeof *dest);
        if (extra && !uses_layer) {
          for (unsigned x = 0; x < tile->w; x++)
            if ((dest[x] >> 24) == 254 && (dest[x] & 0xffffff) < r.frame.layer_pixels) {
              uses_layer = true;
              break;
            }
        }
        dest += tile->w;
        if (y + 1 < tile->h) row += r.frame.sw;
      }
      if (!uses_layer) {
        r.frame.layer_pixels = 0;
        extra = 0;
      }
    } else memcpy(shared, data, size);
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
const uint32_t *graphics_frame(const struct FrameSpec *f, const uint32_t *src,
                               const uint32_t *layer, bool compact_orb) {
  if (!graphics_extent(f->sw, f->sh) || !graphics_extent(f->dw, f->dh) ||
      f->layer_pixels > f->sw * f->sh || (f->layer_pixels && !layer) ||
      (!compact_orb && !src))
    return NULL;
  struct GraphicsRequest r = {.op = compact_orb ? GFX_ORB_RASTER : GFX_COMPOSE, .frame = *f};
  if (!graphics_region(f) || f->bar_height >= f->sh) return NULL;
  if (!compact_orb && supports_tiles && (f->w < f->dw || f->h < f->dh)) {
    struct Region tile = graphics_source_tile(f);
    size_t count = (size_t)tile.w * tile.h;
    if (count <= (size_t)f->sw * f->sh / 2) {
      r.op = GFX_UI_TILE;
      return submit(r, src, count * sizeof *src, layer, &tile);
    }
  }
  return submit(r, src, (size_t)r.frame.sw * r.frame.sh * 4, layer, NULL);
}
const uint32_t *graphics_scene(unsigned w, unsigned h, const struct Vertex *v,
                               unsigned n) {
  if (!n || n % 3 || n > GFX_MAX_VERTICES)
    return NULL;
  struct GraphicsRequest r = {
      .op = GFX_SCENE, .count = n, .frame = {.dw = w, .dh = h}};
  return submit(r, v, n * sizeof *v, NULL, NULL);
}
