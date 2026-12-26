#include "magnifier.h"
#include "../ui/collection.h"
#include "strings.h"
#include "../ui/surface.h"
#include "../../kernel/input.h"
#include <stdio.h>
#include <string.h>

enum { MAG_OFF = 1, MAG_MIN = 2, MAG_MAX = 4, MAG_MARGIN = 12 };
static unsigned zoom = MAG_OFF, preferred = MAG_MIN, focus;
static int point_x, point_y;
static bool positioned;

unsigned magnifier_zoom(void) { return zoom; }

bool magnifier_follow(int x,int y) {
  bool changed = !positioned || point_x != x || point_y != y;
  point_x = x;
  point_y = y;
  positioned = true;
  return changed && zoom != MAG_OFF;
}

static void set_zoom(unsigned next) {
  if (zoom == next) return;
  zoom = next;
  if (zoom != MAG_OFF) preferred = zoom;
  desktop_invalidate();
}

void magnifier_toggle(void) { set_zoom(zoom == MAG_OFF ? preferred : MAG_OFF); }
void magnifier_step(bool increase) {
  if (increase && zoom < MAG_MAX) set_zoom(zoom+1);
  if (!increase && zoom > MAG_OFF) set_zoom(zoom-1);
}

static unsigned clamp(unsigned value,unsigned limit) { return value < limit ? value : limit; }

struct MagnifierView magnifier_view(const struct FrameSpec *f,bool visible) {
  const struct MagnifierView empty = {0};
  if (!visible || zoom == MAG_OFF || f->sw < 320 || f->sh < f->bar_height+180)
    return empty;
  unsigned x = positioned ? clamp(point_x < 0 ? 0u : (unsigned)point_x,f->sw-1) : f->sw/2;
  unsigned y = positioned ? clamp(point_y < 0 ? 0u : (unsigned)point_y,f->sh-1) : f->sh/2;
  unsigned sw = clamp(f->sw/3,384)/zoom, sh = clamp((f->sh-f->bar_height)/3,240)/zoom;
  unsigned w = sw*zoom, h = sh*zoom;
  unsigned left = clamp(x > sw/2 ? x-sw/2 : 0,f->sw-sw);
  unsigned top = clamp(y > sh/2 ? y-sh/2 : 0,f->sh-sh);
  unsigned lens_x = x < f->sw/2 ? f->sw-MAG_MARGIN-w : MAG_MARGIN;
  unsigned lens_y = f->bar_height+MAG_MARGIN;
  /* 放大窗位於指標的另一側，來源及目的面板矩形永遠分開。 */
  struct MagnifierView view = {
    graphics_project(f,left,top,left+sw,top+sh),
    graphics_project(f,lens_x,lens_y,lens_x+w,lens_y+h)
  };
  if (!view.source.w || !view.source.h || view.lens.w < 8 || view.lens.h < 8) return empty;
  return view;
}

size_t magnifier_request(const char *request,char *reply,size_t capacity) {
  bool valid = true;
  if (!strcmp(request,"toggle")) magnifier_toggle();
  else if (!strcmp(request,"set\toff")) set_zoom(MAG_OFF);
  else if (!strncmp(request,"set\t",4) && request[4] >= '2' && request[4] <= '4' && !request[5])
    set_zoom((unsigned)(request[4]-'0'));
  else valid = !strcmp(request,"status");
  int used = valid ? snprintf(reply,capacity,"v1\t%u\t%u\n",zoom,preferred) :
                     snprintf(reply,capacity,"E\tinvalid\n");
  return used > 0 && (size_t)used < capacity ? (size_t)used : 0;
}

enum { MAG_BACK = 0, MAG_CHOICES = MAG_MAX+1 };
static struct ControlRect choice_rect(unsigned i,int width) {
  if (i == MAG_BACK) return (struct ControlRect){14,8,40,36};
  return (struct ControlRect){24,75+((int)i-1)*42,width-48,36};
}

void magnifier_panel_open(void) { focus = zoom; }

void magnifier_panel_draw(int width) {
  row_label(66,8,width-80,36,tr(T_display_magnifier),INK,1,false);
  control_card(14,60,width-28,195);
  for (unsigned i = 0; i < MAG_CHOICES; ++i) {
    struct ControlRect r = choice_rect(i,width);
    if (focus == i) rounded(r.x-2,r.y-2,r.w+4,r.h+4,CONTROL_RADIUS,ACCENT);
    if (i == MAG_BACK) control_icon_action(r,IC_BACK,T_back,false);
    else {
      char factor[12];
      snprintf(factor,sizeof factor,"%u×",i);
      button(r.x,r.y,r.w,i == MAG_OFF ? tr(T_display_color_off) : factor,i == zoom);
      if (i == zoom) linux_icon(IC_CHECK,r.x+r.w-26,r.y+10,16,PAPER,0);
    }
  }
  label(22,274,tr(T_display_magnifier_hint),DIM,1,width-22);
}

bool magnifier_panel_tap(int x,int y,int width) {
  for (unsigned i = 0; i < MAG_CHOICES; ++i) {
    if (!control_contains(choice_rect(i,width),x,y)) continue;
    if (i == MAG_BACK) return false;
    focus = i;
    set_zoom(i);
    break;
  }
  return true;
}

bool magnifier_panel_key(unsigned key,bool reverse) {
  bool enter = key == KEY_ENTER || key == KEY_KP_ENTER || key == KEY_SPACE;
  if (key == KEY_ESCAPE || (enter && focus == MAG_BACK)) return false;
  if (enter) set_zoom(focus);
  else if (key == KEY_LEFT || key == KEY_UP || key == KEY_RIGHT || key == KEY_DOWN || key == KEY_TAB) {
    bool back = key == KEY_LEFT || key == KEY_UP || (key == KEY_TAB && reverse);
    focus = (focus+(back ? MAG_CHOICES-1 : 1))%MAG_CHOICES;
    desktop_invalidate();
  }
  return true;
}
