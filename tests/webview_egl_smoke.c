#define _GNU_SOURCE
#undef NDEBUG
#include <assert.h>
#include <epoxy/egl.h>
#include <epoxy/gl.h>

/* 只有選定的 EGL 或 GLES 呼叫會失敗，其餘照常在 WPE 顯示器上執行。 */
enum fault { NONE, SURFACE, CONTEXT, MAKE_CURRENT };
static enum fault fail;
static unsigned live_surfaces, live_contexts;
static unsigned bind_calls, current_calls;
static unsigned framebuffer_names, rgba_reads, bgra_reads;
static int fail_image, reject_bgra, packed_bgra, lost_context;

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
#undef eglCreatePbufferSurface
#undef eglCreateContext
#undef eglMakeCurrent
#undef eglBindAPI
#undef eglDestroySurface
#undef eglDestroyContext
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
#define main service_main
#include "../linux/webview/service.c"
#undef main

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

int main(void) {
  display = wpe_display_headless_new();
  assert(wpe_display_connect(display, NULL));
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
  clear_egl();
  assert(epoxy_eglDestroyContext(d, other_context));
  assert(epoxy_eglDestroySurface(d, other_surface));
  check_empty();
  g_clear_object(&display);
  puts("EGL 三種初始化失敗、資源釋放、上下文切換及重新綁定後的像素讀回通過。");
  return 0;
}
