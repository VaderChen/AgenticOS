#define _GNU_SOURCE
#undef NDEBUG
#include <assert.h>
#include <epoxy/egl.h>
#include <epoxy/gl.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <sys/uio.h>

/* 只有選定的 EGL 或 GLES 呼叫會失敗，其餘照常在 WPE 顯示器上執行。 */
enum fault { NONE, SURFACE, CONTEXT, MAKE_CURRENT };
static enum fault fail;
static unsigned live_surfaces, live_contexts;
static unsigned bind_calls, current_calls;
static unsigned framebuffer_names, rgba_reads, bgra_reads;
static int fail_image, reject_bgra, packed_bgra, lost_context;
static int without_pbuffer;
static size_t write_limit;

/* 用實際 socket 的內容驗證停在增量表頭中間的短寫。 */
static ssize_t limited_writev(int fd,const struct iovec *parts,int count) {
  if (!write_limit) return writev(fd,parts,count);
  struct iovec limited[2];
  assert(count <= 2);
  size_t available = write_limit;
  int used = 0;
  while (used < count && available) {
    size_t size = parts[used].iov_len;
    if (size > available) size = available;
    limited[used] = (struct iovec){parts[used].iov_base,size};
    available -= size;
    ++used;
  }
  return writev(fd,limited,used);
}

static void generate_framebuffers(GLsizei n, GLuint *objects) {
  framebuffer_names += n;
  epoxy_glGenFramebuffers(n, objects);
}
static void bind_image(GLenum target, GLeglImageOES image) {
  epoxy_glEGLImageTargetTexture2DOES(fail_image ? GL_TEXTURE_CUBE_MAP : target, image);
}
static void get_integer(GLenum what, GLint *value) {
  epoxy_glGetIntegerv(what, value);
  if (packed_bgra && what == GL_IMPLEMENTATION_COLOR_READ_TYPE)
    *value = GL_UNSIGNED_SHORT_4_4_4_4_REV_EXT;
}
static void read_pixels(GLint x, GLint y, GLsizei w, GLsizei h, GLenum format, GLenum type,
                        void *dst) {
  if (format == GL_BGRA_EXT)
    bgra_reads++;
  if (format == GL_RGBA)
    rgba_reads++;
  epoxy_glReadPixels(x, y, w, h, reject_bgra && format == GL_BGRA_EXT ? 0xffffu : format, type,
                     dst);
}
static GLenum read_error(void) {
  if (lost_context) {
    lost_context = 0;
    return GL_CONTEXT_LOST;
  }
  return epoxy_glGetError();
}

static EGLBoolean choose_config(EGLDisplay d, const EGLint *attributes, EGLConfig *config,
                                EGLint capacity, EGLint *count) {
  for (const EGLint *attribute = attributes; without_pbuffer && *attribute != EGL_NONE; attribute += 2) {
    if (*attribute == EGL_SURFACE_TYPE && (attribute[1] & EGL_PBUFFER_BIT)) {
      *count = 0;
      return EGL_TRUE;
    }
  }
  return eglChooseConfig(d, attributes, config, capacity, count);
}

static EGLSurface create_surface(EGLDisplay d, EGLConfig c, const EGLint *a) {
  EGLSurface s = fail == SURFACE ? EGL_NO_SURFACE : eglCreatePbufferSurface(d, c, a);
  if (s != EGL_NO_SURFACE)
    live_surfaces++;
  return s;
}
static EGLContext create_context(EGLDisplay d, EGLConfig c, EGLContext share, const EGLint *a) {
  EGLContext ctx = fail == CONTEXT ? EGL_NO_CONTEXT : eglCreateContext(d, c, share, a);
  if (ctx != EGL_NO_CONTEXT)
    live_contexts++;
  return ctx;
}
static EGLBoolean make_current(EGLDisplay d, EGLSurface draw, EGLSurface read, EGLContext ctx) {
  current_calls++;
  if (fail == MAKE_CURRENT && ctx != EGL_NO_CONTEXT)
    return EGL_FALSE;
  return eglMakeCurrent(d, draw, read, ctx);
}
static EGLBoolean bind_api(EGLenum api) {
  bind_calls++;
  return eglBindAPI(api);
}
static EGLBoolean destroy_surface(EGLDisplay d, EGLSurface s) {
  assert(live_surfaces && eglDestroySurface(d, s));
  live_surfaces--;
  return EGL_TRUE;
}
static EGLBoolean destroy_context(EGLDisplay d, EGLContext ctx) {
  assert(live_contexts && eglDestroyContext(d, ctx));
  live_contexts--;
  return EGL_TRUE;
}
#undef eglChooseConfig
#undef eglCreatePbufferSurface
#undef eglCreateContext
#undef eglMakeCurrent
#undef eglBindAPI
#undef eglDestroySurface
#undef eglDestroyContext
#define eglChooseConfig choose_config
#define eglCreatePbufferSurface create_surface
#define eglCreateContext create_context
#define eglMakeCurrent make_current
#define eglBindAPI bind_api
#define eglDestroySurface destroy_surface
#define eglDestroyContext destroy_context
#undef glGenFramebuffers
#undef glEGLImageTargetTexture2DOES
#undef glReadPixels
#undef glGetError
#undef glGetIntegerv
#define glGenFramebuffers generate_framebuffers
#define glEGLImageTargetTexture2DOES bind_image
#define glReadPixels read_pixels
#define glGetError read_error
#define glGetIntegerv get_integer
#define writev limited_writev
#define main service_main
#include "../linux/webview/service.c"
#undef main
#undef writev

