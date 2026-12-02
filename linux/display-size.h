#pragma once
#include <stdbool.h>
#include <stdint.h>

enum { DESKTOP_MAX_WIDTH = 1920, DESKTOP_MAX_HEIGHT = 1200 };

/* 一次決定兩軸的比例。高密度平板保留雙倍像素的觸控尺寸。 */
static inline void desktop_extent(unsigned w, unsigned h, bool tablet,
                                  unsigned *width, unsigned *height) {
    unsigned scale = tablet && w >= 1600 && h >= 1200 ? 2 : 1;
    w /= scale;
    h /= scale;
    if (w > DESKTOP_MAX_WIDTH || h > DESKTOP_MAX_HEIGHT) {
        if ((uint64_t)w * DESKTOP_MAX_HEIGHT >= (uint64_t)h * DESKTOP_MAX_WIDTH) {
            h = (uint64_t)h * DESKTOP_MAX_WIDTH / w;
            w = DESKTOP_MAX_WIDTH;
        } else {
            w = (uint64_t)w * DESKTOP_MAX_HEIGHT / h;
            h = DESKTOP_MAX_HEIGHT;
        }
    }
    *width = w;
    *height = h;
}
