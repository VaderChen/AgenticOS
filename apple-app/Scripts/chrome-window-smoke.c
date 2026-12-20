/* 客體內的 RFB 測試端點。可只取一個像素，或接收整個視窗的增量更新。 */
#include "../../linux/browser/tiles.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#define CHECK(expr) do { if (!(expr)) _exit(__LINE__); } while (0)

static int fd;

static uint8_t buffer[16384];
static unsigned long long received;
static bool refill(RfbInput *input, size_t minimum) {
    CHECK(minimum <= sizeof buffer);
    if (input->available) memmove(buffer, input->next, input->available);
    input->next = buffer;
    while (input->available < minimum) {
        ssize_t n = read(fd, buffer + input->available, sizeof buffer - input->available);
        CHECK(n > 0);
        input->available += n;
        received += n;
    }
    return true;
}
static RfbInput input = {.refill = refill};

static bool receive(void *out, size_t size) {
    uint8_t *p = out;
    while (size) {
        if (!input.available) refill(&input, 1);
        size_t take = size < input.available ? size : input.available;
        memcpy(p, input.next, take);
        input.next += take;
        input.available -= take;
        p += take;
        size -= take;
    }
    return true;
}

static void send_all(const uint8_t *data, size_t size) {
    while (size) {
        ssize_t n = write(fd, data, size);
        CHECK(n > 0);
        data += n;
        size -= n;
    }
}

static uint32_t be32(const uint8_t *p) {
    return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3];
}

enum { WIDTH = 960, HEIGHT = 520, X = 280, Y = 300 };
static unsigned long long pixels, rectangles, wire_bytes, tiles;

static uint32_t frame(int full) {
    static uint32_t canvas[WIDTH * HEIGHT];
    uint8_t data[12];
    unsigned long long start = received - input.available;
    bool sampled = false;
    receive(data, 4);
    CHECK(!data[0]);
    unsigned count = be32(data) & 65535;
    CHECK(full || count == 1);
    rectangles += count;
    for (unsigned i = 0; i < count; i++) {
        receive(data, 12);
        unsigned x = be32(data) >> 16, y = be32(data) & 65535;
        unsigned w = be32(data+4) >> 16, h = be32(data+4) & 65535;
        uint32_t encoding = be32(data+8);
        CHECK(w && h && x+w <= WIDTH && y+h <= HEIGHT);
        CHECK(full || (!encoding && x == X && y == Y && w == 1 && h == 1));
        pixels += w*h;
        uint32_t *out = canvas + y*WIDTH + x;
        if (encoding == 5) {
            CHECK(rfb_hextile(out, w, h, WIDTH, &input));
            ++tiles;
        } else if (encoding == 1) {
            receive(data, 4);
            unsigned sx = be32(data) >> 16, sy = be32(data) & 65535;
            CHECK(sx+w <= WIDTH && sy+h <= HEIGHT);
            for (unsigned j = 0; j < h; j++) {
                unsigned row = y > sy ? h-1-j : j;
                memmove(out + row*WIDTH, canvas + (sy+row)*WIDTH + sx, w*sizeof *out);
            }
        } else {
            CHECK(rfb_rectangle_into(encoding, out, w, h, WIDTH, receive));
        }
        sampled |= x <= X && X < x+w && y <= Y && Y < y+h;
    }
    wire_bytes += received - input.available - start;
    /* 其他區塊更新時，不能以殘留的顏色推進測試。 */
    return sampled ? canvas[Y*WIDTH + X] & 0xffffff : UINT32_MAX;
}

