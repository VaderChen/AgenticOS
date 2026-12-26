/* 使用實際狀態列與設定視窗測試語系、輸入法切換及偏好還原。 */
#undef NDEBUG
#include "../linux/shell/touch-ui.c"
#include <assert.h>
#include "../linux/shell/desktop-open.h"
#include <poll.h>

void occlusion_begin(uint32_t *,int,int);
void occlusion_finish(uint32_t *);
void occlusion_draw_scene(void);
void occlusion_test_composition(bool);

static void tap_language_row(int index) {
  const struct Window *win=window_get(WIN_LANGUAGE);
  assert(window_focus()==WIN_LANGUAGE && !linux_context_menu_active());
  int row=option_row_height(WIN_LANGUAGE,win->h-40);
  int y=OPTION_TOP+index*row+row/2;
  assert(y<win->h-40);
  assert(linux_surface_tap(win->x+32,win->y+36+y,windows_width(),windows_height()));
}

static void menu_key(unsigned key) {
  assert(linux_surface_key(key,true));
  linux_surface_key(key,false);
}

int main(int argc,char **argv) {
  bool composing_test = argc==2 && !strcmp(argv[1],"composing");
  if (composing_test || (argc==2 && (!strcmp(argv[1],"serve") || !strcmp(argv[1],"locked")))) {
    if (composing_test) {
      desktop_select_input(1);
      occlusion_test_composition(true);
    }
    desktop_open_start();
    struct pollfd fds[DESKTOP_OPEN_FDS];
    desktop_open_waiters(fds);
    assert(fds[0].fd>=0);
    puts("ready");
    fflush(stdout);
    for (;;) {
      desktop_open_waiters(fds);
      assert(poll(fds,DESKTOP_OPEN_FDS,5000)>0);
      desktop_open_poll(fds,hal.millis(),strcmp(argv[1],"locked")!=0);
      if (composing_test) assert(desktop_input_composing());
    }
  }
  assert(argc==5 && linux_font_load("/fonts")>=2);
  int w=atoi(argv[1]),h=atoi(argv[2]),locale=atoi(argv[3]),methods=atoi(argv[4]);
  assert(w>0 && w<=1024 && h>0 && h<=768);
  static uint32_t frame[1024*768],pixels[1024*768];
  windows_size(w,h-LINUX_STATUS_HEIGHT);
  occlusion_begin(frame,w,h);
  on_frame('G',"zh-TW");
  on_frame(0x01,"ja\tjapanese-romaji");
  on_frame(0x01,"zh-TW\tsmart-zhuyin");
  on_frame(0x01,"zh-TW\tunknown");
  assert(!strcmp(desktop_input_id(desktop_input_option()),"smart-zhuyin"));
  struct ControlRect hit;
  if (w>=1024) {
    static const struct {unsigned hint; enum WinId id;} targets[] = {
      {T_monitor,WIN_MONITOR}, {T_plans,WIN_PLANS}, {T_sys_language,WIN_LANGUAGE},
      {T_show_keyboard,WIN_NONE}, {T_voice_settings,WIN_VOICE}, {T_account_title,WIN_ACCOUNT},
      {T_usage_title,WIN_USAGE}, {T_bt_title,WIN_BLUETOOTH}, {T_net_title,WIN_WIFI},
      {T_volume,WIN_AUDIO_DEVICES}, {T_display_panel,WIN_DISPLAY}, {T_battery,WIN_POWER},
      {T_notifications,WIN_NOTIFICATIONS}, {T_date_time,WIN_TIME}
    };
    for (unsigned i=0;i<sizeof targets/sizeof *targets;++i) {
      int left=0;
      while (left<w && shell_bar_hint(left,w,&hit)!=targets[i].hint) ++left;
      assert(left<w);
      enum WinId previous = window_focus();
      unsigned method = desktop_input_option();
      linux_status_tap(hit.x+hit.w/2,w);
      if (targets[i].hint == T_show_keyboard) {
        assert(keyboard_visible() && window_focus()==previous);
        assert(shell_bar_hint(left,w,&hit)==T_hint_hide_keyboard);
        linux_status_tap(hit.x+hit.w/2,w);
        assert(!keyboard_visible() && window_focus()==previous && desktop_input_option()==method);
        assert(option_count(WIN_INPUT)==desktop_input_count());
        continue;
      }
      if (window_focus()!=targets[i].id) fprintf(stderr,"入口 %u，焦點 %d\n",i,window_focus());
      assert(!linux_context_menu_active() && window_focus()==targets[i].id);
      window_close(targets[i].id);
    }
  }
  int x=0;
  while (x<w && shell_bar_hint(x,w,&hit)!=T_sys_language) ++x;
  assert(x<w);
  x=hit.x+hit.w/2;
  linux_status_tap(x,w);
  assert(window_focus()==WIN_LANGUAGE && !linux_context_menu_active());
  menu_key(KEY_ESCAPE);
  assert(!window_get(WIN_LANGUAGE)->open);
  linux_status_tap(x,w);
  tap_language_row(2);
  assert(desktop_locale()==2 && !linux_context_menu_active());
  assert(!strcmp(desktop_input_id(desktop_input_option()),"japanese-romaji"));
  linux_status_tap(x,w);
  tap_language_row(UI_LANGUAGE_COUNT);
  assert(window_focus()==WIN_INPUT);
  menu_key(KEY_HOME);
  menu_key(KEY_ENTER);
  window_close(WIN_INPUT);
  assert(!desktop_input_option() && !linux_context_menu_active());
  linux_status_tap(x,w);
  tap_language_row(1);
  assert(!strcmp(desktop_input_id(desktop_input_option()),"smart-zhuyin"));
  linux_status_tap(x,w);
  menu_key(KEY_END);
  menu_key(KEY_ENTER);
  assert(window_focus()==WIN_INPUT && !linux_context_menu_active());
  menu_key(KEY_UP);
  menu_key(KEY_ENTER);
  assert(!linux_context_menu_active() && !strcmp(desktop_input_id(desktop_input_option()),"zhuyin"));
  window_close(WIN_INPUT);
  desktop_set_language(2);
  assert(!desktop_input_option());
  desktop_set_language(1);
  assert(!strcmp(desktop_input_id(desktop_input_option()),"zhuyin"));
  desktop_set_language(locale);
  linux_status_tap(x,w);
  if (methods) tap_language_row(UI_LANGUAGE_COUNT);
  assert(window_focus()==(methods ? WIN_INPUT : WIN_LANGUAGE));
  assert(!linux_context_menu_active());
  occlusion_draw_scene();
  occlusion_finish(pixels);
  printf("P6\n%d %d\n255\n",w,h);
  for(int i=0;i<w*h;i++){putchar(pixels[i]>>16);putchar(pixels[i]>>8);putchar(pixels[i]);}
  return 0;
}
