#include "damage.h"
#include <stdlib.h>
#include <string.h>

static unsigned ceiling(unsigned value, unsigned extent, unsigned logical) {
  return (value * extent + logical - 1) / logical;
}
struct Region graphics_source_tile(const struct FrameSpec *f) {
  bool quarter = f->rotation == 90 || f->rotation == 270;
  unsigned pw = quarter ? f->dh : f->dw, ph = quarter ? f->dw : f->dh;
  unsigned w = quarter ? f->h : f->w, h = quarter ? f->w : f->h;
  unsigned x = quarter ? f->y : f->x, y = quarter ? f->x : f->y;
  if (f->rotation == 180 || f->rotation == 270) x = pw - x - w;
  if (f->rotation == 90 || f->rotation == 180) y = ph - y - h;
  unsigned l = x * f->sw / pw, t = y * f->sh / ph;
  unsigned r = ceiling(x+w, f->sw, pw), b = ceiling(y+h, f->sh, ph);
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
  unsigned level=orb->level>d->orb.level?orb->level:d->orb.level;
  d->orb=*orb;
  /* 霧帶中心的最大偏移與淡出寬度。縮小時也要涵蓋上一幀。 */
  unsigned ry=72+(level*2+6)/7;
  if(ry>92)ry=92;
  unsigned dx=(orb->span*236+239)/240+1, dy=(orb->span*ry+239)/240+1;
  unsigned x=orb->cx>dx?orb->cx-dx:0, y=orb->cy>dy?orb->cy-dy:0;
  unsigned r=orb->cx+dx+1, b=orb->cy+dy+1;
  return graphics_project(f,x,y,r<f->sw?r:f->sw,b<f->sh?b:f->sh);
}
static bool same_pixels(const uint32_t *a, const uint32_t *b, unsigned count) {
  uint32_t different = 0;
  for (unsigned i = 0; i < count; i++)
    different |= a[i] ^ b[i];
  return different == 0;
}
struct Region graphics_damage(struct DamageHistory *d,
                              const struct FrameSpec *f, const uint32_t *pixels,
                              const uint32_t *layer) {
  unsigned l = f->sw, t = f->sh, r = 0, b = 0;
  size_t bytes = (size_t)f->sw * f->sh * sizeof(*pixels);
  bool orb_changed=memcmp(&d->orb,&f->orb,sizeof f->orb)!=0;
  d->orb=f->orb;
  bool full = !d->screen || d->width != f->sw || d->height != f->sh || d->dw!=f->dw || d->dh!=f->dh || d->rotation!=f->rotation || d->bar!=f->bar_height || memcmp(&d->format,&f->format,sizeof d->format);
  bool layer_changed =
      d->count != f->layer_pixels || d->rgba != f->layer_rgba ||
      (f->layer_pixels &&
       (!d->layer || memcmp(d->layer, layer, f->layer_pixels * 4)));
  if (!full) {
    for (unsigned y = 0; y < f->sh; y++) {
      size_t offset = (size_t)y * f->sw;
      unsigned radius=f->orb.span*92/240+1;
      bool orb_row=orb_changed && f->orb.span && y+radius>=f->orb.cy && y<=f->orb.cy+radius;
      if (!orb_row && !layer_changed &&
          same_pixels(pixels + offset, d->screen + offset, f->sw))
        continue;
      for (unsigned x = 0; x < f->sw; x++) {
        uint32_t p = pixels[offset + x], old = d->screen[offset + x],
                 index = p & 0xffffff;
        if (p == old && !(orb_row && p==GFX_ORB_PIXEL) &&
            !(layer_changed && (p >> 24) == 254 &&
              (index < f->layer_pixels || index < d->count) &&
              (index >= f->layer_pixels || index >= d->count || !d->layer ||
               d->rgba != f->layer_rgba || layer[index] != d->layer[index])))
          continue;
        if (x < l)
          l = x;
        if (x >= r)
          r = x + 1;
        if (y < t)
          t = y;
        b = y + 1;
      }
    }
  }
  if (full) {
    free(d->screen);
    d->screen = malloc(bytes);
    d->dw=f->dw; d->dh=f->dh; d->rotation=f->rotation;d->bar=f->bar_height;d->format=f->format;
    d->width = f->sw;
    d->height = f->sh;
  }
  if (d->screen && full)
    memcpy(d->screen, pixels, bytes);
  else if (d->screen && r) {
    for (unsigned y = t; y < b; y++) {
      size_t start = (size_t)y * f->sw + l;
      memcpy(d->screen + start, pixels + start, (r - l) * sizeof *pixels);
    }
  }
  if (layer_changed) {
    if (d->count != f->layer_pixels || !d->layer) {
      free(d->layer);
      d->layer = f->layer_pixels ? malloc(f->layer_pixels * 4) : NULL;
    }
    if (d->layer && f->layer_pixels)
      memcpy(d->layer, layer, f->layer_pixels * 4);
    d->count = f->layer_pixels;
    d->rgba = f->layer_rgba;
  }
  if (full)
    return (struct Region){0, 0, f->dw, f->dh};
  if (!r)
    return (struct Region){0};
  bool quarter=f->rotation==90 || f->rotation==270;
  if ((quarter?f->dh:f->dw)>f->sw || (quarter?f->dw:f->dh)>f->sh) {
    if(l)l--;
    if(t)t--;
    if(r<f->sw)r++;
    if(b<f->sh)b++;
  }
  if (t < f->bar_height + (f->bar_height + 3) / 4 && b > f->bar_height) {
    t = 0;
    l = l < 5 ? 0 : l - 5;
    r = r + 5 > f->sw ? f->sw : r + 5;
  }
  return graphics_project(f, l, t, r, b);
}
