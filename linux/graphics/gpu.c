#define _POSIX_C_SOURCE 200809L
#include "gpu.h"
#include "orb-raster.h"
#include "composite_comp.h"
#include "driver.h"
#include "pixels.h"
#include "scene_frag.h"
#include "scene_vert.h"
#include "video_comp.h"
#include "../media/video-frame.h"
#include "../webview/dma-frame.h"
#include <dlfcn.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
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
                                                  F(CmdCopyImageToBuffer) F(CmdCopyBufferToImage) F(GetImageSubresourceLayout) \
                                                              F(DeviceWaitIdle) \
  F(CreateQueryPool) F(DestroyQueryPool) F(CmdResetQueryPool) F(CmdWriteTimestamp) F(GetQueryPoolResults)

struct Buffer {
  VkBuffer handle;
  VkDeviceMemory memory;
  void *mapped;
  size_t capacity, recent_peak;
  unsigned small_requests;
  bool coherent;
};
struct Image {
  VkImage handle;
  VkDeviceMemory memory;
  VkImageView view;
};
struct ScanoutImage {
  struct Image image;
  unsigned width,height;
  bool initialized;
};
struct ComputeSet {
  VkDescriptorSet handle;
  VkDescriptorBufferInfo buffers[3];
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
  uint32_t family, timestamp_bits;
  VkCommandPool pool;
  VkCommandBuffer commands;
  VkFence fence;
  PFN_vkDestroyInstance destroy_instance;
#define DECLARE(n) PFN_vk##n n;
  DEVICE_FUNCTIONS(DECLARE)
#undef DECLARE
  struct Buffer src, dst, tile_dst, device_dst;
  struct Buffer dma_pixels, video_planes, cuda_planes, video_import;
  dev_t video_import_dev;
  ino_t video_import_ino;
  VkQueryPool video_timestamps;
  bool video_profile_checked, video_profile;
  struct Buffer video_effect_inputs;
  struct GraphicsVideoEffect video_effects[GFX_VIDEO_EFFECT_MAX];
  struct ComputeSet video_effect_set;
  VkDescriptorPool video_effect_pool;
  unsigned video_effect_count, video_effect_outputs;
  bool video_dma, video_effect_dirty, video_scanout;
  unsigned dma_count;
  unsigned last_covered_row;
  bool dma_rgba;
  uint32_t dma_queue;
  int64_t render_minor;
  PFN_vkGetMemoryFdPropertiesKHR memory_fd_properties;
  PFN_vkGetMemoryFdKHR memory_fd;
  PFN_vkGetPhysicalDeviceImageFormatProperties2 image_format_properties;
  PFN_vkGetPhysicalDeviceFormatProperties2 format_properties;
  struct ScanoutImage scanout[GFX_SCANOUT_SLOTS];
  struct {
    struct Buffer pixels[GFX_SCANOUT_SLOTS];
    VkBufferImageCopy copies[GFX_DAMAGE_MAX_REGIONS];
    unsigned count, slot;
  } scanout_patches;
  bool tile_dst_unavailable, band_unavailable, device_dst_unavailable;
  struct ReadbackBand band;
  VkDescriptorSetLayout descriptors;
  VkDescriptorPool descriptor_pool;
  struct ComputeSet compose_set;
  VkPipelineLayout compute_layout, scene_layout;
  VkPipeline compute_pipeline, scene_pipeline, video_pipeline;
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

static bool has_extension(const VkExtensionProperties *list, uint32_t count, const char *name) {
  for (uint32_t i = 0; i < count; ++i)
    if (!strcmp(list[i].extensionName,name)) return true;
  return false;
}

static void dma_extensions(struct Gpu *g, VkDeviceCreateInfo *info, const char **names,
                           PFN_vkEnumerateDeviceExtensionProperties enumerate,
                           PFN_vkGetPhysicalDeviceProperties2 properties) {
  const char *required[] = {VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME,
      VK_EXT_EXTERNAL_MEMORY_DMA_BUF_EXTENSION_NAME, VK_EXT_IMAGE_DRM_FORMAT_MODIFIER_EXTENSION_NAME};
  uint32_t count = 0;
  if (!g->image_format_properties || !g->format_properties || !properties || !enumerate ||
      g->properties.apiVersion < VK_API_VERSION_1_1 ||
      enumerate(g->physical,NULL,&count,NULL) != VK_SUCCESS || !count || count > 4096) return;
  VkExtensionProperties *list = calloc(count,sizeof *list);
  if (!list) return;
  if (enumerate(g->physical,NULL,&count,list) != VK_SUCCESS) goto done;
  for (unsigned i = 0; i < sizeof required/sizeof *required; ++i) {
    if (!has_extension(list,count,required[i])) goto done;
    names[i] = required[i];
  }
  unsigned used = sizeof required/sizeof *required;
  if (g->properties.apiVersion < VK_API_VERSION_1_2) {
    if (!has_extension(list,count,VK_KHR_IMAGE_FORMAT_LIST_EXTENSION_NAME)) goto done;
    names[used++] = VK_KHR_IMAGE_FORMAT_LIST_EXTENSION_NAME;
  }
  g->render_minor = -1;
  if (has_extension(list,count,VK_EXT_PHYSICAL_DEVICE_DRM_EXTENSION_NAME)) {
    VkPhysicalDeviceDrmPropertiesEXT drm = {INFO(PHYSICAL_DEVICE_DRM_PROPERTIES_EXT)};
    VkPhysicalDeviceProperties2 device = {INFO(PHYSICAL_DEVICE_PROPERTIES_2),.pNext=&drm};
    properties(g->physical,&device);
    if (drm.hasRender) g->render_minor = drm.renderMinor;
  }
  g->dma_queue = VK_QUEUE_FAMILY_EXTERNAL;
  if (has_extension(list,count,VK_EXT_QUEUE_FAMILY_FOREIGN_EXTENSION_NAME)) {
    names[used++] = VK_EXT_QUEUE_FAMILY_FOREIGN_EXTENSION_NAME;
    g->dma_queue = VK_QUEUE_FAMILY_FOREIGN_EXT;
  }
  info->enabledExtensionCount = used;
  info->ppEnabledExtensionNames = names;
done:
  free(list);
}

static bool create_logical_device(struct Gpu *g, PFN_vkCreateDevice CreateDevice,
                                  PFN_vkGetDeviceProcAddr GetDeviceProcAddr,
                                  PFN_vkEnumerateDeviceExtensionProperties enumerate,
                                  PFN_vkGetPhysicalDeviceProperties2 properties) {
  float priority = 1;
  VkDeviceQueueCreateInfo qi = {INFO(DEVICE_QUEUE_CREATE_INFO),
                                .queueFamilyIndex = g->family, .queueCount = 1,
                                .pQueuePriorities = &priority};
  VkDeviceCreateInfo di = {INFO(DEVICE_CREATE_INFO), .queueCreateInfoCount = 1,
                           .pQueueCreateInfos = &qi};
  const char *names[5];
  dma_extensions(g,&di,names,enumerate,properties);
  VkDevice device;
  VkResult created = CreateDevice(g->physical,&di,NULL,&device);
  if (created != VK_SUCCESS && di.enabledExtensionCount) {
    di.enabledExtensionCount = 0;
    di.ppEnabledExtensionNames = NULL;
    created = CreateDevice(g->physical,&di,NULL,&device);
  }
  CHECK(created);
  g->device = device;
#define RESOLVE(n)                                                             \
  g->n = (PFN_vk##n)GetDeviceProcAddr(g->device, "vk" #n);                     \
  if (!g->n)                                                                   \
    return false;
  DEVICE_FUNCTIONS(RESOLVE)
#undef RESOLVE
  if (di.enabledExtensionCount) {
    g->memory_fd_properties = (PFN_vkGetMemoryFdPropertiesKHR)GetDeviceProcAddr(device,"vkGetMemoryFdPropertiesKHR");
    g->memory_fd = (PFN_vkGetMemoryFdKHR)GetDeviceProcAddr(device,"vkGetMemoryFdKHR");
  }
  g->GetDeviceQueue(g->device, g->family, 0, &g->queue);
  if (!create_commands(g, &g->pool, &g->commands, &g->fence)) return false;
  return compute_setup(g);
}
static bool device_matches_pci(VkPhysicalDevice physical, const char *pci,
                               PFN_vkEnumerateDeviceExtensionProperties enumerate,
                               PFN_vkGetPhysicalDeviceProperties2KHR properties) {
  if (!enumerate || !properties) return false;
  uint32_t count = 0;
  if (enumerate(physical, NULL, &count, NULL) != VK_SUCCESS || !count || count > 4096)
    return false;
  VkExtensionProperties *extensions = calloc(count, sizeof *extensions);
  if (!extensions) return false;
  bool supported = false;
  if (enumerate(physical, NULL, &count, extensions) == VK_SUCCESS)
    for (unsigned i = 0; i < count; ++i)
      if (!strcmp(extensions[i].extensionName, VK_EXT_PCI_BUS_INFO_EXTENSION_NAME)) {
        supported = true;
        break;
      }
  free(extensions);
  if (!supported) return false;
  VkPhysicalDevicePCIBusInfoPropertiesEXT address = {INFO(PHYSICAL_DEVICE_PCI_BUS_INFO_PROPERTIES_EXT)};
  VkPhysicalDeviceProperties2 device = {INFO(PHYSICAL_DEVICE_PROPERTIES_2), .pNext = &address};
  properties(physical, &device);
  char actual[32];
  snprintf(actual, sizeof actual, "%04x:%02x:%02x.%x", address.pciDomain, address.pciBus,
           address.pciDevice, address.pciFunction);
  return !strcmp(pci, actual);
}

static bool device_open(struct Gpu *g, bool allow_cpu, const char *pci) {
  if (!driver_open(&g->driver))
    return false;
  VkApplicationInfo app = {INFO(APPLICATION_INFO),
                           .pApplicationName = "AgenticOS",
                           .apiVersion = VK_API_VERSION_1_0};
  PFN_vkEnumerateInstanceVersion version = (PFN_vkEnumerateInstanceVersion)g->driver.resolve(NULL,"vkEnumerateInstanceVersion");
  uint32_t supported = VK_API_VERSION_1_0;
  if (version && version(&supported) == VK_SUCCESS && supported >= VK_API_VERSION_1_1)
    app.apiVersion = supported >= VK_API_VERSION_1_2 ? VK_API_VERSION_1_2 : VK_API_VERSION_1_1;
  const char *extension = VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME;
  VkInstanceCreateInfo ci = {INFO(INSTANCE_CREATE_INFO), .pApplicationInfo = &app,
                             .enabledExtensionCount = pci && app.apiVersion == VK_API_VERSION_1_0 ? 1 : 0,
                             .ppEnabledExtensionNames = pci ? &extension : NULL};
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
  PFN_vkEnumerateDeviceExtensionProperties enumerate_extensions = NULL;
  PFN_vkGetPhysicalDeviceProperties2KHR get_properties = NULL;
  if (pci || app.apiVersion >= VK_API_VERSION_1_1) {
    enumerate_extensions = (PFN_vkEnumerateDeviceExtensionProperties)g->driver.resolve(
        g->instance, "vkEnumerateDeviceExtensionProperties");
    get_properties = (PFN_vkGetPhysicalDeviceProperties2KHR)g->driver.resolve(
        g->instance, app.apiVersion >= VK_API_VERSION_1_1 ?
                     "vkGetPhysicalDeviceProperties2" : "vkGetPhysicalDeviceProperties2KHR");
  }
  unsigned char ranks[128];
  for (unsigned i = 0; i < count; i++) {
    VkPhysicalDeviceProperties p;
    GetPhysicalDeviceProperties(devices[i], &p);
    ranks[i] = pci && !device_matches_pci(devices[i], pci, enumerate_extensions, get_properties) ? 255
             : p.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU     ? 3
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
                              .depth_format = depth, .family = family,
                              .timestamp_bits = families[family].timestampValidBits};
      if (app.apiVersion >= VK_API_VERSION_1_1 && ranks[i] != 0) {
        candidate.image_format_properties = (PFN_vkGetPhysicalDeviceImageFormatProperties2)g->driver.resolve(g->instance,"vkGetPhysicalDeviceImageFormatProperties2");
        candidate.format_properties = (PFN_vkGetPhysicalDeviceFormatProperties2)g->driver.resolve(g->instance,"vkGetPhysicalDeviceFormatProperties2");
      }
      GetPhysicalDeviceProperties(physical, &candidate.properties);
      GetPhysicalDeviceMemoryProperties(physical, &candidate.memory);
      if (create_logical_device(&candidate, CreateDevice, GetDeviceProcAddr, enumerate_extensions, get_properties)) {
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
                     VkDeviceMemory *out, VkMemoryPropertyFlags *properties) {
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
  if (properties) *properties = g->memory.memoryTypes[best].propertyFlags;
  return true;
}
static void free_buffer(struct Gpu *g, struct Buffer *b) {
  if (b->mapped)
    g->UnmapMemory(g->device, b->memory);
  if (b->handle) {
    // Vulkan 可以重用 handle。釋放後即使取得相同數值，也必須重新登錄該緩衝區。
    for (unsigned i = 0; i < 3; i++) {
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
  VkMemoryPropertyFlags properties;
  if (!allocate(g, req, needed, prefer, &b->memory, &properties))
    return false;
  b->coherent = (properties & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) != 0;
  CHECK(g->BindBufferMemory(g->device, b->handle, b->memory, 0));
  if (needed & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) {
    CHECK(g->MapMemory(g->device, b->memory, 0, VK_WHOLE_SIZE, 0, &b->mapped));
  } else if (prefer & properties & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) {
    /* 保留區塊仍須位於裝置端。無法映射時沿用著色器輸出。 */
    void *mapped = NULL;
    if (g->MapMemory(g->device, b->memory, 0, VK_WHOLE_SIZE, 0, &mapped) == VK_SUCCESS)
      b->mapped = mapped;
  }
  b->capacity = bytes;
  return true;
}
enum { STAGING_RESERVE = 1024 * 1024, STAGING_SMALL_STEP = 64 * 1024,
       STAGING_GROW_STEP = 256 * 1024, DEVICE_TARGET_BYTES = 128 * 1024,
       DOUBLE_DEVICE_TARGET_BYTES = 16 * 1024 };
/* 只有連續 60 次都能節省至少四分之一和 1 MiB 時才縮小。
   以期間峰值決定新容量，避免最後一筆是小區域更新而在下一筆重新擴充。 */
static bool staging_peak(struct Buffer *b, size_t bytes, size_t *peak) {
  if (bytes > b->capacity - b->capacity / 4 || b->capacity - bytes < STAGING_RESERVE) {
    b->small_requests = 0;
    b->recent_peak = 0;
    return false;
  }
  if (bytes > b->recent_peak) b->recent_peak = bytes;
  if (++b->small_requests < 60) return false;
  *peak = b->recent_peak;
  b->small_requests = 0;
  b->recent_peak = 0;
  return true;
}

static void shrink_buffer(struct Gpu *g, struct Buffer *b, size_t peak, VkBufferUsageFlags usage,
                          VkMemoryPropertyFlags needed, VkMemoryPropertyFlags prefer) {
  struct Buffer next = {0};
  if (create_buffer(g, &next, peak, usage, needed, prefer)) {
    free_buffer(g, b);
    *b = next;
  } else {
    free_buffer(g, &next);
  }
}
static bool buffer(struct Gpu *g, struct Buffer *b, size_t bytes,
                   VkBufferUsageFlags usage) {
  if (b == &g->src) usage |= VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
  bool patches = b == &g->scanout_patches.pixels[0] || b == &g->scanout_patches.pixels[1];
  bool device_output = b == &g->device_dst || patches;
  VkMemoryPropertyFlags needed = device_output ? VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT
                                              : VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT;
  /* 合成結果每幀都由 CPU 讀回，優先使用主機端可快取的記憶體。 */
  VkMemoryPropertyFlags prefer = device_output ? 0 : b == &g->dst ? VK_MEMORY_PROPERTY_HOST_CACHED_BIT
                                                                 : VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
  if (patches && g->properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU)
    prefer = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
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
  size_t peak;
  if (staging_peak(b, bytes, &peak)) {
    if (peak) shrink_buffer(g, b, peak, usage, needed, prefer);
    else free_buffer(g, b);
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
      size_t peak;
      if (staging_peak(&g->dst, bytes, &peak)) {
        if (peak <= g->tile_dst.capacity) free_buffer(g, &g->dst);
        else shrink_buffer(g, &g->dst, peak, usage, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT,
                           VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
      }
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

bool gpu_dma_supported(const struct Gpu *g) {
  return g->memory_fd_properties &&
         (g->dma_queue == VK_QUEUE_FAMILY_FOREIGN_EXT || g->render_minor >= 0);
}

bool gpu_scanout_supported(const struct Gpu *g) {
  return gpu_dma_supported(g) && g->memory_fd;
}

static void free_scanout(struct Gpu *g,struct ScanoutImage *target) {
  if (target->image.handle) g->DestroyImage(g->device,target->image.handle,NULL);
  if (target->image.memory) g->FreeMemory(g->device,target->image.memory,NULL);
  *target = (struct ScanoutImage){0};
}

static void free_scanout_patches(struct Gpu *g) {
  for (unsigned i=0; i<GFX_SCANOUT_SLOTS; ++i)
    free_buffer(g,&g->scanout_patches.pixels[i]);
  g->scanout_patches.count = 0;
}

void gpu_scanout_release(struct Gpu *g) {
  for (unsigned i=0; i<GFX_SCANOUT_SLOTS; ++i) free_scanout(g,&g->scanout[i]);
  free_scanout_patches(g);
}

int gpu_scanout_allocate(struct Gpu *g,unsigned slot,unsigned width,unsigned height,struct GraphicsScanout *reply) {
  if (!gpu_scanout_supported(g) || slot >= GFX_SCANOUT_SLOTS || !graphics_extent(width,height)) return -1;
  const VkFormat format = VK_FORMAT_B8G8R8A8_UNORM;
  const VkExternalMemoryHandleTypeFlagBits type = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT;
  const uint64_t linear = 0;
  VkPhysicalDeviceExternalImageFormatInfo external = {INFO(PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO),.handleType=type};
  VkPhysicalDeviceImageDrmFormatModifierInfoEXT modifier = {INFO(PHYSICAL_DEVICE_IMAGE_DRM_FORMAT_MODIFIER_INFO_EXT),
    .pNext=&external,.drmFormatModifier=linear,.sharingMode=VK_SHARING_MODE_EXCLUSIVE};
  VkPhysicalDeviceImageFormatInfo2 query = {INFO(PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2),.pNext=&modifier,
    .format=format,.type=VK_IMAGE_TYPE_2D,.tiling=VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT,
    .usage=VK_IMAGE_USAGE_TRANSFER_DST_BIT};
  VkExternalImageFormatProperties exported = {INFO(EXTERNAL_IMAGE_FORMAT_PROPERTIES)};
  VkImageFormatProperties2 properties = {INFO(IMAGE_FORMAT_PROPERTIES_2),.pNext=&exported};
  if (g->image_format_properties(g->physical,&query,&properties) != VK_SUCCESS ||
      !(exported.externalMemoryProperties.externalMemoryFeatures & VK_EXTERNAL_MEMORY_FEATURE_EXPORTABLE_BIT) ||
      width > properties.imageFormatProperties.maxExtent.width || height > properties.imageFormatProperties.maxExtent.height)
    return -1;
  struct ScanoutImage *target = &g->scanout[slot];
  g->scanout_patches.count = 0;
  free_scanout(g,target);
  VkImageDrmFormatModifierListCreateInfoEXT list = {INFO(IMAGE_DRM_FORMAT_MODIFIER_LIST_CREATE_INFO_EXT),
    .drmFormatModifierCount=1,.pDrmFormatModifiers=&linear};
  VkExternalMemoryImageCreateInfo sharing = {INFO(EXTERNAL_MEMORY_IMAGE_CREATE_INFO),.pNext=&list,.handleTypes=type};
  VkImageCreateInfo image = {INFO(IMAGE_CREATE_INFO),.pNext=&sharing,.imageType=VK_IMAGE_TYPE_2D,
    .format=format,.extent={width,height,1},.mipLevels=1,.arrayLayers=1,.samples=VK_SAMPLE_COUNT_1_BIT,
    .tiling=query.tiling,.usage=query.usage,.sharingMode=VK_SHARING_MODE_EXCLUSIVE,.initialLayout=VK_IMAGE_LAYOUT_UNDEFINED};
  if (g->CreateImage(g->device,&image,NULL,&target->image.handle) != VK_SUCCESS) goto fail;
  VkMemoryRequirements req;
  g->GetImageMemoryRequirements(g->device,target->image.handle,&req);
  if (!req.memoryTypeBits) goto fail;
  uint32_t memory = (uint32_t)__builtin_ctz(req.memoryTypeBits);
  for (uint32_t i=0;i<g->memory.memoryTypeCount;++i)
    if ((req.memoryTypeBits & (1u << i)) && (g->memory.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) {
      memory=i;
      break;
    }
  VkMemoryDedicatedAllocateInfo dedicated = {INFO(MEMORY_DEDICATED_ALLOCATE_INFO),.image=target->image.handle};
  VkExportMemoryAllocateInfo export = {INFO(EXPORT_MEMORY_ALLOCATE_INFO),.pNext=&dedicated,.handleTypes=type};
  VkMemoryAllocateInfo alloc = {INFO(MEMORY_ALLOCATE_INFO),.pNext=&export,.allocationSize=req.size,.memoryTypeIndex=memory};
  if (g->AllocateMemory(g->device,&alloc,NULL,&target->image.memory) != VK_SUCCESS ||
      g->BindImageMemory(g->device,target->image.handle,target->image.memory,0) != VK_SUCCESS) goto fail;
  VkImageSubresource sub = {.aspectMask=VK_IMAGE_ASPECT_MEMORY_PLANE_0_BIT_EXT};
  VkSubresourceLayout plane;
  g->GetImageSubresourceLayout(g->device,target->image.handle,&sub,&plane);
  if (plane.rowPitch < width*4 || plane.rowPitch > UINT32_MAX || plane.offset > UINT32_MAX) goto fail;
  VkMemoryGetFdInfoKHR info = {INFO(MEMORY_GET_FD_INFO_KHR),.memory=target->image.memory,.handleType=type};
  int fd;
  if (g->memory_fd(g->device,&info,&fd) != VK_SUCCESS) goto fail;
  target->width = width;
  target->height = height;
  *reply = (struct GraphicsScanout){.modifier=linear,.status=GFX_OK,.format=GFX_SCANOUT_XRGB,
    .pitch=(uint32_t)plane.rowPitch,.offset=(uint32_t)plane.offset};
  return fd;
fail:
  free_scanout(g,target);
  return -1;
}

void gpu_release_dma(struct Gpu *g) {
  free_buffer(g,&g->dma_pixels);
  free_buffer(g,&g->video_planes);
  free_buffer(g,&g->cuda_planes);
  free_buffer(g,&g->video_import);
  free_buffer(g,&g->video_effect_inputs);
  if (g->video_timestamps) g->DestroyQueryPool(g->device,g->video_timestamps,NULL);
  g->video_timestamps = VK_NULL_HANDLE;
  g->video_profile_checked = g->video_profile = false;
  if (g->video_effect_pool) g->DestroyDescriptorPool(g->device,g->video_effect_pool,NULL);
  g->video_effect_pool = VK_NULL_HANDLE;
  g->video_effect_set = (struct ComputeSet){0};
  g->video_effect_count = g->video_effect_outputs = 0;
  g->video_dma = g->video_effect_dirty = g->video_scanout = false;
  g->dma_count = 0;
}

static bool dma_image_format(struct Gpu *g,const struct DmaFrame *frame,VkFormat format) {
  VkDrmFormatModifierPropertiesListEXT list = {INFO(DRM_FORMAT_MODIFIER_PROPERTIES_LIST_EXT)};
  VkFormatProperties2 properties = {INFO(FORMAT_PROPERTIES_2),.pNext=&list};
  g->format_properties(g->physical,format,&properties);
  if (!list.drmFormatModifierCount || list.drmFormatModifierCount > 1024) return false;
  VkDrmFormatModifierPropertiesEXT modifiers[1024];
  list.pDrmFormatModifierProperties = modifiers;
  g->format_properties(g->physical,format,&properties);
  bool found = false;
  for (unsigned i = 0; i < list.drmFormatModifierCount && !found; ++i)
    found = modifiers[i].drmFormatModifier == frame->modifier &&
            modifiers[i].drmFormatModifierPlaneCount == 1;
  if (!found) return false;
  VkPhysicalDeviceExternalImageFormatInfo external = {INFO(PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO),
    .handleType=VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT};
  VkPhysicalDeviceImageDrmFormatModifierInfoEXT modifier = {INFO(PHYSICAL_DEVICE_IMAGE_DRM_FORMAT_MODIFIER_INFO_EXT),
    .pNext=&external,.drmFormatModifier=frame->modifier,.sharingMode=VK_SHARING_MODE_EXCLUSIVE};
  VkPhysicalDeviceImageFormatInfo2 query = {INFO(PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2),.pNext=&modifier,
    .format=format,.type=VK_IMAGE_TYPE_2D,.tiling=VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT,
    .usage=VK_IMAGE_USAGE_TRANSFER_SRC_BIT};
  VkExternalImageFormatProperties external_props = {INFO(EXTERNAL_IMAGE_FORMAT_PROPERTIES)};
  VkImageFormatProperties2 image_props = {INFO(IMAGE_FORMAT_PROPERTIES_2),.pNext=&external_props};
  return g->image_format_properties(g->physical,&query,&image_props) == VK_SUCCESS &&
         (external_props.externalMemoryProperties.externalMemoryFeatures & VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT) &&
         frame->width <= image_props.imageFormatProperties.maxExtent.width &&
         frame->height <= image_props.imageFormatProperties.maxExtent.height;
}

static bool import_dma_image(struct Gpu *g,const struct DmaFrame *f,int fd,VkFormat format,struct Image *image) {
  VkSubresourceLayout plane = {.offset=f->offset,.rowPitch=f->stride};
  VkImageDrmFormatModifierExplicitCreateInfoEXT modifier = {INFO(IMAGE_DRM_FORMAT_MODIFIER_EXPLICIT_CREATE_INFO_EXT),
    .drmFormatModifier=f->modifier,.drmFormatModifierPlaneCount=1,.pPlaneLayouts=&plane};
  VkExternalMemoryImageCreateInfo external = {INFO(EXTERNAL_MEMORY_IMAGE_CREATE_INFO),.pNext=&modifier,
    .handleTypes=VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT};
  VkImageCreateInfo create = {INFO(IMAGE_CREATE_INFO),.pNext=&external,.imageType=VK_IMAGE_TYPE_2D,
    .format=format,.extent={f->width,f->height,1},.mipLevels=1,.arrayLayers=1,.samples=VK_SAMPLE_COUNT_1_BIT,
    .tiling=VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT,.usage=VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
    .sharingMode=VK_SHARING_MODE_EXCLUSIVE,.initialLayout=VK_IMAGE_LAYOUT_UNDEFINED};
  if (g->CreateImage(g->device,&create,NULL,&image->handle) != VK_SUCCESS) return false;
  VkMemoryFdPropertiesKHR fd_props = {INFO(MEMORY_FD_PROPERTIES_KHR)};
  if (g->memory_fd_properties(g->device,VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT,fd,&fd_props) != VK_SUCCESS)
    return false;
  VkMemoryRequirements req;
  g->GetImageMemoryRequirements(g->device,image->handle,&req);
  uint32_t types = req.memoryTypeBits & fd_props.memoryTypeBits;
  if (!types) return false;
  off_t extent = lseek(fd,0,SEEK_END);
  if (extent <= 0 || (uint64_t)extent < req.size) return false;
  int owned = fcntl(fd,F_DUPFD_CLOEXEC,0);
  if (owned < 0) return false;
  VkMemoryDedicatedAllocateInfo dedicated = {INFO(MEMORY_DEDICATED_ALLOCATE_INFO),.image=image->handle};
  VkImportMemoryFdInfoKHR import = {INFO(IMPORT_MEMORY_FD_INFO_KHR),.pNext=&dedicated,
    .handleType=VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT,.fd=owned};
  VkMemoryAllocateInfo allocation = {INFO(MEMORY_ALLOCATE_INFO),.pNext=&import,
    .allocationSize=(VkDeviceSize)extent,.memoryTypeIndex=(uint32_t)__builtin_ctz(types)};
  if (g->AllocateMemory(g->device,&allocation,NULL,&image->memory) != VK_SUCCESS) {
    close(owned);
    return false;
  }
  return g->BindImageMemory(g->device,image->handle,image->memory,0) == VK_SUCCESS;
}

uint32_t gpu_import_dma(struct Gpu *g,const struct DmaFrame *f,int fd) {
  if (!gpu_dma_supported(g) || !dma_frame_valid(f) ||
      (g->dma_queue == VK_QUEUE_FAMILY_EXTERNAL && f->render_minor != g->render_minor))
    return GFX_DMA_UNSUPPORTED;
  bool rgba = f->format == DMA_XBGR8888 || f->format == DMA_ABGR8888;
  VkFormat format = rgba ? VK_FORMAT_R8G8B8A8_UNORM : VK_FORMAT_B8G8R8A8_UNORM;
  if (!dma_image_format(g,f,format)) return GFX_DMA_UNSUPPORTED;
  if (g->video_dma) gpu_release_dma(g);
  struct Image image = {0};
  uint32_t status = GFX_DMA_UNSUPPORTED;
  if (!import_dma_image(g,f,fd,format,&image)) goto done;
  size_t bytes = (size_t)f->width*f->height*4;
  if (g->dma_pixels.capacity != bytes) {
    gpu_release_dma(g);
    if (!create_buffer(g,&g->dma_pixels,bytes,VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                       VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,0)) {
      gpu_release_dma(g);
      goto done;
    }
  }
  if (!begin(g,g->commands)) goto done;
  /* WPE 已等到來源可讀。所有權在複製後歸還，瀏覽器收到 ACK 才會重用。 */
  VkImageMemoryBarrier image_barrier = {INFO(IMAGE_MEMORY_BARRIER),.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT,
    .oldLayout=VK_IMAGE_LAYOUT_GENERAL,.newLayout=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
    .srcQueueFamilyIndex=g->dma_queue,.dstQueueFamilyIndex=g->family,.image=image.handle,
    .subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1}};
  g->CmdPipelineBarrier(g->commands,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,
                        0,0,NULL,0,NULL,1,&image_barrier);
  VkBufferImageCopy copy={.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1},.imageExtent={f->width,f->height,1}};
  g->CmdCopyImageToBuffer(g->commands,image.handle,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,g->dma_pixels.handle,1,&copy);
  image_barrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
  image_barrier.dstAccessMask = 0;
  image_barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
  image_barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
  image_barrier.srcQueueFamilyIndex = g->family;
  image_barrier.dstQueueFamilyIndex = g->dma_queue;
  VkMemoryBarrier ready = {INFO(MEMORY_BARRIER),.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT,.dstAccessMask=VK_ACCESS_SHADER_READ_BIT};
  g->CmdPipelineBarrier(g->commands,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                        0,1,&ready,0,NULL,1,&image_barrier);
  status = GFX_ERROR;
  if (g->EndCommandBuffer(g->commands) == VK_SUCCESS && g->ResetFences(g->device,1,&g->fence) == VK_SUCCESS) {
    VkSubmitInfo submit = {INFO(SUBMIT_INFO),.commandBufferCount=1,.pCommandBuffers=&g->commands};
    if (g->QueueSubmit(g->queue,1,&submit,g->fence) == VK_SUCCESS) {
      if (g->WaitForFences(g->device,1,&g->fence,VK_TRUE,3000000000ULL) == VK_SUCCESS) {
        g->dma_count = f->width*f->height;
        g->dma_rgba = rgba;
        status = GFX_OK;
      } else {
        /* 逾時後由桌面終止此工作程序，避免在 GPU 尚持有影像時回傳 ACK。 */
        _exit(1);
      }
    }
  }
done:
  if (image.handle) g->DestroyImage(g->device,image.handle,NULL);
  if (image.memory) g->FreeMemory(g->device,image.memory,NULL);
  return status;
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
static unsigned double_group_height(const struct Gpu *g) {
  const VkPhysicalDeviceLimits *limits = &g->properties.limits;
  unsigned threads = limits->maxComputeWorkGroupInvocations;
  if (g->driver.double_group_limit && g->driver.double_group_limit < threads)
    threads = g->driver.double_group_limit;
  /* 兩倍縮放時每個工作項產生四個像素，相鄰工作項共用一列及一欄角點。 */
  if (threads >= COMPUTE_GROUP * WIDE_DOUBLE_HEIGHT &&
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
  VkDescriptorPoolSize size = {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 3};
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
  VkDescriptorSetLayoutBinding binds[3];
  for (unsigned i = 0; i < 3; i++)
    binds[i] = (VkDescriptorSetLayoutBinding){
        .binding = i,
        .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        .descriptorCount = 1,
        .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT};
  VkDescriptorSetLayoutCreateInfo di = {INFO(DESCRIPTOR_SET_LAYOUT_CREATE_INFO),
                                        .bindingCount = 3, .pBindings = binds};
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
                                   const VkDescriptorBufferInfo infos[3]) {
  VkWriteDescriptorSet writes[3];
  unsigned count = 0;
  for (unsigned i = 0; i < 3; i++) {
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
                                 const VkDescriptorBufferInfo infos[3]) {
  update_compose_buffers(g, set, infos);
  g->CmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_COMPUTE,
                           g->compute_layout, 0, 1, &set->handle, 0,
                           NULL);
}

static bool create_video_pipeline(struct Gpu *g) {
  VkShaderModule module;
  if (!shader(g,video_comp,sizeof video_comp,&module)) return false;
  VkComputePipelineCreateInfo info = {INFO(COMPUTE_PIPELINE_CREATE_INFO),.layout=g->compute_layout,
    .stage={INFO(PIPELINE_SHADER_STAGE_CREATE_INFO),.stage=VK_SHADER_STAGE_COMPUTE_BIT,.module=module,.pName="main"}};
  VkResult result = g->CreateComputePipelines(g->device,VK_NULL_HANDLE,1,&info,NULL,&g->video_pipeline);
  g->DestroyShaderModule(g->device,module,NULL);
  return result == VK_SUCCESS;
}

int gpu_allocate_video(struct Gpu *g,struct VideoMemory *reply) {
  if (!gpu_dma_supported(g) || !g->memory_fd || g->properties.vendorID != 0x10de ||
      g->cuda_planes.handle) return -1;
  const VkExternalMemoryHandleTypeFlagBits type = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT;
  VkExternalMemoryBufferCreateInfo external = {INFO(EXTERNAL_MEMORY_BUFFER_CREATE_INFO),.handleTypes=type};
  VkBufferCreateInfo info = {INFO(BUFFER_CREATE_INFO),.pNext=&external,.size=VIDEO_CUDA_CAPACITY,
    .usage=VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,.sharingMode=VK_SHARING_MODE_EXCLUSIVE};
  struct Buffer *buffer = &g->cuda_planes;
  if (g->CreateBuffer(g->device,&info,NULL,&buffer->handle) != VK_SUCCESS) return -1;
  VkMemoryRequirements req;
  g->GetBufferMemoryRequirements(g->device,buffer->handle,&req);
  uint32_t memory = g->memory.memoryTypeCount;
  for (uint32_t i = 0; i < g->memory.memoryTypeCount; ++i) {
    if ((req.memoryTypeBits & (1u<<i)) && (g->memory.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) {
      memory = i;
      break;
    }
  }
  if (memory == g->memory.memoryTypeCount) goto rejected;
  VkMemoryDedicatedAllocateInfo dedicated = {INFO(MEMORY_DEDICATED_ALLOCATE_INFO),.buffer=buffer->handle};
  VkExportMemoryAllocateInfo out = {INFO(EXPORT_MEMORY_ALLOCATE_INFO),.pNext=&dedicated,.handleTypes=type};
  VkMemoryAllocateInfo alloc = {INFO(MEMORY_ALLOCATE_INFO),.pNext=&out,.allocationSize=req.size,.memoryTypeIndex=memory};
  if (g->AllocateMemory(g->device,&alloc,NULL,&buffer->memory) != VK_SUCCESS ||
      g->BindBufferMemory(g->device,buffer->handle,buffer->memory,0) != VK_SUCCESS || !begin(g,g->commands)) goto rejected;
  VkBufferMemoryBarrier release = {INFO(BUFFER_MEMORY_BARRIER),.srcQueueFamilyIndex=g->family,
    .dstQueueFamilyIndex=VK_QUEUE_FAMILY_EXTERNAL,.buffer=buffer->handle,.size=VK_WHOLE_SIZE};
  g->CmdPipelineBarrier(g->commands,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                        0,0,NULL,1,&release,0,NULL);
  if (!submit(g,g->commands,g->fence,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,0)) goto rejected;
  if (g->WaitForFences(g->device,1,&g->fence,VK_TRUE,3000000000ULL) != VK_SUCCESS) _exit(1);
  VkMemoryGetFdInfoKHR export = {INFO(MEMORY_GET_FD_INFO_KHR),.memory=buffer->memory,.handleType=type};
  int fd;
  if (g->memory_fd(g->device,&export,&fd) != VK_SUCCESS) goto rejected;
  buffer->capacity = VIDEO_CUDA_CAPACITY;
  *reply = (struct VideoMemory){.bytes=req.size,.status=GFX_OK};
  return fd;
rejected:
  free_buffer(g,buffer);
  return -1;
}

static bool import_linear_video(struct Gpu *g,int fd,size_t size,VkBufferUsageFlags usage,
                                struct Buffer *buffer) {
  const VkExternalMemoryHandleTypeFlagBits handle = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT;
  VkExternalMemoryBufferCreateInfo external = {INFO(EXTERNAL_MEMORY_BUFFER_CREATE_INFO),.handleTypes=handle};
  VkBufferCreateInfo info = {INFO(BUFFER_CREATE_INFO),.pNext=&external,.size=size,
    .usage=usage,.sharingMode=VK_SHARING_MODE_EXCLUSIVE};
  if (g->CreateBuffer(g->device,&info,NULL,&buffer->handle) != VK_SUCCESS) return false;
  VkMemoryFdPropertiesKHR properties = {INFO(MEMORY_FD_PROPERTIES_KHR)};
  if (g->memory_fd_properties(g->device,handle,fd,&properties) != VK_SUCCESS) return false;
  VkMemoryRequirements requirements;
  g->GetBufferMemoryRequirements(g->device,buffer->handle,&requirements);
  uint32_t types = requirements.memoryTypeBits & properties.memoryTypeBits;
  if (!types || requirements.size > size) return false;
  int owned = fcntl(fd,F_DUPFD_CLOEXEC,0);
  if (owned < 0) return false;
  VkMemoryDedicatedAllocateInfo dedicated = {INFO(MEMORY_DEDICATED_ALLOCATE_INFO),.buffer=buffer->handle};
  VkImportMemoryFdInfoKHR import = {INFO(IMPORT_MEMORY_FD_INFO_KHR),.pNext=&dedicated,.handleType=handle,.fd=owned};
  VkMemoryAllocateInfo allocation = {INFO(MEMORY_ALLOCATE_INFO),.pNext=&import,.allocationSize=size,
    .memoryTypeIndex=(uint32_t)__builtin_ctz(types)};
  if (g->AllocateMemory(g->device,&allocation,NULL,&buffer->memory) != VK_SUCCESS) {
    close(owned);
    return false;
  }
  buffer->capacity = size;
  return g->BindBufferMemory(g->device,buffer->handle,buffer->memory,0) == VK_SUCCESS;
}

static struct Buffer *video_linear_source(struct Gpu *g,int fd,size_t bytes,bool foreign,
                                          struct Buffer *temporary,bool *copied) {
  const unsigned transfer = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
  const unsigned storage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
  struct stat info;
  if (foreign && !fstat(fd,&info) && info.st_ino) {
    /* VA-API 線性輸出沿用同一塊 DMA-BUF。每幀只重新取得內容的擁有權。 */
    struct Buffer *cached = &g->video_import;
    if (cached->handle && g->video_import_dev == info.st_dev &&
        g->video_import_ino == info.st_ino && cached->capacity == bytes) {
      *copied = true;
      return cached;
    }
    free_buffer(g,cached);
    if (import_linear_video(g,fd,bytes,transfer,cached)) {
      g->video_import_dev = info.st_dev;
      g->video_import_ino = info.st_ino;
      *copied = true;
      return cached;
    }
    free_buffer(g,cached);
  }
  return import_linear_video(g,fd,bytes,storage,temporary) ? temporary : NULL;
}

static bool video_plane_buffer(struct Gpu *g,size_t bytes,VkBufferUsageFlags usage) {
  if (g->video_planes.capacity == bytes) return true;
  free_buffer(g,&g->video_planes);
  if (create_buffer(g,&g->video_planes,bytes,usage,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,0)) return true;
  free_buffer(g,&g->video_planes);
  return false;
}

static uint64_t video_clock_us(void) {
  struct timespec now;
  if (clock_gettime(CLOCK_MONOTONIC,&now)) return 0;
  return (uint64_t)now.tv_sec*1000000 + (uint64_t)now.tv_nsec/1000;
}

static void video_profile_open(struct Gpu *g) {
  if (g->video_profile_checked) return;
  g->video_profile_checked = true;
  g->video_profile = access("/run/agenticos-profile-frames",F_OK) == 0;
  if (g->video_profile && g->timestamp_bits) {
    VkQueryPoolCreateInfo info = {INFO(QUERY_POOL_CREATE_INFO),
      .queryType=VK_QUERY_TYPE_TIMESTAMP,.queryCount=3};
    if (g->CreateQueryPool(g->device,&info,NULL,&g->video_timestamps) != VK_SUCCESS)
      g->video_timestamps = VK_NULL_HANDLE;
  }
}

static void video_profile_frame(struct Gpu *g,const char *path,uint64_t start,uint64_t queued) {
  uint64_t done = video_clock_us(), ticks[3];
  double acquire = -1, convert = -1;
  if (g->video_timestamps &&
      g->GetQueryPoolResults(g->device,g->video_timestamps,0,3,sizeof ticks,ticks,sizeof *ticks,
                              VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) {
    const uint64_t mask = UINT64_MAX>>(64-g->timestamp_bits);
    const double us = g->properties.limits.timestampPeriod/1000.0;
    acquire = ((ticks[1]-ticks[0])&mask)*us;
    convert = ((ticks[2]-ticks[1])&mask)*us;
  }
  fprintf(stderr,"wallpaper_gpu_profile path=%s setup_us=%llu wait_us=%llu acquire_us=%.2f convert_us=%.2f\n",
          path,(unsigned long long)(queued-start),(unsigned long long)(done-queued),acquire,convert);
}

static void copy_video_planes(struct Gpu *g,const struct Image image[2],const struct VideoFrame *frame,
                              const uint32_t constants[7]) {
  VkImageMemoryBarrier barriers[2];
  VkBufferImageCopy copies[2];
  for (unsigned p = 0; p < 2; ++p) {
    barriers[p] = (VkImageMemoryBarrier){INFO(IMAGE_MEMORY_BARRIER),.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT,
      .oldLayout=VK_IMAGE_LAYOUT_GENERAL,.newLayout=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
      .srcQueueFamilyIndex=g->dma_queue,.dstQueueFamilyIndex=g->family,.image=image[p].handle,
      .subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1}};
    copies[p] = (VkBufferImageCopy){.bufferOffset=p ? constants[5] : 0,
      .bufferRowLength=constants[2]>>p,.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1},
      .imageExtent={frame->width>>p,frame->height>>p,1}};
  }
  g->CmdPipelineBarrier(g->commands,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,
                        0,0,NULL,0,NULL,2,barriers);
  for (unsigned p = 0; p < 2; ++p) {
    g->CmdCopyImageToBuffer(g->commands,image[p].handle,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                            g->video_planes.handle,1,&copies[p]);
    barriers[p].srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    barriers[p].dstAccessMask = 0;
    barriers[p].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    barriers[p].newLayout = VK_IMAGE_LAYOUT_GENERAL;
    barriers[p].srcQueueFamilyIndex = g->family;
    barriers[p].dstQueueFamilyIndex = g->dma_queue;
  }
  VkMemoryBarrier sync = {INFO(MEMORY_BARRIER),.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT,
    .dstAccessMask=VK_ACCESS_SHADER_READ_BIT};
  g->CmdPipelineBarrier(g->commands,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                        0,1,&sync,0,NULL,2,barriers);
}

uint32_t gpu_import_video(struct Gpu *g,const struct VideoFrame *frame,int fd) {
  if (!gpu_dma_supported(g) || !video_frame_valid(frame)) return GFX_DMA_UNSUPPORTED;
  const bool cuda = frame->modifier == VIDEO_SHARED_CUDA;
  if (cuda ? fd >= 0 || !g->cuda_planes.handle || frame->render_minor != g->render_minor : fd < 0)
    return GFX_DMA_UNSUPPORTED;
  uint64_t y_end = frame->y_offset + (uint64_t)frame->y_stride*frame->height;
  uint64_t uv_end = frame->uv_offset + (uint64_t)frame->uv_stride*(frame->height/2);
  off_t extent = cuda ? (off_t)g->cuda_planes.capacity : lseek(fd,0,SEEK_END);
  if (extent < 0 || (uint64_t)extent < y_end || (uint64_t)extent < uv_end ||
      (uint64_t)extent > g->properties.limits.maxStorageBufferRange) return GFX_DMA_UNSUPPORTED;

  video_profile_open(g);
  const uint64_t started = g->video_profile ? video_clock_us() : 0;
  const bool linear = cuda || frame->modifier == 0;
  struct Buffer imported = {0};
  struct Image images[2] = {0};
  struct Buffer *source = &imported;
  bool copied = false;
  uint32_t constants[] = {frame->width,frame->height,frame->y_stride,frame->uv_stride,
                         frame->y_offset,frame->uv_offset,frame->color};
  uint32_t status = GFX_DMA_UNSUPPORTED;
  const unsigned buffer_flags = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
  const unsigned count = frame->width*frame->height;
  if (cuda) source = &g->cuda_planes;
  else if (linear) {
    const bool foreign = frame->render_minor != g->render_minor;
    source = video_linear_source(g,fd,(size_t)extent,foreign,&imported,&copied);
    if (!source) goto done;
  } else {
    if (g->dma_queue == VK_QUEUE_FAMILY_EXTERNAL && frame->render_minor != g->render_minor) goto done;
    struct DmaFrame planes[] = {
      {.width=frame->width,.height=frame->height,.stride=frame->y_stride,.offset=frame->y_offset,.modifier=frame->modifier},
      {.width=frame->width/2,.height=frame->height/2,.stride=frame->uv_stride,.offset=frame->uv_offset,.modifier=frame->modifier}
    };
    const VkFormat formats[] = {VK_FORMAT_R8_UNORM,VK_FORMAT_R8G8_UNORM};
    for (unsigned p = 0; p < 2; ++p)
      if (!dma_image_format(g,&planes[p],formats[p]) || !import_dma_image(g,&planes[p],fd,formats[p],&images[p]))
        goto done;
    constants[2] = constants[3] = (frame->width+3u)&~3u;
    constants[4] = 0;
    constants[5] = constants[2]*frame->height;
    size_t bytes = constants[5]+constants[3]*(frame->height/2);
    if (!video_plane_buffer(g,bytes,buffer_flags)) goto done;
    source = &g->video_planes;
  }
  const uint64_t size = ((y_end > uv_end ? y_end : uv_end)+3u)&~UINT64_C(3);
  if (copied && (size > source->capacity ||
      !video_plane_buffer(g,size,buffer_flags))) {
    free_buffer(g,&g->video_import);
    copied = false;
    source = video_linear_source(g,fd,(size_t)extent,false,&imported,&copied);
    if (!source) goto done;
  }
  if (g->dma_pixels.capacity < count*4u) {
    free_buffer(g,&g->dma_pixels);
    g->dma_count = 0;
    if (!create_buffer(g,&g->dma_pixels,count*4u,buffer_flags | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                       VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,0)) goto done;
  }
  if ((!g->video_pipeline && !create_video_pipeline(g)) || !begin(g,g->commands)) goto done;
  if (g->video_timestamps) {
    g->CmdResetQueryPool(g->commands,g->video_timestamps,0,3);
    g->CmdWriteTimestamp(g->commands,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,g->video_timestamps,0);
  }
  const uint32_t queue = cuda ? VK_QUEUE_FAMILY_EXTERNAL : g->dma_queue;
  const VkAccessFlags read = copied ? VK_ACCESS_TRANSFER_READ_BIT : VK_ACCESS_SHADER_READ_BIT;
  const VkPipelineStageFlags read_stage = copied ? VK_PIPELINE_STAGE_TRANSFER_BIT : VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
  VkBufferMemoryBarrier ownership = {INFO(BUFFER_MEMORY_BARRIER),.dstAccessMask=read,
    .srcQueueFamilyIndex=queue,.dstQueueFamilyIndex=g->family,.buffer=source->handle,.size=VK_WHOLE_SIZE};
  if (linear) {
    g->CmdPipelineBarrier(g->commands,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,read_stage,
                          0,0,NULL,1,&ownership,0,NULL);
  } else copy_video_planes(g,images,frame,constants);
  if (copied) {
    /* 將外卡平面搬到本卡一次，避免轉色著色器逐像素讀取外卡記憶體。 */
    VkBufferCopy region = {.size=size};
    g->CmdCopyBuffer(g->commands,source->handle,g->video_planes.handle,1,&region);
    ownership.srcAccessMask = read;
    ownership.dstAccessMask = 0;
    ownership.srcQueueFamilyIndex = g->family;
    ownership.dstQueueFamilyIndex = queue;
    VkMemoryBarrier available = {INFO(MEMORY_BARRIER),.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT,
                                .dstAccessMask=VK_ACCESS_SHADER_READ_BIT};
    g->CmdPipelineBarrier(g->commands,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                          0,1,&available,1,&ownership,0,NULL);
    source = &g->video_planes;
  }
  if (g->video_timestamps)
    g->CmdWriteTimestamp(g->commands,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,g->video_timestamps,1);
  VkDescriptorBufferInfo descriptors[] = {{source->handle,0,source->capacity},
    {g->dma_pixels.handle,0,g->dma_pixels.capacity},{source->handle,0,source->capacity}};
  g->CmdBindPipeline(g->commands,VK_PIPELINE_BIND_POINT_COMPUTE,g->video_pipeline);
  bind_compose_buffers(g,g->commands,&g->compose_set,descriptors);
  g->CmdPushConstants(g->commands,g->compute_layout,VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof constants,constants);
  g->CmdDispatch(g->commands,(frame->width+7)/8,(frame->height+7)/8,1);
  const bool release = linear && !copied;
  if (release) {
    ownership.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
    ownership.dstAccessMask = 0;
    ownership.srcQueueFamilyIndex = g->family;
    ownership.dstQueueFamilyIndex = queue;
  }
  VkMemoryBarrier ready = {INFO(MEMORY_BARRIER),.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT,.dstAccessMask=VK_ACCESS_SHADER_READ_BIT};
  g->CmdPipelineBarrier(g->commands,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                        0,1,&ready,release ? 1u : 0u,release ? &ownership : NULL,0,NULL);
  if (g->video_timestamps)
    g->CmdWriteTimestamp(g->commands,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,g->video_timestamps,2);
  status = GFX_ERROR;
  if (g->EndCommandBuffer(g->commands) == VK_SUCCESS && g->ResetFences(g->device,1,&g->fence) == VK_SUCCESS) {
    VkSubmitInfo submit_info = {INFO(SUBMIT_INFO),.commandBufferCount=1,.pCommandBuffers=&g->commands};
    const uint64_t queued = started ? video_clock_us() : 0;
    if (g->QueueSubmit(g->queue,1,&submit_info,g->fence) == VK_SUCCESS) {
      if (g->WaitForFences(g->device,1,&g->fence,VK_TRUE,3000000000ULL) != VK_SUCCESS) _exit(1);
      if (started) video_profile_frame(g,cuda ? "cuda" : copied ? "local-copy" : linear ? "linear" : "tiled",
                                       started,queued);
      if (!g->video_dma || g->dma_count != count) g->video_effect_count = g->video_effect_outputs = 0;
      g->dma_count = count;
      g->dma_rgba = false;
      g->video_dma = g->video_effect_dirty = true;
      status = GFX_OK;
    }
  }
done:
  free_buffer(g,&imported);
  for (unsigned p = 0; p < 2; ++p) {
    if (images[p].handle) g->DestroyImage(g->device,images[p].handle,NULL);
    if (images[p].memory) g->FreeMemory(g->device,images[p].memory,NULL);
  }
  return status;
}
static bool grow_video_pixels(struct Gpu *g,size_t bytes) {
  if (g->dma_pixels.capacity >= bytes) return true;
  struct Buffer buffer = {0};
  const unsigned usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                         VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
  if (!create_buffer(g,&buffer,bytes,usage,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,0)) return false;
  if (!begin(g,g->commands)) goto fail;
  VkMemoryBarrier ready = {INFO(MEMORY_BARRIER),.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT,
                           .dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT};
  g->CmdPipelineBarrier(g->commands,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,
                        0,1,&ready,0,NULL,0,NULL);
  VkBufferCopy copy = {.size=g->dma_count*sizeof(uint32_t)};
  g->CmdCopyBuffer(g->commands,g->dma_pixels.handle,buffer.handle,1,&copy);
  VkMemoryBarrier copied = {INFO(MEMORY_BARRIER),.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT,
                            .dstAccessMask=VK_ACCESS_SHADER_READ_BIT};
  g->CmdPipelineBarrier(g->commands,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                        0,1,&copied,0,NULL,0,NULL);
  if (!submit(g,g->commands,g->fence,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT)) goto fail;
  if (g->WaitForFences(g->device,1,&g->fence,VK_TRUE,3000000000ULL) != VK_SUCCESS) _exit(1);
  free_buffer(g,&g->dma_pixels);
  g->dma_pixels = buffer;
  return true;
fail:
  free_buffer(g,&buffer);
  return false;
}

bool gpu_video_effects(struct Gpu *g,const struct GraphicsVideoEffect *effects,unsigned count,
                       const uint32_t *input,unsigned words,unsigned outputs) {
  if (!g->video_dma || !g->dma_count || !graphics_video_effects_valid(effects,count,words,outputs))
    return false;
  if (count) {
    size_t bytes = (size_t)words*sizeof *input, atlas = (size_t)(g->dma_count+outputs)*sizeof *input;
    if (atlas > g->properties.limits.maxStorageBufferRange || bytes > g->properties.limits.maxStorageBufferRange ||
        !grow_video_pixels(g,atlas) || !buffer(g,&g->video_effect_inputs,bytes,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT))
      return false;
    if (!g->video_effect_pool &&
        !create_descriptor_set(g,&g->video_effect_pool,&g->video_effect_set.handle)) {
      if (g->video_effect_pool) g->DestroyDescriptorPool(g->device,g->video_effect_pool,NULL);
      g->video_effect_pool = VK_NULL_HANDLE;
      return false;
    }
    memcpy(g->video_effect_inputs.mapped,input,bytes);
    if (!sync_memory(g,&g->video_effect_inputs,bytes,true)) return false;
    memcpy(g->video_effects,effects,count*sizeof *effects);
  }
  g->video_effect_count = count;
  g->video_effect_outputs = outputs;
  g->video_effect_dirty = count != 0;
  return true;
}

static void record_video_effects(struct Gpu *g) {
  if (!g->video_effect_count || !g->video_effect_dirty) return;
  VkDeviceSize limit = g->properties.limits.maxStorageBufferRange;
  VkDescriptorBufferInfo atlas = compose_buffer_info(&g->dma_pixels,limit);
  VkDescriptorBufferInfo infos[] = {compose_buffer_info(&g->video_effect_inputs,limit),atlas,atlas};
  bind_compose_pipeline(g,g->commands,false);
  bind_compose_buffers(g,g->commands,&g->video_effect_set,infos);
  for (unsigned i=0; i<g->video_effect_count; ++i) {
    const struct GraphicsVideoEffect *op = g->video_effects+i;
    struct ComposeConstants constants = {
      .frame={.layer_pixels=g->dma_count,.layer_rgba=GFX_THEME_GLASS_PIXELS,
        .x=op->output,.w=op->w,.h=op->h,
        .orb={.cx=op->x,.cy=op->y,.tick=op->refract,.level=op->opacity,.left=op->color}},
      .raster.grid={.x=op->input,.y=0xc0000000u,.h=g->dma_count+op->output}};
    unsigned width = op->w, height = op->h;
    if (op->kind == GFX_VIDEO_BLEND) {
      constants.frame.layer_rgba |= GFX_THEME_BACKDROP;
      constants.frame.orb.span = op->w;
      width = 1024;
      height = (op->w+width-1)/width;
    } else constants.frame.sw = (op->w+GFX_THEME_SAMPLE_STEP-1)/GFX_THEME_SAMPLE_STEP+3;
    g->CmdPushConstants(g->commands,g->compute_layout,VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof constants,&constants);
    g->CmdDispatch(g->commands,(width+7)/8,(height+7)/8,1);
    VkMemoryBarrier ready = {INFO(MEMORY_BARRIER),.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT,
                             .dstAccessMask=VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT};
    g->CmdPipelineBarrier(g->commands,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                          0,1,&ready,0,NULL,0,NULL);
  }
}

static void record_compose(struct Gpu *g, VkCommandBuffer commands, const struct FrameSpec *f,
                           const struct OrbRaster *raster, const struct Region *tile,
                           bool double_scale, unsigned source_word, unsigned output_word, bool dma) {
  /* 非光球畫格的 grid.x 與 grid.w 分別是來源與輸出起點，單位為 uint32_t。 */
  struct ComposeConstants constants = {.frame = *f, .raster.grid = {.x = source_word, .h = output_word}};
  if (dma) {
    constants.raster.grid.y = 0x80000000u;
    if (g->video_effect_count) {
      constants.raster.grid.y |= 0x40000000u;
      constants.raster.grid.y |= g->video_effect_outputs;
    }
  }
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
  /* 原尺寸 RGB 的大範圍更新，讓每個執行緒沿同一列處理四點。 */
  if (!double_scale && !raster && !dma && !f->orb.span && !f->rotation &&
      f->sw == f->dw && f->sh == f->dh && width >= 128 &&
      (uint64_t)width * height >= (f->layer_pixels ? 131072u : 32768u) &&
      !(f->layer_rgba & (GFX_THEME_EFFECT_MASK | GFX_OUTPUT_COLOR_MASK)) &&
      f->format.red == 264 && f->format.green == 136 && f->format.blue == 8 &&
      (!f->format.alpha || f->format.alpha == 392))
    width = (width + 3u) / 4u;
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
  bool double_scale = !compact && !f->orb.span && !(f->layer_rgba & GFX_THEME_EFFECT_MASK) &&
      f->dw == 2 * (quarter_turn ? f->sh : f->sw) &&
      f->dh == 2 * (quarter_turn ? f->sw : f->sh);
  int start_slot = -1;
  if (double_scale) start_slot = observe_double(g, f);
  else collect_double(g);
  if (start_slot >= 0) {
    /* 在本幀送件前啟動背景編譯，讓首次合成與讀回的時間也能用來準備專用管線。 */
    struct DoublePipeline pending = {
        .panel = g->observed_panel, .height = double_group_height(g)};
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

static VkBufferImageCopy scanout_copy(struct Region area,size_t offset) {
  return (VkBufferImageCopy){.bufferOffset=offset,.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1},
    .imageOffset={(int32_t)area.x,(int32_t)area.y,0},.imageExtent={area.w,area.h,1}};
}

static bool copy_scanout(struct Gpu *g,struct ScanoutImage *target,const struct Buffer *pixels,
                         const VkBufferImageCopy *copies,unsigned count,bool reuse_previous,bool host) {
  VkMemoryBarrier ready = {INFO(MEMORY_BARRIER),.srcAccessMask=host ? VK_ACCESS_HOST_WRITE_BIT : VK_ACCESS_SHADER_WRITE_BIT,
    .dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT};
  VkImageMemoryBarrier image = {INFO(IMAGE_MEMORY_BARRIER),.dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT,
    .oldLayout=target->initialized ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_UNDEFINED,
    .newLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
    .srcQueueFamilyIndex=target->initialized ? g->dma_queue : VK_QUEUE_FAMILY_IGNORED,
    .dstQueueFamilyIndex=target->initialized ? g->family : VK_QUEUE_FAMILY_IGNORED,
    .image=target->image.handle,.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1}};
  g->CmdPipelineBarrier(g->commands,host ? VK_PIPELINE_STAGE_HOST_BIT : VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,
                        0,1,&ready,0,NULL,1,&image);
  if (reuse_previous) {
    const struct Buffer *previous = &g->scanout_patches.pixels[g->scanout_patches.slot];
    g->CmdCopyBufferToImage(g->commands,previous->handle,target->image.handle,
                            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,g->scanout_patches.count,g->scanout_patches.copies);
    /* 新舊區域可能重疊。先完成舊像素寫入，再讓本次結果覆寫。 */
    VkMemoryBarrier ordered = {INFO(MEMORY_BARRIER),.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT,
                               .dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT};
    g->CmdPipelineBarrier(g->commands,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,
                          0,1,&ordered,0,NULL,0,NULL);
  }
  g->CmdCopyBufferToImage(g->commands,pixels->handle,target->image.handle,
                          VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,count,copies);
  image.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  image.dstAccessMask = 0;
  image.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
  image.newLayout = VK_IMAGE_LAYOUT_GENERAL;
  image.srcQueueFamilyIndex = g->family;
  image.dstQueueFamilyIndex = g->dma_queue;
  g->CmdPipelineBarrier(g->commands,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                        0,0,NULL,0,NULL,1,&image);
  CHECK(g->EndCommandBuffer(g->commands));
  CHECK(g->ResetFences(g->device,1,&g->fence));
  VkSubmitInfo submit = {INFO(SUBMIT_INFO),.commandBufferCount=1,.pCommandBuffers=&g->commands};
  CHECK(g->QueueSubmit(g->queue,1,&submit,g->fence));
  CHECK(g->WaitForFences(g->device,1,&g->fence,VK_TRUE,3000000000ULL));
  target->initialized = true;
  return true;
}

static void finish_scanout_dma(struct Gpu *g) {
  g->video_effect_dirty = false;
  if (g->video_dma && !g->video_scanout) {
    /* 影片直出後，前一個桌布的讀回緩衝區不會再參與合成。 */
    free_band(g);
    free_buffer(g,&g->tile_dst);
    free_buffer(g,&g->dst);
    g->video_scanout = true;
  }
}

/* WebView 更新區可能只是匯入圖像的一部分。確認每列的起點、長度和全部引用，
   再用來源列距作為 shader 的 core.z。檢查期間不修改呼叫端的區域與索引。 */
static unsigned imported_row_stride(const uint32_t *input, unsigned width, unsigned height,
                                    unsigned pixels, VkDeviceSize max_bytes, unsigned *start,
                                    unsigned *last_covered_row) {
  if (!graphics_extent(width, height)) return 0;
  unsigned base = input[0] - GFX_LAYER_TAG;
  if (base >= pixels || width > pixels - base) return 0;
  unsigned stride = height == 1 ? width : input[width] - (GFX_LAYER_TAG + base);
  uint64_t end = (uint64_t)base + (uint64_t)(height-1) * stride + width;
  if (stride < width || end > pixels || end > max_bytes / sizeof(*input) ||
      input[width*height-1] != GFX_LAYER_TAG + end - 1) return 0;
  *start = base;
  /* 上次有遮擋的列先查。這只改變順序，不能由舊畫格推斷本次可見範圍。 */
  unsigned hint = *last_covered_row < height ? *last_covered_row : 0;
  for (unsigned i=0; i<height; ++i) {
    unsigned y = i == 0 ? hint : i == hint ? 0 : i;
    const uint32_t *row = input + y*width;
    uint32_t first = GFX_LAYER_TAG + base + y*stride;
    uint32_t diff = 0;
    for (unsigned x=0; x<width; ++x) diff |= row[x] ^ (first+x);
    if (diff) {
      *last_covered_row = y;
      return 0;
    }
  }
  return stride;
}

struct ImportedTile {
  struct Region source;
  unsigned start;
};

static bool imported_tile(struct Gpu *g,const struct FrameSpec *f,const struct Region *tile,
                          const uint32_t *input,unsigned edges,struct ImportedTile *out) {
  if (!tile || !input || edges || f->orb.span || tile->y < f->bar_height ||
      (size_t)tile->w * tile->h < 4096 || (f->layer_rgba & ~(GFX_EXACT_SOURCE | GFX_LAYER_RGBA)) ||
      g->video_dma || g->video_effect_count) return false;
  out->source = *tile;
  out->source.w = imported_row_stride(input,tile->w,tile->h,f->layer_pixels,
                                      g->properties.limits.maxStorageBufferRange,&out->start,&g->last_covered_row);
  return out->source.w != 0;
}

static struct FrameSpec imported_frame(const struct Gpu *g, const struct FrameSpec *f) {
  struct FrameSpec direct = *f;
  direct.layer_pixels = 0;
  /* 無濾鏡時各色頻可獨立取樣，將 RGBA 的紅藍交換併入面板打包。 */
  if (g->dma_rgba) {
    direct.format.red = f->format.blue;
    direct.format.blue = f->format.red;
  }
  return direct;
}

/* 匯入後直讀也記入來源緩衝區的觀察期。連續 60 次不用即可釋放大配置，
   與小區塊上傳交替時則依期間峰值縮小。 */
static bool prepare_source(struct Gpu *g, size_t bytes, bool imported) {
  return buffer(g,&g->src,imported ? 0 : bytes,
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
}

static bool rgb_scanout(const struct FrameSpec *f) {
  /* RGBA 只指定圖層取樣的通道順序。用戶端已解析索引時，來源仍是桌面 RGB。 */
  return !f->orb.span && !f->layer_pixels && !(f->layer_rgba & ~(GFX_EXACT_SOURCE | GFX_LAYER_RGBA)) &&
         !f->rotation && f->sw == f->dw && f->sh == f->dh && f->format.red == 264 &&
         f->format.green == 136 && f->format.blue == 8 && !f->format.alpha;
}

/* 來源可能含取樣邊界。只有實際要顯示的狀態列需要檢查透明度，完全不透明
   時 uiRgb() 不會取下方畫面，其他列的高位元組在沒有圖層時一律不參與顏色。 */
static const uint32_t *rgb_region(const struct FrameSpec *f,struct Region area,
                                  const struct Region *tile,unsigned edges,const uint32_t *pixels) {
  if (edges || area.x < tile->x || area.y < tile->y || area.w > tile->w || area.h > tile->h ||
      area.x-tile->x > tile->w-area.w || area.y-tile->y > tile->h-area.h) return NULL;
  const uint32_t *start = pixels+(size_t)(area.y-tile->y)*tile->w+(area.x-tile->x);
  for (unsigned y=0; y<area.h && area.y+y<f->bar_height; ++y) {
    const uint32_t *row = start+(size_t)y*tile->w;
    for (unsigned x=0; x<area.w; ++x)
      if (row[x]<0xff000000u) return NULL;
  }
  return start;
}

static void upload_rgb(uint32_t *out,const uint32_t *src,unsigned stride,unsigned w,unsigned h) {
  if (stride == w) {
    size_t n = (size_t)w*h;
    for (size_t i=0; i<n; ++i) out[i] = src[i] & 0xffffffu;
  } else {
    for (unsigned y=0; y<h; ++y)
      for (unsigned x=0; x<w; ++x)
        out[(size_t)y*w+x] = src[(size_t)y*stride+x] & 0xffffffu;
  }
}

static bool compose(struct Gpu *g, const struct FrameSpec *f, const struct OrbRaster *raster,
                    const struct Region *tile, const uint32_t *input, uint32_t *out,
                    unsigned edges,bool dma,struct ScanoutImage *scanout) {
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
  size_t first_edge = source_pixels + (dma ? 0 : f->layer_pixels);
  size_t in = raster ? sizeof(uint32_t) : first_edge * 4 + edges * sizeof(struct GraphicsEdgePatch),
         bytes = (raster ? graphics_orb_samples(raster) : (size_t)f->w * f->h) * 4;
  unsigned pixel_bytes = raster ? sizeof(uint32_t) : graphics_output_pixel_bytes(f->layer_rgba);
  VkDeviceSize range_limit = g->properties.limits.maxStorageBufferRange;
  if (in > range_limit || bytes > range_limit)
    return false;
  expire_idle_targets(g);
  /* 只以實際面板格式建立兩倍縮放管線，避免 RGBA 局部更新被視為更換面板。 */
  const struct FrameSpec *panel = f;
  struct FrameSpec direct;
  struct ImportedTile view;
  unsigned source_word = 0;
  bool imported = dma && !raster && imported_tile(g,f,tile,input,edges,&view);
  if (imported) {
    direct = imported_frame(g,f);
    f = &direct;
    tile = &view.source;
    source_word = view.start;
  }
  if (!input && !raster && g->src.capacity < in) return false;
  struct Region area = {f->x,f->y,f->w,f->h};
  const uint32_t *raw = input && scanout && !dma && tile && !raster && rgb_scanout(f)
      ? rgb_region(f,area,tile,edges,input) : NULL;
  if (!prepare_source(g,raw ? bytes : in,imported)) return false;
  if (!imported && input) {
    /* 瀏覽器等原尺寸 RGB 區塊可由傳輸引擎直接寫入掃描圖像。 */
    if (raw) {
      upload_rgb(g->src.mapped,raw,tile->w,area.w,area.h);
      VkBufferImageCopy copy = scanout_copy(area,0);
      return sync_memory(g,&g->src,bytes,true) && begin(g,g->commands) &&
             copy_scanout(g,scanout,&g->src,&copy,1,false,true);
    }
    memcpy(g->src.mapped,input,in);
    if (!sync_memory(g,&g->src,in,true)) return false;
  }
  struct Buffer *dst = &g->device_dst;
  if (scanout) {
    if (!buffer(g,dst,bytes,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT)) return false;
  } else dst = compose_output(g,bytes,tile != NULL);
  if (!dst) return false;
  if (!begin(g, g->commands))
    return false;
  if (dma) record_video_effects(g);
  bool double_scale = prepare_double(g, panel, raster != NULL);
  const struct Buffer *render = scanout ? dst : compose_target(g,dst,raster ? 0 : bytes,double_scale);
  /* 著色器依畫格座標限制讀寫範圍。單區塊重用目前可用的容量，
     避免更新尺寸變動時重寫描述元。分段輸出在下方指定各自的範圍。 */
  VkDescriptorBufferInfo infos[3] = {
      compose_buffer_info(imported ? &g->dma_pixels : &g->src,range_limit), compose_buffer_info(render,range_limit),
      compose_buffer_info(dma ? &g->dma_pixels : &g->src,range_limit)};
  unsigned rows = double_scale && !scanout ? readback_rows(g,f,dst) : 0;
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
    record_compose(g, g->commands, &upper, NULL, tile, true, source_word, 0,dma);
    record_edges(g, g->commands, (unsigned)first_edge, edges, true, 0);
    infos[1] = (VkDescriptorBufferInfo){render->handle, split, bytes - split};
    bind_compose_buffers(g, g->band.commands, &g->band.set, infos);
    record_compose(g, g->band.commands, &lower, NULL, tile, true, source_word, 0,dma);
    record_edges(g, g->band.commands, (unsigned)first_edge, edges, true, 0);
    /* 兩塊先依序提交；主機讀取上方的同時，裝置可繼續合成下方。 */
    if (!submit_compose(g, g->commands, g->fence, render, dst, 0, split) ||
        !submit_compose(g, g->band.commands, g->band.fence, render, dst, split, bytes - split) ||
        !readback(g, g->fence, dst, out, 0, split, pixel_bytes) ||
        !readback(g, g->band.fence, dst, out, split, bytes-split, pixel_bytes)) return false;
  } else {
    bind_compose_buffers(g, g->commands, &g->compose_set, infos);
    record_compose(g, g->commands, f, raster, tile, double_scale, source_word, 0,dma);
    record_edges(g, g->commands, (unsigned)first_edge, edges, double_scale, 0);
    if (scanout) {
      VkBufferImageCopy copy = scanout_copy((struct Region){f->x,f->y,f->w,f->h},0);
      bool presented = copy_scanout(g,scanout,render,&copy,1,false,false);
      if (presented && dma) finish_scanout_dma(g);
      return presented;
    }
    if (!submit_compose(g, g->commands, g->fence, render, dst, 0, bytes) ||
        !readback(g, g->fence, dst, out, 0, bytes, pixel_bytes))
      return false;
  }
  if (dma) g->video_effect_dirty = false;
  return true;
}
bool gpu_compose(struct Gpu *g,const struct FrameSpec *f,const uint32_t *input,uint32_t *out) {
  return compose(g,f,NULL,NULL,input,out,0,false,NULL);
}
bool gpu_compose_tile(struct Gpu *g,const struct FrameSpec *f,const struct Region *tile,
                      const uint32_t *input,uint32_t *out) {
  return compose(g,f,NULL,tile,input,out,0,false,NULL);
}
bool gpu_compose_edges(struct Gpu *g, const struct FrameSpec *f, const struct Region *tile,
                       const uint32_t *input, uint32_t *out, unsigned edges) {
  return compose(g,f,NULL,tile,input,out,edges,false,NULL);
}
uint32_t gpu_compose_dma(struct Gpu *g,const struct FrameSpec *f,const struct Region *tile,
                         const uint32_t *input,uint32_t *out,unsigned edges) {
  if (!f->layer_pixels || f->layer_pixels != g->dma_count) return GFX_DMA_UNSUPPORTED;
  struct FrameSpec frame = *f;
  if (g->dma_rgba) frame.layer_rgba |= GFX_LAYER_RGBA;
  else frame.layer_rgba &= ~GFX_LAYER_RGBA;
  return compose(g,&frame,NULL,tile,input,out,edges,true,NULL) ? GFX_OK : GFX_ERROR;
}

uint32_t gpu_scanout_tile(struct Gpu *g,unsigned slot,const struct FrameSpec *f,const struct Region *tile,
                          const uint32_t *input,unsigned edges,bool dma) {
  if (slot >= GFX_SCANOUT_SLOTS || g->scanout[slot].width != f->dw || g->scanout[slot].height != f->dh ||
      (dma && (!f->layer_pixels || g->dma_count != f->layer_pixels))) return GFX_DMA_UNSUPPORTED;
  struct FrameSpec frame = *f;
  if (dma) frame.layer_rgba = (frame.layer_rgba & ~GFX_LAYER_RGBA) | (g->dma_rgba ? GFX_LAYER_RGBA : 0);
  g->scanout_patches.count = 0;
  return compose(g,&frame,NULL,tile,input,NULL,edges,dma,&g->scanout[slot]) ? GFX_OK : GFX_ERROR;
}
static bool record_batch(struct Gpu *g,const struct FrameSpec *base,const struct Region *areas,unsigned count,
                         const struct BatchLayout *layout,const uint8_t *input,const struct Buffer *render,bool dma,
                         const struct ImportedTile *views) {
  VkDeviceSize range_limit = g->properties.limits.maxStorageBufferRange;
  if (!views) {
    memcpy(g->src.mapped, input, layout->input_bytes);
    if (!sync_memory(g, &g->src, layout->input_bytes, true)) return false;
  }
  if (!begin(g, g->commands)) return false;
  if (dma) record_video_effects(g);
  bool double_scale = prepare_double(g, base, false);
  bind_compose_pipeline(g, g->commands, double_scale);
  const VkDescriptorBufferInfo infos[3] = {
      compose_buffer_info(views ? &g->dma_pixels : &g->src,range_limit), compose_buffer_info(render,range_limit),
      compose_buffer_info(dma ? &g->dma_pixels : &g->src,range_limit)};
  bind_compose_buffers(g, g->commands, &g->compose_set, infos);
  unsigned edge_tiles = 0;
  for (unsigned i = 0; i < count; ++i)
    if (layout->tiles[i].edges) edge_tiles |= 1u << i;
  bool group_edges = (edge_tiles & (edge_tiles - 1u)) != 0;
  for (unsigned i = 0; i < count; ++i) {
    struct Region area = areas[i];
    const struct BatchTile *tile = &layout->tiles[i];
    struct FrameSpec frame = views ? imported_frame(g,base) : *base;
    frame.x = area.x; frame.y = area.y; frame.w = area.w; frame.h = area.h;
    unsigned source_word = (unsigned)(tile->input_offset / sizeof(uint32_t));
    unsigned output_word = (unsigned)(tile->gpu_output_offset / sizeof(uint32_t));
    /* 來源可重疊或重用。各區塊只寫入版面配置所分配的獨立輸出範圍。 */
    const struct Region *source = views ? &views[i].source : &tile->source;
    if (views) source_word = views[i].start;
    record_compose(g, g->commands, &frame, NULL, source, double_scale, source_word, output_word,dma);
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
  return true;
}

static bool prepare_batch_source(struct Gpu *g,const struct BatchLayout *layout,size_t upload_bytes) {
  expire_idle_targets(g);
  VkDeviceSize range_limit = g->properties.limits.maxStorageBufferRange;
  return layout->input_bytes <= range_limit && layout->gpu_output_bytes <= range_limit &&
    prepare_source(g,upload_bytes,upload_bytes == 0);
}

uint32_t gpu_compose_batch(struct Gpu *g,const struct FrameSpec *base,const struct Region *areas,
                           unsigned count,const struct BatchLayout *layout,const uint8_t *input,uint8_t *output) {
  if (!prepare_batch_source(g,layout,layout->input_bytes)) return GFX_RETRY_TILES;
  struct Buffer *dst = compose_output(g,layout->gpu_output_bytes,true);
  if (!dst) return GFX_RETRY_TILES;
  /* 較大的批次也先合成到裝置端，避免讓每個工作項目分別寫入主機記憶體。 */
  const struct Buffer *render = compose_target(g,dst,layout->gpu_output_bytes,false);
  if (!record_batch(g,base,areas,count,layout,input,render,false,NULL) ||
      !submit_compose(g, g->commands, g->fence, render, dst, 0, layout->gpu_output_bytes) ||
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

/* 輸入含區塊表、取樣邊界和對齊填充，輸出只保留各區的有效像素。 */
static bool upload_scanout_batch(struct Gpu *g,struct Buffer *dst,const struct BatchLayout *layout,
                                 const struct Region *areas,const uint32_t *const *rows,unsigned count) {
  for (unsigned i=0; i<count; ++i) {
    const struct BatchTile *t = &layout->tiles[i];
    uint32_t *out = (uint32_t *)((uint8_t *)dst->mapped+t->gpu_output_offset);
    upload_rgb(out,rows[i],t->source.w,areas[i].w,areas[i].h);
  }
  return sync_memory(g,dst,layout->gpu_output_bytes,true) && begin(g,g->commands);
}

static uint32_t scanout_batch(struct Gpu *g,unsigned slot,const struct FrameSpec *base,const struct Region *areas,
                              unsigned count,const struct BatchLayout *layout,const uint8_t *input,bool dma,
                              bool retain,bool reuse_previous) {
  if (slot >= GFX_SCANOUT_SLOTS || g->scanout[slot].width != base->dw || g->scanout[slot].height != base->dh ||
      (dma && (!base->layer_pixels || g->dma_count != base->layer_pixels))) return GFX_DMA_UNSUPPORTED;
  if (retain && (layout->gpu_output_bytes > GFX_SCANOUT_PATCH_BYTES ||
      (reuse_previous && (!g->scanout_patches.count || g->scanout_patches.slot == slot || !g->scanout[slot].initialized))))
    return GFX_RETRY_TILES;
  struct Buffer *render = retain ? &g->scanout_patches.pixels[slot] : &g->device_dst;
  /* 同一批共用一組描述元。任何區塊含遮擋、狀態列或輪廓時整批回退。 */
  struct ImportedTile views[GFX_DAMAGE_MAX_REGIONS];
  bool imported = dma && input && count && count <= GFX_DAMAGE_MAX_REGIONS;
  for (unsigned i=0; imported && i<count; ++i) {
    const struct BatchTile *t = &layout->tiles[i];
    imported = imported_tile(g,base,&t->source,(const uint32_t *)(input+t->input_offset),t->edges,&views[i]);
  }
  bool raw = !dma && input && count && count <= GFX_DAMAGE_MAX_REGIONS &&
             layout->input_bytes >= layout->gpu_output_bytes && rgb_scanout(base);
  const uint32_t *rows[GFX_DAMAGE_MAX_REGIONS];
  for (unsigned i=0; raw && i<count; ++i) {
    const struct BatchTile *t = &layout->tiles[i];
    rows[i] = rgb_region(base,areas[i],&t->source,t->edges,(const uint32_t *)(input+t->input_offset));
    raw = rows[i] != NULL;
  }
  const VkBufferUsageFlags usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
  if (retain) {
    if (layout->gpu_output_bytes > g->properties.limits.maxStorageBufferRange ||
        !buffer(g,render,layout->gpu_output_bytes,usage)) return GFX_RETRY_TILES;
    raw = raw && render->mapped;
  }
  size_t upload_bytes = raw ? (retain ? 0 : layout->gpu_output_bytes) : (imported ? 0 : layout->input_bytes);
  if (!prepare_batch_source(g,layout,upload_bytes)) return GFX_RETRY_TILES;
  if (raw) {
    if (!retain) render = &g->src;
    if (!upload_scanout_batch(g,render,layout,areas,rows,count)) return GFX_ERROR;
  } else {
    if (!retain && !buffer(g,render,layout->gpu_output_bytes,usage)) return GFX_RETRY_TILES;
    struct FrameSpec frame = *base;
    if (dma) frame.layer_rgba = (frame.layer_rgba & ~GFX_LAYER_RGBA) | (g->dma_rgba ? GFX_LAYER_RGBA : 0);
    if (!record_batch(g,&frame,areas,count,layout,input,render,dma,imported ? views : NULL)) return GFX_ERROR;
  }
  VkBufferImageCopy copies[GFX_DAMAGE_MAX_REGIONS];
  for (unsigned i = 0; i < count; ++i) copies[i] = scanout_copy(areas[i],layout->tiles[i].gpu_output_offset);
  if (!copy_scanout(g,&g->scanout[slot],render,copies,count,reuse_previous,raw)) return GFX_ERROR;
  g->scanout_patches.count = retain ? count : 0;
  if (retain) {
    g->scanout_patches.slot = slot;
    memcpy(g->scanout_patches.copies,copies,count*sizeof copies[0]);
  }
  if (dma) finish_scanout_dma(g);
  return GFX_OK;
}

uint32_t gpu_scanout_batch(struct Gpu *g,unsigned slot,const struct FrameSpec *base,const struct Region *areas,
                           unsigned count,const struct BatchLayout *layout,const uint8_t *input,bool dma) {
  return scanout_batch(g,slot,base,areas,count,layout,input,dma,false,false);
}

uint32_t gpu_scanout_patches(struct Gpu *g,unsigned slot,const struct FrameSpec *base,const struct Region *areas,
                             unsigned count,const struct BatchLayout *layout,const uint8_t *input,bool dma,bool reuse_previous) {
  return scanout_batch(g,slot,base,areas,count,layout,input,dma,true,reuse_previous);
}
bool gpu_orb_raster(struct Gpu *g,const struct FrameSpec *f,uint32_t *out) {
  struct OrbRaster raster;
  return graphics_orb_layout(f,&raster) && compose(g,f,&raster,NULL,NULL,out,0,false,NULL);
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
  free_scanout_patches(g);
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
  return gpu_open_for_pci(allow_cpu, NULL);
}
struct Gpu *gpu_open_for_pci(bool allow_cpu, const char *pci) {
  struct Gpu *g = calloc(1, sizeof *g);
  if (!g)
    return NULL;
  if (!device_open(g, allow_cpu, pci)) {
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
    gpu_release_dma(g);
    gpu_scanout_release(g);
#define DESTROY(field, fn)                                                     \
  if (g->field)                                                                \
  g->fn(g->device, g->field, NULL)
    DESTROY(scene_pipeline, DestroyPipeline);
    DESTROY(pending_double.handle, DestroyPipeline);
    for (unsigned i=0; i<DOUBLE_SLOTS; ++i) {
      DESTROY(double_cache[i].handle, DestroyPipeline);
    }
    DESTROY(compute_pipeline, DestroyPipeline);
    DESTROY(video_pipeline, DestroyPipeline);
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
