/* 比對實際狀態列的預乘像素、軟體合成與 2× 反鋸齒資料，並檢查帶有列尾填補的面板。 */
#undef NDEBUG
#include "../kernel/desktop.c"
#include "../linux/shell/shell-menu.h"
#include "../linux/connectivity/bluetooth-view.h"
#include "../linux/input/keyboard.h"
#include "../linux/monitor/hardware-status.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

enum { MAX_BAR = 1920, PAD = 19, BAR_TEST_ROWS = LINUX_STATUS_HEIGHT + 8 };
static uint32_t framebuffer[(MAX_BAR + PAD) * 600];
static uint32_t background[MAX_BAR * 8];
static struct StatusPixel { uint32_t raw, resolved, quadrants[4]; } result[MAX_BAR * LINUX_STATUS_HEIGHT];
static struct StatusPixel previous[MAX_BAR * LINUX_STATUS_HEIGHT];
static unsigned state;
static unsigned status_sample;
static bool locked;
static Display screen;
bool plan_active(void) { return state == 1 || (status_sample & STATUS_PLAN); }
bool keyboard_visible(void) { return status_sample & STATUS_KEYBOARD; }
enum BluetoothIndicator bluetooth_indicator(void) { return state ? BT_CONNECTED : BT_OFF; }
uint64_t linux_retention_ms(void) { return 0; }
void linux_status_draw(int w,unsigned parts) {
  if (locked) { shell_draw_locked_bar(w); return; }
  bool wifi = state || (status_sample & STATUS_NETWORK);
  shell_draw_bar(w, state || (status_sample & STATUS_CLOCK) ? "23:59" : "06:02",
                 wifi, wifi ? 3 : -1,
                 state || (status_sample & STATUS_VOLUME) ? 68 : 0, parts);
}
static void sample_battery(void) {
  bool powered = state || (status_sample & STATUS_BATTERY);
  shell_battery_update(powered ? 79 : 14, powered ? "Charging" : "Discharging");
}

static void prepare(unsigned w, unsigned stride, bool bgr) {
  sample_battery();
  width = w;
  height = 572;
  screen = (Display){.pixels = framebuffer, .width = w, .stride = stride, .height = 600, .rgb = bgr};
  display = &screen;
  windows_size(w, height);
  window_open(state ? WIN_POWER : WIN_SETTINGS);
  canvas = desktop_pixels = framebuffer + LINUX_STATUS_HEIGHT * stride;
  tile_columns = (w + EDGE_TILE - 1) / EDGE_TILE;
  tile_slots = tile_columns * ((screen.height + EDGE_TILE - 1) / EDGE_TILE);
  free(tile_index);
  tile_index = calloc(tile_slots, sizeof *tile_index);
  assert(tile_index);
  for (size_t i = 0; i < (size_t)stride * BAR_TEST_ROWS; ++i) framebuffer[i] = 0x16c0ffee;
  for (unsigned y = 0; y < 8; ++y) {
    for (unsigned x = 0; x < w; ++x) {
      unsigned i = y * w + x;
      background[i] = (i * 137) & 0xffffff;
      desktop_pixels[y * stride + x] = (x % 3 ? 0xfe000000u | i : (i * 23417) & 0xffffff);
    }
  }
  layer = background;
  layer_count = 8 * w;
  layer_rgba = state;
  capture_status_backdrop();
  canvas_viewport(0, 0, 0, 0, 0, 0);
}

