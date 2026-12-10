#define _GNU_SOURCE
#include <alsa/asoundlib.h>
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#define STEP(expr) do { int rc = (expr); if (rc < 0) { fprintf(stderr, "%s: %s (%d)\n", #expr, snd_strerror(rc), rc); return 1; } } while (0)
#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "PCM_MMAP_FAIL %s\n", #expr); return 1; } } while (0)

static int test_stream(bool capture, unsigned rate, unsigned channels) {
    snd_pcm_t *pcm = NULL;
    const snd_pcm_stream_t direction = capture ? SND_PCM_STREAM_CAPTURE : SND_PCM_STREAM_PLAYBACK;
    STEP(snd_pcm_open(&pcm, "hw:0,0", direction, 0));
    STEP(snd_pcm_set_params(pcm, SND_PCM_FORMAT_S16_LE, SND_PCM_ACCESS_MMAP_INTERLEAVED,
                            channels, rate, 1, 90000));
    snd_pcm_uframes_t capacity, period;
    STEP(snd_pcm_get_params(pcm, &capacity, &period));
    CHECK(capacity > period && period > 0);
    const snd_pcm_uframes_t target = capacity * 3;
    snd_pcm_uframes_t total = 0;
    unsigned peak = 0;
    uint64_t amplitude = 0;
    int capture_path = capture ? open("/tmp/mic-mmap.raw", O_CREAT | O_TRUNC | O_WRONLY, 0600) : -1;
    if (capture) {
        CHECK(capture_path >= 0);
        STEP(snd_pcm_start(pcm));
    }
    struct pollfd descriptor;
    CHECK(snd_pcm_poll_descriptors(pcm, &descriptor, 1) == 1);
    const size_t bytes = capacity * channels * sizeof(int16_t);
    const int16_t *alias = mmap(NULL, bytes, PROT_READ, MAP_SHARED, descriptor.fd, 0);
    CHECK(alias != MAP_FAILED);
    bool running = capture;
    while (total < target) {
        snd_pcm_sframes_t avail = snd_pcm_avail_update(pcm);
        STEP(avail);
        if (!avail) {
            CHECK(snd_pcm_wait(pcm, 2000) > 0);
            continue;
        }
        const snd_pcm_channel_area_t *areas;
        snd_pcm_uframes_t offset, frames = period;
        STEP(snd_pcm_mmap_begin(pcm, &areas, &offset, &frames));
        CHECK(frames && offset == total % capacity);
        CHECK(areas[0].first == 0 && areas[0].step == channels * 16);
        for (unsigned channel = 1; channel < channels; channel++) {
            CHECK(areas[channel].addr == areas[0].addr &&
                  areas[channel].first == channel * 16 && areas[channel].step == channels * 16);
        }
        if (frames > target - total) frames = target - total;
        int16_t *data = (int16_t *)areas[0].addr + offset * channels;
        for (snd_pcm_uframes_t i = 0; i < frames * channels; i++) {
            if (!capture)
                data[i] = (total * channels + i) % 80 < 40 ? 1200 : -1200;
            unsigned value = data[i] < 0 ? -data[i] : data[i];
            if (value > peak) peak = value;
            amplitude += value;
        }
        CHECK(memcmp(alias + offset * channels, data, frames * channels * sizeof(*data)) == 0);
        if (capture) {
            size_t length = frames * channels * sizeof(*data);
            CHECK(write(capture_path, data, length) == (ssize_t)length);
        }
        CHECK(snd_pcm_mmap_commit(pcm, offset, frames) == (snd_pcm_sframes_t)frames);
        total += frames;
        if (!running && total >= 2 * period) {
            STEP(snd_pcm_start(pcm));
            running = true;
        }
    }
    if (capture) {
        STEP(close(capture_path));
        STEP(snd_pcm_drop(pcm));
    } else {
        STEP(snd_pcm_drain(pcm));
    }
    const int16_t saved = alias[0];
    STEP(snd_pcm_close(pcm));
    // 關閉 PCM 描述符後，尚未解除的共用映射仍必須可讀。
    CHECK(alias[0] == saved && munmap((void *)alias, bytes) == 0);
    CHECK(peak > 0);
    printf("PCM_MMAP_%s_PASS frames=%lu rate=%u channels=%u peak=%u sum=%llu\n",
           capture ? "CAPTURE" : "PLAYBACK", total, rate, channels, peak, (unsigned long long)amplitude);
    return 0;
}

int main(int argc, char **argv) {
    if (argc > 1 && strcmp(argv[1], "capture") == 0) return test_stream(true, 48000, 1);
    return test_stream(false, 48000, 2) || test_stream(false, 44100, 1);
}
