#!/bin/sh
# 連結 Mac App 建置的原生物件，用一次性磁碟驗證開機、通知與滑鼠輸入。
set -eu
obj=$(cd "${1:?請提供 Xcode Objects-normal/arm64 目錄}" && pwd)
cd "$(dirname "$0")/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/aos-wakeup.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
cat >"$work/check.c" <<'C'
#include "DesktopBridge.h"
#include <assert.h>
#include <dispatch/dispatch.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static dispatch_semaphore_t signal_frame;
static void wake(void) { dispatch_semaphore_signal(signal_frame); }
static uint32_t pixels[AOS_DESKTOP_WIDTH*AOS_DESKTOP_HEIGHT];
static char payload[AOS_FRAME_LIMIT+1];

int main(int argc, char **argv) {
    assert(argc == 2);
    FILE *volume = fopen(argv[1], "wbx");
    const char header[] = "AgenticFS-v1";
    assert(volume && fwrite(header, sizeof header, 1, volume) == 1);
    assert(!fflush(volume) && !ftruncate(fileno(volume), 2<<20) && !fclose(volume));
    signal_frame = dispatch_semaphore_create(0);
    aos_desktop_observe(wake);
    assert(!aos_desktop_start(argv[1]));
    uint64_t displayed = 0;
    unsigned frames = 0;
    bool ready = false;
    for (int i=0; i<180; ++i) {
        assert(!dispatch_semaphore_wait(signal_frame, dispatch_time(DISPATCH_TIME_NOW, 5*NSEC_PER_SEC)));
        int type;
        while ((type = aos_desktop_receive(payload, sizeof payload))) {
            if (type == '^' && !strcmp(payload, "desktop-ready")) ready = true;
        }
        size_t top, bottom;
        uint64_t latest = aos_desktop_sync_pixels(pixels, displayed, &top, &bottom);
        if (latest != displayed) {
            assert(top < bottom && bottom <= AOS_DESKTOP_HEIGHT);
            ++frames;
        }
        displayed = latest;
        aos_desktop_acknowledge(displayed);
        if (!ready) continue;
        assert(frames > 1);
        if (!aos_desktop_pointer(11, 7, false)) return 1;
        for (unsigned j=0; j<10; ++j) {
            assert(!dispatch_semaphore_wait(signal_frame, dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC)));
            latest = aos_desktop_sync_pixels(pixels, displayed, &top, &bottom);
            // 同時有背景動畫時，仍須驗證新位置游標的邊線與內部像素。
            const uint32_t *row = pixels + (7+8)*AOS_DESKTOP_WIDTH + 11;
            if (latest != displayed && top <= 7 && bottom >= 7+16 &&
                row[0] == row[4] && row[1] == row[2] && row[2] == row[3] && row[0] != row[1]) {
                printf("原生桌面開機收到 %u 幀，游標喚醒更新列 [%zu, %zu)\n",frames,top,bottom);
                return 0;
            }
            displayed = latest;
            aos_desktop_acknowledge(displayed);
        }
        break;
    }
    return 1;
}
C
set -- "$obj"/Assets-*.o
for unit in DesktopBridge CoreRuntime apps boot-splash console damage filesystem math-layout md-parser orb-raster richtext scheduler system voice-orb; do
    set -- "$@" "$obj/$unit.o"
done
clang -O2 -INative "$work/check.c" "$@" -Wl,-dead_strip -o "$work/check"
"$work/check" "$work/volume"
