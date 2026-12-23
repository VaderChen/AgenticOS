// 沿用桌面的 GuestAudio 輸出。無錄音功能，不開網路埠。
#include "../../../apple-app/Native/GuestAudio.m"
#include "sound.h"
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>

int main(void) {
    signal(SIGPIPE, SIG_IGN);
    int wake = open("/dev/null", O_WRONLY | O_CLOEXEC);
    GuestAudio *queue = NULL;
    unsigned hz = 0, channels = 0;
    uint64_t total = 0;
    AudioBlock h;
    int16_t pcm[PCM_LIMIT / 2];
    while (read(0, &h, 1) == 1 && recvAll(0, (uint8_t *)&h + 1, sizeof h - 1)) {
        if (h.magic != PCM_V1 || !h.channels || h.channels > 2 || h.rate < 8000 || h.rate > 96000 ||
            h.bytes > PCM_LIMIT || h.bytes % (h.channels * 2))
            break;
        if (!h.bytes || hz != h.rate || channels != h.channels) {
            if (queue)
                aos_audio_close(queue);
            queue = NULL;
            hz = 0;
            if (!h.bytes)
                continue;
            hz = h.rate;
            channels = h.channels;
            queue = aos_audio_open(hz, channels, hz / 100, hz / 12, wake, false, NULL, NULL);
            fprintf(stderr, "AOS_AUDIO rate=%u channels=%u device=%d\n", hz, channels, queue != NULL);
            if (queue)
                aos_audio_set_volume(queue, 40);
        }
        if (!recvAll(0, pcm, h.bytes))
            break;
        AudioProgress progress = {PCM_V1, 0};
        if (queue) {
            uint64_t counters[2];
            aos_audio_status(queue, counters);
            unsigned frames = h.bytes / (channels * 2);
            unsigned written = aos_audio_write(queue, pcm, frames);
            if (!counters[0] && aos_audio_start(queue))
                break;
            // 回壓時等候 AudioQueue 消耗已經送出的樣本，不能把未寫入的尾段算作播放完畢。
            for (unsigned retry = 0; written < frames && retry < 250; retry++) {
                usleep(2000);
                if (aos_audio_status(queue, counters) < 0)
                    break;
                written += aos_audio_write(queue, pcm + written * channels, frames - written);
            }
            if (written != frames || aos_audio_status(queue, counters) < 0)
                break;
            progress.queued = counters[0] - counters[1];
            total += written;
            if (total % hz < written)
                fprintf(stderr, "AOS_AUDIO played=%llu queued=%u\n", total - progress.queued,
                        progress.queued);
        }
        if (!sendAll(0, &progress, sizeof progress))
            break;
    }
    if (queue)
        aos_audio_close(queue);
    close(wake);
}
