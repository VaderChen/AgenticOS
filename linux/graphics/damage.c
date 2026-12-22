#include "damage.h"
#include "pixels.h"
#include "../../kernel/voice-orb.h"
#include <stdlib.h>
#include <string.h>

static unsigned ceiling(unsigned value, unsigned extent, unsigned logical) {
  return (value * extent + logical - 1) / logical;
}
struct Region graphics_source_bounds(const struct FrameSpec *f) {
  bool quarter = f->rotation == 90 || f->rotation == 270;
  unsigned pw = quarter ? f->dh : f->dw, ph = quarter ? f->dw : f->dh;
  unsigned w = quarter ? f->h : f->w, h = quarter ? f->w : f->h;
  unsigned x = quarter ? f->y : f->x, y = quarter ? f->x : f->y;
  if (f->rotation == 180 || f->rotation == 270) x = pw - x - w;
  if (f->rotation == 90 || f->rotation == 180) y = ph - y - h;
  unsigned l = x * f->sw / pw, t = y * f->sh / ph;
  unsigned r = ceiling(x+w, f->sw, pw), b = ceiling(y+h, f->sh, ph);
  return (struct Region){l,t,r-l,b-t};
}
struct Region graphics_source_tile(const struct FrameSpec *f) {
  struct Region area = graphics_source_bounds(f);
  unsigned l=area.x, t=area.y, r=l+area.w, b=t+area.h;
  bool quarter = f->rotation == 90 || f->rotation == 270;
  bool exact = (f->layer_rgba & GFX_EXACT_SOURCE) && !f->orb.span &&
               f->sw == (quarter ? f->dh : f->dw) && f->sh == (quarter ? f->dw : f->dh);
  /* 原尺寸取樣直接讀取對應的像素。狀態列仍須保留半透明背景的取樣範圍。 */
  if (!exact) {
    if (l) l--;
    if (t) t--;
    if (r < f->sw) r++;
    if (b < f->sh) b++;
  }
  if (t < f->bar_height) {
    unsigned bar_end = b < f->bar_height ? b : f->bar_height;
    unsigned under = f->bar_height + (bar_end - 1) / 4 + 1;
    if (b < under) b = under < f->sh ? under : f->sh;
    l = l > 5 ? l - 5 : 0;
    r = r + 5 < f->sw ? r + 5 : f->sw;
  }
  return (struct Region){l,t,r-l,b-t};
}
static bool batch_layout(const struct FrameSpec *base, const struct Region *areas,
                         unsigned count, const uint32_t *edge_counts, struct BatchLayout *out) {
  if (!count || count > GFX_DAMAGE_MAX_REGIONS ||
      !graphics_extent(base->sw, base->sh) || !graphics_extent(base->dw, base->dh) ||
      base->bar_height >= base->sh)
    return false;
  unsigned sx, sy;
  if (edge_counts && (!graphics_edge_scale(base,&sx,&sy) || sx > 4 || sy > 4)) return false;
  size_t header = count * sizeof *areas + (edge_counts ? count * sizeof *edge_counts : 0);
  size_t input = graphics_batch_align(header), output = 0, gpu_output = 0;
  unsigned pixel_bytes = graphics_output_pixel_bytes(base->layer_rgba);
  for (unsigned i = 0; i < count; ++i) {
    struct Region area = areas[i];
    struct FrameSpec frame = *base;
    frame.x = area.x; frame.y = area.y; frame.w = area.w; frame.h = area.h;
    unsigned edges = edge_counts ? edge_counts[i] : 0;
    if (!graphics_region(&frame) || edges > GFX_MAX_EDGE_PATCHES) return false;
    struct Region tile = graphics_source_tile(&frame);
    out->tiles[i] = (struct BatchTile){.source = tile, .input_offset = input,
        .output_offset = output, .gpu_output_offset = gpu_output, .edges = edges};
    input += graphics_batch_align((size_t)tile.w * tile.h * sizeof(uint32_t) +
                                  edges * sizeof(struct GraphicsEdgePatch));
    size_t pixels = (size_t)area.w * area.h;
    output += graphics_batch_align(pixels * pixel_bytes);
    gpu_output += graphics_batch_align(pixels * sizeof(uint32_t));
  }
  out->input_bytes = input;
  out->output_bytes = output;
  out->gpu_output_bytes = gpu_output;
  out->source_copies = (1u << count) - 1;
  return true;
}
bool graphics_batch_edge_layout(const struct FrameSpec *base, const struct Region *areas,
                                unsigned count, const uint32_t *edge_counts, size_t limit,
                                struct BatchLayout *out) {
  return count >= 2 && batch_layout(base,areas,count,edge_counts,out) &&
         out->input_bytes + out->output_bytes <= limit;
}
bool graphics_batch_layout(const struct FrameSpec *base, const struct Region *areas,
                           unsigned count, size_t limit, struct BatchLayout *out) {
  return graphics_batch_edge_layout(base,areas,count,NULL,limit,out);
}

bool graphics_scanout_batch_layout(const struct FrameSpec *base,const struct Region *areas,unsigned count,
                                   const uint32_t *edge_counts,size_t input_limit,struct BatchLayout *out) {
  if (!count || count > GFX_DAMAGE_MAX_REGIONS || graphics_output_pixel_bytes(base->layer_rgba) != 4)
    return false;
  bool any_edges = false;
  if (edge_counts)
    for (unsigned i = 0; i < count; ++i) any_edges |= edge_counts[i] != 0;
  if (!batch_layout(base,areas,count,any_edges ? edge_counts : NULL,out) || out->input_bytes > input_limit)
    return false;
  /* 若目的區域重疊，就交由逐區路徑維持原本的覆寫順序。 */
  for (unsigned i = 0; i < count; ++i) {
    const struct Region a = areas[i];
    for (unsigned j = 0; j < i; ++j) {
      const struct Region b = areas[j];
      if (a.x < b.x+b.w && b.x < a.x+a.w && a.y < b.y+b.h && b.y < a.y+a.h) return false;
    }
  }
  return true;
}

static size_t tile_bytes(struct Region source) {
  return (size_t)source.w * source.h * sizeof(uint32_t);
}

bool graphics_batch_share_sources(struct BatchLayout *out, unsigned count, size_t limit) {
  struct Region sources[GFX_DAMAGE_MAX_REGIONS];
  unsigned owner[GFX_DAMAGE_MAX_REGIONS];
  const unsigned all = out->source_copies;
  unsigned distinct = all;
  size_t input_bytes = out->input_bytes;
  for (unsigned i = 0; i < count; ++i) {
    sources[i] = out->tiles[i].source;
    owner[i] = i;
  }
  /* 優先減少共享頁空間。對齊後大小相同時，選擇能少複製最多像素的組合。 */
  for (;;) {
    size_t saved = 0, copy_saved = 0;
    unsigned keep = 0, discard = 0;
    struct Region best = {0};
    for (unsigned i = 0; i < count; ++i) {
      if (!(distinct & (1u << i))) continue;
      size_t first = tile_bytes(sources[i]);
      for (unsigned j = i + 1; j < count; ++j) {
        if (!(distinct & (1u << j))) continue;
        struct Region a = sources[i], b = sources[j];
        if (a.x >= b.x+b.w || b.x >= a.x+a.w || a.y >= b.y+b.h || b.y >= a.y+a.h) continue;
        size_t second = tile_bytes(sources[j]);
        struct Region region = graphics_bounds(a,b);
        size_t combined = tile_bytes(region);
        if (combined >= first + second) continue;
        size_t separate = graphics_batch_align(first) + graphics_batch_align(second);
        size_t merged = graphics_batch_align(combined);
        size_t bytes = first + second - combined;
        if (separate > merged + saved ||
            (separate == merged + saved && bytes > copy_saved)) {
          copy_saved = bytes;
          saved = separate - merged;
          keep = i;
          discard = j;
          best = region;
        }
      }
    }
    if (!copy_saved) break;
    input_bytes -= saved;
    distinct &= ~(1u << discard);
    sources[keep] = best;
    for (unsigned i = 0; i < count; ++i)
      if (owner[i] == discard) owner[i] = keep;
  }
  if (distinct == all || input_bytes + out->output_bytes > limit) return false;
  size_t offset = graphics_batch_align(count * sizeof(struct Region));
  for (unsigned i = 0; i < count; ++i) {
    struct BatchTile *tile = &out->tiles[i];
    tile->source = sources[owner[i]];
    if (owner[i] == i) {
      tile->input_offset = offset;
      offset += graphics_batch_align(tile_bytes(tile->source));
    } else tile->input_offset = out->tiles[owner[i]].input_offset;
  }
  out->input_bytes = offset;
  out->source_copies = distinct;
  return true;
}

bool graphics_scanout_share_sources(struct BatchLayout *layout, unsigned count) {
  if (count < 2 || count > GFX_DAMAGE_MAX_REGIONS) return false;
  for (unsigned i = 0; i < count; ++i)
    if (layout->tiles[i].edges) return false;
  return graphics_batch_share_sources(layout, count, SIZE_MAX);
}

bool graphics_panel_batch_layout(const struct FrameSpec *base,const struct Region *areas,unsigned count,
                                 size_t input_limit,struct BatchLayout *out) {
  if (count < 2 || base->format.red != 0x108 || base->format.green != 0x88 ||
      base->format.blue != 8 || base->format.alpha || graphics_layer_start(base->layer_rgba) ||
      (base->layer_rgba & GFX_THEME_EFFECT_MASK) ||
      !graphics_scanout_batch_layout(base,areas,count,NULL,SIZE_MAX,out)) return false;
  /* 重疊的取樣範圍只需上傳一次。先合併再檢查容量，目的區域仍不可重疊。 */
  graphics_scanout_share_sources(out,count);
  return out->input_bytes <= input_limit;
}

