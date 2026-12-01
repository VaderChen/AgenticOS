#include "../kernel/system.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

const Hardware hal = {0};

int main(void) {
    enum { pages = 32, page_size = 4096 };
    void *ram = aligned_alloc(page_size, pages * page_size);
    assert(ram);
    struct {
        uint32_t type, pad;
        uint64_t address, virtual_address, count, attributes;
    } region = {7, 0, (uintptr_t)ram, 0, pages, 0};
    memory_init(&region, sizeof region, sizeof region);
    size_t capacity = memory_pages(true);
    assert(capacity == pages - 1 && memory_pages(false) == capacity);
    void *a = allocate_pages(2), *b = allocate_pages(1);
    assert(a && b && a != b);
    assert(!release_pages((uint8_t *)a + 1));
    assert(!release_pages((uint8_t *)a + page_size));
    assert(release_pages(a) && !release_pages(a));
    assert(memory_pages(true) == capacity - 1);
    assert(!allocate_pages(capacity) && !allocate_pages(0));
    assert(allocate_pages(2) == a);
    assert(release_pages(b) && release_pages(a));
    assert(allocate_pages(capacity) == a && memory_pages(true) == 0);
    assert(release_pages(a) && memory_pages(true) == capacity);
    free(ram);
    puts("通過連續頁配置、釋放邊界、重複釋放與滿載回收。");
}
