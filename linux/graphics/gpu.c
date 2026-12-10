#define _POSIX_C_SOURCE 200809L
#include "gpu.h"
#include "orb-raster.h"
#include "composite_comp.h"
#include "driver.h"
#include "pixels.h"
#include "scene_frag.h"
#include "scene_vert.h"
#include <dlfcn.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define DEVICE_FUNCTIONS(F)                                                        \
  F(DestroyDevice)                                                                 \
  F(GetDeviceQueue)                                                                \
  F(CreateCommandPool) F(DestroyCommandPool) F(AllocateCommandBuffers) F(          \
      ResetCommandBuffer) F(BeginCommandBuffer) F(EndCommandBuffer) F(CreateFence) \
      F(DestroyFence) F(ResetFences) F(WaitForFences) F(QueueSubmit) F(            \
          CreateBuffer) F(DestroyBuffer) F(GetBufferMemoryRequirements)            \
          F(AllocateMemory) F(FreeMemory) F(BindBufferMemory) F(MapMemory) F(      \
              UnmapMemory) F(FlushMappedMemoryRanges)                              \
              F(InvalidateMappedMemoryRanges) F(CreateShaderModule) F(             \
                  DestroyShaderModule) F(CreateDescriptorSetLayout)                \
                  F(DestroyDescriptorSetLayout) F(CreateDescriptorPool) F(         \
                      DestroyDescriptorPool) F(AllocateDescriptorSets)             \
                      F(UpdateDescriptorSets) F(CreatePipelineLayout) F(           \
                          DestroyPipelineLayout) F(CreateComputePipelines)         \
                          F(DestroyPipeline) F(CmdBindDescriptorSets) F(           \
                              CmdBindPipeline) F(CmdPushConstants) F(CmdDispatch)  \
                              F(CmdPipelineBarrier) F(CmdCopyBuffer) F(             \
                                  CreateImage) F(DestroyImage) F(GetImageMemoryRequirements) \
                                  F(BindImageMemory) F(CreateImageView) F(         \
                                      DestroyImageView) F(CreateRenderPass)        \
                                      F(DestroyRenderPass) F(                      \
                                          CreateGraphicsPipelines)                 \
                                          F(CreateFramebuffer) F(                  \
                                              DestroyFramebuffer)                  \
                                              F(CmdBeginRenderPass) F(             \
                                                  CmdEndRenderPass)                \
                                                  F(CmdSetViewport) F(             \
                                                      CmdSetScissor)               \
                                                      F(CmdBindVertexBuffers) F(   \
                                                          CmdDraw)                 \
                                                          F(CmdCopyImageToBuffer)  \
                                                              F(DeviceWaitIdle)

struct Buffer {
  VkBuffer handle;
  VkDeviceMemory memory;
  void *mapped;
  size_t capacity;
  unsigned small_requests;
  bool coherent;
};
struct Image {
  VkImage handle;
  VkDeviceMemory memory;
  VkImageView view;
};
struct ComputeSet {
  VkDescriptorSet handle;
  VkDescriptorBufferInfo buffers[2];
};
struct ComposeConstants {
  struct FrameSpec frame;
  struct OrbRaster raster;
};
_Static_assert(offsetof(struct ComposeConstants, raster) == 96 &&
               sizeof(struct ComposeConstants) == 128, "Vulkan push constants ABI");
struct ReadbackBand {
  VkCommandPool pool;
  VkCommandBuffer commands;
  VkFence fence;
  VkDescriptorPool descriptors;
  struct ComputeSet set;
};
struct Panel {
  uint32_t rotation;
  struct PixelFormat format;
};
struct DoublePipeline {
  struct Panel panel;
  unsigned height;
  VkPipeline handle;
};
enum {
  PANEL_DIRECTIONS = 4, DOUBLE_SLOTS = PANEL_DIRECTIONS + 1,
  PANEL_STABLE_FRAMES = 3, DOUBLE_THREAD_RETRY_FRAMES = 30,
  COMPOSITOR_IDLE_MS = 2000
};
struct Gpu {
  struct Driver driver;
  VkInstance instance;
  VkPhysicalDevice physical;
  VkPhysicalDeviceMemoryProperties memory;
  VkPhysicalDeviceProperties properties;
  VkDevice device;
  VkQueue queue;
  uint32_t family;
  VkCommandPool pool;
  VkCommandBuffer commands;
  VkFence fence;
  PFN_vkDestroyInstance destroy_instance;
#define DECLARE(n) PFN_vk##n n;
  DEVICE_FUNCTIONS(DECLARE)
#undef DECLARE
  struct Buffer src, dst, tile_dst, device_dst;
  bool tile_dst_unavailable, band_unavailable, device_dst_unavailable;
  struct ReadbackBand band;
  VkDescriptorSetLayout descriptors;
  VkDescriptorPool descriptor_pool;
  struct ComputeSet compose_set;
  VkPipelineLayout compute_layout, scene_layout;
  VkPipeline compute_pipeline, scene_pipeline;
  struct DoublePipeline double_cache[DOUBLE_SLOTS], pending_double;
  const struct DoublePipeline *active_double;
  struct PixelFormat native_format;
  struct Panel observed_panel;
  unsigned panel_frames, pending_slot, double_retry_frames;
  bool join_double;
  pthread_t double_thread;
  atomic_bool double_ready;
  VkRenderPass render_pass;
  VkFormat depth_format;
  struct Image color, depth;
  VkFramebuffer framebuffer;
  uint32_t target_width, target_height;
  uint64_t scene_expires_ms, device_dst_expires_ms;
};
static void targets_free(struct Gpu *g);

static uint64_t monotonic_millis(void) {
  struct timespec now;
  if (clock_gettime(CLOCK_MONOTONIC, &now)) return 0;
  return (uint64_t)now.tv_sec * 1000 + (uint64_t)now.tv_nsec / 1000000;
}