bool graphics_batch_shared_layout(const struct FrameSpec *base, const struct Region *areas,
                                  unsigned count, size_t limit, struct BatchLayout *out) {
  return batch_layout(base,areas,count,NULL,out) && graphics_batch_share_sources(out,count,limit);
}
/* 以合成器使用的反向取樣公式還原實體邊界，也適用於非整數縮放。 */
struct Region graphics_project(const struct FrameSpec *f, unsigned x, unsigned y,
                             unsigned right, unsigned bottom) {
  bool quarter = f->rotation == 90 || f->rotation == 270;
  unsigned w = quarter ? f->dh : f->dw, h = quarter ? f->dw : f->dh;
  unsigned l = ceiling(x, w, f->sw), r = ceiling(right, w, f->sw);
  unsigned t = ceiling(y, h, f->sh), b = ceiling(bottom, h, f->sh);
  switch (f->rotation) {
  case 90:
    return (struct Region){h - b, l, b - t, r - l};
  case 180:
    return (struct Region){w - r, h - b, r - l, b - t};
  case 270:
    return (struct Region){t, w - r, b - t, r - l};
  default:
    return (struct Region){l, t, r - l, b - t};
  }
}
struct Region graphics_orb_damage(struct DamageHistory *d, const struct FrameSpec *f) {
  const struct OrbSpec *orb=&f->orb;
  unsigned level=orb->level & ORB_LEVEL_MASK, previous=d->orb.level & ORB_LEVEL_MASK;
  if (previous>level) level=previous;
  d->orb=*orb;
  /* 霧帶中心的最大偏移與淡出寬度。縮小時也要涵蓋上一幀。 */
  unsigned ry=72+(level*2+6)/7;
  if (ry > VOICE_ORB_HEIGHT) ry = VOICE_ORB_HEIGHT;
  if (orb->level & ORB_RIBBON) ry = VOICE_RIBBON_HEIGHT;
  unsigned dx=(orb->span*236+239)/240+1, dy=(orb->span*ry+239)/240+1;
  unsigned x=orb->cx>dx?orb->cx-dx:0, y=orb->cy>dy?orb->cy-dy:0;
  unsigned r=orb->cx+dx+1, b=orb->cy+dy+1;
  return graphics_project(f,x,y,r<f->sw?r:f->sw,b<f->sh?b:f->sh);
}
struct Span { unsigned start, end; };

_Static_assert(sizeof(struct LayerRow) == 4 * sizeof(unsigned), "layer row size");

static bool ordered_layer_refs(const uint32_t *pixels, unsigned left, unsigned right) {
  /* 首尾均為有效索引。若區間含超出首尾的值，必有一次下降。 */
  unsigned middle = left + (right - left) / 2;
  if (pixels[left] > pixels[middle] || pixels[middle] > pixels[right - 1]) return false;
  for (unsigned start = left + 1; start < right;) {
    unsigned end = right - start > 64 ? start + 64 : right;
    unsigned unordered = 0;
    for (unsigned x = start; x < end; ++x) unordered |= pixels[x] < pixels[x - 1];
    if (unordered) return false;
    start = end;
  }
  return true;
}

/* 只在桌面像素或圖層的有無改變時，重新記錄該列引用的索引。遮擋或不連續索引都適用。 */
static struct LayerRow layer_row(const uint32_t *pixels, unsigned width) {
  unsigned left = layer_prefix(pixels, width, GFX_LAYER_INDEX_COUNT);
  if (left == width) return (struct LayerRow){width, 0, UINT32_MAX, 0, 0, 0};
  unsigned right = layer_end(pixels, left, width, GFX_LAYER_INDEX_COUNT);
  unsigned first = pixels[left] - GFX_LAYER_TAG;
  if (sequential_layer_refs(pixels + left, right - left))
    return (struct LayerRow){left, right, first, first + right - left, 1, 1};
  if (ordered_layer_refs(pixels,left,right))
    return (struct LayerRow){left, right, first, pixels[right - 1] - GFX_LAYER_TAG + 1, 0, 1};
  /* 無效索引大於所有有效索引。只遮罩最大值的無效候選，讓編譯器一次比對多個像素。 */
  unsigned first_index = first, last_index = first;
  for (unsigned x = left + 1; x < right; x++) {
    unsigned index = pixels[x] - GFX_LAYER_TAG;
    if (index < first_index) first_index = index;
    unsigned candidate = index < GFX_LAYER_INDEX_COUNT ? index : 0;
    if (candidate > last_index) last_index = candidate;
  }
  return (struct LayerRow){left, right, first_index, last_index + 1, 0, 0};
}

#ifdef __APPLE__
/* Apple 宿主只讀取單列，圖層及前一張畫面的配置仍由桌面持有。 */
struct LayerRow aos_graphics_layer_row(const uint32_t *pixels, unsigned width) {
  return layer_row(pixels, width);
}
#endif

/* 來源寫入與原有圖層無交集時，只有新寫入的圖層引用會使該列失效。 */
static bool affects_layer_row(const struct LayerRow *row, const uint32_t *pixels, struct Span written) {
  if (written.start < row->right && written.end > row->left) return true;
  unsigned count = written.end - written.start;
  return layer_prefix(pixels + written.start, count, GFX_LAYER_INDEX_COUNT) < count;
}

/* 來源列相同，只有位於有效圖層範圍的編碼像素需要取色。 */
static bool changed_index(uint32_t pixel, unsigned first, unsigned count,
                          const uint32_t *current, const uint32_t *prior) {
  unsigned offset = pixel - (0xfe000000u + first);
  return offset < count && current[first + offset] != prior[first + offset];
}

/* 僅在兩份圖層都包含的區段排除相同前後綴。增減長度時，增減的索引一律保留。 */
static struct Span changed_layer(const struct DamageHistory *d, const struct FrameSpec *f,
                                 const uint32_t *layer, struct LayerUpdate update) {
  unsigned common = d->count < f->layer_pixels ? d->count : f->layer_pixels;
  struct Span delta = {0, d->count > f->layer_pixels ? d->count : f->layer_pixels};
  if (!common || !d->layer || f->layer_rgba != d->rgba) return delta;
  if (d->count == f->layer_pixels && update.base_revision && update.base_revision == d->layer_revision &&
      update.first < update.end && update.end <= common) {
    common = update.end;
    delta = (struct Span){update.first,update.end};
  }
  const unsigned block = 64;
  while (common - delta.start >= block && same_pixels(layer + delta.start, d->layer + delta.start, block))
    delta.start += block;
  while (delta.start < common && layer[delta.start] == d->layer[delta.start]) delta.start++;
  if (delta.end == common) {
    while (delta.end - delta.start >= block && same_pixels(layer + delta.end - block, d->layer + delta.end - block, block))
      delta.end -= block;
    while (delta.end > delta.start && layer[delta.end - 1] == d->layer[delta.end - 1]) delta.end--;
  }
  return delta;
}

/* 畫面的多數穩定區域有連續相同的像素。先檢查端點，長段再成批比對。 */
static unsigned equal_prefix(const uint32_t *a, const uint32_t *b, unsigned count) {
  if (!count || a[0] != b[0]) return 0;
  unsigned n = 0;
  while (count - n >= 128 && same_pixels(a + n, b + n, 128)) n += 128;
  while (count - n >= 32 && same_pixels(a + n, b + n, 32)) n += 32;
  while (n < count && a[n] == b[n]) n++;
  return n;
}

static unsigned equal_suffix(const uint32_t *a, const uint32_t *b, unsigned count) {
  if (!count || a[count - 1] != b[count - 1]) return 0;
  unsigned remaining = count;
  while (remaining >= 128 && same_pixels(a + remaining - 128, b + remaining - 128, 128))
    remaining -= 128;
  while (remaining >= 32 && same_pixels(a + remaining - 32, b + remaining - 32, 32))
    remaining -= 32;
  while (remaining && a[remaining - 1] == b[remaining - 1]) remaining--;
  return count - remaining;
}

static bool pixel_changed(uint32_t pixel, uint32_t old, bool orb_row, struct Span delta,
                          const struct DamageHistory *d, const struct FrameSpec *f, const uint32_t *layer) {
  if (pixel != old || (orb_row && pixel == GFX_ORB_PIXEL)) return true;
  unsigned index = pixel & 0xffffff;
  return pixel >> 24 == 254 && index >= delta.start && index < delta.end &&
         (index >= f->layer_pixels || index >= d->count || !d->layer ||
          d->rgba != f->layer_rgba || layer[index] != d->layer[index]);
}

static bool orb_covers_row(const struct OrbSpec *orb, unsigned y) {
  unsigned radius = orb->span * (orb->level & ORB_RIBBON ? VOICE_RIBBON_HEIGHT : VOICE_ORB_HEIGHT) / 240 + 1;
  return orb->span && y + radius >= orb->cy && y <= orb->cy + radius;
}
struct Region graphics_bounds(struct Region a, struct Region b) {
  unsigned l = a.x < b.x ? a.x : b.x, t = a.y < b.y ? a.y : b.y;
  unsigned r = a.x + a.w > b.x + b.w ? a.x + a.w : b.x + b.w;
  unsigned end = a.y + a.h > b.y + b.h ? a.y + a.h : b.y + b.h;
  return (struct Region){l, t, r-l, end-t};
}

