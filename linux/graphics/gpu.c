#include "gpu.h"
#include "orb-raster.h"
#include "composite_comp.h"
#include "driver.h"
#include "scene_frag.h"
#include "scene_vert.h"
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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
                              F(CmdPipelineBarrier) F(CreateImage) F(              \
                                  DestroyImage) F(GetImageMemoryRequirements)      \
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
  struct Buffer src, dst;
  VkDescriptorSetLayout descriptors;
  VkDescriptorPool descriptor_pool;
  VkDescriptorSet descriptor_set;
  VkPipelineLayout compute_layout, scene_layout;
  VkPipeline compute_pipeline, scene_pipeline;
  VkRenderPass render_pass;
  VkFormat depth_format;
  struct Image color, depth;
  VkFramebuffer framebuffer;
  uint32_t target_width, target_height;
};
#define CHECK(call)                                                            \
  do {                                                                         \
    VkResult checked_result = (call);                                          \
    if (checked_result != VK_SUCCESS) {                                        \
      fprintf(stderr, "Vulkan %s (%d)\n", #call, checked_result);              \
      return false;                                                            \
    }                                                                          \
  } while (0)
#define INFO(tag) .sType = VK_STRUCTURE_TYPE_##tag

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
  int best = -1;
  for (unsigned i = 0; i < count; i++) {
    VkPhysicalDeviceProperties p;
    GetPhysicalDeviceProperties(devices[i], &p);
    int score = p.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU     ? 3
                : p.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? 2
                : p.deviceType == VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU    ? 1
                : allow_cpu                                              ? 0
                                                                         : -1;
    if (score <= best)
      continue;
    uint32_t n = 0;
    GetPhysicalDeviceQueueFamilyProperties(devices[i], &n, NULL);
    if (!n || n > 128)
      continue;
    VkQueueFamilyProperties families[128];
    GetPhysicalDeviceQueueFamilyProperties(devices[i], &n, families);
    for (unsigned j = 0; j < n; j++) {
      const unsigned required = VK_QUEUE_COMPUTE_BIT | VK_QUEUE_GRAPHICS_BIT;
      if (families[j].queueCount &&
          (families[j].queueFlags & required) == required) {
        best = score;
        g->physical = devices[i];
        g->family = j;
        g->properties = p;
        break;
      }
    }
  }
  if (!g->physical)
    return false;
  GetPhysicalDeviceMemoryProperties(g->physical, &g->memory);
  VkFormat formats[] = {VK_FORMAT_D16_UNORM, VK_FORMAT_D32_SFLOAT};
  for (unsigned i = 0; i < 2; i++) {
    VkFormatProperties p;
    GetPhysicalDeviceFormatProperties(g->physical, formats[i], &p);
    if (p.optimalTilingFeatures &
        VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) {
      g->depth_format = formats[i];
      break;
    }
  }
  if (!g->depth_format)
    return false;
  float priority = 1;
  VkDeviceQueueCreateInfo qi = {INFO(DEVICE_QUEUE_CREATE_INFO),
                                .queueFamilyIndex = g->family, .queueCount = 1,
                                .pQueuePriorities = &priority};
  VkDeviceCreateInfo di = {INFO(DEVICE_CREATE_INFO), .queueCreateInfoCount = 1,
                           .pQueueCreateInfos = &qi};
  CHECK(CreateDevice(g->physical, &di, NULL, &g->device));
#define RESOLVE(n)                                                             \
  g->n = (PFN_vk##n)GetDeviceProcAddr(g->device, "vk" #n);                     \
  if (!g->n)                                                                   \
    return false;
  DEVICE_FUNCTIONS(RESOLVE)
#undef RESOLVE
  g->GetDeviceQueue(g->device, g->family, 0, &g->queue);
  VkCommandPoolCreateInfo pi = {
      INFO(COMMAND_POOL_CREATE_INFO),
      .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
      .queueFamilyIndex = g->family};
  CHECK(g->CreateCommandPool(g->device, &pi, NULL, &g->pool));
  VkCommandBufferAllocateInfo ai = {
      INFO(COMMAND_BUFFER_ALLOCATE_INFO), .commandPool = g->pool,
      .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
  CHECK(g->AllocateCommandBuffers(g->device, &ai, &g->commands));
  VkFenceCreateInfo fi = {INFO(FENCE_CREATE_INFO)};
  CHECK(g->CreateFence(g->device, &fi, NULL, &g->fence));
  return true;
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
  if (b->handle)
    g->DestroyBuffer(g->device, b->handle, NULL);
  if (b->memory)
    g->FreeMemory(g->device, b->memory, NULL);
  memset(b, 0, sizeof *b);
}
static bool create_buffer(struct Gpu *g, struct Buffer *b, size_t bytes,
                          VkBufferUsageFlags usage, VkMemoryPropertyFlags prefer) {
  VkBufferCreateInfo ci = {INFO(BUFFER_CREATE_INFO), .size = bytes,
                           .usage = usage,
                           .sharingMode = VK_SHARING_MODE_EXCLUSIVE};
  CHECK(g->CreateBuffer(g->device, &ci, NULL, &b->handle));
  VkMemoryRequirements req;
  g->GetBufferMemoryRequirements(g->device, b->handle, &req);
  if (!allocate(g, req, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT, prefer, &b->memory, &b->coherent))
    return false;
  CHECK(g->BindBufferMemory(g->device, b->handle, b->memory, 0));
  CHECK(g->MapMemory(g->device, b->memory, 0, VK_WHOLE_SIZE, 0, &b->mapped));
  b->capacity = bytes;
  return true;
}
enum { STAGING_RESERVE = 1024 * 1024 };
static bool buffer(struct Gpu *g, struct Buffer *b, size_t bytes,
                   VkBufferUsageFlags usage) {
  /* 合成結果每幀都由 CPU 讀回，優先使用主機端可快取的記憶體。 */
  VkMemoryPropertyFlags prefer = b == &g->dst ? VK_MEMORY_PROPERTY_HOST_CACHED_BIT
                                              : VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
  if (bytes > b->capacity) {
    free_buffer(g, b);
    return create_buffer(g, b, bytes, usage, prefer);
  }
  if (b->capacity - bytes < STAGING_RESERVE || bytes > b->capacity / 4) {
    b->small_requests = 0;
    return true;
  }
  /* 連續小範圍更新才縮小，短暫開關選單仍沿用原緩衝。 */
  if (++b->small_requests >= 60) {
    b->small_requests = 0;
    struct Buffer next = {0};
    if (create_buffer(g, &next, bytes, usage, prefer)) {
      free_buffer(g, b);
      *b = next;
    } else {
      free_buffer(g, &next);
    }
  }
  return true;
}
static bool sync_memory(struct Gpu *g, struct Buffer *b, bool upload) {
  if (b->coherent)
    return true;
  VkMappedMemoryRange range = {INFO(MAPPED_MEMORY_RANGE), .memory = b->memory,
                               .size = VK_WHOLE_SIZE};
  CHECK(upload ? g->FlushMappedMemoryRanges(g->device, 1, &range)
               : g->InvalidateMappedMemoryRanges(g->device, 1, &range));
  return true;
}
static bool begin(struct Gpu *g) {
  CHECK(g->ResetCommandBuffer(g->commands, 0));
  VkCommandBufferBeginInfo bi = {
      INFO(COMMAND_BUFFER_BEGIN_INFO),
      .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
  CHECK(g->BeginCommandBuffer(g->commands, &bi));
  return true;
}
static bool finish(struct Gpu *g, VkPipelineStageFlags stage,
                   VkAccessFlags writes, uint32_t *out, size_t length) {
  VkMemoryBarrier mb = {INFO(MEMORY_BARRIER), .srcAccessMask = writes,
                        .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
  g->CmdPipelineBarrier(g->commands, stage, VK_PIPELINE_STAGE_HOST_BIT, 0, 1,
                        &mb, 0, NULL, 0, NULL);
  CHECK(g->EndCommandBuffer(g->commands));
  CHECK(g->ResetFences(g->device, 1, &g->fence));
  VkSubmitInfo si = {INFO(SUBMIT_INFO), .commandBufferCount = 1,
                     .pCommandBuffers = &g->commands};
  CHECK(g->QueueSubmit(g->queue, 1, &si, g->fence));
  CHECK(g->WaitForFences(g->device, 1, &g->fence, VK_TRUE, 3000000000ULL));
  if (!sync_memory(g, &g->dst, false))
    return false;
  memcpy(out, g->dst.mapped, length);
  return true;
}
static bool shader(struct Gpu *g, const uint32_t *code, size_t size,
                   VkShaderModule *out) {
  VkShaderModuleCreateInfo ci = {INFO(SHADER_MODULE_CREATE_INFO),
                                 .codeSize = size, .pCode = code};
  CHECK(g->CreateShaderModule(g->device, &ci, NULL, out));
  return true;
}
static bool compute_setup(struct Gpu *g) {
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
  VkDescriptorPoolSize size = {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2};
  VkDescriptorPoolCreateInfo pi = {INFO(DESCRIPTOR_POOL_CREATE_INFO),
                                   .maxSets = 1, .poolSizeCount = 1,
                                   .pPoolSizes = &size};
  CHECK(g->CreateDescriptorPool(g->device, &pi, NULL, &g->descriptor_pool));
  VkDescriptorSetAllocateInfo ai = {
      INFO(DESCRIPTOR_SET_ALLOCATE_INFO), .descriptorPool = g->descriptor_pool,
      .descriptorSetCount = 1, .pSetLayouts = &g->descriptors};
  CHECK(g->AllocateDescriptorSets(g->device, &ai, &g->descriptor_set));
  VkPushConstantRange constants = {VK_SHADER_STAGE_COMPUTE_BIT, 0,
                                   sizeof(struct FrameSpec)+sizeof(struct OrbRaster)};
  VkPipelineLayoutCreateInfo li = {
      INFO(PIPELINE_LAYOUT_CREATE_INFO), .setLayoutCount = 1,
      .pSetLayouts = &g->descriptors, .pushConstantRangeCount = 1,
      .pPushConstantRanges = &constants};
  CHECK(g->CreatePipelineLayout(g->device, &li, NULL, &g->compute_layout));
  VkShaderModule module;
  if (!shader(g, composite_comp, sizeof composite_comp, &module))
    return false;
  VkComputePipelineCreateInfo ci = {
      INFO(COMPUTE_PIPELINE_CREATE_INFO), .layout = g->compute_layout,
      .stage = {INFO(PIPELINE_SHADER_STAGE_CREATE_INFO),
                .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = module,
                .pName = "main"}};
  VkResult vr = g->CreateComputePipelines(g->device, VK_NULL_HANDLE, 1, &ci,
                                          NULL, &g->compute_pipeline);
  g->DestroyShaderModule(g->device, module, NULL);
  CHECK(vr);
  return true;
}
static bool compose(struct Gpu *g, const struct FrameSpec *f, const struct OrbRaster *raster,
                    const struct Region *tile, const uint32_t *input, uint32_t *out) {
  if (!graphics_extent(f->sw, f->sh) || !graphics_extent(f->dw, f->dh))
    return false;
  if (!graphics_region(f) || f->layer_pixels > f->sw * f->sh || f->bar_height >= f->sh)
    return false;
  /* 光球專用的 shader 分支只讀 push constants 與霧帶取樣結果。 */
  size_t source_pixels = tile ? (size_t)tile->w * tile->h : (size_t)f->sw * f->sh;
  size_t in = raster ? sizeof(uint32_t) : (source_pixels + f->layer_pixels) * 4,
         bytes = (raster ? graphics_orb_samples(raster) : (size_t)f->w * f->h) * 4;
  if (!input && !raster && g->src.capacity < in)
    return false;
  if (!buffer(g, &g->src, in,
              VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                  VK_BUFFER_USAGE_VERTEX_BUFFER_BIT) ||
      !buffer(g, &g->dst, bytes,
              VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                  VK_BUFFER_USAGE_TRANSFER_DST_BIT))
    return false;
  if (input) {
    memcpy(g->src.mapped, input, in);
    if (!sync_memory(g, &g->src, true)) return false;
  }
  if (!begin(g))
    return false;
  VkDescriptorBufferInfo infos[2] = {{g->src.handle, 0, in},
                                     {g->dst.handle, 0, bytes}};
  VkWriteDescriptorSet writes[2];
  for (unsigned i = 0; i < 2; i++)
    writes[i] = (VkWriteDescriptorSet){INFO(WRITE_DESCRIPTOR_SET),
                                       .dstSet = g->descriptor_set,
                                       .dstBinding = i,
                                       .descriptorCount = 1,
                                       .descriptorType =
                                           VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                                       .pBufferInfo = &infos[i]};
  g->UpdateDescriptorSets(g->device, 2, writes, 0, NULL);
  g->CmdBindPipeline(g->commands, VK_PIPELINE_BIND_POINT_COMPUTE,
                     g->compute_pipeline);
  g->CmdBindDescriptorSets(g->commands, VK_PIPELINE_BIND_POINT_COMPUTE,
                           g->compute_layout, 0, 1, &g->descriptor_set, 0,
                           NULL);
  g->CmdPushConstants(g->commands, g->compute_layout,
                      VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof *f, f);
  struct OrbRaster pass = {0};
  if(raster)pass.grid=raster->grid;
  if(tile)pass.core=*tile;
  g->CmdPushConstants(g->commands,g->compute_layout,VK_SHADER_STAGE_COMPUTE_BIT,
                      sizeof *f,sizeof pass,&pass);
  unsigned width=raster?pass.grid.w:f->w, height=raster?pass.grid.h:f->h;
  g->CmdDispatch(g->commands,(width+7)/8,(height+7)/8,1);
  if(raster && raster->core.w && raster->core.h){
    VkMemoryBarrier ready={INFO(MEMORY_BARRIER),.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT,
                           .dstAccessMask=VK_ACCESS_SHADER_READ_BIT};
    g->CmdPipelineBarrier(g->commands,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                          VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,0,1,&ready,0,NULL,0,NULL);
    g->CmdPushConstants(g->commands,g->compute_layout,VK_SHADER_STAGE_COMPUTE_BIT,
                        sizeof *f,sizeof *raster,raster);
    g->CmdDispatch(g->commands,(raster->core.w+7)/8,(raster->core.h+7)/8,1);
  }
  return finish(g, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                VK_ACCESS_SHADER_WRITE_BIT, out, bytes);
}
bool gpu_compose(struct Gpu *g,const struct FrameSpec *f,const uint32_t *input,uint32_t *out) {
  return compose(g,f,NULL,NULL,input,out);
}
bool gpu_compose_tile(struct Gpu *g,const struct FrameSpec *f,const struct Region *tile,
                      const uint32_t *input,uint32_t *out) {
  return compose(g,f,NULL,tile,input,out);
}
bool gpu_orb_raster(struct Gpu *g,const struct FrameSpec *f,uint32_t *out) {
  struct OrbRaster raster;
  return graphics_orb_layout(f,&raster) && compose(g,f,&raster,NULL,NULL,out);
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
}
void gpu_idle(struct Gpu *g) {
  /* 前一幀已完成 fence 回讀。視窗和面板都持有自己的結果。 */
  if (g->src.capacity > STAGING_RESERVE)
    free_buffer(g, &g->src);
  if (g->dst.capacity > STAGING_RESERVE)
    free_buffer(g, &g->dst);
  targets_free(g);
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
  if (!sync_memory(g, &g->src, true) || !begin(g))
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
  return finish(g, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                out, bytes);
}
struct Gpu *gpu_open(bool allow_cpu) {
  struct Gpu *g = calloc(1, sizeof *g);
  if (!g)
    return NULL;
  if (!device_open(g, allow_cpu) || !compute_setup(g)) {
    gpu_close(g);
    return NULL;
  }
  return g;
}
const char *gpu_name(struct Gpu *g) { return g->properties.deviceName; }
void gpu_close(struct Gpu *g) {
  if (!g)
    return;
  if (g->device && g->DestroyDevice) {
    if (g->DeviceWaitIdle)
      g->DeviceWaitIdle(g->device);
    targets_free(g);
    free_buffer(g, &g->src);
    free_buffer(g, &g->dst);
#define DESTROY(field, fn)                                                     \
  if (g->field)                                                                \
  g->fn(g->device, g->field, NULL)
    DESTROY(scene_pipeline, DestroyPipeline);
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
  if (g->instance && g->destroy_instance)
    g->destroy_instance(g->instance, NULL);
  if (g->driver.library)
    dlclose(g->driver.library);
  free(g);
}
