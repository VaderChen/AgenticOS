/* 以面板像素反推邏輯座標，核對局部裁切、四象限與不同面板的像素位元數。 */
#undef NDEBUG
#define main qa_platform_entry
#include "../linux/shell/platform.c"
#undef main
#include <assert.h>

enum { SW = 51, SH = 53, MAX_TARGET = 4 * SH };
static struct EdgePixel entries[SW * SH];
static unsigned lookup[SH][SW], entry_count, direct, linear, samples;
static uint32_t fill[MAX_TARGET * MAX_TARGET];
static unsigned source_x[MAX_TARGET], source_y[MAX_TARGET];

bool graphics_supports_color_filters(void) { return true; }
bool graphics_supports_warmth(void) { return true; }
const struct EdgePixel *linux_edges(unsigned *n) { *n = entry_count; return entries; }
bool linux_edge_visible(unsigned i) {
  ++linear;
  return lookup[entries[i].y][entries[i].x] == i + 1;
}
const struct EdgePixel *linux_edge_at(unsigned x, unsigned y) {
  assert(x < SW && y < SH);
  ++direct;
  return lookup[y][x] ? entries + lookup[y][x] - 1 : NULL;
}
bool linux_visit_edge_rect(unsigned x,unsigned y,unsigned right,unsigned bottom,
                           EdgeVisitor visit,void *context) {
  for (; y < bottom; ++y) for (unsigned px=x; px < right; ++px) {
    const struct EdgePixel *edge = linux_edge_at(px,y);
    if (edge && !visit(edge,context)) return false;
  }
  return true;
}
uint32_t linux_resolve_pixel(unsigned x, unsigned y, uint32_t raw) {
  return (raw ^ (x * 16513u + y * 74511u)) & 0xffffff;
}
void linux_edge_colors(const struct EdgePixel *edge, uint32_t rgb[4]) {
  for (unsigned q=0; q<4; ++q) rgb[q]=linux_resolve_pixel(edge->x,edge->y,edge->quad[q]);
}
uint32_t linux_display_pixel(unsigned x, unsigned y) {
  ++samples;
  return linux_resolve_pixel(x, y, 0x284573);
}
static unsigned expected_samples(const unsigned *map, unsigned start, unsigned count) {
  unsigned groups = 0, limit = start + count;
  while (start < limit) {
    unsigned end = start + 1;
    while (end < limit && map[end] == map[start]) ++end;
    groups += (end - start + 1) / 2;
    start = end;
  }
  return groups;
}
static uint32_t pack(uint32_t c, unsigned bytes) {
  if (bytes == 2) return ((c >> 8) & 0xf800) | ((c >> 5) & 0x7e0) | ((c >> 3) & 31);
  return c | (bytes == 4 ? 0xff000000u : 0);
}

static void check(unsigned rotation, unsigned w, unsigned h, unsigned bytes,
                  unsigned crop, bool gpu) {
  angle = (int)rotation;
  unsigned dw = rotation % 180 ? h : w, dh = rotation % 180 ? w : h;
  struct FrameSpec f = {.sw=SW, .sh=SH, .dw=dw, .dh=dh, .rotation=rotation,
                        .bar_height=LINUX_STATUS_HEIGHT, .w=dw, .h=dh};
  if (crop == 1) { f.x=9; f.y=15; f.w=7; f.h=9; }
  if (crop == 2) { f.x=dw/3; f.y=dh/5; f.w=dw-f.x-1; f.h=dh-f.y; }
  if (crop == 3) { f.x=dw-2; f.y=dh-3; f.w=2; f.h=3; }
  var.red = (struct fb_bitfield){bytes == 2 ? 11u : 16u, bytes == 2 ? 5u : 8u, 0};
  var.green = (struct fb_bitfield){bytes == 2 ? 5u : 8u, bytes == 2 ? 6u : 8u, 0};
  var.blue = (struct fb_bitfield){0, bytes == 2 ? 5u : 8u, 0};
  var.transp = (struct fb_bitfield){24, bytes == 4 ? 8u : 0u, 0};
  var.xoffset = 2; var.yoffset = 1;
  fix.line_length = (dw+3) * bytes + 3;
  size_t length = (dh+2) * (size_t)fix.line_length;
  panel = malloc(length);
  uint8_t *wanted = malloc(length);
  assert(panel && wanted);
  memset(panel, 0x69, length);
  memset(wanted, 0x69, length);
  map_x = source_x; map_y = source_y;
  for (unsigned x = 0; x < dw; ++x)
    source_x[x] = (rotation==90 || rotation==180 ? dw-1-x : x) * (rotation%180 ? SH : SW) / dw;
  for (unsigned y = 0; y < dh; ++y)
    source_y[y] = (rotation>=180 ? dh-1-y : y) * (rotation%180 ? SW : SH) / dh;
  bool quadrants = w % (2*SW) == 0 && h % (2*SH) == 0;
  for (unsigned y = f.y; y < f.y+f.h; ++y) for (unsigned x = f.x; x < f.x+f.w; ++x) {
    unsigned u = rotation==90 ? y : rotation==180 ? w-1-x : rotation==270 ? w-1-y : x;
    unsigned v = rotation==90 ? h-1-x : rotation==180 ? h-1-y : rotation==270 ? x : y;
    unsigned sx = u*SW/w, sy = v*SH/h, slot = lookup[sy][sx];
    uint32_t value = gpu ? pack(0x947526,bytes) : pack(linux_display_pixel(sx,sy),bytes);
    if (quadrants && slot) {
      unsigned q = (u % (w/SW) >= w/(2*SW) ? 1u : 0u) |
                   (v % (h/SH) >= h/(2*SH) ? 2u : 0u);
      value = pack(linux_resolve_pixel(sx,sy,entries[slot-1].quad[q]),bytes);
    }
    memcpy(wanted+(var.yoffset+y)*(size_t)fix.line_length+(var.xoffset+x)*bytes, &value, bytes);
  }
  for (unsigned i = 0; i < f.w*f.h; ++i) fill[i] = pack(0x947526,bytes);
  samples = 0;
  blit_region(&f, gpu ? fill : NULL, bytes);
  unsigned expected = expected_samples(map_x, f.x, f.w) * expected_samples(map_y, f.y, f.h);
  assert(samples == (gpu ? 0 : expected));
  assert(!memcmp(panel,wanted,length));
  free(wanted); free(panel);
}

