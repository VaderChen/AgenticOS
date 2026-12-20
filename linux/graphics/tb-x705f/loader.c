#include "../driver.h"
#include <dlfcn.h>
#include <hardware/hwvulkan.h>
int driver_open(struct Driver *d) {
  d->library =
      dlopen("/vendor/lib64/hw/vulkan.msm8953.so", RTLD_NOW | RTLD_LOCAL);
  if (!d->library)
    return 0;
  hw_module_t *module = dlsym(d->library, HAL_MODULE_INFO_SYM_AS_STR);
  hwvulkan_device_t *driver = NULL;
  if (!module || module->tag != HARDWARE_MODULE_TAG || !module->methods ||
      module->methods->open(module, HWVULKAN_DEVICE_0,
                            (hw_device_t **)&driver) ||
      !driver)
    return 0;
  d->resolve = driver->GetInstanceProcAddr;
  d->create = driver->CreateInstance;
  /* 原廠驅動可建立 8 × 24 管線，但旋轉後套用色彩修正會出現錯色。 */
  d->double_group_limit = 128;
  return d->create && d->resolve;
}
