#pragma once
#include "kernel.h"
struct VoicePalette {
  uint32_t left, middle, right;
};
struct VoicePalette voice_palette(uint64_t elapsed_ms, uint32_t seed);

/* 畫素使用與畫布相同的色序。音量為 0–100 的實際收音包絡。 */
void voice_orb(uint32_t *canvas, int stride, int cx, int cy, int span,
               uint64_t elapsed_ms, unsigned level, uint32_t seed, bool rgb);
#define ORB_SKY 0x070c19u
