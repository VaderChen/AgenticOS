#undef NDEBUG
#include "../linux/apps/svn-view.c"
#include "../linux/files/files-view.h"
#include "../linux/ui/font.h"
#include <assert.h>
#include <poll.h>

void occlusion_begin(uint32_t *,int,int);
void occlusion_draw_scene(void);
static uint32_t pixels[960*640];
static void settle(void) {
  uint64_t end=hal.millis()+15000;
  while (view.worker>0) {
    struct pollfd p={svn_fd(),POLLIN,0};
    assert(hal.millis()<end && poll(&p,1,20)>=0);
    svn_poll();
  }
  occlusion_draw_scene();
}
int main(int argc,char **argv) {
  assert(argc==4 && linux_font_load(argv[1])>=2);
  desktop_set_language(1);
  windows_size(960,640-LINUX_STATUS_HEIGHT);
  occlusion_begin(pixels,960,640);
  occlusion_draw_scene();
  window_close(WIN_WIFI);
  svn_open(argv[3]);
  svn_open(argv[2]);
  assert(window_focus()==WIN_SVN);
  settle();
  assert(!view.failed && view.count && strstr(view.text,"文件"));
  const struct Window *p=window_get(WIN_SVN);
  int w=p->w-4;
  struct ControlRect r=control_segment(tabs(w),1,3);
  svn_tap(r.x+2,r.y+3,w,p->h-40);
  settle();
  assert(!view.failed && view.count>3 && !strncmp(view.text,"Index:",6));
  assert(svn_key(KEY_TAB,true,false));
  settle();
  assert(!view.failed && view.count && !strncmp(view.text,"Path:",5));
  svn_open(argv[3]);settle();
  assert(view.failed && !view.count);
  svn_open(argv[2]);
  assert(svn_key(KEY_ESCAPE,true,false));
  settle();
  assert(!window_get(WIN_SVN)->open && !view.text && !view.offset && view.fd<0);
  return 0;
}
