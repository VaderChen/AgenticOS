/* 在 Linux Vulkan 工作階段繪製四色影像，再經 fbdev 顯示共享緩衝區。 */
#include "agenticos-fb-present.h"
#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <vulkan/vulkan.h>

static void check(int condition, const char *operation) {
    if (!condition) {
        fprintf(stderr, "VULKAN_PRESENT_FAIL %s errno=%d\n", operation, errno);
        exit(1);
    }
}

#define VK(call) do { \
    VkResult status = (call); \
    if (status != VK_SUCCESS) { fprintf(stderr, "%s 回傳 %d\n", #call, status); exit(2); } \
} while (0)

static VkDeviceMemory allocate(VkDevice device, VkPhysicalDevice gpu, VkMemoryRequirements requirements,
                               VkMemoryPropertyFlags flags) {
    VkPhysicalDeviceMemoryProperties properties;
    vkGetPhysicalDeviceMemoryProperties(gpu, &properties);
    uint32_t type = 0;
    for (; type < properties.memoryTypeCount; type++) {
        if ((requirements.memoryTypeBits & (1u << type)) &&
            (properties.memoryTypes[type].propertyFlags & flags) == flags) break;
    }
    check(type != properties.memoryTypeCount, "找不到 Vulkan 記憶體類型");
    VkMemoryAllocateInfo info = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = requirements.size, .memoryTypeIndex = type};
    VkDeviceMemory memory;
    VK(vkAllocateMemory(device, &info, NULL, &memory));
    return memory;
}

static void snapshot(int frame, struct agenticos_fb_present *present) {
    for (unsigned retry = 0; retry < 20; retry++) {
        if (!ioctl(frame, AGENTICOS_FBIO_PRESENT, present)) return;
        check(errno == EAGAIN, "顯示 Vulkan 緩衝區");
        nanosleep(&(struct timespec){.tv_nsec = 2000000}, NULL);
    }
    check(0, "等待顯示緩衝區");
}

