#define _GNU_SOURCE
#include "protocol.h"
#include "style.h"
#include "theme-style.h"
#include "transport.h"
#include <errno.h>
#include <epoxy/egl.h>
#include <epoxy/gl.h>
#include <fcntl.h>
#include <glib-unix.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <wpe/headless/wpe-headless.h>
#include <wpe/webkit.h>
#include <wpe/wpe-platform.h>
#ifdef AGENTICOS_WEBVIEW_RENDER_NODE
#include "dma-frame.h"
#include "render-display.h"
static unsigned render_minor;
static gboolean dma_mode, replay_pixels, dma_offered;
#endif
#if defined(__ARM_NEON)
#include <arm_neon.h>
#endif

#define PAGE "agentic-app://app/index.html"
#define WARM "agentic-app://app/warm"
#define WARM_SCRIPT "agentic-app://app/warm.js"
#define SCRIPT "agentic-app://app/app.js"
#define FRAME_FENCE_TIMEOUT_MS 1500
static GMainLoop *loop;
static WPEDisplay *display;
static WPEView *view;
static WPEToplevel *top;
static WebKitWebView *web;
static WebKitUserStyleSheet *theme_style;
#ifdef WPE_SETTING_REDUCED_MOTION
static WebKitUserStyleSheet *motion_refresh;
#endif
static char *html, *script;
static char language[16] = "en";
static guint width = 320, height = 200;
static gboolean waiting, announced;
static gboolean allow_runs, allow_delta, allow_raw_delta, allow_raw_spans, allow_raw_rows, allow_row_groups;
static guint32 *last_runs;
static guint last_run_words, last_width, last_height;
static guint32 *last_raw;
static guint last_raw_width, last_raw_height;
static guint raw_idle_timer;
static gint64 raw_idle_at;
static struct WebRunHint run_hint;
static guint warm_timer;
static WPEBuffer *pending;
static guint frame_fence_source;
static int frame_fence_fd = -1;
static struct WebOutput output;
static gpointer output_storage;
static gboolean output_borrows_raw;
static guint output_source;
static struct WebPacket input_packet;
static size_t input_header_used, input_body_used;
static char *input_body;
static char *game_input;
static WebKitScriptMessageReply *game_reply;
static JSCContext *game_context;
static guint game_timeout, game_id;
static gboolean allow_secondary_tap, allow_drop_text, allow_editor, allow_editor_open, allow_hover, page_loaded, editor_open_waiting;
static guint editor_id;
static char *editor_input;
static WebKitScriptMessageReply *editor_reply;
static JSCContext *editor_context;
static EGLDisplay egl_display = EGL_NO_DISPLAY;
static EGLContext egl_context = EGL_NO_CONTEXT;
static EGLSurface egl_surface = EGL_NO_SURFACE;
static GLuint readback_fbo;
/* EGL 將 DMA-BUF 匯入紋理，以便在只有 framebuffer 的桌面讀回。 */
static void clear_egl(void) {
  if (egl_context != EGL_NO_CONTEXT) {
    if (eglGetCurrentContext() == egl_context)
      eglMakeCurrent(egl_display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglDestroyContext(egl_display, egl_context);
  }
  if (egl_surface != EGL_NO_SURFACE)
    eglDestroySurface(egl_display, egl_surface);
  egl_context = EGL_NO_CONTEXT;
  egl_surface = EGL_NO_SURFACE;
  egl_display = EGL_NO_DISPLAY;
  /* FBO 隨自己的 context 銷毀，不能在 WPE 的其他 context 刪除同名物件。 */
  readback_fbo = 0;
}
static gboolean init_egl(void) {
  if (egl_context != EGL_NO_CONTEXT && eglGetCurrentContext() == egl_context &&
      eglGetCurrentDisplay() == egl_display &&
      eglGetCurrentSurface(EGL_DRAW) == egl_surface &&
      eglGetCurrentSurface(EGL_READ) == egl_surface)
    return TRUE;
  if (!eglBindAPI(EGL_OPENGL_ES_API))
    return FALSE;
  if (egl_context == EGL_NO_CONTEXT) {
    EGLDisplay dpy = wpe_display_get_egl_display(display, NULL);
    if (dpy == EGL_NO_DISPLAY)
      return FALSE;
    EGLint config_attr[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
                            EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_NONE};
    EGLConfig config;
    EGLint n = 0;
    if (eglChooseConfig(dpy, config_attr, &config, 1, &n) && n == 1) {
      const EGLint surface_attr[] = {EGL_WIDTH, 1, EGL_HEIGHT, 1, EGL_NONE};
      egl_surface = eglCreatePbufferSurface(dpy, config, surface_attr);
      if (egl_surface == EGL_NO_SURFACE)
        return FALSE;
    } else {
      /* GBM 顯示器可能只提供 window config。讀回走 FBO，不需要預設表面。 */
      config_attr[3] = 0;
      if (!epoxy_has_egl_extension(dpy, "EGL_KHR_surfaceless_context") ||
          !eglChooseConfig(dpy, config_attr, &config, 1, &n) || n != 1)
        return FALSE;
    }
    const EGLint context_attr[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
    egl_display = dpy;
    egl_context = eglCreateContext(dpy, config, EGL_NO_CONTEXT, context_attr);
  }
  /* WPE 與服務共用主執行緒，讀回前重新綁定自己的內容與表面。 */
  if (egl_context != EGL_NO_CONTEXT &&
      eglMakeCurrent(egl_display, egl_surface, egl_surface, egl_context))
    return TRUE;
  clear_egl();
  return FALSE;
}
#ifdef AGENTICOS_WEBVIEW_RENDER_NODE
static gboolean select_render_node(const char *node) {
  g_autoptr(WPEDisplay) candidate = render_display_for_node(node);
  if (!candidate) return FALSE;
  WPEDisplay *old = display;
  display = candidate;
  if (init_egl() && epoxy_has_gl_extension("GL_OES_EGL_image")) {
    const char *renderer = (const char *)glGetString(GL_RENDERER);
    g_autofree char *name = renderer ? g_ascii_strdown(renderer,-1) : NULL;
    if (name && !strstr(name,"llvmpipe") && !strstr(name,"softpipe") && !strstr(name,"swrast")) {
      fprintf(stderr,"WebView GPU %s: %s\n",node,renderer);
      render_minor = (unsigned)strtoul(node+16,NULL,10);
      g_object_unref(old);
      g_steal_pointer(&candidate);
      return TRUE;
    }
  }
  clear_egl();
  display = old;
  return FALSE;
}

static void select_render_device(void) {
  const char *preferred = g_getenv("AGENTICOS_WEBVIEW_RENDER_NODE");
  glob_t nodes = {0};
  if (!glob("/dev/dri/renderD[0-9]*",0,NULL,&nodes)) {
    gboolean selected = FALSE;
    for (size_t i = 0; preferred && i < nodes.gl_pathc && !selected; ++i)
      if (!strcmp(preferred,nodes.gl_pathv[i]))
        selected = select_render_node(nodes.gl_pathv[i]);
    if (!wpe_display_get_drm_device(display))
      for (size_t i = 0; i < nodes.gl_pathc && !selected; ++i)
        if (!preferred || strcmp(preferred,nodes.gl_pathv[i]))
          selected = select_render_node(nodes.gl_pathv[i]);
  }
  globfree(&nodes);
}
#endif
/* 桌面協定的像素為 0x00RRGGBB。以四個像素為組，尾端可為任意寬度。 */
static void frame_rgb(guint32 *dst, guint count, GLenum format) {
  guint i = 0;
  const guint aligned = count & ~3u;
  if (format == GL_BGRA_EXT) {
    for (; i < aligned; i += 4)
      for (guint j = 0; j < 4; j++)
        dst[i + j] &= 0xffffff;
    for (; i < count; i++)
      dst[i] &= 0xffffff;
    return;
  }
#if defined(__ARM_NEON)
  for (; i < aligned; i += 4) {
    uint8x16_t rgba = vreinterpretq_u8_u32(vld1q_u32(dst + i));
    uint32x4_t rgb = vshrq_n_u32(vreinterpretq_u32_u8(vrev32q_u8(rgba)), 8);
    vst1q_u32(dst + i, rgb);
  }
#endif
  for (; i < count; i++) {
    guint32 p = dst[i];
    dst[i] = ((p & 255) << 16) | (p & 0xff00) | ((p >> 16) & 255);
  }
}

static gboolean dma_pixels(WPEBuffer *b, guint32 *dst, guint w, guint h) {
  if (!init_egl() || (!readback_fbo && !epoxy_has_gl_extension("GL_OES_EGL_image")))
    return FALSE;
  EGLImageKHR image = wpe_buffer_import_to_egl_image(b, NULL);
  if (image == EGL_NO_IMAGE_KHR)
    return FALSE;
  GLuint texture = 0;
  if (!readback_fbo)
    glGenFramebuffers(1, &readback_fbo);
  glGenTextures(1, &texture);
  if (!readback_fbo || !texture) {
    clear_egl();
    return FALSE;
  }
  glBindTexture(GL_TEXTURE_2D, texture);
  glEGLImageTargetTexture2DOES(GL_TEXTURE_2D, image);
  glBindFramebuffer(GL_FRAMEBUFFER, readback_fbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
  gboolean ok = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
  GLenum format = GL_RGBA;
  GLenum error = glGetError();
  if (ok && error == GL_NO_ERROR) {
    /* GLES 的偏好組合由目前附著的影像決定，前後兩個 WPEBuffer 的格式可不同。 */
    GLint preferred = 0, type = 0;
    glGetIntegerv(GL_IMPLEMENTATION_COLOR_READ_FORMAT, &preferred);
    if (preferred == GL_BGRA_EXT) {
      glGetIntegerv(GL_IMPLEMENTATION_COLOR_READ_TYPE, &type);
      if (type == GL_UNSIGNED_BYTE)
        format = GL_BGRA_EXT;
    }
    glReadPixels(0, 0, w, h, format, GL_UNSIGNED_BYTE, dst);
    error = glGetError();
    if (format == GL_BGRA_EXT && (error == GL_INVALID_OPERATION || error == GL_INVALID_ENUM)) {
      format = GL_RGBA;
      glReadPixels(0, 0, w, h, format, GL_UNSIGNED_BYTE, dst);
      error = glGetError();
    }
  }
  /* 在 FBO 仍綁定時刪除紋理，一併解除附著，當幀借用的 EGLImage 即可交回 WPE。 */
  glDeleteTextures(1, &texture);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  if (error == GL_CONTEXT_LOST)
    clear_egl();
  ok = ok && error == GL_NO_ERROR;
  if (ok)
    frame_rgb(dst, w * h, format);
  return ok;
}
static void emit_frame(WPEBuffer *b, gboolean ready);

static void clear_frame_fence(void) {
  if (frame_fence_source) {
    g_source_remove(frame_fence_source);
    frame_fence_source = 0;
  }
  if (frame_fence_fd >= 0) {
    close(frame_fence_fd);
    frame_fence_fd = -1;
  }
}

static void finish_pending(gboolean ready) {
  g_autoptr(WPEBuffer) b = g_steal_pointer(&pending);
  emit_frame(b, ready);
}

static gboolean frame_fence_ready(gint fd, GIOCondition condition, gpointer explicit_sync) {
  (void)fd;
  frame_fence_source = 0;
  clear_frame_fence();
  const GIOCondition failed = G_IO_ERR | G_IO_HUP | G_IO_NVAL;
  /* 逾時時 condition 為零。隱式同步若不支援輪詢，由 EGL 接手。 */
  gboolean ready = (condition & failed) ? !GPOINTER_TO_INT(explicit_sync) : condition & G_IO_IN;
  finish_pending(ready);
  return G_SOURCE_REMOVE;
}

static void emit_pending(void) {
#ifdef AGENTICOS_WEBVIEW_RENDER_NODE
  if (replay_pixels && !output_source && leased_buffer) {
    replay_pixels = waiting = FALSE;
    g_autoptr(WPEBuffer) replay = g_object_ref(leased_buffer);
    emit_frame(replay,TRUE);
    return;
  }
#endif
  if (waiting || output_source || !pending || frame_fence_source)
    return;
  int fence = wpe_buffer_get_rendering_fence(pending);
  gboolean explicit_sync = fence >= 0;
  if (!explicit_sync && WPE_IS_BUFFER_DMA_BUF(pending)) {
    WPEBufferDMABuf *dma = WPE_BUFFER_DMA_BUF(pending);
    /* 單平面 DMA-BUF 可用 POLLIN 等待寫入完成。多平面的同步仍由 EGL 處理。 */
    if (wpe_buffer_dma_buf_get_n_planes(dma) == 1)
      fence = wpe_buffer_dma_buf_get_fd(dma, 0);
  }
  if (fence < 0) {
    finish_pending(TRUE);
    return;
  }
  struct pollfd pf = {fence, POLLIN, 0};
  int result;
  do {
    result = poll(&pf, 1, 0);
  } while (result < 0 && errno == EINTR);
  if (result != 0) {
    finish_pending((pf.revents & (POLLERR | POLLHUP | POLLNVAL)) || result < 0
                       ? !explicit_sync : (pf.revents & POLLIN) != 0);
    return;
  }
  frame_fence_fd = fcntl(fence, F_DUPFD_CLOEXEC, 0);
  if (frame_fence_fd < 0) {
    finish_pending(!explicit_sync);
    return;
  }
  GSource *source = g_unix_fd_source_new(frame_fence_fd, G_IO_IN | G_IO_ERR | G_IO_HUP | G_IO_NVAL);
  g_source_set_callback(source, G_SOURCE_FUNC(frame_fence_ready), GINT_TO_POINTER(explicit_sync), NULL);
  g_source_set_ready_time(source, g_get_monotonic_time() + FRAME_FENCE_TIMEOUT_MS * G_TIME_SPAN_MILLISECOND);
  frame_fence_source = g_source_attach(source, NULL);
  g_source_unref(source);
}

static gboolean send_packet(struct WebPacket packet, const void *bytes, guint32 **owned);

static gboolean send_game_input(void) {
  if (!game_input || output_source) return TRUE;
  g_autofree char *text = g_steal_pointer(&game_input);
  const struct WebPacket packet = {.type=WEB_GAME_REQUEST,.bytes=strlen(text)};
  return send_packet(packet,text,NULL);
}
static gboolean send_editor_input(void) {
  if (!editor_input || output_source) return TRUE;
  g_autofree char *text = g_steal_pointer(&editor_input);
  const struct WebPacket packet = {.type=WEB_EDITOR_REQUEST,.x=editor_id,.bytes=strlen(text)};
  return send_packet(packet,text,NULL);
}

static gboolean output_ready(gint fd, GIOCondition condition, gpointer unused) {
  (void)unused;
  enum WebIo result = condition & (G_IO_HUP | G_IO_ERR | G_IO_NVAL)
                          ? WEB_IO_ERROR
                          : web_write_part(fd, &output);
  if (result == WEB_IO_WAIT)
    return G_SOURCE_CONTINUE;
  output_source = 0;
  output_borrows_raw = FALSE;
  g_clear_pointer(&output_storage, g_free);
  if (result == WEB_IO_ERROR || !send_game_input() || !send_editor_input())
    g_main_loop_quit(loop);
  else
    emit_pending();
  return G_SOURCE_REMOVE;
}

static gboolean send_packet_parts(struct WebPacket packet, const void *prefix,
                                  size_t prefix_bytes, const void *bytes, guint32 **owned) {
  if (output_source)
    return FALSE;
  output = (struct WebOutput){.header_bytes = sizeof packet + prefix_bytes,
                              .body = bytes, .remaining = packet.bytes - prefix_bytes};
  memcpy(output.header, &packet, sizeof packet);
  if (prefix_bytes)
    memcpy(output.header + sizeof packet, prefix, prefix_bytes);
  enum WebIo result = web_write_part(1, &output);
  if (result != WEB_IO_WAIT)
    return result == WEB_IO_DONE;
  if (owned && *owned) {
    output_storage = g_steal_pointer(owned);
  } else if (last_raw && bytes == last_raw && !prefix_bytes &&
             output.remaining >= packet.bytes / 2) {
    /* 完整原始畫格的基底在輸出完成前不會被下一幀改寫。短尾端仍複製，
     * 避免通道長時間阻塞時為少量資料保留整張畫面。 */
    output_borrows_raw = TRUE;
  } else if (output.remaining) {
    /* WPE 來源與畫格基底可能先釋放。通道滿載時僅複製尚未送出的內容。 */
    output_storage = g_memdup2(output.body, output.remaining);
    output.body = output_storage;
  }
  output_source = g_unix_fd_add(1, G_IO_OUT | G_IO_ERR | G_IO_HUP, output_ready, NULL);
  return TRUE;
}

static gboolean send_packet(struct WebPacket packet, const void *bytes, guint32 **owned) {
  return send_packet_parts(packet, NULL, 0, bytes, owned);
}

static gboolean send_frame(struct WebPacket packet, const void *data,
                           guint32 **owned) {
  if (!allow_delta || !(packet.type & WEB_RLE_FLAG) ||
      packet.bytes > web_delta_limit(packet.x, packet.y)) {
    g_clear_pointer(&last_runs, g_free);
    return send_packet(packet, data, owned);
  }

  guint words = packet.bytes / sizeof *last_runs;
  struct WebRunDelta part = {0};
  if (last_runs && last_width == packet.x && last_height == packet.y)
    part = web_match_runs(last_runs, last_run_words, data, words);

  g_free(last_runs);
  last_runs = g_realloc_n(g_steal_pointer(owned), words, sizeof *last_runs);
  last_run_words = words;
  last_width = packet.x;
  last_height = packet.y;
  guint retained = part.prefix + part.suffix;
  if (retained <= WEB_RLE_DELTA_HEADER)
    return send_packet(packet, last_runs, NULL);
  const guint32 prefix[] = {part.prefix, part.suffix};
  packet.type |= WEB_RLE_DELTA_FLAG;
  packet.bytes = sizeof prefix + (words - retained) * sizeof *last_runs;
  return send_packet_parts(packet, prefix, sizeof prefix, last_runs + part.prefix, NULL);
}

static guint32 *pack_frame(const void *pixels, guint count, guint *words) {
  const guint limit = count / 2;
  guint capacity = web_run_capacity(count, run_hint);
  struct WebRunPack pack = {0};
  const gboolean large = limit > WEB_RUN_SCRATCH_BYTES / sizeof(guint32);
  if (large && capacity == limit && web_runs_over_budget(pixels, count, pack)) {
    run_hint = (struct WebRunHint){count, limit};
    return NULL;
  }
  g_autofree guint32 *runs = g_new(guint32, capacity);
  gboolean grown = FALSE;
  while (!web_pack_into(runs, pixels, count, capacity, &pack)) {
    guint next = grown ? limit : web_run_growth(count, capacity, pack);
    if (capacity == limit || (large && next == limit && web_runs_over_budget(pixels, count, pack))) {
      run_hint = (struct WebRunHint){count, limit};
      return NULL;
    }
    capacity = next;
    grown = TRUE;
    runs = g_realloc_n(runs, capacity, sizeof *runs);
  }
  run_hint = (struct WebRunHint){count, pack.words};
  *words = pack.words;
  return g_steal_pointer(&runs);
}

enum { WEB_RAW_BASE_MIN = 64 * 1024, WEB_RAW_IDLE_MS = 2000, WEB_RAW_SPANS_MIN = 16 * 1024 };

/* vm/start 在 TCG 下指定模擬 CPU，KVM 使用 host。軟體模擬一次重繪
 * 可能超過兩秒，僅延長不超過 4 MiB 的差分基底，不另存第二張畫格。 */
static gboolean emulated_cpu;
static guint raw_idle_ms(guint width, guint height) {
  return emulated_cpu && (guint64)width * height <= 1024 * 1024 ? 12000 : WEB_RAW_IDLE_MS;
}

static void clear_raw_frame(void) {
  if (raw_idle_timer) {
    g_source_remove(raw_idle_timer);
    raw_idle_timer = 0;
  }
  if (output_borrows_raw) {
    /* 閒置、重新協商或換頁均可提早捨棄基底。由輸出佇列接管所有權。 */
    output_storage = g_steal_pointer(&last_raw);
    output_borrows_raw = FALSE;
  } else {
    g_clear_pointer(&last_raw, g_free);
  }
}

static gboolean release_idle_raw_frame(gpointer unused) {
  (void)unused;
  if (g_get_monotonic_time() < raw_idle_at)
    return G_SOURCE_CONTINUE;
  raw_idle_timer = 0;
  clear_raw_frame();
  return G_SOURCE_REMOVE;
}

static void keep_raw_frame(void) {
  raw_idle_at = g_get_monotonic_time() +
                raw_idle_ms(last_raw_width,last_raw_height) * G_TIME_SPAN_MILLISECOND;
  if (!raw_idle_timer)
    raw_idle_timer = g_timeout_add(WEB_RAW_IDLE_MS / 2, release_idle_raw_frame, NULL);
}

static gboolean send_raw_delta(struct WebPacket packet, const void *pixels, struct WebPixelSpan span) {
  guint32 *changed = last_raw + span.start;
  size_t length = (size_t)span.count * sizeof *changed;
  memcpy(changed, (const guint8 *)pixels + (size_t)span.start * sizeof *changed, length);
  keep_raw_frame();
  g_clear_pointer(&last_runs, g_free);
  packet.type |= WEB_RAW_DELTA_FLAG;
  packet.bytes = sizeof span.start + length;
  return send_packet_parts(packet, &span.start, sizeof span.start, changed, NULL);
}

static gboolean try_raw_spans(struct WebPacket packet, const void *pixels,
                              struct WebPixelSpan outer, size_t single_bytes) {
  struct WebPixelSpan spans[WEB_RAW_MAX_SPANS];
  guint words;
  const size_t limit = MIN(WEB_RAW_DELTA_MAX, MIN(packet.bytes, single_bytes) / 2);
  guint count = web_split_pixels(last_raw, pixels, outer, limit / sizeof *last_raw, spans, &words);
  if (!count) return FALSE;
  g_autofree guint32 *encoded = g_new(guint32, words);
  guint32 *write = encoded;
  for (guint i = 0; i < count; i++) {
    struct WebPixelSpan span = spans[i];
    const guint8 *source = (const guint8 *)pixels + (size_t)span.start * sizeof *write;
    size_t bytes = (size_t)span.count * sizeof *write;
    *write++ = span.start;
    *write++ = span.count;
    memcpy(write, source, bytes);
    memcpy(last_raw + span.start, write, bytes);
    write += span.count;
  }
  keep_raw_frame();
  g_clear_pointer(&last_runs, g_free);
  waiting = TRUE;
  packet.type |= WEB_RAW_SPANS_FLAG;
  packet.bytes = words * sizeof *encoded;
  if (!send_packet(packet, encoded, &encoded))
    g_main_loop_quit(loop);
  return TRUE;
}

/* 高彩度背景上跨多列的游標、捲軸與局部動畫，避免耗盡 128 個水平分區。 */
static gboolean try_raw_rows(struct WebPacket packet, const void *pixels, struct WebPixelSpan outer) {
  struct WebPixelSpan parts[WEB_RAW_MAX_SPANS];
  uint16_t rows[WEB_RAW_MAX_SPANS];
  guint words;
  guint count = web_plan_rows(last_raw,pixels,NULL,outer,packet.x,packet.y,allow_row_groups,parts,rows,&words);
  if (!count) return FALSE;
  g_autofree guint32 *encoded = g_new(guint32, words);
  web_pack_rows(encoded, last_raw, pixels, packet.x, parts, rows, count);
  keep_raw_frame();
  g_clear_pointer(&last_runs, g_free);
  waiting = TRUE;
  packet.type |= WEB_RAW_ROWS_FLAG;
  packet.bytes = words * sizeof *encoded;
  if (!send_packet(packet, encoded, &encoded)) g_main_loop_quit(loop);
  return TRUE;
}

static gboolean try_raw_delta(struct WebPacket packet, const void *pixels) {
  if (!last_raw || last_raw_width != packet.x || last_raw_height != packet.y)
    return FALSE;
  struct WebPixelSpan span = web_changed_pixels(last_raw, pixels, packet.x * packet.y);
  size_t bytes = sizeof span.start + (size_t)span.count * sizeof *last_raw;
  const gboolean tall = span.count > WEB_RAW_MAX_SPANS * packet.x;
  if (allow_raw_rows && tall && try_raw_rows(packet, pixels, span)) return TRUE;
  if (allow_raw_spans && bytes >= WEB_RAW_SPANS_MIN && try_raw_spans(packet, pixels, span, bytes))
    return TRUE;
  /* 每列可能有多個變更。矮區域也會用盡水平分區或超過傳輸預算。
   * 保留既有小封包的快路徑，水平切分失敗才試一次跨列壓縮。 */
  if (allow_raw_rows && !tall && span.count > packet.x && bytes >= WEB_RAW_SPANS_MIN &&
      try_raw_rows(packet, pixels, span)) return TRUE;
  if (bytes > WEB_RAW_DELTA_MAX || bytes > packet.bytes / 2)
    return FALSE;
  waiting = TRUE;
  if (!send_raw_delta(packet, pixels, span))
    g_main_loop_quit(loop);
  return TRUE;
}

#ifdef AGENTICOS_WEBVIEW_RENDER_NODE
static gboolean offer_dma(WPEBuffer *buffer) {
  WPEBufferDMABuf *dma = WPE_BUFFER_DMA_BUF(buffer);
  if (wpe_buffer_dma_buf_get_n_planes(dma) != 1) return FALSE;
  struct DmaFrame frame = {.modifier=wpe_buffer_dma_buf_get_modifier(dma),
    .width=wpe_buffer_get_width(buffer),.height=wpe_buffer_get_height(buffer),
    .format=wpe_buffer_dma_buf_get_format(dma),.stride=wpe_buffer_dma_buf_get_stride(dma,0),
    .offset=wpe_buffer_dma_buf_get_offset(dma,0),.render_minor=render_minor};
  if (!dma_frame_valid(&frame)) return FALSE;
  const struct WebPacket packet = {.type=WEB_FRAME_FD,.x=frame.width,.y=frame.height,.bytes=sizeof frame};
  unsigned char first;
  memcpy(&first,&packet,1);
  struct iovec part = {&first,1};
  if (dma_send_fd(1,&part,1,wpe_buffer_dma_buf_get_fd(dma,0),MSG_DONTWAIT) != 1) return FALSE;
  render_view_lease(view,buffer);
  g_clear_pointer(&last_runs,g_free);
  last_run_words = 0;
  clear_raw_frame();
  output = (struct WebOutput){.header_used=1,.header_bytes=sizeof packet,.body=(const uint8_t *)&frame,
                             .remaining=sizeof frame};
  memcpy(output.header,&packet,sizeof packet);
  waiting = TRUE;
  enum WebIo written = web_write_part(1,&output);
  if (written == WEB_IO_WAIT) {
    output_storage = g_memdup2(output.body,output.remaining);
    output.body = output_storage;
    output_source = g_unix_fd_add(1,G_IO_OUT | G_IO_ERR | G_IO_HUP,output_ready,NULL);
  } else if (written == WEB_IO_ERROR) g_main_loop_quit(loop);
  if (!dma_offered) fprintf(stderr,"WebView DMA-BUF renderD%u fourcc=%08x modifier=%016" G_GINT64_MODIFIER "x\n",
                            render_minor,frame.format,frame.modifier);
  dma_offered = TRUE;
  return TRUE;
}
#endif

static void emit_frame(WPEBuffer *b, gboolean ready) {
  guint w = wpe_buffer_get_width(b), h = wpe_buffer_get_height(b);
  if (!web_size(w, h))
    return;
  g_autofree guint32 *storage = NULL;
  const void *pixels = NULL;
  gboolean dma = WPE_IS_BUFFER_DMA_BUF(b);
#ifdef AGENTICOS_WEBVIEW_RENDER_NODE
  if (ready && dma && dma_mode && offer_dma(b)) return;
#endif
  if (ready && WPE_IS_BUFFER_SHM(b)) {
    WPEBufferSHM *s = WPE_BUFFER_SHM(b);
    gsize n = 0;
    const guint8 *data = g_bytes_get_data(wpe_buffer_shm_get_data(s), &n);
    guint stride = wpe_buffer_shm_get_stride(s);
    if (stride >= w * 4 && n >= (guint64)(h - 1) * stride + w * 4) {
      if (stride == w * 4) {
        // WPE 在本次回呼期間持有畫格，可直接編碼或傳送連續的像素。
        pixels = data;
      } else {
        storage = g_new(guint32, (size_t)w * h);
        for (guint y = 0; y < h; y++)
          memcpy(storage + (size_t)y * w, data + (size_t)y * stride, w * 4);
        pixels = storage;
      }
    }
  } else if (ready && dma) {
    storage = g_new(guint32, (size_t)w * h);
    if (dma_pixels(b, storage, w, h))
      pixels = storage;
  }
#ifdef AGENTICOS_WEBVIEW_RENDER_NODE
  if (leased_buffer) render_view_lease(view,NULL);
#endif
  gboolean ok = pixels != NULL;
  struct WebPacket p = {ok ? (dma ? WEB_FRAME_DMA : WEB_FRAME) : WEB_ERROR, w,
                        h, ok ? w * h * 4 : 0};
  if (ok && allow_raw_delta && try_raw_delta(p, pixels))
    return;
  g_autofree guint32 *runs = NULL;
  const void *data = pixels;
  if (ok && allow_runs && w * h >= 4) {
    guint words;
    runs = pack_frame(pixels, w * h, &words);
    if (runs) {
      p.type |= WEB_RLE_FLAG;
      p.bytes = words * 4;
      data = runs;
    }
  }
  if (ok && !runs && allow_raw_delta && p.bytes > WEB_RAW_BASE_MIN) {
    if (storage) {
      g_free(last_raw);
      last_raw = g_steal_pointer(&storage);
    } else {
      last_raw = g_realloc(last_raw, p.bytes);
      memcpy(last_raw, data, p.bytes);
    }
    last_raw_width = w;
    last_raw_height = h;
    keep_raw_frame();
    /* 輸出可以直接借用基底，直到傳送完畢或基底交由輸出端接管。 */
    data = last_raw;
  } else {
    clear_raw_frame();
  }
  waiting = TRUE;
  if (!send_frame(p, data, data == runs ? &runs : &storage))
    g_main_loop_quit(loop);
}
static void rendered(WPEView *v, WPEBuffer *b, gpointer data) {
  (void)v;
  (void)data;
  if (!html || !web_size(wpe_buffer_get_width(b), wpe_buffer_get_height(b)))
    return;
  clear_frame_fence();
  g_set_object(&pending, b);
  emit_pending();
}
static void released(WPEView *v, WPEBuffer *b, gpointer data) {
  (void)v;
  (void)data;
  /* WPE 釋放後可能重用同一塊顯示記憶體，先取消尚未讀回的畫格。 */
  if (pending == b) {
    clear_frame_fence();
    g_clear_object(&pending);
  }
}
static gboolean announce(unsigned features) {
#ifdef AGENTICOS_WEBVIEW_RENDER_NODE
  int type;
  socklen_t length = sizeof type;
  if (render_minor && getsockopt(1,SOL_SOCKET,SO_TYPE,&type,&length) == 0 && type == SOCK_STREAM)
    features |= WEB_DMA_SUPPORT;
#endif
#ifdef WPE_SETTING_REDUCED_MOTION
  features |= WEB_REDUCED_MOTION_SUPPORT;
#endif
  const struct WebPacket ready = {.type = WEB_READY, .x = features | WEB_SECONDARY_TAP_SUPPORT | WEB_DROP_TEXT_SUPPORT | WEB_NATIVE_SIZE_SUPPORT | WEB_KEY_CONTROL_SUPPORT | WEB_THEME_SUPPORT |
                                   WEB_EDITOR_SUPPORT | WEB_EDITOR_OPEN_SUPPORT | WEB_POINTER_HOVER_SUPPORT | WEB_SLIDE_SUPPORT | WEB_SLIDE_JUMP_SUPPORT | WEB_SLIDE_RANGE_SUPPORT | WEB_SLIDE_POINTER_SUPPORT | WEB_SLIDE_INK_SUPPORT | WEB_SLIDE_COLOR_SUPPORT | WEB_SLIDE_HIGHLIGHT_SUPPORT | WEB_SLIDE_HISTORY_SUPPORT | WEB_SLIDE_SHUFFLE_SUPPORT | WEB_SLIDE_REDO_SUPPORT | WEB_SLIDE_BOOKMARK_SUPPORT | WEB_SLIDE_REVERSE_SUPPORT};
  announced = send_packet(ready, NULL, NULL);
  return announced;
}
static gboolean warm_if_unused(gpointer unused) {
  (void)unused;
  warm_timer = 0;
  if (!html)
    webkit_web_view_load_uri(web, WARM);
  return G_SOURCE_REMOVE;
}
static void cancel_warm_timer(void) {
  if (warm_timer) {
    g_source_remove(warm_timer);
    warm_timer = 0;
  }
}
static void notify_editor_open(void) {
  const char *signal = "window.dispatchEvent(new Event('agenticos-editor-open'))";
  editor_open_waiting = FALSE;
  webkit_web_view_evaluate_javascript(web,signal,-1,NULL,NULL,NULL,NULL,NULL);
}
static void load_changed(WebKitWebView *wv, WebKitLoadEvent phase,
                         gpointer user) {
  (void)user;
  if (phase != WEBKIT_LOAD_FINISHED) return;
  const char *uri = webkit_web_view_get_uri(wv);
  if (!g_strcmp0(uri,PAGE)) {
    page_loaded = TRUE;
    if (allow_editor_open && editor_open_waiting) notify_editor_open();
  } else if (!announced && !g_strcmp0(uri,WARM) &&
             !announce(WEB_RLE_SUPPORT | WEB_RLE_DELTA_SUPPORT | WEB_RAW_DELTA_SUPPORT |
                       WEB_RAW_SPANS_SUPPORT | WEB_RAW_ROWS_SUPPORT | WEB_ROW_GROUPS_SUPPORT))
    g_main_loop_quit(loop);
}
static void scheme(WebKitURISchemeRequest *req, gpointer data) {
  (void)data;
  const char *uri = webkit_uri_scheme_request_get_uri(req);
  gboolean js = !strcmp(uri, SCRIPT) || !strcmp(uri, WARM_SCRIPT);
  const char *body = NULL;
  if (!strcmp(uri, WARM))
    body = "<!doctype html><meta charset=utf-8><button></button><script "
           "src='/warm.js'></script>";
  else if (!strcmp(uri, WARM_SCRIPT))
    body = "document.querySelector('button').textContent=' ';";
  else if (!strcmp(uri, SCRIPT))
    body = script;
  else if (!strcmp(uri, PAGE))
    body = html;
  if (!body) {
    GError *err = g_error_new_literal(G_IO_ERROR, G_IO_ERROR_NOT_FOUND,
                                      "Unknown resource");
    webkit_uri_scheme_request_finish_error(req, err);
    g_error_free(err);
    return;
  }
  size_t n = strlen(body);
  g_autoptr(GInputStream) stream =
      g_memory_input_stream_new_from_data(g_memdup2(body, n), n, g_free);
  g_autoptr(WebKitURISchemeResponse) response =
      webkit_uri_scheme_response_new(stream, n);
  const char *type = js ? "application/javascript" : "text/html";
  SoupMessageHeaders *headers =
      soup_message_headers_new(SOUP_MESSAGE_HEADERS_RESPONSE);
  soup_message_headers_append(headers, "Cache-Control", "no-store");
  soup_message_headers_append(headers, "Content-Type", type);
  soup_message_headers_append(headers, "Content-Language", language);
  soup_message_headers_append(
      headers, "Content-Security-Policy",
      "default-src 'none'; script-src agentic-app://app; style-src "
      "'unsafe-inline'; img-src data:; base-uri 'none'; form-action 'none'; "
      "frame-src about:; frame-ancestors 'none'");
  soup_message_headers_append(headers, "X-Content-Type-Options", "nosniff");
  webkit_uri_scheme_response_set_http_headers(response, headers);
  webkit_uri_scheme_response_set_content_type(response, type);
  webkit_uri_scheme_request_finish_with_response(req, response);
}
static gboolean decide(WebKitWebView *wv, WebKitPolicyDecision *decision,
                       WebKitPolicyDecisionType type, gpointer user) {
  (void)wv;
  (void)user;
  if (type == WEBKIT_POLICY_DECISION_TYPE_NAVIGATION_ACTION ||
      type == WEBKIT_POLICY_DECISION_TYPE_NEW_WINDOW_ACTION) {
    WebKitNavigationAction *a =
        webkit_navigation_policy_decision_get_navigation_action(
            WEBKIT_NAVIGATION_POLICY_DECISION(decision));
    const char *uri =
        webkit_uri_request_get_uri(webkit_navigation_action_get_request(a));
    if (type == WEBKIT_POLICY_DECISION_TYPE_NEW_WINDOW_ACTION ||
        (strcmp(uri, PAGE) && strcmp(uri, WARM) &&
         (!allow_editor || strcmp(uri,"about:srcdoc")))) {
      webkit_policy_decision_ignore(decision);
      return TRUE;
    }
  }
  return FALSE;
}
static gboolean deny(WebKitWebView *v, WebKitPermissionRequest *r,
                     gpointer data) {
  (void)v;
  (void)data;
  webkit_permission_request_deny(r);
  return TRUE;
}
static void terminate_view(WebKitWebView *v,
                           WebKitWebProcessTerminationReason reason,
                           gpointer data) {
  (void)v;
  (void)reason;
  (void)data;
  g_main_loop_quit(loop);
}
static void event(WPEEvent *e) {
  wpe_view_event(view, e);
  wpe_event_unref(e);
}
static void finish_game(int move) {
  if (!game_reply) return;
  if (game_timeout) g_source_remove(game_timeout);
  game_timeout = 0;
  g_clear_pointer(&game_input,g_free);
  g_autoptr(JSCValue) value = jsc_value_new_number(game_context,move);
  webkit_script_message_reply_return_value(game_reply,value);
  g_clear_pointer(&game_reply,webkit_script_message_reply_unref);
  g_clear_object(&game_context);
}
static gboolean expire_game(gpointer unused) {
  (void)unused;
  game_timeout = 0;
  finish_game(-2);
  return G_SOURCE_REMOVE;
}
static gboolean game_message(WebKitUserContentManager *manager, JSCValue *value,
                             WebKitScriptMessageReply *reply, gpointer unused) {
  (void)manager;
  (void)unused;
  g_autofree char *text = jsc_value_is_string(value) ? jsc_value_to_string(value) : NULL;
  if (!html || g_strcmp0(webkit_web_view_get_uri(web),PAGE) || game_reply || !text ||
      strlen(text) > WEB_GAME_LIMIT-12 || text[strspn(text,"0123456789|,-")]) {
    webkit_script_message_reply_return_error_message(reply,"Invalid or busy game request");
    return TRUE;
  }
  if (++game_id == 0) ++game_id;
  game_input = g_strdup_printf("%u|%s",game_id,text);
  game_reply = webkit_script_message_reply_ref(reply);
  game_context = g_object_ref(jsc_value_get_context(value));
  game_timeout = g_timeout_add_seconds(13,expire_game,NULL);
  if (!send_game_input()) finish_game(-2);
  return TRUE;
}
static void finish_editor(const char *text) {
  if (!editor_reply) return;
  g_clear_pointer(&editor_input,g_free);
  g_autoptr(JSCValue) value = jsc_value_new_string(editor_context,text);
  webkit_script_message_reply_return_value(editor_reply,value);
  g_clear_pointer(&editor_reply,webkit_script_message_reply_unref);
  g_clear_object(&editor_context);
}
static gboolean editor_message(WebKitUserContentManager *manager,JSCValue *value,
                                WebKitScriptMessageReply *reply,gpointer unused) {
  (void)manager;
  (void)unused;
  g_autofree char *text = jsc_value_is_string(value) ? jsc_value_to_string(value) : NULL;
  if (!allow_editor || !html || g_strcmp0(webkit_web_view_get_uri(web),PAGE) ||
      editor_reply || !text || !*text || strlen(text) > WEB_EDITOR_FILE_LIMIT+128) {
    webkit_script_message_reply_return_error_message(reply,"Document request unavailable");
    return TRUE;
  }
  if (++editor_id == 0) ++editor_id;
  editor_input = g_steal_pointer(&text);
  editor_reply = webkit_script_message_reply_ref(reply);
  editor_context = g_object_ref(jsc_value_get_context(value));
  if (!send_editor_input()) finish_editor("E\tio");
  return TRUE;
}
#ifdef WPE_SETTING_REDUCED_MOTION
static void set_reduced_motion(bool reduced) {
  g_autoptr(GError) error = NULL;
  WPESettings *settings = wpe_display_get_settings(display);
  if (!wpe_settings_set_boolean(settings, WPE_SETTING_REDUCED_MOTION, reduced,
                                WPE_SETTINGS_SOURCE_APPLICATION, &error)) {
    g_warning("無法套用 WebView 的動態效果設定：%s", error ? error->message : "未知錯誤");
    return;
  }
  if (reduced == (motion_refresh != NULL))
    return;
  /* WPE 2.54 更新偏好時不會重算已開啟文件的媒體查詢。
     加入或移除一條不匹配任何元素的樣式，觸發引擎原生的樣式與媒體查詢更新。 */
  WebKitUserContentManager *manager = webkit_web_view_get_user_content_manager(web);
  if (reduced) {
    const char *pages[] = {PAGE, NULL};
    motion_refresh = webkit_user_style_sheet_new(
        ":not(*){--agenticos-motion-refresh:1}", WEBKIT_USER_CONTENT_INJECT_TOP_FRAME,
        WEBKIT_USER_STYLE_LEVEL_AUTHOR, pages, NULL);
    webkit_user_content_manager_add_style_sheet(manager, motion_refresh);
  } else {
    webkit_user_content_manager_remove_style_sheet(manager, motion_refresh);
    g_clear_pointer(&motion_refresh, webkit_user_style_sheet_unref);
  }
  if (page_loaded) {
    /* 靜止頁面也需要一輪呈現，WebKit 才會發送媒體查詢的 change 事件。 */
    webkit_web_view_evaluate_javascript(web, "requestAnimationFrame(() => {})", -1,
                                        "agenticos-motion", NULL, NULL, NULL, NULL);
  }
}
#endif
static bool set_theme(unsigned preset) {
  char css[WEB_THEME_CSS_MAX];
  if (!web_theme_css(preset,css,sizeof css)) return false;
  const char *pages[] = {PAGE,NULL};
  WebKitUserContentManager *manager = webkit_web_view_get_user_content_manager(web);
  WebKitUserStyleSheet *next = webkit_user_style_sheet_new(css,WEBKIT_USER_CONTENT_INJECT_TOP_FRAME,
      WEBKIT_USER_STYLE_LEVEL_AUTHOR,pages,NULL);
  if (theme_style) {
    webkit_user_content_manager_remove_style_sheet(manager,theme_style);
    webkit_user_style_sheet_unref(theme_style);
  }
  theme_style = next;
  webkit_user_content_manager_add_style_sheet(manager,theme_style);
  if (page_loaded) webkit_web_view_evaluate_javascript(web,"requestAnimationFrame(() => {})",-1,
      "agenticos-theme",NULL,NULL,NULL,NULL);
  return true;
}

static gboolean handle_input(struct WebPacket p, char *received) {
  g_autofree char *body = received;
  guint32 t = (guint32)(g_get_monotonic_time() / 1000);
  switch (p.type) {
  case WEB_FEATURES:
    allow_secondary_tap = !!(p.x & WEB_SECONDARY_TAP_SUPPORT);
    allow_drop_text = !!(p.x & WEB_DROP_TEXT_SUPPORT);
    allow_runs = !!(p.x & WEB_RLE_SUPPORT);
    allow_delta = allow_runs && (p.x & WEB_RLE_DELTA_SUPPORT);
    allow_raw_delta = !!(p.x & WEB_RAW_DELTA_SUPPORT);
    allow_raw_spans = allow_raw_delta && (p.x & WEB_RAW_SPANS_SUPPORT);
    allow_raw_rows = allow_raw_delta && (p.x & WEB_RAW_ROWS_SUPPORT);
    allow_row_groups = allow_raw_rows && (p.x & WEB_ROW_GROUPS_SUPPORT);
    allow_editor = !!(p.x & WEB_EDITOR_SUPPORT);
    allow_editor_open = allow_editor && (p.x & WEB_EDITOR_OPEN_SUPPORT);
    allow_hover = !!(p.x & WEB_POINTER_HOVER_SUPPORT);
    g_clear_pointer(&last_runs, g_free);
    clear_raw_frame();
    run_hint = (struct WebRunHint){0};
    if (p.x & WEB_DIRECT_LOAD) {
      cancel_warm_timer();
      if (p.y && !html)
        webkit_web_view_load_uri(web, WARM);
    }
    break;
  case WEB_SCRIPT:
    g_free(script);
    script = g_steal_pointer(&body);
    break;
  case WEB_LANG:
    if (body && (!strcmp(body, "en") || !strcmp(body, "zh-TW") ||
                 !strcmp(body, "ja") || !strcmp(body, "ko"))) {
      g_strlcpy(language, body, sizeof language);
      const char *langs[] = {language, NULL};
      webkit_web_context_set_preferred_languages(
          webkit_web_view_get_context(web), langs);
    }
    break;
  case WEB_THEME:
    if (p.y || p.bytes || !set_theme(p.x)) return FALSE;
    break;
#ifdef WPE_SETTING_REDUCED_MOTION
  case WEB_REDUCED_MOTION:
    if (p.x > 1 || p.y || p.bytes) return FALSE;
    set_reduced_motion(p.x != 0);
    break;
#endif
  case WEB_LOAD:
    if (!body || !web_size(p.x, p.y))
      return FALSE;
    cancel_warm_timer();
    finish_game(-2);
    finish_editor("C");
    page_loaded = editor_open_waiting = FALSE;
    clear_raw_frame();
    width = p.x;
    height = p.y;
    wpe_toplevel_resize(top, width, height);
    g_free(html);
    html = g_steal_pointer(&body);
    webkit_web_view_load_uri(web, PAGE);
    break;
  case WEB_RESIZE:
    if (web_size(p.x, p.y)) {
      width = p.x;
      height = p.y;
      wpe_toplevel_resize(top, width, height);
    }
    break;
  case WEB_TAP:
  case WEB_SECONDARY_TAP: {
    bool secondary = p.type == WEB_SECONDARY_TAP;
    if (p.bytes || p.x >= width || p.y >= height || (secondary && (!allow_secondary_tap || !page_loaded)))
      break;
    unsigned button = secondary ? 3 : 1;
    event(wpe_event_pointer_move_new(WPE_EVENT_POINTER_MOVE, view,
                                     WPE_INPUT_SOURCE_MOUSE, t, 0, p.x, p.y, 0,
                                     0));
    event(wpe_event_pointer_button_new(
        WPE_EVENT_POINTER_DOWN, view, WPE_INPUT_SOURCE_MOUSE, t,
        secondary ? WPE_MODIFIER_POINTER_BUTTON3 : WPE_MODIFIER_POINTER_BUTTON1,
        button, p.x, p.y, 1));
    event(wpe_event_pointer_button_new(WPE_EVENT_POINTER_UP, view,
                                       WPE_INPUT_SOURCE_MOUSE, t + 1, 0, button, p.x,
                                       p.y, 0));
    break;
  }
  case WEB_POINTER_HOVER:
    if (!allow_hover || !page_loaded || p.bytes) break;
    if (p.x == UINT32_MAX && p.y == UINT32_MAX)
      event(wpe_event_pointer_move_new(WPE_EVENT_POINTER_LEAVE,view,WPE_INPUT_SOURCE_MOUSE,t,0,-1,-1,0,0));
    else if (p.x < width && p.y < height)
      event(wpe_event_pointer_move_new(WPE_EVENT_POINTER_MOVE,view,WPE_INPUT_SOURCE_MOUSE,t,0,p.x,p.y,0,0));
    break;
  case WEB_KEY_DOWN:
  case WEB_KEY_UP:
    event(wpe_event_keyboard_new(
        p.type == WEB_KEY_DOWN ? WPE_EVENT_KEYBOARD_KEY_DOWN
                               : WPE_EVENT_KEYBOARD_KEY_UP,
        view, WPE_INPUT_SOURCE_KEYBOARD, t,
        (p.x & WEB_KEY_CONTROL ? WPE_MODIFIER_KEYBOARD_CONTROL : 0) |
        (p.x & WEB_KEY_SHIFT ? WPE_MODIFIER_KEYBOARD_SHIFT : 0),
        p.x & ~(WEB_KEY_CONTROL | WEB_KEY_SHIFT), p.y));
    break;
  case WEB_ACK:
    if (!output_source) {
      waiting = FALSE;
      emit_pending();
    }
    break;
#ifdef AGENTICOS_WEBVIEW_RENDER_NODE
  case WEB_DMA_MODE:
    if (p.x > 1 || p.y || p.bytes || !render_minor) return FALSE;
    dma_mode = p.x;
    if (!dma_mode && leased_buffer) replay_pixels = TRUE;
    emit_pending();
    break;
#endif
  case WEB_GAME_REPLY: {
    unsigned id;
    int move, end = 0;
    if (body && sscanf(body,"%u|%d%n",&id,&move,&end) == 2 && !body[end] &&
        id == game_id && move >= -2 && move <= WEB_GAME_MAX_INDEX) finish_game(move);
    break;
  }
  case WEB_DROP_TEXT:
    if (allow_drop_text && body && html && page_loaded && p.x<width && p.y<height &&
        !g_strcmp0(webkit_web_view_get_uri(web),PAGE)) {
      // 只透過具名參數傳遞文字。隔離世界中的固定程式只寫入落點的可編輯欄位。
      static const char insert[] =
        "const el=document.elementFromPoint(x,y);"
        "if(!el || el.matches(':disabled') || el.readOnly || el.closest('[inert]'))return;"
        "if(!(el instanceof HTMLTextAreaElement) && !(el instanceof HTMLInputElement &&"
        " ['text','search','url','tel'].includes(el.type) && !/[\\r\\n]/.test(text)))return;"
        "const a=el.selectionStart,b=el.selectionEnd;"
        "if(a===null || b===null || (el.maxLength>=0 && el.value.length-b+a+text.length>el.maxLength))return;"
        "const opts={bubbles:true,inputType:'insertFromDrop',data:text};"
        "if(!el.dispatchEvent(new InputEvent('beforeinput',{...opts,cancelable:true})))return;"
        "el.setRangeText(text,a,b,'end');el.focus();"
        "el.dispatchEvent(new InputEvent('input',opts));";
      GVariantBuilder args;
      g_variant_builder_init(&args,G_VARIANT_TYPE_VARDICT);
      g_variant_builder_add(&args,"{sv}","x",g_variant_new_int32(p.x));
      g_variant_builder_add(&args,"{sv}","y",g_variant_new_int32(p.y));
      g_variant_builder_add(&args,"{sv}","text",g_variant_new_string(body));
      g_autoptr(GVariant) params=g_variant_ref_sink(g_variant_builder_end(&args));
      webkit_web_view_call_async_javascript_function(web,insert,-1,params,"agenticos-drop",NULL,NULL,NULL,NULL);
    }
    break;
  case WEB_EDITOR_REPLY:
    if (allow_editor && body && p.x == editor_id) finish_editor(body);
    break;
  case WEB_EDITOR_CHECK_CLOSE:
    if (allow_editor && html && !g_strcmp0(webkit_web_view_get_uri(web),PAGE)) {
      const char *signal = "window.dispatchEvent(new Event('agenticos-editor-close'))";
      webkit_web_view_evaluate_javascript(web,signal,-1,NULL,NULL,NULL,NULL,NULL);
    }
    break;
  case WEB_SLIDE_RANGE:
  case WEB_SLIDE_ACTION:
    if (allow_editor && page_loaded && !p.bytes &&
        !g_strcmp0(webkit_web_view_get_uri(web),PAGE)) {
      char signal[128];
      if (p.type==WEB_SLIDE_RANGE) {
        if (!p.x || p.x>p.y || p.y>WEB_SLIDE_PAGE_MAX) break;
        snprintf(signal,sizeof signal,"window.dispatchEvent(new CustomEvent('agenticos-slide',{detail:'%u-%u'}))",p.x,p.y);
      } else if (p.x==UINT32_MAX && p.y && p.y<=WEB_SLIDE_PAGE_MAX)
        snprintf(signal,sizeof signal,"window.dispatchEvent(new CustomEvent('agenticos-slide',{detail:%u}))",p.y);
      else if (!p.y && web_slide_action(p.x))
        snprintf(signal,sizeof signal,"window.dispatchEvent(new CustomEvent('agenticos-slide',{detail:'%s'}))",web_slide_action(p.x));
      else break;
      webkit_web_view_evaluate_javascript(web,signal,-1,NULL,NULL,NULL,NULL,NULL);
    }
    break;
  case WEB_EDITOR_OPEN:
    if (allow_editor_open && html) {
      if (page_loaded) notify_editor_open();
      else editor_open_waiting = TRUE;
    }
    break;
  case WEB_EDITOR_POINTER_DOWN:
  case WEB_EDITOR_POINTER_MOVE:
  case WEB_EDITOR_POINTER_UP:
  case WEB_EDITOR_WHEEL_UP:
  case WEB_EDITOR_WHEEL_DOWN:
    if (!allow_editor || p.x >= width || p.y >= height) break;
    if (p.type == WEB_EDITOR_WHEEL_UP || p.type == WEB_EDITOR_WHEEL_DOWN) {
      double delta = p.type == WEB_EDITOR_WHEEL_UP ? -1 : 1;
      event(wpe_event_scroll_new(view,WPE_INPUT_SOURCE_MOUSE,t,0,0,delta,FALSE,FALSE,p.x,p.y));
    } else if (p.type == WEB_EDITOR_POINTER_MOVE) {
      event(wpe_event_pointer_move_new(WPE_EVENT_POINTER_MOVE,view,WPE_INPUT_SOURCE_MOUSE,t,
                                       WPE_MODIFIER_POINTER_BUTTON1,p.x,p.y,0,0));
    } else {
      bool down = p.type == WEB_EDITOR_POINTER_DOWN;
      event(wpe_event_pointer_button_new(down ? WPE_EVENT_POINTER_DOWN : WPE_EVENT_POINTER_UP,
                                         view,WPE_INPUT_SOURCE_MOUSE,t,
                                         down ? WPE_MODIFIER_POINTER_BUTTON1 : 0,1,p.x,p.y,down ? 1 : 0));
    }
    break;
  default:
    return FALSE;
  }
  return TRUE;
}

static gboolean input(gint fd, GIOCondition condition, gpointer unused) {
  (void)unused;
  if (condition & G_IO_NVAL)
    goto end;
  for (unsigned i = 0; i < 16; i++) {
    if (input_header_used < sizeof input_packet) {
      enum WebIo result = web_read_part(fd, &input_packet, sizeof input_packet, &input_header_used);
      if (result == WEB_IO_WAIT)
        return G_SOURCE_CONTINUE;
      if (result == WEB_IO_ERROR || input_packet.bytes > web_command_limit(input_packet.type))
        goto end;
      if (input_packet.bytes)
        input_body = g_malloc0(input_packet.bytes + 1);
    }
    if (input_packet.bytes) {
      enum WebIo result = web_read_part(fd, input_body, input_packet.bytes, &input_body_used);
      if (result == WEB_IO_WAIT)
        return G_SOURCE_CONTINUE;
      if (result == WEB_IO_ERROR || !g_utf8_validate(input_body, input_packet.bytes, NULL))
        goto end;
    }
    input_header_used = input_body_used = 0;
    if (!handle_input(input_packet, g_steal_pointer(&input_body)))
      goto end;
  }
  return G_SOURCE_CONTINUE;
end:
  g_main_loop_quit(loop);
  return G_SOURCE_REMOVE;
}

int main(void) {
  if (geteuid() == 0) {
    fputs("WebView 需要獨立的非特權帳號\n", stderr);
    return 2;
  }
  const char *cpu = g_getenv("AGENTICOS_WEB_CPU");
  emulated_cpu = cpu && *cpu && strcmp(cpu,"host") != 0;
  signal(SIGPIPE, SIG_IGN);
  /* 原生 socket 和 virtio-serial 都可能讓 stdin 與 stdout 共用同一個開啟狀態。 */
  for (int fd = 0; fd <= 1; fd++) {
    int flags = fcntl(fd, F_GETFL);
    if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) {
      perror("設定 WebView 通道");
      return 2;
    }
  }
  loop = g_main_loop_new(NULL, FALSE);
  display = wpe_display_headless_new();
  if (!wpe_display_connect(display, NULL))
    return 2;
#ifdef AGENTICOS_WEBVIEW_RENDER_NODE
  select_render_device();
#endif
  /* 主顯示器提供 GPU 位置與媒體查詢設定，須在建立 WebKit context 前指定。 */
  wpe_display_set_primary(display);
  g_autoptr(WebKitNetworkSession) session =
      webkit_network_session_new_ephemeral();
  g_autoptr(WebKitWebContext) context = webkit_web_context_new();
#ifdef AGENTICOS_WEBVIEW_RENDER_NODE
  const char *nvidia_device = g_getenv("AGENTICOS_WEBVIEW_NVIDIA_DEVICE");
  if (nvidia_device && g_str_has_prefix(nvidia_device,"/dev/nvidia") && nvidia_device[11] &&
      !nvidia_device[11+strspn(nvidia_device+11,"0123456789")]) {
    webkit_web_context_add_path_to_sandbox(context,"/run/agenticos-webview-nvidia",TRUE);
    if (strcmp(nvidia_device,"/dev/nvidia0"))
      webkit_web_context_add_path_to_sandbox(context,nvidia_device,FALSE);
  }
#endif
  webkit_web_context_register_uri_scheme(context, "agentic-app", scheme, NULL,
                                         NULL);
  WebKitSecurityManager *security =
      webkit_web_context_get_security_manager(context);
  webkit_security_manager_register_uri_scheme_as_secure(security,
                                                        "agentic-app");
  web = g_object_new(WEBKIT_TYPE_WEB_VIEW, "web-context", context,
                     "network-session", session, "display", display, NULL);
  WebKitUserContentManager *manager = webkit_web_view_get_user_content_manager(web);
  g_signal_connect(manager,"script-message-with-reply-received::gameAI",G_CALLBACK(game_message),NULL);
  webkit_user_content_manager_register_script_message_handler_with_reply(manager,"gameAI",NULL);
  g_signal_connect(manager,"script-message-with-reply-received::documentEditor",G_CALLBACK(editor_message),NULL);
  webkit_user_content_manager_register_script_message_handler_with_reply(manager,"documentEditor",NULL);
  const char *pages[] = {PAGE, NULL};
  WebKitUserStyleSheet *style = webkit_user_style_sheet_new(
      system_style, WEBKIT_USER_CONTENT_INJECT_TOP_FRAME, WEBKIT_USER_STYLE_LEVEL_AUTHOR, pages, NULL);
  webkit_user_content_manager_add_style_sheet(webkit_web_view_get_user_content_manager(web), style);
  webkit_user_style_sheet_unref(style);
  set_theme(THEME_CLASSIC);
  WebKitUserScript *controls = webkit_user_script_new(
      system_controls, WEBKIT_USER_CONTENT_INJECT_TOP_FRAME, WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_END, pages, NULL);
  webkit_user_content_manager_add_script(manager, controls);
  webkit_user_script_unref(controls);
  WebKitSettings *settings = webkit_web_view_get_settings(web);
  webkit_settings_set_enable_write_console_messages_to_stdout(settings, FALSE);
  webkit_settings_set_enable_developer_extras(settings, FALSE);
  webkit_settings_set_allow_file_access_from_file_urls(settings, FALSE);
  webkit_settings_set_enable_media_stream(settings, FALSE);
  view = webkit_web_view_get_wpe_view(web);
  top = wpe_view_get_toplevel(view);
  if (!top) {
    WPEToplevel *created = wpe_display_create_toplevel(display, 1);
    wpe_view_set_toplevel(view, created);
    g_object_unref(created);
    top = wpe_view_get_toplevel(view);
  }
  wpe_toplevel_resize(top, width, height);
  wpe_view_map(view);
  wpe_view_focus_in(view);
  g_signal_connect(view, "buffer-rendered", G_CALLBACK(rendered), NULL);
  g_signal_connect(view, "buffer-released", G_CALLBACK(released), NULL);
  g_signal_connect(web, "load-changed", G_CALLBACK(load_changed), NULL);
  g_signal_connect(web, "decide-policy", G_CALLBACK(decide), NULL);
  g_signal_connect(web, "permission-request", G_CALLBACK(deny), NULL);
  g_signal_connect(web, "web-process-terminated", G_CALLBACK(terminate_view),
                   NULL);
  g_unix_fd_add(0, G_IO_IN | G_IO_HUP | G_IO_ERR, input, NULL);
  if (g_strcmp0(g_getenv("AGENTICOS_WEBVIEW_LEGACY_WARM"), "1") == 0) {
    webkit_web_view_load_uri(web, WARM);
  } else {
    if (!announce(WEB_RLE_SUPPORT | WEB_DIRECT_LOAD | WEB_RLE_DELTA_SUPPORT |
                  WEB_RAW_DELTA_SUPPORT | WEB_RAW_SPANS_SUPPORT | WEB_RAW_ROWS_SUPPORT | WEB_ROW_GROUPS_SUPPORT))
      return 1;
    /* 舊桌面在預熱時只等候 READY，不傳送文件。保留其背景預熱行為。 */
    warm_timer = g_timeout_add_seconds(3, warm_if_unused, NULL);
  }
  g_main_loop_run(loop);
  finish_game(-2);
  finish_editor("C");
  if (output_source)
    g_source_remove(output_source);
  clear_raw_frame();
  g_clear_pointer(&output_storage, g_free);
  g_clear_pointer(&input_body, g_free);
  g_clear_pointer(&last_runs, g_free);
  clear_frame_fence();
  g_clear_object(&pending);
#ifdef AGENTICOS_WEBVIEW_RENDER_NODE
  g_clear_object(&leased_buffer);
#endif
  g_clear_pointer(&theme_style,webkit_user_style_sheet_unref);
#ifdef WPE_SETTING_REDUCED_MOTION
  g_clear_pointer(&motion_refresh, webkit_user_style_sheet_unref);
#endif
  clear_egl();
  return 0;
}
