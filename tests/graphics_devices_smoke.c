/* 在真正的 Vulkan 驅動上模擬多張卡的列舉次序與局部失敗。 */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../linux/graphics/gpu.h"
#define driver_open native_driver_open
#include "../linux/graphics/loader.c"
#undef driver_open

enum Fault { OK, NO_QUEUE, NO_DEPTH, REJECT_CREATE, REJECT_FENCE, REJECT_PIPELINE };
struct Adapter { VkPhysicalDeviceType type; enum Fault fault; const char *name; };
static struct Adapter cards[] = {
  {VK_PHYSICAL_DEVICE_TYPE_CPU, OK, "cpu"},
  {VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU, OK, "virtual"},
  {VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU, OK, "integrated"},
  {VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU, OK, "discrete"},
};
static unsigned count, created, destroyed, fence_failures, pools_freed, attempts[4];
static VkInstance instance;
static VkPhysicalDevice physical;
static enum Fault current;
static PFN_vkGetInstanceProcAddr native;
#define INSTANCE_FN(n) ((PFN_vk##n)native(instance, "vk" #n))

static VkResult VKAPI_CALL enumerate(VkInstance owner, uint32_t *n, VkPhysicalDevice *devices) {
  uint32_t one = 1;
  VkResult result = INSTANCE_FN(EnumeratePhysicalDevices)(owner, &one, &physical);
  if (!one || (result != VK_SUCCESS && result != VK_INCOMPLETE)) return VK_ERROR_INITIALIZATION_FAILED;
  if (devices) {
    assert(*n >= count);
    for (unsigned i = 0; i < count; ++i) devices[i] = (VkPhysicalDevice)&cards[i];
  }
  *n = count;
  return VK_SUCCESS;
}
static void VKAPI_CALL properties(VkPhysicalDevice card, VkPhysicalDeviceProperties *p) {
  const struct Adapter *a = (struct Adapter *)card;
  INSTANCE_FN(GetPhysicalDeviceProperties)(physical, p);
  p->deviceType = a->type;
  snprintf(p->deviceName, sizeof p->deviceName, "%s", a->name);
}
static void VKAPI_CALL queues(VkPhysicalDevice card, uint32_t *n, VkQueueFamilyProperties *p) {
  if (((struct Adapter *)card)->fault == NO_QUEUE) *n = 0;
  else INSTANCE_FN(GetPhysicalDeviceQueueFamilyProperties)(physical, n, p);
}
static void VKAPI_CALL formats(VkPhysicalDevice card, VkFormat f, VkFormatProperties *p) {
  INSTANCE_FN(GetPhysicalDeviceFormatProperties)(physical, f, p);
  if (((struct Adapter *)card)->fault == NO_DEPTH) p->optimalTilingFeatures = 0;
}
static void VKAPI_CALL memory(VkPhysicalDevice card, VkPhysicalDeviceMemoryProperties *p) {
  (void)card;
  INSTANCE_FN(GetPhysicalDeviceMemoryProperties)(physical, p);
}
static VkResult VKAPI_CALL create(VkPhysicalDevice card, const VkDeviceCreateInfo *info,
                                  const VkAllocationCallbacks *a, VkDevice *out) {
  struct Adapter *adapter = (struct Adapter *)card;
  ++attempts[adapter - cards];
  current = adapter->fault;
  if (current == REJECT_CREATE) return VK_ERROR_INITIALIZATION_FAILED;
  VkResult result = INSTANCE_FN(CreateDevice)(physical, info, a, out);
  if (result == VK_SUCCESS) ++created;
  return result;
}
static VkResult VKAPI_CALL fence(VkDevice dev, const VkFenceCreateInfo *info,
                                 const VkAllocationCallbacks *a, VkFence *out) {
  if (current == REJECT_FENCE) {
    ++fence_failures;
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  return INSTANCE_FN(CreateFence)(dev, info, a, out);
}
static VkResult VKAPI_CALL pipelines(VkDevice dev, VkPipelineCache cache, uint32_t n,
                                     const VkComputePipelineCreateInfo *info,
                                     const VkAllocationCallbacks *a, VkPipeline *out) {
  if (current == REJECT_PIPELINE) {
    assert(n == 1);
    *out = VK_NULL_HANDLE;
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  return INSTANCE_FN(CreateComputePipelines)(dev, cache, n, info, a, out);
}
static void VKAPI_CALL destroy_pool(VkDevice d, VkCommandPool p, const VkAllocationCallbacks *a) {
  ++pools_freed;
  INSTANCE_FN(DestroyCommandPool)(d, p, a);
}
static void VKAPI_CALL destroy_device(VkDevice d, const VkAllocationCallbacks *a) {
  ++destroyed;
  INSTANCE_FN(DestroyDevice)(d, a);
}
#define MAP(vk, fn) if (!strcmp(name, "vk" #vk)) return (PFN_vkVoidFunction)fn
static PFN_vkVoidFunction VKAPI_CALL device_proc(VkDevice dev, const char *name) {
  MAP(CreateFence, fence);
  MAP(CreateComputePipelines, pipelines);
  MAP(DestroyCommandPool, destroy_pool);
  MAP(DestroyDevice, destroy_device);
  return INSTANCE_FN(GetDeviceProcAddr)(dev, name);
}
static PFN_vkVoidFunction VKAPI_CALL instance_proc(VkInstance owner, const char *name) {
  instance = owner;
  MAP(EnumeratePhysicalDevices, enumerate);
  MAP(GetPhysicalDeviceProperties, properties);
  MAP(GetPhysicalDeviceQueueFamilyProperties, queues);
  MAP(GetPhysicalDeviceFormatProperties, formats);
  MAP(GetPhysicalDeviceMemoryProperties, memory);
  MAP(CreateDevice, create);
  MAP(GetDeviceProcAddr, device_proc);
  return native(owner, name);
}
int driver_open(struct Driver *d) {
  if (!native_driver_open(d)) return 0;
  native = d->resolve;
  d->resolve = instance_proc;
  return 1;
}
static void expect(bool allow_cpu, const char *name) {
  memset(attempts, 0, sizeof attempts);
  created = destroyed = fence_failures = pools_freed = 0;
  struct Gpu *g = gpu_open(allow_cpu);
  if (name) assert(g && !strcmp(gpu_name(g), name));
  else assert(!g);
  gpu_close(g);
  assert(created == destroyed && created == pools_freed);
}
int main(void) {
  count = 4;
  expect(false, "discrete");
  assert(attempts[3] == 1 && created == 1);
  cards[3].fault = NO_DEPTH;
  expect(false, "integrated");
  assert(!attempts[3] && attempts[2] == 1);
  cards[3].fault = REJECT_CREATE;
  cards[2].fault = REJECT_FENCE;
  expect(false, "virtual");
  assert(attempts[3] == 1 && attempts[2] == 1 && attempts[1] == 1 && fence_failures == 1 && created == 2);
  cards[2].fault = REJECT_PIPELINE;
  expect(false, "virtual");
  assert(attempts[2] == 1 && attempts[1] == 1 && created == 2);
  cards[1].fault = NO_QUEUE;
  expect(false, NULL);
  assert(!attempts[0]);
  expect(true, "cpu");
  cards[2].type = cards[3].type;
  cards[2].fault = cards[3].fault = OK;
  expect(false, "integrated");
  assert(attempts[2] == 1 && !attempts[3]);
  cards[2].fault = REJECT_CREATE;
  expect(false, "discrete");
  assert(attempts[2] == 1 && attempts[3] == 1);
  count = 1;
  expect(false, NULL);
  expect(true, "cpu");
  cards[0] = (struct Adapter){VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU, OK, "single"};
  expect(false, "single");
  puts("多 GPU 優先序、等級內排序、深度格式、建立失敗、部分資源清理及單裝置回歸通過");
}
