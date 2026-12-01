/* UEFI 的 64 位元原生 ABI。韌體服務只在移交控制權前使用。 */
#include "../kernel/kernel.h"
typedef uint64_t Status;
typedef struct {
    uint32_t a;
    uint16_t b, c;
    uint8_t d[8];
} Guid;
typedef struct {
    uint32_t version, width, height, format, mask[4], stride;
} ModeInfo;
typedef struct {
    uint32_t count, current;
    ModeInfo *info;
    size_t info_size;
    uint64_t address;
    size_t bytes;
} Mode;
typedef struct Gop {
    Status (*query)(struct Gop *, uint32_t, size_t *, ModeInfo **);
    Status (*set)(struct Gop *, uint32_t);
    void *blt;
    Mode *mode;
} Gop;
typedef struct {
    uint8_t header[24];
    void *tpl[2], *allocate_pages, *free_pages;
    Status (*map)(size_t *, void *, size_t *, size_t *, uint32_t *);
    Status (*allocate)(uint32_t, size_t, void **);
    Status (*release)(void *);
    void *services7_25[19];
    Status (*leave)(void *, size_t);
    void *services27_28[2];
    Status (*watchdog)(size_t, uint64_t, size_t, void *);
    void *services30_36[7];
    Status (*locate)(Guid *, void *, void **);
} Boot;
typedef struct {
    uint8_t header[24];
    uint16_t *vendor;
    uint32_t revision, alignment;
    void *console[6], *runtime;
    Boot *boot;
    size_t tables;
    struct Config {
        Guid guid;
        void *table;
    } *config;
} System;
static Guid graphics = {
    0x9042a9de, 0x23dc, 0x4a38, {0x96, 0xfb, 0x7a, 0xde, 0xd0, 0x80, 0x51, 0x6a}};
static Display screen;
#define ERROR(x) (0x8000000000000000ULL | (x))

Status efi_main(void *image, System *system) {
    static const Guid fdt = {
        0xb1b621d5, 0xf19c, 0x41a5, {0x83, 0x0b, 0xd9, 0x15, 0x2c, 0x69, 0xaa, 0xe0}};
    void *tree = 0;
    for (size_t i = 0; i < system->tables; i++) {
        const uint8_t *a = (const uint8_t *)&system->config[i].guid, *b = (const uint8_t *)&fdt;
        unsigned j = 0;
        while (j < sizeof(Guid) && a[j] == b[j])
            j++;
        if (j == sizeof(Guid))
            tree = system->config[i].table;
    }
    arch_early_init(tree);
    Boot *bs = system->boot;
    Gop *gop = 0;
    bs->watchdog(0, 0, 0, 0);
    if (bs->locate(&graphics, 0, (void **)&gop))
        return ERROR(3);
    for (uint32_t i = 0; i < gop->mode->count; i++) {
        size_t size;
        ModeInfo *info;
        if (gop->query(gop, i, &size, &info))
            continue;
        bool match = info->width == 1024 && info->height == 768 && info->format <= 1;
        bs->release(info);
        if (match && !gop->set(gop, i))
            break;
    }
    ModeInfo *m = gop->mode->info;
    if (m->format > 1 || m->width < 800 || m->height < 600)
        return ERROR(3);
    screen = (Display){(uint32_t *)(uintptr_t)gop->mode->address,
                       m->width,
                       m->height,
                       m->stride,
                       m->format == 0,
                       0};
    size_t capacity = 0, key, stride;
    uint32_t version;
    void *map = 0;
    bs->map(&capacity, 0, &key, &stride, &version);
    capacity += 32 * stride;
    if (bs->allocate(2, capacity, &map))
        return ERROR(9);
    for (;;) {
        size_t bytes = capacity;
        Status result = bs->map(&bytes, map, &key, &stride, &version);
        if (result)
            return result;
        result = bs->leave(image, key);
        if (result == ERROR(2))
            continue;
        if (result)
            return result;
        arch_mask_interrupts();
        screen.usable_mib = memory_init(map, bytes, stride);
        extern void kernel_entry(Display *);
        kernel_entry(&screen);
        __builtin_unreachable();
    }
}
