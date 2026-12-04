/* 使用 Vulkan 函式替身，檢查實際送出的範圍，涵蓋非一致記憶體與重用的大型緩衝區。 */
#undef NDEBUG
#include <assert.h>
#include "../linux/graphics/gpu.c"

static unsigned flushes, invalidations;
static VkDeviceSize last_size, last_offset;
static unsigned descriptor_updates, last_bindings, destroyed;

static VkResult VKAPI_CALL record_flush(VkDevice device, uint32_t count,
                                        const VkMappedMemoryRange *range) {
  (void)device;
  assert(count == 1 && range->sType == VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE);
  assert(range->offset == 0 && range->pNext == NULL);
  last_size = range->size;
  ++flushes;
  return VK_SUCCESS;
}

static VkResult VKAPI_CALL record_invalidate(VkDevice device, uint32_t count,
                                             const VkMappedMemoryRange *range) {
  assert(count == 1);
  (void)device;
  last_size = range->size;
  last_offset = range->offset;
  ++invalidations;
  return VK_SUCCESS;
}

static void VKAPI_CALL record_descriptors(VkDevice device, uint32_t count,
                                          const VkWriteDescriptorSet *writes,
                                          uint32_t copies, const VkCopyDescriptorSet *sources) {
  (void)device;
  assert(count >= 1 && count <= 2 && !copies && !sources);
  ++descriptor_updates;
  last_bindings = 0;
  for (unsigned i = 0; i < count; i++) {
    assert(writes[i].dstBinding < 2 && writes[i].descriptorCount == 1);
    assert(writes[i].pBufferInfo->buffer && writes[i].pBufferInfo->range);
    last_bindings |= 1u << writes[i].dstBinding;
  }
}

static void VKAPI_CALL record_destroy(VkDevice device, VkBuffer buffer,
                                     const VkAllocationCallbacks *alloc) {
  (void)device;
  assert(buffer && !alloc);
  ++destroyed;
}

static void descriptor_smoke(void) {
  struct Gpu g = {.UpdateDescriptorSets = record_descriptors, .DestroyBuffer = record_destroy};
  struct Buffer dst = {.handle = (VkBuffer)(uintptr_t)2};
  VkDescriptorBufferInfo ranges[] = {{(VkBuffer)(uintptr_t)1, 0, 4096}, {dst.handle, 0, 4096}};
  update_compose_buffers(&g, &g.compose_set, ranges);
  assert(descriptor_updates == 1 && last_bindings == 3);
  for (unsigned i = 0; i < 120; i++)
    update_compose_buffers(&g, &g.compose_set, ranges);
  assert(descriptor_updates == 1);

  ranges[1].range = 2048;
  update_compose_buffers(&g, &g.compose_set, ranges);
  assert(descriptor_updates == 2 && last_bindings == 2);
  ranges[1].offset = 2048;
  update_compose_buffers(&g, &g.band.set, ranges);
  assert(descriptor_updates == 3 && last_bindings == 3);
  update_compose_buffers(&g, &g.band.set, ranges);
  assert(descriptor_updates == 3);
  free_buffer(&g, &dst);
  assert(destroyed == 1 && !dst.handle);
  update_compose_buffers(&g, &g.band.set, ranges);
  assert(descriptor_updates == 4 && last_bindings == 2);
  ranges[1].offset = 0;
  update_compose_buffers(&g, &g.compose_set, ranges);
  assert(descriptor_updates == 5 && last_bindings == 2);
}

static void compose_capacity_smoke(void) {
  const struct Buffer src = {.handle = (VkBuffer)(uintptr_t)3, .capacity = 8192};
  const struct Buffer dst = {.handle = (VkBuffer)(uintptr_t)4, .capacity = 3072};
  VkDescriptorBufferInfo source = compose_buffer_info(&src, 4096);
  VkDescriptorBufferInfo target = compose_buffer_info(&dst, 4096);
  assert(source.buffer == src.handle && source.offset == 0 && source.range == 4096);
  assert(target.buffer == dst.handle && target.offset == 0 && target.range == 3072);
}

int main(void) {
  struct Gpu g = {.FlushMappedMemoryRanges = record_flush,
                  .InvalidateMappedMemoryRanges = record_invalidate};
  const struct { size_t capacity, used; VkDeviceSize atom, expected; } cases[] = {
    {9216000, 10816, 64, 10816}, {9216000, 10816, 256, 11008},
    {9216000, 4, 65536, 65536}, {9216000, 4, 1, 4},
    {4096, 3856, 256, 4096}, {4100, 4000, 64, 4032},
    {4100, 4097, 64, VK_WHOLE_SIZE}, {4100, 4100, 64, VK_WHOLE_SIZE},
    {4, 4, 256, VK_WHOLE_SIZE},
  };
  unsigned n = sizeof cases / sizeof *cases;
  for (unsigned i = 0; i < n; ++i) {
    g.properties.limits.nonCoherentAtomSize = cases[i].atom;
    struct Buffer b = {.capacity = cases[i].capacity};
    assert(sync_memory(&g, &b, cases[i].used, true));
    assert(flushes == i + 1 && last_size == cases[i].expected);
    assert(sync_memory(&g, &b, cases[i].used, false));
    assert(invalidations == i + 1 && last_offset == 0 && last_size == cases[i].expected);
    b.coherent = true;
    assert(sync_memory(&g, &b, cases[i].used, true));
    assert(sync_memory(&g, &b, cases[i].used, false));
    assert(flushes == i + 1 && invalidations == i + 1);
  }
  struct Buffer dst = {.capacity = 8196};
  g.properties.limits.nonCoherentAtomSize = 256;
  assert(sync_range(&g, &dst, 6144, 2000, false) && last_offset == 6144 && last_size == 2048);
  assert(sync_range(&g, &dst, 6144, 2052, false) && last_offset == 6144 && last_size == VK_WHOLE_SIZE);
  printf("Vulkan 快取同步通過，上傳 %u 次、讀回 %u 次，涵蓋分段起點與配置末端。\n",
         flushes, invalidations);
  descriptor_smoke();
  compose_capacity_smoke();
  puts("Vulkan 描述元重用、分段偏移與緩衝區重建測試通過。");
}
