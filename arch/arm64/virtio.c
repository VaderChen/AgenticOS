/* VirtIO 1.x MMIO split queue，事件配置參考 Linux virtio_input.h。 */
#include "../../kernel/kernel.h"
#include "virtio_input_event.h"
enum { N = 32 };
typedef struct {
    uint64_t address;
    uint32_t length;
    uint16_t flags, next;
} Descriptor;
typedef struct {
    uint16_t flags, idx, ring[N], event;
} Available;
typedef struct {
    uint16_t flags, idx;
    struct {
        uint32_t id, len;
    } ring[N];
    uint16_t event;
} Used;
typedef struct virtio_input_event Event;
typedef struct {
    volatile uint32_t *io;
    _Alignas(16) Descriptor descriptors[N];
    _Alignas(2) Available avail;
    _Alignas(4) volatile Used used;
    Event events[N];
    uint16_t consumed;
    int dx, dy;
    bool left, mouse_changed;
} Input;
static Input devices[4];
static unsigned num;
static void fence(void) { __asm__ volatile("dmb osh" ::: "memory"); }
static void address(volatile uint32_t *io, unsigned offset, const void *p) {
    uintptr_t v = (uintptr_t)p;
    io[offset / 4] = v;
    io[offset / 4 + 1] = v >> 32;
}
void virtio_probe(uintptr_t base) {
    volatile uint32_t *r = (volatile uint32_t *)base;
    if (num == 4 || r[0] != 0x74726976 || r[1] != 2 || r[2] != 18)
        return;
    r[0x70 / 4] = 0;
    fence();
    r[0x70 / 4] = 1;
    r[0x70 / 4] = 3;
    r[0x14 / 4] = 1;
    if (!(r[0x10 / 4] & 1))
        return;
    r[0x24 / 4] = 0;
    r[0x20 / 4] = 0;
    r[0x24 / 4] = 1;
    r[0x20 / 4] = 1;
    fence();
    r[0x70 / 4] = 11;
    fence();
    if (!(r[0x70 / 4] & 8))
        return;
    r[0x30 / 4] = 0;
    if (r[0x34 / 4] < N)
        return;
    Input *d = &devices[num++];
    d->io = r;
    for (unsigned i = 0; i < N; i++) {
        d->descriptors[i] = (Descriptor){(uintptr_t)&d->events[i], sizeof(Event), 2, 0};
        d->avail.ring[i] = i;
    }
    d->avail.idx = N;
    r[0x38 / 4] = N;
    address(r, 0x80, d->descriptors);
    address(r, 0x90, &d->avail);
    address(r, 0xa0, (const void *)&d->used);
    fence();
    r[0x44 / 4] = 1;
    r[0x70 / 4] = 15;
    fence();
    r[0x50 / 4] = 0;
}
static void event(Input *d, Event e) {
    if (e.type == 2) {
        d->mouse_changed = true;
        if (e.code == 0)
            d->dx += (int32_t)e.value;
        else if (e.code == 1)
            d->dy += (int32_t)e.value;
    }
    if (e.type == 1 && e.code == 272) {
        d->mouse_changed = true;
        d->left = e.value != 0;
    } else if (e.type == 1 && e.code < 128)
        on_key(e.code, e.value != 0);
    if (e.type == 0 && e.code == 0 && d->mouse_changed) {
        d->mouse_changed = false;
        on_mouse(d->dx, d->dy, d->left);
        d->dx = d->dy = 0;
    }
}
void virtio_poll(void) {
    for (unsigned i = 0; i < num; i++) {
        Input *d = &devices[i];
        uint16_t start = d->consumed;
        while (d->consumed != d->used.idx) {
            fence();
            unsigned slot = d->consumed % N, id = d->used.ring[slot].id;
            if (id >= N)
                return;
            if (d->used.ring[slot].len == sizeof(Event))
                event(d, d->events[id]);
            d->avail.ring[d->avail.idx % N] = id;
            fence();
            d->avail.idx++;
            d->consumed++;
        }
        if (start != d->consumed) {
            fence();
            d->io[0x50 / 4] = 0;
        }
        unsigned pending = d->io[0x60 / 4];
        if (pending)
            d->io[0x64 / 4] = pending;
    }
}
