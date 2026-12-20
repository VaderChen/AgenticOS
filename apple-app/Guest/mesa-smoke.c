/* 從 Linux 客體驗證驅動身分及 GPU 寫入，再讀回所有測試像素。
 * AGENTICOS_MESA_GLES_SMOKE 設為 2 或 3 時改連 libGLESv2，驗證對應的 EGL 設定和著色器。
 * AGENTICOS_MESA_FIXED_FUNCTION_SMOKE 驗證舊式 OpenGL 紋理座標與深度裁切。
 * AGENTICOS_MESA_CAPABILITY_SMOKE 同時核對像素 XOR 與自訂邊框色。
 * 單獨開啟後者會使用 GLSL，兩者都開啟則以固定功能管線驗證相同結果。
 * AGENTICOS_MESA_BORDER_FILTER_SMOKE 比對雙取樣重建與 CPU 濾波參考值；
 * 加上 AGENTICOS_MESA_NATIVE_BORDER_SMOKE 可用相同資料驗證驅動的標準取樣。 */
#include <EGL/egl.h>
#include <EGL/eglext.h>
#define GL_GLEXT_PROTOTYPES 1
#include <GL/gl.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>

#ifdef AGENTICOS_VENUS_FENCE_SMOKE
#include <poll.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <unistd.h>

static int vtest_fd = -1;

/* 測試程式取得自己由 Mesa 開啟的連線，供 vtest v3 同步協定測試使用。 */
int connect(int fd, const struct sockaddr *address, socklen_t length) {
    int result = syscall(SYS_connect, fd, address, length);
    if (!result && address->sa_family == AF_UNIX &&
        !strcmp(((const struct sockaddr_un *)address)->sun_path, "/run/agenticos/venus"))
        vtest_fd = fd;
    return result;
}

static int vtest_wait(uint32_t first, uint32_t second, uint32_t flags, uint32_t timeout) {
    uint32_t packet[] = {8, 23, flags, timeout, first, 1, 0, second, 1, 0};
    uint32_t reply[2];
    if (write(vtest_fd, packet, sizeof(packet)) != sizeof(packet) ||
        read(vtest_fd, reply, sizeof(reply)) != sizeof(reply) || reply[0] || reply[1] != 23)
        return -1;
    char payload;
    typedef union {
        struct cmsghdr header;
        char buffer[CMSG_SPACE(sizeof(int))];
    } Control;
    Control control = {0};
    struct iovec vector = {.iov_base = &payload, .iov_len = 1};
    struct msghdr message = {.msg_iov = &vector, .msg_iovlen = 1,
                             .msg_control = control.buffer, .msg_controllen = sizeof(control.buffer)};
    if (recvmsg(vtest_fd, &message, 0) != 1)
        return -1;
    struct cmsghdr *header = CMSG_FIRSTHDR(&message);
    if (!header || header->cmsg_level != SOL_SOCKET || header->cmsg_type != SCM_RIGHTS ||
        header->cmsg_len < CMSG_LEN(sizeof(int)))
        return -1;
    int fd;
    memcpy(&fd, CMSG_DATA(header), sizeof(fd));
    return fd;
}

