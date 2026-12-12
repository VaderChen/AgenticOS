/* 客體內的 RFB 測試端點。只讀一個像素，並將游標留在取樣點之外。 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#define CHECK(expr) do { if (!(expr)) _exit(__LINE__); } while (0)

static int fd;

static void receive(void *buffer, size_t size) {
    uint8_t *data = buffer;
    while (size) {
        ssize_t n = read(fd, data, size);
        CHECK(n > 0);
        data += n;
        size -= n;
    }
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

int main(int argc, char **argv) {
    int tabs = argc >= 2 && !strcmp(argv[1], "--tabs");
    unsigned rounds = tabs && argc == 3 ? (unsigned)atoi(argv[2]) : 1;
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
    const uint8_t update[] = {3,0,1,24,1,44,0,1,0,1};
    const uint8_t click[] = {5,1,1,224,1,4,5,0,1,224,1,4};
    const uint8_t key[] = {4,1,0,0,0,0,0,97,4,0,0,0,0,0,0,97};
    send_all(raw, sizeof raw);
    unsigned stage = 0, previous = 0, completed = 0;
    for (;;) {
        send_all(update, sizeof update);
        receive(data, 16);
        CHECK(!data[0] && data[2] == 0 && data[3] == 1);
        CHECK(!memcmp(data + 4, update + 2, 8) && !be32(data + 12));
        receive(data, 4);
        uint32_t rgb = data[0] | data[1] << 8 | data[2] << 16;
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
            if (argc == 3) {
                uint8_t event = (uint8_t)stage;
                CHECK(write(STDOUT_FILENO, &event, 1) == 1);
            } else {
                fprintf(stderr, "AOS_CHROME_TAB_STAGE %u %06x\n", stage, rgb);
            }
            if (stage == 5) return 0;
            previous = stage;
        }
        usleep(250000);
    }
}