#define CHECK(call)                                                            \
  do {                                                                         \
    VkResult checked_result = (call);                                          \
    if (checked_result != VK_SUCCESS) {                                        \
      fprintf(stderr, "Vulkan %s (%d)\n", #call, checked_result);              \
      return false;                                                            \
    }                                                                          \
  } while (0)
#define INFO(tag) .sType = VK_STRUCTURE_TYPE_##tag

static bool compute_setup(struct Gpu *g);
static void device_close(struct Gpu *g);

static bool create_commands(struct Gpu *g, VkCommandPool *pool, VkCommandBuffer *commands, VkFence *fence) {
  VkCommandPoolCreateInfo pi = {
      INFO(COMMAND_POOL_CREATE_INFO),
      .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
      .queueFamilyIndex = g->family};
  CHECK(g->CreateCommandPool(g->device, &pi, NULL, pool));
  VkCommandBufferAllocateInfo ai = {
      INFO(COMMAND_BUFFER_ALLOCATE_INFO), .commandPool = *pool,
      .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
  CHECK(g->AllocateCommandBuffers(g->device, &ai, commands));
  VkFenceCreateInfo fi = {INFO(FENCE_CREATE_INFO)};
  CHECK(g->CreateFence(g->device, &fi, NULL, fence));
  return true;
}

static bool create_logical_device(struct Gpu *g, PFN_vkCreateDevice CreateDevice,
                                  PFN_vkGetDeviceProcAddr GetDeviceProcAddr) {
  float priority = 1;
  VkDeviceQueueCreateInfo qi = {INFO(DEVICE_QUEUE_CREATE_INFO),
                                .queueFamilyIndex = g->family, .queueCount = 1,
                                .pQueuePriorities = &priority};
  VkDeviceCreateInfo di = {INFO(DEVICE_CREATE_INFO), .queueCreateInfoCount = 1,
                           .pQueueCreateInfos = &qi};
  VkDevice device;
  CHECK(CreateDevice(g->physical, &di, NULL, &device));
  g->device = device;
#define RESOLVE(n)                                                             \
  g->n = (PFN_vk##n)GetDeviceProcAddr(g->device, "vk" #n);                     \
  if (!g->n)                                                                   \
    return false;
  DEVICE_FUNCTIONS(RESOLVE)
#undef RESOLVE
  g->GetDeviceQueue(g->device, g->family, 0, &g->queue);
  if (!create_commands(g, &g->pool, &g->commands, &g->fence)) return false;
  return compute_setup(g);
}
static bool device_open(struct Gpu *g, bool allow_cpu) {
  if (!driver_open(&g->driver))
    return false;
  VkApplicationInfo app = {INFO(APPLICATION_INFO),
                           .pApplicationName = "AgenticOS",
                           .apiVersion = VK_API_VERSION_1_0};
  VkInstanceCreateInfo ci = {INFO(INSTANCE_CREATE_INFO),
                             .pApplicationInfo = &app};
  CHECK(g->driver.create(&ci, NULL, &g->instance));
#define INSTANCE(n)                                                            \
  PFN_vk##n n = (PFN_vk##n)g->driver.resolve(g->instance, "vk" #n);            \
  if (!n)                                                                      \
  return false
  INSTANCE(DestroyInstance);
  g->destroy_instance = DestroyInstance;
  INSTANCE(EnumeratePhysicalDevices);
  INSTANCE(GetPhysicalDeviceProperties);
  INSTANCE(GetPhysicalDeviceQueueFamilyProperties);
  INSTANCE(GetPhysicalDeviceMemoryProperties);
  INSTANCE(GetPhysicalDeviceFormatProperties);
  INSTANCE(CreateDevice);
  INSTANCE(GetDeviceProcAddr);
  uint32_t count = 0;
  CHECK(EnumeratePhysicalDevices(g->instance, &count, NULL));
  if (!count || count > 128)
    return false;
  VkPhysicalDevice devices[128];
  CHECK(EnumeratePhysicalDevices(g->instance, &count, devices));
  unsigned char ranks[128];
  for (unsigned i = 0; i < count; i++) {
    VkPhysicalDeviceProperties p;
    GetPhysicalDeviceProperties(devices[i], &p);
    ranks[i] = p.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU     ? 3
             : p.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? 2
             : p.deviceType == VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU    ? 1 : 0;
  }
  // 同等級沿用列舉順序。每次嘗試獨立持有邏輯裝置與資源，完成後才接手。
  for (int rank = 3; rank >= (allow_cpu ? 0 : 1); --rank) {
    for (unsigned i = 0; i < count; ++i) {
      if (ranks[i] != rank)
        continue;
      VkPhysicalDevice physical = devices[i];
      uint32_t n = 0;
      GetPhysicalDeviceQueueFamilyProperties(physical, &n, NULL);
      if (!n || n > 128)
        continue;
      VkQueueFamilyProperties families[128];
      GetPhysicalDeviceQueueFamilyProperties(physical, &n, families);
      uint32_t family = 0;
      const unsigned required = VK_QUEUE_COMPUTE_BIT | VK_QUEUE_GRAPHICS_BIT;
      for (; family < n; ++family)
        if (families[family].queueCount && (families[family].queueFlags & required) == required)
          break;
      if (family == n)
        continue;
      VkFormat depth = VK_FORMAT_UNDEFINED;
      const VkFormat formats[] = {VK_FORMAT_D16_UNORM, VK_FORMAT_D32_SFLOAT};
      for (unsigned j = 0; j < sizeof formats / sizeof *formats; ++j) {
        VkFormatProperties p;
        GetPhysicalDeviceFormatProperties(physical, formats[j], &p);
        if (p.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) {
          depth = formats[j];
          break;
        }
      }
      if (depth == VK_FORMAT_UNDEFINED)
        continue;
      struct Gpu candidate = {.driver = g->driver, .instance = g->instance,
                              .destroy_instance = g->destroy_instance, .physical = physical,
                              .depth_format = depth, .family = family};
      GetPhysicalDeviceProperties(physical, &candidate.properties);
      GetPhysicalDeviceMemoryProperties(physical, &candidate.memory);
      if (create_logical_device(&candidate, CreateDevice, GetDeviceProcAddr)) {
        *g = candidate;
        return true;
      }
      device_close(&candidate);
    }
  }
  return false;
}
static bool allocate(struct Gpu *g, VkMemoryRequirements req,
                     VkMemoryPropertyFlags needed, VkMemoryPropertyFlags prefer,
                     VkDeviceMemory *out, bool *coherent) {
  int best = -1;
  for (uint32_t i = 0; i < g->memory.memoryTypeCount; i++) {
    VkMemoryPropertyFlags flags = g->memory.memoryTypes[i].propertyFlags;
    if (!(req.memoryTypeBits & (1u << i)) || (flags & needed) != needed)
      continue;
    if (best < 0 || (flags & prefer) == prefer)
      best = (int)i;
    if ((flags & prefer) == prefer)
      break;
  }
  if (best < 0)
    return false;
  VkMemoryAllocateInfo ai = {INFO(MEMORY_ALLOCATE_INFO),
                             .allocationSize = req.size,
                             .memoryTypeIndex = (unsigned)best};
  CHECK(g->AllocateMemory(g->device, &ai, NULL, out));
  if (coherent)
    *coherent = (g->memory.memoryTypes[best].propertyFlags &
                 VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) != 0;
  return true;
}
static void free_buffer(struct Gpu *g, struct Buffer *b) {
  if (b->mapped)
    g->UnmapMemory(g->device, b->memory);
  if (b->handle) {
    // Vulkan 可以重用 handle。釋放後即使取得相同數值，也必須重新登錄該緩衝區。
    for (unsigned i = 0; i < 2; i++) {
      if (g->compose_set.buffers[i].buffer == b->handle)
        g->compose_set.buffers[i].buffer = VK_NULL_HANDLE;
      if (g->band.set.buffers[i].buffer == b->handle)
        g->band.set.buffers[i].buffer = VK_NULL_HANDLE;
    }
    g->DestroyBuffer(g->device, b->handle, NULL);
  }
  if (b->memory)
    g->FreeMemory(g->device, b->memory, NULL);
  memset(b, 0, sizeof *b);
}
static bool create_buffer(struct Gpu *g, struct Buffer *b, size_t bytes,
                          VkBufferUsageFlags usage, VkMemoryPropertyFlags needed,
                          VkMemoryPropertyFlags prefer) {
  VkBufferCreateInfo ci = {INFO(BUFFER_CREATE_INFO), .size = bytes,
                           .usage = usage,
                           .sharingMode = VK_SHARING_MODE_EXCLUSIVE};
  CHECK(g->CreateBuffer(g->device, &ci, NULL, &b->handle));
  VkMemoryRequirements req;
  g->GetBufferMemoryRequirements(g->device, b->handle, &req);
  if (!allocate(g, req, needed, prefer, &b->memory, &b->coherent))
    return false;
  CHECK(g->BindBufferMemory(g->device, b->handle, b->memory, 0));
  if (needed & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)
    CHECK(g->MapMemory(g->device, b->memory, 0, VK_WHOLE_SIZE, 0, &b->mapped));
  b->capacity = bytes;
  return true;
}
enum { STAGING_RESERVE = 1024 * 1024, STAGING_SMALL_STEP = 64 * 1024,
       STAGING_GROW_STEP = 256 * 1024, DEVICE_TARGET_BYTES = 128 * 1024,
       DOUBLE_DEVICE_TARGET_BYTES = 16 * 1024 };
static bool buffer_underused(struct Buffer *b, size_t bytes) {
  if (bytes > b->capacity / 4 || b->capacity - bytes < STAGING_RESERVE) {
    b->small_requests = 0;
    return false;
  }
  return ++b->small_requests >= 60;
}
static bool buffer(struct Gpu *g, struct Buffer *b, size_t bytes,
                   VkBufferUsageFlags usage) {
  bool device_output = b == &g->device_dst;
  VkMemoryPropertyFlags needed = device_output ? VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT
                                              : VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT;
  /* 合成結果每幀都由 CPU 讀回，優先使用主機端可快取的記憶體。 */
  VkMemoryPropertyFlags prefer = device_output ? 0 : b == &g->dst ? VK_MEMORY_PROPERTY_HOST_CACHED_BIT
                                                                 : VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
  if (bytes > b->capacity) {
    size_t capacity = bytes;
    size_t limit = g->properties.limits.maxStorageBufferRange;
    if (b->capacity && bytes >= STAGING_SMALL_STEP && bytes < limit) {
      /* 重用視窗連續放大所需的容量。首次配置及靜止後縮小仍使用實際用量。 */
      size_t step = bytes < STAGING_RESERVE ? STAGING_SMALL_STEP : STAGING_GROW_STEP;
      size_t spare = (step - bytes % step) % step;
      capacity += spare < limit-bytes ? spare : limit-bytes;
    }
    free_buffer(g, b);
    if (create_buffer(g, b, capacity, usage, needed, prefer)) return true;
    free_buffer(g, b);
    if (capacity != bytes && create_buffer(g, b, bytes, usage, needed, prefer)) return true;
    free_buffer(g, b);
    return false;
  }
  /* 連續小範圍更新才縮小，短暫開關選單仍沿用原緩衝。 */
  if (buffer_underused(b, bytes)) {
    b->small_requests = 0;
    struct Buffer next = {0};
    if (create_buffer(g, &next, bytes, usage, needed, prefer)) {
      free_buffer(g, b);
      *b = next;
    } else {
      free_buffer(g, &next);
    }
  }
  return true;
}
/* 小區塊的讀回量有限。如果主緩衝區缺乏一致性，才嘗試使用另一塊一致記憶體，
   省下每次 Vulkan 快取同步。先按用量配置，擴充失敗時仍可沿用原來的小緩衝區。 */
static struct Buffer *compose_output(struct Gpu *g, size_t bytes, bool tile) {
  const size_t small = 64 * 1024, limit = 128 * 1024;
  VkBufferUsageFlags usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
  if (tile && bytes <= limit &&
      (g->tile_dst.handle || (g->dst.capacity && !g->dst.coherent))) {
    if (bytes > g->tile_dst.capacity && !g->tile_dst_unavailable) {
      size_t capacity = small;
      while (capacity < bytes) capacity *= 2;
      struct Buffer next = {0};
      if (create_buffer(g, &next, capacity, usage, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT,
                        VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) && next.coherent) {
        free_buffer(g, &g->tile_dst);
        g->tile_dst = next;
      } else {
        free_buffer(g, &next);
        g->tile_dst_unavailable = true;
      }
    }
    if (bytes <= g->tile_dst.capacity) {
      if (buffer_underused(&g->dst, bytes)) free_buffer(g, &g->dst);
      return &g->tile_dst;
    }
  }
  return buffer(g, &g->dst, bytes, usage) ? &g->dst : NULL;
}
static void expire_idle_targets(struct Gpu *g) {
  if (!g->scene_expires_ms && !g->device_dst_expires_ms) return;
  uint64_t now = monotonic_millis();
  if (g->scene_expires_ms && now >= g->scene_expires_ms) targets_free(g);
  if (g->device_dst_expires_ms && now >= g->device_dst_expires_ms) {
    free_buffer(g, &g->device_dst);
    g->device_dst_expires_ms = 0;
  }
}
static struct Buffer *compose_target(struct Gpu *g, struct Buffer *dst, size_t bytes,
                                     bool double_scale) {
  /* 兩倍縮放的每個工作項目跨列寫入多個像素，較小區域也適合先寫入顯示記憶體。 */
  size_t minimum_bytes = double_scale ? DOUBLE_DEVICE_TARGET_BYTES : DEVICE_TARGET_BYTES;
  if (bytes < minimum_bytes || g->properties.deviceType != VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ||
      g->device_dst_unavailable) return dst;
  VkBufferUsageFlags usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
  if (!buffer(g, &g->device_dst, bytes, usage)) {
    g->device_dst_unavailable = true;
    return dst;
  }
  g->device_dst_expires_ms = monotonic_millis() + COMPOSITOR_IDLE_MS;
  return &g->device_dst;
}
static bool sync_range(struct Gpu *g, struct Buffer *b, size_t offset, size_t bytes, bool upload) {
  if (b->coherent)
    return true;
  /* 呼叫端保證起點對齊快取單位。末端向上對齊，若落在
     不完整的單位內則同步到配置末端。局部更新可重用上一幀的大緩衝區。 */
  VkDeviceSize atom = g->properties.limits.nonCoherentAtomSize;
  VkDeviceSize pad = (-(VkDeviceSize)(offset + bytes)) & (atom - 1);
  VkMappedMemoryRange range = {INFO(MAPPED_MEMORY_RANGE), .memory = b->memory, .offset = offset,
                               .size = pad <= b->capacity - offset - bytes ? bytes + pad : VK_WHOLE_SIZE};
  CHECK(upload ? g->FlushMappedMemoryRanges(g->device, 1, &range)
               : g->InvalidateMappedMemoryRanges(g->device, 1, &range));
  return true;
}
static bool sync_memory(struct Gpu *g, struct Buffer *b, size_t bytes, bool upload) {
  return sync_range(g, b, 0, bytes, upload);
}
static bool begin(struct Gpu *g, VkCommandBuffer commands) {
  CHECK(g->ResetCommandBuffer(commands, 0));
  VkCommandBufferBeginInfo bi = {INFO(COMMAND_BUFFER_BEGIN_INFO),
                                 .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
  CHECK(g->BeginCommandBuffer(commands, &bi));
  return true;
}
static bool submit(struct Gpu *g, VkCommandBuffer commands, VkFence fence,
                   VkPipelineStageFlags stage, VkAccessFlags writes) {
  VkMemoryBarrier barrier = {INFO(MEMORY_BARRIER), .srcAccessMask = writes, .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
  g->CmdPipelineBarrier(commands, stage, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &barrier, 0, NULL, 0, NULL);
  CHECK(g->EndCommandBuffer(commands));
  CHECK(g->ResetFences(g->device, 1, &fence));
  VkSubmitInfo si = {INFO(SUBMIT_INFO), .commandBufferCount = 1, .pCommandBuffers = &commands};
  CHECK(g->QueueSubmit(g->queue, 1, &si, fence));
  return true;
}
static bool submit_compose(struct Gpu *g, VkCommandBuffer commands, VkFence fence,
                           const struct Buffer *render, const struct Buffer *dst,
                           size_t offset, size_t length) {
  if (render == dst)
    return submit(g, commands, fence, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT);
  VkMemoryBarrier ready = {INFO(MEMORY_BARRIER), .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
                           .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT};
  g->CmdPipelineBarrier(commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                        VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &ready, 0, NULL, 0, NULL);
  VkBufferCopy region = {offset, offset, length};
  g->CmdCopyBuffer(commands, render->handle, dst->handle, 1, &region);
  return submit(g, commands, fence, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
}
static bool wait_readback(struct Gpu *g, VkFence fence, struct Buffer *dst,
                          size_t offset, size_t length) {
  CHECK(g->WaitForFences(g->device, 1, &fence, VK_TRUE, 3000000000ULL));
  return sync_range(g, dst, offset, length, false);
}
static bool readback(struct Gpu *g, VkFence fence, struct Buffer *dst, uint32_t *out,
                     size_t offset, size_t length, unsigned pixel_bytes) {
  if (!wait_readback(g, fence, dst, offset, length)) return false;
  size_t first = offset / sizeof(uint32_t);
  graphics_store_panel_pixels((uint8_t *)out + first * pixel_bytes,
                              (const uint32_t *)dst->mapped + first,
                              length / sizeof(uint32_t), pixel_bytes);
  return true;
}
static bool finish(struct Gpu *g, VkPipelineStageFlags stage, VkAccessFlags writes,
                   struct Buffer *dst, uint32_t *out, size_t length, unsigned pixel_bytes) {
  return submit(g, g->commands, g->fence, stage, writes) &&
         readback(g, g->fence, dst, out, 0, length, pixel_bytes);
}
static bool shader(struct Gpu *g, const uint32_t *code, size_t size,
                   VkShaderModule *out) {
  VkShaderModuleCreateInfo ci = {INFO(SHADER_MODULE_CREATE_INFO),
                                 .codeSize = size, .pCode = code};
  CHECK(g->CreateShaderModule(g->device, &ci, NULL, out));
  return true;
}
enum { COMPUTE_GROUP = 8, BASE_DOUBLE_HEIGHT = 16, WIDE_DOUBLE_HEIGHT = 24 };
static unsigned double_group_height(const VkPhysicalDeviceLimits *limits) {
  /* 兩倍縮放時每個工作項產生四個像素，相鄰工作項共用一列及一欄角點。 */
  if (limits->maxComputeWorkGroupInvocations >= COMPUTE_GROUP * WIDE_DOUBLE_HEIGHT &&
      limits->maxComputeWorkGroupSize[0] >= COMPUTE_GROUP &&
      limits->maxComputeWorkGroupSize[1] >= WIDE_DOUBLE_HEIGHT &&
      limits->maxComputeSharedMemorySize >= (COMPUTE_GROUP+1) * (WIDE_DOUBLE_HEIGHT+1) * sizeof(uint32_t))
    return WIDE_DOUBLE_HEIGHT;
  return BASE_DOUBLE_HEIGHT;
}
static bool compute_pipeline(struct Gpu *g, const struct DoublePipeline *special, VkPipeline *out) {
  VkShaderModule module;
  if (!shader(g, composite_comp, sizeof composite_comp, &module))
    return false;
  // ID 0–7 與 composite.comp 的縮放、面板配置及工作組寬高相對應。
  uint32_t values[] = {VK_TRUE, 0, 0, 0, 0, 0, COMPUTE_GROUP, 0};
  if (special) {
    values[1] = special->panel.rotation;
    values[2] = special->panel.format.red;
    values[3] = special->panel.format.green;
    values[4] = special->panel.format.blue;
    values[5] = special->panel.format.alpha;
    values[7] = special->height;
  }
  enum { CONSTANTS = sizeof values / sizeof values[0] };
  VkSpecializationMapEntry entries[CONSTANTS];
  for (uint32_t i = 0; i < CONSTANTS; ++i)
    entries[i] = (VkSpecializationMapEntry){i, i * sizeof values[0], sizeof values[0]};
  VkSpecializationInfo specialization = {.mapEntryCount = CONSTANTS, .pMapEntries = entries,
                                         .dataSize = sizeof values, .pData = values};
  VkComputePipelineCreateInfo ci = {
      INFO(COMPUTE_PIPELINE_CREATE_INFO), .layout = g->compute_layout,
      .stage = {INFO(PIPELINE_SHADER_STAGE_CREATE_INFO),
                .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = module,
                .pName = "main", .pSpecializationInfo = special ? &specialization : NULL}};
  VkResult vr = g->CreateComputePipelines(g->device, VK_NULL_HANDLE, 1, &ci, NULL, out);
  g->DestroyShaderModule(g->device, module, NULL);
  CHECK(vr);
  return true;
}
/* 這個執行緒只建立私有 shader module 和管線。佇列與指令都由呈現執行緒持有。 */
static void *build_double(void *context) {
  struct Gpu *g = context;
  struct DoublePipeline *pending = &g->pending_double;
  if (!compute_pipeline(g, pending, &pending->handle) && pending->height != BASE_DOUBLE_HEIGHT) {
    pending->height = BASE_DOUBLE_HEIGHT;
    compute_pipeline(g, pending, &pending->handle);
  }
  atomic_store_explicit(&g->double_ready, true, memory_order_release);
  return NULL;
}
static bool same_format(const struct PixelFormat *a, const struct PixelFormat *b) {
  return a->red == b->red && a->green == b->green && a->blue == b->blue && a->alpha == b->alpha;
}
static bool same_panel(const struct Panel *a, const struct Panel *b) {
  return a->rotation == b->rotation && same_format(&a->format, &b->format);
}
/* 首次出現的面板格式預留四個方向。其餘格式共用一個槽，額滿走動態著色。 */
static int panel_slot(const struct Gpu *g, const struct Panel *panel) {
  if (same_format(&panel->format, &g->native_format) && panel->rotation < 360 && panel->rotation % 90 == 0)
    return (int)(panel->rotation / 90);
  const struct DoublePipeline *other = &g->double_cache[PANEL_DIRECTIONS];
  return !other->height || same_panel(panel, &other->panel) ? PANEL_DIRECTIONS : -1;
}
static void collect_double(struct Gpu *g) {
  if (!g->join_double || !atomic_load_explicit(&g->double_ready, memory_order_acquire)) return;
  pthread_join(g->double_thread, NULL);
  g->join_double = false;
  struct DoublePipeline *slot = &g->double_cache[g->pending_slot];
  if (g->pending_double.handle) {
    *slot = g->pending_double;
    if (!g->active_double || same_panel(&slot->panel, &g->observed_panel)) g->active_double = slot;
  }
  g->pending_double = (struct DoublePipeline){0};
}
static int observe_double(struct Gpu *g, const struct FrameSpec *f) {
  struct Panel panel = {f->rotation, f->format};
  bool first = !g->panel_frames;
  if (first) g->native_format = f->format;
  if (first || !same_panel(&g->observed_panel, &panel)) {
    g->observed_panel = panel;
    g->panel_frames = 1;
    g->double_retry_frames = 0;
  } else if (g->panel_frames < PANEL_STABLE_FRAMES) {
    ++g->panel_frames;
  }
  if (g->double_retry_frames) --g->double_retry_frames;
  collect_double(g);
  int index = panel_slot(g, &panel);
  if (index < 0) return -1;
  const struct DoublePipeline *slot = &g->double_cache[index];
  if (slot->handle) g->active_double = slot;
  return !slot->height && !g->join_double && !g->double_retry_frames &&
      (first || g->panel_frames == PANEL_STABLE_FRAMES) ? index : -1;
}

static void *build_generic(void *context) {
  struct Gpu *g = context;
  return compute_pipeline(g, NULL, &g->compute_pipeline) ? g : NULL;
}
static bool create_descriptor_set(struct Gpu *g, VkDescriptorPool *pool, VkDescriptorSet *set) {
  VkDescriptorPoolSize size = {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2};
  VkDescriptorPoolCreateInfo pi = {INFO(DESCRIPTOR_POOL_CREATE_INFO),
                                   .maxSets = 1, .poolSizeCount = 1,
                                   .pPoolSizes = &size};
  CHECK(g->CreateDescriptorPool(g->device, &pi, NULL, pool));
  VkDescriptorSetAllocateInfo ai = {
      INFO(DESCRIPTOR_SET_ALLOCATE_INFO), .descriptorPool = *pool,
      .descriptorSetCount = 1, .pSetLayouts = &g->descriptors};
  CHECK(g->AllocateDescriptorSets(g->device, &ai, set));
  return true;
}
static bool compute_setup(struct Gpu *g) {
  atomic_init(&g->double_ready, false);
  VkDescriptorSetLayoutBinding binds[2];
  for (unsigned i = 0; i < 2; i++)
    binds[i] = (VkDescriptorSetLayoutBinding){
        .binding = i,
        .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        .descriptorCount = 1,
        .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT};
  VkDescriptorSetLayoutCreateInfo di = {INFO(DESCRIPTOR_SET_LAYOUT_CREATE_INFO),
                                        .bindingCount = 2, .pBindings = binds};
  CHECK(g->CreateDescriptorSetLayout(g->device, &di, NULL, &g->descriptors));
  if (!create_descriptor_set(g, &g->descriptor_pool, &g->compose_set.handle)) return false;
  VkPushConstantRange constants = {VK_SHADER_STAGE_COMPUTE_BIT, 0,
                                   sizeof(struct ComposeConstants)};
  VkPipelineLayoutCreateInfo li = {
      INFO(PIPELINE_LAYOUT_CREATE_INFO), .setLayoutCount = 1,
      .pSetLayouts = &g->descriptors, .pushConstantRangeCount = 1,
      .pPushConstantRanges = &constants};
  CHECK(g->CreatePipelineLayout(g->device, &li, NULL, &g->compute_layout));
  /* 在短命執行緒編譯，避免驅動為繪圖執行緒長期保留編譯暫存。
     通用管線建立成功後，這台裝置才會向桌面回報就緒。 */
  pthread_t thread;
  if (pthread_create(&thread, NULL, build_generic, g) != 0)
    return compute_pipeline(g, NULL, &g->compute_pipeline);
  void *built = NULL;
  pthread_join(thread, &built);
  return built != NULL;
}
static void free_band(struct Gpu *g) {
  struct ReadbackBand *b = &g->band;
  if (b->fence) g->DestroyFence(g->device, b->fence, NULL);
  if (b->pool) g->DestroyCommandPool(g->device, b->pool, NULL);
  if (b->descriptors) g->DestroyDescriptorPool(g->device, b->descriptors, NULL);
  *b = (struct ReadbackBand){0};
}
static bool create_band(struct Gpu *g) {
  struct ReadbackBand *b = &g->band;
  return create_commands(g, &b->pool, &b->commands, &b->fence) &&
         create_descriptor_set(g, &b->descriptors, &b->set.handle);
}
static unsigned readback_rows(struct Gpu *g, const struct FrameSpec *f, const struct Buffer *dst) {
  size_t stride = (size_t)f->w * sizeof(uint32_t);
  if (dst->coherent || g->band_unavailable || stride * f->h < 4 * 1024 * 1024)
    return 0;
  /* 分界必須同時對齊 shader 儲存緩衝區與主機快取，讓兩塊可獨立同步。 */
  VkDeviceSize align = g->properties.limits.minStorageBufferOffsetAlignment;
  if (align < g->properties.limits.nonCoherentAtomSize) align = g->properties.limits.nonCoherentAtomSize;
  unsigned rows = f->h * 3 / 4;
  while (rows && (rows * stride) % align) --rows;
  if (rows && !g->band.pool && !create_band(g)) {
    free_band(g);
    g->band_unavailable = true;
    return 0;
  }
  return rows;
}
static void update_compose_buffers(struct Gpu *g, struct ComputeSet *set,
                                   const VkDescriptorBufferInfo infos[2]) {
  VkWriteDescriptorSet writes[2];
  unsigned count = 0;
  for (unsigned i = 0; i < 2; i++) {
    VkDescriptorBufferInfo previous = set->buffers[i];
    if (previous.buffer == infos[i].buffer && previous.offset == infos[i].offset &&
        previous.range == infos[i].range)
      continue;
    writes[count++] = (VkWriteDescriptorSet){INFO(WRITE_DESCRIPTOR_SET),
        .dstSet = set->handle, .dstBinding = i, .descriptorCount = 1,
        .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &infos[i]};
    set->buffers[i] = infos[i];
  }
  if (count) g->UpdateDescriptorSets(g->device, count, writes, 0, NULL);
}
static VkDescriptorBufferInfo compose_buffer_info(const struct Buffer *buffer, VkDeviceSize limit) {
  return (VkDescriptorBufferInfo){
      buffer->handle, 0, buffer->capacity < limit ? buffer->capacity : limit};
}
static void bind_compose_pipeline(struct Gpu *g, VkCommandBuffer commands, bool double_scale) {
  g->CmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE,
                     double_scale ? g->active_double->handle : g->compute_pipeline);
}
static void bind_compose_buffers(struct Gpu *g, VkCommandBuffer commands, struct ComputeSet *set,
                                 const VkDescriptorBufferInfo infos[2]) {
  update_compose_buffers(g, set, infos);
  g->CmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_COMPUTE,
                           g->compute_layout, 0, 1, &set->handle, 0,
                           NULL);
}
static void record_compose(struct Gpu *g, VkCommandBuffer commands, const struct FrameSpec *f,
                           const struct OrbRaster *raster, const struct Region *tile,
                           bool double_scale, unsigned source_word, unsigned output_word) {
  /* 非光球畫格的 grid.x 與 grid.w 分別是來源與輸出起點，單位為 uint32_t。 */
  struct ComposeConstants constants = {.frame = *f, .raster.grid = {.x = source_word, .h = output_word}};
  if (raster) constants.raster.grid = raster->grid;
  if (tile) constants.raster.core = *tile;
  g->CmdPushConstants(commands, g->compute_layout,
                      VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof constants, &constants);
  unsigned width = raster ? raster->grid.w : f->w;
  unsigned height = raster ? raster->grid.h : f->h;
  if (double_scale) {
    /* 成對像素由面板座標的奇數位置開始，偶數起點還要處理左／上邊界。 */
    width = (f->w + 2u - (f->x & 1u)) / 2u;
    height = (f->h + 2u - (f->y & 1u)) / 2u;
  }
  unsigned group_height = double_scale ? g->active_double->height : COMPUTE_GROUP;
  g->CmdDispatch(commands, (width + COMPUTE_GROUP - 1u) / COMPUTE_GROUP,
                 (height + group_height - 1u) / group_height, 1);
  if(raster && raster->core.w && raster->core.h){
    VkMemoryBarrier ready={INFO(MEMORY_BARRIER),.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT,
                           .dstAccessMask=VK_ACCESS_SHADER_READ_BIT};
    g->CmdPipelineBarrier(commands,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                          VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,0,1,&ready,0,NULL,0,NULL);
    g->CmdPushConstants(commands, g->compute_layout, VK_SHADER_STAGE_COMPUTE_BIT,
                        offsetof(struct ComposeConstants, raster), sizeof *raster, raster);
    g->CmdDispatch(commands,(raster->core.w+7)/8,(raster->core.h+7)/8,1);
  }
}
static bool prepare_double(struct Gpu *g, const struct FrameSpec *f, bool compact) {
  bool quarter_turn = f->rotation == 90 || f->rotation == 270;
  bool double_scale = !compact && !f->orb.span &&
      f->dw == 2 * (quarter_turn ? f->sh : f->sw) &&
      f->dh == 2 * (quarter_turn ? f->sw : f->sh);
  int start_slot = -1;
  if (double_scale) start_slot = observe_double(g, f);
  else collect_double(g);
  if (start_slot >= 0) {
    /* 在本幀送件前啟動背景編譯，讓首次合成與讀回的時間也能用來準備專用管線。 */
    struct DoublePipeline pending = {
        .panel = g->observed_panel, .height = double_group_height(&g->properties.limits)};
    g->pending_slot = (unsigned)start_slot;
    g->pending_double = pending;
    atomic_store_explicit(&g->double_ready, false, memory_order_relaxed);
    g->join_double = pthread_create(&g->double_thread, NULL, build_double, g) == 0;
    if (g->join_double) {
      g->double_cache[start_slot] = pending;
    } else {
      /* 執行緒資源可在後續畫格恢復。保留空槽並限制重試頻率。 */
      g->pending_double = (struct DoublePipeline){0};
      g->double_retry_frames = DOUBLE_THREAD_RETRY_FRAMES;
    }
  }
  return double_scale && g->active_double;
}
static void sync_edge_writes(struct Gpu *g, VkCommandBuffer commands) {
  VkMemoryBarrier ready = {INFO(MEMORY_BARRIER), .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
                           .dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT};
  g->CmdPipelineBarrier(commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &ready, 0, NULL, 0, NULL);
}
static void dispatch_edges(struct Gpu *g, VkCommandBuffer commands,
                           unsigned count, bool double_scale) {
  unsigned lanes = COMPUTE_GROUP * (double_scale ? g->active_double->height : COMPUTE_GROUP);
  g->CmdDispatch(commands, (count + lanes - 1) / lanes, 1, 1);
}
static void record_edges(struct Gpu *g, VkCommandBuffer commands, unsigned begin,
                         unsigned count, bool double_scale, unsigned output_word) {
  if (!count) return;
  sync_edge_writes(g, commands);
  /* 輪廓派送改用清單的起點和筆數，沿用該區塊輸出起點。 */
  struct Region entries = {begin, count, 0, output_word};
  g->CmdPushConstants(commands, g->compute_layout, VK_SHADER_STAGE_COMPUTE_BIT,
                      offsetof(struct ComposeConstants, raster), sizeof entries, &entries);
  dispatch_edges(g, commands, count, double_scale);
}
static bool compose(struct Gpu *g, const struct FrameSpec *f, const struct OrbRaster *raster,
                    const struct Region *tile, const uint32_t *input, uint32_t *out,
                    unsigned edges) {
  if (!graphics_extent(f->sw, f->sh) || !graphics_extent(f->dw, f->dh))
    return false;
  if (!graphics_region(f) || !graphics_layer_range(f) ||
      (graphics_layer_start(f->layer_rgba) && !tile) || f->bar_height >= f->sh)
    return false;
  unsigned sx, sy;
  if (edges && (raster || edges > GFX_MAX_EDGE_PATCHES ||
                !graphics_edge_scale(f, &sx, &sy) || sx > 4 || sy > 4))
    return false;
  /* 光球專用的 shader 分支只讀 push constants 與霧帶取樣結果。 */
  size_t source_pixels = tile ? (size_t)tile->w * tile->h : (size_t)f->sw * f->sh;
  size_t first_edge = source_pixels + f->layer_pixels;
  size_t in = raster ? sizeof(uint32_t) : first_edge * 4 + edges * sizeof(struct GraphicsEdgePatch),
         bytes = (raster ? graphics_orb_samples(raster) : (size_t)f->w * f->h) * 4;
  unsigned pixel_bytes = raster ? sizeof(uint32_t) : graphics_output_pixel_bytes(f->layer_rgba);
  VkDeviceSize range_limit = g->properties.limits.maxStorageBufferRange;
  if (in > range_limit || bytes > range_limit)
    return false;
  expire_idle_targets(g);
  if (!input && !raster && g->src.capacity < in)
    return false;
  if (!buffer(g, &g->src, in,
              VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT))
    return false;
  struct Buffer *dst = compose_output(g, bytes, tile != NULL);
  if (!dst) return false;
  if (input) {
    memcpy(g->src.mapped, input, in);
    if (!sync_memory(g, &g->src, in, true)) return false;
  }
  if (!begin(g, g->commands))
    return false;
  bool double_scale = prepare_double(g, f, raster != NULL);
  const struct Buffer *render = compose_target(g, dst, raster ? 0 : bytes, double_scale);
  /* 著色器依畫格座標限制讀寫範圍。單區塊重用目前可用的容量，
     避免更新尺寸變動時重寫描述元。分段輸出在下方指定各自的範圍。 */
  VkDescriptorBufferInfo infos[2] = {
      compose_buffer_info(&g->src, range_limit), compose_buffer_info(render, range_limit)};
  unsigned rows = double_scale ? readback_rows(g, f, dst) : 0;
  bind_compose_pipeline(g, g->commands, double_scale);
  if (rows) {
    struct FrameSpec upper = *f, lower = *f;
    upper.h = rows;
    lower.y += rows;
    lower.h -= rows;
    size_t split = (size_t)rows * f->w * sizeof(uint32_t);
    if (!begin(g, g->band.commands)) return false;
    bind_compose_pipeline(g, g->band.commands, true);
    infos[1].range = split;
    bind_compose_buffers(g, g->commands, &g->compose_set, infos);
    record_compose(g, g->commands, &upper, NULL, tile, true, 0, 0);
    record_edges(g, g->commands, (unsigned)first_edge, edges, true, 0);
    infos[1] = (VkDescriptorBufferInfo){render->handle, split, bytes - split};
    bind_compose_buffers(g, g->band.commands, &g->band.set, infos);
    record_compose(g, g->band.commands, &lower, NULL, tile, true, 0, 0);
    record_edges(g, g->band.commands, (unsigned)first_edge, edges, true, 0);
    /* 兩塊先依序提交；主機讀取上方的同時，裝置可繼續合成下方。 */
    if (!submit_compose(g, g->commands, g->fence, render, dst, 0, split) ||
        !submit_compose(g, g->band.commands, g->band.fence, render, dst, split, bytes - split) ||
        !readback(g, g->fence, dst, out, 0, split, pixel_bytes) ||
        !readback(g, g->band.fence, dst, out, split, bytes-split, pixel_bytes)) return false;
  } else {
    bind_compose_buffers(g, g->commands, &g->compose_set, infos);
    record_compose(g, g->commands, f, raster, tile, double_scale, 0, 0);
    record_edges(g, g->commands, (unsigned)first_edge, edges, double_scale, 0);
    if (!submit_compose(g, g->commands, g->fence, render, dst, 0, bytes) ||
        !readback(g, g->fence, dst, out, 0, bytes, pixel_bytes))
      return false;
  }
  return true;
}
bool gpu_compose(struct Gpu *g,const struct FrameSpec *f,const uint32_t *input,uint32_t *out) {
  return compose(g,f,NULL,NULL,input,out,0);
}
bool gpu_compose_tile(struct Gpu *g,const struct FrameSpec *f,const struct Region *tile,
                      const uint32_t *input,uint32_t *out) {
  return compose(g,f,NULL,tile,input,out,0);
}
bool gpu_compose_edges(struct Gpu *g, const struct FrameSpec *f, const struct Region *tile,
                       const uint32_t *input, uint32_t *out, unsigned edges) {
  return compose(g,f,NULL,tile,input,out,edges);
}
uint32_t gpu_compose_batch(struct Gpu *g, const struct FrameSpec *base, const struct Region *areas,
                           unsigned count, const struct BatchLayout *layout,
                           const uint8_t *input, uint8_t *output) {
  expire_idle_targets(g);
  VkDeviceSize range_limit = g->properties.limits.maxStorageBufferRange;
  if (layout->input_bytes > range_limit || layout->gpu_output_bytes > range_limit ||
      !buffer(g, &g->src, layout->input_bytes,
              VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT))
    return GFX_RETRY_TILES;
  struct Buffer *dst = compose_output(g, layout->gpu_output_bytes, true);
  if (!dst) return GFX_RETRY_TILES;
  /* 較大的批次也先合成到裝置端，避免讓每個工作項目分別寫入主機記憶體。 */
  const struct Buffer *render = compose_target(g, dst, layout->gpu_output_bytes, false);
  memcpy(g->src.mapped, input, layout->input_bytes);
  if (!sync_memory(g, &g->src, layout->input_bytes, true) || !begin(g, g->commands))
    return GFX_ERROR;
  bool double_scale = prepare_double(g, base, false);
  bind_compose_pipeline(g, g->commands, double_scale);
  const VkDescriptorBufferInfo infos[2] = {
      compose_buffer_info(&g->src, range_limit), compose_buffer_info(render, range_limit)};
  bind_compose_buffers(g, g->commands, &g->compose_set, infos);
  unsigned edge_tiles = 0;
  for (unsigned i = 0; i < count; ++i)
    if (layout->tiles[i].edges) edge_tiles |= 1u << i;
  bool group_edges = (edge_tiles & (edge_tiles - 1u)) != 0;
  for (unsigned i = 0; i < count; ++i) {
    struct Region area = areas[i];
    const struct BatchTile *tile = &layout->tiles[i];
    struct FrameSpec frame = *base;
    frame.x = area.x; frame.y = area.y; frame.w = area.w; frame.h = area.h;
    unsigned source_word = (unsigned)(tile->input_offset / sizeof(uint32_t));
    unsigned output_word = (unsigned)(tile->gpu_output_offset / sizeof(uint32_t));
    /* 來源可重疊或重用。各區塊只寫入版面配置所分配的獨立輸出範圍。 */
    record_compose(g, g->commands, &frame, NULL, &tile->source, double_scale, source_word, output_word);
    if (!group_edges)
      record_edges(g, g->commands, source_word + tile->source.w * tile->source.h,
                   tile->edges, double_scale, output_word);
  }
  if (group_edges) {
    /* 各區塊的輸出不相交。一次同步後才覆寫輪廓，可省去區塊間的等候。 */
    sync_edge_writes(g, g->commands);
    do {
      unsigned i = (unsigned)__builtin_ctz(edge_tiles);
      struct Region area = areas[i];
      const struct BatchTile *tile = &layout->tiles[i];
      struct ComposeConstants constants = {.frame = *base};
      constants.frame.x = area.x;
      constants.frame.y = area.y;
      constants.frame.w = area.w;
      constants.frame.h = area.h;
      constants.raster.grid = (struct Region){
          (unsigned)(tile->input_offset / sizeof(uint32_t)) + tile->source.w * tile->source.h,
          tile->edges, 0, (unsigned)(tile->gpu_output_offset / sizeof(uint32_t))};
      const uint32_t offset = offsetof(struct ComposeConstants, frame.x);
      const uint32_t size = offsetof(struct ComposeConstants, raster.core) - offset;
      g->CmdPushConstants(g->commands, g->compute_layout, VK_SHADER_STAGE_COMPUTE_BIT,
                          offset, size, (const char *)&constants + offset);
      dispatch_edges(g, g->commands, tile->edges, double_scale);
      edge_tiles &= edge_tiles - 1u;
    } while (edge_tiles);
  }
  if (!submit_compose(g, g->commands, g->fence, render, dst, 0, layout->gpu_output_bytes) ||
      !wait_readback(g, g->fence, dst, 0, layout->gpu_output_bytes))
    return GFX_ERROR;
  unsigned pixel_bytes = graphics_output_pixel_bytes(base->layer_rgba);
  for (unsigned i = 0; i < count; ++i) {
    const struct BatchTile *tile = &layout->tiles[i];
    const uint32_t *source = (const uint32_t *)dst->mapped + tile->gpu_output_offset / sizeof(uint32_t);
    graphics_store_panel_pixels(output + tile->output_offset, source,
                                (size_t)areas[i].w * areas[i].h, pixel_bytes);
  }
  return GFX_OK;
}
bool gpu_orb_raster(struct Gpu *g,const struct FrameSpec *f,uint32_t *out) {
  struct OrbRaster raster;
  return graphics_orb_layout(f,&raster) && compose(g,f,&raster,NULL,NULL,out,0);
}
static bool scene_setup(struct Gpu *g) {
  VkAttachmentDescription attachments[2] = {
      {.format = VK_FORMAT_R8G8B8A8_UNORM,
       .samples = VK_SAMPLE_COUNT_1_BIT,
       .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
       .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
       .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
       .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
       .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
       .finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL},
      {.format = g->depth_format,
       .samples = VK_SAMPLE_COUNT_1_BIT,
       .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
       .storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
       .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
       .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
       .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
       .finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL}};
  VkAttachmentReference col = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL},
                        depth = {
                            1,
                            VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
  VkSubpassDescription sub = {.pipelineBindPoint =
                                  VK_PIPELINE_BIND_POINT_GRAPHICS,
                              .colorAttachmentCount = 1,
                              .pColorAttachments = &col,
                              .pDepthStencilAttachment = &depth};
  VkSubpassDependency dep = {
      .srcSubpass = 0,
      .dstSubpass = VK_SUBPASS_EXTERNAL,
      .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
      .dstStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT,
      .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
      .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT};
  VkRenderPassCreateInfo ri = {INFO(RENDER_PASS_CREATE_INFO),
                               .attachmentCount = 2,
                               .pAttachments = attachments,
                               .subpassCount = 1,
                               .pSubpasses = &sub,
                               .dependencyCount = 1,
                               .pDependencies = &dep};
  CHECK(g->CreateRenderPass(g->device, &ri, NULL, &g->render_pass));
  VkPipelineLayoutCreateInfo li = {INFO(PIPELINE_LAYOUT_CREATE_INFO)};
  CHECK(g->CreatePipelineLayout(g->device, &li, NULL, &g->scene_layout));
  VkShaderModule vert, frag;
  if (!shader(g, scene_vert, sizeof scene_vert, &vert))
    return false;
  if (!shader(g, scene_frag, sizeof scene_frag, &frag)) {
    g->DestroyShaderModule(g->device, vert, NULL);
    return false;
  }
  VkPipelineShaderStageCreateInfo stages[] = {
      {INFO(PIPELINE_SHADER_STAGE_CREATE_INFO),
       .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vert, .pName = "main"},
      {INFO(PIPELINE_SHADER_STAGE_CREATE_INFO),
       .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = frag, .pName = "main"}};
  VkVertexInputBindingDescription binding = {0, sizeof(struct Vertex),
                                             VK_VERTEX_INPUT_RATE_VERTEX};
  VkVertexInputAttributeDescription attributes[] = {
      {0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0},
      {1, 0, VK_FORMAT_R8G8B8A8_UNORM, offsetof(struct Vertex, color)}};
  VkPipelineVertexInputStateCreateInfo vi = {
      INFO(PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO),
      .vertexBindingDescriptionCount = 1,
      .pVertexBindingDescriptions = &binding,
      .vertexAttributeDescriptionCount = 2,
      .pVertexAttributeDescriptions = attributes};
  VkPipelineInputAssemblyStateCreateInfo assembly = {
      INFO(PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO),
      .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
  VkPipelineViewportStateCreateInfo vp = {
      INFO(PIPELINE_VIEWPORT_STATE_CREATE_INFO), .viewportCount = 1,
      .scissorCount = 1};
  VkPipelineRasterizationStateCreateInfo raster = {
      INFO(PIPELINE_RASTERIZATION_STATE_CREATE_INFO),
      .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE,
      .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE, .lineWidth = 1};
  VkPipelineMultisampleStateCreateInfo ms = {
      INFO(PIPELINE_MULTISAMPLE_STATE_CREATE_INFO),
      .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
  VkPipelineDepthStencilStateCreateInfo depth_test = {
      INFO(PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO),
      .depthTestEnable = VK_TRUE, .depthWriteEnable = VK_TRUE,
      .depthCompareOp = VK_COMPARE_OP_LESS};
  VkPipelineColorBlendAttachmentState blend = {.colorWriteMask = 15};
  VkPipelineColorBlendStateCreateInfo blend_info = {
      INFO(PIPELINE_COLOR_BLEND_STATE_CREATE_INFO), .attachmentCount = 1,
      .pAttachments = &blend};
  VkDynamicState states[] = {VK_DYNAMIC_STATE_VIEWPORT,
                             VK_DYNAMIC_STATE_SCISSOR};
  VkPipelineDynamicStateCreateInfo dynamic = {
      INFO(PIPELINE_DYNAMIC_STATE_CREATE_INFO), .dynamicStateCount = 2,
      .pDynamicStates = states};
  VkGraphicsPipelineCreateInfo ci = {INFO(GRAPHICS_PIPELINE_CREATE_INFO),
                                     .stageCount = 2,
                                     .pStages = stages,
                                     .pVertexInputState = &vi,
                                     .pInputAssemblyState = &assembly,
                                     .pViewportState = &vp,
                                     .pRasterizationState = &raster,
                                     .pMultisampleState = &ms,
                                     .pDepthStencilState = &depth_test,
                                     .pColorBlendState = &blend_info,
                                     .pDynamicState = &dynamic,
                                     .layout = g->scene_layout,
                                     .renderPass = g->render_pass};
  VkResult result = g->CreateGraphicsPipelines(g->device, VK_NULL_HANDLE, 1,
                                               &ci, NULL, &g->scene_pipeline);
  g->DestroyShaderModule(g->device, vert, NULL);
  g->DestroyShaderModule(g->device, frag, NULL);
  CHECK(result);
  return true;
}
static bool image_create(struct Gpu *g, struct Image *im, uint32_t w,
                         uint32_t h, VkFormat format, VkImageUsageFlags usage,
                         VkImageAspectFlags aspect) {
  VkImageCreateInfo ci = {INFO(IMAGE_CREATE_INFO),
                          .imageType = VK_IMAGE_TYPE_2D,
                          .format = format,
                          .extent = {w, h, 1},
                          .mipLevels = 1,
                          .arrayLayers = 1,
                          .samples = VK_SAMPLE_COUNT_1_BIT,
                          .tiling = VK_IMAGE_TILING_OPTIMAL,
                          .usage = usage,
                          .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
                          .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED};
  CHECK(g->CreateImage(g->device, &ci, NULL, &im->handle));
  VkMemoryRequirements req;
  g->GetImageMemoryRequirements(g->device, im->handle, &req);
  if (!allocate(g, req, 0, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &im->memory,
                NULL))
    return false;
  CHECK(g->BindImageMemory(g->device, im->handle, im->memory, 0));
  VkImageViewCreateInfo vi = {INFO(IMAGE_VIEW_CREATE_INFO), .image = im->handle,
                              .viewType = VK_IMAGE_VIEW_TYPE_2D,
                              .format = format,
                              .subresourceRange = {aspect, 0, 1, 0, 1}};
  CHECK(g->CreateImageView(g->device, &vi, NULL, &im->view));
  return true;
}
static void targets_free(struct Gpu *g) {
  if (g->framebuffer)
    g->DestroyFramebuffer(g->device, g->framebuffer, NULL);
  g->framebuffer = VK_NULL_HANDLE;
  struct Image *images[] = {&g->color, &g->depth};
  for (unsigned i = 0; i < 2; i++) {
    struct Image *im = images[i];
    if (im->view)
      g->DestroyImageView(g->device, im->view, NULL);
    if (im->handle)
      g->DestroyImage(g->device, im->handle, NULL);
    if (im->memory)
      g->FreeMemory(g->device, im->memory, NULL);
    memset(im, 0, sizeof *im);
  }
  g->target_width = g->target_height = 0;
  g->scene_expires_ms = 0;
}
bool gpu_idle(struct Gpu *g) {
  collect_double(g);
  free_band(g);
  /* 已有可用的小緩衝區時，喚醒後可再嘗試先前因資源不足而失敗的擴充。 */
  if (g->tile_dst.handle) g->tile_dst_unavailable = false;
  g->band_unavailable = false;  /* 暫時缺少記憶體時，下次活動可再次嘗試。 */
  /* 前一幀已完成 fence 回讀。視窗和面板都持有自己的結果。 */
  free_buffer(g, &g->tile_dst);
  free_buffer(g, &g->device_dst);
  g->device_dst_expires_ms = 0;
  g->device_dst_unavailable = false;
  if (g->src.capacity > STAGING_RESERVE)
    free_buffer(g, &g->src);
  if (g->dst.capacity > STAGING_RESERVE)
    free_buffer(g, &g->dst);
  targets_free(g);
  return g->join_double;
}
static bool target(struct Gpu *g, unsigned w, unsigned h) {
  if (g->target_width == w && g->target_height == h)
    return true;
  targets_free(g);
  if (!image_create(g, &g->color, w, h, VK_FORMAT_R8G8B8A8_UNORM,
                    VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                        VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                    VK_IMAGE_ASPECT_COLOR_BIT) ||
      !image_create(g, &g->depth, w, h, g->depth_format,
                    VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
                    VK_IMAGE_ASPECT_DEPTH_BIT))
    return false;
  VkImageView im[] = {g->color.view, g->depth.view};
  VkFramebufferCreateInfo ci = {INFO(FRAMEBUFFER_CREATE_INFO),
                                .renderPass = g->render_pass,
                                .attachmentCount = 2,
                                .pAttachments = im,
                                .width = w,
                                .height = h,
                                .layers = 1};
  CHECK(g->CreateFramebuffer(g->device, &ci, NULL, &g->framebuffer));
  g->target_width = w;
  g->target_height = h;
  return true;
}
bool gpu_scene(struct Gpu *g, uint32_t w, uint32_t h, const struct Vertex *v,
               unsigned n, uint32_t *out) {
  if (!graphics_extent(w, h) || !n || n % 3 || n > GFX_MAX_VERTICES)
    return false;
  expire_idle_targets(g);
  if (!g->scene_pipeline && !scene_setup(g))
    return false;
  if (!target(g, w, h))
    return false;
  size_t in = n * sizeof *v, bytes = (size_t)w * h * 4;
  if (!buffer(g, &g->src, in,
              VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                  VK_BUFFER_USAGE_VERTEX_BUFFER_BIT) ||
      !buffer(g, &g->dst, bytes,
              VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                  VK_BUFFER_USAGE_TRANSFER_DST_BIT))
    return false;
  memcpy(g->src.mapped, v, in);
  if (!sync_memory(g, &g->src, in, true) || !begin(g, g->commands))
    return false;
  VkClearValue clear[2] = {{.color = {{0.06f, 0.08f, 0.12f, 1}}},
                           {.depthStencil = {1, 0}}};
  VkRect2D bounds = {{0, 0}, {w, h}};
  VkRenderPassBeginInfo pass = {
      INFO(RENDER_PASS_BEGIN_INFO),  .renderPass = g->render_pass,
      .framebuffer = g->framebuffer, .renderArea = bounds,
      .clearValueCount = 2,          .pClearValues = clear};
  g->CmdBeginRenderPass(g->commands, &pass, VK_SUBPASS_CONTENTS_INLINE);
  VkViewport viewport = {0, 0, (float)w, (float)h, 0, 1};
  VkDeviceSize offset = 0;
  g->CmdBindPipeline(g->commands, VK_PIPELINE_BIND_POINT_GRAPHICS,
                     g->scene_pipeline);
  g->CmdSetViewport(g->commands, 0, 1, &viewport);
  g->CmdSetScissor(g->commands, 0, 1, &bounds);
  g->CmdBindVertexBuffers(g->commands, 0, 1, &g->src.handle, &offset);
  g->CmdDraw(g->commands, n, 1, 0, 0);
  g->CmdEndRenderPass(g->commands);
  VkBufferImageCopy region = {
      .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
      .imageExtent = {w, h, 1}};
  g->CmdCopyImageToBuffer(g->commands, g->color.handle,
                          VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, g->dst.handle,
                          1, &region);
  /* 只在 3D 的 fence 已完成並讀回後安排回收。2D 和光球不會延後期限。 */
  g->scene_expires_ms = 0;
  if (!finish(g, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
              &g->dst, out, bytes, sizeof(uint32_t))) return false;
  uint64_t now = monotonic_millis();
  if (now) g->scene_expires_ms = now + COMPOSITOR_IDLE_MS;
  return true;
}
struct Gpu *gpu_open(bool allow_cpu) {
  struct Gpu *g = calloc(1, sizeof *g);
  if (!g)
    return NULL;
  if (!device_open(g, allow_cpu)) {
    gpu_close(g);
    return NULL;
  }
  return g;
}
const char *gpu_name(struct Gpu *g) { return g->properties.deviceName; }
enum GraphicsDeviceKind gpu_device_kind(const struct Gpu *g) {
  switch (g->properties.deviceType) {
  case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: return GFX_DEVICE_INTEGRATED;
  case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU: return GFX_DEVICE_DISCRETE;
  case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU: return GFX_DEVICE_VIRTUAL;
  case VK_PHYSICAL_DEVICE_TYPE_CPU: return GFX_DEVICE_CPU;
  default: return GFX_DEVICE_UNKNOWN;
  }
}
static void device_close(struct Gpu *g) {
  if (g->join_double) pthread_join(g->double_thread, NULL);
  if (g->device && !g->DestroyDevice)
    g->DestroyDevice = (PFN_vkDestroyDevice)g->driver.resolve(g->instance, "vkDestroyDevice");
  if (g->device && g->DestroyDevice) {
    if (g->DeviceWaitIdle)
      g->DeviceWaitIdle(g->device);
    free_band(g);
    targets_free(g);
    free_buffer(g, &g->src);
    free_buffer(g, &g->dst);
    free_buffer(g, &g->tile_dst);
    free_buffer(g, &g->device_dst);
#define DESTROY(field, fn)                                                     \
  if (g->field)                                                                \
  g->fn(g->device, g->field, NULL)
    DESTROY(scene_pipeline, DestroyPipeline);
    DESTROY(pending_double.handle, DestroyPipeline);
    for (unsigned i=0; i<DOUBLE_SLOTS; ++i) {
      DESTROY(double_cache[i].handle, DestroyPipeline);
    }
    DESTROY(compute_pipeline, DestroyPipeline);
    DESTROY(render_pass, DestroyRenderPass);
    DESTROY(scene_layout, DestroyPipelineLayout);
    DESTROY(compute_layout, DestroyPipelineLayout);
    DESTROY(descriptor_pool, DestroyDescriptorPool);
    DESTROY(descriptors, DestroyDescriptorSetLayout);
    DESTROY(pool, DestroyCommandPool);
    DESTROY(fence, DestroyFence);
    g->DestroyDevice(g->device, NULL);
  }
}

void gpu_close(struct Gpu *g) {
  if (!g)
    return;
  device_close(g);
  if (g->instance && g->destroy_instance)
    g->destroy_instance(g->instance, NULL);
  if (g->driver.library)
    dlclose(g->driver.library);
  free(g);
}
