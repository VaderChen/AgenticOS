#define _POSIX_C_SOURCE 200809L
#include "desktop-design.h"
#include "desktop_policy.h"
#include "../display/host-display.h"
#include "../../kernel/messages.h"
#include "../input/clipboard.h"
#include "../audio/audio-control.h"
#include "../clock/clock-timer.h"
#include "../clock/clock-world.h"
#include "../ui/date-time-picker.h"
#include "../apps/media-view.h"
#include "../monitor/monitor-view.h"
#include "notification-view.h"
#include "../display/screenshot.h"
#include "screen-idle.h"
#include "../apps/text-editor.h"
#include "../ui/collection.h"
#include "../ui/controls.h"
#include "desktop-folder.h"
#include "../android/android-icon.h"
#include <limits.h>
#include "../files/files-view.h"
#include "../ui/font.h"
#include "../ui/icons.h"
#include "../ui/input-text.h"
#include "../agent/plan-view.h"
#include "power.h"
#include "shell-menu.h"
#include "strings.h"
#include "../ui/surface.h"
#include "../ui/theme-runtime.h"
#include "windows.h"
#include "../../kernel/input.h"
#include "../../kernel/kernel.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <limits.h>
#include <fcntl.h>
#include <dirent.h>
#include <pwd.h>
#include <errno.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>

#define DS_LEN(a) ((int)(sizeof(a)/sizeof((a)[0])))

static const struct {
  enum WinId panel;
  enum Icon icon;
  unsigned title, color;
} builtin_shortcuts[] = {
  {WIN_FILES, IC_FOLDER, T_files_title, 0x3b82f6},
  {WIN_APPS, IC_APPS, T_apps, 0x0ea5e9},
  {WIN_NONE, IC_DELETE, T_files_trash, 0x64748b},
};
enum { BUILTIN_COUNT = DS_LEN(builtin_shortcuts) };

static int selection = -1;
static bool prompt_editing;
static struct {
  int source, x, y;
  unsigned edges;
  struct ControlRect start, preview, area;
  bool moved, remove, slider;
  int slider_value;
  uint64_t clipboard_revision;
} widget_press = {.source=-1};
static uint64_t clicked_at;
static unsigned seen_folder;

void ds_aa_circle(float cx,float cy,float r,unsigned rgb,uint8_t alpha) {
  unsigned c = theme_resolve(rgb);
  int x0 = (int)floorf(cx - r - 1.0f), x1 = (int)ceilf(cx + r + 1.0f);
  int y0 = (int)floorf(cy - r - 1.0f), y1 = (int)ceilf(cy + r + 1.0f);
  for (int y = y0; y <= y1; ++y) {
    float dy = (float)y + 0.5f - cy;
    for (int x = x0; x <= x1; ++x) {
      float dx = (float)x + 0.5f - cx;
      float d = sqrtf(dx * dx + dy * dy);
      float cov = r + 0.5f - d;
      if (cov <= 0.0f) continue;
      if (cov > 1.0f) cov = 1.0f;
      linux_blend(x, y, c, (uint8_t)((float)alpha * cov + 0.5f));
    }
  }
}

/* 遮罩只快取覆蓋率。色彩由當前主題決定，重疊線段仍依序繪製。 */
struct AaMask {
  int x, y, w, h;
  uint8_t pixels[2048];
};
static bool raster_line(float x0,float y0,float x1,float y1,float width,unsigned c,uint8_t alpha,
                        struct AaMask *mask) {
  float dx = x1 - x0, dy = y1 - y0;
  float len2 = dx * dx + dy * dy;
  float outer = width * 0.5f + 0.55f;
  float inner = outer > 1.0f ? outer - 1.0f : 0.0f;
  float outer2 = outer * outer, inner2 = inner * inner;
  /* 像素中心加半格再比較。向外取整保留邊界的浮點捨入餘裕。 */
  int minx = (int)floorf((x0 < x1 ? x0 : x1) - outer);
  int endx = (int)ceilf((x0 > x1 ? x0 : x1) + outer);
  int miny = (int)floorf((y0 < y1 ? y0 : y1) - outer);
  int endy = (int)ceilf((y0 > y1 ? y0 : y1) + outer);
  if (mask && (minx < mask->x || miny < mask->y ||
               endx > mask->x+mask->w || endy > mask->y+mask->h)) return false;
  for (int y = miny; y < endy; ++y) {
    float py = (float)y + 0.5f;
    for (int x = minx; x < endx; ++x) {
      float px = (float)x + 0.5f;
      float dot = (px - x0) * dx + (py - y0) * dy;
      float t = len2 <= 0.001f || dot <= 0.0f ? 0.0f : dot >= len2 ? 1.0f : dot / len2;
      float nx = x0 + t * dx - px, ny = y0 + t * dy - py;
      float dist2 = nx * nx + ny * ny;
      if (dist2 > outer2) continue;
      float cov = dist2 < inner2 ? 1.0f : outer - __builtin_sqrtf(dist2);
      if (cov <= 0.0f) continue;
      if (cov > 1.0f) cov = 1.0f;
      uint8_t opacity = (uint8_t)((float)alpha * cov + 0.5f);
      if (mask) {
        uint8_t *pixel = mask->pixels + (y-mask->y)*mask->w + (x-mask->x);
        if (*pixel) return false;
        *pixel = opacity;
      } else linux_blend(x, y, c, opacity);
    }
  }
  return true;
}

static void ds_aa_line(float x0,float y0,float x1,float y1,float width,unsigned rgb,uint8_t alpha) {
  raster_line(x0,y0,x1,y1,width,theme_resolve(rgb),alpha,NULL);
}

