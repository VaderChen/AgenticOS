/* 透過播放器實際封包入口核對頻譜的局部重繪與遮擋。 */
#undef NDEBUG
#define hal visual_hal
#include "../linux/apps/media-view.c"
#undef hal
#include "../linux/graphics/damage.h"
#include "../linux/shell/shell-menu.h"
#include <assert.h>

enum { WIDTH = 960, HEIGHT = 600 };
static uint32_t panel[WIDTH*HEIGHT], old[WIDTH*HEIGHT], local[WIDTH*HEIGHT];
static uint64_t tick = VISUAL_HUE_STEP_MS*20;
static uint64_t visual_clock(void) { return tick; }
const Hardware visual_hal = {.millis=visual_clock};
void occlusion_begin(uint32_t *,int,int);
void occlusion_draw_scene(void);
struct DamageRegions occlusion_take_retained_damage(void);

static void send_signal(int peer,const struct MediaSignal *body) {
  const struct MediaPacket packet = {MEDIA_SIGNAL,sizeof(struct MediaSignal),0,0};
  assert(send(peer,&packet,sizeof packet,0) == sizeof packet);
  assert(send(peer,body,sizeof *body,0) == sizeof *body);
}
static void media_signal(int peer,unsigned level) {
  struct MediaSignal body;
  for (unsigned i = 0; i < MEDIA_BARS; ++i)
    body.bars[i] = (uint8_t)((level+7*i)%MEDIA_LEVELS);
  for (unsigned i = 0; i < MEDIA_WAVE_POINTS; ++i) {
    body.wave[i].top = (uint8_t)(35+(level+i)%29);
    body.wave[i].bottom = (uint8_t)(64+(level+i)%42);
  }
  send_signal(peer,&body);
}
static void status(int peer,unsigned flags) {
  const struct MediaPacket packet = {MEDIA_STATUS,flags,0,30000};
  assert(send(peer,&packet,sizeof packet,0) == sizeof packet);
}
static void frame_bytes(int peer, size_t count) {
  static uint8_t pixels[16384];
  memset(pixels,0x53,sizeof pixels);
  while (count) {
    size_t bytes = count < sizeof pixels ? count : sizeof pixels;
    assert(send(peer,pixels,bytes,0) == (ssize_t)bytes);
    count -= bytes;
    media_view_poll();
  }
}
static void frame_header(int peer) {
  const struct MediaPacket image = {MEDIA_FRAME,MEDIA_WIDTH,MEDIA_HEIGHT,0};
  assert(send(peer,&image,sizeof image,0) == sizeof image);
}
static void check_frame_reclaim(void) {
  window_open(WIN_MEDIA);
  int peer[2];
  assert(!socketpair(AF_UNIX,SOCK_STREAM|SOCK_NONBLOCK,0,peer));
  player.fd = peer[0];
  player.visible = true;
  status(peer[1],MEDIA_READY|MEDIA_PAUSED);
  frame_header(peer[1]);
  frame_bytes(peer[1],FRAME_SIZE);
  frame_header(peer[1]);
  frame_bytes(peer[1],FRAME_SIZE);
  assert(player.front && player.back && player.front[0] == 0x53535353u);
  assert(media_view_idle_wait(tick,30000) == MEDIA_FRAME_IDLE_MS);
  tick += MEDIA_FRAME_IDLE_MS;
  media_view_poll();
  assert(player.front && !player.back);

  windows_title_action(WIN_MEDIA,WINDOW_ACTION_MINIMIZE);
  media_view_poll();
  tick += MEDIA_FRAME_IDLE_MS;
  media_view_poll();
  assert(player.front && player.front[0] == 0x53535353u);

  status(peer[1],MEDIA_READY|MEDIA_PAUSED|MEDIA_REFRESH_ON_SHOW);
  frame_header(peer[1]);
  frame_bytes(peer[1],4096);
  assert(player.front && player.back && player.read == 4096);
  uint32_t *in_flight = player.back;
  tick += MEDIA_FRAME_IDLE_MS;
  assert(media_view_idle_wait(tick,30000) == 0);
  media_view_poll();
  assert(!player.front && player.back == in_flight && player.read == 4096);
  assert(media_view_idle_wait(tick,30000) == 30000);
  frame_bytes(peer[1],FRAME_SIZE-4096);
  assert(!player.front && !player.back && !player.header_read);

  window_open(WIN_MEDIA);
  frame_header(peer[1]);
  frame_bytes(peer[1],FRAME_SIZE);
  assert(player.front && player.front[0] == 0x53535353u);
  assert((player.status & MEDIA_PAUSED) && !player.back);
  close(peer[1]);
  window_close(WIN_MEDIA);
  puts("畫格回收、分段封包、舊播放引擎及暫停還原均通過。");
}
static struct Region plot_bounds(void) {
  const struct Window *w = window_get(WIN_MEDIA);
  return (struct Region){w->x+2+18,w->y+36+LINUX_STATUS_HEIGHT+100,w->w-40,w->h-250};
}
static bool inside_plot(struct Region p,unsigned x,unsigned y) {
  return x >= p.x && x-p.x < p.w && y >= p.y && y-p.y < p.h;
}
static struct Region expect_plot(void) {
  const struct DamageRegions damage = occlusion_take_retained_damage();
  const struct Region plot = plot_bounds(), changed = damage.areas[0];
  assert(damage.count == 1 && changed.x == plot.x && changed.y == plot.y &&
         changed.w == plot.w && changed.h == plot.h);
  return changed;
}