static struct Region project_damage(const struct FrameSpec *f, struct Region area) {
  unsigned l = area.x, t = area.y, r = l + area.w, b = t + area.h;
  bool quarter = f->rotation == 90 || f->rotation == 270;
  unsigned pw = quarter ? f->dh : f->dw, ph = quarter ? f->dw : f->dh;
  if (pw > f->sw || ph > f->sh) {
    /* 一軸放大、另一軸縮小時，雙線性取樣的實體像素中心也可能跨過多個來源像素。 */
    unsigned padx = ceiling(f->sw + pw, 1, 2 * pw), pady = ceiling(f->sh + ph, 1, 2 * ph);
    l = l > padx ? l - padx : 0;
    t = t > pady ? t - pady : 0;
    if (r < f->sw) r++;
    if (b < f->sh) b++;
  }
  if (t < f->bar_height + (f->bar_height + 3) / 4 && b > f->bar_height) {
    t = 0;
    l = l < 5 ? 0 : l - 5;
    r = r + 5 > f->sw ? f->sw : r + 5;
  }
  return graphics_project(f, l, t, r, b);
}

/* 原生桌面只在這個矩形填入光球標記。游標和其他浮層仍按各自的區塊比對。 */
struct Region graphics_orb_overlay_damage(struct DamageHistory *d, const struct FrameSpec *f) {
  const struct OrbSpec *orb = &f->orb;
  const struct OrbSpec *prior = &d->orb;
  if (!orb->span || orb->span > f->sw || orb->cx >= f->sw || orb->cy >= f->sh ||
      orb->span != prior->span || orb->cx != prior->cx || orb->cy != prior->cy ||
      ((orb->level ^ prior->level) & ORB_RIBBON) || !memcmp(orb,prior,sizeof *orb))
    return (struct Region){0};
  d->orb = *orb;
  unsigned radius = orb->span * (orb->level & ORB_RIBBON ? VOICE_RIBBON_HEIGHT : VOICE_ORB_HEIGHT) / 240;
  unsigned l = orb->cx > orb->span ? orb->cx - orb->span : 0;
  unsigned t = orb->cy > radius ? orb->cy - radius : 0;
  unsigned r = orb->cx + orb->span + 1, b = orb->cy + radius + 1;
  return project_damage(f,(struct Region){l,t,(r < f->sw ? r : f->sw)-l,(b < f->sh ? b : f->sh)-t});
}

enum { MAX_MERGE_EXPANSION = 8192 };

static struct Region intersection(struct Region a, struct Region b) {
  unsigned l = a.x > b.x ? a.x : b.x, t = a.y > b.y ? a.y : b.y;
  unsigned ar = a.x + a.w, br = b.x + b.w, ab = a.y + a.h, bb = b.y + b.h;
  unsigned r = ar < br ? ar : br, end = ab < bb ? ab : bb;
  return r > l && end > t ? (struct Region){l,t,r-l,end-t} : (struct Region){0};
}

static unsigned merge_expansion(struct Region a, struct Region b, struct Region merged,
                                struct Region shared) {
  return merged.w*merged.h - (a.w*a.h + b.w*b.h - shared.w*shared.h);
}

/* 把已涵蓋的交集移除，交集周圍的四條邊互不重疊。只檢查先前保留的區域。 */
static bool append_uncovered(const struct Region *areas, struct Region area,
                             unsigned first, unsigned retained, struct DamageRegions *out) {
  if (!area.w || !area.h) return true;
  for (unsigned i = first; i < retained; ++i) {
    struct Region shared = intersection(area, areas[i]);
    if (!shared.w) continue;
    unsigned r = shared.x + shared.w, b = shared.y + shared.h;
    const struct Region strips[] = {
      {area.x, area.y, area.w, shared.y-area.y},
      {area.x, b, area.w, area.y+area.h-b},
      {area.x, shared.y, shared.x-area.x, shared.h},
      {r, shared.y, area.x+area.w-r, shared.h},
    };
    for (unsigned j = 0; j < sizeof strips/sizeof *strips; ++j)
      if (!append_uncovered(areas, strips[j], i+1, retained, out)) return false;
    return true;
  }
  /* 只判斷覆蓋時，找到第一塊缺口即可結束。 */
  if (!out || out->count == GFX_DAMAGE_MAX_REGIONS) return false;
  out->areas[out->count++] = area;
  return true;
}

bool graphics_regions_cover(const struct DamageRegions *updates, const struct DamageRegions *patches) {
  for (unsigned i = 0; i < patches->count; ++i) {
    struct Region old = patches->areas[i];
    if (updates->count == 1) {
      struct Region area = updates->areas[0];
      if (area.x > old.x || area.y > old.y || area.x+area.w < old.x+old.w || area.y+area.h < old.y+old.h)
        return false;
    } else if (!append_uncovered(updates->areas, old, 0, updates->count, NULL)) return false;
  }
  return true;
}

static bool fit_disjoint(const struct Region *areas, unsigned count, struct DamageRegions *out) {
  /* 先保留哪一區會影響其餘矩形的切分。原順序超額或增加區數時，
     逐一改用其他區塊作為起點，最多試四次。相同區數保留先前順序。 */
  unsigned best = GFX_DAMAGE_MAX_REGIONS + 1;
  for (unsigned lead = 0; lead < count; ++lead) {
    struct DamageRegions split = {.count = 1, .areas = {areas[lead]}};
    bool fits = true;
    for (unsigned i = 0; i < count; ++i) {
      if (i == lead) continue;
      if (split.count >= best ||
          !append_uncovered(split.areas, areas[i], 0, split.count, &split)) {
        fits = false;
        break;
      }
    }
    if (fits && split.count < best) {
      *out = split;
      best = split.count;
      if (best <= count) break;
    }
  }
  return best <= GFX_DAMAGE_MAX_REGIONS;
}

/* 精確切分超過區數上限時，沿交集的四條邊試切。保留伸出最遠的窄條，
   其餘部分用一個矩形涵蓋，避免將整個包圍框送往 GPU。 */
static bool fit_crossing(const struct Region *areas, unsigned n, unsigned i, unsigned j,
                         struct DamageRegions *out) {
  struct Region a = areas[i], b = areas[j], box = graphics_bounds(a,b);
  struct Region shared = intersection(a,b);
  unsigned right = shared.x + shared.w, bottom = shared.y + shared.h;
  unsigned left_w = shared.x - box.x, right_w = box.x + box.w - right;
  unsigned top_h = shared.y - box.y, bottom_h = box.y + box.h - bottom;
  struct Region left = a.x < b.x ? a : b, top = a.y < b.y ? a : b;
  struct Region end = a.x+a.w > b.x+b.w ? a : b, low = a.y+a.h > b.y+b.h ? a : b;
  const struct { struct Region strip, body; } cuts[] = {
    {{box.x,left.y,left_w,left.h}, {shared.x,box.y,box.w-left_w,box.h}},
    {{right,end.y,right_w,end.h}, {box.x,box.y,box.w-right_w,box.h}},
    {{top.x,box.y,top.w,top_h}, {box.x,shared.y,box.w,box.h-top_h}},
    {{low.x,bottom,low.w,bottom_h}, {box.x,box.y,box.w,box.h-bottom_h}},
  };
  unsigned saved = MAX_MERGE_EXPANSION;
  for (unsigned k = 0; k < sizeof cuts / sizeof *cuts; ++k) {
    struct Region strip = cuts[k].strip, body = cuts[k].body;
    unsigned reduction = box.w*box.h - strip.w*strip.h - body.w*body.h;
    if (reduction <= saved) continue;
    /* 補畫的空白可能碰到其他區域，提交前檢查所有區塊仍互斥。 */
    struct DamageRegions trial = {.count = n};
    memcpy(trial.areas, areas, n * sizeof *areas);
    trial.areas[i] = strip;
    trial.areas[j] = body;
    bool valid = true;
    for (unsigned u = 0; u < n && valid; ++u)
      for (unsigned v = u + 1; v < n; ++v)
        if (intersection(trial.areas[u],trial.areas[v]).w) { valid = false; break; }
    if (valid) {
      *out = trial;
      saved = reduction;
    }
  }
  /* 四區已滿時，也比較合併另外兩區、留三區給交叉部分的成本。
     只有在合併框不碰兩條長帶時，兩邊的補畫面積才可直接比較。 */
  if (n == 4) {
    struct Region other[2];
    unsigned count = 0;
    for (unsigned k = 0; k < n; ++k)
      if (k != i && k != j) other[count++] = areas[k];
    struct Region group = graphics_bounds(other[0],other[1]);
    unsigned extra = merge_expansion(other[0],other[1],group,intersection(other[0],other[1]));
    if ((uint64_t)extra + saved + MAX_MERGE_EXPANSION < merge_expansion(a,b,box,shared) &&
        !intersection(group,a).w && !intersection(group,b).w) {
      struct Region trial[] = {a,b,group};
      struct DamageRegions exact;
      if (fit_disjoint(trial,3,&exact)) {
        *out = exact;
        return true;
      }
    }
  }
  return saved > MAX_MERGE_EXPANSION;
}