int main(int argc, char **argv) {
    int tabs = argc >= 2 && !strcmp(argv[1], "--tabs");
    unsigned rounds = tabs && argc >= 3 ? (unsigned)atoi(argv[2]) : 1;
    int desktop = tabs && argc == 4 && !strcmp(argv[3], "--full-frame");
    int full = desktop || (tabs && argc == 4 && !strcmp(argv[3], "--raw-frame"));
    int incremental = full || (tabs && argc == 4 && !strcmp(argv[3], "--incremental"));
    CHECK(rounds && rounds <= 30);
    struct sockaddr_un address = {.sun_family = AF_UNIX, .sun_path = "/tmp/test.rfb"};
    if (tabs) {
        fd = STDIN_FILENO;
    } else {
        fd = socket(AF_UNIX, SOCK_STREAM, 0);
        CHECK(fd >= 0 && !connect(fd, (struct sockaddr *)&address, sizeof address));
    }
    uint8_t data[1024];
    receive(data, 12);
    CHECK(!memcmp(data, "RFB 003.008\n", 12));
    send_all(data, 12);
    receive(data, 1);
    unsigned count = data[0];
    receive(data, count);
    CHECK(memchr(data, 1, count));
    send_all((uint8_t[]){1}, 1);
    receive(data, 4);
    CHECK(!be32(data));
    send_all((uint8_t[]){1}, 1);
    receive(data, 24);
    CHECK(be32(data) == (960u << 16 | 520u));
    const uint8_t format[] = {32, 24, 0, 1, 0, 255, 0, 255, 0, 255, 16, 8, 0};
    CHECK(!memcmp(data + 4, format, sizeof format));
    unsigned length = be32(data + 20);
    CHECK(length <= sizeof data);
    receive(data, length);
    const uint8_t raw[] = {2,0,0,1,0,0,0,0};
    uint8_t update[] = {3,0,X>>8,X&255,Y>>8,Y&255,0,1,0,1};
    if (full) {
        const uint8_t area[] = {0,0,0,0,WIDTH>>8,WIDTH&255,HEIGHT>>8,HEIGHT&255};
        memcpy(update+2, area, sizeof area);
    }
    const uint8_t click[] = {5,1,1,224,1,4,5,0,1,224,1,4};
    const uint8_t key[] = {4,1,0,0,0,0,0,97,4,0,0,0,0,0,0,97};
    /* 與桌面協商相同順序的像素編碼，不啟用剪貼簿與視窗大小等擴充。 */
    const uint8_t formats[] = {2,0,0,4, 0,0,0,1, 0,0,0,5, 0,0,0,2, 0,0,0,0};
    if (desktop) send_all(formats, sizeof formats);
    else send_all(raw, sizeof raw);
    unsigned stage = 0, previous = 0, completed = 0;
    for (;;) {
        send_all(update, sizeof update);
        uint32_t rgb = frame(full);
        if (!stage && rgb == 0xee3322) {
            stage++;
            send_all(click, sizeof click);
        } else if (stage == 1 && rgb == 0x06db7a) {
            stage++;
            send_all(key, sizeof key);
        } else if (stage == 2 && rgb == 0x7c49e6) {
            if (!tabs) return 0;
            if (++completed < rounds) {
                stage = 1;
                send_all(click, sizeof click);
            } else {
                const uint8_t open_tab[] = {4,1,0,0,0,0,0,98,4,0,0,0,0,0,0,98};
                send_all(open_tab, sizeof open_tab);
                stage++;
            }
        } else if (stage == 3 && rgb == 0xdb9b42) {
            /* 在 Chrome 自己的分頁列點回第一頁，確認先前的狀態仍在。 */
            const uint8_t first_tab[] = {5,1,0,96,0,20,5,0,0,96,0,20};
            send_all(first_tab, sizeof first_tab);
            stage++;
        } else if (stage == 4 && rgb == 0x7c49e6) {
            stage++;
        }
        if (tabs && stage != previous) {
            if (full) {
                fprintf(stderr, "AOS_RFB stage=%u rectangles=%llu hextile=%llu pixel_bytes=%llu wire_bytes=%llu\n",
                        stage, rectangles, tiles, pixels*4, wire_bytes);
                pixels = rectangles = tiles = wire_bytes = 0;
            }
            if (argc >= 3) {
                uint8_t event = (uint8_t)stage;
                CHECK(write(STDOUT_FILENO, &event, 1) == 1);
            } else {
                fprintf(stderr, "AOS_CHROME_TAB_STAGE %u %06x\n", stage, rgb);
            }
            if (stage == 5) return 0;
            previous = stage;
        }
        /* 與桌面相同，完整取樣一次後等顯示服務送出變更。 */
        if (incremental) update[1] = 1;
        else usleep(250000);
    }
}