static int vtest_fences(void) {
    enum { marks = 8 };
    if (vtest_fd < 0)
        return 1;
    uint32_t syncs[marks + 1];
    for (unsigned i = 0; i <= marks; i++) {
        const uint32_t create[] = {2, 19, 0, 0};
        uint32_t reply[3];
        if (write(vtest_fd, create, sizeof(create)) != sizeof(create) ||
            read(vtest_fd, reply, sizeof(reply)) != sizeof(reply) || reply[0] != 1 || reply[1] != 19)
            return 2;
        syncs[i] = reply[2];
    }
    struct pollfd timeout = {.fd = vtest_wait(syncs[0], syncs[1], 1, 0), .events = POLLIN};
    if (timeout.fd < 0 || poll(&timeout, 1, 0) != 0 || close(timeout.fd))
        return 3;
    struct pollfd expired = {.fd = vtest_wait(syncs[0], syncs[1], 1, 2), .events = POLLIN};
    if (expired.fd < 0 || poll(&expired, 1, 15) != 0)
        return 3;
    int abandoned = vtest_wait(syncs[0], syncs[1], 1, 2500);
    if (abandoned < 0 || close(abandoned))
        return 3;
    struct pollfd waiting[2] = {
        {.fd = vtest_wait(syncs[0], syncs[marks - 1], 0, 2500), .events = POLLIN},
        {.fd = vtest_wait(syncs[0], syncs[marks], 1, 2500), .events = POLLIN}};
    if (waiting[0].fd < 0 || waiting[1].fd < 0 || poll(waiting, 2, 0) != 0)
        return 4;
    /* Mesa 為這個裝置的第一個 GPU 佇列配置 ring 1。 */
    enum { records = 1 + 6 * marks };
    uint32_t submit[2 + records + 3 * marks] = {records + 3 * marks, 24, marks};
    for (unsigned i = 0; i < marks; i++) {
        uint32_t batch[] = {1, records, 0, records + 3 * i, 1, 1};
        memcpy(submit + 3 + 6 * i, batch, sizeof(batch));
        submit[2 + records + 3 * i] = syncs[i];
        submit[2 + records + 3 * i + 1] = 1;
    }
    if (write(vtest_fd, submit, sizeof(submit)) != sizeof(submit))
        return 5;
    for (unsigned i = 0; i < 2; i++) {
        if (poll(waiting + i, 1, 2500) != 1 || waiting[i].revents != POLLIN || close(waiting[i].fd))
            return 6;
    }
    if (poll(&expired, 1, 0) != 0 || close(expired.fd))
        return 6;
    for (unsigned i = 0; i < marks; i++) {
        const uint32_t query[] = {1, 21, syncs[i]};
        const uint32_t release[] = {1, 20, syncs[i]};
        uint32_t reply[4];
        if (write(vtest_fd, query, sizeof(query)) != sizeof(query) ||
            read(vtest_fd, reply, sizeof(reply)) != sizeof(reply) ||
            reply[0] != 2 || reply[1] != 21 || reply[2] != 1 || reply[3] ||
            write(vtest_fd, release, sizeof(release)) != sizeof(release))
            return 7;
    }
    puts("VENUS_FENCE_PASS retired=8 wait_any=1 wait_all=1 timeout=2");
    return 0;
}
#endif

/* 查詢驅動實際開放的功能位元，延伸名稱和功能位元分開記錄。 */
static int device_capabilities(VkPhysicalDevice gpu, const char *label, FILE *out) {
    uint32_t count = 0;
    if (vkEnumerateDeviceExtensionProperties(gpu, NULL, &count, NULL) != VK_SUCCESS)
        return 1;
    VkExtensionProperties *ext = calloc(count ? count : 1, sizeof(*ext));
    if (!ext)
        return 1;
    VkResult result = vkEnumerateDeviceExtensionProperties(gpu, NULL, &count, ext);
    int has_clip = 0, has_border = 0, has_provoking = 0;
    for (uint32_t i = 0; result == VK_SUCCESS && i < count; ++i) {
        has_clip |= !strcmp(ext[i].extensionName, VK_EXT_DEPTH_CLIP_ENABLE_EXTENSION_NAME);
        has_border |= !strcmp(ext[i].extensionName, VK_EXT_CUSTOM_BORDER_COLOR_EXTENSION_NAME);
        has_provoking |= !strcmp(ext[i].extensionName, VK_EXT_PROVOKING_VERTEX_EXTENSION_NAME);
    }
    free(ext);
    if (result != VK_SUCCESS)
        return 1;
    VkPhysicalDeviceFeatures2 core = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
    VkPhysicalDeviceDepthClipEnableFeaturesEXT clip = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEPTH_CLIP_ENABLE_FEATURES_EXT};
    VkPhysicalDeviceCustomBorderColorFeaturesEXT border = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_CUSTOM_BORDER_COLOR_FEATURES_EXT};
    VkPhysicalDeviceProvokingVertexFeaturesEXT provoking = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROVOKING_VERTEX_FEATURES_EXT};
    if (has_clip) {
        clip.pNext = core.pNext;
        core.pNext = &clip;
    }
    if (has_border) {
        border.pNext = core.pNext;
        core.pNext = &border;
    }
    if (has_provoking) {
        provoking.pNext = core.pNext;
        core.pNext = &provoking;
    }
    vkGetPhysicalDeviceFeatures2(gpu, &core);
    fprintf(out,
            "GPU_CAPS %s logicOp=%u depthClamp=%u depthClipExt=%d depthClipEnable=%u "
            "customBorderExt=%d customBorderColors=%u withoutFormat=%u "
            "provokingVertexExt=%d provokingVertexLast=%u\n",
            label, core.features.logicOp, core.features.depthClamp, has_clip, clip.depthClipEnable,
            has_border, border.customBorderColors, border.customBorderColorWithoutFormat,
            has_provoking, provoking.provokingVertexLast);
    return 0;
}

