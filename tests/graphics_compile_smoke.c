/* 暫停真驅動的特化建置，驗證同時呈現、建置失敗與關閉中途執行緒的順序。 */
#define _POSIX_C_SOURCE 200809L
#undef NDEBUG
#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "../linux/graphics/gpu.h"
#define driver_open native_driver_open
#include "../linux/graphics/loader.c"
#undef driver_open

static PFN_vkGetInstanceProcAddr native_instance;
static PFN_vkGetPhysicalDeviceProperties native_properties;
static PFN_vkGetDeviceProcAddr native_device;
static PFN_vkCreateComputePipelines native_compute;
static PFN_vkDestroyPipeline native_free_pipeline;
static PFN_vkCmdBindPipeline native_bind;
static PFN_vkDestroyDevice native_destroy;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t signal_build = PTHREAD_COND_INITIALIZER;
enum Scenario { READY, REJECT_BOTH, CLOSE_EARLY, LIMIT_INVOCATIONS, LIMIT_HEIGHT, LIMIT_DRIVER, REJECT_LARGE, RECONFIGURE };
static enum Scenario scenario;
static bool building, release_build;
static unsigned attempted_height[12], attempts;
static bool supports_large;
static VkPipeline live[5], last_bound;
static unsigned live_count, retired;
static bool reject_change;

