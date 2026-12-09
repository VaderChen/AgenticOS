#include "vkr_renderer.h"
#include <pthread.h>
#include <stdio.h>
#include <time.h>

/* Python 端序列化 renderer 操作。GPU 的完成回呼由原生背景執行緒送達。 */
static pthread_mutex_t fence_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t fence_changed = PTHREAD_COND_INITIALIZER;
static uint64_t pending, retired;
static unsigned clients;

static void report(enum virgl_log_level_flags level, const char *message, void *user) {
    (void)level;
    (void)user;
    fprintf(stderr, "%s\n", message);
}

static void complete(uint32_t context, uint32_t ring, uint64_t id) {
    (void)context;
    (void)ring;
    pthread_mutex_lock(&fence_lock);
    if (id == pending) {
        retired = id;
        pthread_cond_broadcast(&fence_changed);
    }
    pthread_mutex_unlock(&fence_lock);
}

int aos_venus_open(uint32_t id) {
    static const struct vkr_renderer_callbacks callbacks = {.debug_logger = report,
                                                            .retire_fence = complete};
    if (!clients &&
        !vkr_renderer_init(VKR_RENDERER_THREAD_SYNC | VKR_RENDERER_ASYNC_FENCE_CB, &callbacks))
        return 0;
    if (!vkr_renderer_create_context(id, 4, 9, "AgenticOS")) {
        if (!clients)
            vkr_renderer_fini();
        return 0;
    }
    clients++;
    return 1;
}

void aos_venus_close(uint32_t id) {
    vkr_renderer_destroy_context(id);
    if (!--clients)
        vkr_renderer_fini();
}

int aos_venus_finish(uint32_t id, uint32_t ring) {
    pthread_mutex_lock(&fence_lock);
    uint64_t token = ++pending;
    pthread_mutex_unlock(&fence_lock);
    if (!vkr_renderer_submit_fence(id, 0, ring, token))
        return 0;
    struct timespec deadline;
    clock_gettime(CLOCK_REALTIME, &deadline);
    deadline.tv_sec += 10;
    pthread_mutex_lock(&fence_lock);
    while (retired != token && !pthread_cond_timedwait(&fence_changed, &fence_lock, &deadline)) {
    }
    int ready = retired == token;
    pthread_mutex_unlock(&fence_lock);
    return ready;
}