static int vulkan_readback(void) {
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
                             .pApplicationName = "AgenticOS",
                             .apiVersion = VK_API_VERSION_1_1};
    VkInstanceCreateInfo info = {.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
                                 .pApplicationInfo = &app};
#ifdef AGENTICOS_MESA_XCB_SMOKE
    /* 只驗證建立實例與裝置，不需連線到 X 伺服器。 */
    const char *surfaces[] = {VK_KHR_SURFACE_EXTENSION_NAME, "VK_KHR_xcb_surface"};
    info.enabledExtensionCount = 2;
    info.ppEnabledExtensionNames = surfaces;
#endif
    VkInstance instance;
    VkResult r = vkCreateInstance(&info, NULL, &instance);
    printf("vkCreateInstance %d\n", r);
    if (r != VK_SUCCESS)
        return 3;
    VkPhysicalDevice gpu;
    uint32_t n = 1;
    r = vkEnumeratePhysicalDevices(instance, &n, &gpu);
    printf("vkEnumeratePhysicalDevices %d count %u\n", r, n);
    if (r || !n)
        return 4;
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(gpu, &props);
    printf("Vulkan device %s\n", props.deviceName);
#ifdef AGENTICOS_MESA_XCB_SMOKE
    VkPhysicalDeviceFeatures features;
    vkGetPhysicalDeviceFeatures(gpu, &features);
    printf("GPU_XCB standardSampleLocations=%u independentBlend=%u vertexPipelineStoresAndAtomics=%u "
           "maxPerStageDescriptorUniformBuffers=%u maxVertexOutputComponents=%u\n",
           props.limits.standardSampleLocations, features.independentBlend, features.vertexPipelineStoresAndAtomics,
           props.limits.maxPerStageDescriptorUniformBuffers, props.limits.maxVertexOutputComponents);
    if (!vkGetInstanceProcAddr(instance, "vkCreateXcbSurfaceKHR"))
        return 4;
#endif
    if (device_capabilities(gpu, "guest", stdout))
        return 4;
    if (!strstr(props.deviceName, "Venus") || !strstr(props.deviceName, "Apple"))
        return 5;
#define CHECK(f)                                                                                        \
    do {                                                                                                \
        VkResult status = (f);                                                                          \
        if (status) {                                                                                   \
            fprintf(stderr, "%s returned %d\n", #f, status);                                            \
            return 5;                                                                                   \
        }                                                                                               \
    } while (0)
    uint32_t families = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(gpu, &families, NULL);
    VkQueueFamilyProperties *fp = calloc(families, sizeof(*fp));
    vkGetPhysicalDeviceQueueFamilyProperties(gpu, &families, fp);
    uint32_t family = 0;
    while (family < families && !(fp[family].queueFlags & VK_QUEUE_GRAPHICS_BIT))
        family++;
    if (family == families)
        return 5;
    free(fp);
    float priority = 1;
    VkDeviceQueueCreateInfo qi = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
                                  .queueFamilyIndex = family,
                                  .queueCount = 1,
                                  .pQueuePriorities = &priority};
    VkDeviceCreateInfo di = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
                             .queueCreateInfoCount = 1,
                             .pQueueCreateInfos = &qi};
    VkDevice dev;
#ifdef AGENTICOS_MESA_XCB_SMOKE
    const char *swapchain = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
    di.enabledExtensionCount = 1;
    di.ppEnabledExtensionNames = &swapchain;
#endif
    CHECK(vkCreateDevice(gpu, &di, NULL, &dev));
#ifdef AGENTICOS_MESA_XCB_SMOKE
    if (!vkGetDeviceProcAddr(dev, "vkCreateSwapchainKHR"))
        return 5;
    puts("GPU_XCB_DEVICE_PASS");