static VkResult VKAPI_CALL compute(VkDevice d, VkPipelineCache cache, uint32_t n,
    const VkComputePipelineCreateInfo *ci, const VkAllocationCallbacks *cb, VkPipeline *out) {
  if (!ci->stage.pSpecializationInfo) return native_compute(d, cache, n, ci, cb, out);
  pthread_mutex_lock(&lock);
  const VkSpecializationInfo *spec = ci->stage.pSpecializationInfo;
  unsigned height = 0;
  for (unsigned i = 0; i < spec->mapEntryCount; ++i) {
    const VkSpecializationMapEntry *entry = &spec->pMapEntries[i];
    if (entry->constantID == 7) memcpy(&height, (const char *)spec->pData + entry->offset, sizeof height);
  }
  assert(attempts < sizeof attempted_height / sizeof attempted_height[0] && (height == 16 || height == 24));
  attempted_height[attempts++] = height;
  building = true;
  pthread_cond_broadcast(&signal_build);
  while (!release_build) pthread_cond_wait(&signal_build, &lock);
  pthread_mutex_unlock(&lock);
  bool reject = reject_change || scenario == REJECT_BOTH || (scenario == REJECT_LARGE && height == 24);
  VkResult result = reject ? VK_ERROR_INITIALIZATION_FAILED : native_compute(d, cache, n, ci, cb, out);
  pthread_mutex_lock(&lock);
  if (result == VK_SUCCESS && scenario == RECONFIGURE) {
    assert(live_count < sizeof live / sizeof live[0]);
    live[live_count++] = *out;
  }
  building = false;
  pthread_mutex_unlock(&lock);
  return result;
}
static void VKAPI_CALL free_pipeline(VkDevice d, VkPipeline pipeline, const VkAllocationCallbacks *cb) {
  for (unsigned i = 0; i < live_count; ++i) {
    if (live[i] == pipeline) {
      live[i] = live[--live_count];
      ++retired;
      break;
    }
  }
  native_free_pipeline(d,pipeline,cb);
}
static void VKAPI_CALL bind(VkCommandBuffer cmd, VkPipelineBindPoint point, VkPipeline pipeline) {
  if (scenario == READY && !last_bound) {
    /* 首幀錄製通用管線時，背景執行緒已可進入專用管線的編譯。 */
    struct timespec until;
    assert(clock_gettime(CLOCK_REALTIME, &until) == 0);
    until.tv_sec += 5;
    pthread_mutex_lock(&lock);
    while (!building) assert(pthread_cond_timedwait(&signal_build, &lock, &until) == 0);
    pthread_mutex_unlock(&lock);
  }
  last_bound = pipeline;
  native_bind(cmd,point,pipeline);
}
static void VKAPI_CALL destroy(VkDevice d, const VkAllocationCallbacks *cb) {
  pthread_mutex_lock(&lock);
  assert(!building);
  pthread_mutex_unlock(&lock);
  native_destroy(d, cb);
}
static PFN_vkVoidFunction VKAPI_CALL device_function(VkDevice d, const char *name) {
  PFN_vkVoidFunction fn = native_device(d, name);
  if (!strcmp(name, "vkCreateComputePipelines")) {
    native_compute = (PFN_vkCreateComputePipelines)fn;
    return (PFN_vkVoidFunction)compute;
  }
  if (!strcmp(name, "vkDestroyDevice")) {
    native_destroy = (PFN_vkDestroyDevice)fn;
    return (PFN_vkVoidFunction)destroy;
  }
  if (!strcmp(name, "vkDestroyPipeline")) {
    native_free_pipeline = (PFN_vkDestroyPipeline)fn;
    return (PFN_vkVoidFunction)free_pipeline;
  }
  if (!strcmp(name, "vkCmdBindPipeline")) {
    native_bind = (PFN_vkCmdBindPipeline)fn;
    return (PFN_vkVoidFunction)bind;
  }
  return fn;
}
static void VKAPI_CALL properties(VkPhysicalDevice device, VkPhysicalDeviceProperties *p) {
  native_properties(device, p);
  if (scenario == LIMIT_INVOCATIONS) p->limits.maxComputeWorkGroupInvocations = 128;
  if (scenario == LIMIT_HEIGHT) p->limits.maxComputeWorkGroupSize[1] = 16;
  supports_large = p->limits.maxComputeWorkGroupInvocations >= 192 && p->limits.maxComputeWorkGroupSize[1] >= 24;
}
static PFN_vkVoidFunction VKAPI_CALL instance_function(VkInstance i, const char *name) {
  PFN_vkVoidFunction fn = native_instance(i, name);
  if (!strcmp(name, "vkGetPhysicalDeviceProperties")) {
    native_properties = (PFN_vkGetPhysicalDeviceProperties)fn;
    return (PFN_vkVoidFunction)properties;
  }
  if (strcmp(name, "vkGetDeviceProcAddr")) return fn;
  native_device = (PFN_vkGetDeviceProcAddr)fn;
  return (PFN_vkVoidFunction)device_function;
}
int driver_open(struct Driver *d) {
  if (!native_driver_open(d)) return 0;
  if (scenario == LIMIT_DRIVER) d->double_group_limit = 128;
  native_instance = d->resolve;
  d->resolve = instance_function;
  return 1;
}
static void allow_build(void) {
  pthread_mutex_lock(&lock);
  release_build = true;
  pthread_cond_signal(&signal_build);
  pthread_mutex_unlock(&lock);
}
static void *allow_after_close_starts(void *unused) {
  (void)unused;
  struct timespec pause = {.tv_nsec = 100000000};
  nanosleep(&pause, NULL);
  allow_build();
  return NULL;
}
static void render(struct Gpu *g) {
  struct FrameSpec f = {.sw=2,.sh=2,.dw=4,.dh=4,.rotation=90,.format={264,136,8,392},
                        .x=1,.y=1,.w=2,.h=2};
  uint32_t pixels[4];
  const uint32_t source[] = {0, 0x101010, 0x808080, 0xfefefe};
  const uint32_t expected[] = {0xff797979, 0xff2b2b2b, 0xffaaaaaa, 0xff414141};
  assert(gpu_compose(g,&f,source,pixels) && !memcmp(pixels,expected,sizeof expected));
}
static void turn(struct Gpu *g, unsigned rotation, bool rgb565, unsigned count) {
  struct FrameSpec f = {.sw=2,.sh=2,.dw=4,.dh=4,.rotation=rotation,
                        .format={264,136,8,392},.w=4,.h=4};
  if (rgb565) f.format = (struct PixelFormat){181,86,5,0};
  const uint32_t source[4] = {0xff00ff,0xff00ff,0xff00ff,0xff00ff};
  uint32_t pixels[16];
  while (count--) {
    assert(gpu_compose(g,&f,source,pixels));
    for (unsigned i=0;i<16;i++) assert(pixels[i] == (rgb565 ? 0xf81fu : 0xffff00ffu));
  }
}
static void await_compiler(void) {
  pthread_mutex_lock(&lock);
  while (!building) pthread_cond_wait(&signal_build,&lock);
  pthread_mutex_unlock(&lock);
}
static void finish_build(struct Gpu *g) {
  allow_build();
  struct timespec pause = {.tv_nsec = 1000000};
  while (gpu_idle(g)) nanosleep(&pause,NULL);
  release_build = false;
}
static void panel_changes(void) {
  scenario = RECONFIGURE;
  attempts = 0;
  release_build = false;
  struct Gpu *g = gpu_open(true);
  assert(g);
  turn(g,0,false,1);
  await_compiler();
  finish_build(g);
  assert(live_count == 1);
  VkPipeline first = live[0];
  for (unsigned i=0;i<4;i++) {
    turn(g,90,false,2);
    turn(g,0,false,1);
  }
  assert(!gpu_idle(g) && attempts == 1 && last_bound == first);
  turn(g,90,false,3);
  await_compiler();
  turn(g,90,false,2);
  assert(last_bound == first);
  turn(g,0,false,1);
  finish_build(g);
  assert(live_count == 2 && last_bound == first && !retired);
  turn(g,90,false,1);
  assert(last_bound == live[1] && attempts == 2);
  VkPipeline rotated = last_bound;
  reject_change = true;
  turn(g,180,false,3);
  await_compiler();
  finish_build(g);
  reject_change = false;
  unsigned after_rejection = attempts;
  turn(g,180,false,8);
  assert(!gpu_idle(g) && attempts == after_rejection && last_bound == rotated && live_count == 2);
  turn(g,0,false,1);
  turn(g,180,false,4);
  assert(!gpu_idle(g) && attempts == after_rejection && last_bound == first);
  turn(g,90,true,3);
  await_compiler();
  finish_build(g);
  turn(g,90,true,1);
  assert(live_count == 3 && last_bound == live[2]);
  turn(g,270,false,3);
  await_compiler();
  finish_build(g);
  turn(g,270,false,1);
  assert(live_count == 4 && last_bound == live[3]);
  unsigned limit = attempts;
  for (unsigned i=0;i<24;i++) {
    turn(g,0,false,1); assert(last_bound == first);
    turn(g,90,false,1); assert(last_bound == rotated);
    turn(g,90,true,1); assert(last_bound == live[2]);
    turn(g,270,true,4); assert(last_bound == live[2]);
  }
  assert(!gpu_idle(g) && attempts == limit && retired == 0);
  gpu_close(g);
  assert(live_count == 0 && retired == 4);
  /* 關閉時尚在編譯的管線從 worker 返回後同樣只銷毀一次。 */
  g = gpu_open(true);
  assert(g);
  turn(g,0,false,1);
  await_compiler();
  finish_build(g);
  turn(g,90,false,3);
  await_compiler();
  pthread_t later;
  assert(!pthread_create(&later,NULL,allow_after_close_starts,NULL));
  gpu_close(g);
  pthread_join(later,NULL);
  assert(live_count == 0 && retired == 6);
  /* 主格式的四個方向全數保留；不同格式用完額度後仍能繪圖。 */
  attempts = 0;
  release_build = false;
  g = gpu_open(true);
  assert(g);
  for (unsigned angle=0; angle<360; angle+=90) {
    turn(g,angle,false,3);
    await_compiler();
    finish_build(g);
  }
  turn(g,90,true,3);
  await_compiler();
  finish_build(g);
  assert(live_count == 5 && attempts == 5);
  for (unsigned i=0;i<24;i++) {
    for (unsigned angle=0;angle<360;angle+=90) {
      turn(g,angle,false,1);
      assert(last_bound == live[angle/90]);
      turn(g,angle,true,3);
    }
  }
  assert(!gpu_idle(g) && live_count == 5 && attempts == 5);
  gpu_close(g);
  assert(live_count == 0 && retired == 11);
}
int main(void) {
  alarm(80);
  for (scenario=READY; scenario<=REJECT_LARGE; ++scenario) {
    release_build = building = false;
    attempts = 0;
    struct Gpu *g = gpu_open(true);
    assert(g);
    render(g);
    pthread_mutex_lock(&lock);
    while (!building) pthread_cond_wait(&signal_build,&lock);
    pthread_mutex_unlock(&lock);
    render(g);
    assert(gpu_idle(g));
    if (scenario == CLOSE_EARLY) {
      pthread_t later;
      assert(!pthread_create(&later,NULL,allow_after_close_starts,NULL));
      gpu_close(g);
      pthread_join(later,NULL);
    } else {
      allow_build();
      struct timespec pause = {.tv_nsec = 1000000};
      while (gpu_idle(g)) nanosleep(&pause,NULL);
      render(g);
      gpu_close(g);
    }
    assert(attempted_height[0] == (supports_large && scenario != LIMIT_DRIVER ? 24u : 16u));
    if (supports_large && (scenario == REJECT_LARGE || scenario == REJECT_BOTH))
      assert(attempts == 2 && attempted_height[1] == 16);
    else
      assert(attempts == 1);
  }
  panel_changes();
  puts("工作組上限、背景編譯、失敗回退、額滿繪圖、快速轉回重用、關閉中途編譯及快取釋放通過。");
}