static void check_patch_collection(void) {
  struct GraphicsEdgePatch patches[SW*SH];
  struct FrameSpec frame = {.sw=SW,.sh=SH,.dw=2*SH,.dh=2*SW,.rotation=90,.w=2*SH,.h=2*SW};
  unsigned count = collect_gpu_edges(&frame,patches,SW*SH), slot = 0;
  for (unsigned i=0; i<entry_count; ++i) {
    const struct EdgePixel *edge = &entries[i];
    if (!lookup[edge->y][edge->x]) continue;
    assert(slot < count && patches[slot].position == ((uint32_t)edge->x | (uint32_t)edge->y<<16));
    uint32_t colors[4];
    linux_edge_colors(edge,colors);
    assert(!memcmp(colors,patches[slot].rgb,sizeof colors));
    ++slot;
  }
  assert(slot == count && count >= 2);
  assert(!collect_gpu_edges(&frame,patches,count-1));
  frame.x = 7; frame.y = 19; frame.w = frame.h = 64;
  struct Region crop = graphics_source_bounds(&frame);
  assert(crop.w*crop.h < entry_count);
  count = collect_gpu_edges(&frame,patches,SW*SH);
  slot = 0;
  for (unsigned y=crop.y; y<crop.y+crop.h; ++y) for (unsigned x=crop.x; x<crop.x+crop.w; ++x) {
    const struct EdgePixel *edge = linux_edge_at(x,y);
    if (!edge) continue;
    assert(slot < count && patches[slot].position == ((uint32_t)x | (uint32_t)y<<16));
    uint32_t colors[4];
    linux_edge_colors(edge,colors);
    assert(!memcmp(colors,patches[slot++].rgb,sizeof colors));
  }
  assert(slot == count && count >= MIN_GPU_EDGE_PATCHES);
  frame.w = frame.h = 16;
  assert(!collect_gpu_edges(&frame,patches,SW*SH));
}

int main(void) {
  for (unsigned y=0; y<SH; ++y) for (unsigned x=0; x<SW; ++x) {
    if ((x+2*y)%3 == 1) continue;
    struct EdgePixel *edge = &entries[entry_count++];
    *edge = (struct EdgePixel){x,y,0,{0x3979c7,0xfc2764,0x318f49,0x1c2778}};
    if ((x+y)%11) lookup[y][x] = entry_count;
  }
  check_patch_collection();
  const unsigned sizes[][2] = {{SW,SH},{SW*2,SH*2},{SW*2,SH*4},{SW*4,SH*2},
    {SW*3,SH*2},{SW*2-1,SH*2},{SW*2,SH},{SW,SH*2},{SW/2,SH/2},{SW+7,SH+14}};
  unsigned frames=0;
  for (unsigned r=0; r<360; r+=90) for (unsigned bytes=2; bytes<=4; ++bytes)
    for (unsigned k=0; k<sizeof sizes/sizeof sizes[0]; ++k)
      for (unsigned crop=0; crop<4; ++crop) for (unsigned gpu=0; gpu<2; ++gpu) {
        check(r,sizes[k][0],sizes[k][1],bytes,crop,gpu);
        ++frames;
      }
  assert(direct && linear);
  printf("已核對 %u 幀的像素、行尾與面板邊界。\n", frames);
}
