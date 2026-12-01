#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <linux/reboot.h>
#include <locale.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <wchar.h>

struct screen {
    struct fb_var_screeninfo v;
    struct fb_fix_screeninfo f;
    uint8_t *pixels;
    const uint8_t *font;
    unsigned bytes;
    unsigned rotation, width, height;
};

static volatile sig_atomic_t redraw;
static void request_redraw(int sig) { (void)sig; redraw = 1; }

static int angle_from(const char *file, int fallback) {
    FILE *f = fopen(file, "r");
    if (!f) return fallback;
    int value = -1;
    int valid = fscanf(f, "%d", &value) == 1 && value >= 0 && value <= 270 && value % 90 == 0;
    fclose(f);
    return valid ? value : fallback;
}

static void backlight(void) {
    const char *base = "/sys/class/leds/lcd-backlight/";
    char path[128];
    unsigned max = 0;
    snprintf(path, sizeof(path), "%smax_brightness", base);
    FILE *f = fopen(path, "r");
    if (!f) return;
    int ok = fscanf(f, "%u", &max);
    fclose(f);
    if (ok != 1 || !max || max > 65535) return;
    snprintf(path, sizeof(path), "%sbrightness", base);
    f = fopen(path, "w");
    if (f) { fprintf(f, "%u\n", (max * 57 + 50) / 100); fclose(f); }
}

static unsigned channel(unsigned value, struct fb_bitfield field) {
    if (!field.length || field.length > 8 || field.offset >= 32) return 0;
    return (value >> (8 - field.length)) << field.offset;
}

static void pixel(struct screen *s, unsigned x, unsigned y, uint32_t rgb) {
    if (x >= s->width || y >= s->height) return;
    unsigned px = x, py = y;
    switch (s->rotation) {
        case 90:  px = s->v.xres - 1 - y; py = x; break;
        case 180: px = s->v.xres - 1 - x; py = s->v.yres - 1 - y; break;
        case 270: px = y; py = s->v.yres - 1 - x; break;
    }
    size_t offset = (size_t)(py + s->v.yoffset) * s->f.line_length + (size_t)(px + s->v.xoffset) * s->bytes;
    if (offset + s->bytes <= s->f.smem_len) memcpy(s->pixels + offset, &rgb, s->bytes);
}

static void line(struct screen *s, const char *text, unsigned y, unsigned scale, uint32_t rgb) {
    unsigned x = s->width / 13;
    mbstate_t state = {0};
    while (*text) {
        wchar_t ch;
        size_t used = mbrtowc(&ch, text, MB_CUR_MAX, &state);
        if (used == 0 || used > MB_CUR_MAX || (uint32_t)ch > 65535) break;
        text += used;
        unsigned width = ch < 128 ? 8 : 16;
        const uint8_t *glyph = s->font + (unsigned)ch * 32;
        for (unsigned row = 0; row < 16; ++row) {
            for (unsigned col = 0; col < width; ++col) {
                if (!(glyph[row*2 + col/8] & (0x80u >> (col%8)))) continue;
                for (unsigned dy=0; dy<scale; ++dy)
                    for (unsigned dx=0; dx<scale; ++dx) pixel(s,x+col*scale+dx,y+row*scale+dy,rgb);
            }
        }
        x += width * scale;
    }
}

static int paint(struct screen *s, int fd) {
    s->rotation = (unsigned)angle_from("/run/tablet-angle", angle_from("/etc/tablet-rotation", 0));
    s->width = s->rotation % 180 ? s->v.yres : s->v.xres;
    s->height = s->rotation % 180 ? s->v.xres : s->v.yres;
    memset(s->pixels, 0, s->f.smem_len);
    uint32_t white = channel(245,s->v.red)|channel(245,s->v.green)|channel(245,s->v.blue);
    uint32_t teal = channel(75,s->v.red)|channel(202,s->v.green)|channel(180,s->v.blue);
    unsigned zoom = s->width >= 900 ? 3 : 2;
    unsigned top = s->height / 4;
    line(s,"Alpine Linux",top,zoom*2,white);
    line(s,"Lenovo Tab P10  /  ARM64",top+zoom*48,zoom,teal);
    line(s,"USB serial console",top+zoom*84,zoom,white);
    line(s,"可透過 USB 連接主控台",top+zoom*108,zoom,white);
    s->v.activate = FB_ACTIVATE_NOW | FB_ACTIVATE_FORCE;
    if (ioctl(fd, FBIOPAN_DISPLAY, &s->v) < 0) { perror("FBIOPAN_DISPLAY"); return 1; }
    FILE *status = fopen("/run/tablet-display", "w");
    if (status) {
        fprintf(status, "pid=%ld rotation=%u width=%u height=%u\n", (long)getpid(), s->rotation, s->width, s->height);
        fclose(status);
    }
    return 0;
}

static int display(void) {
    struct screen s = {0};
    int fd = open("/dev/fb0", O_RDWR);
    if (fd < 0) fd = open("/dev/graphics/fb0", O_RDWR);
    if (fd < 0 || ioctl(fd,FBIOGET_VSCREENINFO,&s.v) || ioctl(fd,FBIOGET_FSCREENINFO,&s.f)) return 1;
    s.bytes = (s.v.bits_per_pixel+7)/8;
    if (s.bytes < 2 || s.bytes > 4 || !s.v.xres || !s.v.yres || s.f.smem_len == 0) return 1;
    int fontfd = open("/usr/share/tablet/font.bin",O_RDONLY);
    if (fontfd < 0) return 1;
    s.font = mmap(NULL,65536*32,PROT_READ,MAP_PRIVATE,fontfd,0);
    close(fontfd);
    s.pixels = mmap(NULL,s.f.smem_len,PROT_READ|PROT_WRITE,MAP_SHARED,fd,0);
    if (s.font == MAP_FAILED || s.pixels == MAP_FAILED) return 1;
    if (ioctl(fd, FBIOBLANK, FB_BLANK_UNBLANK) < 0) return 1;
    setlocale(LC_CTYPE,"C.UTF-8");
    sigset_t block, previous;
    sigemptyset(&block);
    sigaddset(&block, SIGHUP);
    sigprocmask(SIG_BLOCK, &block, &previous);
    struct sigaction action = {.sa_handler = request_redraw};
    sigemptyset(&action.sa_mask);
    sigaction(SIGHUP, &action, NULL);
    sigdelset(&previous, SIGHUP);
    redraw = 1;
    for (;;) {
        if (redraw) {
            redraw = 0;
            if (paint(&s, fd)) return 1;
            backlight();
        }
        // 此面板會在最後一個 framebuffer 描述符關閉時切斷背光。
        sigsuspend(&previous);
    }
}

int main(int argc, char **argv) {
    if (argc == 2 && !strcmp(argv[1],"display")) return display();
    if (argc == 2 && !strcmp(argv[1],"bootloader")) {
        sync();
        syscall(SYS_reboot, LINUX_REBOOT_MAGIC1, LINUX_REBOOT_MAGIC2, LINUX_REBOOT_CMD_RESTART2, "bootloader");
        perror("reboot");
    }
    return 1;
}