static bool paint_line_mask(const struct AaMask *mask,int x,int y,unsigned rgb) {
  return linux_try_blend_single_pass_bitmap(x,y,theme_resolve(rgb),mask->pixels,mask->w,mask->h,mask->w);
}

/* 折線圖逐段快取，端點共用的像素仍在各段各混合一次。 */
struct LineCache {
  struct AaMask mask;
  float x0, y0, x1, y1, width;
  uint8_t alpha;
};
static void cached_line(struct LineCache *cache,float x0,float y0,float x1,float y1,
                        float width,unsigned rgb,uint8_t alpha) {
  struct AaMask *mask = &cache->mask;
  if (mask->w == 0 || cache->x0 != x0 || cache->y0 != y0 || cache->x1 != x1 ||
      cache->y1 != y1 || cache->width != width || cache->alpha != alpha) {
    float outer = width*0.5f + 0.55f;
    mask->x = (int)floorf((x0 < x1 ? x0 : x1)-outer);
    mask->y = (int)floorf((y0 < y1 ? y0 : y1)-outer);
    int w = (int)ceilf((x0 > x1 ? x0 : x1)+outer)-mask->x;
    int h = (int)ceilf((y0 > y1 ? y0 : y1)+outer)-mask->y;
    mask->w = 0;
    if (w > 0 && h > 0 && (size_t)w*h <= sizeof mask->pixels) {
      mask->w = w;
      mask->h = h;
      memset(mask->pixels,0,(size_t)w*h);
      if (raster_line(x0,y0,x1,y1,width,0,alpha,mask)) {
        cache->x0=x0; cache->y0=y0; cache->x1=x1; cache->y1=y1;
        cache->width=width; cache->alpha=alpha;
      } else mask->w = 0;
    }
  }
  if (!mask->w || !paint_line_mask(mask,mask->x,mask->y,rgb))
    ds_aa_line(x0,y0,x1,y1,width,rgb,alpha);
}

static void draw_resize_grip(int right,int bottom,unsigned rgb) {
  if (linux_host_fullscreen_supported()) {
    static struct AaMask grip = {.w=13,.h=13};
    static bool initialized;
    if (!initialized) {
      for (int n=0;n<3;++n)
        if (!raster_line(8-3*n,11,11,8-3*n,1.3f,0,180,&grip)) { grip.w=0; break; }
      initialized=true;
    }
    if (grip.w && paint_line_mask(&grip,right-11,bottom-11,rgb)) return;
  }
  for (int n=0;n<3;++n) ds_aa_line(right-3-3*n,bottom,right,bottom-3-3*n,1.3f,rgb,180);
}

void ds_hud_corners(int x,int y,int w,int h,int len,unsigned color) {
  if (w < 2 * len || h < 2 * len) return;
  unsigned c = theme_resolve(color);
  rect(x, y, len, 2, c); rect(x, y, 2, len, c);
  rect(x + w - len, y, len, 2, c); rect(x + w - 2, y, 2, len, c);
  rect(x, y + h - 2, len, 2, c); rect(x, y + h - len, 2, len, c);
  rect(x + w - len, y + h - 2, len, 2, c); rect(x + w - 2, y + h - len, 2, len, c);
}

enum { HUD_SLASH_HEIGHT = 64, HUD_SLASH_WIDTH = 8, HUD_SLASH_CACHE = 8 };
struct HudSlashPixel { uint8_t x, y, alpha; };
struct HudSlashMask {
  struct HudSlashPixel pixels[(HUD_SLASH_HEIGHT + 4) * HUD_SLASH_WIDTH];
  int height;
  uint8_t alpha;
  unsigned count;
};

/* 視窗移動時直接平移像素遮罩，沿用原有混色順序。 */
static const struct HudSlashMask *hud_slash_mask(int height, uint8_t alpha) {
  static struct HudSlashMask cache[HUD_SLASH_CACHE];
  struct HudSlashMask *mask = &cache[((unsigned)height * 33 + alpha) % HUD_SLASH_CACHE];
  if (mask->height == height && mask->alpha == alpha) return mask;
  mask->height = height;
  mask->alpha = alpha;
  mask->count = 0;

  const float dx = -4.0f, dy = (float)height;
  const float len2 = dx * dx + dy * dy;
  const float outer = 1.4f * 0.5f + 0.55f;
  const float outer2 = outer * outer, inner2 = (outer - 1.0f) * (outer - 1.0f);
  for (int y = -2; y < height + 2; ++y) {
    float py = (float)y + 0.5f;
    for (int x = -2; x < HUD_SLASH_WIDTH - 2; ++x) {
      float px = (float)x + 0.5f;
      float dot = (px - 4.0f) * dx + py * dy;
      float t = dot <= 0.0f ? 0.0f : dot >= len2 ? 1.0f : dot / len2;
      float nx = 4.0f + t * dx - px, ny = t * dy - py;
      float dist2 = nx * nx + ny * ny;
      if (dist2 > outer2) continue;
      float coverage = dist2 < inner2 ? 1.0f : outer - __builtin_sqrtf(dist2);
      if (coverage <= 0.0f) continue;
      if (coverage > 1.0f) coverage = 1.0f;
      mask->pixels[mask->count++] = (struct HudSlashPixel){
        (uint8_t)(x + 2), (uint8_t)(y + 2), (uint8_t)((float)alpha * coverage + 0.5f)
      };
    }
  }
  return mask;
}