void graphics_add_region(struct DamageRegions *out, struct Region next) {
  if (!next.w || !next.h) return;
  if (!out->count) {
    out->areas[out->count++] = next;
    return;
  }
  if (out->count == 1) {
    struct Region first = out->areas[0], merged = graphics_bounds(first,next);
    struct Region shared = intersection(first,next);
    if (merge_expansion(first,next,merged,shared) <= MAX_MERGE_EXPANSION) {
      out->areas[0] = merged;
      return;
    }
    if (!shared.w) {
      out->areas[out->count++] = next;
      return;
    }
  }
  /* 合成器可能再次送入已標記區內的游標與圖層更新。
     完全涵蓋時保留現有切分，跳過候選區複製及兩兩合併。 */
  if (out->count > 1) {
    for (unsigned i = 0; i < out->count; ++i) {
      struct Region area = out->areas[i];
      if (area.x <= next.x && area.y <= next.y &&
          area.x + area.w >= next.x + next.w && area.y + area.h >= next.y + next.h)
        return;
    }
  }
  struct Region candidates[GFX_DAMAGE_MAX_REGIONS + 1];
  unsigned n = out->count;
  memcpy(candidates, out->areas, n * sizeof(*candidates));
  candidates[n++] = next;
  while (n > 1) {
    unsigned first = 0, second = 1, cheapest = UINT32_MAX;
    unsigned crossing_first = 0, crossing_second = 0, crossing_cost = UINT32_MAX;
    for (unsigned i = 0; i < n; i++) {
      for (unsigned j = i + 1; j < n; j++) {
        struct Region a = candidates[i], b = candidates[j], merged = graphics_bounds(a,b);
        struct Region shared = intersection(a,b);
        unsigned extra = merge_expansion(a,b,merged,shared);
        if (extra < cheapest) {
          cheapest = extra;
          first = i;
          second = j;
        }
        if (shared.w && extra < crossing_cost) {
          crossing_cost = extra;
          crossing_first = i;
          crossing_second = j;
        }
      }
    }
    if (n <= GFX_DAMAGE_MAX_REGIONS && cheapest > MAX_MERGE_EXPANSION) {
      if (crossing_cost == UINT32_MAX) break;
      if (fit_disjoint(candidates, n, out)) return;
      if (fit_crossing(candidates,n,crossing_first,crossing_second,out)) return;
      first = crossing_first;
      second = crossing_second;
    }
    candidates[first] = graphics_bounds(candidates[first], candidates[second]);
    candidates[second] = candidates[--n];
  }
  out->count = n;
  memcpy(out->areas, candidates, n * sizeof(*candidates));
}

/* 逐區回讀需各自等待 GPU。若變更已覆蓋包圍框至少四分之三，
   每省一次提交最多補畫 256 K 像素，避免高解析度下擴大太多。 */
/* 最多四區。每組必含尚未處理的第一區，避免重複排列。
   先減少提交次數，同次數時選擇補畫面積最少的組合。 */
static void dense_groups(const struct DamageRegions *input, unsigned remaining,
                         struct DamageRegions *work, size_t cost,
                         struct DamageRegions *best, size_t *best_cost) {
  if (!remaining) {
    if (work->count < best->count || (work->count == best->count && cost < *best_cost)) {
      *best = *work;
      *best_cost = cost;
    }
    return;
  }
  if (work->count >= best->count) return;
  unsigned first = remaining & -remaining;
  for (unsigned mask = remaining; mask; mask = (mask - 1) & remaining) {
    if (!(mask & first)) continue;
    struct Region box = {0};
    size_t covered = 0;
    unsigned count = 0;
    for (unsigned i = 0; i < input->count; ++i) {
      if (!(mask & (1u << i))) continue;
      struct Region part = input->areas[i];
      box = count ? graphics_bounds(box,part) : part;
      covered += (size_t)part.w * part.h;
      ++count;
    }
    size_t pixels = (size_t)box.w * box.h, extra = pixels - covered;
    if (extra > pixels / 4 || extra > (count - 1) * 256u * 1024u) continue;
    unsigned i = 0;
    while (i < work->count && !intersection(box,work->areas[i]).w) ++i;
    if (i < work->count) continue;
    work->areas[work->count++] = box;
    dense_groups(input,remaining ^ mask,work,cost + extra,best,best_cost);
    --work->count;
    if (best->count == work->count + 1) return;
  }
}

bool graphics_merge_dense_tiles(struct DamageRegions *updates, unsigned batched) {
  if (updates->count > GFX_DAMAGE_MAX_REGIONS || batched >= updates->count ||
      updates->count - batched < 2) return false;
  struct DamageRegions work = *updates, best = *updates;
  work.count = batched;
  size_t cost = 0;
  dense_groups(updates,(1u << updates->count) - (1u << batched),&work,0,&best,&cost);
  if (best.count == updates->count) return false;
  *updates = best;
  return true;
}

struct DamageBand { struct Region area; unsigned covered; };

static unsigned band_budget(const struct FrameSpec *f) {
  // 逐列累加的是邏輯像素，以輸出倍率換算成與面板合併一致的上限。
  uint64_t panel = (uint64_t)f->dw * f->dh, logical = (uint64_t)f->sw * f->sh;
  return panel > MAX_MERGE_EXPANSION ? (unsigned)(logical * MAX_MERGE_EXPANSION / panel)
                                    : (unsigned)logical;
}

static void add_line(struct DamageRegions *regions, const struct FrameSpec *f,
                     struct DamageBand *band, unsigned budget, unsigned y, unsigned l, unsigned r) {
  struct Region line = {l, y, r-l, 1};
  if (band->area.h) {
    struct Region old = band->area;
    if (y == old.y + old.h && r >= old.x && l <= old.x + old.w) {
      struct Region joined = graphics_bounds(old, line);
      unsigned covered = band->covered + line.w;
      // 累計整段尚未變更的像素，避免細長更新延伸時逐列放大整個區域。
      // 從長橫邊轉入窄側邊時立即分帶，避免沿用上一段的寬度填滿背景。
      // 短暫的窄段仍可由 graphics_add_region 依實際合併成本重新接回。
      bool narrows = old.w >= 2 * line.w && old.w - line.w >= 32;
      if (!narrows && joined.w*joined.h - covered <= budget) {
        *band = (struct DamageBand){joined, covered};
        return;
      }
    }
    graphics_add_region(regions, project_damage(f, old));
  }
  *band = (struct DamageBand){line, line.w};
}

/* 窄欄須至少省去一整個 32 像素比對區塊，才值得多提交一段。
   兩端各有一個變動畫素。寬列沿用原有門檻，避免錯過分散的變更。 */
enum { NARROW_GAP = 32, MIN_SPLIT_WIDTH = NARROW_GAP + 2 };

/* 先檢查中點、四分點，長列才加查各區段的中點。探測只定位候選空隙，
   仍須比對整段像素，不能由單一樣本判定整區不變。 */
static unsigned gap_probe(unsigned length, unsigned probe) {
  /* 依序取八分之 4、2、6、3、5、1、7，避免原生加速入口依賴外部查表位址。 */
  unsigned eighth = (0x7153624u >> (probe * 4)) & 7u;
  return length * eighth / 8;
}

/* 桌面與圖層同時變動或索引不連續時，原始像素相同仍可能需要重畫。 */
struct LayerDiff {
  const struct DamageHistory *history;
  const struct FrameSpec *frame;
  const uint32_t *layer;
  struct Span delta;
  bool orb_row;
};

static bool mixed_changed(const struct LayerDiff *diff, uint32_t pixel, uint32_t old) {
  return pixel_changed(pixel, old, diff->orb_row, diff->delta, diff->history, diff->frame, diff->layer);
}

/* 一次略過 32 個未變動的原生像素。遇到任何圖層引用或動畫標記即退回逐點核對。 */
static inline bool unchanged_block(const uint32_t *current, const uint32_t *prior) {
  uint32_t check = 0;
  for (unsigned i = 0; i < 32; ++i) {
    uint32_t pixel = current[i];
    check |= (pixel ^ prior[i]) | ((pixel >> 24) == 254) | (pixel == GFX_ORB_PIXEL);
  }
  return !check;
}

static struct Span middle_gap(const uint32_t *current, const uint32_t *prior,
                              unsigned length, const struct LayerDiff *diff) {
  if (length >= MIN_SPLIT_WIDTH) {
    // 短列內足夠寬的空隙一定跨過中點，常見於窄欄兩側邊線。
    unsigned minimum = length < 2 * NARROW_GAP ? NARROW_GAP : 16;
    unsigned probes = length < 2 * NARROW_GAP ? 1 : length >= 256 ? 7 : 3;
    for (unsigned probe = 0; probe < probes; ++probe) {
      unsigned mid = gap_probe(length, probe);
      if (diff) {
        if (mixed_changed(diff, current[mid], prior[mid])) continue;
        /* 兩端已確認變動，拆開後的新端點也符合此條件。 */
        unsigned start = mid, end = mid + 1;
        while (start >= 32 && unchanged_block(current + start - 32, prior + start - 32)) start -= 32;
        while (length - end >= 32 && unchanged_block(current + end, prior + end)) end += 32;
        while (!mixed_changed(diff, current[start-1], prior[start-1])) --start;
        while (!mixed_changed(diff, current[end], prior[end])) ++end;
        if (end - start >= minimum) return (struct Span){start, end};
        continue;
      }
      if (current[mid] != prior[mid]) continue;
      unsigned start = mid - equal_suffix(current, prior, mid);
      unsigned end = mid + 1 + equal_prefix(current + mid + 1, prior + mid + 1, length - mid - 1);
      if (end - start >= minimum) return (struct Span){start, end};
    }
  }
  return (struct Span){length, length};
}

