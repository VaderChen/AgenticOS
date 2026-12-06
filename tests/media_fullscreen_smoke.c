/* 驗證原生播放器在完整面板、一般視窗及最大化視窗之間切換。 */
#undef NDEBUG
#include "../linux/media-view.c"
#include "../linux/screenshot.h"
#include <assert.h>

enum { WIDTH=1280, HEIGHT=720 };
static uint32_t panel[WIDTH*HEIGHT];
void occlusion_begin(uint32_t *,int,int);
void occlusion_draw_scene(void);
bool occlusion_retained_update(void);
struct ControlRect occlusion_hint_box(enum WinId,unsigned);

static void press(unsigned key) {
  on_key(key,true);
  on_key(key,false);
}
static void click(int x,int y,bool mouse) {
  linux_pointer(x,y,false,mouse);
  linux_pointer(x,y,true,mouse);
  linux_pointer(x,y,false,mouse);
}
static void pump(void) {
  struct pollfd input = {media_view_fd(),media_view_events(),0};
  poll(&input,1,10);
  media_view_poll();
}
static void ready(const char *source,bool audio) {
  media_view_open_file(source);
  const uint64_t deadline = hal.millis()+6000;
  while (hal.millis() < deadline && (!(player.status & MEDIA_READY) || (!audio && !player.front))) pump();
  if (!(player.status & MEDIA_READY) || !!(player.status & MEDIA_AUDIO_ONLY) != audio)
    fprintf(stderr,"%s：播放器狀態 %u，%s\n",source,player.status,player.message ? tr(player.message) : "");
  assert((player.status & MEDIA_READY) && !!(player.status & MEDIA_AUDIO_ONLY) == audio);
  if (!audio) assert(player.front);
  occlusion_draw_scene();
}
static void check_window(struct Window before) {
  const struct Window *now = window_get(WIN_MEDIA);
  assert(now->placement == before.placement && now->x == before.x && now->y == before.y &&
         now->w == before.w && now->h == before.h);
}
static uint32_t video_pixel(int x,int y) {
  return player.front[(y*MEDIA_HEIGHT/HEIGHT)*MEDIA_WIDTH+x*MEDIA_WIDTH/WIDTH] & 0xffffff;
}
int main(int argc,char **argv) {
  assert(argc == 4 && linux_font_load("/fonts") >= 2);
  char preferences[] = "/tmp/agenticos-media-smoke.XXXXXX";
  assert(mkdtemp(preferences) && !setenv("HOME",preferences,1));
  occlusion_begin(panel,WIDTH,HEIGHT);
  linux_surface_draw(WIDTH,HEIGHT-LINUX_STATUS_HEIGHT);
  window_close(WIN_WIFI);
  desktop_set_language(1);
  ready(argv[1],false);

  struct Window normal = *window_get(WIN_MEDIA);
  struct ControlRect button = playback_button(PLAYBACK_FULLSCREEN,normal.h-40);
  click(normal.x+2+button.x+10,normal.y+36+LINUX_STATUS_HEIGHT+button.y+10,false);
  assert(window_fullscreen_id() == WIN_MEDIA);
  occlusion_draw_scene();
  check_window(normal);
  assert(linux_desktop_bar_height() == 0 && linux_display_pixel(50,0) == video_pixel(50,0));
  struct ControlRect toggle = occlusion_hint_box(WIN_MEDIA,T_plan_pause);
  assert(toggle.w == 40 && toggle.h == 36);

  for (unsigned lang = 0; lang < UI_LANGUAGE_COUNT; ++lang) {
    desktop_set_language(lang);
    assert(text_width(tr(T_media_fullscreen_exit))+31 <= fullscreen_exit(fullscreen_panel(WIDTH,HEIGHT)).w);
    struct ControlRect file = source_button(false), stream = source_button(true);
    assert(file.w == 40 && stream.w == 40 && queue_toggle(506).w == 40);
    assert(*tr(T_media_open_file) && *tr(T_media_open_stream) && *tr(T_media_queue));
    assert(file.x+file.w < stream.x && stream.x+stream.w < queue_toggle(506).x);
  }
  desktop_set_language(1);
  struct ControlRect controls = fullscreen_panel(WIDTH,HEIGHT);
  assert(media_view_fullscreen_controls(hal.millis()));
  player.fullscreen_controls_until = hal.millis()-1;
  media_view_tick(hal.millis());
  occlusion_draw_scene();
  assert(!media_view_fullscreen_controls(hal.millis()));
  assert(linux_display_pixel(controls.x+25,controls.y+10) == video_pixel(controls.x+25,controls.y+10));

  uint32_t *previous = player.front;
  const uint64_t frame_deadline = hal.millis()+2000;
  while (player.front == previous && hal.millis() < frame_deadline) pump();
  assert(player.front != previous && occlusion_retained_update());
  assert(linux_display_pixel(50,0) == video_pixel(50,0));

  linux_pointer(55,60,false,true);
  assert(media_view_fullscreen_controls(hal.millis()));
  player.fullscreen_controls_until = 0;
  click(280,45,false);
  assert(media_view_fullscreen_controls(hal.millis()));
  struct ControlRect seek = fullscreen_seek(controls);
  click(seek.x+seek.w/2,seek.y+6,false);
  uint64_t seek_deadline = hal.millis()+3000;
  while (player.position < 6000 && hal.millis() < seek_deadline) pump();
  assert(player.position >= 6000);
  click(controls.x+35,controls.y+65,false);
  const uint64_t pause_deadline = hal.millis()+2000;
  while (!(player.status & MEDIA_PAUSED) && hal.millis() < pause_deadline) pump();
  assert(player.status & MEDIA_PAUSED);
  const pid_t worker = player.worker;
  press(KEY_ESCAPE);
  occlusion_draw_scene();
  check_window(normal);
  assert(linux_desktop_bar_height() == LINUX_STATUS_HEIGHT && player.worker == worker && player.position >= 6000 &&
         (player.status & MEDIA_PAUSED));

  click(normal.x+normal.w-96,normal.y+LINUX_STATUS_HEIGHT+15,true);
  struct Window maximized = *window_get(WIN_MEDIA);
  assert(maximized.placement == WINDOW_MAXIMIZED);
  on_key(KEY_F11,true);
  on_key(KEY_F11,true);
  on_key(KEY_F11,false);
  assert(window_fullscreen_id() == WIN_MEDIA);
  occlusion_draw_scene();
  on_key(KEY_LEFT_ALT,true);
  press(KEY_PRINT_SCREEN);
  on_key(KEY_LEFT_ALT,false);
  assert(screenshot_pending() && window_fullscreen_id() == WIN_MEDIA);
  screenshot_cancel();
  struct ControlRect exit = fullscreen_exit(controls);
  click(exit.x+12,exit.y+10,false);
  check_window(maximized);
  assert(window_fullscreen_id() == WIN_NONE);

  window_open(WIN_TIME);
  ready(argv[2],false);
  on_key(KEY_LEFT_CTRL,true);
  press(KEY_F);
  on_key(KEY_LEFT_CTRL,false);
  assert(window_fullscreen_id() == WIN_MEDIA);
  occlusion_draw_scene();
  assert(linux_display_pixel(2,HEIGHT/2) == 0 && linux_display_pixel(WIDTH/2,HEIGHT/2) != 0);
  on_key(KEY_LEFT_ALT,true);
  press(KEY_TAB);
  assert(windows_switcher_active());
  on_key(KEY_LEFT_ALT,false);
  assert(window_fullscreen_id() == WIN_NONE && window_focus() == WIN_TIME);
  window_close(WIN_TIME);
  press(KEY_F11);
  assert(window_fullscreen_id() == WIN_MEDIA);
  ready(argv[3],true);
  /* 切換到音樂時沿用全螢幕；分析資料取代影片畫格。 */
  const uint64_t signal_deadline = hal.millis()+3000;
  while (!player.have_signal && hal.millis() < signal_deadline) pump();
  assert(player.have_signal && player.detail_signal && window_fullscreen_id() == WIN_MEDIA);
  occlusion_draw_scene();
  assert(linux_desktop_bar_height() == 0 && linux_display_pixel(18,18) != 0);
  const pid_t audio_worker = player.worker;
  linux_pointer(WIDTH/2,HEIGHT-40,false,true);
  const struct ControlRect visual = fullscreen_visual_toolbar(controls);
  for (unsigned mode = 0; mode < VISUAL_OPTIONS; ++mode) {
    const struct ControlRect option = visual_option(visual,mode);
    click(option.x+option.w/2,option.y+option.h/2,mode%2 == 0);
    occlusion_draw_scene();
    assert(window_fullscreen_id() == WIN_MEDIA && player.worker == audio_worker);
    if (mode == VISUAL_COLORS_OPTION) assert(player.colors);
    else assert(player.visual == mode);
  }
  const struct ControlRect wave = visual_option(visual,MEDIA_WAVEFORM);
  click(wave.x+wave.w/2,wave.y+wave.h/2,true);
  assert(player.visual == MEDIA_WAVEFORM && player.colors);
  press(KEY_ESCAPE);
  occlusion_draw_scene();
  assert(window_fullscreen_id() == WIN_NONE && linux_desktop_bar_height() == LINUX_STATUS_HEIGHT);
  check_window(maximized);
  player.visual = MEDIA_BOTH;
  player.colors = player.loaded_preferences = false;
  load_preferences();
  assert(player.visual == MEDIA_WAVEFORM && player.colors);
  press(KEY_F11);
  assert(window_fullscreen_id() == WIN_MEDIA);
  press(KEY_ESCAPE);
  window_close(WIN_MEDIA);
  char settings[PATH_MAX];
  assert(preferences_path(settings,sizeof settings) && !unlink(settings) && !rmdir(preferences));
  puts("影片全螢幕、直式比例、音樂視覺化模式與色彩切換、偏好保存、滑鼠與觸控通過");
  return 0;
}