static void drain_frame(int peer, uint8_t *received, size_t size) {
  size_t pos = 0;
  for (unsigned attempt = 0; pos < size && attempt < 4096; attempt++) {
    ssize_t n = read(peer, received + pos, size - pos);
    if (n > 0)
      pos += (size_t)n;
    else
      assert(n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK));
    g_main_context_iteration(NULL, FALSE);
  }
  assert(pos == size && !output_source && !output_storage && !output_borrows_raw);
}

static void check_transport(void) {
  int sockets[2], capacity = 4096;
  assert(!socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0, sockets));
  assert(!setsockopt(sockets[0], SOL_SOCKET, SO_SNDBUF, &capacity, sizeof capacity));
  int stdout_fd = dup(1);
  assert(stdout_fd >= 0 && dup2(sockets[0], 1) >= 0);
  loop = g_main_loop_new(NULL, FALSE);
  struct WebPacket frame = {WEB_FRAME, 960, 520, 960 * 520 * 4};
  g_autofree uint8_t *pixels = g_malloc(frame.bytes);
  memset(pixels, 0x51, frame.bytes);
  assert(send_packet(frame, pixels, NULL));
  assert(output_source && output_storage && output.remaining > 0 &&
         output.remaining < frame.bytes);

  /* 借用的 WPE 畫面回收後，尚未送出的內容須保持原來的像素。 */
  memset(pixels, 0xa9, frame.bytes);
  const struct WebPacket features = {.type = WEB_FEATURES, .x = WEB_RLE_SUPPORT};
  const uint8_t *packet_bytes = (const uint8_t *)&features;
  assert(write(sockets[1], packet_bytes, 3) == 3);
  assert(input(sockets[0], G_IO_IN, NULL));
  assert(!allow_runs && input_header_used == 3);
  assert(write(sockets[1], packet_bytes + 3, sizeof features - 3) == sizeof features - 3);
  gint64 started = g_get_monotonic_time();
  assert(input(sockets[0], G_IO_IN, NULL));
  gint64 elapsed = g_get_monotonic_time() - started;
  assert(allow_runs && output_source && !input_header_used);

  const char source[] = "const label = '畫面';";
  const struct WebPacket command = {.type = WEB_SCRIPT, .bytes = sizeof source - 1};
  assert(write(sockets[1], &command, sizeof command) == sizeof command);
  assert(write(sockets[1], source, 3) == 3);
  assert(input(sockets[0], G_IO_IN, NULL));
  assert(!script && input_body_used == 3);
  assert(write(sockets[1], source + 3, sizeof source - 4) == sizeof source - 4);
  assert(input(sockets[0], G_IO_IN, NULL));
  assert(script && !strcmp(script, source) && output_source);

  size_t size = sizeof frame + frame.bytes;
  g_autofree uint8_t *received = g_malloc(size);
  drain_frame(sockets[1], received, size);
  assert(!memcmp(&frame, received, sizeof frame));
  for (size_t i = sizeof frame; i < size; i++)
    assert(received[i] == 0x51);

  size_t saved = 0;
  for (int drop = 0; drop < 2; ++drop) {
    last_raw = g_memdup2(pixels, frame.bytes);
    guint32 *base = last_raw;
    assert(send_frame(frame, last_raw, NULL));
    assert(output_source && !output_storage && output_borrows_raw);
    assert(output.remaining >= frame.bytes / 2);
    assert(output.body == (const guint8 *)base + (frame.bytes - output.remaining));
    saved = output.remaining;
    if (drop) {
      clear_raw_frame();
      assert(!last_raw && output_storage == base && !output_borrows_raw);
      clear_raw_frame();
    }
    drain_frame(sockets[1], received, size);
    assert(!memcmp(&frame, received, sizeof frame));
    assert(!memcmp(received + sizeof frame, pixels, frame.bytes));
    if (!drop) assert(last_raw == base && !memcmp(last_raw, pixels, frame.bytes));
    clear_raw_frame();
  }

  assert(dup2(stdout_fd, 1) >= 0);
  close(stdout_fd);
  close(sockets[0]);
  close(sockets[1]);
  g_clear_pointer(&script, g_free);
  g_clear_pointer(&loop, g_main_loop_unref);
  allow_runs = FALSE;
  printf("完整畫格短寫省下 %zu 位元組副本，保留及提早回收基底均通過。\n", saved);
  printf("畫格通道仍滿載時，完成輸入指令需 %" G_GINT64_FORMAT " 微秒；分段輸入及畫素交接通過。\n", elapsed);
}

static void expect_runs(int peer, const uint32_t *runs, unsigned words,
                        gboolean is_delta) {
  struct WebPacket packet;
  uint32_t received[8];
  assert(read(peer, &packet, sizeof packet) == sizeof packet);
  assert(packet.type == (WEB_FRAME | WEB_RLE_FLAG | (is_delta ? WEB_RLE_DELTA_FLAG : 0)));
  assert(packet.bytes == words * sizeof *received && packet.x == 8 && packet.y == 4);
  assert(read(peer, received, packet.bytes) == packet.bytes);
  assert(!memcmp(received, runs, packet.bytes));
}

