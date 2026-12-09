#include "vkr_renderer.h"
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

enum { ring_count = 64 };

struct completion_state {
    struct completion_state *next;
    uint32_t context;
    int writer;
    bool notified;
    uint64_t retired[ring_count];
};

static pthread_mutex_t fence_lock = PTHREAD_MUTEX_INITIALIZER;
static struct completion_state *states;
static unsigned clients;

/* 由呼叫端持有 fence_lock。 */
static struct completion_state **find_state(uint32_t context) {
    struct completion_state **entry = &states;
    while (*entry && (*entry)->context != context)
        entry = &(*entry)->next;
    return entry;
}

static void report(enum virgl_log_level_flags level, const char *message, void *user) {
    (void)level;
    (void)user;
    fprintf(stderr, "%s\n", message);
}

static void complete(uint32_t context, uint32_t ring, uint64_t id) {
    pthread_mutex_lock(&fence_lock);
    struct completion_state *state = *find_state(context);
    if (state && ring < ring_count && id > state->retired[ring]) {
        state->retired[ring] = id;
        if (!state->notified) {
            ssize_t result;
            do {
                result = write(state->writer, "\1", 1);
            } while (result < 0 && errno == EINTR);
            state->notified = result == 1 || (result < 0 && errno == EAGAIN);
        }
    }
    pthread_mutex_unlock(&fence_lock);
}

/* Python 序列化 renderer 的建立與銷毀。通知管線由呼叫端持有。 */
int aos_venus_open(uint32_t id, int writer) {
    static const struct vkr_renderer_callbacks callbacks = {.debug_logger = report,
                                                            .retire_fence = complete};
    struct completion_state *state = calloc(1, sizeof(*state));
    if (!state)
        return 0;
    if (!clients &&
        !vkr_renderer_init(VKR_RENDERER_THREAD_SYNC | VKR_RENDERER_ASYNC_FENCE_CB, &callbacks)) {
        free(state);
        return 0;
    }
    if (!vkr_renderer_create_context(id, 4, 9, "AgenticOS")) {
        if (!clients)
            vkr_renderer_fini();
        free(state);
        return 0;
    }
    state->context = id;
    state->writer = writer;
    pthread_mutex_lock(&fence_lock);
    state->next = states;
    states = state;
    pthread_mutex_unlock(&fence_lock);
    clients++;
    return 1;
}

void aos_venus_close(uint32_t id) {
    vkr_renderer_destroy_context(id);
    pthread_mutex_lock(&fence_lock);
    struct completion_state **entry = find_state(id);
    struct completion_state *state = *entry;
    if (state)
        *entry = state->next;
    pthread_mutex_unlock(&fence_lock);
    free(state);
    if (!--clients)
        vkr_renderer_fini();
}

int aos_venus_submit_fence(uint32_t id, uint32_t ring, uint64_t token) {
    return vkr_renderer_submit_fence(id, 0, ring, token);
}

/* 呼叫端先清空管線。鎖內讀出水位後才允許下一筆通知。 */
void aos_venus_collect_fences(uint32_t id, uint64_t *retired) {
    pthread_mutex_lock(&fence_lock);
    struct completion_state *state = *find_state(id);
    if (state) {
        memcpy(retired, state->retired, sizeof(state->retired));
        state->notified = false;
    }
    pthread_mutex_unlock(&fence_lock);
}
