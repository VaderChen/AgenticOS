#ifndef AGENTICOS_LINUX
#define AGENTICOS_LINUX
#endif
#include "../linux/audio-devices-view.c"
#undef NDEBUG
#include <assert.h>

/* 驗證分段最右側的餘數像素也能命中，列高切換不碰到底部狀態。 */
int main(void) {
  for (int w=320;w<=1024;++w) {
    struct ControlRect out=tab(OUTPUT,w), in=tab(INPUT,w);
    assert(out.x+out.w==in.x && in.x+in.w<=spatial_button(w).x);
    int x=12;
    for (int i=0;i<SPATIAL_MODES;++i) {
      struct ControlRect r=spatial_option(i,w);
      assert(r.x==x && control_contains(r,x+r.w-1,r.y+r.h-1));
      x+=r.w;
    }
    assert(x==w-12);
  }
  snapshot.spatial_supported=true;
  for (direction=OUTPUT;direction<DIRECTIONS;++direction) {
    for (int h=280;h<=800;++h) {
      struct ListView v=list(400,h);
      assert(v.rows>=1 && v.area.y+v.area.h<=h-36);
      assert(v.rows==list(0,h).rows);
      for (int i=0;i<v.rows;++i) {
        struct ControlRect r=list_view_row(v,i);
        assert(list_view_hit(v,r.x,r.y+r.h-1)==i);
      }
    }
  }
}
