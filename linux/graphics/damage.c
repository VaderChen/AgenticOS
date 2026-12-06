#include "damage.h"
#include "pixels.h"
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
  /* 雙線性取樣跨越邊界，狀態列的半透明背景還會左右各取五個像素。 */
  if (l) l--;
  if (t) t--;
  if (r < f->sw) r++;
  if (b < f->sh) b++;
  if (t < f->bar_height) {
    unsigned bar_end = b < f->bar_height ? b : f->bar_height;
    unsigned under = f->bar_height + (bar_end - 1) / 4 + 1;
    if (b < under) b = under < f->sh ? under : f->sh;
    l = l > 5 ? l - 5 : 0;
    r = r + 5 < f->sw ? r + 5 : f->sw;
  }
  return (struct Region){l,t,r-l,b-t};
}
static size_t batch_aligned(size_t bytes) {
  return (bytes + GFX_BATCH_ALIGNMENT - 1) & ~(size_t)(GFX_BATCH_ALIGNMENT - 1);
}
bool graphics_batch_layout(const struct FrameSpec *base, const struct Region *areas,
                           unsigned count, struct BatchLayout *out) {
  if (count < 2 || count > GFX_DAMAGE_MAX_REGIONS ||
      !graphics_extent(base->sw, base->sh) || !graphics_extent(base->dw, base->dh) ||
      base->bar_height >= base->sh)
    return false;
  size_t input = batch_aligned(count * sizeof *areas), output = 0;
  for (unsigned i = 0; i < count; ++i) {
    struct Region area = areas[i];
    struct FrameSpec frame = *base;
    frame.x = area.x; frame.y = area.y; frame.w = area.w; frame.h = area.h;
    if (!graphics_region(&frame)) return false;
    struct Region tile = graphics_source_tile(&frame);
    out->tiles[i] = (struct BatchTile){tile, input, output};
    input += batch_aligned((size_t)tile.w * tile.h * sizeof(uint32_t));
    output += batch_aligned((size_t)area.w * area.h * sizeof(uint32_t));
    if (input + output > GFX_BATCH_MAX_BYTES) return false;
  }
  out->input_bytes = input;
  out->output_bytes = output;
  return true;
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
  if(ry>92)ry=92;
  if (orb->level & ORB_RIBBON) ry=64;
  unsigned dx=(orb->span*236+239)/240+1, dy=(orb->span*ry+239)/240+1;
  unsigned x=orb->cx>dx?orb->cx-dx:0, y=orb->cy>dy?orb->cy-dy:0;
  unsigned r=orb->cx+dx+1, b=orb->cy+dy+1;
  return graphics_project(f,x,y,r<f->sw?r:f->sw,b<f->sh?b:f->sh);
}
struct Span { unsigned start, end; };

_Static_assert(sizeof(struct LayerRow) == 4 * sizeof(unsigned), "layer row size");

/* 只在桌面像素或圖層的有無改變時，重新記錄該列引用的索引。遮擋或不連續索引都適用。 */
static struct LayerRow layer_row(const uint32_t *pixels, unsigned width) {
  unsigned left = layer_prefix(pixels, width, GFX_LAYER_INDEX_COUNT);
  if (left == width) return (struct LayerRow){width, 0, UINT32_MAX, 0, 0};
  unsigned right = layer_end(pixels, left, width, GFX_LAYER_INDEX_COUNT);
  unsigned first = pixels[left] - GFX_LAYER_TAG;
  if (sequential_layer_refs(pixels + left, right - left))
    return (struct LayerRow){left, right, first, first + right - left, 1};
  struct Span indices = {first, first + 1};
  for (unsigned x = left + 1; x < right; x++) {
    unsigned index = pixels[x] - GFX_LAYER_TAG;
    if (index >= GFX_LAYER_INDEX_COUNT) continue;
    if (index < indices.start) indices.start = index;
    if (index >= indices.end) indices.end = index + 1;
  }
  return (struct LayerRow){left, right, indices.start, indices.end, 0};
}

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
                                 const uint32_t *layer) {
  unsigned common = d->count < f->layer_pixels ? d->count : f->layer_pixels;
  struct Span delta = {0, d->count > f->layer_pixels ? d->count : f->layer_pixels};
  if (!common || !d->layer || f->layer_rgba != d->rgba) return delta;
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
  unsigned n = 1;
  while (count - n >= 32 && same_pixels(a + n, b + n, 32)) n += 32;
  while (n < count && a[n] == b[n]) n++;
  return n;
}

