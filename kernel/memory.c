#include "system.h"
/* 每個 UEFI 可用區段保留兩張位元圖，分別記錄已佔用頁與配置起點。 */
typedef struct {
    uintptr_t base;
    size_t pages;
    uint8_t *used, *heads;
} Region;
static Region regions[256];
static size_t count, total, available;
static bool bit(const uint8_t *map, size_t n) { return (map[n / 8] >> (n % 8)) & 1; }
static void mark(uint8_t *map, size_t n, bool on) {
    uint8_t mask = 1u << (n % 8);
    if (on)
        map[n / 8] |= mask;
    else
        map[n / 8] &= (uint8_t)~mask;
}
size_t memory_init(void *map, size_t bytes, size_t stride) {
    struct Descriptor {
        uint32_t type, pad;
        uint64_t physical, virtual_address, pages, attributes;
    };
    if (stride < sizeof(struct Descriptor))
        return 0;
    for (size_t offset = 0; offset + sizeof(struct Descriptor) <= bytes; offset += stride) {
        struct Descriptor *d = (void *)((uint8_t *)map + offset);
        if (d->type != 7 || !d->pages || count == 256 ||
            d->pages > (UINTPTR_MAX - d->physical) / 4096)
            continue;
        uintptr_t end = d->physical + d->pages * 4096;
        uintptr_t start = d->physical < 0x100000 ? 0x100000 : d->physical;
        if (start >= end)
            continue;
        size_t pages = (end - start) / 4096, bitmap = (pages + 7) / 8;
        size_t reserved = (bitmap * 2 + 4095) / 4096;
        if (pages <= reserved)
            continue;
        Region *r = &regions[count++];
        r->used = (void *)start;
        r->heads = r->used + bitmap;
        memset(r->used, 0, bitmap * 2);
        r->base = start + reserved * 4096;
        r->pages = pages - reserved;
        total += r->pages;
    }
    available = total;
    return total / 256;
}
uint64_t memory_pages(bool free_only) { return free_only ? available : total; }
void *allocate_pages(size_t n) {
    if (!n || n > available)
        return 0;
    for (size_t i = 0; i < count; i++) {
        Region *r = &regions[i];
        size_t run = 0;
        for (size_t j = 0; j < r->pages; j++) {
            run = bit(r->used, j) ? 0 : run + 1;
            if (run != n)
                continue;
            size_t first = j + 1 - n;
            for (size_t k = first; k <= j; k++)
                mark(r->used, k, true);
            mark(r->heads, first, true);
            available -= n;
            return (void *)(r->base + first * 4096);
        }
    }
    return 0;
}
bool release_pages(void *address) {
    uintptr_t p = (uintptr_t)address;
    if (p % 4096)
        return false;
    for (size_t i = 0; i < count; i++) {
        Region *r = &regions[i];
        if (p < r->base || (p - r->base) / 4096 >= r->pages)
            continue;
        size_t n = (p - r->base) / 4096;
        if (!bit(r->heads, n))
            return false;
        mark(r->heads, n, false);
        do {
            mark(r->used, n, false);
            available++;
            n++;
        } while (n < r->pages && bit(r->used, n) && !bit(r->heads, n));
        return true;
    }
    return false;
}
