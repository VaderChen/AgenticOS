#pragma once
#include "../graphics/damage.h"
#include <stdbool.h>
#include <stdint.h>

#include "../theme.h"
enum { ACTIVITY_GAP = 7 };
void activity_begin(uint64_t now, bool reduce_motion, unsigned millihertz);
void activity_place(uint32_t *pixels, int stride, int x, int y, int left, int top,
                    int right, int bottom, uint32_t tint);
void activity_finish(uint32_t *pixels, int stride);
bool activity_animate(uint32_t *pixels, int stride, uint64_t now);
void activity_visit_pixels(void (*visit)(unsigned x, unsigned y, void *data), void *data);
unsigned activity_wait(uint64_t now, unsigned maximum);
/* 可見等待動畫在內容畫布上的範圍，由上一輪排版的遮擋結果決定。 */
struct DamageRegions activity_regions(void);