void ds_hud_slashes(int x,int y,int count,int h,unsigned color,uint8_t alpha) {
  if (!linux_host_fullscreen_supported() || h < 1 || h > HUD_SLASH_HEIGHT) {
    for (int i = 0; i < count; ++i)
      ds_aa_line((float)(x + i * 6 + 4), (float)y, (float)(x + i * 6), (float)(y + h), 1.4f, color, alpha);
    return;
  }
  const struct HudSlashMask *mask = hud_slash_mask(h, alpha);
  unsigned resolved = theme_resolve(color);
  for (int i = 0; i < count; ++i) {
    int left = x + i * 6 - 2, top = y - 2;
    for (unsigned n = 0; n < mask->count; ++n) {
      const struct HudSlashPixel pixel = mask->pixels[n];
      linux_blend(left + pixel.x, top + pixel.y, resolved, pixel.alpha);
    }
  }
}


static void sync_folder_selection(void) {
  unsigned rev = desktop_folder_revision();
  if (rev == seen_folder) return;
  seen_folder = rev;
  if (selection >= BUILTIN_COUNT) {
    selection = -1;
    clicked_at = 0;
  }
}

static void shortcut_info(int index,bool more,int total,const char **caption,
                          enum Icon *icon,unsigned *color) {
  const struct DesktopItem *item = desktop_folder_item(index - BUILTIN_COUNT);
  *caption = tr(T_desktop_open_folder);
  *icon = IC_FOLDER;
  *color = 0x3b82f6;
  if (index < BUILTIN_COUNT) {
    *caption = tr(builtin_shortcuts[index].title);
    *icon = builtin_shortcuts[index].icon;
    *color = builtin_shortcuts[index].color;
  } else if (item && !(more && index == total - 1)) {
    *caption = item->label;
    *icon = item->kind == 'd' ? IC_FOLDER : item->kind == 'l' ? IC_LINK : IC_FILE;
    *color = item->kind == 'd' ? 0x3b82f6 : 0x64748b;
  }
}

/* 佈局只安排元件。色彩與材質跟隨繪圖主題，資料與行為由小工具提供。 */
struct Scene {
  struct ControlRect widgets[THEME_WIDGET_COUNT];
  struct ControlRect shortcuts, prompt, send, workspace, notice;
  int rows, columns, count;
  int icon_size, caption_pad, caption_height, column_width, row_pitch;
  bool list, more;
};

enum { WIDGET_CELL=64, WIDGET_INSET=4, EDGE_LEFT=1, EDGE_RIGHT=2, EDGE_TOP=4, EDGE_BOTTOM=8 };
static const struct WidgetSpec {
  unsigned title;
  enum Icon icon;
  int cols, rows;
} widget_specs[] = {
  [THEME_WIDGET_AGENT]={T_workbench_agent_title,IC_ASSISTANT,6,3},
  [THEME_WIDGET_PLANS]={T_plans,IC_PLAN,5,2},
  [THEME_WIDGET_RECENT]={T_workbench_recent_title,IC_FOLDER,4,1},
  [THEME_WIDGET_CLIPBOARD]={T_clipboard_history,IC_PASTE,4,3},
  [THEME_WIDGET_CLOCK]={T_workbench_clock_title,IC_TIME,4,2},
  [THEME_WIDGET_NETWORK]={T_net_title,IC_WIFI,4,2},
  [THEME_WIDGET_DEVICE]={T_workbench_device_title,IC_BATTERY,4,2},
  [THEME_WIDGET_MUTE]={T_widget_mute,IC_VOLUME,1,1},
  [THEME_WIDGET_FOCUS]={T_focus_manual,IC_NIGHT_LIGHT,2,1},
  [THEME_WIDGET_VOLUME]={T_volume,IC_VOLUME,4,1},
  [THEME_WIDGET_WEATHER]={T_widget_weather,IC_WEATHER,3,2},
  [THEME_WIDGET_RESOURCES]={T_widget_resources,IC_MONITOR,2,3},
  [THEME_WIDGET_MEDIA]={T_widget_media,IC_FILM,4,1},
  [THEME_WIDGET_TEAM]={T_widget_team,IC_ACCOUNT,4,2},
  [THEME_WIDGET_POMODORO]={T_widget_pomodoro,IC_COUNTDOWN,3,2},
  [THEME_WIDGET_NOTES]={T_widget_notes,IC_PIN,3,2},
  [THEME_WIDGET_BRIGHTNESS]={T_brightness,IC_DISPLAY,2,1},
  [THEME_WIDGET_CAPTURE]={T_screenshot_title,IC_DISPLAY,2,1},
  [THEME_WIDGET_EXCHANGE]={T_widget_exchange,IC_CALCULATOR,3,2},
  [THEME_WIDGET_WORLD]={T_world_clock,IC_GLOBE,4,2},
  [THEME_WIDGET_TODO]={T_widget_todo,IC_CHECK,5,3},
  [THEME_WIDGET_CALENDAR]={T_widget_calendar,IC_CALENDAR,6,3},
};
_Static_assert(DS_LEN(widget_specs)==THEME_WIDGET_COUNT,"小工具尺寸規格");
static int widget_min_width(int widget) { return widget==THEME_WIDGET_MUTE ? WIDGET_CELL : 2*WIDGET_CELL; }

enum WidgetPosition { WIDGET_UNPLACED, WIDGET_FRACTION, WIDGET_GRID_LEFT, WIDGET_GRID_RIGHT };
static struct { struct ControlRect rect; enum WidgetPosition kind; } positions[THEME_WIDGET_COUNT];
static bool positions_loaded;
static const char *const widget_ids[] = {
#define AOS_WIDGET(symbol,id,title) id,
#include "../theme-widgets.def"
#undef AOS_WIDGET
};

