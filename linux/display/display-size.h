#pragma once
#include <stdbool.h>
#include <stdint.h>

enum { DESKTOP_MAX_WIDTH = 1920, DESKTOP_MAX_HEIGHT = 1200 };
struct DesktopOutput {
    unsigned width, height;
    unsigned logical_width, logical_height;
    unsigned density_scale;
};

/* 畫布達到上限時，以同一比例縮小兩軸。 */
static inline void desktop_extent(unsigned w, unsigned h,
                                  unsigned *width, unsigned *height) {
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

/* 螢幕模式決定實體輸出尺寸，桌面版面與觸控比例使用各自的邏輯尺寸。 */
static inline struct DesktopOutput desktop_output(unsigned width, unsigned height, unsigned rotation, bool tablet) {
    struct DesktopOutput output = rotation % 180
        ? (struct DesktopOutput){.width = height, .height = width}
        : (struct DesktopOutput){.width = width, .height = height};
    /* 高密度平板保留雙倍像素的觸控尺寸。 */
    output.density_scale = tablet && output.width >= 1600 && output.height >= 1200 ? 2 : 1;
    desktop_extent(output.width / output.density_scale, output.height / output.density_scale,
                   &output.logical_width, &output.logical_height);
    return output;
}
