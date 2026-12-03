/* 逐點混色作為對照，同時核對透明取樣留下的輪廓及帶填補的面板列尾。 */
#undef NDEBUG
#include "../kernel/desktop.c"
#include <assert.h>
#include <stdio.h>
#include <string.h>

enum { W = 41, H = 17, STRIDE = W + 7, N = 64 };
static uint32_t backing[H * STRIDE], expected[H * STRIDE];
static uint32_t saved[H][W], colors[] = {0x702108ef, 0xd3178056, 0x28ff317b};
static uint8_t mask[N];
static Display surface;

static void prepare(bool bar, bool bgr, bool has_edges) {
    begin_edges();
    surface = (Display){.width = W, .height = H, .stride = STRIDE, .pixels = backing, .rgb = bgr};
    display = &surface;
    canvas = backing;
    width = W; height = H; drawing_bar = bar;
    layer = colors; layer_count = 3;
    canvas_viewport(0, 0, 0, 0, 0, 0);
    for (unsigned i = 0; i < H * STRIDE; i++)
        backing[i] = i % 3 == 0 ? 0xfe000000u + i % 5 : 0x412bda08u * (i + 1);
    if (has_edges)
        for (int y = 0; y < H; y += 2)
            for (int x = (y % 3); x < W; x += 3)
                linux_coverage(x, y, 0x9c32e1, UINT64_C(0xaaf06c9388552db9));
}
static void record_slots(bool compare) {
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            const uint32_t *slot = edge_slot(x, edge_row(y), false);
            uint32_t value = slot ? *slot : 0;
            if (compare) assert(saved[y][x] == value);
            else saved[y][x] = value;
        }
}
int main(void) {
    tile_columns = (W + EDGE_TILE - 1) / EDGE_TILE;
    tile_slots = tile_columns * ((H + LINUX_STATUS_HEIGHT + EDGE_TILE - 1) / EDGE_TILE);
    tile_index = calloc(tile_slots, sizeof *tile_index);
    assert(tile_index);
    for (int i = 0; i < N; i++)
        mask[i] = i % 5 == 0 ? 255 : i % 4 == 0 ? 0 : (uint8_t)(31 * i + 7);
    unsigned cases = 0;
    for (unsigned flags = 0; flags < 32; flags++)
        for (int x = -24; x <= W + 2; x += 5)
            for (int count = 0; count <= N; count += 8) {
                layer_rgba = flags & 16;
                for (int pass = 0; pass < 2; pass++) {
                    prepare(flags & 1, flags & 2, flags & 4);
                    if (flags & 8) canvas_viewport(-3, 1, 5, 2, W-12, H-5);
                    for (int y = -2; y <= H + 1; y++) {
                        if (pass) linux_blend_row(x, y, 0x32ceef, mask, count);
                        else for (int i = 0; i < count; i++)
                            if (mask[i]) linux_blend(x+i, y, 0x32ceef, mask[i]);
                    }
                    if (pass) assert(!memcmp(backing, expected, sizeof backing));
                    else memcpy(expected, backing, sizeof backing);
                    record_slots(pass != 0);
                }
                cases++;
            }
    free(edges); free(edge_tiles); free(tile_index);
    printf("逐像素與輪廓比對通過，共 %u 組。\n", cases);
}
