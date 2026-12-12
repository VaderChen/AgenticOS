/* 由 Apple 使用者空間執行 ARM64 ELF，量測封包送出至 Linux WebView 接收後回覆的時間。
 * 在 apple-app 以 zig cc -target aarch64-linux-musl -DAGENTICOS_LINUX -static -O2
 * -I../build Scripts/web-receive-bench.c -o .build/web-receive.elf 編譯。
 * 使用 Scripts/mesa-smoke.py 指定 Mac App 與 ELF，輸出最後一欄是每次平均奈秒。 */
#undef NDEBUG
#include "../../linux/webview/client.c"
#include <assert.h>
#include <time.h>

static uint64_t now(void) { return 1000; }
const Hardware hal = {.millis = now};
uint64_t memory_pages(bool available) { (void)available; return 0; }
void desktop_invalidate(void) {}

static uint64_t nanoseconds(void) {
    struct timespec t;
    assert(clock_gettime(CLOCK_MONOTONIC, &t) == 0);
    return (uint64_t)t.tv_sec * 1000000000 + t.tv_nsec;
}

enum { WIDTH = 800, HEIGHT = 600, WARMUP = 2, SAMPLES = 40 };
static uint32_t patch[2][WEB_RAW_DELTA_MAX / 4];

static void measure(unsigned width, unsigned height, bool split, int fd) {
    const unsigned words = split ? (width + 2) * height : 1 + (height - 1) * WIDTH + width;
    struct WebPacket h = {WEB_FRAME | (split ? WEB_RAW_SPANS_FLAG : WEB_RAW_DELTA_FLAG),
                          WIDTH, HEIGHT, words * 4};
    assert(width && width <= WIDTH && height && height <= HEIGHT && web_valid_frame(&h));
    memset(front, 0, WIDTH * HEIGHT * sizeof *front);
    memset(patch, 0, sizeof patch);
    for (unsigned value = 0; value < 2; value++) {
        uint32_t *buf = patch[value];
        for (unsigned y = 0; y < height; y++) {
            unsigned at = split ? y * (width + 2) : 1 + y * WIDTH;
            if (split) {
                buf[at++] = y * WIDTH;
                buf[at++] = width;
            }
            for (unsigned x = 0; x < width; x++) buf[at + x] = value;
        }
    }
    uint64_t start = 0;
    for (unsigned i = 0; i < WARMUP + SAMPLES; i++) {
        if (i == WARMUP) start = nanoseconds();
        const unsigned value = !(i & 1);
        assert(write(fd, &h, sizeof h) == sizeof h);
        for (unsigned at = 0; at < h.bytes;) {
            ssize_t n = write(fd, (char *)patch[value] + at, h.bytes - at);
            assert(n > 0);
            at += n;
            assert(webview_poll_frame() == (at == h.bytes));
        }
        assert(front[0] == value && front[(height - 1) * WIDTH + width - 1] == value);
        struct WebPacket ack;
        assert(read(fd, &ack, sizeof ack) == sizeof ack && ack.type == WEB_ACK);
    }
    printf("AOS_WEB_RX %u %u %d %u %llu\n", width, height, split, h.bytes,
           (unsigned long long)(nanoseconds() - start) / SAMPLES);
}

int main(void) {
    int pair[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);
    assert(fcntl(pair[1], F_SETFL, O_NONBLOCK) == 0);
    channel = pair[0];
    frame_width = WIDTH;
    frame_height = HEIGHT;
    ready = attached = allow_raw_delta = allow_raw_spans = raw_base = frames_visible = true;
    front = calloc(WIDTH * HEIGHT, sizeof *front);
    assert(front);
    for (int i = 0; i < 4; i++) {
        bool split = i == 1 || i == 2;
        measure(2, 26, split, pair[1]);
        measure(20, 20, split, pair[1]);
    }
    close(pair[1]);
    webview_close();
    puts("AOS_WEB_RX_PASS");
    return 0;
}
