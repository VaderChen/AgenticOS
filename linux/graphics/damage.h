#pragma once
#include "protocol.h"
#include <stdbool.h>
#include <stddef.h>
struct DamageHistory {
  uint32_t *screen, *layer;
  uint64_t layer_revision;
  unsigned width, height, count, rgba, dw, dh, rotation, bar;
  unsigned layer_capacity; /* 配置的像素數；只有前 count 個可供比對。 */
  struct PixelFormat format;
  struct OrbSpec orb;
};
/* 只有前一個已呈現的版本一致時，可限縮到這段可能變更的圖層索引。 */
enum { GFX_LAYER_PATCH_LIMIT = 128 };
/* 圖層本身的像素索引，不受視窗遮擋或縮放影響。 */
struct LayerPatch { unsigned first, width, stride, rows; };
struct LayerUpdate {
  uint64_t base_revision;
  unsigned first, end;
  /* 呼叫端已把變動來源投影到 source 的邏輯桌面矩形。 */
  bool projected;
  bool canvas_unchanged; /* 僅投影圖層更新，桌面索引與覆蓋內容均未變動。 */
  unsigned patch_count;
  const struct LayerPatch *patches; /* 由桌面保留到本次合成結束。 */
};
struct LayerRow {
  unsigned left, right, first_index;
  /* 圖層索引只有 24 位元。縮放可能重複或跳過索引，仍可維持由小到大。 */
  unsigned end_index : 30, sequential : 1, ordered : 1;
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
enum { GFX_BATCH_ALIGNMENT = 256, GFX_BATCH_MAX_BYTES = 256 * 1024,
       GFX_LARGE_BATCH_MAX_BYTES = 512 * 1024 };
_Static_assert(GFX_DAMAGE_MAX_REGIONS * (sizeof(struct Region) + sizeof(uint32_t)) <=
               GFX_BATCH_ALIGNMENT, "批次標頭須保留相同的來源起點");
static inline size_t graphics_batch_align(size_t bytes) {
  return (bytes + GFX_BATCH_ALIGNMENT - 1) & ~(size_t)(GFX_BATCH_ALIGNMENT - 1);
}
struct BatchTile {
  struct Region source;
  /* Vulkan 以 32 位元儲存每個像素，共享輸出依面板格式配置。 */
  size_t input_offset, output_offset, gpu_output_offset;
  unsigned edges;
};
struct BatchLayout {
  struct BatchTile tiles[GFX_DAMAGE_MAX_REGIONS];
  size_t input_bytes, output_bytes, gpu_output_bytes;
  unsigned source_copies;
};
bool graphics_batch_layout(const struct FrameSpec *, const struct Region *, unsigned count,
                           size_t limit, struct BatchLayout *);
bool graphics_batch_edge_layout(const struct FrameSpec *, const struct Region *, unsigned count,
                                const uint32_t *edge_counts, size_t limit, struct BatchLayout *);
bool graphics_batch_shared_layout(const struct FrameSpec *, const struct Region *, unsigned count,
                                  size_t limit, struct BatchLayout *);
/* 面板直寫只計算來源用量，客體與工作程序必須用同一個演算法合併取樣範圍。 */
bool graphics_panel_batch_layout(const struct FrameSpec *, const struct Region *, unsigned count,
                                 size_t input_limit, struct BatchLayout *);
bool graphics_scanout_batch_layout(const struct FrameSpec *, const struct Region *, unsigned count,
                                   const uint32_t *edge_counts, size_t input_limit, struct BatchLayout *);
/* 直接掃描只在共享頁存放輸入。輸出使用獨立的 GPU 緩衝區。 */
bool graphics_scanout_share_sources(struct BatchLayout *, unsigned count);
/* 對已驗證且無輪廓資料的批次共用來源。沒有可用的合併時保留原配置。 */
bool graphics_batch_share_sources(struct BatchLayout *, unsigned count, size_t limit);
struct Region graphics_bounds(struct Region a, struct Region b);
/* 更新區域合起來是否覆蓋全部舊區塊。 */
bool graphics_regions_cover(const struct DamageRegions *updates, const struct DamageRegions *patches);
/* 僅供未能整批提交的互斥面板區域使用。 */
bool graphics_merge_dense_tiles(struct DamageRegions *, unsigned batched);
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
/* 各面板分開保存，繞過一般提交入口改寫歷史像素時須清除 revision。 */
struct LayerCoverage {
  uint64_t revision;
  struct DamageRegions visible;
};
void graphics_frame_regions(struct DamageHistory *, const struct FrameSpec *,
                            const uint32_t *, const uint32_t *, struct DamageRegions *,
                            const struct DamageRegions *, uint64_t, struct LayerUpdate,
                            struct LayerCoverage *);
/* 同步完整畫格的來源歷史，回傳整個面板範圍。 */
struct Region graphics_damage_refresh(struct DamageHistory *, const struct FrameSpec *,
                                       const uint32_t *pixels, const uint32_t *layer,
                                       uint64_t layer_revision, struct LayerUpdate);
/* 回傳剛完成變更比對的來源列，供同一畫格的傳輸使用。 */
const struct LayerRow *graphics_layer_rows(const struct DamageHistory *, const struct FrameSpec *);
struct Region graphics_orb_damage(struct DamageHistory *, const struct FrameSpec *);
/* 畫布位置不變的光球動畫可與其他局部更新分開投影。 */
struct Region graphics_orb_overlay_damage(struct DamageHistory *, const struct FrameSpec *);
