#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef bool (*RfbRead)(void *buffer, size_t bytes);
bool rfb_rectangle(uint32_t encoding, uint32_t *pixels, unsigned width,
                   unsigned height, RfbRead read_bytes);
