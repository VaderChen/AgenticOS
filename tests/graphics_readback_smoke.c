/* 用 Vulkan 函式替身驗證記憶體類型、分配失敗的回退與小區域緩衝區的生命週期。 */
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
int main(void) {
  try_memory(false, true, false);
  try_memory(true, true, false);
  try_memory(false, false, false);
  try_memory(false, true, true);
  try_staging_growth();
  try_bands();
  puts("一致記憶體、小區塊重用、緩衝區增長與縮小、配置失敗回退、待機回收均通過。");
}