#endif
    VkQueue queue;
    vkGetDeviceQueue(dev, family, 0, &queue);
    VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
                             .size = 64,
                             .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                             .sharingMode = VK_SHARING_MODE_EXCLUSIVE};
    VkBuffer buf;
    CHECK(vkCreateBuffer(dev, &bi, NULL, &buf));
    VkMemoryRequirements mr;
    vkGetBufferMemoryRequirements(dev, buf, &mr);
    VkPhysicalDeviceMemoryProperties mem;
    vkGetPhysicalDeviceMemoryProperties(gpu, &mem);
    uint32_t t = 0;
    for (; t < mem.memoryTypeCount; t++)
        if ((mr.memoryTypeBits & (1u << t)) && (mem.memoryTypes[t].propertyFlags & 6) == 6)
            break;
    if (t == mem.memoryTypeCount)
        return 6;
    VkMemoryAllocateInfo ai = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
                               .allocationSize = mr.size,
                               .memoryTypeIndex = t};
    VkDeviceMemory m;
    CHECK(vkAllocateMemory(dev, &ai, NULL, &m));
    CHECK(vkBindBufferMemory(dev, buf, m, 0));
    VkCommandPoolCreateInfo pi = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
                                  .queueFamilyIndex = family};
    VkCommandPool pool;
    CHECK(vkCreateCommandPool(dev, &pi, NULL, &pool));
    VkCommandBuffer cb;
    VkCommandBufferAllocateInfo ci = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
                                      .commandPool = pool,
                                      .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
                                      .commandBufferCount = 1};
    CHECK(vkAllocateCommandBuffers(dev, &ci, &cb));
    VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    CHECK(vkBeginCommandBuffer(cb, &begin));
    vkCmdFillBuffer(cb, buf, 0, 64, 0xff875b13u);
    VkMemoryBarrier mb = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
                          .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
                          .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &mb, 0,
                         NULL, 0, NULL);
    CHECK(vkEndCommandBuffer(cb));
    VkSubmitInfo sub = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb};
    CHECK(vkQueueSubmit(queue, 1, &sub, VK_NULL_HANDLE));
#ifdef AGENTICOS_VENUS_FENCE_SMOKE
    int fence_status = vtest_fences();
    if (fence_status) {
        fprintf(stderr, "VENUS_FENCE_FAIL %d\n", fence_status);
        return 12;
    }
#endif
    CHECK(vkQueueWaitIdle(queue));
    uint32_t *words;
    CHECK(vkMapMemory(dev, m, 0, 64, 0, (void **)&words));
    for (unsigned j = 0; j < 16; j++)
        if (words[j] != 0xff875b13u) {
            fprintf(stderr, "bad readback %u: %08x\n", j, words[j]);
            return 7;
        }
    puts("vkCmdFillBuffer GPU readback 16/16");
    vkUnmapMemory(dev, m);
    vkDestroyCommandPool(dev, pool, NULL);
    vkDestroyBuffer(dev, buf, NULL);
    vkFreeMemory(dev, m, NULL);
    vkDestroyDevice(dev, NULL);

    vkDestroyInstance(instance, NULL);
    return 0;
}

static GLuint triangle_program(const char *vertex, const char *fragment) {
    const GLenum stages[] = {GL_VERTEX_SHADER, GL_FRAGMENT_SHADER};
    const char *sources[] = {vertex, fragment};
    GLuint program = glCreateProgram();
    for (unsigned i = 0; i < 2; ++i) {
        GLuint shader = glCreateShader(stages[i]);
        glShaderSource(shader, 1, &sources[i], NULL);
        glCompileShader(shader);
        GLint compiled = 0;
        glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
        if (!compiled) {
            char log[1024] = {0};
            glGetShaderInfoLog(shader, sizeof(log), NULL, log);
            fprintf(stderr, "GLSL %s\n", log);
            glDeleteShader(shader);
            glDeleteProgram(program);
            return 0;
        }
        glAttachShader(program, shader);
        glDeleteShader(shader);
    }
    glBindAttribLocation(program, 0, "position");
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) {
        char log[1024] = {0};
        glGetProgramInfoLog(program, sizeof(log), NULL, log);
        fprintf(stderr, "GLSL link %s\n", log);
        glDeleteProgram(program);
        return 0;
    }
    return program;
}

