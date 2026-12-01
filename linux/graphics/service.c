#define _POSIX_C_SOURCE 200809L
#include "gpu.h"
#include <errno.h>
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
  printf("orb_native_aa=%d/64 samples_at_edge=4\n",varied);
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
  f.x=1; f.y=1; f.w=f.h=1;
  if (!gpu_compose(g,&f,source,pixel) || pixel[0]!=expected[3]) return 7;
  const uint32_t layers[] = {0x800a141e, 0xfe000000, 0x00285078};
  struct FrameSpec layered = {1, 2, 1, 2, 0, f.format, 1, 1, 0, 0, 0, 1, 2,{0}};
  if (!gpu_compose(g, &layered, layers, pixel) || pixel[0] != 0xff1e3c5a ||
      pixel[1] != 0xff285078)
    return 6;
  int orb=orb_smoke(g,f.format);
  if(orb)return orb;
  struct Vertex triangles[] = {{-.8f, -.8f, .2f, {220, 36, 84, 255}},
                               {.8f, -.8f, .2f, {220, 36, 84, 255}},
                               {0, .8f, .2f, {220, 36, 84, 255}},
                               {-.8f, -.8f, .8f, {0, 255, 0, 255}},
                               {.8f, -.8f, .8f, {0, 255, 0, 255}},
                               {0, .8f, .8f, {0, 255, 0, 255}}};
  if (!gpu_scene(g, 32, 32, triangles, 6, pixel))
    return 4;
  uint32_t near = pixel[16 * 32 + 16], bg = pixel[0];
  printf("GPU=%s 2D=4/4 layers=2/2 3D_center_RGBA=%08x outside=%08x\n",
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
  snprintf(reply.device, sizeof reply.device, "%s", gpu_name(g));
  if (send(sock, &reply, sizeof reply, MSG_NOSIGNAL) != sizeof reply)
    return 2;
  for (;;) {
    struct GraphicsRequest r;
    ssize_t bytes = recv(sock, &r, sizeof r, 0);
    if (bytes < 0 && errno == EINTR)
      continue;
    if (!bytes || (bytes == sizeof r && r.op == GFX_CLOSE))
      break;
    if (bytes != sizeof r)
      return 2;
    const struct FrameSpec *f = &r.frame;
    if (!graphics_extent(f->dw, f->dh))
      return 2;
    size_t in;
    bool raster=r.op==GFX_ORB_RASTER;
    if ((r.op == GFX_COMPOSE || raster) && graphics_extent(f->sw, f->sh) &&
        graphics_region(f) && f->layer_pixels <= f->sw * f->sh && f->bar_height < f->sh)
      in = ((size_t)f->sw * f->sh + f->layer_pixels) * 4;
    else if (r.op == GFX_SCENE && r.count && r.count <= GFX_MAX_VERTICES)
      in = r.count * sizeof(struct Vertex);
    else
      return 2;
    if (in + (size_t)f->dw * f->dh * 4 > size)
      return 2;
    uint32_t *out = (uint32_t *)(shared + in);
    bool ok =
        r.op != GFX_SCENE
            ? (raster ? gpu_orb_raster(g,f,out) : gpu_compose(g,f,(uint32_t *)shared,out))
            : gpu_scene(g, f->dw, f->dh, (struct Vertex *)shared, r.count, out);
    uint32_t status = ok ? 0 : 1;
    if (send(sock, &status, sizeof status, MSG_NOSIGNAL) != sizeof status ||
        !ok)
      return 1;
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
