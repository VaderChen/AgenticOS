#pragma once
#include "protocol.h"
#include <stdbool.h>
#include <stddef.h>
struct DamageHistory {
  uint32_t *screen, *layer;
  uint64_t layer_revision;
  unsigned width, height, count, rgba, dw, dh, rotation, bar;
  struct PixelFormat format;
  struct OrbSpec orb;
};
/* 只有前一個已呈現的版本一致時，可限縮到這段可能變更的圖層索引。 */
struct LayerUpdate {
  uint64_t base_revision;
  unsigned first, end;
};
struct LayerRow {
  unsigned left, right, first_index;
  /* 圖層索引只有 24 位元，在同一個字內記錄是否連續。 */
  unsigned end_index : 31, sequential : 1;
};
struct Region {
  unsigned x, y, w, h;
};
enum { GFX_DAMAGE_MAX_REGIONS = 4 };
struct DamageRegions {
  unsigned count;
  struct Region areas[GFX_DAMAGE_MAX_REGIONS];
};
/* 批次共享資料以面板矩形清單開始，後接各區塊的來源及輸出。 */
enum { GFX_BATCH_ALIGNMENT = 256, GFX_BATCH_MAX_BYTES = 256 * 1024 };
struct BatchTile {
  struct Region source;
  size_t input_offset, output_offset;
};
struct BatchLayout {
  struct BatchTile tiles[GFX_DAMAGE_MAX_REGIONS];
  size_t input_bytes, output_bytes;
};
bool graphics_batch_layout(const struct FrameSpec *, const struct Region *, unsigned count,
                           struct BatchLayout *);
struct Region graphics_bounds(struct Region a, struct Region b);
/* 以同一座標系合併區域，保留至多四個互不重疊的矩形。 */
void graphics_add_region(struct DamageRegions *, struct Region);
struct Region graphics_project(const struct FrameSpec *, unsigned x, unsigned y, unsigned right, unsigned bottom);
/* 與面板矩形相交的邏輯像素，包含邊緣的部分像素。 */
struct Region graphics_source_bounds(const struct FrameSpec *);
/* 已檢查的實體更新區域，在邏輯桌面上需要讀取的所有像素。 */
struct Region graphics_source_tile(const struct FrameSpec *);
struct Region graphics_damage(struct DamageHistory *, const struct FrameSpec *,
                              const uint32_t *pixels, const uint32_t *layer);
/* 回傳原有的整體更新邊界，regions 收集經旋轉與縮放後互不重疊的面板矩形。 */
struct Region graphics_damage_regions(struct DamageHistory *, const struct FrameSpec *,
                                      const uint32_t *pixels, const uint32_t *layer,
                                      struct DamageRegions *regions);
/* source 限制可能改寫的桌面像素。layer_revision 為零時逐幀比對外部圖層。 */
struct Region graphics_damage_from(struct DamageHistory *, const struct FrameSpec *,
                                   const uint32_t *pixels, const uint32_t *layer,
                                   struct DamageRegions *regions, const struct DamageRegions *source,
                                   uint64_t layer_revision);
struct Region graphics_damage_with_layer_update(struct DamageHistory *, const struct FrameSpec *,
                                                const uint32_t *pixels, const uint32_t *layer,
                                                struct DamageRegions *, const struct DamageRegions *,
                                                uint64_t layer_revision, struct LayerUpdate);
/* 回傳剛完成變更比對的來源列，供同一畫格的傳輸使用。 */
const struct LayerRow *graphics_layer_rows(const struct DamageHistory *, const struct FrameSpec *);
struct Region graphics_orb_damage(struct DamageHistory *, const struct FrameSpec *);
