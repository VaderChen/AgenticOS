/* 用 Vulkan 函式替身驗證記憶體類型、分配失敗的回退與繪圖資源的生命週期。 */
#define _POSIX_C_SOURCE 200809L
#undef NDEBUG
#include <assert.h>
#include "../linux/graphics/gpu.c"

static size_t requested;
static unsigned creates, destroys;
static bool refuse_buffer;
static bool refuse_allocation;

static VkResult VKAPI_CALL create_test(VkDevice d, const VkBufferCreateInfo *info,
                                       const VkAllocationCallbacks *cb, VkBuffer *out) {
  (void)d;
  (void)cb;
  if (refuse_buffer) {
    refuse_buffer = false;
    return VK_ERROR_OUT_OF_DEVICE_MEMORY;
  }
  requested = info->size;
  *out = (VkBuffer)(uintptr_t)++creates;
  return VK_SUCCESS;
}
static void VKAPI_CALL get_req(VkDevice d, VkBuffer b, VkMemoryRequirements *r) {
  (void)d;
  (void)b;
  *r = (VkMemoryRequirements){.size = requested, .alignment = 64, .memoryTypeBits = 3};
}
static VkResult VKAPI_CALL alloc_mem(VkDevice d, const VkMemoryAllocateInfo *i,
                                     const VkAllocationCallbacks *cb, VkDeviceMemory *m) {
  (void)d;
  (void)cb;
  if (refuse_allocation) {
    refuse_allocation = false;
    return VK_ERROR_OUT_OF_DEVICE_MEMORY;
  }
  *m = (VkDeviceMemory)(uintptr_t)(1 + i->memoryTypeIndex);
  return VK_SUCCESS;
}
static VkResult VKAPI_CALL bind_mem(VkDevice d, VkBuffer b, VkDeviceMemory m, VkDeviceSize offset) {
  (void)d;
  (void)b;
  (void)m;
  assert(offset == 0);
  return VK_SUCCESS;
}
static VkResult VKAPI_CALL map_mem(VkDevice d, VkDeviceMemory m, VkDeviceSize offset,
                                   VkDeviceSize size, VkMemoryMapFlags flags, void **out) {
  (void)d;
  (void)m;
  (void)flags;
  assert(offset == 0 && size == VK_WHOLE_SIZE);
  *out = &requested;
  return VK_SUCCESS;
}
static void VKAPI_CALL unmap(VkDevice d, VkDeviceMemory m) {
  (void)d;
  (void)m;
}
static void VKAPI_CALL destroy(VkDevice d, VkBuffer b, const VkAllocationCallbacks *cb) {
  (void)d;
  (void)b;
  (void)cb;
  ++destroys;
}
static void VKAPI_CALL release(VkDevice d, VkDeviceMemory m, const VkAllocationCallbacks *cb) {
  (void)d;
  (void)m;
  (void)cb;
}
static struct Gpu fake_gpu(void) {
  struct Gpu g = {.CreateBuffer = create_test,
                  .GetBufferMemoryRequirements = get_req,
                  .AllocateMemory = alloc_mem,
                  .BindBufferMemory = bind_mem,
                  .MapMemory = map_mem,
                  .UnmapMemory = unmap,
                  .DestroyBuffer = destroy,
                  .FreeMemory = release};
  g.memory.memoryTypeCount = 2;
  g.memory.memoryTypes[0].propertyFlags =
      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
  g.memory.memoryTypes[1].propertyFlags =
      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
  return g;
}
static void try_staging_growth(void) {
  struct Gpu g = fake_gpu();
  size_t limit = 32 * STAGING_RESERVE, start = 2 * STAGING_RESERVE;
  g.properties.limits.maxStorageBufferRange = (uint32_t)limit;
  VkBufferUsageFlags usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
  struct Buffer *dst = &g.dst;
  unsigned before = creates;
  assert(buffer(&g,dst,start,usage) && dst->capacity == start);
  for (unsigned i = 1; i <= 128; ++i) {
    size_t bytes = start + i*4096;
    assert(buffer(&g,dst,bytes,usage) && dst->capacity >= bytes);
    assert(dst->capacity-bytes < STAGING_GROW_STEP);
  }
  assert(creates-before == 3);

  /* 配置在建立 VkBuffer 後失敗，清除該物件，再按照這次的實際用量重試。 */
  size_t exact = dst->capacity+4096;
  unsigned released = destroys;
  refuse_allocation = true;
  assert(buffer(&g,dst,exact,usage) && dst->capacity == exact && destroys-released == 2);
  size_t cap = exact+2*4096;
  g.properties.limits.maxStorageBufferRange = (uint32_t)cap;
  assert(buffer(&g,dst,exact+4096,usage) && dst->capacity == cap);
  assert(!gpu_idle(&g) && !dst->handle && creates == destroys);

  struct Buffer *src = &g.src;
  assert(buffer(&g,src,64*1024,usage) && src->capacity == 64*1024);
  assert(buffer(&g,src,64*1024+4,usage) && src->capacity == 128*1024);
  free_buffer(&g,src);
  assert(creates == destroys);
}
static void try_staging_shrink(void) {
  struct Gpu g = fake_gpu();
  const size_t large = 3840u*2160*4, medium = 2560u*1440*4;
  struct Buffer *b = &g.dst;
  VkBufferUsageFlags usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
  g.properties.limits.maxStorageBufferRange = (uint32_t)large;
  assert(buffer(&g,b,large,usage));
  for (unsigned i = 0; i < 80; ++i) {
    assert(buffer(&g,b,medium,usage) && b->capacity == large);
    assert(buffer(&g,b,large,usage) && !b->small_requests);
  }
  for (unsigned i = 0; i < 59; ++i)
    assert(buffer(&g,b,medium,usage) && b->capacity == large);
  assert(buffer(&g,b,medium,usage) && b->capacity == medium);
  assert(buffer(&g,b,large,usage) && b->capacity == large);
  gpu_idle(&g);
  assert(!b->handle && creates == destroys);
}
static void try_device_targets(void) {
  struct Gpu g = fake_gpu();
  size_t full = 2 * STAGING_RESERVE;
  struct Buffer *dst = compose_output(&g, full, false);
  assert(dst == &g.dst && dst->mapped);
  unsigned allocated = creates;
  g.properties.deviceType = VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU;
  g.memory.memoryTypes[1].propertyFlags |= VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
  assert(compose_target(&g, dst, full, false) == dst && allocated == creates);
  assert(compose_target(&g, dst, full, true) == dst && allocated == creates);
  g.properties.deviceType = VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;
  assert(compose_target(&g, dst, DEVICE_TARGET_BYTES - 4, false) == dst && allocated == creates);
  assert(compose_target(&g, dst, DOUBLE_DEVICE_TARGET_BYTES - 4, true) == dst && allocated == creates);
  refuse_allocation = true;
  assert(compose_target(&g, dst, full, false) == dst && g.device_dst_unavailable);
  assert(!g.device_dst.handle && !g.device_dst_expires_ms);
  assert(compose_target(&g, dst, full, true) == dst && creates == allocated + 1);
  gpu_idle(&g);
  assert(!g.device_dst_unavailable && !g.dst.handle);

  dst = compose_output(&g, full, false);
  struct Buffer *render = compose_target(&g, dst, full, false);
  assert(render == &g.device_dst && render->handle && !render->mapped && render->capacity == full);
  assert(render->memory == (VkDeviceMemory)(uintptr_t)2 && dst->memory != render->memory);
  assert(g.device_dst_expires_ms && compose_target(&g, dst, full, false) == render);
  g.device_dst_expires_ms = 1;
  expire_idle_targets(&g);
  assert(!render->handle && !g.device_dst_expires_ms && dst->mapped);
  assert(compose_target(&g, dst, DOUBLE_DEVICE_TARGET_BYTES, true) == render);
  assert(render->capacity == DOUBLE_DEVICE_TARGET_BYTES);
  assert(compose_target(&g, dst, DEVICE_TARGET_BYTES - 4, false) == dst);
  assert(compose_target(&g, dst, DEVICE_TARGET_BYTES, false) == render);
  assert(render->capacity == DEVICE_TARGET_BYTES);
  gpu_idle(&g);
  assert(!g.device_dst.handle && creates == destroys);
}
static void try_memory(bool primary_coherent, bool tile_available, bool allocation_failure) {
  enum { FULL = 1200 * 1920 * 4, TILE = 52 * 52 * 4 };
  struct Gpu g = fake_gpu();
  if (primary_coherent)
    g.memory.memoryTypes[0].propertyFlags |= VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
  if (!tile_available)
    g.memory.memoryTypeCount = 1;
  assert(compose_output(&g, FULL, false) == &g.dst);
  assert(g.dst.handle && g.dst.coherent == primary_coherent && !g.tile_dst.handle);
  /* 大圖和非區塊工作皆使用原緩衝區。 */
  assert(compose_output(&g, 128 * 1024 + 4, true) == &g.dst);
  assert(compose_output(&g, TILE, false) == &g.dst);
  assert(compose_output(&g, FULL, false) == &g.dst && !g.dst.small_requests);
  refuse_buffer = allocation_failure;
  struct Buffer *small = compose_output(&g, TILE, true);
  if (!primary_coherent && tile_available && !allocation_failure) {
    assert(small == &g.tile_dst && small->coherent && small->capacity == 65536);
    assert(g.dst.capacity == FULL);
    for (unsigned i = 1; i < 59; i++)
      assert(compose_output(&g, TILE, true) == small);
    assert(g.dst.capacity == FULL && g.dst.small_requests == 59);
    assert(compose_output(&g, TILE, true) == small && !g.dst.handle);
    assert(compose_output(&g, TILE, true) == small && !g.dst.handle);
    assert(compose_output(&g, FULL, false) == &g.dst && g.dst.capacity == FULL);
    /* 擴充失敗時讓較大的提交退回主緩衝區，已配置的小緩衝仍能服務先前的尺寸。 */
    refuse_buffer = true;
    assert(compose_output(&g, 80 * 1024, true) == &g.dst);
    assert(compose_output(&g, TILE, true) == small && small->capacity == 65536);
    refuse_buffer = false;
    gpu_idle(&g);
    assert(!g.tile_dst.handle && !g.tile_dst_unavailable);
    assert(compose_output(&g, FULL, false) == &g.dst);
    assert(compose_output(&g, TILE, true) == small && small->capacity == 65536);
    assert(compose_output(&g, 80 * 1024, true) == small && small->capacity == 128 * 1024);
    unsigned allocated = creates;
    assert(compose_output(&g, 128 * 1024, true) == small && allocated == creates);
    assert(compose_output(&g, 128 * 1024 + 4, true) == &g.dst);
  } else {
    assert(small == &g.dst && !g.tile_dst.handle);
    unsigned allocated = creates;
    assert(compose_output(&g, TILE, true) == small && allocated == creates);
  }
  gpu_idle(&g);
  assert(!g.dst.handle && !g.tile_dst.handle && creates == destroys);
}
static unsigned pools_created, pools_freed;
static VkResult VKAPI_CALL create_pool(VkDevice device, const VkCommandPoolCreateInfo *info,
                                       const VkAllocationCallbacks *cb, VkCommandPool *pool) {
  (void)device; (void)info; (void)cb;
  *pool = (VkCommandPool)(uintptr_t)++pools_created;
  return VK_SUCCESS;
}
static VkResult VKAPI_CALL refuse_commands(VkDevice device, const VkCommandBufferAllocateInfo *info,
                                          VkCommandBuffer *commands) {
  (void)device; (void)info; (void)commands;
  return VK_ERROR_OUT_OF_HOST_MEMORY;
}
static void VKAPI_CALL free_pool(VkDevice device, VkCommandPool pool, const VkAllocationCallbacks *cb) {
  (void)device; (void)cb;
  assert(pool);
  ++pools_freed;
}
static void try_bands(void) {
  struct Gpu g = {.CreateCommandPool = create_pool, .AllocateCommandBuffers = refuse_commands,
                  .DestroyCommandPool = free_pool};
  g.properties.limits.minStorageBufferOffsetAlignment = 256;
  g.properties.limits.nonCoherentAtomSize = 64;
  struct FrameSpec f = {.w=1001, .h=1202};
  struct Buffer dst = {.coherent=true};
  assert(!readback_rows(&g, &f, &dst) && !pools_created);
  dst.coherent = false;
  /* 1001 像素的列寬需以 64 列為單位切分，才同時符合兩種對齊。 */
  g.band.pool = (VkCommandPool)(uintptr_t)1;
  assert(readback_rows(&g, &f, &dst) == 896);
  g.band.pool = VK_NULL_HANDLE;
  assert(!readback_rows(&g, &f, &dst) && pools_created == 1 && pools_freed == 1);
  assert(!readback_rows(&g, &f, &dst) && pools_created == 1);
  assert(!gpu_idle(&g) && !g.band_unavailable);
  assert(!readback_rows(&g, &f, &dst) && pools_created == 2 && pools_freed == 2);
}