static void check_delta_transport(void) {
  int sockets[2];
  assert(!socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0, sockets));
  int stdout_fd = dup(1);
  assert(stdout_fd >= 0 && dup2(sockets[0], 1) >= 0);
  const struct WebPacket packet = {WEB_FRAME | WEB_RLE_FLAG, 8, 4, 8 * sizeof(uint32_t)};
  const uint32_t first[] = {8, 1, 8, 2, 8, 3, 8, 4};
  const uint32_t change[] = {8, 1, 8, 9, 8, 3, 8, 4};
  const uint32_t expected[] = {2, 4, 8, 9}, same[] = {8, 0};
  const struct WebPacket legacy = {.type = WEB_FEATURES, .x = WEB_RLE_SUPPORT};
  assert(handle_input(legacy, NULL));
  g_autofree uint32_t *source = g_memdup2(first, sizeof first);
  assert(send_frame(packet, source, &source));
  expect_runs(sockets[1], first, 8, FALSE);
  assert(!last_runs);

  struct WebPacket features = legacy;
  features.x |= WEB_RLE_DELTA_SUPPORT;
  assert(handle_input(features, NULL));
  assert(send_frame(packet, source, &source));
  expect_runs(sockets[1], first, 8, FALSE);
  assert(!source && last_runs);

  source = g_memdup2(change, sizeof change);
  assert(send_frame(packet, source, &source));
  expect_runs(sockets[1], expected, 4, TRUE);
  source = g_memdup2(change, sizeof change);
  write_limit = sizeof packet + 1;
  assert(send_frame(packet, source, &source));
  assert(output_source && !output_storage && output.header_used == write_limit && !output.remaining);
  assert(handle_input(legacy, NULL) && !last_runs);
  assert(g_main_context_iteration(NULL, FALSE) && !output_source);
  write_limit = 0;
  expect_runs(sockets[1], same, 2, TRUE);

  assert(dup2(stdout_fd, 1) >= 0);
  close(stdout_fd);
  close(sockets[0]);
  close(sockets[1]);
  puts("WebView 增量傳輸、重複畫格與舊協定相容性驗證通過。");
}

static void check_encoding_storage(void) {
  enum { COUNT = 512 * 240 };
  g_autofree guint32 *pixels = g_new(guint32, COUNT);
  g_autofree guint32 *reference = g_new(guint32, COUNT / 2);
  const unsigned lengths[] = {COUNT, 8, 1};
  for (unsigned i = 0; i < sizeof lengths / sizeof *lengths; ++i) {
    for (unsigned j = 0; j < COUNT; ++j) pixels[j] = (j / lengths[i]) & 1u;
    guint words = 0, expected = web_pack_runs(reference, pixels, COUNT);
    g_autofree guint32 *runs = pack_frame(pixels, COUNT, &words);
    if (i == 1) assert(expected == WEB_RUN_SCRATCH_BYTES / sizeof(guint32));
    assert(words == expected);
    if (expected) assert(runs && !memcmp(runs, reference, words * sizeof *runs));
    else assert(!runs);
  }
  assert(web_run_capacity(COUNT, run_hint) == COUNT / 2);
  /* 連續高色差後仍須準確辨識剛好能減半的影格。 */
  guint repeated = 0;
  assert(!pack_frame(pixels, COUNT, &repeated));
  for (unsigned j = COUNT / 4; j < COUNT; ++j) pixels[j] = pixels[COUNT / 4 - 1];
  g_autofree guint32 *exact = pack_frame(pixels, COUNT, &repeated);
  assert(exact && repeated == COUNT / 2);
  assert(web_pack_runs(reference, pixels, COUNT) == repeated);
  assert(!memcmp(exact, reference, repeated * sizeof *exact));
  /* 色段剛好超過初始配置時，從原進度續編，封包仍可用舊協定讀取。 */
  run_hint = (struct WebRunHint){0};
  for (unsigned j = 0; j < COUNT; ++j) pixels[j] = (j / 7) & 1u;
  guint words = 0, expected = web_pack_runs(reference, pixels, COUNT);
  assert(expected > WEB_RUN_SCRATCH_BYTES / sizeof(guint32));
  g_autofree guint32 *runs = pack_frame(pixels, COUNT, &words);
  assert(runs && words == expected && !memcmp(runs, reference, words * sizeof *runs));
  assert(web_run_capacity(COUNT, run_hint) == expected + expected / 4);
  memset(pixels, 0, COUNT * sizeof *pixels);
  g_free(g_steal_pointer(&runs));
  runs = pack_frame(pixels, COUNT, &words);
  assert(runs && words == 2 && run_hint.words == 2);
  /* 上半部純色讓首次推估偏小，第二次擴充仍須接續原本的色段。 */
  enum { MIXED = 512 * 1024 };
  g_autofree guint32 *mixed = g_new0(guint32, MIXED);
  g_autofree guint32 *full = g_new(guint32, MIXED / 2);
  for (unsigned j = MIXED / 2; j < MIXED; ++j) mixed[j] = j / 3;
  expected = web_pack_runs(full, mixed, MIXED);
  struct WebRunPack staged = {0};
  guint initial = web_run_capacity(MIXED, run_hint);
  assert(!web_pack_into(full, mixed, MIXED, initial, &staged));
  assert(expected > web_run_growth(MIXED, initial, staged));
  for (unsigned i = 0; i < 2; ++i) {
    g_autofree guint32 *encoded = pack_frame(mixed, MIXED, &words);
    assert(encoded && words == expected && !memcmp(encoded, full, words * sizeof *full));
    assert(web_run_capacity(MIXED, run_hint) == expected + expected / 4);
  }
  puts("壓縮暫存涵蓋初始容量、擴充續編及回退原始畫格。");
}