static int shader_readback(void) {
    GLuint program = triangle_program(
#if AGENTICOS_MESA_GLES_SMOKE == 3
        "#version 300 es\nin vec2 position;void main(){gl_Position=vec4(position,0.0,1.0);}",
        "#version 300 es\nprecision mediump float;out vec4 color;"
        "void main(){color=gl_FragCoord.x<2.0?vec4(1,0,0,1):vec4(0,0,1,1);}");
#elif AGENTICOS_MESA_GLES_SMOKE == 2
        "#version 100\nattribute vec2 position;void main(){gl_Position=vec4(position,0.0,1.0);}",
        "#version 100\nprecision mediump float;"
        "void main(){gl_FragColor=gl_FragCoord.x<2.0?vec4(1,0,0,1):vec4(0,0,1,1);}");
#elif defined(AGENTICOS_MESA_GLES_SMOKE)
#error "AGENTICOS_MESA_GLES_SMOKE 必須是 2 或 3"
#else
        "#version 120\nattribute vec2 position;void main(){gl_Position=vec4(position,0.0,1.0);}",
        "#version 120\nvoid main(){gl_FragColor=gl_FragCoord.x<2.0?vec4(1,0,0,1):vec4(0,0,1,1);}");
#endif
    if (!program)
        return 8;
    GLuint buffer;
    const float vertices[] = {-1, -1, 3, -1, -1, 3};
    glGenBuffers(1, &buffer);
    glBindBuffer(GL_ARRAY_BUFFER, buffer);
    glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_STATIC_DRAW);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, NULL);
    glEnableVertexAttribArray(0);
    glUseProgram(program);
    glViewport(0, 0, 4, 4);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    unsigned char pixels[64] = {0};
    glReadPixels(0, 0, 4, 4, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    glUseProgram(0);
    glDeleteProgram(program);
    glDisableVertexAttribArray(0);
    glDeleteBuffers(1, &buffer);
    for (unsigned i = 0; i < 16; ++i) {
        const unsigned char red[] = {255, 0, 0, 255}, blue[] = {0, 0, 255, 255};
        if (memcmp(pixels + 4 * i, i % 4 < 2 ? red : blue, 4)) {
            fprintf(stderr, "GLSL pixel %u = %u %u %u %u, GL error %04x\n", i, pixels[4 * i],
                    pixels[4 * i + 1], pixels[4 * i + 2], pixels[4 * i + 3], glGetError());
            return 10;
        }
    }
    if (glGetError() != GL_NO_ERROR)
        return 11;
#ifdef AGENTICOS_MESA_GLES_SMOKE
    puts("GLSL ES GPU readback 16/16");
#else
    puts("GLSL GPU readback 16/16");
#endif
    return 0;
}

#if defined(AGENTICOS_MESA_CAPABILITY_SMOKE) || defined(AGENTICOS_MESA_FIXED_FUNCTION_SMOKE)
/* 逐像素核對離屏表面，可分別使用 GLSL 或 OpenGL 2.1 固定功能管線。 */
static int solid_readback(const char *name, const GLubyte expected[4]) {
    GLubyte pixels[64] = {0};
    glReadPixels(0, 0, 4, 4, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    GLenum error = glGetError();
    unsigned correct = 0;
    for (unsigned i = 0; i < 16; ++i)
        correct += !memcmp(pixels + 4 * i, expected, 4);
    printf("GL_CAP %s correct=%u/16 error=0x%x first=%u,%u,%u,%u\n", name, correct, error, pixels[0],
           pixels[1], pixels[2], pixels[3]);
    return correct == 16 && error == GL_NO_ERROR;
}

static void fill_triangle(GLuint program, float depth, float texcoord, int textured) {
#ifdef AGENTICOS_MESA_FIXED_FUNCTION_SMOKE
    (void)program;
    (void)textured;
    glBegin(GL_TRIANGLES);
    glTexCoord2f(texcoord, texcoord);
    glVertex3f(-1, -1, depth);
    glVertex3f(3, -1, depth);
    glVertex3f(-1, 3, depth);
    glEnd();
#else
    glUniform1f(glGetUniformLocation(program, "depth"), depth);
    glUniform1f(glGetUniformLocation(program, "coordinate"), texcoord);
    glUniform1i(glGetUniformLocation(program, "textured"), textured);
    glDrawArrays(GL_TRIANGLES, 0, 3);
#endif
}

static int opengl_capabilities(void) {
    const GLubyte blue[4] = {0, 0, 255, 255}, green[4] = {0, 255, 0, 255};
    int ok = 1;
    GLuint program = 0;
#ifndef AGENTICOS_MESA_FIXED_FUNCTION_SMOKE
    program = triangle_program(
        "#version 120\nattribute vec2 position;uniform float depth;"
        "void main(){gl_Position=vec4(position,depth,1.0);}",
        "#version 120\nuniform sampler2D colorMap;uniform float coordinate;uniform bool textured;"
        "void main(){gl_FragColor=textured?texture2D(colorMap,vec2(coordinate)):vec4(0,1,0,1);}");
    if (!program)
        return 8;
    const GLfloat vertices[] = {-1, -1, 3, -1, -1, 3};
    GLuint buffer;
    glGenBuffers(1, &buffer);
    glBindBuffer(GL_ARRAY_BUFFER, buffer);
    glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_STATIC_DRAW);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, NULL);
    glEnableVertexAttribArray(0);
    glUseProgram(program);