static void read_status_pixels(void) {
  for (unsigned y = 0; y < LINUX_STATUS_HEIGHT; ++y) {
    for (int x = 0; x < width; ++x) {
      struct StatusPixel *p = result + (size_t)y * width + x;
      p->raw = display->pixels[(size_t)y * display->stride + x];
      p->resolved = linux_display_pixel(x, y);
      memset(p->quadrants, 0, sizeof p->quadrants);
      uint32_t *slot = edge_slot(x, y, false);
      const struct EdgePixel *edge = linux_edge_at(x, y);
      assert(edge == (slot && *slot && linux_edge_visible(*slot - 1) ? edges + *slot - 1 : NULL));
      if (edge) {
        memcpy(p->quadrants, edge->quad, sizeof p->quadrants);
        uint32_t resolved[4];
        linux_edge_colors(edge, resolved);
        for (unsigned q = 0; q < 4; ++q)
          assert(resolved[q] == linux_resolve_pixel(x, y, edge->quad[q]));
      }
    }
    for (unsigned x = (unsigned)width; x < display->stride; ++x)
      assert(display->pixels[y * display->stride + x] == 0x16c0ffee);
  }
}

static void snapshot(void) {
  uint32_t *saved = canvas;
  begin_edges();
  draw_status_bar();
  assert(!drawing_bar && canvas == saved);
  read_status_pixels();
}

static void check_status_redraw(unsigned w, bool bgr) {
  enum { BODY_X = 44 };
  state = 1;
  prepare(w, w + PAD, bgr);
  layer_rgba = 0;
  capture_status_backdrop();
  window_open(WIN_SETTINGS);
  begin_edges();
  linux_coverage(BODY_X,0,ACCENT,UINT64_C(0xffff0000ffffffff));
  draw_status_bar();
  read_status_pixels();
  size_t bytes = (size_t)w * LINUX_STATUS_HEIGHT * sizeof *result;
  memcpy(previous,result,bytes);

  state = 0;
  prepare(w, w + PAD, bgr);
  begin_edges();
  linux_coverage(BODY_X,0,ACCENT,UINT64_C(0xffff0000ffffffff));
  draw_status_bar();
  const struct EdgePixel *edge = linux_edge_at(BODY_X,LINUX_STATUS_HEIGHT);
  assert(edge && status_edge_first == 1 && status_edge_end > status_edge_first);
  struct EdgePixel body_edge = *edge;
  uint32_t body_raw = desktop_pixels[BODY_X];
  unsigned counts[] = {status_edge_end, 0};
  dirty = false;
  for (unsigned i = 0; i < 20; ++i) {
    state ^= 1;
    sample_battery();
    desktop_status_invalidate(STATUS_ALL);
    unsigned parts = status_bar_updates();
    assert(parts == STATUS_ALL && !dirty && !status_dirty);
    struct DamageRegions areas = shell_bar_regions(w,&parts);
    refresh_status_bar(parts,&areas,status_edge_split(parts,&areas));
    edge = linux_edge_at(BODY_X,LINUX_STATUS_HEIGHT);
    assert(edge && !memcmp(edge,&body_edge,sizeof body_edge) && desktop_pixels[BODY_X] == body_raw);
    if (!counts[state]) counts[state] = edge_count;
    assert(edge_count == counts[state] && status_edge_first == 1);
    read_status_pixels();
    if (state) assert(!memcmp(previous,result,bytes));
  }
  linux_coverage(BODY_X+1,2,ACCENT,UINT64_C(0xffff0000ffffffff));
  assert(edge_count > status_edge_end);
  desktop_status_invalidate(STATUS_CLOCK);
  assert(!status_bar_updates() && dirty && !status_dirty);
}

static unsigned sample_parts(unsigned index) {
  return (index & 15u) | (index & 16u ? STATUS_KEYBOARD : 0) | (index & 32u ? STATUS_PLAN : 0);
}