static void check_raw_delta_storage(void) {
  enum { W = 256, H = 256, COUNT = W * H };
  int sockets[2];
  assert(!socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0, sockets));
  int stdout_fd = dup(1);
  assert(stdout_fd >= 0 && dup2(sockets[0], 1) >= 0);
  size_t size = COUNT * sizeof *last_raw;
  const struct WebPacket frame = {WEB_FRAME_DMA, W, H, size};
  last_raw = g_new0(guint32, COUNT);
  last_raw_width = W;
  last_raw_height = H;
  g_autofree guint8 *storage = g_malloc0(size + 1);
  guint8 *pixels = storage + 1;
  pixels[0] = pixels[size - 1] = 1;
  assert(!try_raw_delta(frame,pixels));
  assert(!last_raw[0] && !last_raw[COUNT - 1] && !raw_idle_timer);
  pixels[0] = pixels[size - 1] = 0;
  const guint32 changed[] = {0x11223344, 0x00778899};
  memcpy(pixels + 127 * sizeof *changed, changed, sizeof changed);
  assert(try_raw_delta(frame,pixels) && !output_source && !output_storage);
  assert(!memcmp(last_raw, pixels, size));

  struct WebPacket received;
  guint32 patch[3];
  assert(read(sockets[1],&received,sizeof received) == sizeof received);
  assert(received.type == (WEB_FRAME_DMA | WEB_RAW_DELTA_FLAG) && received.x == W && received.y == H);
  assert(web_valid_frame(&received) && received.bytes == sizeof patch);
  assert(read(sockets[1],patch,sizeof patch) == sizeof patch);
  assert(patch[0] == 127 && !memcmp(patch + 1,changed,sizeof changed));

  assert(try_raw_delta(frame,pixels) && !output_source && !output_storage);
  assert(read(sockets[1],&received,sizeof received) == sizeof received && received.bytes == sizeof *patch);
  assert(read(sockets[1],patch,sizeof *patch) == sizeof *patch && patch[0] == COUNT);

  const guint32 replacement[] = {0x009153c5,0x00e118e7};
  memcpy(pixels + 127 * sizeof *replacement,replacement,sizeof replacement);
  write_limit = sizeof frame + 1;
  assert(try_raw_delta(frame,pixels) && output_source && output_storage);
  assert(output.header_used == write_limit && output.remaining == sizeof replacement);

  /* 基底及 WPE 來源都能釋放。輸出仍應接續已送出的表頭與增量索引。 */
  g_clear_pointer(&storage,g_free);
  GSource *source = g_main_context_find_source_by_id(NULL, raw_idle_timer);
  assert(source);
  raw_idle_at = 0;
  g_source_set_priority(source,G_PRIORITY_HIGH);
  g_source_set_ready_time(source, 0);
  g_main_context_iteration(NULL, FALSE);
  assert(!last_raw && !raw_idle_timer && output_source);
  assert(g_main_context_iteration(NULL, FALSE) && !output_source && !output_storage);
  write_limit = 0;
  assert(read(sockets[1],&received,sizeof received) == sizeof received);
  assert(web_valid_frame(&received) && received.bytes == sizeof patch);
  assert(read(sockets[1],patch,sizeof patch) == sizeof patch);
  assert(patch[0] == 127 && !memcmp(patch + 1,replacement,sizeof replacement));
  assert(dup2(stdout_fd,1) >= 0);
  close(stdout_fd);
  close(sockets[0]);
  close(sockets[1]);
  puts("WebView 原始畫格的未對齊來源、全幅回退、短寫、局部更新及閒置回收通過。");
}

static void check_sparse_transport(void) {
  enum { W = 864, H = 480, COUNT = W * H };
  int sockets[2];
  assert(!socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0, sockets));
  int stdout_fd = dup(1);
  assert(stdout_fd >= 0 && dup2(sockets[0], 1) >= 0);
  const size_t bytes = COUNT * sizeof(uint32_t);
  const struct WebPacket frame = {WEB_FRAME_DMA,W,H,bytes};
  const struct WebPacket legacy = {.type=WEB_FEATURES,.x=WEB_RAW_DELTA_SUPPORT};
  assert(handle_input(legacy,NULL) && !allow_raw_spans);
  last_raw = g_new(guint32,COUNT);
  last_raw_width = W;
  last_raw_height = H;
  for (unsigned i=0; i<COUNT; i++) last_raw[i] = i * 2654435761u;
  g_autofree guint32 *previous = g_memdup2(last_raw,bytes);
  g_autofree guint8 *storage = g_malloc(bytes+1);
  guint8 *pixels = storage+1;
  memcpy(pixels,previous,bytes);
  const guint32 color = 0xffaacc77;
  for (unsigned i=0; i<8; i++) {
    memcpy(pixels+i*sizeof color,&color,sizeof color);
    memcpy(pixels+(COUNT-1-i)*sizeof color,&color,sizeof color);
  }
  assert(!try_raw_delta(frame,pixels) && !memcmp(last_raw,previous,bytes));
  g_autofree guint32 *runs = g_new(guint32,COUNT/2);
  assert(!web_pack_runs(runs,pixels,COUNT));

  struct WebPacket features = legacy;
  features.x |= WEB_RAW_SPANS_SUPPORT;
  assert(handle_input(features,NULL) && allow_raw_spans);
  last_raw = g_memdup2(previous,bytes);
  last_raw_width = W;
  last_raw_height = H;
  struct WebPacket resized = frame;
  resized.x--;
  assert(!try_raw_delta(resized,pixels));
  write_limit = sizeof frame + 5;
  assert(try_raw_delta(frame,pixels) && output_source && output_storage);
  assert(!memcmp(last_raw,pixels,bytes));
  clear_raw_frame();
  write_limit = 0;
  assert(g_main_context_iteration(NULL,FALSE) && !output_source && !output_storage);
  struct WebPacket received;
  assert(read(sockets[1],&received,sizeof received) == sizeof received);
  assert(received.type == (WEB_FRAME_DMA | WEB_RAW_SPANS_FLAG) && web_valid_frame(&received));
  assert(received.bytes == 2 * (2 + 64) * sizeof(uint32_t));
  uint32_t patch[2 * (2 + 64)];
  assert(read(sockets[1],patch,sizeof patch) == sizeof patch);
  assert(web_apply_raw_spans(previous,COUNT,patch,sizeof patch / sizeof *patch,NULL) == WEB_SPANS_CHANGED);
  assert(!memcmp(previous,pixels,bytes));
  /* 每列只改左右各一點。第 65 列會耗盡 128 段，但兩個矩形即可表示。
   * 舊協定不應改寫基底，支援分組時則需重建出完全一致的像素。 */
  enum { LINES = WEB_RAW_MAX_SPANS/2+1 };
  for (unsigned y=0; y<LINES; ++y) {
    pixels[(y*W+76)*4] ^= 1;
    pixels[(y*W+W-82)*4] ^= 1;
  }
  for (unsigned mode=0; mode<3; ++mode) {
    if (mode==1) features.x |= WEB_RAW_ROWS_SUPPORT;
    if (mode==2) features.x |= WEB_ROW_GROUPS_SUPPORT;
    assert(handle_input(features,NULL));
    last_raw = g_memdup2(previous,bytes);
    last_raw_width = W;
    last_raw_height = H;
    assert(try_raw_delta(frame,pixels) == (mode==2));
    assert(!memcmp(last_raw,mode==2 ? (const void *)pixels : (const void *)previous,bytes));
  }
  assert(read(sockets[1],&received,sizeof received) == sizeof received);
  assert(received.type == (WEB_FRAME_DMA|WEB_RAW_ROWS_FLAG) && web_valid_frame(&received));
  uint32_t grouped[2*(LINES+3)];
  assert(received.bytes==sizeof grouped && read(sockets[1],grouped,sizeof grouped)==sizeof grouped);
  struct WebPixelSpan extent, parts[WEB_RAW_MAX_SPANS];
  uint16_t heights[WEB_RAW_MAX_SPANS];
  unsigned changed;
  assert(web_apply_rows(previous,W,H,grouped,sizeof grouped/4,1,&extent,parts,heights,&changed)
         == WEB_SPANS_CHANGED);
  assert(changed==2 && !memcmp(previous,pixels,bytes));
  clear_raw_frame();
  assert(dup2(stdout_fd,1) >= 0);
  close(stdout_fd);
  close(sockets[0]);
  close(sockets[1]);
  printf("WebView 兩處分散變更的傳輸量（含表頭）：%zu → %zu 位元組，重建像素一致。\n",
         sizeof frame + bytes,sizeof received + sizeof patch);
}