static bool position_path(char *path,size_t size,const char *suffix) {
  const char *home=getenv("HOME");
  return home && *home && snprintf(path,size,"%s/.agenticos-widget-positions%s",home,suffix)<(int)size;
}

static void load_positions(void) {
  if (positions_loaded) return;
  positions_loaded=true;
  char line[160];
  char path[PATH_MAX], format[16], key[64];
  FILE *file=position_path(path,sizeof path,"") ? fopen(path,"r") : NULL;
  if (!file) return;
  while (fgets(line,sizeof line,file)) {
    struct ControlRect box={0};
    enum WidgetPosition kind=WIDGET_FRACTION;
    if (sscanf(line,"%15s %63s %d %d %d %d",format,key,&box.x,&box.y,&box.w,&box.h)==6) {
      if (!strcmp(format,"grid-right")) kind=WIDGET_GRID_RIGHT;
      else if (!strcmp(format,"grid")) kind=WIDGET_GRID_LEFT;
      else continue;
    } else if (sscanf(line,"%63s %d %d",key,&box.x,&box.y)!=3) continue;
    if (box.x<0 || box.y<0 || box.x>65536 || box.y>65536 ||
        (kind==WIDGET_FRACTION && (box.x>10000 || box.y>10000)) ||
        (kind!=WIDGET_FRACTION && (box.w<WIDGET_CELL || box.h<WIDGET_CELL || box.w>65536 || box.h>65536))) continue;
    for (int i=0;i<THEME_WIDGET_COUNT;++i) if (!strcmp(key,widget_ids[i])) {
      positions[i].rect=box; positions[i].kind=kind;
      break;
    }
  }
  fclose(file);
}

static void remember_position(const struct Scene *scene,int id,struct ControlRect slot) {
  slot.x=scene->workspace.x+scene->workspace.w-slot.x-slot.w;
  slot.y-=scene->workspace.y;
  positions[id].rect=slot;
  positions[id].kind=WIDGET_GRID_RIGHT;
}

static bool save_positions(void) {
  char path[PATH_MAX], tmp[PATH_MAX];
  if (!position_path(path,sizeof path,"") || !position_path(tmp,sizeof tmp,".XXXXXX")) return false;
  int fd=mkstemp(tmp);
  if (fd<0) return false;
  FILE *file=fdopen(fd,"w");
  if (!file) { close(fd); unlink(tmp); return false; }
  for (int i=0;i<THEME_WIDGET_COUNT;++i) {
    enum WidgetPosition kind=positions[i].kind;
    if (kind==WIDGET_UNPLACED) continue;
    struct ControlRect r=positions[i].rect;
    if (kind==WIDGET_FRACTION) fprintf(file,"%s %d %d\n",widget_ids[i],r.x,r.y);
    else fprintf(file,"%s %s %d %d %d %d\n",kind==WIDGET_GRID_RIGHT ? "grid-right" : "grid",widget_ids[i],r.x,r.y,r.w,r.h);
  }
  bool ok=!ferror(file) && fflush(file)==0 && fsync(fd)==0;
  if (fclose(file) || !ok || rename(tmp,path)) { unlink(tmp); return false; }
  return true;
}

/* 保存所有可見格位，避免下次重排時其他卡片移入剛騰出的空間。 */
static bool commit_widget_layout(const struct Scene *scene) {
  unsigned char previous[sizeof positions];
  memcpy(previous,positions,sizeof positions);
  for (int i=0;i<THEME_WIDGET_COUNT;++i)
    if (scene->widgets[i].w) remember_position(scene,i,scene->widgets[i]);
  if (save_positions()) return true;
  memcpy(positions,previous,sizeof positions);
  return false;
}

static bool widget_fits(const struct Scene *s,struct ControlRect r,int source) {
  for (int i=0;i<THEME_WIDGET_COUNT;++i) {
    struct ControlRect b=s->widgets[i];
    if (i!=source && b.w && r.x<b.x+b.w && b.x<r.x+r.w && r.y<b.y+b.h && b.y<r.y+r.h) return false;
  }
  return r.w>0;
}

static struct ControlRect available_slot(const struct Scene *s,struct ControlRect wanted,int id) {
  const struct ControlRect area=s->workspace;
  const struct ControlRect target=desktop_widget_snap(area,wanted,0,0,0,widget_min_width(id));
  if (!target.w || widget_fits(s,target,-1)) return target;
  const int right=area.x+area.w-target.w, bottom=area.y+area.h-target.h;
  const int max_distance=right-area.x+bottom-area.y;
  /* 從最近的格位向外找，同距離時依序由上到下、由左到右。 */
  for (int distance=WIDGET_CELL;distance<=max_distance;distance+=WIDGET_CELL) {
    int top=target.y-distance, last=target.y+distance;
    if (top<area.y) top=area.y;
    if (last>bottom) last=bottom;
    for (int y=top;y<=last;y+=WIDGET_CELL) {
      int offset=distance-abs(y-target.y);
      struct ControlRect r={target.x-offset,y,target.w,target.h};
      if (r.x>=area.x && widget_fits(s,r,-1)) return r;
      r.x=target.x+offset;
      if (offset && r.x<=right && widget_fits(s,r,-1)) return r;
    }
  }
  return (struct ControlRect){0};
}

static struct ControlRect grid_cell(struct ControlRect area,int cols,int pitch,int i) {
  int left = (i%cols)*area.w/cols, right = (i%cols+1)*area.w/cols;
  return (struct ControlRect){area.x+left,area.y+(i/cols)*pitch,right-left-8,pitch-8};
}

