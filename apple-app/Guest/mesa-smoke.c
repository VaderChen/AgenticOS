/* 從 Linux 客體驗證驅動身分及 GPU 寫入，再讀回所有測試像素。 */
#include <EGL/egl.h>
#include <EGL/eglext.h>
#define GL_GLEXT_PROTOTYPES 1
#include <GL/gl.h>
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

static int vulkan_readback(void) {
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
                             .pApplicationName = "AgenticOS",
                             .apiVersion = VK_API_VERSION_1_1};
    VkInstanceCreateInfo info = {.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
                                 .pApplicationInfo = &app};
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
    CHECK(vkCreateDevice(gpu, &di, NULL, &dev));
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

static int shader_readback(void) {
    const GLenum stages[] = {GL_VERTEX_SHADER, GL_FRAGMENT_SHADER};
    const char *sources[] = {
        "#version 120\nattribute vec2 position;void main(){gl_Position=vec4(position,0.0,1.0);}",
        "#version 120\nvoid main(){gl_FragColor=gl_FragCoord.x<2.0?vec4(1,0,0,1):vec4(0,0,1,1);}"};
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
            return 8;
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
        return 9;
    }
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
    puts("GLSL GPU readback 16/16");
    return 0;
}

static int opengl_readback(void) {
    EGLDisplay d = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, NULL);
    EGLint major, minor;
    if (!eglInitialize(d, &major, &minor)) {
        printf("eglInitialize %04x\n", eglGetError());
        return 1;
    }
    if (!eglBindAPI(EGL_OPENGL_API))
        return 2;
    EGLint attrs[] = {EGL_SURFACE_TYPE,
                      EGL_PBUFFER_BIT,
                      EGL_RENDERABLE_TYPE,
                      EGL_OPENGL_BIT,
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
    if (!eglChooseConfig(d, attrs, &cfg, 1, &n) || !n)
        return 3;
    EGLint size[] = {EGL_WIDTH, 4, EGL_HEIGHT, 4, EGL_NONE};
    EGLSurface surf = eglCreatePbufferSurface(d, cfg, size);
    EGLContext ctx = eglCreateContext(d, cfg, EGL_NO_CONTEXT, NULL);
    if (!eglMakeCurrent(d, surf, surf, ctx)) {
        printf("eglMakeCurrent %04x\n", eglGetError());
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
    puts("OpenGL GPU readback 16/16");
    int status = shader_readback();
    eglMakeCurrent(d, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglDestroyContext(d, ctx);
    eglDestroySurface(d, surf);
    eglTerminate(d);
    return status;
}

int main(void) {
    int status = vulkan_readback();
    return status ? status : opengl_readback();
}
