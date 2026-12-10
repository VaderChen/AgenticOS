#pragma once
#include "kernel.h"
struct VoicePalette {
  uint32_t left, middle, right;
};
struct VoicePalette voice_palette(uint64_t elapsed_ms, uint32_t seed);

/* 畫素使用與畫布相同的色序。音量範圍為 0–100。 */
void voice_glow(uint32_t *canvas, int stride, int cx, int cy, int span,
                uint64_t elapsed_ms, unsigned level, uint32_t seed, bool rgb, bool ribbon);
enum { VOICE_ORB_HEIGHT = 92, VOICE_RIBBON_HEIGHT = 64 };
#define ORB_SKY 0x070c19u