/* 格位負責吸附與儲存，卡片外緣保留相鄰格位的操作間距。 */
static struct ControlRect widget_face(struct ControlRect slot) {
  if (slot.w && slot.h) {
    slot.x+=WIDGET_INSET; slot.y+=WIDGET_INSET; slot.w-=2*WIDGET_INSET; slot.h-=2*WIDGET_INSET;
  }
  return slot;
}

static struct ControlRect widget_workspace(struct ControlRect body,int right) {
  // 讓不足一格的餘量留在網格左側，使最右格始終靠齊工作區邊緣。
  body.w=(right-body.x)/WIDGET_CELL*WIDGET_CELL;
  if (body.w<0) body.w=0;
  body.x=right-body.w;
  return body;
}

static void widget_prompt_boxes(struct Scene *scene,struct ControlRect agent) {
  if (!agent.w) return;
  scene->send=(struct ControlRect){agent.x+agent.w-37,agent.y+agent.h-34,29,27};
  scene->prompt=(struct ControlRect){agent.x+8,scene->send.y,agent.w-49,27};
}
static struct Scene desktop_scene(int width,int height) {
  struct DockWorkspace a = shell_dock_workspace(width,height);
  struct Scene scene = {0};
  struct ControlRect body = {a.x+14,a.y+12,a.w-28,a.h-24};
  enum ThemeDesktopLayout layout = theme_assets_spec(theme_assets()).layout;
  int font = linux_font_pixels(15);
  int enabled = 0;
  for (int i=0; i<THEME_WIDGET_COUNT; ++i) enabled += theme_widget(i);
  _Static_assert(THEME_DESKTOP_CLASSIC == 1 && THEME_DESKTOP_WORKBENCH == 2 &&
                 THEME_DESKTOP_STUDIO == 3 && THEME_DESKTOP_NEXUS == 4, "桌面配置識別碼");
  struct DesktopWidgetGrid grid = desktop_widget_grid(layout,body,enabled,font);
  scene.list = grid.list;
  scene.icon_size = shell_icon_size();
  scene.caption_pad = (scene.icon_size+7)/8;
  scene.caption_height = font+2*scene.caption_pad;
  int label_room = 4*font+2*scene.caption_pad;
  if (scene.list) {
    int content_height = scene.icon_size > scene.caption_height ? scene.icon_size : scene.caption_height;
    scene.row_pitch = content_height+14;
    scene.column_width = scene.icon_size+label_room+44;
  } else {
    int tile_width = 2*scene.icon_size+12;
    scene.row_pitch = scene.icon_size+scene.caption_height+12;
    scene.column_width = (tile_width > label_room ? tile_width : label_room)+8;
  }
  load_positions();
  int old_grid_width=body.w/WIDGET_CELL*WIDGET_CELL;
  scene.workspace=widget_workspace(body,a.x+a.w-WIDGET_INSET);
  body = grid.shortcuts;
  if (scene.workspace.w>=2*WIDGET_CELL && scene.workspace.h>=WIDGET_CELL) {
    int columns=grid.columns ? grid.columns : 1;
    struct ControlRect zone=grid.columns ? grid.cards : scene.workspace;
    int next=0;
    for (int pass=0;pass<2;++pass) for (unsigned slot=0;slot<THEME_WIDGET_COUNT;++slot) {
      enum ThemeWidget widget=theme_widget_at(slot);
      enum WidgetPosition kind=positions[widget].kind;
      if (!theme_widget(widget) || (kind!=WIDGET_UNPLACED)!=(pass==0)) continue;
      struct ControlRect r=grid_cell(zone,columns,grid.pitch,next++);
      r.w=widget_specs[widget].cols*WIDGET_CELL;
      r.h=widget_specs[widget].rows*WIDGET_CELL;
      if (zone.x>scene.workspace.x) r.x=zone.x+zone.w-r.w;
      if (kind!=WIDGET_UNPLACED) {
        struct ControlRect saved=positions[widget].rect;
        if (kind==WIDGET_FRACTION) {
          r.x=scene.workspace.x+(int)((long long)saved.x*(scene.workspace.w-r.w)/10000);
          r.y=scene.workspace.y+(int)((long long)saved.y*(scene.workspace.h-r.h)/10000);
        } else {
          int from_right=kind==WIDGET_GRID_RIGHT ? saved.x : old_grid_width-saved.x-saved.w;
          r=saved;
          r.x=scene.workspace.x+scene.workspace.w-r.w-from_right;
          r.y+=scene.workspace.y;
        }
      }
      scene.widgets[widget]=available_slot(&scene,r,widget);
      if (!scene.widgets[widget].w) {
        if (r.w>scene.workspace.w) r.w=scene.workspace.w/WIDGET_CELL*WIDGET_CELL;
        if (r.h>scene.workspace.h) r.h=scene.workspace.h/WIDGET_CELL*WIDGET_CELL;
        for (int h=r.h;h>=WIDGET_CELL && !scene.widgets[widget].w;h-=WIDGET_CELL)
          for (int w=r.w;w>=widget_min_width(widget);w-=WIDGET_CELL) {
            if (h==r.h && w==r.w) continue;
            scene.widgets[widget]=available_slot(&scene,(struct ControlRect){r.x,r.y,w,h},widget);
            if (scene.widgets[widget].w) break;
          }
      }
    }
    int id=widget_press.source;
    if (id>=0 && widget_press.moved && !widget_press.remove &&
        !memcmp(&scene.workspace,&widget_press.area,sizeof scene.workspace) &&
        scene.widgets[id].w && widget_fits(&scene,widget_press.preview,id))
      scene.widgets[id]=widget_press.preview;
  }
  /* 經典桌面的捷徑沿左側往下排列；檔案增加時擴展欄位。 */
  int items = BUILTIN_COUNT+desktop_folder_count();
  if (layout == THEME_DESKTOP_CLASSIC && body.h >= scene.row_pitch) {
    int lanes = (items-1)/(body.h/scene.row_pitch)+1;
    if (lanes <= body.w/scene.column_width) body.w = lanes*scene.column_width;
  }
  scene.shortcuts = body;
  scene.columns = body.w/scene.column_width;
  if (scene.columns < 1) scene.columns = 1;
  scene.rows = body.h/scene.row_pitch;
  scene.count = scene.rows*scene.columns;
  scene.more = scene.count > BUILTIN_COUNT && scene.count < items;
  if (scene.count > items) scene.count = items;
  widget_prompt_boxes(&scene,widget_face(scene.widgets[THEME_WIDGET_AGENT]));
  return scene;
}
static struct ControlRect shortcut_box(const struct Scene *s,int index) {
  return grid_cell(s->shortcuts,s->columns,s->row_pitch,index);
}

