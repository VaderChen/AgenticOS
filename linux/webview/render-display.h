#pragma once

#include <gbm.h>
#include <glob.h>
#include <sys/stat.h>
#include <wpe/headless/WPEToplevelHeadless.h>
#include <wpe/headless/WPEViewHeadless.h>

/* 保留交給桌面的畫格，直到 Vulkan 完成 GPU 複製，或 EGL 已讀回回退畫格。 */
static WPEBuffer *leased_buffer;
typedef struct {
  WPEView parent;
  WPEBuffer *queued, *current;
  GSource *timer;
  gint64 next;
} RenderView;
typedef struct { WPEViewClass parent; } RenderViewClass;
G_DEFINE_TYPE(RenderView,render_view,WPE_TYPE_VIEW)

static void render_view_release(WPEView *view,WPEBuffer *buffer) {
  if (buffer && buffer != leased_buffer) wpe_view_buffer_released(view,buffer);
}

static gboolean render_view_present(gpointer data) {
  RenderView *self = data;
  g_clear_pointer(&self->timer,g_source_unref);
  render_view_release(WPE_VIEW(self),self->current);
  g_clear_object(&self->current);
  self->current = g_steal_pointer(&self->queued);
  self->next = g_get_monotonic_time() + G_USEC_PER_SEC/60;
  wpe_view_buffer_rendered(WPE_VIEW(self),self->current);
  return G_SOURCE_REMOVE;
}

static gboolean render_view_buffer(WPEView *view,WPEBuffer *buffer,const WPERectangle *damage,
                                   guint count,GError **error) {
  (void)damage; (void)count; (void)error;
  RenderView *self = (RenderView *)view;
  if (self->queued != buffer) render_view_release(view,self->queued);
  g_set_object(&self->queued,buffer);
  if (!self->timer) {
    self->timer = g_timeout_source_new(0);
    g_source_set_ready_time(self->timer,self->next);
    g_source_set_callback(self->timer,render_view_present,self,NULL);
    g_source_attach(self->timer,NULL);
  }
  return TRUE;
}

static gboolean render_view_pointer(WPEView *view) { (void)view; return TRUE; }

static void render_view_dispose(GObject *object) {
  RenderView *self = (RenderView *)object;
  if (self->timer) g_source_destroy(self->timer);
  g_clear_pointer(&self->timer,g_source_unref);
  g_clear_object(&self->queued);
  g_clear_object(&self->current);
  G_OBJECT_CLASS(render_view_parent_class)->dispose(object);
}

static void render_view_class_init(RenderViewClass *klass) {
  G_OBJECT_CLASS(klass)->dispose = render_view_dispose;
  WPEViewClass *view = WPE_VIEW_CLASS(klass);
  view->render_buffer = render_view_buffer;
  view->lock_pointer = render_view_pointer;
  view->unlock_pointer = render_view_pointer;
}
static void render_view_init(RenderView *self) { (void)self; }

static void render_view_lease(WPEView *view,WPEBuffer *buffer) {
  if (leased_buffer == buffer) return;
  WPEBuffer *previous = g_steal_pointer(&leased_buffer);
  if (previous && previous != ((RenderView *)view)->current) render_view_release(view,previous);
  g_clear_object(&previous);
  if (buffer) leased_buffer = g_object_ref(buffer);
}

typedef struct {
  WPEDisplay parent;
  WPEDRMDevice *drm;
  struct gbm_device *gbm;
  int fd;
} RenderDisplay;

typedef struct {
  WPEDisplayClass parent;
} RenderDisplayClass;

G_DEFINE_TYPE(RenderDisplay, render_display, WPE_TYPE_DISPLAY)

static gboolean render_display_connect(WPEDisplay *self, GError **error) {
  (void)self;
  (void)error;
  return TRUE;
}

static WPEView *render_display_view(WPEDisplay *self) {
  return g_object_new(render_view_get_type(), "display", self, NULL);
}

static WPEToplevel *render_display_toplevel(WPEDisplay *self, guint max_views) {
  (void)max_views;
  return g_object_new(WPE_TYPE_TOPLEVEL_HEADLESS, "display", self, NULL);
}

static WPEDRMDevice *render_display_drm(WPEDisplay *self) {
  return ((RenderDisplay *)self)->drm;
}

static gpointer render_display_egl(WPEDisplay *display, GError **error) {
  (void)error;
  RenderDisplay *self = (RenderDisplay *)display;
  if (!epoxy_has_egl_extension(EGL_NO_DISPLAY, "EGL_KHR_platform_gbm"))
    return EGL_NO_DISPLAY;
  if (epoxy_has_egl_extension(EGL_NO_DISPLAY, "EGL_EXT_platform_base"))
    return eglGetPlatformDisplayEXT(EGL_PLATFORM_GBM_KHR, self->gbm, NULL);
  return eglGetPlatformDisplay(EGL_PLATFORM_GBM_KHR, self->gbm, NULL);
}

static void render_format_append(RenderDisplay *self,WPEBufferFormatsBuilder **formats,
                                 uint32_t format,uint64_t modifier) {
  struct gbm_bo *bo = gbm_bo_create_with_modifiers2(self->gbm,64,64,format,&modifier,1,GBM_BO_USE_RENDERING);
  if (!bo) return;
  bool supported = gbm_bo_get_modifier(bo) == modifier && gbm_bo_get_plane_count(bo) == 1;
  gbm_bo_destroy(bo);
  if (!supported) return;
  if (!*formats) {
    *formats = wpe_buffer_formats_builder_new(self->drm);
    wpe_buffer_formats_builder_append_group(*formats,NULL,WPE_BUFFER_FORMAT_USAGE_RENDERING);
  }
  wpe_buffer_formats_builder_append_format(*formats,format,modifier);
}

