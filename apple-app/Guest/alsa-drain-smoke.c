#include <alsa/asoundlib.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <time.h>

#define STEP(call) do { int rc = (call); if (rc < 0) { fprintf(stderr, "%s: %s\n", #call, snd_strerror(rc)); return 1; } } while (0)

static double milliseconds(void) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return now.tv_sec * 1000.0 + now.tv_nsec / 1000000.0;
}

/* 驗證未到自動播放門檻的短音效可完整播畢，包括重試非阻塞 drain。 */
static int play(unsigned rate, unsigned frames, int nonblock) {
    snd_pcm_t *pcm = NULL;
    STEP(snd_pcm_open(&pcm, "hw:0,0", SND_PCM_STREAM_PLAYBACK, 0));
    STEP(snd_pcm_set_params(pcm, SND_PCM_FORMAT_S16_LE, SND_PCM_ACCESS_RW_INTERLEAVED, 1, rate, 1, 90000));
    snd_pcm_uframes_t capacity, period;
    STEP(snd_pcm_get_params(pcm, &capacity, &period));
    if (frames >= capacity) return 1;
    snd_pcm_sw_params_t *sw;
    snd_pcm_sw_params_alloca(&sw);
    STEP(snd_pcm_sw_params_current(pcm, sw));
    STEP(snd_pcm_sw_params_set_start_threshold(pcm, sw, capacity));
    STEP(snd_pcm_sw_params(pcm, sw));
    uint32_t hash = 2166136261u;
    int16_t samples[256];
    for (unsigned offset = 0; offset < frames;) {
        unsigned n = frames - offset < 256 ? frames - offset : 256;
        for (unsigned i = 0; i < n; ++i)
            samples[i] = (int16_t)((offset + i) % 65) - 32;
        for (size_t i = 0; i < n * sizeof(*samples); ++i)
            hash = (hash ^ ((const uint8_t *)samples)[i]) * 16777619u;
        if (snd_pcm_writei(pcm, samples, n) != (snd_pcm_sframes_t)n) return 1;
        offset += n;
    }
    if (snd_pcm_state(pcm) != SND_PCM_STATE_PREPARED) return 1;
    STEP(snd_pcm_nonblock(pcm, nonblock));
    const double start = milliseconds();
    int rc, retries = 0;
    while ((rc = snd_pcm_drain(pcm)) == -EAGAIN) {
        if (!nonblock || milliseconds() - start >= 2500) return 1;
        const struct timespec pause = {.tv_nsec = 2000000};
        nanosleep(&pause, NULL);
        ++retries;
    }
    const double elapsed = milliseconds() - start;
    STEP(rc);
    if (snd_pcm_state(pcm) != SND_PCM_STATE_SETUP || (nonblock && frames && !retries)) return 1;
    STEP(snd_pcm_close(pcm));
    printf("PCM_DRAIN_PASS rate=%u frames=%u ms=%.3f hash=%08x retries=%d\n",
           rate, frames, elapsed, hash, retries);
    return 0;
}

int main(void) {
    return play(48000, 0, 0) || play(8000, 80, 0) || play(16000, 160, 0) ||
           play(48000, 480, 0) || play(44100, 1024, 0) || play(48000, 2065, 1) ||
           play(48000, 3500, 0);
}
