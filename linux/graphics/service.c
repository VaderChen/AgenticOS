#define _POSIX_C_SOURCE 200809L
#include "gpu.h"
#include "damage.h"
#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

static int orb_smoke(struct Gpu *g,struct PixelFormat format) {
  struct FrameSpec f={.sw=16,.sh=16,.dw=64,.dh=64,.format=format,.x=24,.y=24,.w=16,.h=16,
                      .orb={8,8,12,40,0,0x55ccdd,0xe283a7,0xffa477}};
  uint32_t src[16*16], pixels[16*16], first[16*16];
  for(unsigned i=0;i<16*16;i++)src[i]=GFX_ORB_PIXEL;
  if(!gpu_compose(g,&f,src,first))return 8;
  /* 同一邏輯畫素投影至四個面板畫素時，輪廓應有不同的覆蓋率。 */
  int varied=0;
  for(unsigned y=0;y<16;y++)for(unsigned x=0;x<16;x+=4)
    if(first[y*16+x]!=first[y*16+x+3])varied++;
  if(varied<8)return 9;
  f.orb.level=90;
  if(!gpu_compose(g,&f,src,pixels) || !memcmp(first,pixels,sizeof pixels))return 10;
  src[7*16+7]=src[7*16+8]=src[8*16+7]=src[8*16+8]=0x184682;
  if(!gpu_compose(g,&f,src,pixels) || pixels[9*16+9]!=0xff184682)return 11;
  memcpy(first,pixels,sizeof first);
  f.orb.level=ORB_RIBBON | 90;
  if (!gpu_compose(g,&f,src,pixels) || !memcmp(first,pixels,sizeof first) || pixels[9*16+9]!=0xff184682) return 16;
  memcpy(first,pixels,sizeof first);
  f.orb.level=ORB_RIBBON;
  if (!gpu_compose(g,&f,src,pixels) || !memcmp(first,pixels,sizeof first)) return 17;
  if (!gpu_orb_raster(g,&f,pixels)) return 18;
  printf("orb_native_aa=%d/64 samples_at_edge=4\n",varied);
  return 0;
}
static int theme_effects_smoke(struct Gpu *g,struct PixelFormat format) {
  uint32_t source[16], output[4];
  for (unsigned i=0; i<16; ++i) source[i] = i%4 < 2 ? 0 : 0xffffff;
  const uint32_t expected[] = {0x2a6b2a,0x559555,0x2a6b2a,0x559555};
  struct FrameSpec backdrop = {.sw=4,.sh=4,.dw=2,.dh=2,.w=2,.h=2,.format=format,
       .layer_rgba=GFX_THEME_BACKDROP,.orb={.level=128,.left=0x008000}};
  if (!gpu_compose(g,&backdrop,source,output) || memcmp(output,expected,sizeof expected))
    return 20;
  enum { RADIUS=12, SIDE=RADIUS+GFX_THEME_SHADOW_SPREAD+1 };
  uint32_t shadow[SIDE*SIDE];
  struct FrameSpec corner = {.sw=1,.sh=1,.dw=SIDE,.dh=SIDE,.w=SIDE,.h=SIDE,.format=format,
       .layer_rgba=GFX_THEME_SHADOW,.orb={.level=RADIUS}};
  if (!gpu_compose(g,&corner,source,shadow) || shadow[0] || shadow[SIDE*SIDE-1] != 42 ||
      shadow[(SIDE-1)*SIDE+3] == 0 || shadow[(SIDE-1)*SIDE+3] >= 42)
    return 21;
  enum { W=GFX_THEME_WALLPAPER_WIDTH, H=GFX_THEME_WALLPAPER_HEIGHT };
  uint32_t *frames = malloc(2*W*H*sizeof *frames);
  if (!frames) return 22;
  struct FrameSpec wallpaper = {.sw=1,.sh=1,.dw=W,.dh=H,.w=W,.h=H,.format=format,
       .layer_rgba=GFX_THEME_WALLPAPER,.orb={.left=0x557c9e,.middle=0xb8c9d1,.right=0xe9f5ff}};
  bool animated = true;
  for (unsigned style=0; style<GFX_THEME_WALLPAPER_STYLES && animated; ++style) {
    wallpaper.orb.level = style;
    wallpaper.orb.tick = 0;
    animated = gpu_compose(g,&wallpaper,source,frames);
    wallpaper.orb.tick = 6000;
    animated = animated && gpu_compose(g,&wallpaper,source,frames+W*H) &&
               memcmp(frames,frames+W*H,W*H*sizeof *frames) != 0;
  }
  free(frames);
  if (!animated) return 22;
  printf("theme_effects=backdrop+shadow animated_wallpapers=%d/%d\n",GFX_THEME_WALLPAPER_STYLES,GFX_THEME_WALLPAPER_STYLES);
  return 0;
}
/* 同一組著色器和佇列同時驗證面板旋轉及遮蔽順序。 */
static int smoke(struct Gpu *g) {
  struct FrameSpec f = {
      2, 2, 2, 2, 90, {(16 << 4) | 8, (8 << 4) | 8, 8, (24 << 4) | 8}, 0, 0, 0, 0, 0, 2, 2,{0}};
  const uint32_t source[] = {0x123456, 0xabcdef, 0x02468a, 0x13579b};
  const uint32_t expected[] = {0xff02468a, 0xff123456, 0xff13579b, 0xffabcdef};
  uint32_t pixel[32 * 32];
  if (!gpu_compose(g, &f, source, pixel) ||
      memcmp(pixel, expected, sizeof expected))
    return 3;
  /* 倍率 2×、90 度旋轉後，中間的四個取樣都有不同權重。 */
  struct FrameSpec enlarged = f;
  enlarged.dw=enlarged.dh=4; enlarged.x=enlarged.y=1;
  const uint32_t shades[] = {0, 0x101010, 0x808080, 0xfefefe};
  const uint32_t blended[] = {0xff797979, 0xff2b2b2b, 0xffaaaaaa, 0xff414141};
  if (!gpu_compose(g,&enlarged,shades,pixel) || memcmp(pixel,blended,sizeof blended)) return 14;
  enlarged.x=enlarged.y=2;
  if (!gpu_compose(g,&enlarged,shades,pixel) || pixel[0]!=blended[3] || pixel[3]!=0xff101010)
    return 15;
  f.x=1; f.y=1; f.w=f.h=1;
  if (!gpu_compose(g,&f,source,pixel) || pixel[0]!=expected[3]) return 7;
  struct FrameSpec packed = f;
  packed.format = (struct PixelFormat){(11<<4)|5, (5<<4)|6, 5, 0};
  if (!gpu_compose(g,&packed,source,pixel) || pixel[0]!=0xae7d) return 12;
  packed.format = (struct PixelFormat){8, (8<<4)|8, (16<<4)|8, 0};
  if (!gpu_compose(g,&packed,source,pixel) || pixel[0]!=0xefcdabu) return 13;
  const uint32_t layers[] = {0x800a141e, 0xfe000000, 0x00285078};
  struct FrameSpec layered = {1, 2, 1, 2, 0, f.format, 1, 1, 0, 0, 0, 1, 2,{0}};
  if (!gpu_compose(g, &layered, layers, pixel) || pixel[0] != 0xff1e3c5a ||
      pixel[1] != 0xff285078)
    return 6;
  layered.layer_rgba = graphics_color_flags(COLOR_FILTER_INVERT,50);
  if (!gpu_compose(g,&layered,layers,pixel) || pixel[0]!=0xffe1b176u || pixel[1]!=0xffd79f61u)
    return 19;
  int orb=orb_smoke(g,f.format);
  if(orb)return orb;
  int theme = theme_effects_smoke(g,f.format);
  if (theme) return theme;
  struct Vertex triangles[] = {{-.8f, -.8f, .2f, {220, 36, 84, 255}},
                               {.8f, -.8f, .2f, {220, 36, 84, 255}},
                               {0, .8f, .2f, {220, 36, 84, 255}},
                               {-.8f, -.8f, .8f, {0, 255, 0, 255}},
                               {.8f, -.8f, .8f, {0, 255, 0, 255}},
                               {0, .8f, .8f, {0, 255, 0, 255}}};
  if (!gpu_scene(g, 32, 32, triangles, 6, pixel))
    return 4;
  uint32_t near = pixel[16 * 32 + 16], bg = pixel[0];
  printf("GPU=%s 2D=4/4 layers=2/2 3D_center_RGBA=%08x outside=%08x warmth=2/2\n",
         gpu_name(g), near, bg);
  return near == 0xff5424dc && bg != near ? 0 : 5;
}
static int serve(struct Gpu *g, int sock, int memfd) {
  struct stat statbuf;
  if (fstat(memfd, &statbuf) || !S_ISREG(statbuf.st_mode) ||
      statbuf.st_size <= 0 || statbuf.st_size > 12LL * GFX_MAX_PIXELS)
    return 2;
  size_t size = (size_t)statbuf.st_size;
  uint8_t *shared =
      mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, memfd, 0);
  if (shared == MAP_FAILED)
    return 2;
  close(memfd);
  struct GraphicsReply reply = {.abi = GRAPHICS_ABI};
  snprintf(reply.device, GFX_THEME_ART_BYTE-1, "%s", gpu_name(g));
  reply.device[GFX_THEME_ART_BYTE] = (char)GFX_EXTENSION_THEME_ART;
  reply.device[GFX_THEME_WALLPAPER_BYTE] = (char)GFX_EXTENSION_THEME_WALLPAPER;
  reply.device[GFX_THEME_EFFECTS_BYTE] = (char)GFX_EXTENSION_THEME_EFFECTS;
  reply.device[GFX_LARGE_BATCH_BYTE] = (char)GFX_EXTENSION_LARGE_BATCH;
  reply.device[GFX_PACKED_OUTPUT_BYTE] = (char)GFX_EXTENSION_PACKED_OUTPUT;
  reply.device[GFX_EXACT_SOURCE_BYTE] = (char)GFX_EXTENSION_EXACT_SOURCE;
  reply.device[GFX_BATCH_SHARED_BYTE] = (char)GFX_EXTENSION_BATCH_SHARED;
  reply.device[GFX_LAYER_RANGE_BYTE] = (char)GFX_EXTENSION_LAYER_RANGE;
  reply.device[GFX_BATCH_EDGES_BYTE] = (char)GFX_EXTENSION_BATCH_EDGES;
  reply.device[GFX_EXTENSIONS_BYTE] = (char)GFX_EXTENSION_WARMTH;
  reply.device[GFX_CAPABILITIES_BYTE] = GFX_CAP_UI_BATCH | GFX_CAP_DEVICE_KIND | GFX_CAP_EDGE_PATCHES |
                                      GFX_CAP_COLOR_FILTERS | GFX_CAP_VOICE_RIBBON |
                                      (gpu_device_kind(g) << GFX_DEVICE_KIND_SHIFT);
  if (send(sock, &reply, sizeof reply, MSG_NOSIGNAL) != sizeof reply)
    return 2;
  bool rendered = false;
  for (;;) {
    if (rendered) {
      struct pollfd input = {sock, POLLIN, 0};
      int ready = poll(&input, 1, 2000);
      if (ready < 0 && errno == EINTR)
        continue;
      if (ready < 0)
        return 2;
      if (!ready) {
        rendered = gpu_idle(g);
        if (rendered) continue;
      }
    }
    struct GraphicsRequest r;
    ssize_t bytes = recv(sock, &r, sizeof r, 0);
    if (bytes < 0 && errno == EINTR)
      continue;
    if (!bytes || (bytes == sizeof r && r.op == GFX_CLOSE))
      break;
    if (bytes != sizeof r)
      return 2;
    const struct FrameSpec *f = &r.frame;
    if ((f->layer_rgba & GFX_THEME_EFFECT_MASK) &&
        (r.op != GFX_COMPOSE || r.count || !graphics_theme_effect_frame(f)))
      return 2;
    unsigned pixel_bytes = graphics_output_pixel_bytes(f->layer_rgba);
    if (!graphics_extent(f->dw, f->dh) ||
        (graphics_layer_start(f->layer_rgba) && r.op != GFX_UI_TILE) ||
        (pixel_bytes < 4 && (r.op == GFX_SCENE || r.op == GFX_ORB_RASTER)) ||
        graphics_warmth(f->layer_rgba) > 100 ||
        graphics_color_filter(f->layer_rgba) >= COLOR_FILTER_COUNT)
      return 2;
    if (r.op == GFX_UI_BATCH || r.op == GFX_UI_BATCH_EDGES || r.op == GFX_UI_BATCH_SHARED) {
      struct Region areas[GFX_DAMAGE_MAX_REGIONS];
      uint32_t counts[GFX_DAMAGE_MAX_REGIONS];
      struct BatchLayout layout;
      bool edges = r.op == GFX_UI_BATCH_EDGES;
      if (r.count < 2 || r.count > GFX_DAMAGE_MAX_REGIONS || f->layer_pixels ||
          r.count * (sizeof *areas + (edges ? sizeof *counts : 0)) > size)
        return 2;
      memcpy(areas, shared, r.count * sizeof *areas);
      if (edges) memcpy(counts, shared + r.count * sizeof *areas, r.count * sizeof *counts);
      size_t limit = size < GFX_LARGE_BATCH_MAX_BYTES ? size : GFX_LARGE_BATCH_MAX_BYTES;
      bool valid = r.op == GFX_UI_BATCH_SHARED ? graphics_batch_shared_layout(f,areas,r.count,limit,&layout) :
                   graphics_batch_edge_layout(f,areas,r.count,edges ? counts : NULL,limit,&layout);
      if (!valid || layout.input_bytes + layout.output_bytes > size)
        return 2;
      uint32_t status = gpu_compose_batch(g, f, areas, r.count, &layout, shared,
                                          shared + layout.input_bytes);
      if (send(sock, &status, sizeof status, MSG_NOSIGNAL) != sizeof status || status == GFX_ERROR)
        return 1;
      rendered = true;
      continue;
    }
    size_t in;
    bool raster=r.op==GFX_ORB_RASTER;
    struct Region tile = {0};
    if ((r.op == GFX_COMPOSE || r.op == GFX_UI_TILE || raster) && graphics_extent(f->sw, f->sh) &&
        graphics_region(f) && graphics_layer_range(f) && f->bar_height < f->sh) {
      size_t source = (size_t)f->sw * f->sh;
      if (r.op == GFX_UI_TILE) {
        tile = graphics_source_tile(f);
        source = (size_t)tile.w * tile.h;
      }
      unsigned sx, sy;
      if (r.count && (raster || r.count > GFX_MAX_EDGE_PATCHES ||
                      !graphics_edge_scale(f, &sx, &sy) || sx > 4 || sy > 4))
        return 2;
      in = (source + f->layer_pixels) * 4 + r.count * sizeof(struct GraphicsEdgePatch);
    }
    else if (r.op == GFX_SCENE && r.count && r.count <= GFX_MAX_VERTICES)
      in = r.count * sizeof(struct Vertex);
    else
      return 2;
    if (in + (size_t)f->dw * f->dh * pixel_bytes > size)
      return 2;
    uint32_t *out = (uint32_t *)(shared + in);
    bool ok;
    if (raster) ok = gpu_orb_raster(g,f,out);
    else if (r.op == GFX_SCENE) ok = gpu_scene(g,f->dw,f->dh,(struct Vertex *)shared,r.count,out);
    else if (r.count) ok = gpu_compose_edges(g,f,r.op == GFX_UI_TILE ? &tile : NULL,
                                             (uint32_t *)shared,out,r.count);
    else if (r.op == GFX_UI_TILE) ok = gpu_compose_tile(g,f,&tile,(uint32_t *)shared,out);
    else ok = gpu_compose(g,f,(uint32_t *)shared,out);
    uint32_t status = ok ? GFX_OK : GFX_ERROR;
    if (send(sock, &status, sizeof status, MSG_NOSIGNAL) != sizeof status ||
        !ok)
      return 1;
    rendered = true;
  }
  munmap(shared, size);
  return 0;
}
int main(int n, char **v) {
  bool test =
      n == 2 && (!strcmp(v[1], "--smoke") || !strcmp(v[1], "--smoke-software"));
  if (!test && (n != 4 || strcmp(v[1], "--serve")))
    return 2;
  struct Gpu *g = gpu_open(test && !strcmp(v[1], "--smoke-software"));
  if (!g) {
    fputs("Vulkan 裝置未就緒\n", stderr);
    return 1;
  }
  int result = test ? smoke(g) : serve(g, atoi(v[2]), atoi(v[3]));
  gpu_close(g);
  return result;
}