static void render_nvidia_formats(RenderDisplay *self,WPEBufferFormatsBuilder **formats,
                                  EGLDisplay display,uint32_t format) {
  PFNEGLQUERYDMABUFMODIFIERSEXTPROC query =
      (PFNEGLQUERYDMABUFMODIFIERSEXTPROC)eglGetProcAddress("eglQueryDmaBufModifiersEXT");
  EGLuint64KHR modifiers[128];
  EGLBoolean external[128];
  EGLint count;
  if (!query || !query(display,(EGLint)format,G_N_ELEMENTS(modifiers),modifiers,external,&count)) return;
  for (EGLint i = 0; i < count; ++i) {
    uint64_t mod = modifiers[i];
    /* DRM NVIDIA block-linear 的位元 25–23 表示壓縮。使用 EGL 與 Vulkan 可共享的未壓縮像素。 */
    if (!external[i] && mod >> 56 == 0x03 && (mod & 0x10u) && !(mod & (7ULL << 23)))
      render_format_append(self,formats,format,mod);
  }
}

static WPEBufferFormats *render_display_formats(WPEDisplay *display) {
  RenderDisplay *self = (RenderDisplay *)display;
  const uint32_t candidates[] = {DMA_ARGB8888,DMA_XRGB8888};
  WPEBufferFormatsBuilder *formats = NULL;
  /* 首選適合跨卡分享的線性單平面格式，產生端無法建立時再找原生格式。 */
  for (size_t i = 0; i < G_N_ELEMENTS(candidates); ++i)
    render_format_append(self,&formats,candidates[i],0);
  if (!formats && !g_strcmp0(gbm_device_get_backend_name(self->gbm),"nvidia")) {
    EGLDisplay egl = wpe_display_get_egl_display(display,NULL);
    if (egl != EGL_NO_DISPLAY && epoxy_has_egl_extension(egl,"EGL_EXT_image_dma_buf_import_modifiers"))
      for (size_t i = 0; i < G_N_ELEMENTS(candidates); ++i)
        render_nvidia_formats(self,&formats,egl,candidates[i]);
  }
  return formats ? wpe_buffer_formats_builder_end(formats) : NULL;
}

static void render_display_finalize(GObject *object) {
  RenderDisplay *self = (RenderDisplay *)object;
  /* 基底先終止 EGL，之後才釋放它借用的 GBM 裝置。 */
  G_OBJECT_CLASS(render_display_parent_class)->finalize(object);
  g_clear_pointer(&self->drm, wpe_drm_device_unref);
  g_clear_pointer(&self->gbm, gbm_device_destroy);
  if (self->fd >= 0)
    close(self->fd);
}

static void render_display_class_init(RenderDisplayClass *klass) {
  G_OBJECT_CLASS(klass)->finalize = render_display_finalize;
  WPEDisplayClass *display_class = WPE_DISPLAY_CLASS(klass);
  display_class->connect = render_display_connect;
  display_class->create_view = render_display_view;
  display_class->create_toplevel = render_display_toplevel;
  display_class->get_drm_device = render_display_drm;
  display_class->get_egl_display = render_display_egl;
  display_class->get_preferred_buffer_formats = render_display_formats;
}

static void render_display_init(RenderDisplay *self) { self->fd = -1; }

static char *render_display_primary_path(const char *render_node) {
  g_autofree char *render_name = g_path_get_basename(render_node);
  g_autofree char *sysfs = g_build_filename("/sys/class/drm", render_name, "device/drm", NULL);
  g_autoptr(GDir) nodes = g_dir_open(sysfs, 0, NULL);
  if (nodes) {
    const char *name;
    while ((name = g_dir_read_name(nodes))) {
      /* sysfs 同時列有 card0 與 card0-DP-1 等連接器。 */
      if (g_str_has_prefix(name, "card") && name[4] &&
          name[4 + strspn(name + 4, "0123456789")] == '\0')
        return g_build_filename("/dev/dri", name, NULL);
    }
  }
  return g_strdup("");
}

static WPEDisplay *render_display_for_node(const char *node) {
  int fd = open(node, O_RDWR | O_CLOEXEC | O_NOCTTY | O_NOFOLLOW);
  if (fd < 0)
    return NULL;
  struct stat st;
  struct gbm_device *gbm = NULL;
  if (fstat(fd, &st) == 0 && S_ISCHR(st.st_mode))
    gbm = gbm_create_device(fd);
  if (!gbm) {
    close(fd);
    return NULL;
  }
  RenderDisplay *self = g_object_new(render_display_get_type(), NULL);
  self->fd = fd;
  self->gbm = gbm;
  g_autofree char *primary = render_display_primary_path(node);
  self->drm = wpe_drm_device_new(primary, node);
  WPEDisplay *display = WPE_DISPLAY(self);
  if (wpe_display_connect(display, NULL) && wpe_display_get_drm_device(display) &&
      wpe_display_get_preferred_buffer_formats(display))
    return display;
  g_object_unref(display);
  return NULL;
}