static void check_empty(void) {
  assert(egl_context == EGL_NO_CONTEXT && egl_surface == EGL_NO_SURFACE);
  assert(!live_contexts && !live_surfaces && !readback_fbo);
}

/* 以 GLES 紋理建立 EGLImage，可在沒有 DMA-BUF 配置裝置的環境執行。
   這個 WPEBuffer 負責影像生命週期，服務依照正式 WPE API 借用並讀回。 */
typedef struct {
  WPEBuffer parent;
  EGLDisplay owner;
  EGLImageKHR image;
} TestImage;
typedef struct {
  WPEBufferClass parent;
} TestImageClass;
static unsigned destroyed_images;
G_DEFINE_TYPE(TestImage, test_image, WPE_TYPE_BUFFER)
static gpointer import_image(WPEBuffer *buffer, GError **error) {
  (void)error;
  return ((TestImage *)buffer)->image;
}
static void dispose_image(GObject *object) {
  TestImage *self = (TestImage *)object;
  if (self->image != EGL_NO_IMAGE_KHR) {
    assert(eglDestroyImageKHR(self->owner, self->image));
    self->image = EGL_NO_IMAGE_KHR;
    destroyed_images++;
  }
  G_OBJECT_CLASS(test_image_parent_class)->dispose(object);
}
static void test_image_class_init(TestImageClass *klass) {
  klass->parent.import_to_egl_image = import_image;
  G_OBJECT_CLASS(klass)->dispose = dispose_image;
}
static void test_image_init(TestImage *self) { (void)self; }

static TestImage *create_image(guint w, guint h, GLenum format, guint32 *expected) {
  TestImage *self =
      g_object_new(test_image_get_type(), "display", display, "width", w, "height", h, NULL);
  guint32 *raw = g_new(guint32, w * h);
  for (guint i = 0; i < w * h; i++) {
    guint r = (17 * i + 21) & 255, g = (23 * i + 57) & 255, b = (91 * i + 123) & 255;
    raw[i] = ((i & 255u) << 24) | ((format == GL_RGBA ? b : r) << 16) | (g << 8) |
             (format == GL_RGBA ? r : b);
    expected[i] = (r << 16) | (g << 8) | b;
  }
  GLuint texture;
  glGenTextures(1, &texture);
  glBindTexture(GL_TEXTURE_2D, texture);
  glTexImage2D(GL_TEXTURE_2D, 0, format, w, h, 0, format, GL_UNSIGNED_BYTE, raw);
  assert(glGetError() == GL_NO_ERROR);
  const EGLint attr[] = {EGL_IMAGE_PRESERVED_KHR, EGL_TRUE, EGL_NONE};
  self->owner = egl_display;
  self->image = eglCreateImageKHR(egl_display, egl_context, EGL_GL_TEXTURE_2D_KHR,
                                  (EGLClientBuffer)(uintptr_t)texture, attr);
  assert(self->image != EGL_NO_IMAGE_KHR);
  glDeleteTextures(1, &texture);
  g_free(raw);
  return self;
}