int main(int argc, char **argv) {
    int paced = argc == 2 && !strcmp(argv[1], "--paced");
    check(argc == 1 || paced, "用法：vulkan-present-smoke [--paced]");
    int frame = open("/dev/fb0", O_RDWR);
    struct fb_var_screeninfo screen;
    check(frame >= 0 && !ioctl(frame, FBIOGET_VSCREENINFO, &screen), "查詢 fbdev");
    const uint32_t width = screen.xres, height = screen.yres;
    check(width >= 4 && height >= 4 && screen.bits_per_pixel == 32, "檢查畫面格式");
    const uint32_t stride = ((width + 31) / 32 * 32 + 16) * 4;
    const size_t offset = 32768 + 256;

    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_1};
    VkInstanceCreateInfo instance_info = {.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app};
    VkInstance instance;
    VK(vkCreateInstance(&instance_info, NULL, &instance));
    VkPhysicalDevice gpu;
    uint32_t count = 1;
    VK(vkEnumeratePhysicalDevices(instance, &count, &gpu));
    check(count == 1, "列舉 Vulkan GPU");
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(gpu, &props);
    check(strstr(props.deviceName, "Venus") && strstr(props.deviceName, "Apple"), "核對 Apple Metal GPU");
    vkGetPhysicalDeviceQueueFamilyProperties(gpu, &count, NULL);
    VkQueueFamilyProperties *families = calloc(count, sizeof(*families));
    check(families != NULL, "配置佇列資料");
    vkGetPhysicalDeviceQueueFamilyProperties(gpu, &count, families);
    uint32_t family = 0;
    while (family < count && !(families[family].queueFlags & VK_QUEUE_GRAPHICS_BIT)) family++;
    free(families);
    check(family != count, "選擇 Vulkan 繪圖佇列");
    const float priority = 1;
    const VkDeviceQueueCreateInfo queue_info = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueFamilyIndex = family, .queueCount = 1, .pQueuePriorities = &priority};
    const VkDeviceCreateInfo device_info = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
        .queueCreateInfoCount = 1, .pQueueCreateInfos = &queue_info};
    VkDevice device;
    VK(vkCreateDevice(gpu, &device_info, NULL, &device));
    VkQueue queue;
    vkGetDeviceQueue(device, family, 0, &queue);

    const VkImageCreateInfo image_info = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_B8G8R8A8_UNORM, .extent = {width, height, 1}, .mipLevels = 1, .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT};
    VkImage image;
    VK(vkCreateImage(device, &image_info, NULL, &image));
    VkMemoryRequirements requirements;
    vkGetImageMemoryRequirements(device, image, &requirements);
    VkDeviceMemory image_memory = allocate(device, gpu, requirements, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    VK(vkBindImageMemory(device, image, image_memory, 0));
    const VkImageViewCreateInfo view_info = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_B8G8R8A8_UNORM,
        .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VkImageView view;
    VK(vkCreateImageView(device, &view_info, NULL, &view));

    const VkBufferCreateInfo buffer_info = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = offset + (uint64_t)stride * height, .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    VkBuffer output;
    VK(vkCreateBuffer(device, &buffer_info, NULL, &output));
    vkGetBufferMemoryRequirements(device, output, &requirements);
    VkDeviceMemory output_memory = allocate(device, gpu, requirements,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    VK(vkBindBufferMemory(device, output, output_memory, 0));
    void *mapping;
    VK(vkMapMemory(device, output_memory, 0, VK_WHOLE_SIZE, 0, &mapping));
    uint8_t *pixels = (uint8_t *)mapping + offset;
    struct agenticos_fb_present present = {.pixels = (uintptr_t)pixels, .width = width, .height = height,
        .stride = stride};
    struct agenticos_fb_present invalid = present;
    invalid.pixels = (uintptr_t)&invalid;
    check(ioctl(frame, AGENTICOS_FBIO_PRESENT, &invalid) == -1 && errno == EFAULT, "拒絕一般客體記憶體");
    invalid = present;
    invalid.stride = width * 4 - 4;
    check(ioctl(frame, AGENTICOS_FBIO_PRESENT, &invalid) == -1 && errno == EINVAL, "拒絕不足的列距");

    const VkAttachmentDescription attachment = {.format = VK_FORMAT_B8G8R8A8_UNORM,
        .samples = VK_SAMPLE_COUNT_1_BIT, .loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
        .storeOp = VK_ATTACHMENT_STORE_OP_STORE, .finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL};
    const VkAttachmentReference target = {.attachment = 0, .layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    const VkSubpassDescription render = {.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
        .colorAttachmentCount = 1, .pColorAttachments = &target};
    const VkSubpassDependency dependency = {.srcSubpass = 0, .dstSubpass = VK_SUBPASS_EXTERNAL,
        .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, .dstStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT,
        .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT};
    const VkRenderPassCreateInfo pass_info = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
        .attachmentCount = 1, .pAttachments = &attachment, .subpassCount = 1, .pSubpasses = &render,
        .dependencyCount = 1, .pDependencies = &dependency};
    VkRenderPass pass;
    VK(vkCreateRenderPass(device, &pass_info, NULL, &pass));
    const VkFramebufferCreateInfo target_info = {.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
        .renderPass = pass, .attachmentCount = 1, .pAttachments = &view, .width = width, .height = height, .layers = 1};
    VkFramebuffer colors_target;
    VK(vkCreateFramebuffer(device, &target_info, NULL, &colors_target));
    const VkCommandPoolCreateInfo pool_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, .queueFamilyIndex = family};
    VkCommandPool pool;
    VK(vkCreateCommandPool(device, &pool_info, NULL, &pool));
    const VkCommandBufferAllocateInfo command_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    VkCommandBuffer command;
    VK(vkAllocateCommandBuffers(device, &command_info, &command));

    const VkClearValue colors[] = {
        {.color.float32 = {1, 0, 0, 1}}, {.color.float32 = {0, 1, 0, 1}},
        {.color.float32 = {0, 0, 1, 1}}, {.color.float32 = {1, 1, 0, 1}}};
    const uint32_t expected[] = {0xffff0000, 0xff00ff00, 0xff0000ff, 0xffffff00};
    struct timespec start;
    if (paced) check(clock_gettime(CLOCK_MONOTONIC, &start) == 0, "讀取開始時間");
    const unsigned phases = paced ? 120 : 4;
    for (unsigned phase = 0; phase < phases; phase++) {
        if (paced) {
            uint64_t tick = (uint64_t)start.tv_nsec + phase * 1000000000ULL / 60;
            const struct timespec target = {.tv_sec = start.tv_sec + tick / 1000000000, .tv_nsec = tick % 1000000000};
            check(clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &target, NULL) == 0, "等待 60 Hz 週期");
        }
        const VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
            .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
        VK(vkBeginCommandBuffer(command, &begin));
        const VkRenderPassBeginInfo render_begin = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
            .renderPass = pass, .framebuffer = colors_target, .renderArea = {.extent = {width, height}}};
        vkCmdBeginRenderPass(command, &render_begin, VK_SUBPASS_CONTENTS_INLINE);
        for (unsigned region = 0; region < 4; region++) {
            int32_t x = region % 2 ? width / 2 : 0, y = region / 2 ? height / 2 : 0;
            const VkClearAttachment color = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                .clearValue = colors[(region + phase) % 4]};
            const VkClearRect bounds = {.rect = {.offset = {x, y},
                .extent = {region % 2 ? width - x : width / 2, region / 2 ? height - y : height / 2}}, .layerCount = 1};
            vkCmdClearAttachments(command, 1, &color, 1, &bounds);
        }
        vkCmdEndRenderPass(command);
        const VkBufferImageCopy copy = {.bufferOffset = offset, .bufferRowLength = stride / 4,
            .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {width, height, 1}};
        vkCmdCopyImageToBuffer(command, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, output, 1, &copy);
        const VkMemoryBarrier barrier = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
            .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
        vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0,
                             1, &barrier, 0, NULL, 0, NULL);
        VK(vkEndCommandBuffer(command));
        const VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
            .commandBufferCount = 1, .pCommandBuffers = &command};
        VK(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE));
        VK(vkQueueWaitIdle(queue));
        for (unsigned region = 0; region < 4; region++) {
            uint32_t x = region % 2 ? width * 3 / 4 : width / 4;
            uint32_t y = region / 2 ? height * 3 / 4 : height / 4;
            uint32_t actual;
            memcpy(&actual, pixels + y * stride + x * 4, sizeof(actual));
            check(actual == expected[(region + phase) % 4], "比對 Vulkan 畫面");
        }
        snapshot(frame, &present);
        if (phase == 0) {
            const uint8_t ready[] = {0xa5, 0x5a, '^', 0, 0};
            check(write(STDOUT_FILENO, ready, sizeof(ready)) == sizeof(ready), "通知桌面顯示就緒");
            snapshot(frame, &present);
        }
        fprintf(stderr, "VULKAN_PRESENT_FRAME phase=%u\n", phase);
        if (!paced) nanosleep(&(struct timespec){.tv_nsec = 400000000}, NULL);
        VK(vkResetCommandBuffer(command, 0));
    }
    if (paced) nanosleep(&(struct timespec){.tv_nsec = 150000000}, NULL);
    fprintf(stderr, "VULKAN_PRESENT_PASS %ux%u stride=%u offset=%zu device=%s\n",
            width, height, stride, offset, props.deviceName);

    vkDestroyCommandPool(device, pool, NULL);
    vkDestroyFramebuffer(device, colors_target, NULL);
    vkDestroyRenderPass(device, pass, NULL);
    vkDestroyImageView(device, view, NULL);
    vkDestroyImage(device, image, NULL);
    vkFreeMemory(device, image_memory, NULL);
    vkUnmapMemory(device, output_memory);
    vkDestroyBuffer(device, output, NULL);
    vkFreeMemory(device, output_memory, NULL);
    vkDestroyDevice(device, NULL);
    vkDestroyInstance(instance, NULL);
    close(frame);
    return 0;
}