#endif
    glClearColor(0, 0, 1, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE);
    glColor3ub(0, 255, 0);
    fill_triangle(program, 0, 0, 0);
    ok &= solid_readback("in-frustum", green);
    glClear(GL_COLOR_BUFFER_BIT);
    fill_triangle(program, 2, 0, 0);
    ok &= solid_readback("beyond-far-plane", blue);
#ifdef AGENTICOS_MESA_CAPABILITY_SMOKE
    const GLubyte cyan[4] = {0, 255, 255, 255};
    glEnable(GL_COLOR_LOGIC_OP);
    glLogicOp(GL_XOR);
    fill_triangle(program, 0, 0, 0);
    ok &= solid_readback("logic-xor", cyan);
    glDisable(GL_COLOR_LOGIC_OP);
#endif
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);

    GLuint texture;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, green);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
#ifdef AGENTICOS_MESA_CAPABILITY_SMOKE
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_BORDER);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_BORDER);
    const GLfloat edge[4] = {1, 0, 1, 1};
    glTexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_BORDER_COLOR, edge);
#endif
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
    glEnable(GL_TEXTURE_2D);
    fill_triangle(program, 0, 0.5f, 1);
    ok &= solid_readback("inside-texture", green);
#ifdef AGENTICOS_MESA_CAPABILITY_SMOKE
    const GLubyte magenta[4] = {255, 0, 255, 255};
    fill_triangle(program, 0, -2.0f, 1);
    ok &= solid_readback("custom-border", magenta);
#endif
    glDisable(GL_TEXTURE_2D);
    glDeleteTextures(1, &texture);
#ifndef AGENTICOS_MESA_FIXED_FUNCTION_SMOKE
    glDisableVertexAttribArray(0);
    glDeleteBuffers(1, &buffer);
    glUseProgram(0);
    glDeleteProgram(program);
#endif
    return ok ? 0 : 12;
}
#endif

#ifdef AGENTICOS_MESA_BORDER_FILTER_SMOKE
/* 以同一張紋理的透明黑、白邊框取樣求出邊框權重，驗證 Apple GPU 的實際濾波結果。 */
static const GLubyte border_levels[2][4][4] = {
    {{21, 87, 153, 219}, {237, 103, 71, 49}, {62, 190, 31, 78}, {121, 59, 235, 200}}, {{16, 225, 97, 177}}};
static const float border_coordinates[4] = {-0.25f, 0.0f, 0.375f, 1.125f};

static float border_reference_channel(int level, float u, float v, int linear, const GLubyte *border,
                                      int channel) {
    int size = 2 >> level;
    float x = u * size - (linear ? 0.5f : 0.0f);
    float y = v * size - (linear ? 0.5f : 0.0f);
    int ix = (int)floorf(x), iy = (int)floorf(y);
    float value = 0;
    for (int j = 0; j <= linear; ++j) {
        for (int i = 0; i <= linear; ++i) {
            int s = ix + i, t = iy + j;
            float weight = linear ? (i ? x - ix : 1 - (x - ix)) * (j ? y - iy : 1 - (y - iy)) : 1;
            const GLubyte *texel =
                s < 0 || t < 0 || s >= size || t >= size ? border : border_levels[level][t * size + s];
            value += weight * texel[channel];
        }
    }
    return value;
}