static void check_images(void) {
  assert(init_egl());
  if (!epoxy_has_gl_extension("GL_OES_EGL_image") ||
      !epoxy_has_egl_extension(egl_display, "EGL_KHR_gl_texture_2D_image")) {
    puts("驅動缺少 EGLImage 紋理測試所需的擴充，略過此組畫格測試。");
    return;
  }
  enum { W = 19, H = 17 };
  guint32 expected[2][W * H], output[W * H + 2];
  GLenum second_format =
      epoxy_has_gl_extension("GL_EXT_texture_format_BGRA8888") ? GL_BGRA_EXT : GL_RGBA;
  TestImage *images[2] = {create_image(W, H, GL_RGBA, expected[0]),
                          create_image(W - 2, H - 2, second_format, expected[1])};
  unsigned names = framebuffer_names, second_bgra = 0;
  for (unsigned frame = 0; frame < 30; frame++) {
    unsigned k = frame % 2, w = W - 2 * k, h = H - 2 * k;
    for (unsigned j = 0; j < W * H + 2; j++)
      output[j] = 0xbeef1427u;
    unsigned before = bgra_reads;
    assert(dma_pixels(WPE_BUFFER(images[k]), output + 1, w, h));
    if (k)
      second_bgra += bgra_reads - before;
    assert(!memcmp(expected[k], output + 1, w * h * 4));
    assert(output[0] == 0xbeef1427u && output[1 + w * h] == 0xbeef1427u);
    GLint active = -1, attachment = -1;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &active);
    assert(!active && readback_fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, readback_fbo);
    glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                          GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE, &attachment);
    assert(attachment == GL_NONE);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
  }
  assert(framebuffer_names == names + 1);
  if (second_bgra) {
    unsigned old_rgba = rgba_reads, old_bgra = bgra_reads;
    reject_bgra = 1;
    assert(dma_pixels(WPE_BUFFER(images[1]), output, W - 2, H - 2));
    reject_bgra = 0;
    assert(bgra_reads == old_bgra + 1 && rgba_reads == old_rgba + 1);
    assert(!memcmp(expected[1], output, (W - 2) * (H - 2) * 4));
    packed_bgra = 1;
    assert(dma_pixels(WPE_BUFFER(images[1]), output, W - 2, H - 2));
    packed_bgra = 0;
    assert(bgra_reads == old_bgra + 1 && rgba_reads == old_rgba + 2);
    assert(!memcmp(expected[1], output, (W - 2) * (H - 2) * 4));
  }
  fail_image = 1;
  assert(!dma_pixels(WPE_BUFFER(images[0]), output, W, H));
  fail_image = 0;
  assert(dma_pixels(WPE_BUFFER(images[0]), output, W, H) &&
         !memcmp(output, expected[0], W * H * 4));
  lost_context = 1;
  assert(!dma_pixels(WPE_BUFFER(images[1]), output, W - 2, H - 2));
  check_empty();
  assert(dma_pixels(WPE_BUFFER(images[1]), output, W - 2, H - 2));
  assert(!memcmp(expected[1], output, (W - 2) * (H - 2) * 4) && framebuffer_names == names + 2);
  g_object_unref(images[0]);
  g_object_unref(images[1]);
  assert(destroyed_images == 2);
  puts("30 次交錯影像只建立一個 FBO，含透明度、尾端、格式降級、換圖失敗與 context 重建均通過。");
}
static void check_readback(void) {
  assert(init_egl());
  assert(live_contexts == 1 && live_surfaces == 1);
  assert(eglGetCurrentDisplay() == wpe_display_get_egl_display(display, NULL));
  assert(eglGetCurrentContext() == egl_context);
  assert(eglGetCurrentSurface(EGL_READ) == egl_surface && eglGetCurrentSurface(EGL_DRAW) == egl_surface);
  GLubyte pixel[4] = {0};
  glClearColor(0, 1, 0, 1);
  glClear(GL_COLOR_BUFFER_BIT);
  glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
  assert(glGetError() == GL_NO_ERROR && !pixel[0] && pixel[1] == 255 && !pixel[2]);
}

static void expect_fence_frame(int fd, unsigned type, guint32 color) {
  struct WebPacket packet;
  assert(read(fd, &packet, sizeof packet) == sizeof packet);
  assert(packet.type == type && packet.x == 1 && packet.y == 1);
  assert(packet.bytes == (type == WEB_FRAME ? sizeof color : 0));
  if (packet.bytes) {
    guint32 received;
    assert(read(fd, &received, sizeof received) == sizeof received && received == color);
  }
}

