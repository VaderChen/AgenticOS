#include "driver.h"
#include <dlfcn.h>
int driver_open(struct Driver *d) {
  d->library = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
  if (!d->library)
    return 0;
  d->resolve =
      (PFN_vkGetInstanceProcAddr)dlsym(d->library, "vkGetInstanceProcAddr");
  if (!d->resolve)
    return 0;
  d->create =
      (PFN_vkCreateInstance)d->resolve(VK_NULL_HANDLE, "vkCreateInstance");
  return d->create != NULL;
}
