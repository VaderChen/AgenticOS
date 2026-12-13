/* 焦點外框、列間空白與捲動後的命中位置須一致。 */
#undef NDEBUG
#include "../linux/desktop-design.c"
#include <assert.h>
void occlusion_begin(uint32_t *,int,int);
int main(void) {
  static uint32_t frame[1024*768];
  assert(linux_font_load("/fonts")>=2);
  windows_size(1024,768-LINUX_STATUS_HEIGHT);
  occlusion_begin(frame,1024,768);
  window_open(WIN_WIDGET_GALLERY);
  for (unsigned scale=100;scale<=150;scale+=25) {
    linux_font_set_percent(scale);
    for (int g=0;g<DS_LEN(gallery_groups);++g) {
      gallery_group(g);
      struct ListView list=gallery_list(730,380);
      assert(list.rows>=2);
      struct ControlRect a=gallery_item(list,0),b=gallery_item(list,1);
      assert(a.y+a.h+4<b.y && a.h>=linux_font_pixels(13)+linux_font_pixels(11)+12);
      desktop_widget_gallery_tap(a.x+5,a.y+5,730,380);
      desktop_widget_gallery_draw(730,380);
      desktop_widget_gallery_tap(a.x+5,b.y-1,730,380);
      assert(gallery.selected==0);
      desktop_widget_gallery_tap(b.x+5,b.y+5,730,380);
      assert(gallery.selected==1);
      gallery_select(gallery_count()-1,list.rows);
      desktop_widget_gallery_draw(730,380);
      assert(gallery.selected-gallery.top<list.rows);
      desktop_widget_gallery_tap(a.x+5,a.y+5,730,380);
      assert(gallery.selected==gallery.top);
    }
  }
  puts("Widget 四個分類、三種字級、焦點留白與捲動命中通過");
}