static void check_status_parts(unsigned w,bool bgr) {
  enum { SNAPSHOTS = 64, BODY_X = 44 };
  size_t bytes = (size_t)w*LINUX_STATUS_HEIGHT*sizeof *result;
  char *reference = malloc(SNAPSHOTS*bytes);
  assert(reference);
  state = 0;
  for (unsigned i=0; i<SNAPSHOTS; ++i) {
    status_sample = sample_parts(i);
    prepare(w,w+PAD,bgr);
    begin_edges();
    linux_coverage(BODY_X,0,ACCENT,UINT64_C(0xffff0000ffffffff));
    draw_status_bar();
    read_status_pixels();
    memcpy(reference+i*bytes,result,bytes);
  }
  status_sample = 0;
  prepare(w,w+PAD,bgr);
  begin_edges();
  linux_coverage(BODY_X,0,ACCENT,UINT64_C(0xffff0000ffffffff));
  draw_status_bar();
  struct EdgePixel body = *linux_edge_at(BODY_X,LINUX_STATUS_HEIGHT);
  dirty = false;
  unsigned sample = 0;
  for (unsigned i=1; i<SNAPSHOTS; ++i) {
    unsigned mask = sample_parts(i);
    sample ^= i;
    status_sample = sample_parts(sample);
    sample_battery();
    desktop_status_invalidate(mask & STATUS_CLOCK);
    desktop_status_invalidate(mask & ~STATUS_CLOCK);
    unsigned parts = status_bar_updates();
    assert(parts == mask);
    struct DamageRegions areas = shell_bar_regions(w,&parts);
    assert(areas.count <= GFX_DAMAGE_MAX_REGIONS);
    unsigned dirty_pixels = 0;
    for (unsigned region=0; region<areas.count; ++region)
      dirty_pixels += areas.areas[region].w*areas.areas[region].h;
    if (parts == STATUS_CLOCK) assert(areas.count == 1 && dirty_pixels == 64*LINUX_STATUS_HEIGHT);
    refresh_status_bar(parts,&areas,status_edge_split(parts,&areas));
    assert(edge_count == status_edge_end && status_edge_first == 1);
    assert(!memcmp(linux_edge_at(BODY_X,LINUX_STATUS_HEIGHT),&body,sizeof body));
    read_status_pixels();
    assert(!memcmp(reference+sample*bytes,result,bytes));
  }
  status_sample = 0;
  free(reference);
}

static void check_language_icons(unsigned w, bool bgr) {
  struct ControlRect hit = {0};
  unsigned x = 0;
  while (x < w && shell_bar_hint((int)x,(int)w,&hit) != T_sys_language) ++x;
  assert(x < w && hit.x >= 0 && hit.w > 0 && hit.w <= 40);
  unsigned left = (unsigned)hit.x, right = left + (unsigned)hit.w;
  assert(right <= w);
  struct StatusPixel icons[UI_LANGUAGE_COUNT][LINUX_STATUS_HEIGHT][40] = {0};
  unsigned saved_voice = voice_lang;
  voice_lang = 0;
  for (lang = 0; lang < UI_LANGUAGE_COUNT; ++lang) {
    prepare(w, w + PAD, bgr);
    snapshot();
    for (unsigned y = 0; y < LINUX_STATUS_HEIGHT; ++y) {
      const struct StatusPixel *row = result + y * w;
      memcpy(icons[lang][y], row + left, (right - left) * sizeof *row);
      if (lang) {
        const struct StatusPixel *before = previous + y * w;
        assert(!memcmp(row, before, left * sizeof *row));
        assert(!memcmp(row + right, before + right, (w - right) * sizeof *row));
      }
    }
    if (!lang) memcpy(previous, result, w * LINUX_STATUS_HEIGHT * sizeof *result);
    for (unsigned i = 0; i < lang; ++i)
      assert(memcmp(icons[i], icons[lang], sizeof icons[lang]));
  }
  lang = 0;
  voice_lang = saved_voice;
}

