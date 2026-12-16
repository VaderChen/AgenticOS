#include "../linux/graphics/image-scale.h"
#undef NDEBUG
#include <assert.h>
#include <stdlib.h>

/* 用獨立整數座標比對裁切、末列讀取與輸出列尾的保留區。 */
static void check(unsigned sw, unsigned sh, unsigned width, unsigned height,
                  unsigned left, unsigned top, unsigned span) {
    const unsigned stride = width + 5;
    uint32_t *source = malloc(sw * sh * sizeof *source);
    uint32_t *out = malloc(stride * height * sizeof *out);
    uint32_t *columns = malloc(width * sizeof *columns);
    assert(source && out && columns);
    for (unsigned i = 0; i < sw * sh; ++i) source[i] = 0xff000001u + i * 2654435761u;
    for (unsigned x = 0; x < width; ++x) columns[x] = (x + left) * sw / (width + left);
    if (span) {
        /* 末組才跨出較窄的讀取範圍，並反向取樣。 */
        unsigned i = (width / 4 - 1) * 4;
        columns[i] = sw - 1;
        columns[i + 1] = sw - span;
        columns[i + 2] = sw - 2;
        columns[i + 3] = sw - 1;
    }
    struct GraphicsImageScale scale = {
        image_samples(top, sh, height + top), width, height, stride, sw, sh
    };
    for (unsigned layer = 0; layer < 2; ++layer) {
        for (unsigned i = 0; i < stride * height; ++i) out[i] = 0xdeadbeef;
        graphics_scale_bitmap(out, columns, &scale, layer ? NULL : source);
        for (unsigned y = 0; y < height; ++y) {
            unsigned row = (y + top) * sh / (height + top);
            for (unsigned x = 0; x < width; ++x) {
                unsigned index = row * sw + columns[x];
                uint32_t expected = layer ? GFX_LAYER_TAG + index : source[index] & 0xffffffu;
                assert(out[y * stride + x] == expected);
            }
            for (unsigned x = width; x < stride; ++x) assert(out[y * stride + x] == 0xdeadbeef);
        }
    }
    free(columns);
    free(out);
    free(source);
}

int main(void) {
    for (unsigned w = 63; w <= 69; ++w) {
        for (unsigned span = 0; span <= 9; ++span) check(33, 7, w, 15, 5, 2, span);
        check(8, 8, w, 8, 0, 0, 0);
        check(7, 8, w, 8, 0, 0, 0);
        check(w + 3, 8, w, 8, 3, 0, 0);
        check(2 * w, 16, w, 8, 0, 0, 0);
        check(4 * w, 20, w, 7, 0, 0, 0);
    }
    check(2048, 12, 4096, 17, 0, 0, 0);
    return 0;
}
