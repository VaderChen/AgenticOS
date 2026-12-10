#pragma once

#include <gbm.h>
#include <glob.h>
#include <sys/stat.h>
#include <wpe/headless/WPEToplevelHeadless.h>
#include <wpe/headless/WPEViewHeadless.h>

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
  return g_object_new(WPE_TYPE_VIEW_HEADLESS, "display", self, NULL);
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

static WPEDisplay *render_display_new(void) {
  /* 沙箱只掛載渲染節點。WPE 2.54 的預設探索要求同時看見 KMS 節點。 */
  WPEDisplay *display = NULL;
  glob_t nodes = {0};
  if (glob("/dev/dri/renderD[0-9]*", 0, NULL, &nodes) == 0) {
    for (size_t i = 0; i < nodes.gl_pathc && !display; i++)
      display = render_display_for_node(nodes.gl_pathv[i]);
  }
  globfree(&nodes);
  return display;
}
