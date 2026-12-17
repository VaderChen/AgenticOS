#include "ram-cache.h"
static bool cache_page;
static unsigned cache_choice, cache_notice;

static void cache_choose(int value) {
  cache_choice = value < RAM_MIN_MIB ? RAM_MIN_MIB : value > RAM_MAX_MIB ? RAM_MAX_MIB : value;
  cache_notice = 0;
  desktop_invalidate();
}
static void cache_apply(void) {
  enum RamSave result = ram_save(cache_choice);
  cache_notice = result == RAM_SAVED ? T_ram_cache_saved :
                 result == RAM_BUSY ? T_ram_cache_busy : T_settings_switch_save_failed;
  desktop_invalidate();
}
static struct ControlRect cache_button(int w,int i) {
  if (i < 4) {
    struct ControlRect r = control_segment((struct ControlRect){19,148,w-38,36},i,4);
    r.x+=3; r.w-=6;
    return r;
  }
  if (i == 6) return (struct ControlRect){w-142,245,130,36};
  return (struct ControlRect){i==4 ? w-195 : w-58,63,36,36};
}
static void cache_draw(int w) {
  struct RamUsage usage = ram_usage();
  char text[80];
  control_detail_title(12,w-12,tr(T_settings_ram_cache),T_back);
  control_card(10,50,w-20,183);
  control_fit_caption((struct ControlRect){22,63,w-224,36},tr(T_ram_cache_total),INK,16,false);
  snprintf(text,sizeof text,"%u MiB",cache_choice);
  control_fit_caption((struct ControlRect){w-159,63,101,36},text,INK,16,true);
  if (usage.limit) {
    snprintf(text,sizeof text,"%.2f / %u MiB",usage.used/(double)RAM_MIB,usage.limit);
    control_fit_caption((struct ControlRect){22,103,w-219,34},tr(T_ram_cache_used),DIM,14,false);
    control_fit_caption((struct ControlRect){w-195,103,173,34},text,DIM,14,true);
  } else control_fit_caption((struct ControlRect){22,103,w-44,34},tr(T_ram_cache_missing),DANGER_INK,14,false);
  for (int i=0;i<6;i++) {
    struct ControlRect b = cache_button(w,i);
    bool selected = i < 4 && cache_choice == (unsigned)(i+1)*64;
    control_face(b.x,b.y,b.w,b.h,selected);
    snprintf(text,sizeof text,"%d MiB",(i+1)*64);
    control_fit_caption(b,i<4 ? text : i==4 ? "−" : "+",selected ? ON_ACCENT : INK,15,true);
  }
  control_fit_caption((struct ControlRect){22,190,w-44,34},tr(T_ram_cache_volatile),DIM,14,false);
  control_action(w-142,245,130,IC_CHECK,tr(T_settings_port_save),true);
  if (cache_notice) control_fit_caption((struct ControlRect){12,245,w-162,36},tr(cache_notice),
      cache_notice==T_ram_cache_saved ? DIM : DANGER_INK,14,false);
}
static void cache_tap(int x,int y,int w) {
  if (control_contains(control_detail_back(12),x,y)) {
    cache_page=false;
    desktop_invalidate();
    return;
  }
  for (int i=0;i<7;i++) if (control_contains(cache_button(w,i),x,y)) {
    if (i==6) cache_apply();
    else cache_choose(i<4 ? (i+1)*64 : (int)cache_choice+(i==4 ? -1 : 1));
    return;
  }
}
static void cache_key(unsigned key) {
  switch (key) {
  case KEY_ESCAPE: cache_page=false; desktop_invalidate(); break;
  case KEY_ENTER: case KEY_KP_ENTER: cache_apply(); break;
  case KEY_LEFT: case KEY_DOWN: cache_choose(cache_choice-1); break;
  case KEY_RIGHT: case KEY_UP: cache_choose(cache_choice+1); break;
  case KEY_HOME: cache_choose(RAM_MIN_MIB); break;
  case KEY_END: cache_choose(RAM_MAX_MIB); break;
  }
}
