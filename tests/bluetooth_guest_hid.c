#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/if_alg.h>
#include <linux/input.h>
#include <linux/netlink.h>
#include <linux/uhid.h>
#include <poll.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

/* 向出貨核心要求 BlueZ 使用的演算法，包含按需建立的 CMAC 範本。 */
static bool crypto_available(const char *kind, const char *name) {
    struct sockaddr_alg addr = {.salg_family = AF_ALG};
    snprintf((char *)addr.salg_type, sizeof addr.salg_type, "%s", kind);
    snprintf((char *)addr.salg_name, sizeof addr.salg_name, "%s", name);
    int fd = socket(AF_ALG, SOCK_SEQPACKET, 0);
    if (fd < 0) return false;
    bool ok = bind(fd, (struct sockaddr *)&addr, sizeof addr) == 0;
    close(fd);
    return ok;
}

static int keyboard_input(void) {
    DIR *dir = opendir("/dev/input");
    if (!dir) return -1;
    int result = -1;
    struct dirent *entry;
    while ((entry = readdir(dir))) {
        if (strncmp(entry->d_name, "event", 5)) continue;
        int fd = openat(dirfd(dir), entry->d_name, O_RDONLY | O_NONBLOCK);
        if (fd < 0) continue;
        char name[100] = {0};
        struct input_id id;
        if (ioctl(fd, EVIOCGID, &id) == 0 && id.bustype == BUS_BLUETOOTH &&
            ioctl(fd, EVIOCGNAME(sizeof name), name) >= 0 && !strcmp(name, "AgenticOS HID QA")) {
            result = fd;
            break;
        }
        close(fd);
    }
    closedir(dir);
    return result;
}

static bool key_transition(int hid, int input, bool down) {
    struct uhid_event report = {.type = UHID_INPUT2};
    report.u.input2.size = 1;
    report.u.input2.data[0] = down ? 4 : 0; /* HID Keyboard a/A */
    if (write(hid, &report, sizeof report) != sizeof report) { perror("HID 報告"); return false; }
    struct pollfd wait = {.fd = input, .events = POLLIN};
    for (int step = 0; step < 10; ++step) {
        int rc = poll(&wait, 1, 300);
        if (rc < 0) { perror("等候按鍵"); return false; }
        if (!rc) continue;
        struct input_event events[16];
        ssize_t bytes = read(input, events, sizeof events);
        for (ssize_t i = 0; bytes > 0 && i < bytes / (ssize_t)sizeof *events; ++i)
            if (events[i].type == EV_KEY && events[i].code == KEY_A && events[i].value == down) return true;
    }
    fprintf(stderr, "等候按鍵%s逾時\n", down ? "按下" : "放開");
    return false;
}

static bool keyboard_opened(int hid) {
    struct pollfd wait = {.fd = hid, .events = POLLIN};
    for (int i = 0; i < 16 && poll(&wait, 1, 3000) > 0; ++i) {
        struct uhid_event notice = {0};
        if (read(hid, &notice, sizeof notice) < (ssize_t)sizeof notice.type) break;
        if (notice.type == UHID_OPEN) return true;
    }
    return false;
}

/* evdev 的裝置節點可能早於 HID 驅動完成 probe；以核心的 bind 事件為準。 */
static bool keyboard_bound(int events) {
    struct pollfd wait = {.fd = events, .events = POLLIN};
    while (poll(&wait, 1, 3000) > 0) {
        char msg[4097];
        ssize_t n = recv(events, msg, sizeof msg - 1, 0);
        if (n <= 0) return false;
        msg[n] = '\0';
        const char prefix[] = "bind@/devices/virtual/misc/uhid/";
        if (strncmp(msg, prefix, sizeof prefix - 1)) continue;
        for (char *field = msg; field < msg + n; field += strlen(field) + 1)
            if (!strcmp(field, "SUBSYSTEM=hid")) return true;
    }
    return false;
}

int main(void) {
    if (!crypto_available("skcipher", "ecb(aes)") || !crypto_available("hash", "cmac(aes)")) {
        perror("藍牙加密演算法");
        return 1;
    }
    static const unsigned char keyboard[] = {
        0x05,0x01, 0x09,0x06, 0xa1,0x01, 0x05,0x07, 0x19,0x00, 0x29,0x65,
        0x15,0x00, 0x25,0x65, 0x75,0x08, 0x95,0x01, 0x81,0x00, 0xc0
    };
    int hid = open("/dev/uhid", O_RDWR | O_CLOEXEC);
    if (hid < 0) return 2;
    int events = socket(AF_NETLINK, SOCK_DGRAM | SOCK_CLOEXEC, NETLINK_KOBJECT_UEVENT);
    struct sockaddr_nl groups = {.nl_family = AF_NETLINK, .nl_groups = 1};
    if (events < 0 || bind(events, (struct sockaddr *)&groups, sizeof groups) < 0) return 2;
    struct uhid_event create = {.type = UHID_CREATE2};
    memcpy(create.u.create2.name, "AgenticOS HID QA", sizeof "AgenticOS HID QA");
    create.u.create2.bus = BUS_BLUETOOTH;
    create.u.create2.rd_size = sizeof keyboard;
    memcpy(create.u.create2.rd_data, keyboard, sizeof keyboard);
    if (write(hid, &create, sizeof create) != sizeof create) return 3;
    int input = -1;
    for (int i = 0; i < 100 && (input = keyboard_input()) < 0; ++i) usleep(50000);
    if (input < 0) fputs("核心未註冊測試鍵盤輸入節點\n", stderr);
    bool ok = input >= 0 && keyboard_bound(events) && keyboard_opened(hid) &&
              key_transition(hid, input, true) && key_transition(hid, input, false);
    close(events);
    if (input >= 0) close(input);
    close(hid);
    if (!ok) fputs("未收到藍牙鍵盤按下與放開事件\n", stderr);
    return ok ? 0 : 4;
}
