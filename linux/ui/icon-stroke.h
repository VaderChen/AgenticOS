#ifndef AGENTICOS_ICON_STROKE_H
#define AGENTICOS_ICON_STROKE_H

#include <math.h>
#include <stdint.h>

typedef struct {
  int x, y, s;
  uint32_t c;
  uint64_t *samples;
  int pitch;
} Pen;

static void stroke(Pen p, float ax, float ay, float bx, float by, float width) {
  float k = p.s / 24.f;
  ax *= k;
  ay *= k;
  bx *= k;
  by *= k;
  width = width * k / 2;
  int x0 = (int)floorf(fminf(ax, bx) - width - 1),
      x1 = (int)ceilf(fmaxf(ax, bx) + width + 1);
  int y0 = (int)floorf(fminf(ay, by) - width - 1),
      y1 = (int)ceilf(fmaxf(ay, by) + width + 1);
  float dx = bx - ax, dy = by - ay, len = dx * dx + dy * dy;
  for (int y = y0; y <= y1; y++)
    for (int x = x0; x <= x1; x++) {
      float px = x + .5f - ax, py = y + .5f - ay,
            t = len ? (px * dx + py * dy) / len : 0;
      t = fmaxf(0, fminf(1, t));
      if(x < -2 || y < -2 || x>=p.s+2 || y>=p.s+2)continue;
      float ex=px-t*dx,ey=py-t*dy;
      float distance=sqrtf(ex*ex+ey*ey);
      if(distance>=width+0.71f)continue;
      uint64_t *mask=&p.samples[(y+2)*p.pitch+x+2];
      if(*mask==UINT64_MAX)continue;
      if(distance<=width-0.71f){*mask=UINT64_MAX;continue;}
      for(int row=0;row<8;row++)for(int col=0;col<8;col++){
        float sx=px+(col-3.5f)/8.f, sy=py+(row-3.5f)/8.f;
        float along=len?fminf(1.f,fmaxf(0.f,(sx*dx+sy*dy)/len)):0.f;
        float ex=sx-along*dx, ey=sy-along*dy;
        if(ex*ex+ey*ey<=width*width)*mask|=UINT64_C(1)<<(8*row+col);
      }
    }
}

#endif