static unsigned scene_released;
static void VKAPI_CALL release_framebuffer(VkDevice device, VkFramebuffer fb, const VkAllocationCallbacks *cb) {
  (void)device; (void)cb;
  assert(fb && scene_released == 0);
  ++scene_released;
}
static void VKAPI_CALL release_view(VkDevice device, VkImageView view, const VkAllocationCallbacks *cb) {
  (void)device; (void)cb;
  assert(view && (scene_released == 1 || scene_released == 4));
  ++scene_released;
}
static void VKAPI_CALL release_image(VkDevice device, VkImage image, const VkAllocationCallbacks *cb) {
  (void)device; (void)cb;
  assert(image && (scene_released == 2 || scene_released == 5));
  ++scene_released;
}
static void VKAPI_CALL release_scene_memory(VkDevice device, VkDeviceMemory memory, const VkAllocationCallbacks *cb) {
  (void)device; (void)cb;
  assert(memory && (scene_released == 3 || scene_released == 6));
  ++scene_released;
}
static void try_scene_timeout(void) {
  struct Image attachment = {(VkImage)1,(VkDeviceMemory)2,(VkImageView)3};
  struct Gpu g = {.DestroyFramebuffer = release_framebuffer, .DestroyImageView = release_view,
                  .DestroyImage = release_image, .FreeMemory = release_scene_memory,
                  .framebuffer = (VkFramebuffer)4, .color = attachment, .depth = attachment,
                  .target_width = 1280, .target_height = 800, .scene_expires_ms = UINT64_MAX,
                  .dst.handle = (VkBuffer)5, .scene_pipeline = (VkPipeline)6};
  expire_idle_targets(&g);
  assert(g.framebuffer && !scene_released);
  g.scene_expires_ms = 1;
  expire_idle_targets(&g);
  assert(scene_released == 7 && !g.framebuffer && !g.color.memory && !g.depth.memory);
  assert(!g.target_width && !g.target_height && !g.scene_expires_ms && g.dst.handle && g.scene_pipeline);
  expire_idle_targets(&g);
  assert(scene_released == 7);
}

int main(void) {
  try_staging_shrink();
  try_memory(false, true, false);
  try_memory(true, true, false);
  try_memory(false, false, false);
  try_memory(false, true, true);
  try_staging_growth();
  try_device_targets();
  try_bands();
  try_scene_timeout();
  puts("Vulkan 記憶體同步、顯示記憶體與讀回緩衝、配置回退及目標回收均通過。");
}