static inline bool split_span(struct Span *span, struct Span *extra, bool keep_right,
                              const uint32_t *current, const uint32_t *prior, unsigned first, const struct LayerDiff *diff) {
  unsigned l = span->start, r = span->end;
  if (r - l < MIN_SPLIT_WIDTH) return false;
  struct Span inner = middle_gap(current + (l - first), prior + (l - first), r - l, diff);
  if (inner.end == r - l) return false;
  struct Span left = {l, l + inner.start}, right = {l + inner.end, r};
  *span = keep_right ? right : left;
  *extra = keep_right ? left : right;
  return true;
}

/* 最外兩段固定留在第 0、1 帶，避免中段消失時換帶。
   優先檢查左右兩側，再把剩餘名額分給同側仍可拆開的片段。 */
static void damage_line(struct DamageRegions *regions, const struct FrameSpec *f,
                     struct DamageBand *bands, unsigned budget, unsigned y,
                     const uint32_t *current, const uint32_t *prior,
                     const uint32_t *row, uint32_t *previous, struct LayerRow *index,
                     unsigned first, unsigned end, const struct LayerDiff *diff) {
  struct Span gap = middle_gap(current, prior, end - first, diff);
  if (gap.end == end - first) {
    add_line(regions, f, &bands[0], budget, y, first, end);
    if (index && affects_layer_row(index, row, (struct Span){first, end}))
      *index = layer_row(row, f->sw);
    if (previous) memcpy(previous + first, row + first, (end - first) * sizeof(*row));
    return;
  }
  struct Span spans[GFX_DAMAGE_MAX_REGIONS] = {{first, first + gap.start}, {first + gap.end, end}};
  unsigned count = 2, split = 0;
  for (unsigned i = 0; i < 2; ++i) {
    if (split_span(&spans[i], &spans[count], i == 1, current, prior, first, diff)) {
      split = i;
      ++count;
    }
  }
  /* 唯一拆成功的一側產生兩個新片段，另一側已經探測過。 */
  if (count == 3 && count < GFX_DAMAGE_MAX_REGIONS &&
      (split_span(&spans[split], &spans[count], split == 1, current, prior, first, diff) ||
       split_span(&spans[2], &spans[count], false, current, prior, first, diff)))
    ++count;
  bool rebuild = false;
  for (unsigned i = 0; i < count; ++i) {
    struct Span part = spans[i];
    add_line(regions, f, &bands[i], budget, y, part.start, part.end);
    if (index && !rebuild) rebuild = affects_layer_row(index, row, part);
    if (previous) memcpy(previous + part.start, row + part.start, (part.end - part.start) * sizeof(*row));
  }
  if (rebuild) *index = layer_row(row, f->sw);
}

/* 圖層和光球沿用時，各塊來源可獨立比對，避免跨過同一列的大片空隙。 */
static struct Region damage_source_regions(struct DamageHistory *d, const struct FrameSpec *f,
                                           const uint32_t *pixels, struct DamageRegions *regions,
                                           const struct DamageRegions *source, unsigned budget,
                                           bool projected_layer, bool canvas_unchanged) {
  struct Region whole = {0};
  struct LayerRow *rows = (void *)(d->screen + (size_t)f->sw * f->sh);
  for (unsigned i = 0; i < source->count; i++) {
    struct Region a = source->areas[i];
    struct DamageBand bands[GFX_DAMAGE_MAX_REGIONS] = {0};
    if (a.x >= f->sw || a.y >= f->sh || !a.w || !a.h) continue;
    if (a.w > f->sw - a.x) a.w = f->sw - a.x;
    if (a.h > f->sh - a.y) a.h = f->sh - a.y;
    if (projected_layer) {
      whole = whole.h ? graphics_bounds(whole, a) : a;
      if (regions) graphics_add_region(regions, project_damage(f, a));
      if (canvas_unchanged) continue;
    }
    unsigned right = a.x + a.w;
    for (unsigned y = a.y; y < a.y + a.h; y++) {
      size_t offset = (size_t)y * f->sw;
      const uint32_t *row = pixels + offset;
      uint32_t *previous = d->screen + offset;
      unsigned first = a.x + equal_prefix(row + a.x, previous + a.x, a.w);
      if (first == right) continue;
      unsigned end = right - equal_suffix(row + first, previous + first, right - first);
      struct Region line = {first, y, end - first, 1};
      whole = whole.h ? graphics_bounds(whole, line) : line;
      if (regions && !projected_layer) {
        damage_line(regions, f, bands, budget, y, row + first, previous + first, row, previous,
                 f->layer_pixels ? &rows[y] : NULL, first, end, NULL);
      } else {
        if (f->layer_pixels && affects_layer_row(&rows[y], row, (struct Span){first, end}))
          rows[y] = layer_row(row, f->sw);
        memcpy(previous + first, row + first, line.w * sizeof(*row));
      }
    }
    if (regions)
      for (unsigned j = 0; j < GFX_DAMAGE_MAX_REGIONS; j++)
        if (bands[j].area.h) graphics_add_region(regions, project_damage(f, bands[j].area));
  }
  return whole;
}

static struct Span source_columns(const struct DamageRegions *source, unsigned y, unsigned width,
                                  unsigned *next_dirty) {
  struct Span columns = {width, 0};
  for (unsigned i = 0; i < source->count; i++) {
    struct Region a = source->areas[i];
    if (a.x >= width || !a.w || !a.h) continue;
    if (y < a.y) {
      if (next_dirty && a.y < *next_dirty) *next_dirty = a.y;
      continue;
    }
    if (y - a.y >= a.h) continue;
    if (next_dirty) *next_dirty = y + 1;
    unsigned right = a.w < width - a.x ? a.x + a.w : width;
    if (a.x < columns.start) columns.start = a.x;
    if (right > columns.end) columns.end = right;
  }
  return columns;
}

/* 版本與尺寸相同才沿用分區。先檢查完整清單，異常時仍可回退至原本的連續複製。 */
static bool usable_patches(const struct DamageHistory *d,struct LayerUpdate update,bool ordered) {
  if (!update.patches || !update.patch_count || update.patch_count>GFX_LAYER_PATCH_LIMIT ||
      !update.base_revision || update.base_revision!=d->layer_revision ||
      update.first>=update.end || update.end>d->count) return false;
  unsigned first=update.end,end=0;
  uint64_t total=0;
  for (unsigned i=0;i<update.patch_count;i++) {
    struct LayerPatch p=update.patches[i];
    if (!p.width || !p.rows || p.stride<p.width || p.first<update.first ||
        p.first>=update.end || p.width>update.end-p.first ||
        p.rows-1>(update.end-p.first-p.width)/p.stride) return false;
    if (ordered && p.first<end) return false;
    unsigned limit=p.first+(p.rows-1)*p.stride+p.width;
    if (p.first<first) first=p.first;
    if (limit>end) end=limit;
    total+=(uint64_t)p.width*p.rows;
  }
  if (first!=update.first || end!=update.end) return false;
  /* 單一矩形無論多寬都可裁切比對。超過四分之三時同步歷史圖層
     仍以一次連續複製為優先，避免對整頁捲動做數百次大型複製。 */
  if (update.patch_count==1 && update.patches[0].rows>1)
    return ordered || total*4<=3ULL*(end-first);
  return total*2<end-first;
}

static inline unsigned patch_end(struct LayerPatch p) {
  return p.first+(p.rows-1)*p.stride+p.width;
}

/* WebView 的色段依像素索引排列。只比對這一列實際涵蓋的色段，略過中間未更新的列。 */
static bool patch_bounds(struct LayerUpdate update,unsigned *start,unsigned *end) {
  const struct LayerPatch *p=update.patches;
  /* 單一矩形涵蓋整個 delta。可見範圍只碰到一條時，一次取餘數
     就能找到左右邊界。跨越多條的列仍要檢查最後一條的位置。 */
  if (update.patch_count==1) {
    unsigned offset=(*start-p->first)%p->stride;
    unsigned at=*start-offset;
    if (offset>=p->width) {
      at+=p->stride;
      *start=at;
      if (*start>=*end) return false;
    }
    if (*end-at<=p->stride) {
      if (*end-at>p->width) *end=at+p->width;
    } else {
      unsigned tail=(*end-1-at)%p->stride;
      if (tail>=p->width) *end-=tail+1-p->width;
    }
    return true;
  }
  unsigned lo=0,hi=update.patch_count;
  while (lo<hi) {
    unsigned mid=(lo+hi)/2;
    if (patch_end(p[mid])<=*start) lo=mid+1;
    else hi=mid;
  }
  if (lo==update.patch_count || p[lo].first>=*end) return false;
  if (*start<p[lo].first) *start=p[lo].first;
  else if (p[lo].rows>1) {
    unsigned offset=(*start-p[lo].first)%p[lo].stride;
    if (offset>=p[lo].width) *start+=p[lo].stride-offset;
    if (*start>=*end) return false;
  }
  hi=update.patch_count;
  while (lo+1<hi) {
    unsigned mid=(lo+hi)/2;
    if (p[mid].first<*end) lo=mid;
    else hi=mid;
  }
  unsigned limit=patch_end(p[lo]);
  if (*end>limit) *end=limit;
  else if (p[lo].rows>1) {
    unsigned offset=(*end-1-p[lo].first)%p[lo].stride;
    if (offset>=p[lo].width) *end-=offset+1-p[lo].width;
  }
  return true;
}

/* 同一來源列的多處更新，例如左右捲軸。分區的線性索引範圍會交錯，
   不能直接在清單上二分搜尋。只接受相同步距、沒有跨越列尾的矩形。 */
struct LayerColumns {
  unsigned stride, count;
  struct { unsigned from, to, x, width; } part[GFX_DAMAGE_MAX_REGIONS];
};