int main(int argc,char **argv) {
  assert((argc == 2 || argc == 3) && linux_font_load(argv[1]) >= 2);
  occlusion_begin(panel,WIDTH,HEIGHT);
  linux_surface_draw(WIDTH,HEIGHT-LINUX_STATUS_HEIGHT);
  if (window_get(WIN_WIFI)->open) window_close(WIN_WIFI);
  on_frame('@',"advanced");
  window_open(WIN_MEDIA);
  int peer[2];
  assert(!socketpair(AF_UNIX,SOCK_STREAM|SOCK_NONBLOCK,0,peer));
  player.fd = peer[0];
  player.visible = true;
  player.colors = false;
  status(peer[1],MEDIA_READY|MEDIA_AUDIO_ONLY);
  media_signal(peer[1],22);
  media_view_poll();
  assert(player.have_signal);
  occlusion_draw_scene();

  for (unsigned mode = MEDIA_SPECTRUM; mode <= MEDIA_BOTH; ++mode) {
    player.visual = mode;
    occlusion_draw_scene();
    memcpy(old,panel,sizeof panel);
    /* 同一次輪詢可能收到多張分析畫格，最後一張決定畫面。 */
    media_signal(peer[1],73+mode);
    media_signal(peer[1],93+mode);
    media_view_poll();
    assert(player.signal.basic.bars[0] == 93+mode);
    struct Region plot = expect_plot();
    bool changed = false;
    for (unsigned y = 0; y < HEIGHT; ++y)
      for (unsigned x = 0; x < WIDTH; ++x)
        if (panel[y*WIDTH+x] != old[y*WIDTH+x]) {
          assert(inside_plot(plot,x,y));
          changed = true;
        }
    assert(changed);
    memcpy(local,panel,sizeof panel);
    occlusion_draw_scene();
    assert(!memcmp(panel,local,sizeof panel));
    if (argc == 3 && mode == MEDIA_BOTH) {
      FILE *out = fopen(argv[2],"wb");
      assert(out && fwrite(&plot,sizeof plot,1,out) == 1);
      assert(fwrite(panel,sizeof panel,1,out) == 1 && !fclose(out));
    }
  }

  /* 這輪最後一幀與目前相同，即使中間有變化也不重畫，流動色彩除外。 */
  memcpy(old,panel,sizeof panel);
  media_signal(peer[1],38);
  media_signal(peer[1],93+MEDIA_BOTH);
  media_view_poll();
  assert(!occlusion_take_retained_damage().count && !memcmp(old,panel,sizeof panel));
  player.colors = true;
  media_signal(peer[1],93+MEDIA_BOTH);
  media_view_poll();
  expect_plot();
  assert(player.color_phase == 20);
  memcpy(old,panel,sizeof panel);
  tick += VISUAL_HUE_STEP_MS*VISUAL_HUE_STEPS;
  media_signal(peer[1],93+MEDIA_BOTH);
  media_view_poll();
  expect_plot();
  assert(memcmp(old,panel,sizeof panel));

  player.visual = MEDIA_WAVEFORM;
  occlusion_draw_scene();
  struct MediaSignal invisible_change = player.signal.basic;
  invisible_change.bars[0] = 17;
  tick += VISUAL_HUE_STEP_MS;
  send_signal(peer[1],&invisible_change);
  media_view_poll();
  assert(!occlusion_take_retained_damage().count);
  assert(player.color_phase == 20+VISUAL_HUE_STEPS);
  player.visual = MEDIA_SPECTRUM;
  occlusion_draw_scene();
  player.colors = false;
  occlusion_draw_scene();
  invisible_change.wave[0].top = 2;
  send_signal(peer[1],&invisible_change);
  media_view_poll();
  assert(!occlusion_take_retained_damage().count);

  struct Region plot = plot_bounds();
  const struct MediaSignal silence = {0};
  send_signal(peer[1],&silence);
  media_view_poll();
  expect_plot();
  /* 無訊號時整列只能看到背景，不能把零振幅補成假柱。 */
  for (unsigned y = plot.y; y < plot.y+plot.h; ++y)
    for (unsigned x = plot.x+1; x < plot.x+plot.w; ++x)
      assert(panel[y*WIDTH+x] == panel[y*WIDTH+plot.x]);
  player.colors = true;
  tick += VISUAL_HUE_STEP_MS;
  send_signal(peer[1],&silence);
  media_view_poll();
  assert(!occlusion_take_retained_damage().count);
  player.colors = false;

  const struct Window *window = window_get(WIN_MEDIA);
  const int edge_x = window->x+window->w/2, edge_y = window->y+window->h-1;
  assert(windows_press(edge_x,edge_y,NULL));
  assert(windows_move(edge_x,edge_y-1000,false));
  assert(window->h == window->min_h);
  occlusion_draw_scene();
  plot = plot_bounds();
  assert((plot.h-8)*4/5 < MEDIA_LEVELS);
  memcpy(old,panel,sizeof panel);
  struct MediaSignal whisper = silence;
  whisper.bars[MEDIA_BARS/2] = 1;
  send_signal(peer[1],&whisper);
  media_view_poll();
  expect_plot();
  unsigned changed_rows = 0;
  for (unsigned y = plot.y; y < plot.y+plot.h; ++y)
    changed_rows += memcmp(panel+y*WIDTH+plot.x,old+y*WIDTH+plot.x,plot.w*sizeof(*panel)) != 0;
  assert(changed_rows == 1);

  player.visual = MEDIA_WAVEFORM;
  occlusion_draw_scene();
  struct MediaDetailSignal detail = {0};
  memset(detail.wave,MEDIA_LEVELS/2,sizeof detail.wave);
  detail.wave[1] = 0;
  detail.wave[2] = MEDIA_LEVELS-1;
  const struct MediaPacket detail_packet = {MEDIA_SIGNAL,sizeof detail,0,0};
  assert(send(peer[1],&detail_packet,sizeof detail_packet,0) == sizeof detail_packet);
  assert(send(peer[1],&detail,sizeof detail/2,0) == sizeof detail/2);
  media_view_poll();
  assert(!player.detail_signal && !occlusion_take_retained_damage().count);
  assert(send(peer[1],(char *)&detail+sizeof detail/2,sizeof detail/2,0) == sizeof detail/2);
  media_view_poll();
  assert(player.detail_signal);
  expect_plot();
  const struct WaveColumn peak = wave_column(0,400);
  assert(peak.top == 0 && peak.bottom == (MEDIA_LEVELS-1)*256);
  assert(peak.midpoint == (MEDIA_LEVELS*2-1)*64);
  const struct WaveColumn interpolated = wave_column(2*MEDIA_DETAIL_POINTS-2,2*MEDIA_DETAIL_POINTS-1);
  assert(interpolated.top == MEDIA_LEVELS*128 && interpolated.midpoint == interpolated.top &&
         interpolated.bottom == interpolated.top);

  player.visual = MEDIA_BOTH;
  player.colors = true;
  status(peer[1],MEDIA_READY|MEDIA_AUDIO_ONLY|MEDIA_PAUSED);
  media_view_poll();
  occlusion_draw_scene();
  const unsigned paused_phase = player.color_phase;
  tick += VISUAL_HUE_STEP_MS*10;
  media_signal(peer[1],56);
  media_view_poll();
  assert(!occlusion_take_retained_damage().count && player.color_phase == paused_phase);
  status(peer[1],MEDIA_READY|MEDIA_AUDIO_ONLY);
  media_view_poll();
  occlusion_draw_scene();

  /* 有上層選單時保留整個舊畫面，下一次完整重繪才套用最新訊號。 */
  shell_bar_tap(6,WIDTH);
  occlusion_draw_scene();
  memcpy(old,panel,sizeof panel);
  media_signal(peer[1],127);
  media_view_poll();
  assert(!memcmp(old,panel,sizeof panel) && !occlusion_take_retained_damage().count);
  shell_menu_close();
  occlusion_draw_scene();
  assert(memcmp(old,panel,sizeof panel));

  window_open(WIN_TIME);
  occlusion_draw_scene();
  memcpy(old,panel,sizeof panel);
  media_signal(peer[1],12);
  media_view_poll();
  assert(!memcmp(old,panel,sizeof panel) && !occlusion_take_retained_damage().count);
  occlusion_draw_scene();
  window_close(WIN_TIME);
  occlusion_draw_scene();
  media_signal(peer[1],23);
  media_view_poll();
  expect_plot();

  assert(media_view_toggle_fullscreen());
  occlusion_draw_scene();
  media_signal(peer[1],61);
  media_view_poll();
  const struct DamageRegions immersive = occlusion_take_retained_damage();
  assert(immersive.count == 1 && immersive.areas[0].x == 18 && immersive.areas[0].y == 18 &&
         immersive.areas[0].w == WIDTH-36 && immersive.areas[0].h == HEIGHT-36-118-VISUAL_FULL_TOOLBAR);
  memcpy(local,panel,sizeof panel);
  occlusion_draw_scene();
  assert(!memcmp(panel,local,sizeof panel));
  tick += 2501;
  media_view_tick(tick);
  occlusion_draw_scene();
  media_signal(peer[1],54);
  media_view_poll();
  const struct DamageRegions expanded = occlusion_take_retained_damage();
  assert(expanded.count == 1 && expanded.areas[0].h == HEIGHT-36);
  assert(media_view_toggle_fullscreen());
  close(peer[1]);
  window_close(WIN_MEDIA);
  puts("柱狀頻譜、波形、疊加、色彩和全螢幕局部更新通過，暫停、遮擋及靜音畫面正常。");
  check_frame_reclaim();
  return 0;
}
