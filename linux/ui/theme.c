#define _GNU_SOURCE
#include "../../kernel/messages.h"
#include "theme-runtime.h"
#include "collection.h"
#include "controls.h"
#include "font.h"
#include "../display/host-display.h"
#include "../graphics/client.h"
#include "../graphics/pixels.h"
#include "../monitor/monitor-view.h"
#include "strings.h"
#include "surface.h"
#include "../wallpaper/wallpaper.h"
#include "../webview/client.h"
#include "../../kernel/input.h"
#include "../../kernel/kernel.h"
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

static const struct {
  const char *id;
  unsigned title;
  struct ThemeDrawing drawing;
  struct ThemeAssets assets;
} presets[] = {
#define AOS_THEME(name,id,title,cr,wr,dr,opacity,ground,horizon,light,icon,layout,accent,dark) \
  [THEME_##name]={#id,T_##title,{cr,wr,dr,opacity,accent},{0x##ground,0x##horizon,0x##light,icon,layout}},
#include "../theme-presets.def"
#undef AOS_THEME
};
static const uint32_t palettes[THEME_PRESET_COUNT][THEME_COLOR_COUNT] = {
  [THEME_CLASSIC] = {
#define AOS_COLOR(name,property,classic,workbench,studio,midnight) [THEME_COLOR_##name]=0x##classic,
#define AOS_METRIC(...)
#include "../theme.def"
#undef AOS_COLOR
  },
  [THEME_WORKBENCH] = {
#define AOS_COLOR(name,property,classic,workbench,studio,midnight) [THEME_COLOR_##name]=0x##workbench,
#include "../theme.def"
#undef AOS_COLOR
  },
  [THEME_STUDIO] = {
#define AOS_COLOR(name,property,classic,workbench,studio,midnight) [THEME_COLOR_##name]=0x##studio,
#include "../theme.def"
#undef AOS_COLOR
  },
  [THEME_MIDNIGHT] = {
#define AOS_COLOR(name,property,classic,workbench,studio,midnight) [THEME_COLOR_##name]=0x##midnight,
#include "../theme.def"
#undef AOS_COLOR
  },
};
#undef AOS_METRIC

enum ThemeCommand { THEME_READ, THEME_APPLY, THEME_DRAWING, THEME_ASSETS, THEME_EFFECT, THEME_WIDGET_SET, THEME_WIDGET_ORDER };
static const struct { const char *id; unsigned title; enum ThemeEffect bit; } effects[] = {
  {"translucency",T_theme_translucency,THEME_TRANSLUCENCY},
  {"shadow",T_theme_shadow,THEME_SHADOW},
  {"glass",T_theme_glass,THEME_GLASS},
};
static const struct { const char *id; unsigned title; } widgets[] = {
#define AOS_WIDGET(name,id,title) [THEME_WIDGET_##name]={id,T_##title},
#include "../theme-widgets.def"
#undef AOS_WIDGET
};
static const enum ThemeWidget default_order[] = {
  THEME_WIDGET_CLOCK, THEME_WIDGET_NETWORK, THEME_WIDGET_DEVICE, THEME_WIDGET_AGENT,
  THEME_WIDGET_PLANS, THEME_WIDGET_RECENT, THEME_WIDGET_CLIPBOARD,
  THEME_WIDGET_MUTE, THEME_WIDGET_FOCUS, THEME_WIDGET_VOLUME, THEME_WIDGET_WEATHER,
  THEME_WIDGET_RESOURCES, THEME_WIDGET_MEDIA, THEME_WIDGET_TEAM, THEME_WIDGET_POMODORO,
  THEME_WIDGET_NOTES, THEME_WIDGET_BRIGHTNESS, THEME_WIDGET_CAPTURE, THEME_WIDGET_EXCHANGE,
  THEME_WIDGET_WORLD, THEME_WIDGET_TODO, THEME_WIDGET_CALENDAR
};
_Static_assert(sizeof default_order/sizeof *default_order == THEME_WIDGET_COUNT, "小工具預設排列數量錯誤");
static struct {
  enum ThemePreset drawing,assets,requested_drawing,requested_assets;
  bool drawing_pending,assets_pending;
  enum ThemeCommand pending;
  pid_t worker;
  int fd;
  uint64_t deadline;
  bool reload, error, effects_pending, widgets_pending;
  unsigned effects, requested_effects;
  unsigned widgets, requested_widgets;
  enum ThemeWidget order[THEME_WIDGET_COUNT];
  bool has_order,order_pending;
  char requested_order[256];
  size_t used;
  char reply[384];
} theme = {.drawing=THEME_CLASSIC,.assets=THEME_CLASSIC,.fd=-1,.reload=true,
           .effects=7,.widgets=THEME_WIDGETS_DEFAULT,.requested_widgets=THEME_WIDGETS_DEFAULT};

enum ThemePreset theme_drawing(void) { return theme.drawing; }
enum ThemePreset theme_assets(void) { return theme.assets; }
struct ThemeDrawing theme_drawing_spec(enum ThemePreset id) { return presets[id].drawing; }
struct ThemeAssets theme_assets_spec(enum ThemePreset id) { return presets[id].assets; }
uint32_t theme_palette(enum ThemePreset id,enum ThemeColor role) { return palettes[id][role]; }
unsigned theme_preset_title(enum ThemePreset id) { return presets[id].title; }
bool theme_effect(enum ThemeEffect effect) { return (theme.effects & effect) != 0; }
bool theme_widget(enum ThemeWidget widget) {
  return widget < THEME_WIDGET_COUNT && (theme.widgets & (1u << widget)) != 0;
}

static const uint8_t *shadow_mask(unsigned radius,bool moving) {
  enum { MAX_SIDE=GFX_THEME_SHADOW_RADIUS+GFX_THEME_SHADOW_SPREAD+1 };
  static struct { bool ready,hardware; uint8_t alpha[MAX_SIDE*MAX_SIDE]; }
    cache[GFX_THEME_SHADOW_RADIUS+1];
  const unsigned side = radius+GFX_THEME_SHADOW_SPREAD+1;
  uint8_t *mask = cache[radius].alpha;
  if (!cache[radius].ready || (!cache[radius].hardware && graphics_supports_theme_effects())) {
    const uint32_t *hardware = graphics_theme_shadow(radius);
    if (hardware) {
      for (unsigned i=0; i<side*side; ++i) mask[i] = (uint8_t)hardware[i];
    } else {
      for (unsigned y=0; y<side; ++y) {
        float dy = radius+GFX_THEME_SHADOW_SPREAD-0.5f-y;
        for (unsigned x=0; x<side; ++x) {
          float dx = radius+GFX_THEME_SHADOW_SPREAD-0.5f-x;
          float a = fmaxf(dx,0), b = fmaxf(dy,0);
          float distance = sqrtf(a*a+b*b)+fminf(fmaxf(dx,dy),0)-radius;
          float strength = fmaxf(0,1-fmaxf(distance,0)/GFX_THEME_SHADOW_SPREAD);
          mask[y*side+x] = (uint8_t)(strength*strength*42);
        }
      }
    }
    cache[radius].ready = true;
    cache[radius].hardware = hardware != NULL;
  }
  if (!moving) return mask;
  // 僅保留目前移動視窗所用的第二份遮罩，並跟隨原遮罩從軟體切換至硬體。
  static struct { const uint8_t *source; bool hardware; uint8_t alpha[MAX_SIDE*MAX_SIDE]; } motion;
  if (motion.source != mask || motion.hardware != cache[radius].hardware) {
    for (unsigned i=0; i<side*side; ++i) motion.alpha[i] = mask[i] <= 3 ? 0 : mask[i];
    motion.source = mask;
    motion.hardware = cache[radius].hardware;
  }
  return motion.alpha;
}

/* 左右圓角共用鏡射的遮罩。視窗外側兩角之間是等長的單色陰影。 */
struct ShadowRow {
  const uint8_t *mask;
  int edge, first, end;
  uint8_t reverse[GFX_THEME_SHADOW_SPREAD+GFX_THEME_SHADOW_RADIUS];
};

/* 直邊每列取樣相同。共用同一塊遮罩，批次混色無法處理時逐列繪製。 */
static void paint_shadow_side(int x,int y,int height,const uint8_t *alpha,bool mirror,bool hosted) {
  enum { WIDTH=GFX_THEME_SHADOW_SPREAD, ROWS=2048, FALLBACK=128, LOCAL_ROWS=32 };
  /* 宿主可直接混合長條遮罩。比對實際透明度，涵蓋拖曳及硬體遮罩切換。 */
  static uint8_t cached[2][ROWS*WIDTH];
  uint8_t local[LOCAL_ROWS*WIDTH], sample[WIDTH];
  uint8_t *strip=hosted ? cached[mirror] : local;
  for (int i=0; i<WIDTH; ++i) sample[i]=alpha[mirror ? WIDTH-1-i : i];
  int first=0, end=WIDTH;
  while (first<end && !sample[first]) ++first;
  while (end>first && !sample[end-1]) --end;
  if (first==end) return;
  int rows=hosted ? ROWS : LOCAL_ROWS;
  if (!hosted || memcmp(strip,sample,WIDTH)) {
    int limit=hosted || height>rows ? rows : height;
    memcpy(strip,sample,WIDTH);
    for (int n=1; n<limit; n*=2)
      memcpy(strip+n*WIDTH,strip,(limit-n<n ? limit-n : n)*WIDTH);
  }
  for (int row=0; row<height; row+=rows) {
    int block=height-row < rows ? height-row : rows;
    if (linux_try_blend_single_pass_bitmap(x+first,y+row,0x080b18,strip+first,end-first,block,WIDTH))
      continue;
    /* 遇到輪廓圖磚時，縮小到原批次，只有無法混色的區段才逐列繪製。 */
    for (int offset=0; offset<block; offset+=FALLBACK) {
      int part=block-offset<FALLBACK ? block-offset : FALLBACK;
      if (block>FALLBACK && linux_try_blend_single_pass_bitmap(
            x+first,y+row+offset,0x080b18,strip+first,end-first,part,WIDTH)) continue;
      for (int i=0; i<part; ++i)
        linux_blend_row(x+first,y+row+offset+i,0x080b18,strip+first,end-first);
    }
  }
}

static void paint_shadow_row(struct ShadowRow *row,int x,int y,int w,int extent,
                             const uint8_t *alpha,bool outside) {
  enum { SPREAD=GFX_THEME_SHADOW_SPREAD };
  int edge = SPREAD+extent;
  if (row->mask != alpha || row->edge != edge) {
    row->mask = alpha;
    row->edge = edge;
    int first = 0, end = edge;
    while (first < end && !alpha[first]) ++first;
    while (end > first && !alpha[end-1]) --end;
    row->first = first;
    row->end = end;
    for (int i=first; i<end; ++i) row->reverse[end-1-i] = alpha[i];
  }
  int count = row->end-row->first;
  if (count) {
    linux_blend_row(x-SPREAD+row->first,y,0x080b18,alpha+row->first,count);
    linux_blend_row(x+w-extent+edge-row->end,y,0x080b18,row->reverse,count);
  }
  if (outside && w > 2*extent && alpha[edge]) {
    uint8_t solid[256];
    int count = w-2*extent, left = x+extent;
    memset(solid,alpha[edge],count < (int)sizeof solid ? count : (int)sizeof solid);
    while (count > 0) {
      int n = count < (int)sizeof solid ? count : (int)sizeof solid;
      linux_blend_row(left,y,0x080b18,solid,n);
      left += n;
      count -= n;
    }
  }
}

enum { SHADOW_OFFSET=2 };

/* 上下陰影各列的中央區段透明度固定。整段只提交一次，兩端圓角仍由原遮罩繪製。 */
static bool paint_shadow_band(int x,int y,int width,int side,const uint8_t *mask,bool bottom) {
  enum { SPREAD=GFX_THEME_SHADOW_SPREAD, PITCH=4096, ROWS=SPREAD+SHADOW_OFFSET };
  if (width<32 || width>PITCH) return false;
  static uint8_t bands[2][ROWS][PITCH];
  uint8_t (*band)[PITCH]=bands[bottom];
  int rows=bottom ? ROWS : SPREAD-SHADOW_OFFSET;
  for (int i=0; i<rows; ++i) {
    int sy=bottom ? rows-1-i : i;
    uint8_t alpha=mask[sy*side+side-1];
    if (band[i][0]!=alpha) memset(band[i],alpha,PITCH);
  }
  return linux_try_blend_single_pass_bitmap(x,y,0x080b18,&band[0][0],width,rows,PITCH);
}

/* 圓角靠近直邊的列很短，逐列混色比整塊處理昂貴。每個角只含視窗外側的像素。 */
static void paint_shadow_corners(int x,int y,int w,int h,int radius,const uint8_t *mask,
                                 bool top_band,bool bottom_band) {
  enum { SPREAD=GFX_THEME_SHADOW_SPREAD, EDGE=SPREAD+GFX_THEME_SHADOW_RADIUS, OFFSET=SHADOW_OFFSET,
         AREA=EDGE*(EDGE+OFFSET) };
  static struct {
    int side;
    uint8_t source[(EDGE+1)*(EDGE+1)], corner[4][AREA];
  } cache[4];
  int edge=radius+SPREAD, side=edge+1;
  unsigned key=(unsigned)radius%4;
  uint8_t (*corners)[AREA]=cache[key].corner;
  if (cache[key].side!=side || memcmp(cache[key].source,mask,side*side)) {
    cache[key].side=side;
    memcpy(cache[key].source,mask,side*side);
    memset(corners,0,sizeof cache[key].corner);
    for (int n=0; n<4; n+=2) {
      int lines=n ? edge+OFFSET : edge;
      for (int i=0; i<lines; ++i) {
        /* 從陰影最外列向內取樣，視窗外的列延伸至中央色帶。 */
        int inside=i-SPREAD+(n ? -OFFSET : OFFSET);
        int inset=radius;
        if (inside>=0) {
          float dy=fmaxf(0,radius-inside-0.5f);
          inset=(int)(radius-sqrtf(radius*radius-dy*dy));
        }
        int sy=i<edge ? i : edge;
        int at=(n ? lines-1-i : i)*edge;
        for (int j=0; j<SPREAD+inset; ++j)
          corners[n][at+j]=corners[n+1][at+edge-1-j]=mask[sy*side+j];
      }
    }
  }
  for (int n=0; n<4; ++n) {
    int left=(n&1) ? x+w-radius : x-SPREAD;
    /* 色帶未能整批提交時，外側列交由原本的逐列繪製處理。 */
    int extra=n<2 ? (top_band ? SPREAD-OFFSET : 0) : (bottom_band ? SPREAD+OFFSET : 0);
    int top=n<2 ? y-extra : y+h-radius;
    int lines=(n<2 ? radius+OFFSET : radius)+extra;
    const uint8_t *corner=corners[n]+(n<2 && !top_band ? (SPREAD-OFFSET)*edge : 0);
    if (linux_try_blend_single_pass_bitmap(left,top,0x080b18,corner,edge,lines,edge)) continue;
    for (int i=0; i<lines; ++i) {
      const uint8_t *row=corner+i*edge;
      int first=0,end=edge;
      while (first<end && !row[first]) ++first;
      while (end>first && !row[end-1]) --end;
      if (end>first) linux_blend_row(left+first,top+i,0x080b18,row+first,end-first);
    }
  }
}

void theme_window_shadow(int x,int y,int w,int h,int radius,bool moving) {
  if (!theme_effect(THEME_SHADOW) || w < 3 || h < 3) return;
  enum { SPREAD=GFX_THEME_SHADOW_SPREAD, OFFSET=SHADOW_OFFSET };
  if (radius > w/2) radius = w/2;
  if (radius > h/2) radius = h/2;
  if (radius > GFX_THEME_SHADOW_RADIUS) radius = GFX_THEME_SHADOW_RADIUS;
  const uint8_t *mask = shadow_mask((unsigned)radius,moving);
  bool hosted = linux_host_fullscreen_supported();
  bool batch = hosted ||
               (linux_layer_dma() && wallpaper_video_owns_dma() && graphics_supports_video_effects());
  int side = radius+SPREAD+1;
  struct ShadowRow cached_row = {0};
  linux_protect_retained_rect(x-SPREAD,y-SPREAD+OFFSET,w+2*SPREAD,h+2*SPREAD);
  bool corners = hosted && radius>=2 && h>=2*(radius+OFFSET);
  bool top_band=corners && paint_shadow_band(x+radius,y-SPREAD+OFFSET,w-2*radius,side,mask,false);
  bool bottom_band=corners && paint_shadow_band(x+radius,y+h,w-2*radius,side,mask,true);
  if (corners) paint_shadow_corners(x,y,w,h,radius,mask,top_band,bottom_band);
  int first=top_band ? 0 : -SPREAD+OFFSET;
  int end=bottom_band ? h : h+SPREAD+OFFSET;
  for (int row=first; row<end; ++row) {
    if (corners && row==0) row=radius+OFFSET;
    if (batch && row==radius+OFFSET && row<h-radius) {
      int straight=h-radius-row;
      const uint8_t *alpha=mask+(side-1)*side;
      paint_shadow_side(x-SPREAD,y+row,straight,alpha,false,hosted);
      paint_shadow_side(x+w,y+row,straight,alpha,true,hosted);
      row=corners ? h-1 : row+straight-1;
      continue;
    }
    bool inside = row >= 0 && row < h;
    int inset = 0;
    if (inside) {
      float dy = fmaxf(0,fabsf(row+0.5f-h*0.5f)-(h*0.5f-radius));
      inset = (int)(radius-sqrtf(radius*radius-dy*dy));
    }
    int vy = row-OFFSET;
    int sy = SPREAD+(vy < h-1-vy ? vy : h-1-vy);
    if (sy >= side) sy = side-1;
    if (batch) {
      paint_shadow_row(&cached_row,x,y+row,w,inside ? inset : radius,mask+sy*side,!inside);
      continue;
    }
    for (int col=-SPREAD; col<w+SPREAD; ++col) {
      if (inside && col==inset) col=w-inset;
      int sx = SPREAD+(col < w-1-col ? col : w-1-col);
      if (sx >= side) sx = side-1;
      unsigned alpha = mask[sy*side+sx];
      if (alpha) linux_blend(x+col,y+row,0x080b18,(uint8_t)alpha);
    }
  }
}

void theme_shadow(int x,int y,int w,int h,int radius) {
  theme_window_shadow(x,y,w,h,radius,false);
}

static bool backdrop_samples_equal(const uint32_t *a, const uint32_t *b, unsigned count) {
  /* 面板至少有 3×3 個取樣。兩端不同時可直接排除這組快取。 */
  if (a[0]!=b[0] || a[count-1]!=b[count-1]) return false;
  /* 整批比對可讓 ARM64 使用向量指令，也能在背景改變時提早結束。 */
  while (count >= 32) {
    if (!same_pixels(a,b,32)) return false;
    a += 32;
    b += 32;
    count -= 32;
  }
  return same_pixels(a,b,count);
}

/* 不同面板會交錯取樣。保留最近兩組輸入與結果，避開重送相同的 Metal 工作。 */
const uint32_t *theme_panel_backdrop(const uint32_t *samples,unsigned cols,unsigned rows,
                                    unsigned tint,uint8_t opacity) {
  struct Backdrop {
    uint32_t *pixels;
    size_t capacity;
    unsigned cols, rows, tint;
    uint8_t opacity;
  };
  static struct Backdrop cache[2];
  static unsigned recent;
  enum { MAX_WORDS = 512 * 1024 / sizeof(uint32_t) };
  if (!linux_host_fullscreen_supported() || !samples || cols<3 || rows<3 ||
      (uint64_t)cols*rows > MAX_WORDS/2)
    return graphics_theme_backdrop(samples,cols,rows,tint,opacity);

  size_t count=(size_t)cols*rows, output=(size_t)(cols-2)*(rows-2);
  for (unsigned i=0; i<2; ++i) {
    unsigned slot=recent^i;
    struct Backdrop *item=&cache[slot];
    if (item->cols==cols && item->rows==rows && item->tint==tint && item->opacity==opacity &&
        graphics_supports_theme_effects() && backdrop_samples_equal(item->pixels,samples,(unsigned)count)) {
      recent=slot;
      return item->pixels+count;
    }
  }
  const uint32_t *result=graphics_theme_backdrop(samples,cols,rows,tint,opacity);
  if (!result) {
    cache[0].cols=cache[1].cols=0;
    return NULL;
  }
  unsigned slot=recent^1;
  struct Backdrop *item=&cache[slot];
  size_t needed=count+output;
  if (needed>item->capacity) {
    // 大面板可獨用空間，兩個配置合計仍以 512 KiB 為限。
    if (needed+cache[recent].capacity>MAX_WORDS) {
      free(cache[recent].pixels);
      cache[recent]=(struct Backdrop){0};
    }
    uint32_t *larger=realloc(item->pixels,needed*sizeof *samples);
    if (!larger) return result;
    item->pixels=larger;
    item->capacity=needed;
  }
  memcpy(item->pixels,samples,count*sizeof *samples);
  memcpy(item->pixels+count,result,output*sizeof *samples);
  item->cols=cols;
  item->rows=rows;
  item->tint=tint;
  item->opacity=opacity;
  recent=slot;
  return item->pixels+count;
}

void theme_panel_surface(int x,int y,int w,int h,int radius,unsigned border,unsigned tint) {
  theme_shadow(x,y,w,h,radius);
  bool glass = theme_effect(THEME_GLASS), clear = theme_effect(THEME_TRANSLUCENCY);
  if (glass || clear) {
    linux_protect_retained_rect(x-8,y-8,w+16,h+16);
    linux_backdrop_panel(x,y,w,h,radius,border,tint,glass ? 142 : 183,glass);
  } else {
    rounded(x,y,w,h,radius,border);
    rounded(x+1,y+1,w-2,h-2,radius-1,tint);
  }
}
static bool theme_parse_preset(const char *value,enum ThemePreset *id) {
  for (enum ThemePreset i = THEME_CLASSIC; i < THEME_PRESET_COUNT; ++i) {
    if (strcmp(value,presets[i].id)) continue;
    *id = i;
    return true;
  }
  return false;
}
uint32_t theme_resolve(uint32_t brush) {
  uint32_t index = brush-THEME_BRUSH_BASE;
  return index < THEME_COLOR_COUNT ? palettes[theme.drawing][index] : brush;
}

void theme_reload(void) { theme.reload = true; }
static void request_style(enum ThemeCommand operation,enum ThemePreset id) {
  if (operation != THEME_ASSETS) {
    theme.requested_drawing = id;
    theme.drawing_pending = true;
  }
  if (operation != THEME_DRAWING) {
    theme.requested_assets = id;
    theme.assets_pending = true;
  }
  desktop_invalidate();
}
enum ThemeWidget theme_widget_at(unsigned slot) {
  return theme.has_order ? theme.order[slot] : default_order[slot];
}
void theme_move_widget(enum ThemeWidget widget,enum ThemeWidget target) {
  int source = -1, destination = -1;
  enum ThemeWidget order[THEME_WIDGET_COUNT];
  for (int i=0; i<THEME_WIDGET_COUNT; ++i) {
    order[i] = theme_widget_at(i);
    if (order[i] == widget) source = i;
    if (order[i] == target) destination = i;
  }
  if (source < 0 || destination < 0 || source == destination) return;
  while (source != destination) {
    int next = source+(source < destination ? 1 : -1);
    order[source] = order[next];
    source = next;
  }
  order[destination] = widget;
  size_t used = 0;
  for (int i=0; i<THEME_WIDGET_COUNT; ++i) {
    size_t left = sizeof theme.requested_order-used;
    int n = snprintf(theme.requested_order+used,left,"%s%s",i ? "," : "",widgets[order[i]].id);
    if (n < 0 || (size_t)n >= left) return;
    used += (size_t)n;
  }
  memcpy(theme.order,order,sizeof order);
  theme.has_order = theme.order_pending = true;
  desktop_message_publish(DESKTOP_WIDGET_CHANGED,THEME_WIDGETS_ALL);
}
bool theme_widget_pending(enum ThemeWidget widget) {
  if ((unsigned)widget>=THEME_WIDGET_COUNT || !theme.widgets_pending) return false;
  return ((theme.widgets ^ theme.requested_widgets) & (1u << widget)) != 0;
}
static void set_widget(enum ThemeWidget widget,bool enabled) {
  if ((unsigned)widget>=THEME_WIDGET_COUNT) return;
  unsigned flags = theme.widgets_pending ? theme.requested_widgets : theme.widgets;
  unsigned bit = 1u << widget;
  theme.requested_widgets = enabled ? flags | bit : flags & ~bit;
  theme.widgets_pending = true;
  desktop_invalidate();
}
void theme_show_widget(enum ThemeWidget widget) { set_widget(widget,true); }
void theme_hide_widget(enum ThemeWidget widget) { set_widget(widget,false); }
static bool begin(enum ThemeCommand operation,unsigned id,uint64_t now) {
  static char *operations[] = {"status","apply","drawing","assets","effect","widget","order"};
  if (theme.worker > 0) return false;
  const char *arg1 = NULL, *arg2 = NULL;
  if (operation == THEME_EFFECT) {
    arg1 = effects[id].id;
    arg2 = theme_effect(effects[id].bit) ? "off" : "on";
  } else if (operation == THEME_WIDGET_SET) {
    arg1 = widgets[id].id;
    arg2 = theme_widget((enum ThemeWidget)id) ? "off" : "on";
  } else if (operation == THEME_WIDGET_ORDER) {
    arg1 = theme.requested_order;
  } else if (operation != THEME_READ) {
    arg1 = presets[id].id;
  }
  char *args[] = {"agenticos","--theme","--ui",operations[operation],(char *)arg1,(char *)arg2,NULL};
  theme.pending = operation;
  theme.deadline = now+7000;
  theme.used = 0;
  theme.error = false;
  theme.worker = desktop_start_helper("/opt/agenticos/agenticos",args,&theme.fd,false);
  if (theme.worker > 0) {
    shutdown(theme.fd,SHUT_WR);
    if (fcntl(theme.fd,F_SETFL,O_NONBLOCK) < 0) {
      close(theme.fd);
      theme.fd = -1;
      kill(theme.worker,SIGTERM);
    }
  }
  else if (operation != THEME_READ) theme.error = true;
  desktop_invalidate();
  return theme.worker > 0;
}

struct pollfd theme_waiter(uint64_t now) {
  if (theme.worker <= 0) {
    if (theme.reload) {
      theme.reload = false;
      begin(THEME_READ,THEME_CLASSIC,now);
    } else if (theme.drawing_pending) {
      bool both = theme.assets_pending && theme.requested_drawing == theme.requested_assets;
      theme.drawing_pending = false;
      if (both) theme.assets_pending = false;
      begin(both ? THEME_APPLY : THEME_DRAWING,theme.requested_drawing,now);
    } else if (theme.assets_pending) {
      theme.assets_pending = false;
      begin(THEME_ASSETS,theme.requested_assets,now);
    } else if (theme.order_pending) {
      theme.order_pending = false;
      if (!begin(THEME_WIDGET_ORDER,0,now)) theme.reload = true;
    } else if (theme.effects_pending) {
      unsigned changes = theme.effects ^ theme.requested_effects;
      theme.effects_pending = false;
      for (unsigned i=0; i<sizeof effects/sizeof effects[0]; ++i) {
        if (!(changes & effects[i].bit)) continue;
        theme.effects_pending = begin(THEME_EFFECT,i,now);
        break;
      }
    } else if (theme.widgets_pending) {
      unsigned changes = theme.widgets ^ theme.requested_widgets;
      theme.widgets_pending = false;
      for (unsigned i=0; i<THEME_WIDGET_COUNT; ++i) {
        if (!(changes & (1u << i))) continue;
        theme.widgets_pending = begin(THEME_WIDGET_SET,i,now);
        break;
      }
    }
  }
  return (struct pollfd){theme.fd,POLLIN,0};
}
unsigned theme_wait(uint64_t now,unsigned base) {
  if (theme.worker <= 0) return base;
  if (theme.fd < 0) return base < 12 ? base : 12;
  uint64_t left = theme.deadline > now ? theme.deadline-now : 0;
  return left < base ? (unsigned)left : base;
}

static bool read_profile(void) {
  if (theme.used < 6 || theme.reply[theme.used-1] != '\n') return false;
  theme.reply[theme.used-1] = 0;
  char *fields = theme.reply;
  char *version = strsep(&fields,"\t"), *drawing = strsep(&fields,"\t"), *assets = strsep(&fields,"\t");
  char *effects_field = strsep(&fields,"\t"), *widgets_field = strsep(&fields,"\t");
  char *order_field = strsep(&fields,"\t");
  enum ThemePreset new_drawing,new_assets;
  if (strcmp(version,"v1") || !drawing || !assets || fields ||
      !theme_parse_preset(drawing,&new_drawing) || !theme_parse_preset(assets,&new_assets))
    return false;
  unsigned new_effects = 7;
  if (effects_field) {
    if (effects_field[0] < '0' || effects_field[0] > '7' || effects_field[1]) return false;
    new_effects = (unsigned)(effects_field[0]-'0');
  }
  unsigned new_widgets = THEME_WIDGETS_DEFAULT;
  if (widgets_field) {
    char *end = NULL;
    unsigned long parsed = strtoul(widgets_field,&end,10);
    if (!*widgets_field || *end || parsed > THEME_WIDGETS_ALL) return false;
    new_widgets = (unsigned)parsed;
  }
  unsigned changed_widgets = theme.widgets ^ new_widgets;
  if (!theme.order_pending) {
    enum ThemeWidget parsed[THEME_WIDGET_COUNT];
    int count = 0;
    unsigned seen = 0;
    while (order_field) {
      const char *id = strsep(&order_field,",");
      int i=0;
      while (i<THEME_WIDGET_COUNT && strcmp(id,widgets[i].id)) ++i;
      if (i == THEME_WIDGET_COUNT || (seen & (1u << i))) return false;
      seen |= 1u << i;
      parsed[count++] = (enum ThemeWidget)i;
    }
    for (int i=0; i<THEME_WIDGET_COUNT; ++i)
      if (!(seen & (1u << default_order[i]))) parsed[count++] = default_order[i];
    if (!theme.has_order || memcmp(theme.order,parsed,sizeof parsed)) changed_widgets = THEME_WIDGETS_ALL;
    memcpy(theme.order,parsed,sizeof parsed);
    theme.has_order = true;
  }
  bool appearance_changed = theme.drawing != new_drawing || theme.assets != new_assets ||
                            theme.effects != new_effects;
  theme.drawing = new_drawing;
  theme.assets = new_assets;
  theme.effects = new_effects;
  theme.widgets = new_widgets;
  if (!theme.widgets_pending) theme.requested_widgets = new_widgets;
  if (theme.effects & THEME_GLASS) theme.effects |= THEME_TRANSLUCENCY;
  webview_set_theme(new_drawing);
  if (appearance_changed) desktop_message_publish(DESKTOP_THEME_CHANGED,1);
  desktop_message_publish(DESKTOP_WIDGET_CHANGED,changed_widgets);
  return true;
}

void theme_poll(short events,uint64_t now) {
  if (theme.worker <= 0) return;
  if (theme.fd >= 0 && (events || now >= theme.deadline)) {
    ssize_t count = read(theme.fd,theme.reply+theme.used,sizeof theme.reply-theme.used-1);
    if (count > 0) theme.used += (size_t)count;
    if (count == 0 || now >= theme.deadline || theme.used == sizeof theme.reply-1 ||
        (count < 0 && errno != EAGAIN && errno != EINTR)) {
      if (count != 0) { theme.used = 0; kill(theme.worker,SIGTERM); }
      close(theme.fd);
      theme.fd = -1;
    }
  }
  if (theme.fd >= 0) return;
  int status;
  pid_t child = waitpid(theme.worker,&status,WNOHANG);
  if (!child || (child < 0 && errno == EINTR)) return;
  theme.worker = 0;
  bool ok = child > 0 && WIFEXITED(status) && !WEXITSTATUS(status) && read_profile();
  theme.error = !ok && theme.pending != THEME_READ;
  if (theme.error && theme.pending == THEME_WIDGET_ORDER) theme.reload = true;
  if (theme.error && theme.pending == THEME_EFFECT) theme.effects_pending = false;
  if (theme.error && theme.pending == THEME_WIDGET_SET) theme.widgets_pending = false;
  desktop_invalidate();
}

enum { ART_WIDTH=GFX_THEME_WALLPAPER_WIDTH, ART_HEIGHT=GFX_THEME_WALLPAPER_HEIGHT };
static uint32_t *wallpaper_art;
static int wallpaper_width,wallpaper_height;
static enum ThemePreset wallpaper_style = THEME_PRESET_COUNT;
static uint64_t wallpaper_revision;

static unsigned blend(unsigned a,unsigned b,float amount) {
  amount = fminf(fmaxf(amount,0),1);
  unsigned result = 0;
  for (unsigned shift = 0; shift < 24; shift += 8) {
    float from = (float)((a >> shift)&255u), to = (float)((b >> shift)&255u);
    result |= (unsigned)(from+(to-from)*amount+0.5f) << shift;
  }
  return result;
}

static unsigned icon_tile(enum ThemePreset preset,int x,int y,int size,unsigned color) {
  unsigned style = presets[preset].assets.icon_style;
  int radius = style == 0 ? size/4 : style == 1 ? size/5 : style == 2 ? size/3 : size/7;
  if (radius < 2) radius = 2;
  if (style == 0) {
    /* 經典操作：明亮柔和實心方塊 + 底部微光 */
    rounded(x,y,size,size,radius,blend(color,0x1c314f,0.16f));
    rect(x+4,y+size-3,size-8,1,blend(color,0xf2f8ff,0.38f));
    return 0xffffff;
  }
  if (style == 1) {
    /* 工作效率：深色石板玻璃底 + 精緻亮色邊框 */
    unsigned tint = blend(color,0x82c4ff,0.45f);
    rounded(x,y,size,size,radius,blend(color,0x5c7c9e,0.38f));
    rounded(x+1,y+1,size-2,size-2,radius-1,blend(color,0x182332,0.82f));
    rect(x+4,y+2,size-8,1,blend(tint,0xffffff,0.25f));
    return blend(color,0xeaf4ff,0.72f);
  }
  if (style == 2) {
    /* 美術設計：溫潤粉彩紙卡 + 細框 */
    rounded(x,y,size,size,radius,blend(color,0xe5d8cc,0.68f));
    rounded(x+1,y+1,size-2,size-2,radius-1,blend(color,0xfdf9f4,0.88f));
    return blend(color,0x352a24,0.26f);
  }
  /* 極客生活：黑青霓虹線框發光 */
  unsigned glow = blend(color,0x00e5ff,0.58f);
  rounded(x,y,size,size,radius,blend(glow,0x48f0ff,0.35f));
  rounded(x+1,y+1,size-2,size-2,radius-1,blend(color,0x091622,0.88f));
  rect(x+3,y+size-3,size-6,1,glow);
  return blend(glow,0xe0fbff,0.35f);
}
static void asset_icon(enum ThemePreset preset,int x,int y,int size,enum Icon glyph,unsigned color) {
  unsigned ink = icon_tile(preset,x,y,size,color);
  int span = size*3/5;
  linux_icon(glyph,x+(size-span)/2,y+(size-span)/2,span,ink,0);
}
void theme_symbol_icon(int x,int y,int size,enum Icon glyph,unsigned color) {
  asset_icon(theme.assets,x,y,size,glyph,color);
}
void theme_app_icon(int x,int y,int size,const char *id,const char *title) {
  static const struct { const char *id; enum Icon icon; unsigned color; } apps[] = {
    {"office.text-stats",IC_FILE,0x227664},
    {"development.timestamp",IC_APPS,0x59569c},
    {"utilities.units",IC_CALCULATOR,0x306f94},
    {"utilities.archive",IC_FOLDER,0xb97721},
    {"development.uart",IC_CODE,0x166985},
    {"development.rea",IC_CODE,0x226b82},
    {"development.regex",IC_CODE,0x6354aa},
    {"development.checksums",IC_CHECK,0x14766d},
    {"media.aquarium-freshwater",IC_IMAGE,0x198467}, {"media.aquarium-marine",IC_IMAGE,0x1479bd},
    {"office.timesheet",IC_TIME,0x127969},
    {"utilities.subnet",IC_WIFI,0x2a6497},
    {"office.list-compare",IC_CHECK,0x236ca8},
    {"utilities.meal-plan",IC_LIST_VIEW,0x218268},
    {"utilities.recipe",IC_LIST_VIEW,0x218268},
    {"utilities.daily",IC_CALCULATOR,0x167970},
    {"office.calculators",IC_CALCULATOR,0x315cb4},
    {"utilities.system-calc",IC_CALCULATOR,0x216c91},
    {"development.image-calc",IC_CALCULATOR,0x7353a2},
    {"office.percentage",IC_CALCULATOR,0x167970},
    {"office.weighted-average",IC_CALCULATOR,0x315cb4},
    {"utilities.trip-cost",IC_CALCULATOR,0x216c91},
    {"office.print-plan",IC_PRINTER,0x206f88},
    {"office.expense-claim",IC_TAG,0x137263},
    {"office.sales-quote",IC_TAG,0x2464aa},
    {"office.team-plan",IC_ACCOUNT,0x316ea2},
    {"office.decision-matrix",IC_CHECK,0x15766f},
    {"office.shift-plan",IC_CALENDAR,0x147568},
    {"office.purchase-plan",IC_LIST_VIEW,0x16796e},
    {"office.restock",IC_TAG,0x3367ae},
    {"utilities.disk-allocation",IC_DISK,0x217a70},
    {"office.table-mask",IC_LOCK,0x2467ad},
    {"office.meeting-windows",IC_TIME,0x16767c},
    {"office.meeting-poll",IC_CALENDAR,0x3566ad},
    {"office.gantt",IC_CALENDAR,0x297a76},
    {"development.frame-report",IC_MONITOR,0x297a76},
    {"office.reconcile",IC_CHECK,0x25648a},
    {"office.budget",IC_GRID_VIEW,0x26786c},
    {"office.aging",IC_GRID_VIEW,0x237967},
    {"office.table-stack",IC_GRID_VIEW,0x167569},
    {"office.table-profile",IC_GRID_VIEW,0x296b99},
    {"office.cashflow",IC_CALCULATOR,0x177765},
    {"utilities.storage-report",IC_DISK,0x286da7},
    {"development.output-eval",IC_CHECK,0x267e71},
    {"development.env-compare",IC_CODE,0x167675},
    {"development.trace-report",IC_MONITOR,0x0a7970},
    {"development.har-report",IC_MONITOR,0x176d91},
    {"development.coverage-report",IC_CODE,0x276e83},
    {"development.test-stability",IC_MONITOR,0x5855a1},
    {"development.junit-report",IC_CHECK,0x167267},
    {"development.schema-migration",IC_CHECK,0x4262a5},
    {"development.output-check",IC_CHECK,0x306ba2},
    {"development.flow-studio",IC_PLAN,0x176f77},
    {"development.tool-check",IC_CODE,0x5353ad},
    {"office.mail-merge",IC_MAIL,0x286da7},
    {"office.table-compare",IC_GRID_VIEW,0x24796b},
    {"development.inference-report",IC_MONITOR,0x3265b0},
    {"development.tool-profile",IC_TIME,0x245f96},
    {"development.agent-workflows",IC_PLAN,0x2366ae},
    {"development.usage-report",IC_CALCULATOR,0x147a76},
    {"development.log-viewer",IC_LIST_VIEW,0x26736b},
    {"development.version-compare",IC_TAG,0x2767ae},
    {"utilities.raid-capacity",IC_DISK,0x277d76},
    {"utilities.subscriptions",IC_CALENDAR,0x14776c},
    {"utilities.energy-cost",IC_POWER,0x097b68},
    {"development.url-inspect",IC_LINK,0x246eb9},
    {"development.xml-inspect",IC_CODE,0x21746e},
    {"utilities.unit-price",IC_TAG,0x157660},
    {"utilities.bill-split",IC_CALCULATOR,0x14766d},
    {"development.permissions",IC_LOCK,0x14766d},
    {"utilities.image-size",IC_IMAGE,0x247b90},
    {"development.color-contrast",IC_COLOR_METER,0x7654aa},
    {"development.uuid",IC_CODE,0x29669e},
    {"development.text-diff",IC_CODE,0x5353ad},
    {"development.table",IC_GRID_VIEW,0x227664},
    {"development.codec",IC_CODE,0x405da2},
    {"development.json",IC_CODE,0x227473},
    {"games.tide",IC_GRID_VIEW,0x087f92},
    {"games.starlight",IC_GRID_VIEW,0x5148a2},
    {"games.go",IC_BOARD,0x347a63}, {"games.gomoku",IC_GOMOKU,0x355f91},
    {"games.minesweeper",IC_MINE,0x9b4f3c}, {"media.h3-video",IC_FILM,0x7756a6},
    {"media.spotify",IC_VOLUME,0x137644}, {"media.netflix",IC_FILM,0x9e2632},
    {"media.player",IC_PLAY,0x2e686d}, {"office.mail",IC_MAIL,0x315fa0},
    {"office.daybook",IC_CALENDAR,0x2966ad},
    {"utilities.matter",IC_POWER,0x087e8c},
    {"office.shopping",IC_TAG,0x107762},
    {"office.packing",IC_ARCHIVE,0x196e92},
    {"office.occasions",IC_CALENDAR,0xc14462},
    {"office.habits",IC_CHECK,0x138271},
    {"office.lending",IC_LIST_VIEW,0x246ba4},
    {"office.inventory",IC_ARCHIVE,0x267769},
    {"office.tasks",IC_CHECK,0x217b65},
    {"office.contacts",IC_ACCOUNT,0x316da6},
    {"office.calendar",IC_CALENDAR,0x368878}, {"utilities.weather",IC_WEATHER,0x497fa4},
    {"office.spreadsheet",IC_GRID_VIEW,0x2c7861},
    {"office.documents",IC_FILE,0x3f669e},
    {"office.suite",IC_APPS,0x4f578d}, {"office.presentations",IC_DISPLAY,0x98572f},
    {"samples.hello-web",IC_CODE,0x227473}, {"samples.system-ai",IC_CHAT,0x77619e},
    {"studio.counter",IC_CALCULATOR,0x376b76}, {"studio.document-editor",IC_FILE,0x405a97},
    {"studio.notebook",IC_BOOKMARK,0x665591}, {"studio.paint",IC_PAINT,0x9c5372},
    {"system.calculator",IC_CALCULATOR,0x47638e}, {"system.solid",IC_APPS,0x72558f},
    {"utilities.vnc-viewer",IC_LINK,0x356978}, {"utilities.vnc-share",IC_MONITOR,0x346476},
    {"utilities.yourdesk",IC_DISPLAY,0x397461},
  };
  unsigned hash = 0;
  for (const char *part=id; *part; ++part) hash = hash*31u+(unsigned char)*part;
  for (size_t i=0; i<sizeof apps/sizeof apps[0]; ++i) {
    if (!strcmp(id,apps[i].id)) {
      theme_symbol_icon(x,y,size,apps[i].icon,apps[i].color);
      return;
    }
  }
  static const unsigned colors[]={0x42658e,0x6a528d,0x37726e,0x8a4d66,0x95613b,0x37677e};
  unsigned color = colors[hash%(sizeof colors/sizeof colors[0])];
  while (*title == ' ') ++title;
  if (!*title || size < 23) {
    theme_symbol_icon(x,y,size,IC_APPS,color);
    return;
  }
  unsigned ink = icon_tile(theme.assets,x,y,size,color);
  const char *end = title;
  for (int n=0; *end && n<(size >= 36 ? 2 : 1); ++n) next_unicode(&end);
  char mark[9];
  snprintf(mark,sizeof mark,"%.*s",(int)(end-title),title);
  row_label(x,y,size,size,mark,ink,1,true);
}

#define THEME_CPU
#define THEME_UINT uint32_t
#define THEME_UINT_CAST(v) ((uint32_t)(v))
#define THEME_FLOAT(v) ((float)(v))
#define THEME_SIN sinf
#define THEME_ABS fabsf
#define THEME_SQRT sqrtf
#define THEME_FLOOR floorf
#include "../graphics/shaders/theme-wallpaper.inc"
#undef THEME_CPU
#undef THEME_UINT
#undef THEME_UINT_CAST
#undef THEME_FLOAT
#undef THEME_SIN
#undef THEME_ABS
#undef THEME_SQRT
#undef THEME_FLOOR

static uint64_t wallpaper_due,wallpaper_previous;
static unsigned wallpaper_phase,wallpaper_cached_phase;
static bool wallpaper_hardware;
static unsigned wallpaper_interval(void) { return wallpaper_hardware ? 80 : 125; }

void theme_wallpaper_active(bool active,uint64_t now) {
  if (!active) wallpaper_due = 0;
  else if (!wallpaper_due) {
    wallpaper_previous = now;
    wallpaper_due = now+wallpaper_interval();
  }
}
unsigned theme_wallpaper_wait(uint64_t now,unsigned wait) {
  if (!wallpaper_due || wallpaper_due > now+wait) return wait;
  return wallpaper_due > now ? (unsigned)(wallpaper_due-now) : 0;
}
void theme_wallpaper_poll(uint64_t now,bool input_ready) {
  if (!wallpaper_due) return;
  if (input_ready) {
    /* 先處理輸入，維持剛顯示的桌布相位，讓動畫在互動結束後接續。 */
    wallpaper_previous = now;
    wallpaper_due = now+150;
    return;
  }
  if (now < wallpaper_due) return;
  wallpaper_phase = (unsigned)((wallpaper_phase+now-wallpaper_previous)%THEME_WALLPAPER_PERIOD);
  wallpaper_previous = now;
  wallpaper_due = now+wallpaper_interval();
  desktop_invalidate();
}
static bool theme_wallpaper_render(int w,int h) {
  const enum ThemePreset id = theme_assets();
  if (wallpaper_style == id && wallpaper_cached_phase == wallpaper_phase &&
      wallpaper_width == w && wallpaper_height == h) return true;
  const struct ThemeAssets art = theme_assets_spec(id);
  linux_image_detach(wallpaper_art);
  if (w != wallpaper_width || h != wallpaper_height) {
    uint32_t *pixels = realloc(wallpaper_art,(size_t)w*h*sizeof *pixels);
    if (!pixels) return false;
    wallpaper_art = pixels;
    wallpaper_width = w;
    wallpaper_height = h;
  }
  wallpaper_revision = 0;
  wallpaper_style = id;
  wallpaper_cached_phase = wallpaper_phase;
  const uint32_t *gpu = graphics_theme_wallpaper(w,h,id,wallpaper_phase,art.ground,art.horizon,art.light);
  wallpaper_hardware = gpu != NULL;
  if (gpu) {
    memcpy(wallpaper_art,gpu,(size_t)w*h*sizeof *gpu);
  } else {
    uint64_t start = hal.millis();
    const float phase = (float)wallpaper_phase*(6.28318530718f/THEME_WALLPAPER_PERIOD);
    const float wave = sinf(phase), cross = sinf(phase+1.57079632679f);
    for (int row=0; row<h; ++row)
      for (int col=0; col<w; ++col)
        wallpaper_art[(size_t)row*w+col] = themeWallpaper((float)col/(w-1),(float)row/(h-1),
                                               id,wave,cross,art.ground,art.horizon,art.light);
    if (wallpaper_due) {
      uint64_t end = hal.millis(), cost = end-start;
      wallpaper_due = end+(cost > 125 ? cost : 125);
    }
  }
  return true;
}
static void draw_wallpaper(int x,int y,int width,int height,int w,int h) {
  if (width <= 0 || height <= 0) return;
  if (!theme_wallpaper_render(w < 2 ? 2 : w,h < 2 ? 2 : h)) {
    rect(x,y,width,height,theme_assets_spec(theme_assets()).ground);
    return;
  }
  linux_image_blit_scaled(x,y,width,height,wallpaper_art,wallpaper_width,wallpaper_height);
  linux_image_keep_revision(wallpaper_art,&wallpaper_revision);
}
void theme_wallpaper_preview(int x,int y,int width,int height) {
  // 桌面與設定同時可見時，縮圖直接取用同一畫格。
  if (wallpaper_art && wallpaper_style == theme_assets() && wallpaper_cached_phase == wallpaper_phase) {
    linux_image_blit_scaled(x,y,width,height,wallpaper_art,wallpaper_width,wallpaper_height);
    return;
  }
  draw_wallpaper(x,y,width,height,width,height);
}
static void wallpaper_size(int width,int height,bool animated,int *out_w,int *out_h) {
  int max_w = width >= height ? ART_WIDTH : ART_HEIGHT;
  int max_h = width >= height ? ART_HEIGHT : ART_WIDTH;
  if (animated) {
    /* 程序桌布的色帶變化較慢。動畫取樣使用較小的畫格，桌面仍以面板尺寸合成。 */
    max_w /= 2;
    max_h /= 2;
  }
  int w = width, h = height;
  if (w > max_w) { h = (int)((int64_t)h*max_w/w); w = max_w; }
  if (h > max_h) { w = (int)((int64_t)w*max_h/h); h = max_h; }
  *out_w = w;
  *out_h = h;
}
bool theme_share_wallpaper(int width,int height,uint64_t now,unsigned *out_w,unsigned *out_h) {
  int w,h;
  wallpaper_size(width,height,true,&w,&h);
  const enum ThemePreset id = theme_assets();
  const struct ThemeAssets art = theme_assets_spec(id);
  if (wallpaper_previous && now >= wallpaper_previous)
    wallpaper_phase = (unsigned)((wallpaper_phase+now-wallpaper_previous)%THEME_WALLPAPER_PERIOD);
  wallpaper_previous = now;
  if (w < 2 || h < 2 || !graphics_share_theme(w,h,id,wallpaper_phase,art.ground,art.horizon,art.light)) return false;
  *out_w = w;
  *out_h = h;
  return true;
}
void theme_background(int width,int height) {
  int w,h;
  wallpaper_size(width,height,wallpaper_due != 0,&w,&h);
  draw_wallpaper(0,0,width,height,w,h);
}

enum { THEME_SECTIONS=3, THEME_ROWS=THEME_SECTIONS*THEME_PRESET_COUNT,
       THEME_WALLPAPER=THEME_ROWS, THEME_EFFECTS=THEME_WALLPAPER+1,
       THEME_WIDGETS_START=THEME_EFFECTS+(int)(sizeof effects/sizeof effects[0]),
       THEME_CANCEL=THEME_WIDGETS_START+THEME_WIDGET_COUNT, THEME_SAVE, THEME_ACTIONS,
       HEADER=56, FOOTER=44,
       THEME_SEC_STEP=142, THEME_WALLPAPER_Y=HEADER+4+THEME_SECTIONS*THEME_SEC_STEP-6,
       THEME_EFFECTS_Y=THEME_WALLPAPER_Y+54,
       THEME_WIDGETS_Y=THEME_EFFECTS_Y+172,
       THEME_CONTENT=THEME_WIDGETS_Y+42+THEME_WIDGET_COUNT*35+12 };
static int panel_focus, panel_scroll;
static struct ScrollBarInput panel_bar;

static struct {
  enum ThemePreset colors,assets;
  unsigned effects,widgets;
  bool colors_changed,assets_changed,effects_changed,widgets_changed;
} draft;

void theme_panel_open(void) {
  memset(&draft,0,sizeof draft);
  panel_focus = 0;
  panel_scroll = 0;
  panel_bar = (struct ScrollBarInput){0};
}
static unsigned panel_effects(void) {
  return draft.effects_changed ? draft.effects : theme.effects_pending ? theme.requested_effects : theme.effects;
}
static unsigned panel_widgets(void) {
  return draft.widgets_changed ? draft.widgets : theme.widgets_pending ? theme.requested_widgets : theme.widgets;
}
static void apply_panel(void) {
  if (draft.colors_changed) request_style(THEME_DRAWING,draft.colors);
  if (draft.assets_changed) request_style(THEME_ASSETS,draft.assets);
  if (draft.effects_changed) { theme.requested_effects=draft.effects; theme.effects_pending=true; }
  if (draft.widgets_changed) { theme.requested_widgets=draft.widgets; theme.widgets_pending=true; }
  desktop_invalidate();
}
static struct ControlRect footer_button(bool save,int width,int height) {
  return (struct ControlRect){width-(save ? 111 : 201),height-36,save ? 98 : 82,29};
}
static int scroll_limit(int height) { return height-FOOTER < THEME_CONTENT ? THEME_CONTENT+FOOTER-height : 0; }
static int panel_offset(int value,int height) {
  int limit = scroll_limit(height);
  return value < 0 ? 0 : value > limit ? limit : value;
}
static struct ScrollBar panel_scrollbar(int width,int height) {
  return scroll_bar((struct ControlRect){width-12,HEADER,10,height-HEADER-FOOTER},
      THEME_CONTENT-HEADER,(size_t)(height-HEADER-FOOTER),(size_t)panel_scroll);
}
static struct ControlRect tile(int index,int width) {
  int section = index/THEME_PRESET_COUNT, item = index%THEME_PRESET_COUNT;
  int col = item%2, row = item/2;
  int w = (width-47)/2;
  return (struct ControlRect){16+(w+7)*col,HEADER+30+section*THEME_SEC_STEP+row*54-panel_scroll,w,48};
}
static struct ControlRect wallpaper_link(int width) {
  return (struct ControlRect){16,THEME_WALLPAPER_Y-panel_scroll,width-34,36};
}
static struct ControlRect effect_row(int i,int width) {
  return (struct ControlRect){16,THEME_EFFECTS_Y+26+i*46-panel_scroll,width-40,46};
}
static struct ControlRect widget_row(int i,int width) {
  return (struct ControlRect){16,THEME_WIDGETS_Y+28+i*35-panel_scroll,width-34,32};
}

static void preview_desktop(enum ThemePreset id,int x,int y) {
  const struct ThemeAssets assets = theme_assets_spec(id);
  const unsigned panel = theme_palette(id,THEME_COLOR_PAPER);
  const unsigned badge = theme_palette(id,THEME_COLOR_ACCENT);
  const unsigned line = theme_palette(id,THEME_COLOR_LINE);
  enum { W=72, H=36 };
  static uint32_t pixels[THEME_PRESET_COUNT][W*H];
  static bool ready[THEME_PRESET_COUNT];
  if (!ready[id]) {
    for (int r=0;r<H;++r) for (int c=0;c<W;++c)
      pixels[id][r*W+c]=themeWallpaper((float)c/(W-1),(float)r/(H-1),id,0,1,
                                      assets.ground,assets.horizon,assets.light);
    ready[id]=true;
  }
  linux_image_blit(x,y,W,H,pixels[id],W,false,false);
  if (assets.layout==THEME_DESKTOP_NEXUS) return;
  rounded(x+12,y+5,42,24,3,panel);
  rect(x+12,y+5,42,3,line);
  if (assets.layout==THEME_DESKTOP_WORKBENCH) {
    rect(x+14,y+10,9,16,line);
    for (int i=0;i<3;++i) rounded(x+25+i*4,y+10+i*5,12,3,1,i==2 ? assets.light : badge);
  } else {
    for (int i=0;i<3;++i) rounded(x+3,y+6+i*7,5,4,1,panel);
    rounded(x+57,y+5,11,9,2,line);
    rounded(x+57,y+16,11,9,2,line);
    rounded(x+24,y+31,25,3,1,panel);
    if (assets.layout==THEME_DESKTOP_STUDIO) {
      rounded(x+19,y+12,12,12,6,assets.ground);
      rounded(x+34,y+16,14,7,3,assets.horizon);
    }
  }
}

void theme_panel_draw(int width,int height,bool focused) {
  static const unsigned heads[] = {T_theme_presets,T_theme_drawing,T_theme_assets};
  panel_scroll = panel_offset(panel_scroll,height);
  for (int row=0; row<THEME_SECTIONS; ++row) {
    int top = row*THEME_SEC_STEP+HEADER+4-panel_scroll;
    int card_height = row == 2 ? 182 : 136;
    if (top+card_height <= 39 || top >= height) continue;
    control_card(10,top,width-22,card_height);
    label(19,top+8,tr(heads[row]),INK,1,width-20);
    for (enum ThemePreset id=THEME_CLASSIC; id<THEME_PRESET_COUNT; ++id) {
      int index = row*THEME_PRESET_COUNT+id;
      struct ControlRect cell = tile(index,width);
      enum ThemePreset colors=draft.colors_changed ? draft.colors : theme.drawing;
      enum ThemePreset assets=draft.assets_changed ? draft.assets : theme.assets;
      bool selected = row==0 ? id==colors && id==assets : id==(row==1 ? colors : assets);
      if (focused && panel_focus==index) control_focus_outline(cell);
      rounded(cell.x,cell.y,cell.w,cell.h,8,selected ? ACCENT : LINE);
      int edge=selected ? 2 : 1;
      rounded(cell.x+edge,cell.y+edge,cell.w-2*edge,cell.h-2*edge,8-edge,selected ? TINT : ROW_SURFACE);
      if (row == 0) preview_desktop(id,cell.x+7,cell.y+6);
      else {
        for (int i=0; i<3; ++i) {
          if (row==2) {
            static const enum Icon icons[THEME_PRESET_COUNT][3] = {
              {IC_FOLDER,IC_PLAY,IC_PAINT},{IC_BOARD,IC_CODE,IC_USAGE},
              {IC_IMAGE,IC_COLOR_METER,IC_PAINT},{IC_WIFI,IC_CONSOLE,IC_APPS}
            };
            static const unsigned colors[] = {0x385f8d,0x367477,0x92536d};
            asset_icon(id,cell.x+8+i*21,cell.y+4,18,icons[id][i],colors[i]);
          } else {
            static const enum ThemeColor roles[] = {THEME_COLOR_BG,THEME_COLOR_ACCENT,THEME_COLOR_INK};
            rounded(cell.x+9+i*15,cell.y+7,12,12,4,theme_palette(id,roles[i]));
          }
        }
      }
      if (selected) linux_icon(IC_CHECK,cell.x+cell.w-24,cell.y+5,17,ACCENT,0);
      if (row==0) {
        bool classic=id==THEME_CLASSIC;
        row_label(cell.x+85,cell.y+3,cell.w-108,classic ? 23 : 40,tr(theme_preset_title(id)),INK,1,false);
        if (classic) row_label(cell.x+85,cell.y+25,cell.w-97,18,tr(T_screenshot_destination_default),DIM,1,false);
      } else row_label(cell.x+8,cell.y+21,cell.w-16,26,tr(theme_preset_title(id)),INK,1,false);
    }
  }
  struct ControlRect link = wallpaper_link(width);
  if (link.y+link.h >= 43 && link.y < height) {
    control_action(link.x,link.y,link.w,IC_IMAGE,tr(T_theme_wallpaper_action),false);
    if (focused && panel_focus == THEME_WALLPAPER) control_focus_outline(link);
  }
  int top = THEME_EFFECTS_Y-panel_scroll;
  if (top+166>HEADER && top<height) {
    static const unsigned hints[]={T_theme_translucency_hint,T_theme_shadow_hint,T_theme_glass_hint};
    control_card(10,top,width-22,166);
    label(19,top+7,tr(T_theme_effects),INK,1,width-20);
    for (unsigned i=0;i<sizeof effects/sizeof effects[0];++i) {
      struct ControlRect r=effect_row(i,width);
      rect(r.x+4,r.y,r.w-8,1,LINE);
      row_label(r.x+4,r.y+2,r.w-56,21,tr(effects[i].title),INK,1,false);
      row_label_pixels(r.x+4,r.y+22,r.w-56,19,tr(hints[i]),DIM,13,false);
      control_switch((struct ControlRect){r.x+r.w-38,r.y,32,r.h},(panel_effects()&effects[i].bit)!=0,
                     focused && panel_focus==THEME_EFFECTS+(int)i);
    }
  }
  int wtop = THEME_WIDGETS_Y-panel_scroll;
  int wcard_h = 36+THEME_WIDGET_COUNT*35;
  if (wtop+wcard_h > 43 && wtop < height) {
    control_card(10,wtop,width-22,wcard_h);
    label(19,wtop+8,tr(T_theme_widgets),DIM,1,width-20);
    unsigned shown = panel_widgets();
    for (int i=0; i<THEME_WIDGET_COUNT; ++i)
      control_switch_row(widget_row(i,width),tr(widgets[i].title),
                         (shown & (1u << i)) != 0,
                         focused && panel_focus == THEME_WIDGETS_START+i);
  }
  rect(0,0,width,HEADER,BG);
  linux_icon(IC_BACK,16,17,20,DIM,0);
  control_hint(control_detail_back(16),T_back);
  row_label_pixels(48,3,width-64,30,tr(T_theme_title),INK,23,false);
  row_label_pixels(48,30,width-64,20,tr(T_theme_intro),DIM,13,false);
  rect(0,height-FOOTER,width,FOOTER,BG);
  rect(12,height-FOOTER,width-24,1,LINE);
  for (int i=0;i<2;++i) {
    struct ControlRect r=footer_button(i,width,height);
    if (focused && panel_focus==THEME_CANCEL+i) control_focus_outline(r);
    control_face(r.x,r.y,r.w,r.h,i);
    row_label(r.x,r.y,r.w,r.h,tr(i ? T_theme_apply_action : T_cancel_action),i ? ON_ACCENT : INK,1,true);
  }
  if (theme.error || theme.worker>0)
    row_label(14,height-FOOTER,width-220,FOOTER,tr(theme.error ? T_theme_save_error : T_monitor_loading),DIM,1,false);
  scroll_bar_draw(panel_scrollbar(width,height),&panel_bar);
}

static void choose_tile(int index) {
  panel_focus = index;
  int group=index/THEME_PRESET_COUNT;
  if (group!=2) { draft.colors=index%THEME_PRESET_COUNT; draft.colors_changed=true; }
  if (group!=1) { draft.assets=index%THEME_PRESET_COUNT; draft.assets_changed=true; }
  desktop_invalidate();
}
static void choose_effect(int index) {
  panel_focus = THEME_EFFECTS+index;
  unsigned flags = panel_effects();
  unsigned bit = effects[index].bit;
  flags ^= bit;
  if (bit == THEME_GLASS && (flags & THEME_GLASS)) flags |= THEME_TRANSLUCENCY;
  if (bit == THEME_TRANSLUCENCY && !(flags & THEME_TRANSLUCENCY)) flags &= ~THEME_GLASS;
  draft.effects=flags;
  draft.effects_changed=true;
  desktop_invalidate();
}
static void choose_widget(int index) {
  panel_focus = THEME_WIDGETS_START+index;
  unsigned flags = panel_widgets();
  flags ^= 1u << index;
  draft.widgets=flags;
  draft.widgets_changed=true;
  desktop_invalidate();
}
bool theme_panel_tap(int x,int y,int width,int height) {
  if (y >= height-FOOTER) {
    if (control_contains(footer_button(true,width,height),x,y)) { apply_panel(); return false; }
    return !control_contains(footer_button(false,width,height),x,y);
  }
  if (y < HEADER) return !control_contains(control_detail_back(16),x,y);
  size_t position = (size_t)panel_scroll;
  if (scroll_bar_press(panel_scrollbar(width,height),&panel_bar,x,y,hal.millis(),&position)) {
    panel_scroll = (int)position;
    return true;
  }
  for (int i=0; i<THEME_ROWS; ++i) if (control_contains(tile(i,width),x,y)) { choose_tile(i); return true; }
  if (control_contains(wallpaper_link(width),x,y)) linux_open_wallpaper();
  for (unsigned i=0; i<sizeof effects/sizeof effects[0]; ++i)
    if (control_contains(effect_row((int)i,width),x,y)) { choose_effect((int)i); return true; }
  for (int i=0; i<THEME_WIDGET_COUNT; ++i)
    if (control_contains(widget_row(i,width),x,y)) { choose_widget(i); return true; }
  return true;
}
bool theme_panel_key(unsigned key,bool reverse,int height) {
  int step;
  switch (key) {
  case KEY_TAB: step = reverse ? -1 : 1; break;
  case KEY_UP: step = panel_focus >= THEME_WALLPAPER ? -1 : -2; break;
  case KEY_DOWN: step = panel_focus >= THEME_WALLPAPER ? 1 :
                       panel_focus >= THEME_ROWS-2 ? THEME_WALLPAPER-panel_focus : 2; break;
  case KEY_LEFT: step = -1; break;
  case KEY_RIGHT: step = 1; break;
  case KEY_ENTER: case KEY_KP_ENTER: case KEY_SPACE:
    if (panel_focus == THEME_SAVE) { apply_panel(); return false; }
    if (panel_focus == THEME_CANCEL) return false;
    if (panel_focus == THEME_WALLPAPER) linux_open_wallpaper();
    else if (panel_focus >= THEME_WIDGETS_START) choose_widget(panel_focus-THEME_WIDGETS_START);
    else if (panel_focus >= THEME_EFFECTS) choose_effect(panel_focus-THEME_EFFECTS);
    else choose_tile(panel_focus);
    return true;
  case KEY_ESCAPE: return false;
  default: return true;
  }
  panel_focus = (panel_focus+THEME_ACTIONS+step)%THEME_ACTIONS;
  if (panel_focus>=THEME_CANCEL) { desktop_invalidate(); return true; }
  int top = panel_focus >= THEME_WIDGETS_START ? THEME_WIDGETS_Y+24+35*(panel_focus-THEME_WIDGETS_START) :
            panel_focus >= THEME_EFFECTS ? THEME_EFFECTS_Y+24+46*(panel_focus-THEME_EFFECTS) :
            panel_focus == THEME_WALLPAPER ? THEME_WALLPAPER_Y-4 :
            HEADER+26+(panel_focus/THEME_PRESET_COUNT)*THEME_SEC_STEP+((panel_focus%THEME_PRESET_COUNT)/2)*54;
  if (top < HEADER+panel_scroll) panel_scroll = top-HEADER;
  else if (top+54 > height-FOOTER+panel_scroll) panel_scroll = top+54+FOOTER-height;
  panel_scroll = panel_offset(panel_scroll,height);
  scroll_bar_show(&panel_bar,hal.millis());
  desktop_invalidate();
  return true;
}
void theme_panel_scroll(int lines,int height) {
  panel_scroll = panel_offset(panel_scroll+lines*32,height);
  scroll_bar_show(&panel_bar,hal.millis());
  desktop_invalidate();
}
bool theme_panel_motion(int y,int width,int height,bool down,bool visible) {
  if (!panel_bar.dragging) return false;
  if (!visible) {
    panel_bar.dragging = false;
    return false;
  }
  size_t position = (size_t)panel_scroll;
  if (scroll_bar_motion(panel_scrollbar(width,height),&panel_bar,y,down,hal.millis(),&position))
    panel_scroll = (int)position;
  desktop_invalidate();
  return true;
}
void theme_panel_tick(uint64_t now) { if (scroll_bar_tick(&panel_bar,now)) desktop_invalidate(); }
