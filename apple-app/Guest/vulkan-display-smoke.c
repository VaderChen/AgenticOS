/* 只用 Vulkan loader 的標準顯示與交換鏈介面呈現四張畫格。 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <vulkan/vulkan.h>

static void check(int condition, const char *operation) {
    if (!condition) {
        fprintf(stderr, "VULKAN_DISPLAY_FAIL %s\n", operation);
        exit(1);
    }
}

#define VK(call) do { \
    VkResult status = (call); \
    if (status != VK_SUCCESS) { fprintf(stderr, "%s 回傳 %d\n", #call, status); exit(2); } \
} while (0)

int main(int argc, char **argv) {
    const int burst = argc == 2 && !strcmp(argv[1], "--burst");
    check(argc == 1 || burst, "用法：vulkan-display-smoke [--burst]");
    const char *instance_exts[] = {VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_DISPLAY_EXTENSION_NAME};
    const VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_1};
    const VkInstanceCreateInfo instance_info = {.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        .pApplicationInfo = &app, .enabledExtensionCount = 2, .ppEnabledExtensionNames = instance_exts};
    VkInstance instance;
    VK(vkCreateInstance(&instance_info, NULL, &instance));
    VkPhysicalDevice gpu;
    uint32_t count = 1;
    VK(vkEnumeratePhysicalDevices(instance, &count, &gpu));
    VkPhysicalDeviceProperties properties;
    vkGetPhysicalDeviceProperties(gpu, &properties);
    check(strstr(properties.deviceName, "Apple") && strstr(properties.deviceName, "Venus"), "Apple Metal GPU");
    uint32_t extension_count = 0;
    VK(vkEnumerateDeviceExtensionProperties(gpu, NULL, &extension_count, NULL));
    VkExtensionProperties *extensions = calloc(extension_count, sizeof(*extensions));
    check(extensions != NULL, "配置擴充資料");
    VK(vkEnumerateDeviceExtensionProperties(gpu, NULL, &extension_count, extensions));
    int has_swapchain = 0;
    for (uint32_t i = 0; i < extension_count; i++)
        has_swapchain |= !strcmp(extensions[i].extensionName, VK_KHR_SWAPCHAIN_EXTENSION_NAME);
    free(extensions);
    check(has_swapchain, "列舉 VK_KHR_swapchain");

    VkDisplayPropertiesKHR display;
    count = 1;
    VK(vkGetPhysicalDeviceDisplayPropertiesKHR(gpu, &count, &display));
    check(count == 1 && display.physicalResolution.width > 4, "列舉面板");
    fprintf(stderr, "VULKAN_DISPLAY_EXTENSIONS VK_KHR_display VK_KHR_swapchain\n");
    VkDisplayPlanePropertiesKHR plane;
    count = 1;
    VK(vkGetPhysicalDeviceDisplayPlanePropertiesKHR(gpu, &count, &plane));
    check(count == 1 && plane.currentDisplay == display.display, "枚舉面板圖層");
    VkDisplayKHR wired;
    count = 1;
    VK(vkGetDisplayPlaneSupportedDisplaysKHR(gpu, 0, &count, &wired));
    check(count == 1 && wired == display.display, "核對面板圖層所屬顯示器");
    VkDisplayModePropertiesKHR mode;
    count = 1;
    VK(vkGetDisplayModePropertiesKHR(gpu, display.display, &count, &mode));
    check(count == 1, "列舉面板模式");
    VkExtent2D extent = mode.parameters.visibleRegion;
    uint32_t width = extent.width, height = extent.height;
    check(width == display.physicalResolution.width && height == display.physicalResolution.height, "面板解析度");
    const VkDisplayModeCreateInfoKHR mode_info = {.sType = VK_STRUCTURE_TYPE_DISPLAY_MODE_CREATE_INFO_KHR,
        .parameters = mode.parameters};
    VkDisplayModeKHR custom;
    VK(vkCreateDisplayModeKHR(gpu, display.display, &mode_info, NULL, &custom));
    VkDisplayPlaneCapabilitiesKHR caps;
    VK(vkGetDisplayPlaneCapabilitiesKHR(gpu, custom, 0, &caps));
    check(caps.maxDstExtent.width == width && caps.maxDstExtent.height == height, "核對面板圖層解析度");
    const VkDisplaySurfaceCreateInfoKHR surface_info = {.sType = VK_STRUCTURE_TYPE_DISPLAY_SURFACE_CREATE_INFO_KHR,
        .displayMode = custom, .transform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR,
        .globalAlpha = 1, .alphaMode = VK_DISPLAY_PLANE_ALPHA_OPAQUE_BIT_KHR, .imageExtent = extent};
    VkSurfaceKHR surface;
    VK(vkCreateDisplayPlaneSurfaceKHR(instance, &surface_info, NULL, &surface));
    VkSurfaceCapabilitiesKHR surface_caps;
    VK(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(gpu, surface, &surface_caps));
    check(surface_caps.currentExtent.width == width && surface_caps.currentExtent.height == height, "交換鏈解析度");
    count = 1;
    VkSurfaceFormatKHR format;
    VK(vkGetPhysicalDeviceSurfaceFormatsKHR(gpu, surface, &count, &format));
    check(count == 1 && format.format == VK_FORMAT_B8G8R8A8_UNORM, "交換鏈像素格式");
    count = 1;
    VkPresentModeKHR present_mode;
    VK(vkGetPhysicalDeviceSurfacePresentModesKHR(gpu, surface, &count, &present_mode));
    check(count == 1 && present_mode == VK_PRESENT_MODE_FIFO_KHR, "FIFO 呈現");

    vkGetPhysicalDeviceQueueFamilyProperties(gpu, &count, NULL);
    VkQueueFamilyProperties *families = calloc(count, sizeof(*families));
    check(families != NULL, "配置佇列資料");
    vkGetPhysicalDeviceQueueFamilyProperties(gpu, &count, families);
    uint32_t family = 0;
    for (; family < count; family++) {
        VkBool32 present;
        VK(vkGetPhysicalDeviceSurfaceSupportKHR(gpu, family, surface, &present));
        if (present && (families[family].queueFlags & VK_QUEUE_GRAPHICS_BIT)) break;
    }
    free(families);
    check(family < count, "選取呈現佇列");
    const float priority = 1;
    const VkDeviceQueueCreateInfo queue_info = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueFamilyIndex = family, .queueCount = 1, .pQueuePriorities = &priority};
    const char *device_ext = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
    const VkDeviceCreateInfo device_info = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
        .queueCreateInfoCount = 1, .pQueueCreateInfos = &queue_info,
        .enabledExtensionCount = 1, .ppEnabledExtensionNames = &device_ext};
    VkDevice device;
    VK(vkCreateDevice(gpu, &device_info, NULL, &device));
    VkQueue queue;
    vkGetDeviceQueue(device, family, 0, &queue);
    const VkSwapchainCreateInfoKHR chain_info = {.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
        .surface = surface, .minImageCount = surface_caps.minImageCount, .imageFormat = format.format,
        .imageColorSpace = format.colorSpace, .imageExtent = extent, .imageArrayLayers = 1,
        .imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, .preTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR,
        .compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR, .presentMode = present_mode, .clipped = VK_TRUE};
    VkSwapchainKHR chain;
    VK(vkCreateSwapchainKHR(device, &chain_info, NULL, &chain));
    VK(vkGetSwapchainImagesKHR(device, chain, &count, NULL));
    check(count > 1 && count <= 8, "交換鏈影像數量");
    VkImage images[8];
    VK(vkGetSwapchainImagesKHR(device, chain, &count, images));
    const VkAttachmentDescription attachment = {.format = format.format, .samples = VK_SAMPLE_COUNT_1_BIT,
        .loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR};
    const VkAttachmentReference target = {.attachment = 0, .layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    const VkSubpassDescription render = {.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
        .colorAttachmentCount = 1, .pColorAttachments = &target};
    const VkRenderPassCreateInfo pass_info = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
        .attachmentCount = 1, .pAttachments = &attachment, .subpassCount = 1, .pSubpasses = &render};
    VkRenderPass pass;
    VK(vkCreateRenderPass(device, &pass_info, NULL, &pass));
    VkImageView views[8];
    VkFramebuffer targets[8];
    for (uint32_t i = 0; i < count; i++) {
        const VkImageViewCreateInfo view_info = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
            .image = images[i], .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = format.format,
            .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        VK(vkCreateImageView(device, &view_info, NULL, &views[i]));
        const VkFramebufferCreateInfo target_info = {.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
            .renderPass = pass, .attachmentCount = 1, .pAttachments = &views[i], .width = width, .height = height, .layers = 1};
        VK(vkCreateFramebuffer(device, &target_info, NULL, &targets[i]));
    }
    const VkCommandPoolCreateInfo pool_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, .queueFamilyIndex = family};
    VkCommandPool pool;
    VK(vkCreateCommandPool(device, &pool_info, NULL, &pool));
    const VkCommandBufferAllocateInfo command_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    VkCommandBuffer command;
    VK(vkAllocateCommandBuffers(device, &command_info, &command));
    const VkSemaphoreCreateInfo semaphore_info = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    const VkFenceCreateInfo fence_info = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence acquire_fence;
    VkSemaphore acquired, rendered;
    VK(vkCreateFence(device, &fence_info, NULL, &acquire_fence));
    VK(vkCreateSemaphore(device, &semaphore_info, NULL, &acquired));
    VK(vkCreateSemaphore(device, &semaphore_info, NULL, &rendered));

    const VkClearValue colors[] = {
        {.color.float32 = {1, 0, 0, 1}}, {.color.float32 = {0, 1, 0, 1}},
        {.color.float32 = {0, 0, 1, 1}}, {.color.float32 = {1, 1, 0, 1}}};
    fprintf(stderr, "VULKAN_DISPLAY_SWAPCHAIN images=%u size=%ux%u refresh=%u\n",
            count, width, height, mode.parameters.refreshRate);
    const unsigned char ready[] = {0xa5, 0x5a, '^', 0, 0};
    check(write(STDOUT_FILENO, ready, sizeof(ready)) == sizeof(ready), "通知桌面顯示就緒");
    nanosleep(&(struct timespec){.tv_nsec = 400000000}, NULL);
    const unsigned phases = burst ? 120 : 4;
    for (unsigned phase = 0; phase < phases; phase++) {
        uint32_t index;
        VK(vkAcquireNextImageKHR(device, chain, UINT64_MAX, acquired, acquire_fence, &index));
        VK(vkWaitForFences(device, 1, &acquire_fence, VK_TRUE, UINT64_MAX));
        VK(vkResetFences(device, 1, &acquire_fence));
        const VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
            .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
        VK(vkBeginCommandBuffer(command, &begin));
        const VkRenderPassBeginInfo render_begin = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
            .renderPass = pass, .framebuffer = targets[index], .renderArea = {.extent = extent}};
        vkCmdBeginRenderPass(command, &render_begin, VK_SUBPASS_CONTENTS_INLINE);
        for (unsigned region = 0; region < 4; region++) {
            int32_t x = region % 2 ? width / 2 : 0, y = region / 2 ? height / 2 : 0;
            const unsigned palette = burst ? phase / 2 : phase;
            const VkClearAttachment color = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                .clearValue = colors[(region + palette) % 4]};
            const VkClearRect bounds = {.rect = {.offset = {x, y},
                .extent = {region % 2 ? width - x : width / 2, region / 2 ? height - y : height / 2}}, .layerCount = 1};
            vkCmdClearAttachments(command, 1, &color, 1, &bounds);
        }
        vkCmdEndRenderPass(command);
        VK(vkEndCommandBuffer(command));
        const VkPipelineStageFlags stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        const VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .waitSemaphoreCount = 1,
            .pWaitSemaphores = &acquired, .pWaitDstStageMask = &stage, .commandBufferCount = 1,
            .pCommandBuffers = &command, .signalSemaphoreCount = 1, .pSignalSemaphores = &rendered};
        VK(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE));
        VkResult image_result = VK_NOT_READY;
        const VkPresentInfoKHR present = {.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, .waitSemaphoreCount = 1,
            .pWaitSemaphores = &rendered, .swapchainCount = 1, .pSwapchains = &chain, .pImageIndices = &index,
            .pResults = &image_result};
        VK(vkQueuePresentKHR(queue, &present));
        check(image_result == VK_SUCCESS, "呈現結果");
        VK(vkQueueWaitIdle(queue));
        fprintf(stderr, "VULKAN_DISPLAY_FRAME phase=%u index=%u\n", phase, index);
        if (!burst) nanosleep(&(struct timespec){.tv_nsec = 400000000}, NULL);
        VK(vkResetCommandBuffer(command, 0));
    }
    if (burst) nanosleep(&(struct timespec){.tv_nsec = 400000000}, NULL);
    vkDestroyFence(device, acquire_fence, NULL);
    vkDestroySemaphore(device, acquired, NULL);
    vkDestroySemaphore(device, rendered, NULL);
    vkDestroyCommandPool(device, pool, NULL);
    for (uint32_t i = 0; i < count; i++) {
        vkDestroyFramebuffer(device, targets[i], NULL);
        vkDestroyImageView(device, views[i], NULL);
    }
    vkDestroyRenderPass(device, pass, NULL);
    vkDestroySwapchainKHR(device, chain, NULL);
    vkDestroyDevice(device, NULL);
    vkDestroySurfaceKHR(instance, surface, NULL);
    vkDestroyInstance(instance, NULL);
    fprintf(stderr, "VULKAN_DISPLAY_PASS %ux%u refresh=%u frames=%u\n",
            width, height, mode.parameters.refreshRate, phases);
    return 0;
}