static struct ControlRect widget_remove_box(struct ControlRect box) {
  return (struct ControlRect){box.x+box.w-26,box.y+2,24,24};
}
#include "desktop-widgets.inc"
#include "widget-gallery.inc"

void desktop_design_receive_message(uint32_t topic,uint64_t changed) {
  if (topic == DESKTOP_MODE_CHANGED || topic == DESKTOP_WINDOW_CHANGED) {
    if (desktop_mode() != HOME_DESKTOP || window_focus() != WIN_NONE) {
      desktop_design_cancel_press();
      desktop_design_blur();
    }
    return;
  }
  if (desktop_mode() != HOME_DESKTOP) return;
  if (topic == DESKTOP_CONTENT_CHANGED) {
    if ((changed & DESKTOP_CLIPBOARD_SUMMARY) && theme_widget(THEME_WIDGET_CLIPBOARD))
      desktop_invalidate();
    return;
  }
  if (topic == DESKTOP_WIDGET_CHANGED ||
      ((changed & STATUS_PLAN) && theme_widget(THEME_WIDGET_PLANS)) ||
      ((changed & STATUS_CLOCK) && theme_widget(THEME_WIDGET_CLOCK)) ||
      ((changed & STATUS_NETWORK) && theme_widget(THEME_WIDGET_NETWORK)) ||
      ((changed & (STATUS_VOLUME | STATUS_BATTERY)) && theme_widget(THEME_WIDGET_DEVICE)))
    desktop_invalidate();
}

// 指標沿用最近一次繪製的版面，避免每一筆滑鼠移動都重新排版。
static struct Scene pointer_scene;
void desktop_design_draw(int width,int height) {
  sync_folder_selection();
  struct Scene s = desktop_scene(width,height);
  pointer_scene=s;
  enum ThemePreset style = theme_drawing();
  struct ThemeDrawing spec = theme_drawing_spec(style);
  for (int i=0; i<s.count; ++i) {
    struct ControlRect box = shortcut_box(&s,i);
    const char *caption; enum Icon icon; unsigned color;
    shortcut_info(i,s.more,s.count,&caption,&icon,&color);
    if (selection == i) control_focus_outline(box);
    char path[PATH_MAX];
    bool file=icon==IC_FILE && desktop_folder_path(i-BUILTIN_COUNT,path,sizeof path);
    int ix=s.list ? box.x+6 : box.x+(box.w-s.icon_size)/2;
    int iy=s.list ? box.y+(box.h-s.icon_size)/2 : box.y+1;
    if (s.list) control_card(box.x,box.y,box.w,box.h);
    char app_label[sizeof ((struct DesktopItem *)0)->label];
    bool app_icon=file && android_icon_draw(path,ix,iy,s.icon_size);
    if (app_icon || (file && android_shortcut(path,NULL))) {
      // 保留檔案管理員中的完整檔名。桌面捷徑只顯示套件名稱。
      snprintf(app_label,sizeof app_label,"%s",caption);
      char *dot=strrchr(app_label,'.');
      if (dot && dot!=app_label) *dot=0;
      caption=app_label;
    }
    if (!app_icon) theme_symbol_icon(ix,iy,s.icon_size,icon,color);
    if (s.list) {
      int inset = s.icon_size+13;
      row_label(box.x+inset,box.y,box.w-inset-6,box.h,caption,INK,1,false);
    } else {
      int cap_w = text_width(caption)+2*s.caption_pad;
      if (cap_w < s.icon_size) cap_w = s.icon_size;
      if (cap_w > s.column_width-8) cap_w = s.column_width-8;
      if (cap_w > box.w) cap_w = box.w;
      int x = box.x+(box.w-cap_w)/2, y = box.y+s.icon_size+4;
      rounded(x,y,cap_w,s.caption_height,spec.radius,selection == i ? TINT : STATUS_SURFACE);
      if (caption==app_label && text_width(caption)>cap_w-2*s.caption_pad)
        row_label_pixels(x+s.caption_pad,y,cap_w-2*s.caption_pad,s.caption_height,caption,STATUS_TEXT,13,true);
      else row_label(x+s.caption_pad,y,cap_w-2*s.caption_pad,s.caption_height,caption,STATUS_TEXT,1,true);
    }
  }
  struct DesktopIndicators status = linux_desktop_indicators();
  int dragged=widget_press.moved && !widget_press.remove ? widget_press.source : -1;
  for (int layer=0;layer<=THEME_WIDGET_COUNT;++layer) {
    int i=layer==THEME_WIDGET_COUNT ? dragged : layer;
    if (i<0 || (layer<THEME_WIDGET_COUNT && i==dragged)) continue;
    struct ControlRect box = widget_face(s.widgets[i]);
    if (!box.w) continue;
    if (i==dragged) control_focus_outline(box);
    draw_widget_card((enum ThemeWidget)i,box,&s,status);
  }
  if (!s.prompt.w) prompt_editing = false;
  if (s.count && (desktop_folder_waiting() || desktop_folder_failed())) {
    const char *caption = tr(desktop_folder_waiting() ? T_monitor_loading : T_files_io);
    int w = text_width(caption)+20, y = s.shortcuts.y+s.shortcuts.h-32;
    pointer_scene.notice=(struct ControlRect){s.shortcuts.x,y,w,30};
    control_card(s.shortcuts.x,y,w,30);
    row_label(s.shortcuts.x+4,y,w-8,30,caption,INK,1,true);
  }
}
void desktop_design_regions(void (*include)(int,int,int,int)) {
  const struct Scene *s=&pointer_scene;
  /* 完整的捷徑列可合為一塊，末列只保留有項目的範圍。 */
  for (int first=0;first<s->count;) {
    int end=s->count/s->columns*s->columns;
    if (first==end) end=s->count;
    struct ControlRect a=shortcut_box(s,first), b=shortcut_box(s,end-1);
    include(a.x,a.y,b.x+b.w-a.x,b.y+b.h-a.y);
    first=end;
  }
  for (int i=0;i<THEME_WIDGET_COUNT;++i) {
    struct ControlRect box=widget_face(s->widgets[i]);
    if (box.w) include(box.x,box.y,box.w,box.h);
  }
  struct ControlRect n=s->notice;
  if (n.w) include(n.x,n.y,n.w,n.h);
}

