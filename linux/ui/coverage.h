#pragma once
#include <stdint.h>
#include <stdbool.h>
/* 此面板模式只使用邏輯像素的平均覆蓋率。 */
bool linux_coverage_uses_average(void);
/* 每個位元代表邏輯畫素內 8 × 8 網格的一次覆蓋。 */
void linux_coverage(int x,int y,unsigned color,uint64_t samples);
struct EdgePixel { uint16_t x,y; uint32_t expected,quad[4]; };
bool linux_edge_visible(unsigned index);
const struct EdgePixel *linux_edges(unsigned *count);
/* 座標位於邏輯面板內，含狀態列。回傳該點目前可見的輪廓。 */
const struct EdgePixel *linux_edge_at(unsigned x, unsigned y);
/* 依列走訪矩形中的可見輪廓。訪客回傳 false 時立即結束。 */
typedef bool (*EdgeVisitor)(const struct EdgePixel *edge, void *context);
bool linux_visit_edge_rect(unsigned x, unsigned y, unsigned right, unsigned bottom,
                           EdgeVisitor visit, void *context);
void linux_edge_colors(const struct EdgePixel *edge, uint32_t rgb[4]);
uint32_t linux_resolve_pixel(unsigned x,unsigned y,uint32_t raw);
