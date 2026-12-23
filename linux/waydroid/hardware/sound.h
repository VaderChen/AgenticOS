#pragma once
#include "wire.h"

enum { PCM_V1 = 0x314d4350, PCM_LIMIT = 65536 };
typedef struct {
    uint32_t magic, rate, channels, bytes;
} AudioBlock;
typedef struct {
    uint32_t magic, queued;
} AudioProgress;
