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

enum LayerPattern { NO_LAYER, DENSE_LAYER, SPARSE_LAYER };

static void prepare(bool bar, bool bgr, bool has_edges, enum LayerPattern pattern) {
    begin_edges();
    surface = (Display){.width = W, .height = H, .stride = STRIDE, .pixels = backing, .rgb = bgr};
    display = &surface;
    canvas = backing;
    width = W; height = H; drawing_bar = bar;
    layer = pattern != NO_LAYER ? colors : NULL;
    layer_count = pattern != NO_LAYER ? 3 : 0;
    canvas_viewport(0, 0, 0, 0, 0, 0);
    unsigned spacing = pattern == SPARSE_LAYER ? 13 : 3;
    for (unsigned i = 0; i < H * STRIDE; i++)
        backing[i] = i % spacing == 0 ? GFX_LAYER_TAG + i % 5 : 0x412bda08u * (i + 1);
    if (has_edges)
        for (int y = 0; y < H; y += 2)
            for (int x = (y % 3); x < W; x += 3)
                linux_coverage(x, y, 0x9c32e1, UINT64_C(0xaaf06c9388552db9));
    layer_blended = false;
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
static unsigned mix_reference(unsigned old, unsigned fg, unsigned alpha) {
    return (old*(255-alpha)+fg*alpha+127)/255;
}
static void check_color_rounding(void) {
    for (unsigned background = 0; background < 256; background++) {
        uint32_t old = (background << 24) | ((255-background) << 16) |
                       ((background ^ 85) << 8) | background;
        for (unsigned foreground = 0; foreground < 256; foreground++) {
            uint32_t fg = ((255-foreground) << 16) | ((foreground ^ 171) << 8) | foreground;
            for (unsigned alpha = 0; alpha < 256; alpha++) {
                unsigned r = mix_reference(255-background,255-foreground,alpha);
                unsigned g = mix_reference(background ^ 85,foreground ^ 171,alpha);
                unsigned b = mix_reference(background,foreground,alpha);
                unsigned coverage = alpha+mix_reference(background,0,alpha);
                uint32_t rgb = (r << 16) | (g << 8) | b;
                drawing_bar = false;
                assert(blend_color(old,fg,alpha) == rgb);
                drawing_bar = true;
                assert(blend_color(old,fg,alpha) == ((coverage << 24) | rgb));
            }
        }
    }
}
int main(void) {
    check_color_rounding();
    tile_columns = (W + EDGE_TILE - 1) / EDGE_TILE;
    tile_slots = tile_columns * ((H + LINUX_STATUS_HEIGHT + EDGE_TILE - 1) / EDGE_TILE);
    tile_index = calloc(tile_slots, sizeof *tile_index);
    assert(tile_index);
    for (int i = 0; i < N; i++)
        mask[i] = i % 5 == 0 ? 255 : i % 4 == 0 ? 0 : (uint8_t)(31 * i + 7);
    memset(mask+16,0,8);
    memset(mask+32,255,8);
    unsigned cases = 0;
    for (unsigned flags = 0; flags < 192; flags++)
        for (int x = -24; x <= W + 2; x += 5)
            for (int count = 0; count <= N; count += 8) {
                layer_rgba = flags & 16;
                bool bold = flags & 32, blended = false;
                for (int pass = 0; pass < 2; pass++) {
                    prepare(flags & 1, flags & 2, flags & 4, (enum LayerPattern)(flags >> 6));
                    if (flags & 8) canvas_viewport(-3, 1, 5, 2, W-12, H-5);
                    for (int y = -2; y <= H + 1; y++) {
                        if (pass) {
                            if (bold) linux_blend_bold_row(x, y, 0x32ceef, mask, count);
                            else linux_blend_row(x, y, 0x32ceef, mask, count);
                        }
                        else for (int i = 0; i < count; i++) if (mask[i]) {
                            linux_blend(x+i, y, 0x32ceef, mask[i]);
                            if (bold) linux_blend(x+i+1, y, 0x32ceef, mask[i]);
                        }
                    }
                    if (pass) {
                        assert(!memcmp(backing, expected, sizeof backing));
                        assert(layer_blended == blended);
                    } else {
                        memcpy(expected, backing, sizeof backing);
                        blended = layer_blended;
                    }
                    record_slots(pass != 0);
                }
                cases++;
            }
    free(edges); free(edge_tiles); free(tile_index);
    printf("逐像素與輪廓比對通過，共 %u 組。\n", cases);
}