static void check_frame_fences(void) {
  int sockets[2], stdout_fd = dup(STDOUT_FILENO);
  assert(stdout_fd >= 0 && !socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0, sockets));
  assert(dup2(sockets[0], STDOUT_FILENO) >= 0);
  loop = g_main_loop_new(NULL, FALSE);
  waiting = FALSE;
  guint input_source = g_unix_fd_add(sockets[0], G_IO_IN, input, NULL);
  const guint32 color = 0xff634187;
  g_autoptr(GBytes) pixels = g_bytes_new(&color, sizeof color);
  g_autoptr(WPEBuffer) buffer = WPE_BUFFER(wpe_buffer_shm_new(
      display, 1, 1, WPE_PIXEL_FORMAT_ARGB8888, pixels, sizeof color));
  int fence = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
  assert(fence >= 0);
  wpe_buffer_set_rendering_fence(buffer, fence);
  html = g_strdup("<p>test</p>");
  rendered(NULL, buffer, NULL);
  assert(pending == buffer && frame_fence_source && !waiting);
  int watched_fd = frame_fence_fd;
  const struct WebPacket features = {.type = WEB_FEATURES, .x = WEB_RLE_SUPPORT};
  gint64 started = g_get_monotonic_time();
  assert(write(sockets[1], &features, sizeof features) == sizeof features);
  for (unsigned attempt = 0; !allow_runs && attempt < 16; ++attempt)
    g_main_context_iteration(NULL, FALSE);
  gint64 input_elapsed = g_get_monotonic_time() - started;
  assert(allow_runs && pending == buffer && !waiting);
  assert(eventfd_write(fence, 1) == 0);
  for (unsigned attempt = 0; pending && attempt < 16; ++attempt)
    g_main_context_iteration(NULL, FALSE);
  assert(!pending && waiting && !frame_fence_source && frame_fence_fd < 0);
  assert(fcntl(watched_fd, F_GETFD) == -1 && errno == EBADF);
  expect_fence_frame(sockets[1], WEB_FRAME, color);

  /* 已完成的 fence 可在收到上一幀確認時立即送出。 */
  rendered(NULL, buffer, NULL);
  assert(pending == buffer && !frame_fence_source);
  const struct WebPacket ack = {.type = WEB_ACK};
  assert(write(sockets[1], &ack, sizeof ack) == sizeof ack);
  assert(input(sockets[0], G_IO_IN, NULL));
  assert(!pending && waiting && !frame_fence_source);
  expect_fence_frame(sockets[1], WEB_FRAME, color);

  waiting = FALSE;
  int dma_fd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
  assert(dma_fd >= 0);
  guint32 offset = 0, stride = sizeof color;
  /* 使用同樣可輪詢的 FD，測試 DMA-BUF 無顯式 fence 時的等待與回收。 */
  g_autoptr(WPEBuffer) dma = WPE_BUFFER(wpe_buffer_dma_buf_new(
      display, 1, 1, 0, 1, &dma_fd, &offset, &stride, 0));
  rendered(NULL, dma, NULL);
  assert(pending == dma && frame_fence_source);
  released(NULL, dma, NULL);
  assert(!pending && !frame_fence_source && frame_fence_fd < 0);
  assert(eventfd_write(dma_fd, 1) == 0);
  g_main_context_iteration(NULL, FALSE);
  assert(!waiting);

  eventfd_t count;
  assert(eventfd_read(fence, &count) == 0);
  rendered(NULL, buffer, NULL);
  assert(pending == buffer && frame_fence_source);
  /* 讓同一個 GSource 到期，等候中的畫格以既有錯誤封包回報。 */
  GSource *watch = g_main_context_find_source_by_id(NULL, frame_fence_source);
  assert(watch);
  g_source_set_ready_time(watch, 0);
  for (unsigned attempt = 0; pending && attempt < 16; ++attempt)
    g_main_context_iteration(NULL, FALSE);
  assert(!pending && waiting && !frame_fence_source && frame_fence_fd < 0);
  expect_fence_frame(sockets[1], WEB_ERROR, 0);

  waiting = FALSE;
  rendered(NULL, buffer, NULL);
  assert(pending == buffer && frame_fence_source);
  g_autoptr(WPEBuffer) next = WPE_BUFFER(wpe_buffer_shm_new(
      display, 1, 1, WPE_PIXEL_FORMAT_ARGB8888, pixels, sizeof color));
  rendered(NULL, next, NULL);
  assert(!pending && waiting && !frame_fence_source && frame_fence_fd < 0);
  expect_fence_frame(sockets[1], WEB_FRAME, color);

  waiting = allow_runs = FALSE;
  g_source_remove(input_source);
  g_clear_pointer(&html, g_free);
  g_clear_pointer(&loop, g_main_loop_unref);
  assert(dup2(stdout_fd, STDOUT_FILENO) >= 0);
  close(stdout_fd);
  close(sockets[0]);
  close(sockets[1]);
  printf("繪圖 fence 保持未完成時，輸入回呼在 %" G_GINT64_FORMAT
         " 微秒內執行；ACK、釋放、逾時與替換均通過。\n", input_elapsed);
}

static void check_native_dma(void) {
  assert(init_egl());
  if (!epoxy_has_gl_extension("GL_OES_EGL_image") ||
      !epoxy_has_egl_extension(egl_display, "EGL_KHR_gl_texture_2D_image") ||
      !epoxy_has_egl_extension(egl_display, "EGL_EXT_image_dma_buf_import") ||
      !epoxy_has_egl_extension(egl_display, "EGL_MESA_image_dma_buf_export")) {
    puts("EGL 驅動缺少 DMA-BUF 匯入或匯出能力，略過實體緩衝區測試。");
    return;
  }
  enum { W = 19, H = 17 };
  guint32 expected[W * H], received[W * H];
  TestImage *image = create_image(W, H, GL_RGBA, expected);
  int fourcc = 0, planes = 0, fd = -1;
  EGLuint64KHR modifiers[4] = {0};
  EGLint stride = 0, offset = 0;
  assert(eglExportDMABUFImageQueryMESA(egl_display, image->image, &fourcc, &planes, modifiers));
  assert(planes == 1);
  assert(eglExportDMABUFImageMESA(egl_display, image->image, &fd, &stride, &offset));
  assert(fd >= 0 && stride >= W * 4 && offset >= 0);
  guint32 dma_stride = stride, dma_offset = offset;
  g_autoptr(WPEBuffer) buffer = WPE_BUFFER(wpe_buffer_dma_buf_new(
      display, W, H, fourcc, 1, &fd, &dma_offset, &dma_stride, modifiers[0]));

  int sockets[2], stdout_fd = dup(STDOUT_FILENO);
  assert(stdout_fd >= 0 && !socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0, sockets));
  assert(dup2(sockets[0], STDOUT_FILENO) >= 0);
  loop = g_main_loop_new(NULL, FALSE);
  html = g_strdup("<p>test</p>");
  rendered(NULL, buffer, NULL);
  while (frame_fence_source)
    g_main_context_iteration(NULL, TRUE);
  struct WebPacket packet;
  assert(read(sockets[1], &packet, sizeof packet) == sizeof packet);
  assert(packet.type == WEB_FRAME_DMA && packet.x == W && packet.y == H &&
         packet.bytes == sizeof received);
  assert(read(sockets[1], received, sizeof received) == sizeof received);
  assert(!memcmp(received, expected, sizeof received));
  assert(dup2(stdout_fd, STDOUT_FILENO) >= 0);
  close(stdout_fd);
  close(sockets[0]);
  close(sockets[1]);
  g_clear_pointer(&html, g_free);
  g_clear_pointer(&loop, g_main_loop_unref);
  waiting = FALSE;
  g_object_unref(image);
  printf("實體 DMA-BUF 匯入並送出 %u 個像素，與原始 GPU 紋理逐像素一致。\n", W * H);
}