static void open_shortcut(const struct Scene *s,int index) {
  clicked_at = 0;
  if (index >= BUILTIN_COUNT) {
    if (s->more && index == s->count-1) desktop_folder_open();
    else desktop_folder_open_item(index-BUILTIN_COUNT);
  } else if (builtin_shortcuts[index].panel == WIN_NONE) files_open_trash();
  else linux_open_panel(builtin_shortcuts[index].panel);
}
static void focus_prompt(void) {
  selection = -1;
  prompt_editing = true;
  input_caret_reset();
  desktop_invalidate();
}
static int widget_at(const struct Scene *scene,int x,int y) {
  for (int n=THEME_WIDGET_COUNT-1;n>=0;--n) {
    int i=n;
    if (scene->widgets[i].w && control_contains(widget_face(scene->widgets[i]),x,y)) return i;
  }
  return -1;
}
static unsigned widget_edges(struct ControlRect r,int x,int y) {
  int left=x-r.x, right=r.x+r.w-1-x, top=y-r.y, bottom=r.y+r.h-1-y;
  bool corner=(left<12 || right<12) && (top<12 || bottom<12);
  int grip=corner ? 12 : 4;
  return (left<grip ? EDGE_LEFT : right<grip ? EDGE_RIGHT : 0) |
         (top<grip ? EDGE_TOP : bottom<grip ? EDGE_BOTTOM : 0);
}
static enum CursorShape widget_resize_cursor(unsigned edges) {
  return cursor_for_edges(edges&EDGE_LEFT,edges&EDGE_RIGHT,edges&EDGE_TOP,edges&EDGE_BOTTOM);
}
enum CursorShape desktop_design_drag_cursor(void) {
  if (widget_press.source<0 || desktop_mode()!=HOME_DESKTOP) return POINTER_ARROW;
  if (widget_press.remove) return POINTER_HAND;
  if (widget_press.slider) return POINTER_HORIZONTAL;
  return widget_resize_cursor(widget_press.edges);
}
enum CursorShape desktop_design_cursor(int x,int y) {
  if (desktop_mode()!=HOME_DESKTOP) return POINTER_ARROW;
  int id=widget_at(&pointer_scene,x,y);
  if (id<0) return POINTER_ARROW;
  struct ControlRect face=widget_face(pointer_scene.widgets[id]);
  unsigned edges=widget_edges(face,x,y);
  if (edges) return widget_resize_cursor(edges);
  if (id==THEME_WIDGET_AGENT && control_contains(pointer_scene.prompt,x,y)) return POINTER_TEXT;
  struct ControlRect close=widget_remove_box(face);
  if (control_contains(close,x,y)) return POINTER_HAND;
  if (widget_slider_active(id,face,x,y)) return POINTER_HORIZONTAL;
  if (face.w>=100 && x>=close.x-16 && x<close.x && y>=close.y && y<close.y+close.h)
    return POINTER_MOVE;
  return POINTER_ARROW;
}
bool desktop_design_focus_prompt(int x,int y,int width,int height) {
  if (desktop_mode() != HOME_DESKTOP || window_focus() != WIN_NONE) return false;
  struct Scene s = desktop_scene(width,height);
  if (widget_at(&s,x,y)!=THEME_WIDGET_AGENT || widget_edges(widget_face(s.widgets[THEME_WIDGET_AGENT]),x,y) || !control_contains(s.prompt,x,y)) return false;
  focus_prompt();
  return true;
}
bool desktop_design_editing(void) {
  return prompt_editing && desktop_mode() == HOME_DESKTOP && window_focus() == WIN_NONE &&
         desktop_scene(windows_width(),windows_height()).prompt.w;
}
void desktop_design_blur(void) { prompt_editing = false; }

