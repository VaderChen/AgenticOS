/* SSH 測試沒有掛載權限。僅在測試程序中選用與板端啟動器相同的配置器。 */
#include <dlfcn.h>
#include <errno.h>
#include <hardware/hardware.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>

static pthread_once_t once = PTHREAD_ONCE_INIT;
static const hw_module_t *allocator;
static int (*lookup)(const char *, const hw_module_t **);

static void load_modules(void) {
  void *hardware = dlopen("libhardware.so", RTLD_NOW | RTLD_LOCAL);
  if (hardware)
    lookup = dlsym(hardware, "hw_get_module");
  void *lib = dlopen("/vendor/lib64/hw/gralloc.msm8953.so", RTLD_NOW | RTLD_LOCAL);
  if (!lib) {
    fprintf(stderr, "配置器載入失敗 %s\n", dlerror());
    return;
  }
  hw_module_t *m = dlsym(lib, HAL_MODULE_INFO_SYM_AS_STR);
  if (!m || m->tag != HARDWARE_MODULE_TAG || !m->id || strcmp(m->id, "gralloc")) {
    dlclose(lib);
    return;
  }
  m->dso = lib;
  allocator = m;
}

int hw_get_module(const char *id, const hw_module_t **module) {
  if (!id || !module)
    return -EINVAL;
  pthread_once(&once, load_modules);
  if (strcmp(id, "gralloc"))
    return lookup && lookup != hw_get_module ? lookup(id, module) : -ENOENT;
  if (!allocator)
    return -ENOENT;
  *module = allocator;
  return 0;
}