int main(void) {
  assert(raw_idle_ms(960,600)==2000);
  emulated_cpu=TRUE;
  assert(raw_idle_ms(960,600)==12000 && raw_idle_ms(1024,1024)==12000);
  assert(raw_idle_ms(1024,1025)==2000);
  check_raw_delta_storage();
  emulated_cpu=FALSE;
  check_transport();
  check_delta_transport();
  check_encoding_storage();
  check_raw_delta_storage();
  check_sparse_transport();
  display = wpe_display_headless_new();
  assert(wpe_display_connect(display, NULL));
  check_frame_fences();
  for (enum fault step = SURFACE; step <= MAKE_CURRENT; step++) {
    fail = step;
    for (int i = 0; i < 3; i++) {
      assert(!init_egl());
      check_empty();
    }
    fail = NONE;
    check_readback();
    clear_egl();
    check_empty();
  }
  fail = NONE;
  check_readback();
  GLubyte rgba[4] = {0};
  glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
  printf("%s，%s，讀回 RGBA (%u, %u, %u, %u)\n", glGetString(GL_VERSION),
         glGetString(GL_RENDERER), rgba[0], rgba[1], rgba[2], rgba[3]);
  EGLDisplay d = egl_display;
  EGLContext original = egl_context;
  EGLint id = 0, count = 0;
  assert(eglQueryContext(d, original, EGL_CONFIG_ID, &id));
  const EGLint match[] = {EGL_CONFIG_ID, id, EGL_NONE};
  const EGLint pbuffer[] = {EGL_WIDTH, 1, EGL_HEIGHT, 1, EGL_NONE};
  const EGLint es2[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
  EGLConfig config;
  assert(eglChooseConfig(d, match, &config, 1, &count) && count == 1);
  EGLSurface other_surface = epoxy_eglCreatePbufferSurface(d, config, pbuffer);
  EGLContext other_context = epoxy_eglCreateContext(d, config, EGL_NO_CONTEXT, es2);
  assert(epoxy_eglMakeCurrent(d, other_surface, other_surface, other_context));
  check_readback();
  assert(egl_context == original);
  unsigned binds = bind_calls, currents = current_calls;
  for (int i = 0; i < 30; i++)
    check_readback();
  assert(bind_calls == binds && current_calls == currents);
  printf("連續 30 次像素讀回，額外 API 與 context 綁定呼叫各 %u、%u 次。\n",
         bind_calls - binds, current_calls - currents);
  assert(epoxy_eglMakeCurrent(d, egl_surface, other_surface, original));
  check_readback();
  assert(epoxy_eglMakeCurrent(d, other_surface, egl_surface, original));
  check_readback();
  assert(current_calls == currents + 2);

  /* 重新綁定失敗時，別人的當前內容仍可繼續使用。 */
  assert(epoxy_eglMakeCurrent(d, other_surface, other_surface, other_context));
  fail = MAKE_CURRENT;
  assert(!init_egl());
  check_empty();
  assert(eglGetCurrentContext() == other_context);
  fail = NONE;
  check_readback();
  assert(epoxy_eglMakeCurrent(d, other_surface, other_surface, egl_context));
  fail = MAKE_CURRENT;
  assert(!init_egl());
  check_empty();
  assert(eglGetCurrentContext() == EGL_NO_CONTEXT);
  fail = NONE;
  check_readback();
  check_images();
  check_native_dma();
  clear_egl();
  assert(epoxy_eglDestroyContext(d, other_context));
  assert(epoxy_eglDestroySurface(d, other_surface));
  check_empty();
  if (epoxy_has_egl_extension(d, "EGL_KHR_surfaceless_context") &&
      epoxy_has_egl_extension(d, "EGL_KHR_gl_texture_2D_image")) {
    without_pbuffer = 1;
    assert(init_egl() && egl_surface == EGL_NO_SURFACE && live_contexts == 1 && !live_surfaces);
    assert(eglGetCurrentSurface(EGL_READ) == EGL_NO_SURFACE);
    if (epoxy_has_gl_extension("GL_OES_EGL_image")) {
      guint32 expected[6], pixels[6];
      TestImage *image = create_image(3, 2, GL_RGBA, expected);
      assert(dma_pixels(WPE_BUFFER(image), pixels, 3, 2) && !memcmp(expected, pixels, sizeof pixels));
      g_object_unref(image);
      puts("無 pbuffer 的 EGL 裝置可透過 FBO 讀回相同像素。");
    }
    clear_egl();
    check_empty();
  }
  g_clear_object(&display);
  puts("EGL 三種初始化失敗、資源釋放、上下文切換及重新綁定後的像素讀回通過。");
  return 0;
}