static unsigned layer_columns(struct LayerColumns *out,const struct DamageHistory *d,
                              struct LayerUpdate update) {
  if (update.patch_count<2 || update.patch_count>GFX_DAMAGE_MAX_REGIONS ||
      !usable_patches(d,update,false)) return 0;
  unsigned stride=update.patches[0].stride;
  for (unsigned i=0;i<update.patch_count;i++) {
    struct LayerPatch p=update.patches[i];
    if (p.stride!=stride) return 0;
    unsigned x=p.first%stride;
    if (p.width>stride-x) return 0;
    out->part[i].from=p.first-x;
    out->part[i].to=out->part[i].from+(p.rows-1)*stride;
    out->part[i].x=x;
    out->part[i].width=p.width;
  }
  out->stride=stride;
  return update.patch_count;
}

/* 每個來源區間各自裁切，縮放造成的跳號和重複取樣都以實際索引核對。
   回傳桌面可見範圍，並保留各分區自己的垂直帶。 */
static struct Span column_damage(const struct LayerColumns *cols, unsigned base, struct Span delta,
                                 const struct LayerRow *ref,const uint32_t *row,
                                 const uint32_t *layer,const uint32_t *old,
                                 struct DamageRegions *regions,const struct FrameSpec *f,
                                 struct DamageBand *bands,unsigned budget,unsigned y) {
  struct Span result={ref->right,0};
  for (unsigned i=0;i<cols->count;i++) {
    if (base<cols->part[i].from || base>cols->part[i].to) continue;
    unsigned begin=base+cols->part[i].x, end=begin+cols->part[i].width;
    if (begin<delta.start) begin=delta.start;
    if (end>delta.end) end=delta.end;
    if (begin>=end) continue;
    unsigned l,r;
    if (ref->sequential) {
      begin+=equal_prefix(layer+begin,old+begin,end-begin);
      if (begin==end) continue;
      end-=equal_suffix(layer+begin,old+begin,end-begin);
      l=ref->left+(begin-ref->first_index);
      r=ref->left+(end-ref->first_index);
    } else {
      l=layer_lower_bound(row,ref->left,ref->right,begin);
      r=layer_lower_bound(row,l,ref->right,end);
      while (l<r && !changed_index(row[l],begin,end-begin,layer,old)) ++l;
      if (l==r) continue;
      while (!changed_index(row[r-1],begin,end-begin,layer,old)) --r;
    }
    if (l<result.start) result.start=l;
    if (r>result.end) result.end=r;
    if (regions) add_line(regions,f,&bands[i],budget,y,l,r);
  }
  return result;
}

static bool store_patches(struct DamageHistory *d,const uint32_t *layer,struct LayerUpdate update) {
  if (!usable_patches(d,update,false)) return false;
  for (unsigned i=0;i<update.patch_count;i++) {
    struct LayerPatch p=update.patches[i];
    for (unsigned row=0,at=p.first;row<p.rows;row++,at+=p.stride)
      memcpy(d->layer+at,layer+at,(size_t)p.width*sizeof *layer);
  }
  return true;
}

static void store_layer(struct DamageHistory *d, const struct FrameSpec *f, const uint32_t *layer,
                        uint64_t revision, struct Span delta, struct LayerUpdate update) {
  const unsigned count = f->layer_pixels;
  /* 拖曳視窗時容許小幅增減。只在擴大時預留空間，關閉圖層立刻回收。 */
  enum { MAX_SLACK = 1024 * 1024 / sizeof(uint32_t) };
  const unsigned slack = count / 8 < MAX_SLACK ? count / 8 : MAX_SLACK;
  if ((!count && d->layer) || (count && !d->layer) || count > d->layer_capacity ||
      d->layer_capacity - count > 2 * slack) {
    unsigned capacity = count;
    if (d->layer && count > d->layer_capacity && count < GFX_MAX_PIXELS)
      capacity += slack < GFX_MAX_PIXELS - count ? slack : GFX_MAX_PIXELS - count;
    free(d->layer);
    d->layer = capacity ? malloc(capacity * sizeof(*layer)) : NULL;
    if (!d->layer && capacity > count) {
      capacity = count;
      d->layer = malloc(count * sizeof(*layer));
    }
    d->layer_capacity = d->layer ? capacity : 0;
    delta = (struct Span){0, count};
    update.patch_count=0;
  }
  /* 縮小時差異涵蓋已移除的尾端，不能從新圖層讀取該段。 */
  if (delta.end > count) delta.end = count;
  if (d->layer && delta.start < delta.end &&
      !(update.patch_count && d->count==count && d->rgba==f->layer_rgba && store_patches(d,layer,update))) {
    memcpy(d->layer + delta.start, layer + delta.start, (delta.end - delta.start) * sizeof(*layer));
  }
  d->count = f->layer_pixels;
  d->rgba = f->layer_rgba;
  d->layer_revision = revision;
}

struct Region graphics_damage_refresh(struct DamageHistory *d, const struct FrameSpec *f,
                                       const uint32_t *pixels, const uint32_t *layer,
                                       uint64_t layer_revision, struct LayerUpdate update) {
  const size_t count = (size_t)f->sw * f->sh;
  const bool reuse = d->screen && d->width == f->sw && d->height == f->sh;
  if (!reuse) {
    free(d->screen);
    d->screen = malloc(count * sizeof(*pixels) + f->sh * sizeof(struct LayerRow));
  }
  if (d->screen) {
    struct LayerRow *rows = (void *)(d->screen + count);
    if (!reuse || (f->layer_pixels && !d->count)) {
      memcpy(d->screen, pixels, count * sizeof(*pixels));
      if (f->layer_pixels)
        for (unsigned y = 0; y < f->sh; ++y)
          rows[y] = layer_row(pixels + (size_t)y * f->sw, f->sw);
    } else {
      /* 輸出模式變動不會影響邏輯列索引。只同步有變化的來源區段。 */
      enum { ROWS_PER_BLOCK = 16 };
      for (unsigned first = 0; first < f->sh; first += ROWS_PER_BLOCK) {
        unsigned height = f->sh - first;
        if (height > ROWS_PER_BLOCK) height = ROWS_PER_BLOCK;
        size_t offset = (size_t)first * f->sw;
        size_t bytes = (size_t)height * f->sw * sizeof(*pixels);
        uint32_t *prior = d->screen + offset;
        const uint32_t *current = pixels + offset;
        if (!memcmp(prior, current, bytes)) continue;
        /* 無圖層時不需維護列索引，直接複製比再次尋找差異便宜。 */
        if (!f->layer_pixels) {
          memcpy(prior, current, bytes);
          continue;
        }
        /* 取樣只決定要不要逐列切分，不能用來判定整塊相同。 */
        size_t last = (size_t)height * f->sw - 1;
        if (current[0] != prior[0] && current[last] != prior[last] &&
            current[last / 2] != prior[last / 2]) {
          for (unsigned i = 0; i < height; ++i) {
            size_t at = (size_t)i * f->sw;
            if (!same_pixels(prior + at, current + at, f->sw))
              rows[first + i] = layer_row(current + at, f->sw);
          }
          memcpy(prior, current, bytes);
          continue;
        }
        for (unsigned i = 0; i < height; ++i) {
          const uint32_t *row = current + (size_t)i * f->sw;
          uint32_t *previous = prior + (size_t)i * f->sw;
          if (!memcmp(row, previous, f->sw * sizeof(*row))) continue;
          unsigned left = equal_prefix(row, previous, f->sw);
          unsigned end = f->sw - equal_suffix(row + left, previous + left, f->sw - left);
          if (affects_layer_row(&rows[first + i], row, (struct Span){left, end}))
            rows[first + i] = layer_row(row, f->sw);
          memcpy(previous + left, row + left, (end - left) * sizeof(*row));
        }
      }
    }
  }
  struct Span delta = {0, f->layer_pixels};
  if (f->layer_pixels == d->count) {
    if (layer_revision && layer_revision == d->layer_revision) delta = (struct Span){0};
    else if (update.base_revision && update.base_revision == d->layer_revision &&
             update.first < update.end && update.end <= d->count)
      delta = (struct Span){update.first, update.end};
  }
  store_layer(d, f, layer, layer_revision, delta, update);
  d->width = f->sw;
  d->height = f->sh;
  d->dw = f->dw;
  d->dh = f->dh;
  d->rotation = f->rotation;
  d->bar = f->bar_height;
  d->format = f->format;
  d->orb = f->orb;
  return (struct Region){0, 0, f->dw, f->dh};
}

/* 兩端為已知引用。每 32 像素抽查一次，碰到非引用才確認整段邊界。
   找到短空隙後從下一個引用重新起算，避免重複檢查。 */
static inline struct Span narrow_occlusion(const uint32_t *pixels, unsigned left, unsigned right) {
  for (unsigned x = left + NARROW_GAP; x < right; x += NARROW_GAP) {
    if (pixels[x] - GFX_LAYER_TAG < GFX_LAYER_INDEX_COUNT) continue;
    unsigned start = layer_end(pixels, left, x, GFX_LAYER_INDEX_COUNT);
    unsigned end = x + layer_prefix(pixels + x, right - x, GFX_LAYER_INDEX_COUNT);
    if (end - start >= NARROW_GAP) return (struct Span){start, end};
    x = end;
  }
  return (struct Span){0};
}

/* 由左至右確認遮擋，保留區域預算允許的最寬空隙。各段依座標排序，
   讓相鄰列能合併，且不會漏掉兩段遮擋間僅一像素的可見區域。 */
