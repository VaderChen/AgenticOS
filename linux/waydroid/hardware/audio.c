// 由原廠音訊 HAL 處理路由與格式，將主要混音串流的 PCM 寫入專用通道。
// 沒有音訊裝置時仍以單調時鐘節流，避免影音播放器的音訊時間軸停住。
#include <hardware/audio.h>
#include <android/log.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include "sound.h"

struct audio_module HAL_MODULE_INFO_SYM;
static struct audio_module *base;
static __typeof__(((struct audio_hw_device *)0)->open_output_stream) open_output;
static __typeof__(((struct audio_hw_device *)0)->close_output_stream) close_output;
static struct audio_stream_out *owner;
static pthread_mutex_t gate = PTHREAD_MUTEX_INITIALIZER;
static unsigned channels, rate;
static uint64_t sent, played, deadline;
static struct timespec presentation;
static int port = -1;

static uint64_t nanos(struct timespec t) { return (uint64_t)t.tv_sec * 1000000000ULL + t.tv_nsec; }
static void disconnect(void) {
    if (port >= 0)
        close(port);
    port = -1;
}
static int standby(struct audio_stream *stream) {
    pthread_mutex_lock(&gate);
    if (port >= 0) {
        AudioBlock end = {PCM_V1, rate, channels, 0};
        sendAll(port, &end, sizeof end);
        disconnect();
    }
    deadline = 0;
    pthread_mutex_unlock(&gate);
    return 0;
}
static ssize_t output(struct audio_stream_out *stream, const void *data, size_t bytes) {
    if (!bytes)
        return 0;
    if (bytes > PCM_LIMIT || bytes % (channels * 2))
        return -EINVAL;
    pthread_mutex_lock(&gate);
    unsigned frames = bytes / (channels * 2);
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    uint64_t t = nanos(now);
    if (!deadline)
        port = open("/dev/aos-audio", O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (!deadline || deadline + 100000000ULL < t)
        deadline = t;
    deadline += (uint64_t)frames * 1000000000ULL / rate;
    unsigned queued = 0;
    if (port >= 0) {
        AudioBlock block = {PCM_V1, rate, channels, (uint32_t)bytes};
        AudioProgress reply;
        if (!sendAll(port, &block, sizeof block) || !sendAll(port, data, bytes) ||
            !recvAll(port, &reply, sizeof reply) || reply.magic != PCM_V1)
            disconnect();
        else
            queued = reply.queued;
    }
    clock_gettime(CLOCK_MONOTONIC, &now);
    if (nanos(now) < deadline)
        usleep((unsigned)((deadline - nanos(now)) / 1000));
    sent += frames;
    if (sent >= queued && sent - queued >= played)
        played = sent - queued;
    clock_gettime(CLOCK_MONOTONIC, &presentation);
    pthread_mutex_unlock(&gate);
    return bytes;
}
static int position(const struct audio_stream_out *s, uint64_t *frames, struct timespec *ts) {
    pthread_mutex_lock(&gate);
    *frames = played;
    *ts = presentation;
    pthread_mutex_unlock(&gate);
    return *frames ? 0 : -ENODATA;
}
static int rendered(const struct audio_stream_out *s, uint32_t *frames) {
    struct timespec t;
    uint64_t n;
    int rc = position(s, &n, &t);
    *frames = n;
    return rc;
}
static int open_stream(struct audio_hw_device *dev, audio_io_handle_t handle, audio_devices_t devices,
                       audio_output_flags_t flags, struct audio_config *config,
                       struct audio_stream_out **out, const char *addr) {
    int rc = open_output(dev, handle, devices, flags, config, out, addr);
    if (rc || !*out)
        return rc;
    struct audio_stream *s = &(*out)->common;
    unsigned n = audio_channel_count_from_out_mask(s->get_channels(s)), hz = s->get_sample_rate(s);
    if (n < 1 || n > 2 || hz < 8000 || hz > 96000 || s->get_format(s) != AUDIO_FORMAT_PCM_16_BIT)
        return 0;
    pthread_mutex_lock(&gate);
    if (!owner) {
        owner = *out;
        channels = n;
        rate = hz;
        sent = played = deadline = 0;
        owner->write = output;
        owner->get_presentation_position = position;
        owner->get_render_position = rendered;
        owner->common.standby = standby;
    }
    pthread_mutex_unlock(&gate);
    return 0;
}
static void close_stream(struct audio_hw_device *dev, struct audio_stream_out *out) {
    if (owner == out) {
        standby(&out->common);
        owner = NULL;
    }
    close_output(dev, out);
}
static int open_device(const hw_module_t *m, const char *name, hw_device_t **out) {
    int rc = base->common.methods->open(&base->common, name, out);
    if (rc)
        return rc;
    struct audio_hw_device *dev = (struct audio_hw_device *)*out;
    open_output = dev->open_output_stream;
    close_output = dev->close_output_stream;
    dev->open_output_stream = open_stream;
    dev->close_output_stream = close_stream;
    return 0;
}
static hw_module_methods_t methods = {.open = open_device};
__attribute__((constructor)) static void load(void) {
    void *lib = dlopen("/vendor/lib64/hw/audio.primary.original.so", RTLD_LOCAL | RTLD_NOW);
    if (!lib)
        return;
    base = dlsym(lib, HAL_MODULE_INFO_SYM_AS_STR);
    if (!base)
        return;
    HAL_MODULE_INFO_SYM = *base;
    HAL_MODULE_INFO_SYM.common.methods = &methods;
}
