#include "orb-raster.h"
#if defined(__aarch64__)
#include <arm_neon.h>
#endif
#include <stdlib.h>
#include <string.h>

static unsigned minimum(unsigned a, unsigned b) { return a < b ? a : b; }
static unsigned maximum(unsigned a, unsigned b) { return a > b ? a : b; }
static struct Region orb_box(const struct FrameSpec *f, unsigned dx, unsigned dy) {
  unsigned l=f->orb.cx>dx?f->orb.cx-dx:0, t=f->orb.cy>dy?f->orb.cy-dy:0;
  return graphics_project(f, minimum(l,f->sw), minimum(t,f->sh),
      minimum(f->sw,f->orb.cx+dx+1), minimum(f->sh,f->orb.cy+dy+1));
}
size_t graphics_orb_samples(const struct OrbRaster *r) {
  return (size_t)r->grid.w*r->grid.h+(size_t)r->core.w*r->core.h;
}
bool graphics_orb_layout(const struct FrameSpec *f, struct OrbRaster *r) {
  if(!graphics_extent(f->sw,f->sh)||!graphics_extent(f->dw,f->dh)||!graphics_region(f)||
     !f->orb.span||f->orb.span>f->sw||f->orb.cx>=f->sw||f->orb.cy>=f->sh)return false;
  struct PixelFormat p=f->format;
  if((p.red&15)!=8||(p.green&15)!=8||(p.blue&15)!=8||
     ((p.red|p.green|p.blue|p.alpha)>>4 & 7) || ((p.alpha&15)!=0&&(p.alpha&15)!=8))return false;
  bool quarter=f->rotation==90||f->rotation==270;
  if((quarter?f->dh:f->dw)<f->sw||(quarter?f->dw:f->dh)<f->sh)return false;
  unsigned step=ORB_GRID_STEP, gx=f->x-f->x%step, gy=f->y-f->y%step;
  r->grid=(struct Region){gx,gy,(f->x+f->w-1-gx)/step+2,(f->y+f->h-1-gy)/step+2};
  if (f->orb.level & ORB_RIBBON) {
    r->core=(struct Region){0};
    return graphics_orb_samples(r)<=(size_t)f->dw*f->dh;
  }
  /* 光暈已在霧帶格點內，原生區域只需涵蓋當前的球緣與亮環。 */
  unsigned level=minimum(f->orb.level,100);
  unsigned dx=(f->orb.span*(70+(level+8)/9)+239)/240+11;
  unsigned dy=(f->orb.span*(36+(level+11)/12)+239)/240+6;
  struct Region b=orb_box(f,dx,dy);
  unsigned x=maximum(f->x,b.x), y=maximum(f->y,b.y);
  unsigned end=minimum(f->x+f->w,b.x+b.w), bottom=minimum(f->y+f->h,b.y+b.h);
  r->core=(struct Region){x,y,end>x?end-x:0,bottom>y?bottom-y:0};
  return graphics_orb_samples(r)<=(size_t)f->dw*f->dh;
}
static bool add_run(struct OrbMask *m,unsigned x,unsigned end) {
  if(m->count==m->capacity){
    unsigned capacity=m->capacity?m->capacity*2:256;
    struct OrbRun *p=realloc(m->runs,(size_t)capacity*sizeof *p);
    if(!p)return false;
    m->runs=p; m->capacity=capacity;
  }
  m->runs[m->count++]=(struct OrbRun){(uint16_t)x,(uint16_t)end};
  return true;
}
bool graphics_orb_mask(struct OrbMask *m,const struct FrameSpec *f,const uint32_t *src,
                       const unsigned *map_x,const unsigned *map_y) {
  if(m->height!=f->dh){
    struct OrbRow *rows=realloc(m->rows,(size_t)f->dh*sizeof *rows);
    if(!rows)return false;
    m->rows=rows; m->height=f->dh;
  }
  memset(m->rows,0,m->height*sizeof *m->rows); m->count=0;
  unsigned radius = f->orb.level & ORB_RIBBON ? 64 : 92;
  struct Region box=orb_box(f,f->orb.span+1,f->orb.span*radius/240+2);
  bool quarter=f->rotation==90||f->rotation==270;
  for(unsigned y=box.y;y<box.y+box.h;y++){
    if(y>box.y&&map_y[y]==map_y[y-1]){m->rows[y]=m->rows[y-1];continue;}
    unsigned first=m->count, end=box.x+box.w, left=end;
    size_t base=quarter?map_y[y]:(size_t)map_y[y]*f->sw;
    unsigned stride=quarter?f->sw:1;
    for(unsigned x=box.x;x<end;x++){
      if(src[base+(size_t)map_x[x]*stride]==GFX_ORB_PIXEL){
        if(left==end)left=x;
      }else if(left!=end){
        if(!add_run(m,left,x))return false;
        left=end;
      }
    }
    if(left<end&&!add_run(m,left,end))return false;
    m->rows[y]=(struct OrbRow){first,m->count-first};
  }
  return true;
}
/* 各色頻獨立取平均，適用於 RGBA、BGRA 與其他八位元色頻排列。 */
static inline uint32_t half_color(uint32_t a,uint32_t b) {
  return (a&b)+(((a^b)>>1)&0x7f7f7f7fu);
}
static inline uint32_t quarter_color(uint32_t a,uint32_t b,unsigned phase) {
  if(!phase)return a;
  uint32_t half=half_color(a,b);
  return phase==2?half:half_color(phase==1?a:b,half);
}
static void stretch(uint32_t *restrict dst,const uint32_t *restrict row,unsigned origin,unsigned x,unsigned end) {
  while(x<end && (x-origin)%ORB_GRID_STEP){
    unsigned n=(x-origin)/ORB_GRID_STEP;
    dst[x]=quarter_color(row[n],row[n+1],(x-origin)%ORB_GRID_STEP); x++;
  }
#if defined(__aarch64__)
  // 四個相鄰格點各產生四個面板畫素。逐位元組取下整平均，保留原有色階。
  for (; end - x >= 4 * ORB_GRID_STEP; x += 4 * ORB_GRID_STEP) {
    const uint32_t *source = row + (x - origin) / ORB_GRID_STEP;
    uint8x16_t a = vreinterpretq_u8_u32(vld1q_u32(source));
    uint8x16_t b = vreinterpretq_u8_u32(vld1q_u32(source + 1));
    uint8x16_t mid = vhaddq_u8(a, b);
    uint32x4x4_t samples = {{vreinterpretq_u32_u8(a),
                              vreinterpretq_u32_u8(vhaddq_u8(a, mid)),
                              vreinterpretq_u32_u8(mid),
                              vreinterpretq_u32_u8(vhaddq_u8(mid, b))}};
    vst4q_u32(dst + x, samples);
  }
#endif
  unsigned cells = (end - x) / ORB_GRID_STEP;
  const uint32_t *coarse = row + (x - origin) / ORB_GRID_STEP;
  uint32_t *out = dst + x;
  for (unsigned i = 0; i < cells; i++) {
    uint32_t a = coarse[i], b = coarse[i+1], half = half_color(a,b);
    out[4*i] = a;
    out[4*i+1] = half_color(a,half);
    out[4*i+2] = half;
    out[4*i+3] = half_color(half,b);
  }
  x += cells * ORB_GRID_STEP;
  for(;x<end;x++){
    unsigned n=(x-origin)/ORB_GRID_STEP;
    dst[x]=quarter_color(row[n],row[n+1],(x-origin)%ORB_GRID_STEP);
  }
}
void graphics_orb_blit(const struct OrbMask *m,const struct FrameSpec *f,const struct OrbRaster *r,
                       const uint32_t *samples,uint8_t *panel,size_t stride) {
  const struct Region grid=r->grid,core=r->core;
  const uint32_t *detail=samples+(size_t)grid.w*grid.h;
  uint32_t row[GFX_MAX_EDGE/ORB_GRID_STEP+2];
  for(unsigned y=f->y;y<f->y+f->h;y++){
    struct OrbRow ranges=m->rows[y];
    if(!ranges.count)continue;
    unsigned cell=(y-grid.y)/ORB_GRID_STEP, phase=(y-grid.y)%ORB_GRID_STEP;
    const uint32_t *s=samples+(size_t)cell*grid.w, *colors=s;
    if(phase){
      for(unsigned n=0;n<grid.w;n++)row[n]=quarter_color(s[n],s[n+grid.w],phase);
      colors=row;
    }
    uint32_t *dst=(uint32_t *)(panel+(size_t)y*stride);
    bool central=y>=core.y&&y<core.y+core.h;
    for(unsigned i=0;i<ranges.count;i++){
      struct OrbRun run=m->runs[ranges.first+i];
      unsigned x=maximum(f->x,run.x),end=minimum(f->x+f->w,run.end);
      if(x>=end)continue;
      unsigned left=maximum(x,core.x),right=minimum(end,core.x+core.w);
      if(!central||left>=right){stretch(dst,colors,grid.x,x,end);continue;}
      stretch(dst,colors,grid.x,x,left);
      memcpy(dst+left,detail+(size_t)(y-core.y)*core.w+left-core.x,(right-left)*sizeof *dst);
      stretch(dst,colors,grid.x,right,end);
    }
  }
}