static void check_power(unsigned w, bool capture) {
  state=status_sample=0;
  prepare(w,w+PAD,false);
  memset(desktop_pixels,0,(size_t)display->stride*8*sizeof *desktop_pixels);
  capture_status_backdrop();
  assert(shell_battery_update(-1,"") & STATUS_ALL);
  assert(shell_battery_update(100,"Discharging") & STATUS_ALL);
  unsigned parts=STATUS_BATTERY;
  struct DamageRegions area=shell_bar_regions(w,&parts);
  assert(area.count==1 && area.areas[0].w>=66);
  struct Region r=area.areas[0];
  struct ControlRect hit;
  for (unsigned x=r.x;x<r.x+r.w;++x) {
    assert(shell_bar_hint(x,w,&hit)==T_battery);
    assert(hit.x==(int)r.x && hit.w==(int)r.w);
  }
  assert(shell_bar_hint(r.x+r.w,w,&hit)==T_notifications);
  const char *modes[]={"Discharging","Full","Charging","Not charging","Discharging"};
  int values[]={100,100,79,79,9};
  char level[16],status[32];
  if (capture) {
    linux_battery_sample(0,level,sizeof level,status,sizeof status);
    assert(*level);
    fprintf(stderr,"電池 %s%% %s\n",level,status);
    modes[1]=status;
    values[1]=atoi(level);
  }
  for (int lock=0;lock<=1;++lock) {
    locked=lock;
    for (unsigned i=0;i<sizeof values/sizeof values[0];++i) {
      unsigned changes=shell_battery_update(values[i],modes[i]);
      if (i && !capture) assert(changes==STATUS_BATTERY);
      assert(!shell_battery_update(values[i],modes[i]));
      snapshot();
      bool different=false;
      for (unsigned y=0;y<LINUX_STATUS_HEIGHT;++y) {
        for (unsigned x=0;x<w;++x) {
          unsigned j=y*w+x;
          if (i && result[j].resolved!=previous[j].resolved) {
            assert(r.x<=x && x<r.x+r.w);
            different=true;
          }
          if (capture && i==1 && x>=r.x-42 && x<r.x+r.w+42)
            printf("%06x",result[j].resolved&0xffffff);
        }
        if (capture && i==1) putchar('\n');
      }
      if (i && !capture) assert(different);
      memcpy(previous,result,(size_t)w*LINUX_STATUS_HEIGHT*sizeof *result);
    }
  }
  locked=false;
}

int main(int argc, char **argv) {
  if (argc==2 && !strcmp(argv[1],"--battery")) {
    fprintf(stderr,"字型 %d\n",linux_font_load("/usr/share/fonts/agenticos"));
    check_power(960,true);
    return 0;
  }
  bool export = argc == 2 && !strcmp(argv[1], "--capture");
  assert(argc == 1 || export);
  const unsigned widths[] = {800, 960, 1280, 1920};
  for (size_t i = 0; i < sizeof widths / sizeof widths[0]; ++i) {
    unsigned w = widths[i];
    size_t bytes = (size_t)w * LINUX_STATUS_HEIGHT * sizeof *result;
    for (state = 0; state < 2; ++state) {
      for (int bgr = 0; bgr <= 1; ++bgr) {
        prepare(w, w, bgr);
        snapshot();
        assert(result[100].raw >> 24 == 255);
        uint32_t original = linux_display_pixel(100,0);
        desktop_pixels[95] ^= 0x00ffffffu;
        desktop_pixels[105] ^= 0x00ffffffu;
        assert(linux_display_pixel(100,0) == original);
        if (export) {
          assert(fwrite(result, bytes, 1, stdout) == 1);
          continue;
        }
        memcpy(previous, result, bytes);
        prepare(w, w + PAD, bgr);
        snapshot();
        assert(!memcmp(result, previous, bytes));
        check_language_icons(w, bgr);
      }
    }
    if (!export) {
      check_power(w,false);
      check_status_redraw(w,false);
      check_status_redraw(w,true);
      check_status_parts(w,false);
      check_status_parts(w,true);
    }
  }
  if (!export) {
    linux_font_set_percent(400);
    check_status_parts(320,false);
    linux_font_set_percent(100);
    puts("局部更新、六種狀態、透明色與反鋸齒輪廓，均與全幅狀態列逐像素一致。");
    puts("四種寬度、兩種色序、保留內文輪廓、列尾與四種語言圖示均通過。");
  }
  return 0;
}