static unsigned layer_occlusions(const struct LayerRow *row, const uint32_t *pixels,
                                 struct Span gaps[GFX_DAMAGE_MAX_REGIONS - 1]) {
  if (row->ordered) return 0;
  unsigned count = 0, left = row->left;
  while (row->right - left >= MIN_SPLIT_WIDTH) {
    struct Span gap = narrow_occlusion(pixels, left, row->right);
    if (!gap.end) break;
    left = gap.end;
    if (count == GFX_DAMAGE_MAX_REGIONS - 1) {
      unsigned smallest = 0;
      for (unsigned i = 1; i < count; ++i)
        if (gaps[i].end - gaps[i].start < gaps[smallest].end - gaps[smallest].start)
          smallest = i;
      unsigned minimum = gaps[smallest].end - gaps[smallest].start;
      if (gap.end - gap.start <= minimum) {
        if (row->right - left <= minimum + 2) break;
        continue;
      }
      for (unsigned i = smallest + 1; i < count; ++i) gaps[i - 1] = gaps[i];
      --count;
    }
    gaps[count++] = gap;
  }
  return count;
}

/* 大面積的不規則更新可能因局部合併形成過大的矩形。另以最多 64 個
   水平帶記錄各列的完整外界，從中選出至多四個不相交的面板區域。 */
enum { STRIPS = 64 };
struct Strips { struct Region rows[STRIPS]; };

static void fit_strips(const struct FrameSpec *f, struct Strips *s,struct DamageRegions *regions) {
  unsigned original=0;
  for (unsigned i=0;i<regions->count;i++) original+=regions->areas[i].w*regions->areas[i].h;
  if (original<128*1024) return;
  unsigned n=0;
  for (unsigned i=0;i<STRIPS;i++) if (s->rows[i].w) {
    struct Region r=project_damage(f,s->rows[i]);
    if (r.w && r.h) s->rows[n++]=r;
  }
  if (n<2) return;
  unsigned cost[2][STRIPS+1]={{0}};
  uint8_t cut[GFX_DAMAGE_MAX_REGIONS+1][STRIPS+1];
  unsigned best=original,bands=0;
  struct Region prefix=s->rows[0];
  for (unsigned i=0;i<n;i++) {
    prefix=graphics_bounds(prefix,s->rows[i]);
    cost[1][i+1]=prefix.w*prefix.h;
    cut[1][i+1]=0;
  }
  for (unsigned k=2;k<=GFX_DAMAGE_MAX_REGIONS && k<=n;k++) {
    for (unsigned end=k;end<=n;end++) {
      unsigned min=UINT32_MAX;
      struct Region box=s->rows[end-1];
      for (unsigned i=end;i>=k;i--) {
        box=graphics_bounds(box,s->rows[i-1]);
        if (box.w*box.h>=min) break;
        unsigned total=cost[(k-1)%2][i-1]+box.w*box.h;
        if (total<min) {min=total;cut[k][end]=(uint8_t)(i-1);}
      }
      cost[k%2][end]=min;
    }
    if (cost[k%2][n]+MAX_MERGE_EXPANSION<best) {best=cost[k%2][n];bands=k;}
  }
  if (!bands) return;
  struct DamageRegions candidate={.count=bands};
  while (bands) {
    unsigned start=cut[bands][n];
    struct Region box=s->rows[--n];
    while (n>start) box=graphics_bounds(box,s->rows[--n]);
    /* 縮放取樣與狀態列可能延伸到相鄰投影，遇到重疊沿用原分區。 */
    for (unsigned i=bands;i<candidate.count;i++)
      if (intersection(candidate.areas[i],box).w) return;
    candidate.areas[--bands]=box;
  }
  *regions=candidate;
}