static int border_filter_readback(void) {
    const GLubyte borders[][4] = {{231, 3, 159, 102}, {13, 197, 81, 245}};
    const GLuint program =
        triangle_program("#version 120\nvoid main(){gl_Position=gl_Vertex;}",
                         "#version 120\n#extension GL_ARB_shader_texture_lod : require\n"
                         "uniform sampler2D blackMap,whiteMap;uniform vec4 border;uniform float lod;"
                         "float coord(float p){return p<1.0?-0.25:p<2.0?0.0:p<3.0?0.375:1.125;}"
                         "void main(){vec2 uv=vec2(coord(gl_FragCoord.x),coord(gl_FragCoord.y));"
#ifdef AGENTICOS_MESA_NATIVE_BORDER_SMOKE
                         "gl_FragColor=texture2DLod(blackMap,uv,lod);}");
#else
                         "vec4 black=texture2DLod(blackMap,uv,lod);vec4 white=texture2DLod(whiteMap,uv,lod);"
                         "gl_FragColor=black+(white-black)*border;}");
#endif
    if (!program)
        return 13;
    GLuint texture, samplers[2];
    glGenTextures(1, &texture);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, texture);
    for (int l = 0; l < 2; ++l)
        glTexImage2D(GL_TEXTURE_2D, l, GL_RGBA8, 2 >> l, 2 >> l, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                     border_levels[l]);
    glGenSamplers(2, samplers);
    for (int unit = 0; unit < 2; ++unit) {
        glActiveTexture(GL_TEXTURE0 + unit);
        glBindTexture(GL_TEXTURE_2D, texture);
        glBindSampler(unit, samplers[unit]);
        GLfloat edge[4] = {unit, unit, unit, unit};
        glSamplerParameterfv(samplers[unit], GL_TEXTURE_BORDER_COLOR, edge);
        glSamplerParameteri(samplers[unit], GL_TEXTURE_WRAP_S, GL_CLAMP_TO_BORDER);
        glSamplerParameteri(samplers[unit], GL_TEXTURE_WRAP_T, GL_CLAMP_TO_BORDER);
    }
    glUseProgram(program);
    glUniform1i(glGetUniformLocation(program, "blackMap"), 0);
    glUniform1i(glGetUniformLocation(program, "whiteMap"), 1);
    unsigned failures = 0;
    for (int mode = 0; mode < 3; ++mode) {
        for (int unit = 0; unit < 2; ++unit) {
            glSamplerParameteri(samplers[unit], GL_TEXTURE_MAG_FILTER, mode ? GL_LINEAR : GL_NEAREST);
            glSamplerParameteri(samplers[unit], GL_TEXTURE_MIN_FILTER,
                                mode == 2 ? GL_LINEAR_MIPMAP_LINEAR
                                : mode    ? GL_LINEAR
                                          : GL_NEAREST);
        }
        glUniform1f(glGetUniformLocation(program, "lod"), mode == 2 ? 0.5f : 0);
        for (unsigned n = 0; n < sizeof(borders) / sizeof(borders[0]); ++n) {
            GLfloat color[4];
            for (int c = 0; c < 4; ++c)
                color[c] = borders[n][c] / 255.0f;
#ifdef AGENTICOS_MESA_NATIVE_BORDER_SMOKE
            glSamplerParameterfv(samplers[0], GL_TEXTURE_BORDER_COLOR, color);
#else
            glUniform4fv(glGetUniformLocation(program, "border"), 1, color);
#endif
            glBegin(GL_TRIANGLES);
            glVertex2f(-1, -1);
            glVertex2f(3, -1);
            glVertex2f(-1, 3);
            glEnd();
            GLubyte pixels[16][4] = {{0}};
            glReadPixels(0, 0, 4, 4, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
            unsigned max_error = 0;
            for (int pixel = 0; pixel < 16; ++pixel) {
                float u = border_coordinates[pixel % 4], v = border_coordinates[pixel / 4];
                for (int c = 0; c < 4; ++c) {
                    float expected = border_reference_channel(0, u, v, mode != 0, borders[n], c);
                    if (mode == 2)
                        expected = (expected + border_reference_channel(1, u, v, 1, borders[n], c)) * 0.5f;
                    unsigned distance = abs((int)(expected + 0.5f) - pixels[pixel][c]);
                    if (distance > max_error)
                        max_error = distance;
                }
            }
            GLenum error = glGetError();
            printf("GL_BORDER_FILTER mode=%d color=%u pixels=16 max_error=%u gl_error=0x%x\n", mode, n,
                   max_error, error);
            unsigned tolerance = mode == 0 ? 0 : 1;
            failures += max_error > tolerance || error != GL_NO_ERROR;
        }
    }
    glUseProgram(0);
    glDeleteSamplers(2, samplers);
    glDeleteTextures(1, &texture);
    glActiveTexture(GL_TEXTURE0);
    glDeleteProgram(program);
    return failures ? 13 : 0;
}
#endif