static unsigned equal_suffix(const uint32_t *a, const uint32_t *b, unsigned count) {
  if (!count || a[count - 1] != b[count - 1]) return 0;
  unsigned remaining = count - 1;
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
  unsigned radius = orb->span * (orb->level & ORB_RIBBON ? 64 : 92) / 240 + 1;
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

/* 相鄰小塊合在一次提交。若超過矩形上限，優先合併增加最少面板像素的一對。 */
void graphics_add_region(struct DamageRegions *out, struct Region next) {
  if (!next.w || !next.h) return;
  if (!out->count) {
    out->areas[out->count++] = next;
    return;
  }
  struct Region candidates[GFX_DAMAGE_MAX_REGIONS + 1];
  unsigned n = out->count;
  memcpy(candidates, out->areas, n * sizeof(*candidates));
  candidates[n++] = next;
  while (n > 1) {
    unsigned first = 0, second = 1, cheapest = UINT32_MAX;
    for (unsigned i = 0; i < n; i++) {
      for (unsigned j = i + 1; j < n; j++) {
        struct Region a = candidates[i], b = candidates[j], merged = graphics_bounds(a,b);
        bool overlap = a.x < b.x + b.w && b.x < a.x + a.w &&
                       a.y < b.y + b.h && b.y < a.y + a.h;
        unsigned extra = overlap ? 0 : merged.w * merged.h - a.w * a.h - b.w * b.h;
        if (extra < cheapest) {
          cheapest = extra;
          first = i;
          second = j;
        }
      }
    }
    /* 多涵蓋至多 8192 個像素時合併，供來源掃描和面板提交共用。 */
    if (n <= GFX_DAMAGE_MAX_REGIONS && cheapest > 8192u) break;
    candidates[first] = graphics_bounds(candidates[first], candidates[second]);
    candidates[second] = candidates[--n];
  }
  out->count = n;
  memcpy(out->areas, candidates, n * sizeof(*candidates));
}

static void add_line(struct DamageRegions *regions, const struct FrameSpec *f,
                     struct Region *band, unsigned y, unsigned l, unsigned r) {
  struct Region line = {l, y, r - l, 1};
  if (band->h && (y != band->y + band->h || r < band->x || l > band->x + band->w)) {
    graphics_add_region(regions, project_damage(f, *band));
    band->h = 0;
  }
  *band = band->h ? graphics_bounds(*band, line) : line;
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

struct Region graphics_damage_from(struct DamageHistory *d,
                                   const struct FrameSpec *f, const uint32_t *pixels,
                                   const uint32_t *layer, struct DamageRegions *regions,
                                   const struct DamageRegions *source, uint64_t layer_revision) {
  unsigned l = f->sw, t = f->sh, r = 0, b = 0;
  struct Region bands[2] = {{0}};
  if (regions) regions->count = 0;
  size_t bytes = (size_t)f->sw * f->sh * sizeof(*pixels);
  struct OrbSpec old_orb=d->orb;
  bool orb_changed=memcmp(&old_orb,&f->orb,sizeof f->orb)!=0;
  d->orb=f->orb;
  bool full = !d->screen || d->width != f->sw || d->height != f->sh || d->dw!=f->dw || d->dh!=f->dh || d->rotation!=f->rotation || d->bar!=f->bar_height || memcmp(&d->format,&f->format,sizeof d->format);
  bool retained = layer_revision && layer_revision == d->layer_revision &&
                  d->layer && f->layer_pixels == d->count && f->layer_rgba == d->rgba;
  struct Span delta = retained ? (struct Span){0} : changed_layer(d, f, layer);
  if (!full) {
    /* 各列索引緊接在上一幀的像素後面，與像素使用同一塊配置。 */
    struct LayerRow *rows = (void *)(d->screen + (size_t)f->sw * f->sh);
    /* 游標與等待動畫標出所有改寫位置。圖層或光球有變動時仍須檢查其餘各列。 */
    bool sparse = source && !orb_changed && delta.start == delta.end;
    for (unsigned y = 0, next; y < f->sh; y = next) {
      next = sparse ? f->sh : y + 1;
      struct Span written = source ? source_columns(source, y, f->sw, sparse ? &next : NULL)
                                   : (struct Span){0, f->sw};
      if (sparse && !written.end) continue;
      size_t offset = (size_t)y * f->sw;
      const uint32_t *row = pixels + offset;
      uint32_t *previous = d->screen + offset;
      bool same = !written.end || same_pixels(row + written.start, previous + written.start,
                                              written.end - written.start);
      if (f->layer_pixels && (!d->count ||
          (!same && (!source || written.end - written.start == f->sw ||
                     affects_layer_row(&rows[y], row, written)))))
        rows[y] = layer_row(row, f->sw);
      bool orb_row=orb_changed && (orb_covers_row(&old_orb, y) || orb_covers_row(&f->orb, y));
      bool raw_only = !orb_row && delta.start == delta.end;
      struct Span columns = {0, f->sw};
      const uint32_t *current = NULL, *prior = NULL;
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
          if (rows[y].sequential) {
            columns.end = columns.start + (end_index - first);
            columns.start += start_index - first;
            current = layer + start_index;
            prior = d->layer + start_index;
          } else {
            unsigned count = end_index - start_index;
            while (columns.start < columns.end &&
                   !changed_index(row[columns.start], start_index, count, layer, d->layer)) columns.start++;
            if (columns.start == columns.end) continue;
            while (!changed_index(row[columns.end - 1], start_index, count, layer, d->layer)) columns.end--;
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
      } else {
        while (columns.start < columns.end &&
               !pixel_changed(row[columns.start], previous[columns.start], orb_row, delta, d, f, layer))
          columns.start++;
        if (columns.start == columns.end) continue;
        while (!pixel_changed(row[columns.end - 1], previous[columns.end - 1], orb_row, delta, d, f, layer))
          columns.end--;
      }
      if (columns.start < l) l = columns.start;
      if (columns.end > r) r = columns.end;
      if (y < t) t = y;
      b = y + 1;
      unsigned left_end = columns.end, right_start = columns.end;
      if (regions) {
        if (columns.end - columns.start >= 64) {
          /* 僅在中點未變動時尋找分隔。大片連續重繪不須逐點檢查整列。 */
          unsigned mid = columns.start + (columns.end - columns.start) / 2;
          unsigned half = mid - columns.start;
          if (current ? current[half] == prior[half] :
              !pixel_changed(row[mid], previous[mid], orb_row, delta, d, f, layer)) {
            /* columns.start 與 columns.end - 1 已確認變動，界定兩側搜尋的終點。 */
            unsigned gap_left = mid, gap_right = mid + 1;
            if (current) {
              gap_left -= equal_suffix(current, prior, half);
              gap_right += equal_prefix(current + half + 1, prior + half + 1, columns.end - gap_right);
            } else {
              while (!pixel_changed(row[gap_left-1], previous[gap_left-1], orb_row, delta, d, f, layer)) gap_left--;
              while (!pixel_changed(row[gap_right], previous[gap_right], orb_row, delta, d, f, layer)) gap_right++;
            }
            if (gap_right - gap_left >= 16) {
              left_end = gap_left;
              right_start = gap_right;
              add_line(regions, f, &bands[1], y, gap_right, columns.end);
            }
          }
        }
        add_line(regions, f, &bands[0], y, columns.start, left_end);
      }
      if (!same) {
        /* 分開的兩段之間已核對為相同，不需要寫回歷史緩衝區。 */
        memcpy(previous + columns.start, row + columns.start, (left_end - columns.start) * sizeof(*row));
        if (right_start < columns.end)
          memcpy(previous + right_start, row + right_start, (columns.end - right_start) * sizeof(*row));
      }
    }
  }
  if (full) {
    free(d->screen);
    d->screen = malloc(bytes + f->sh * sizeof(struct LayerRow));
    d->dw=f->dw; d->dh=f->dh; d->rotation=f->rotation;d->bar=f->bar_height;d->format=f->format;
    d->width = f->sw;
    d->height = f->sh;
  }
  if (d->screen && full) {
    memcpy(d->screen, pixels, bytes);
    if (f->layer_pixels) {
      struct LayerRow *rows = (void *)(d->screen + (size_t)f->sw * f->sh);
      for (unsigned y = 0; y < f->sh; y++)
        rows[y] = layer_row(pixels + (size_t)y * f->sw, f->sw);
    }
  }
  if (d->count != f->layer_pixels || (f->layer_pixels && !d->layer)) {
    free(d->layer);
    d->layer = f->layer_pixels ? malloc(f->layer_pixels * sizeof(*layer)) : NULL;
    if (d->layer) memcpy(d->layer, layer, f->layer_pixels * sizeof(*layer));
  } else if (delta.start < delta.end) {
    memcpy(d->layer + delta.start, layer + delta.start, (delta.end - delta.start) * sizeof(*layer));
  }
  d->count = f->layer_pixels;
  d->rgba = f->layer_rgba;
  d->layer_revision = layer_revision;
  if (full) {
    struct Region panel = {0, 0, f->dw, f->dh};
    if (regions) regions->areas[regions->count++] = panel;
    return panel;
  }
  if (!r)
    return (struct Region){0};
  struct Region whole = project_damage(f, (struct Region){l, t, r - l, b - t});
  if (regions) {
    if (!regions->count && !bands[1].h) {
      graphics_add_region(regions, whole);
    } else {
      graphics_add_region(regions, project_damage(f, bands[0]));
      if (bands[1].h) graphics_add_region(regions, project_damage(f, bands[1]));
    }
  }
  return whole;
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