struct Region graphics_damage_with_layer_update(struct DamageHistory *d,
                                                const struct FrameSpec *f, const uint32_t *pixels,
                                                const uint32_t *layer, struct DamageRegions *regions,
                                                const struct DamageRegions *source, uint64_t layer_revision,
                                                struct LayerUpdate layer_update) {
  if (regions) regions->count = 0;
  if (!d->screen || d->width != f->sw || d->height != f->sh || d->dw != f->dw || d->dh != f->dh ||
      d->rotation != f->rotation || d->bar != f->bar_height || memcmp(&d->format,&f->format,sizeof d->format)) {
    struct Region panel = graphics_damage_refresh(d,f,pixels,layer,layer_revision,layer_update);
    if (regions) regions->areas[regions->count++] = panel;
    return panel;
  }
  unsigned l = f->sw, t = f->sh, r = 0, b = 0;
  struct DamageBand bands[GFX_DAMAGE_MAX_REGIONS] = {0};
  unsigned budget = regions ? band_budget(f) : 0;
  struct OrbSpec old_orb=d->orb;
  bool orb_changed=memcmp(&old_orb,&f->orb,sizeof f->orb)!=0;
  d->orb=f->orb;
  bool retained = layer_revision && layer_revision == d->layer_revision &&
                  d->layer && f->layer_pixels == d->count && f->layer_rgba == d->rgba;
  /* 畫布未動時，整層更新也只會影響仍引用圖層的列。
     沿用列索引與取樣邊界，不逐像素比對影片。遮住的內容仍須同步歷史。 */
  if (source && !source->count && !orb_changed && !retained && d->layer &&
      f->layer_pixels == d->count && f->layer_rgba == d->rgba &&
      layer_update.base_revision && layer_update.base_revision == d->layer_revision &&
      !layer_update.first && layer_update.end == d->count && d->count && !usable_patches(d,layer_update,false)) {
    const struct LayerRow *rows = (const void *)(d->screen + (size_t)f->sw * f->sh);
    store_layer(d, f, layer, layer_revision, (struct Span){0,d->count}, layer_update);
    for (unsigned y = 0; y < f->sh; ++y) {
      const struct LayerRow *row = &rows[y];
      if (row->first_index >= d->count) continue;
      if (row->left < l) l = row->left;
      if (row->right > r) r = row->right;
      if (y < t) t = y;
      b = y + 1;
      if (regions) {
        struct Span gaps[GFX_DAMAGE_MAX_REGIONS - 1];
        unsigned count = layer_occlusions(row, d->screen + (size_t)y * f->sw, gaps);
        add_line(regions, f, &bands[0], budget, y, row->left, count ? gaps[0].start : row->right);
        if (count) add_line(regions, f, &bands[1], budget, y, gaps[count-1].end, row->right);
        for (unsigned i = 1; i < count; ++i)
          add_line(regions, f, &bands[i + 1], budget, y, gaps[i - 1].end, gaps[i].start);
      }
    }
    if (!r) return (struct Region){0};
    if (regions) {
      graphics_add_region(regions, project_damage(f, bands[0].area));
      for (unsigned i = 1; i < GFX_DAMAGE_MAX_REGIONS; ++i)
        if (bands[i].area.h) graphics_add_region(regions, project_damage(f, bands[i].area));
    }
    return project_damage(f, (struct Region){l, t, r-l, b-t});
  }
  bool projected_layer = source && !orb_changed && layer_update.projected && !retained &&
                         d->layer && f->layer_pixels == d->count && f->layer_rgba == d->rgba &&
                         layer_update.base_revision && layer_update.base_revision == d->layer_revision &&
                         layer_update.first < layer_update.end && layer_update.end <= d->count;
  struct Span delta = projected_layer ? (struct Span){layer_update.first,layer_update.end} :
                      retained ? (struct Span){0} : changed_layer(d, f, layer, layer_update);
  bool can_patch = !retained && !projected_layer && f->layer_pixels == d->count &&
                   f->layer_rgba == d->rgba;
  bool ordered_patches = can_patch && usable_patches(d,layer_update,true);
  struct LayerColumns cols;
  cols.count=can_patch && !ordered_patches ? layer_columns(&cols,d,layer_update) : 0;
  bool sparse = source && !orb_changed && delta.start == delta.end;
  bool by_source = projected_layer || (sparse && source->count > 1);
  struct Strips strips;
  bool track=regions && !by_source && delta.end>delta.start && f->dw*f->dh>=128*1024;
  if (track) memset(&strips,0,sizeof strips);
  if (by_source) {
    struct Region area = damage_source_regions(d, f, pixels, regions, source, budget, projected_layer,
                                               layer_update.canvas_unchanged);
    l = area.x; t = area.y; r = area.x + area.w; b = area.y + area.h;
  } else {
    /* 各列索引緊接在上一幀的像素後面，與像素使用同一塊配置。 */
    struct LayerRow *rows = (void *)(d->screen + (size_t)f->sw * f->sh);
    /* 游標與等待動畫標出所有改寫位置。圖層或光球有變動時仍須檢查其餘各列。 */
    for (unsigned y = 0, next; y < f->sh; y = next) {
      next = sparse ? f->sh : y + 1;
      struct Span written = source ? source_columns(source, y, f->sw, sparse ? &next : NULL)
                                   : (struct Span){0, f->sw};
      if (sparse && !written.end) continue;
      size_t offset = (size_t)y * f->sw;
      const uint32_t *row = pixels + offset;
      uint32_t *previous = d->screen + offset;
      bool orb_row=orb_changed && (orb_covers_row(&old_orb, y) || orb_covers_row(&f->orb, y));
      bool raw_only = !orb_row && delta.start == delta.end;
      /* 只有桌面像素需要比較時，直接找第一處差異，避免先比完整列再重掃兩端。 */
      unsigned mid = (written.start + written.end)/2;
      bool same = !written.end || (!raw_only && row[mid] == previous[mid] &&
                  row[written.start] == previous[written.start] &&
                  same_pixels(row + written.start, previous + written.start, written.end - written.start));
      if (f->layer_pixels && (!d->count ||
          (!raw_only && !same && (!source || written.end - written.start == f->sw ||
                                  affects_layer_row(&rows[y], row, written)))))
        rows[y] = layer_row(row, f->sw);
      struct Span columns = {0, f->sw};
      const uint32_t *current = NULL, *prior = NULL;
      bool endpoints_known = false, separate = false;
      if (same && !orb_row) {
        if (delta.start == delta.end || rows[y].first_index >= delta.end ||
            rows[y].end_index <= delta.start) continue;
        columns = (struct Span){rows[y].left, rows[y].right};
        if (d->layer && d->rgba == f->layer_rgba &&
            rows[y].end_index <= d->count && rows[y].end_index <= f->layer_pixels) {
          /* 先限縮到本列引用且本幀有變動的圖層範圍。 */
          unsigned first = rows[y].first_index, end = rows[y].end_index;
          unsigned start_index = first < delta.start ? delta.start : first;
          unsigned end_index = end > delta.end ? delta.end : end;
          if (ordered_patches && !patch_bounds(layer_update,&start_index,&end_index)) continue;
          unsigned base=0;
          if (cols.count && rows[y].ordered) {
            base=first-first%cols.stride;
            separate=end-base<=cols.stride;
          }
          if (separate) {
            columns=column_damage(&cols,base,(struct Span){start_index,end_index},&rows[y],row,
                                  layer,d->layer,regions,f,bands,budget,y);
            if (!columns.end) continue;
            endpoints_known=true;
          } else if (rows[y].sequential) {
            columns.end = columns.start + (end_index - first);
            columns.start += start_index - first;
            current = layer + start_index;
            prior = d->layer + start_index;
          } else {
            /* 縮放常讓同一圖層像素被連續讀取數次。先用連續記憶體比較
               排除未變動的兩端，再由索引定位。跳號或稀疏的列仍逐點核對。 */
            unsigned count = end_index - start_index;
            if (rows[y].ordered && count >= 128 && count <= columns.end-columns.start) {
              unsigned skip = equal_prefix(layer+start_index,d->layer+start_index,count);
              if (skip == count) continue;
              start_index += skip;
              count -= skip;
              unsigned tail = equal_suffix(layer+start_index,d->layer+start_index,count);
              end_index -= tail;
              count -= tail;
            }
            if (rows[y].ordered) {
              if (first < start_index) columns.start = layer_lower_bound(row, columns.start, columns.end, start_index);
              if (end_index < end) columns.end = layer_lower_bound(row, columns.start, columns.end, end_index);
            }
            while (columns.start < columns.end &&
                   !changed_index(row[columns.start], start_index, count, layer, d->layer)) columns.start++;
            if (columns.start == columns.end) continue;
            while (!changed_index(row[columns.end - 1], start_index, count, layer, d->layer)) columns.end--;
            /* 兩端均已核對過圖層值，原生像素和動畫也未變。 */
            endpoints_known = true;
          }
        }
      } else if (raw_only) {
        columns = written;
        current = row + columns.start;
        prior = previous + columns.start;
      }
      /* 先找該列的兩個邊界，大片連續變動能直接納入更新區域。 */
      if (current) {
        unsigned length = columns.end - columns.start;
        unsigned skip = equal_prefix(current, prior, length);
        columns.start += skip;
        current += skip;
        prior += skip;
        if (columns.start == columns.end) continue;
        columns.end -= equal_suffix(current, prior, columns.end - columns.start);
      } else if (!endpoints_known) {
        /* 混合列的兩側常是未變的桌面。整段比對也檢查圖層和動畫標記，
           只有確認是相同原生像素才能略過。先看端點以免拖慢整列更新。 */
        if (columns.end - columns.start >= 32 && row[columns.start] == previous[columns.start]) {
          while (columns.end - columns.start >= 32 &&
                 unchanged_block(row + columns.start, previous + columns.start))
            columns.start += 32;
        }
        while (columns.start < columns.end &&
               !pixel_changed(row[columns.start], previous[columns.start], orb_row, delta, d, f, layer))
          columns.start++;
        if (columns.start == columns.end) continue;
        if (columns.end - columns.start >= 32 && row[columns.end-1] == previous[columns.end-1]) {
          while (columns.end - columns.start >= 32 &&
                 unchanged_block(row + columns.end - 32, previous + columns.end - 32))
            columns.end -= 32;
        }
        while (!pixel_changed(row[columns.end - 1], previous[columns.end - 1], orb_row, delta, d, f, layer))
          columns.end--;
      }
      if (columns.start < l) l = columns.start;
      if (columns.end > r) r = columns.end;
      if (y < t) t = y;
      b = y + 1;
      if (regions) {
        if (track) {
          struct Region *band=&strips.rows[y*STRIPS/f->sh];
          struct Region line={columns.start,y,columns.end-columns.start,1};
          *band=band->w ? graphics_bounds(*band,line) : line;
        }
        if (separate) continue;
        struct LayerRow *index = !same && raw_only && f->layer_pixels && d->count ? &rows[y] : NULL;
        if (current) {
          damage_line(regions, f, bands, budget, y, current, prior, row, same ? NULL : previous,
                      index, columns.start, columns.end, NULL);
        } else {
          const struct LayerDiff diff = {d, f, layer, delta, orb_row};
          damage_line(regions, f, bands, budget, y, row + columns.start, previous + columns.start,
                      row, same ? NULL : previous, NULL, columns.start, columns.end, &diff);
        }
      } else if (!same) {
        if (raw_only && f->layer_pixels && d->count && affects_layer_row(&rows[y], row, columns))
          rows[y] = layer_row(row, f->sw);
        memcpy(previous + columns.start, row + columns.start, (columns.end - columns.start) * sizeof(*row));
      }
    }
  }
  store_layer(d, f, layer, layer_revision, delta, layer_update);
  if (!r)
    return (struct Region){0};
  struct Region whole = project_damage(f, (struct Region){l, t, r - l, b - t});
  if (regions && !by_source) {
    if (!regions->count && !bands[1].area.h && cols.count<3) {
      graphics_add_region(regions, whole);
    } else {
      for (unsigned j = 0; j < GFX_DAMAGE_MAX_REGIONS; ++j)
        if (bands[j].area.h) graphics_add_region(regions, project_damage(f, bands[j].area));
    }
    if (track) fit_strips(f,&strips,regions);
  }
  return whole;
}

/* 可見範圍取決於畫布中的引用及面板投影。沒有改寫畫布時，空幀與
   局部換幀都能保留整層投影，但只有整層換幀可以直接套用。 */
void graphics_frame_regions(struct DamageHistory *d, const struct FrameSpec *f,
                            const uint32_t *pixels, const uint32_t *layer,
                            struct DamageRegions *regions, const struct DamageRegions *source,
                            uint64_t revision, struct LayerUpdate update, struct LayerCoverage *cache) {
  bool stable = source && !source->count && revision && d->layer_revision &&
                d->count && d->layer && d->screen && f->layer_pixels == d->count &&
                f->layer_rgba == d->rgba && f->sw == d->width && f->sh == d->height &&
                f->dw == d->dw && f->dh == d->dh && f->rotation == d->rotation &&
                f->bar_height == d->bar && !memcmp(&d->format, &f->format, sizeof d->format) &&
                !memcmp(&d->orb, &f->orb, sizeof d->orb);
  if (stable && revision == d->layer_revision) {
    regions->count = 0;
    return;
  }
  bool valid = stable && update.base_revision == d->layer_revision &&
               update.first < update.end && update.end <= d->count;
  bool full = valid && !update.first && update.end == d->count && !usable_patches(d,update,false);
  bool cached = valid && cache->revision == d->layer_revision;
  if (full && cached) {
    /* 仍同步被遮住的像素，省掉只為回傳外框而走訪所有列的成本。 */
    store_layer(d, f, layer, revision, (struct Span){0, d->count}, update);
    *regions = cache->visible;
  } else {
    graphics_damage_with_layer_update(d, f, pixels, layer, regions, source, revision, update);
    if (full) cache->visible = *regions;
  }
  cache->revision = full || cached ? revision : 0;
}

struct Region graphics_damage_from(struct DamageHistory *d, const struct FrameSpec *f,
                                   const uint32_t *pixels, const uint32_t *layer,
                                   struct DamageRegions *regions, const struct DamageRegions *source,
                                   uint64_t layer_revision) {
  return graphics_damage_with_layer_update(d,f,pixels,layer,regions,source,layer_revision,(struct LayerUpdate){0});
}

const struct LayerRow *graphics_layer_rows(const struct DamageHistory *d, const struct FrameSpec *f) {
  if (!d->screen || !f->layer_pixels || d->count != f->layer_pixels ||
      d->width != f->sw || d->height != f->sh) return NULL;
  return (const void *)(d->screen + (size_t)f->sw * f->sh);
}

struct Region graphics_damage_regions(struct DamageHistory *d, const struct FrameSpec *f,
                                      const uint32_t *pixels, const uint32_t *layer,
                                      struct DamageRegions *regions) {
  return graphics_damage_from(d, f, pixels, layer, regions, NULL, 0);
}

struct Region graphics_damage(struct DamageHistory *d, const struct FrameSpec *f,
                              const uint32_t *pixels, const uint32_t *layer) {
  return graphics_damage_regions(d, f, pixels, layer, NULL);
}
