// 測試 Apple 宿主回傳給 ARM64 桌面的兩個暫存器，含遮蔽、縮放與不連續索引。
#include "../../linux/graphics/damage.h"
#include "../../linux/graphics/pixels.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

extern struct LayerRow aos_graphics_layer_row(const uint32_t *, unsigned);

static void check(const uint32_t *p, unsigned width, uint32_t left, uint32_t right,
                  uint32_t first, uint32_t end, unsigned sequential, unsigned ordered) {
    struct LayerRow result = aos_graphics_layer_row(p, width);
    uint64_t words[2];
    memcpy(words, &result, sizeof words);
    assert(words[0] == (left | (uint64_t)right << 32));
    assert(words[1] == (first | (uint64_t)end << 32 |
                        (uint64_t)sequential << 62 | (uint64_t)ordered << 63));
}

int main(void) {
    uint32_t p[4096] = {0};
    check(p, 4096, 4096, 0, UINT32_MAX, 0, 0, 0);
    for (unsigned i = 1; i < 4095; i++) p[i] = GFX_LAYER_TAG + 2 + i;
    check(p, 4096, 1, 4095, 3, 4097, 1, 1);
    p[123] = p[122];
    check(p, 4096, 1, 4095, 3, 4097, 0, 1);
    p[124] = 0;
    p[127] = GFX_LAYER_TAG;
    p[128] = GFX_LAYER_TAG + GFX_LAYER_INDEX_COUNT - 1;
    check(p, 4096, 1, 4095, 0, GFX_LAYER_INDEX_COUNT, 0, 0);
    check(p + 128, 1, 0, 1, GFX_LAYER_INDEX_COUNT-1, GFX_LAYER_INDEX_COUNT, 1, 1);
    puts("圖層索引與 ARM64 回傳格式檢查通過");
}
