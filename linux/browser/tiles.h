#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef bool (*RfbRead)(void *buffer, size_t bytes);
/* pixels 指向矩形左上角，stride 是目的畫布每列的像素數。 */
bool rfb_rectangle_into(uint32_t encoding, uint32_t *pixels, unsigned width,
                        unsigned height, unsigned stride, RfbRead read_bytes);
bool rfb_rectangle(uint32_t encoding, uint32_t *pixels, unsigned width,
                   unsigned height, RfbRead read_bytes);