void desktop_design_tap(int x,int y,int width,int height,bool mouse) {
  sync_folder_selection();
  struct Scene s = desktop_scene(width,height);
  int widget=widget_at(&s,x,y);
  unsigned edges=widget>=0 ? widget_edges(widget_face(s.widgets[widget]),x,y) : 0;
  if (!edges && widget==THEME_WIDGET_AGENT && control_contains(s.prompt,x,y)) { focus_prompt(); return; }
  if (!edges && widget==THEME_WIDGET_AGENT && control_contains(s.send,x,y)) { desktop_workbench_send(); return; }
  if (prompt_editing) desktop_commit_input();
  desktop_design_blur();
  if (widget>=0) {
    selection=-1; clicked_at=0;
    widget_press.source=widget;
    // 倒數可能在手指放開前結束，僅允許複製按下時已顯示的項目。
    widget_press.clipboard_revision=widget==THEME_WIDGET_CLIPBOARD &&
        clipboard_history_pause_state().mode==CLIP_RUNNING ? widget_data.clipboard_preview : 0;
    widget_press.x=x; widget_press.y=y;
    widget_press.area=s.workspace;
    widget_press.start=widget_press.preview=s.widgets[widget];
    widget_press.edges=edges;
    widget_press.remove=!edges && control_contains(widget_remove_box(widget_face(s.widgets[widget])),x,y);
    struct ControlRect face=widget_face(s.widgets[widget]);
    widget_press.slider=!edges && widget_slider_active(widget,face,x,y);
    if (widget_press.slider) widget_press.slider_value=widget_slider_value(face,x);
    widget_press.moved=false;
    desktop_invalidate();
    return;
  }
  for (int i=0; i<s.count; ++i) {
    if (!control_contains(shortcut_box(&s,i),x,y)) continue;
    uint64_t now = hal.millis();
    bool open = !mouse || (selection == i && clicked_at && now-clicked_at <= 450);
    selection = i;
    clicked_at = now;
    if (open) open_shortcut(&s,i);
    desktop_invalidate();
    return;
  }
  selection = -1;
  clicked_at = 0;
  desktop_invalidate();
}

void desktop_design_cancel_press(void) {
  if (widget_press.source < 0) return;
  widget_press.source = -1;
  widget_press.moved = false;
  desktop_invalidate();
}
bool desktop_design_pointer(int x,int y,bool pressed,int width,int height) {
  int source = widget_press.source;
  if (source < 0) return false;
  struct Scene s = desktop_scene(width,height);
  if (!s.widgets[source].w || memcmp(&widget_press.area,&s.workspace,sizeof s.workspace) || desktop_mode() != HOME_DESKTOP ||
      screen_guard_active() || power_waiting() || window_fullscreen_id() != WIN_NONE) {
    desktop_design_cancel_press();
    return true;
  }
  if (widget_press.slider) {
    widget_press.slider_value=widget_slider_value(widget_face(s.widgets[source]),x);
    if (!pressed) {
      widget_slider_set(source,widget_press.slider_value);
      desktop_design_cancel_press();
    } else desktop_invalidate();
    return true;
  }
  bool moved = abs(x-widget_press.x)+abs(y-widget_press.y) >= 7;
  if (moved || widget_press.moved) {
    widget_press.moved=true;
    if (!widget_press.remove) {
      struct ControlRect next=desktop_widget_snap(s.workspace,widget_press.start,
        x-widget_press.x,y-widget_press.y,widget_press.edges,widget_min_width(source));
      if (widget_fits(&s,next,source)) widget_press.preview=next;
      desktop_invalidate();
    }
  }
  if (pressed) return true;
  if (widget_press.moved && !widget_press.remove) {
    s=desktop_scene(width,height);
    commit_widget_layout(&s);
  } else if (!widget_press.moved && window_at(x,y)==WIN_NONE && widget_at(&s,x,y)==source) {
    if (widget_press.remove) {
      if (control_contains(widget_remove_box(widget_face(s.widgets[source])),x,y)) theme_hide_widget(source);
    } else if (!widget_press.edges)
      widget_action(source,widget_face(s.widgets[source]),x,y);
  }
  desktop_design_cancel_press();
  return true;
}

bool desktop_design_key(unsigned key,bool down,bool reverse,int width,int height) {
  if (window_focus() != WIN_NONE || desktop_mode() != HOME_DESKTOP) return false;
  sync_folder_selection();
  struct Scene s = desktop_scene(width,height);
  if (prompt_editing && s.prompt.w) {
    if (key != KEY_ESCAPE && key != KEY_TAB) return false;
    if (down) {
      if (key == KEY_ESCAPE) desktop_discard_input();
      else desktop_commit_input();
      desktop_design_blur();
      selection = 0;
    }
    if (key == KEY_ESCAPE) return true;
  }
  int count = s.count + (s.prompt.w ? 1 : 0);
  if (!count) return false;
  switch (key) {
  case KEY_TAB: case KEY_DOWN: case KEY_UP:
    if (down) {
      bool back = key == KEY_UP || (key == KEY_TAB && reverse);
      selection = selection < 0 ? (back ? count - 1 : 0) : (selection + count + (back ? -1 : 1)) % count;
      clicked_at = 0;
      desktop_invalidate();
    }
    return true;
  case KEY_ENTER: case KEY_KP_ENTER:
    if (selection < 0) return false;
    if (down) {
      if (selection < s.count) open_shortcut(&s, selection);
      else if (s.prompt.w) focus_prompt();
    }
    return true;
  default:
    return false;
  }
}
