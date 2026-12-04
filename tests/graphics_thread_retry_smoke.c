/* 注入暫時的執行緒資源不足，驗證桌面可繼續更新並恢復專用 Vulkan 管線。 */
#define _POSIX_C_SOURCE 200809L
#undef NDEBUG
#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <time.h>

static int mock_create(pthread_t *, const pthread_attr_t *, void *(*)(void *), void *);
#define pthread_create mock_create
#include "../linux/graphics/gpu.c"
#undef pthread_create

static unsigned pending_failures, starts;

static int mock_create(pthread_t *handle, const pthread_attr_t *attr,
                       void *(*entry)(void *), void *context) {
    if (entry == build_double) {
        ++starts;
        if (pending_failures) {
            --pending_failures;
            return EAGAIN;
        }
    }
    return pthread_create(handle, attr, entry, context);
}

int main(void) {
    struct Gpu *gpu = gpu_open(true);
    assert(gpu);
    printf("Vulkan %s\n", gpu_name(gpu));

    const struct FrameSpec frame = {.sw=2,.sh=2,.dw=4,.dh=4,.rotation=90,
        .format={264,136,8,392},.x=1,.y=1,.w=2,.h=2};
    struct FrameSpec ordinary = frame;
    ordinary.dw = 3;
    const uint32_t source[] = {0, 0x101010, 0x808080, 0xfefefe};
    const uint32_t expected[] = {0xff797979, 0xff2b2b2b, 0xffaaaaaa, 0xff414141};
    uint32_t output[4];

    pending_failures = 2;
    for (unsigned round = 1; round <= 2; ++round) {
        assert(gpu_compose(gpu, &frame, source, output));
        assert(!memcmp(output, expected, sizeof output));
        assert(starts == round && !gpu->active_double && !gpu->join_double &&
               !gpu->double_cache[1].height && gpu->double_retry_frames == 30);
        assert(gpu_compose(gpu, &ordinary, source, output) && gpu->double_retry_frames == 30);
        for (unsigned i = 0; i < 29; ++i) {
            assert(gpu_compose(gpu, &frame, source, output));
            assert(!memcmp(output, expected, sizeof output));
            assert(starts == round && !gpu->active_double && !gpu->join_double);
        }
    }

    assert(gpu_compose(gpu, &frame, source, output));
    assert(!memcmp(output, expected, sizeof output) && starts == 3 && gpu->join_double);
    const struct timespec poll = {.tv_nsec = 1000000};
    for (unsigned i = 0; gpu_idle(gpu) && i < 10000; ++i) nanosleep(&poll, NULL);
    assert(gpu->active_double == &gpu->double_cache[1] && gpu->active_double->handle);
    for (unsigned i = 0; i < 7; ++i) {
        assert(gpu_compose(gpu, &frame, source, output));
        assert(!memcmp(output, expected, sizeof output) && starts == 3);
    }
    gpu_close(gpu);
    puts("兩次 EAGAIN 後仍可呈現，重試間隔正確，專用管線恢復後像素一致");
}
