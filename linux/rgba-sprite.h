#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>

// 小型 RGBA 圖像。只快取取樣與色序，半透明像素在每次繪製時讀取當前背景。
// 每列先記錄分段數，接著每段記錄起始位置、長度及是否需混色，再放連續像素。
struct RgbaSprite {
    unsigned w, h;
    bool rgb;
    uint32_t data[];
};
enum { SPRITE_BLEND = 1u << 30 };

static inline struct RgbaSprite *rgba_sprite_pack(const uint8_t *src, unsigned sw, unsigned sh,
                                                  unsigned w, unsigned h, bool rgb) {
    if (!src || !sw || !sh || sw > 4096 || sh > 4096 || !w || !h || w > 128 || h > 128)
        return NULL;
    size_t limit = (size_t)h * (1 + 2 * w);
    struct RgbaSprite *image = malloc(sizeof *image + limit * sizeof(uint32_t));
    if (!image) return NULL;
    image->w = w;
    image->h = h;
    image->rgb = rgb;
    uint32_t *out = image->data;
    for (unsigned y = 0; y < h; y++) {
        const uint8_t *row = src + 4 * sw * ((2*y+1)*sh/(2*h));
        uint32_t *runs = out++, *header = NULL;
        *runs = 0;
        for (unsigned x = 0; x < w; x++) {
            const uint8_t *p = row + 4 * ((2*x+1)*sw/(2*w));
            if (!p[3]) { header = NULL; continue; }
            unsigned blend = p[3] == 255 ? 0 : SPRITE_BLEND;
            if (!header || (*header & SPRITE_BLEND) != blend) {
                header = out++;
                *header = blend | (x << 16);
                ++*runs;
            }
            ++*header;
            uint32_t color = (p[rgb ? 2 : 0] << 16) | (p[1] << 8) | p[rgb ? 0 : 2];
            *out++ = color | (blend ? (uint32_t)p[3] << 24 : 0);
        }
    }
    size_t used = (size_t)(out - image->data);
    struct RgbaSprite *compact = realloc(image, sizeof *image + used * sizeof(uint32_t));
    return compact ? compact : image;
}