static int opengl_readback(void) {
    EGLDisplay d = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, NULL);
    EGLint major, minor;
    if (!eglInitialize(d, &major, &minor)) {
        printf("eglInitialize %04x\n", eglGetError());
        return 1;
    }
#ifdef AGENTICOS_MESA_GLES_SMOKE
    const EGLenum api = EGL_OPENGL_ES_API;
    const EGLint renderable = AGENTICOS_MESA_GLES_SMOKE == 3 ? EGL_OPENGL_ES3_BIT : EGL_OPENGL_ES2_BIT;
    const EGLint context_attrs[] = {EGL_CONTEXT_CLIENT_VERSION, AGENTICOS_MESA_GLES_SMOKE, EGL_NONE};
#else
    const EGLenum api = EGL_OPENGL_API;
    const EGLint renderable = EGL_OPENGL_BIT;
    const EGLint *context_attrs = NULL;
#endif
    if (!eglBindAPI(api))
        return 2;
    EGLint attrs[] = {EGL_SURFACE_TYPE,
                      EGL_PBUFFER_BIT,
                      EGL_RENDERABLE_TYPE,
                      renderable,
                      EGL_RED_SIZE,
                      8,
                      EGL_GREEN_SIZE,
                      8,
                      EGL_BLUE_SIZE,
                      8,
                      EGL_ALPHA_SIZE,
                      8,
                      EGL_NONE};
    EGLConfig cfg;
    EGLint n;
#ifdef AGENTICOS_MESA_GLES_SMOKE
    for (int version = 2; version <= 3; ++version) {
        EGLint matches = 0;
        attrs[3] = version == 3 ? EGL_OPENGL_ES3_BIT : EGL_OPENGL_ES2_BIT;
        if (!eglChooseConfig(d, attrs, NULL, 0, &matches))
            return 3;
        printf("ES_CONFIG version=%d rgba8_pbuffer=%d\n", version, matches);
    }
    attrs[3] = renderable;
#endif
    if (!eglChooseConfig(d, attrs, &cfg, 1, &n) || !n) {
        eglTerminate(d);
        return 3;
    }
    EGLint size[] = {EGL_WIDTH, 4, EGL_HEIGHT, 4, EGL_NONE};
    EGLSurface surf = eglCreatePbufferSurface(d, cfg, size);
    EGLContext ctx = eglCreateContext(d, cfg, EGL_NO_CONTEXT, context_attrs);
    if (surf == EGL_NO_SURFACE || ctx == EGL_NO_CONTEXT || !eglMakeCurrent(d, surf, surf, ctx)) {
        printf("EGL context %04x\n", eglGetError());
        eglTerminate(d);
        return 4;
    }
    const char *renderer = (const char *)glGetString(GL_RENDERER);
    printf("EGL %d.%d OpenGL %s, %s\n", major, minor, (const char *)glGetString(GL_VERSION), renderer);
    if (!renderer || !strstr(renderer, "zink") || !strstr(renderer, "Apple"))
        return 5;
    glDisable(GL_DITHER);
    glClearColor(0, 1, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    unsigned char pixels[64];
    memset(pixels, 0, sizeof(pixels));
    glReadPixels(0, 0, 4, 4, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    for (unsigned j = 0; j < 16; j++)
        if (memcmp(pixels + j * 4, "\0\xff\0\xff", 4))
            return 6;
    if (glGetError() != GL_NO_ERROR)
        return 7;
#ifdef AGENTICOS_MESA_GLES_SMOKE
    puts("OpenGL ES GPU readback 16/16");
#else
    puts("OpenGL GPU readback 16/16");
#endif
    int status = shader_readback();
#ifdef AGENTICOS_MESA_BORDER_FILTER_SMOKE
    if (!status) status = border_filter_readback();
#endif
#if defined(AGENTICOS_MESA_CAPABILITY_SMOKE) || defined(AGENTICOS_MESA_FIXED_FUNCTION_SMOKE)
    if (!status)
        status = opengl_capabilities();
#endif
    eglMakeCurrent(d, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglDestroyContext(d, ctx);
    eglDestroySurface(d, surf);
    eglTerminate(d);
    return status;
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    int status = vulkan_readback();
    return status ? status : opengl_readback();
}
