#define _GNU_SOURCE
#include "../kernel/messages.h"
#include "theme-runtime.h"
#include "collection.h"
#include "controls.h"
#include "font.h"
#include "host-display.h"
#include "graphics/client.h"
#include "graphics/pixels.h"
#include "monitor-view.h"
#include "strings.h"
#include "surface.h"
#include "wallpaper.h"
#include "webview/client.h"
#include "../kernel/input.h"
#include "../kernel/kernel.h"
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
#include "theme-presets.def"
#undef AOS_THEME
};
static const uint32_t palettes[THEME_PRESET_COUNT][THEME_COLOR_COUNT] = {
  [THEME_CLASSIC] = {
#define AOS_COLOR(name,property,classic,workbench,studio,midnight) [THEME_COLOR_##name]=0x##classic,
#define AOS_METRIC(...)
#include "theme.def"
#undef AOS_COLOR
  },
  [THEME_WORKBENCH] = {
#define AOS_COLOR(name,property,classic,workbench,studio,midnight) [THEME_COLOR_##name]=0x##workbench,
#include "theme.def"
#undef AOS_COLOR
  },
  [THEME_STUDIO] = {
#define AOS_COLOR(name,property,classic,workbench,studio,midnight) [THEME_COLOR_##name]=0x##studio,
#include "theme.def"
#undef AOS_COLOR
  },
  [THEME_MIDNIGHT] = {
#define AOS_COLOR(name,property,classic,workbench,studio,midnight) [THEME_COLOR_##name]=0x##midnight,
#include "theme.def"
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
#include "theme-widgets.def"
#undef AOS_WIDGET
};
static const enum ThemeWidget default_order[] = {
  THEME_WIDGET_CLOCK, THEME_WIDGET_NETWORK, THEME_WIDGET_DEVICE, THEME_WIDGET_AGENT,
  THEME_WIDGET_PLANS, THEME_WIDGET_RECENT, THEME_WIDGET_CLIPBOARD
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
  char requested_order[128];
  size_t used;
  char reply[256];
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

/* 直邊每列取樣相同。整塊交給遮罩混色，遇到保留圖層或輪廓時才逐列處理。 */
static void paint_shadow_side(int x,int y,int height,const uint8_t *alpha,bool mirror) {
  enum { WIDTH=GFX_THEME_SHADOW_SPREAD, ROWS=32 };
  uint8_t strip[ROWS*WIDTH];
  for (int i=0; i<WIDTH; ++i) strip[i]=alpha[mirror ? WIDTH-1-i : i];
  int first=0, end=WIDTH;
  while (first<end && !strip[first]) ++first;
  while (end>first && !strip[end-1]) --end;
  if (first==end) return;
  for (int row=1; row<ROWS && row<height; ++row) memcpy(strip+row*WIDTH,strip,WIDTH);
  for (int row=0; row<height; row+=ROWS) {
    int block=height-row < ROWS ? height-row : ROWS;
    if (!linux_try_blend_bitmap(x+first,y+row,0x080b18,strip+first,end-first,block,WIDTH))
      for (int i=0; i<block; ++i)
        linux_blend_row(x+first,y+row+i,0x080b18,strip+first,end-first);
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

void theme_window_shadow(int x,int y,int w,int h,int radius,bool moving) {
  if (!theme_effect(THEME_SHADOW) || w < 3 || h < 3) return;
  enum { SPREAD=GFX_THEME_SHADOW_SPREAD, OFFSET=2 };
  if (radius > w/2) radius = w/2;
  if (radius > h/2) radius = h/2;
  if (radius > GFX_THEME_SHADOW_RADIUS) radius = GFX_THEME_SHADOW_RADIUS;
  const uint8_t *mask = shadow_mask((unsigned)radius,moving);
  bool batch = linux_host_fullscreen_supported();
  int side = radius+SPREAD+1;
  struct ShadowRow cached_row = {0};
  linux_protect_retained_rect(x-SPREAD,y-SPREAD+OFFSET,w+2*SPREAD,h+2*SPREAD);
  for (int row=-SPREAD+OFFSET; row<h+SPREAD+OFFSET; ++row) {
    if (batch && row==radius+OFFSET && row<h-radius) {
      int straight=h-radius-row;
      const uint8_t *alpha=mask+(side-1)*side;
      paint_shadow_side(x-SPREAD,y+row,straight,alpha,false);
      paint_shadow_side(x+w,y+row,straight,alpha,true);
      row+=straight-1;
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
  desktop_message_publish(DESKTOP_WIDGET_CHANGED,THEME_WIDGETS_DEFAULT);
}
void theme_hide_widget(enum ThemeWidget widget) {
  unsigned flags = theme.widgets_pending ? theme.requested_widgets : theme.widgets;
  theme.requested_widgets = flags & ~(1u << widget);
  theme.widgets_pending = true;
  desktop_invalidate();
}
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
    if (!*widgets_field || *end || parsed > THEME_WIDGETS_DEFAULT) return false;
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
    if (!theme.has_order || memcmp(theme.order,parsed,sizeof parsed)) changed_widgets = THEME_WIDGETS_DEFAULT;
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
static uint32_t wallpaper_art[ART_HEIGHT][ART_WIDTH];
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
    {"games.go",IC_BOARD,0x347a63}, {"games.gomoku",IC_GOMOKU,0x355f91},
    {"games.minesweeper",IC_MINE,0x9b4f3c}, {"media.h3-video",IC_FILM,0x7756a6},
    {"media.player",IC_PLAY,0x2e686d}, {"office.mail",IC_MAIL,0x315fa0},
    {"office.calendar",IC_CALENDAR,0x368878}, {"utilities.weather",IC_WEATHER,0x497fa4},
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
#include "graphics/shaders/theme-wallpaper.inc"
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
static unsigned wallpaper_interval(void) { return wallpaper_hardware ? 84 : 125; }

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
void theme_wallpaper_poll(uint64_t now) {
  if (!wallpaper_due || now < wallpaper_due) return;
  wallpaper_phase = (unsigned)((wallpaper_phase+now-wallpaper_previous)%THEME_WALLPAPER_PERIOD);
  wallpaper_previous = now;
  wallpaper_due = now+wallpaper_interval();
  desktop_invalidate();
}
static void theme_wallpaper_render(void) {
  const enum ThemePreset id = theme_assets();
  if (wallpaper_style == id && wallpaper_cached_phase == wallpaper_phase) return;
  const struct ThemeAssets art = theme_assets_spec(id);
  linux_image_detach(&wallpaper_art[0][0]);
  wallpaper_revision = 0;
  wallpaper_style = id;
  wallpaper_cached_phase = wallpaper_phase;
  const uint32_t *gpu = graphics_theme_wallpaper(id,wallpaper_phase,art.ground,art.horizon,art.light);
  wallpaper_hardware = gpu != NULL;
  if (gpu) {
    memcpy(wallpaper_art,gpu,sizeof wallpaper_art);
    return;
  }
  const float phase = (float)wallpaper_phase*(6.28318530718f/THEME_WALLPAPER_PERIOD);
  const float wave = sinf(phase), cross = sinf(phase+1.57079632679f);
  for (int row=0; row<ART_HEIGHT; ++row)
    for (int col=0; col<ART_WIDTH; ++col)
      wallpaper_art[row][col] = themeWallpaper((float)col/(ART_WIDTH-1),(float)row/(ART_HEIGHT-1),
                                               id,wave,cross,art.ground,art.horizon,art.light);
}
void theme_wallpaper_preview(int x,int y,int width,int height) {
  theme_wallpaper_render();
  linux_image_blit_scaled(x,y,width,height,&wallpaper_art[0][0],ART_WIDTH,ART_HEIGHT);
  linux_image_keep_revision(&wallpaper_art[0][0],&wallpaper_revision);
}
void theme_background(int width,int height) {
  theme_wallpaper_preview(0,0,width,height);
}

enum { THEME_SECTIONS=3, THEME_ROWS=THEME_SECTIONS*THEME_PRESET_COUNT,
       THEME_WALLPAPER=THEME_ROWS, THEME_EFFECTS=THEME_WALLPAPER+1,
       THEME_WIDGETS_START=THEME_EFFECTS+(int)(sizeof effects/sizeof effects[0]),
       THEME_ACTIONS=THEME_WIDGETS_START+THEME_WIDGET_COUNT,
       THEME_SEC_STEP=142, THEME_WALLPAPER_Y=46+THEME_SECTIONS*THEME_SEC_STEP-6,
       THEME_EFFECTS_Y=THEME_WALLPAPER_Y+54,
       THEME_WIDGETS_Y=THEME_EFFECTS_Y+148,
       THEME_CONTENT=THEME_WIDGETS_Y+42+THEME_WIDGET_COUNT*35+34 };
static int panel_focus, panel_scroll;
static struct ScrollBarInput panel_bar;

void theme_panel_open(void) { panel_focus = 0; panel_scroll = 0; panel_bar = (struct ScrollBarInput){0}; }
static int scroll_limit(int height) { return height < THEME_CONTENT ? THEME_CONTENT-height : 0; }
static int panel_offset(int value,int height) {
  int limit = scroll_limit(height);
  return value < 0 ? 0 : value > limit ? limit : value;
}
static struct ScrollBar panel_scrollbar(int width,int height) {
  return scroll_bar((struct ControlRect){width-12,46,10,height-52},
      THEME_CONTENT,(size_t)height,(size_t)panel_scroll);
}
static struct ControlRect tile(int index,int width) {
  int section = index/THEME_PRESET_COUNT, item = index%THEME_PRESET_COUNT;
  int col = item%2, row = item/2;
  int w = (width-47)/2;
  return (struct ControlRect){16+(w+7)*col,72+section*THEME_SEC_STEP+row*54-panel_scroll,w,48};
}
static struct ControlRect wallpaper_link(int width) {
  return (struct ControlRect){16,THEME_WALLPAPER_Y-panel_scroll,width-34,36};
}
static struct ControlRect effect_row(int i,int width) {
  return (struct ControlRect){16,THEME_EFFECTS_Y+28+i*35-panel_scroll,width-34,32};
}
static struct ControlRect widget_row(int i,int width) {
  return (struct ControlRect){16,THEME_WIDGETS_Y+28+i*35-panel_scroll,width-34,32};
}

static void preview_desktop(enum ThemePreset id,int x,int y) {
  const struct ThemeAssets assets = theme_assets_spec(id);
  const unsigned panel = theme_palette(id,THEME_COLOR_PAPER);
  const unsigned badge = theme_palette(id,THEME_COLOR_ACCENT);
  const unsigned line = theme_palette(id,THEME_COLOR_LINE);
  rounded(x,y,50,22,3,assets.horizon);
  switch (assets.layout) {
  case THEME_DESKTOP_CLASSIC:
    rounded(x+11,y+3,25,13,2,panel);
    for (int r=0; r<3; ++r) rect(x+3,y+3+4*r,5,3,panel);
    for (int r=0; r<2; ++r) rounded(x+38,y+3+6*r,9,5,1,panel);
    rounded(x+14,y+18,22,3,1,panel);
    break;
  case THEME_DESKTOP_WORKBENCH:
    rect(x+2,y+18,46,3,panel);
    rounded(x+3,y+3,10,13,1,panel);
    rounded(x+15,y+3,19,13,2,panel);
    rect(x+17,y+5,7,2,badge);
    rounded(x+36,y+3,11,13,2,line);
    break;
  case THEME_DESKTOP_STUDIO:
    rounded(x+3,y+3,9,13,2,panel);
    rounded(x+14,y+3,22,9,2,panel);
    rect(x+16,y+14,4,2,badge);
    rect(x+22,y+14,4,2,assets.ground);
    rect(x+28,y+14,4,2,assets.horizon);
    rounded(x+38,y+3,9,13,2,panel);
    rounded(x+16,y+18,18,3,1,panel);
    break;
  case THEME_DESKTOP_NEXUS:
    rect(x+3,y+2,40,3,line);
    rect(x+3,y+7,9,12,panel);
    rounded(x+22,y+10,6,6,3,badge);
    rect(x+15,y+12,7,1,line);
    rect(x+28,y+12,7,1,line);
    rect(x+35,y+7,8,12,panel);
    rounded(x+45,y+3,3,16,1,badge);
    break;
  case THEME_DESKTOP_COMPACT:
    break;
  }
}

void theme_panel_draw(int width,int height,bool focused) {
  static const unsigned heads[] = {T_theme_presets,T_theme_drawing,T_theme_assets};
  panel_scroll = panel_offset(panel_scroll,height);
  for (int row=0; row<THEME_SECTIONS; ++row) {
    int top = row*THEME_SEC_STEP+46-panel_scroll;
    int card_height = row == 2 ? 182 : 136;
    if (top+card_height <= 39 || top >= height) continue;
    control_card(10,top,width-22,card_height);
    label(19,top+8,tr(heads[row]),row==0 ? INK : DIM,1,width-20);
    for (enum ThemePreset id=THEME_CLASSIC; id<THEME_PRESET_COUNT; ++id) {
      int index = row*THEME_PRESET_COUNT+id;
      struct ControlRect cell = tile(index,width);
      bool selected = row==0 ? id==theme.drawing && id==theme.assets : id==(row==1 ? theme.drawing : theme.assets);
      if (focused && panel_focus==index) control_focus_outline(cell);
      control_row(cell.x,cell.y,cell.w,cell.h,selected);
      if (row == 0) preview_desktop(id,cell.x+8,cell.y+3);
      else {
        for (int i=0; i<3; ++i) {
          if (row==2) {
            static const enum Icon icons[] = {IC_FOLDER,IC_PLAY,IC_PAINT};
            static const unsigned colors[] = {0x385f8d,0x367477,0x92536d};
            asset_icon(id,cell.x+8+i*21,cell.y+4,18,icons[i],colors[i]);
          } else {
            static const enum ThemeColor roles[] = {THEME_COLOR_BG,THEME_COLOR_ACCENT,THEME_COLOR_INK};
            rounded(cell.x+9+i*15,cell.y+7,12,12,4,theme_palette(id,roles[i]));
          }
        }
      }
      if (selected) linux_icon(IC_CHECK,cell.x+cell.w-24,cell.y+5,17,ACCENT,0);
      row_label(cell.x+8,cell.y+21,cell.w-16,26,tr(theme_preset_title(id)),INK,1,false);
    }
  }
  struct ControlRect link = wallpaper_link(width);
  if (link.y+link.h >= 43 && link.y < height) {
    control_action(link.x,link.y,link.w,IC_IMAGE,tr(T_wallpaper_title),false);
    if (focused && panel_focus == THEME_WALLPAPER) control_focus_outline(link);
  }
  int top = THEME_EFFECTS_Y-panel_scroll;
  if (top+140 > 43 && top < height) {
    control_card(10,top,width-22,140);
    label(19,top+8,tr(T_theme_effects),DIM,1,width-20);
    for (unsigned i=0; i<sizeof effects/sizeof effects[0]; ++i)
      control_switch_row(effect_row((int)i,width),tr(effects[i].title),
                         ((theme.effects_pending ? theme.requested_effects : theme.effects) & effects[i].bit) != 0,
                         focused && panel_focus == THEME_EFFECTS+(int)i);
  }
  int wtop = THEME_WIDGETS_Y-panel_scroll;
  int wcard_h = 36+THEME_WIDGET_COUNT*35;
  if (wtop+wcard_h > 43 && wtop < height) {
    control_card(10,wtop,width-22,wcard_h);
    label(19,wtop+8,tr(T_theme_widgets),DIM,1,width-20);
    unsigned shown = theme.widgets_pending ? theme.requested_widgets : theme.widgets;
    for (int i=0; i<THEME_WIDGET_COUNT; ++i)
      control_switch_row(widget_row(i,width),tr(widgets[i].title),
                         (shown & (1u << i)) != 0,
                         focused && panel_focus == THEME_WIDGETS_START+i);
  }
  int status_y = THEME_WIDGETS_Y+wcard_h+8-panel_scroll;
  if (theme.worker > 0 || theme.error) {
    if (theme.worker > 0) linux_activity(17,status_y,ACCENT);
    label(theme.worker > 0 ? 44 : 17,status_y+2,tr(theme.error ? T_theme_save_error : T_monitor_loading),DIM,1,width-12);
  }
  rect(0,0,width,43,BG);
  control_detail_title(16,width-12,tr(T_theme_title),T_back);
  scroll_bar_draw(panel_scrollbar(width,height),&panel_bar);
}

static void choose_tile(int index) {
  panel_focus = index;
  request_style((enum ThemeCommand)(THEME_APPLY+index/THEME_PRESET_COUNT),
                (enum ThemePreset)(index%THEME_PRESET_COUNT));
}
static void choose_effect(int index) {
  panel_focus = THEME_EFFECTS+index;
  unsigned flags = theme.effects_pending ? theme.requested_effects : theme.effects;
  unsigned bit = effects[index].bit;
  flags ^= bit;
  if (bit == THEME_GLASS && (flags & THEME_GLASS)) flags |= THEME_TRANSLUCENCY;
  if (bit == THEME_TRANSLUCENCY && !(flags & THEME_TRANSLUCENCY)) flags &= ~THEME_GLASS;
  theme.requested_effects = flags;
  theme.effects_pending = true;
  desktop_invalidate();
}
static void choose_widget(int index) {
  panel_focus = THEME_WIDGETS_START+index;
  unsigned flags = theme.widgets_pending ? theme.requested_widgets : theme.widgets;
  flags ^= 1u << index;
  theme.requested_widgets = flags;
  theme.widgets_pending = true;
  desktop_invalidate();
}
bool theme_panel_tap(int x,int y,int width,int height) {
  if (y < 43) return !control_contains(control_detail_back(16),x,y);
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
    if (panel_focus == THEME_WALLPAPER) linux_open_wallpaper();
    else if (panel_focus >= THEME_WIDGETS_START) choose_widget(panel_focus-THEME_WIDGETS_START);
    else if (panel_focus >= THEME_EFFECTS) choose_effect(panel_focus-THEME_EFFECTS);
    else choose_tile(panel_focus);
    return true;
  case KEY_ESCAPE: return false;
  default: return true;
  }
  panel_focus = (panel_focus+THEME_ACTIONS+step)%THEME_ACTIONS;
  int top = panel_focus >= THEME_WIDGETS_START ? THEME_WIDGETS_Y+24+35*(panel_focus-THEME_WIDGETS_START) :
            panel_focus >= THEME_EFFECTS ? THEME_EFFECTS_Y+24+35*(panel_focus-THEME_EFFECTS) :
            panel_focus == THEME_WALLPAPER ? THEME_WALLPAPER_Y-4 :
            68+(panel_focus/THEME_PRESET_COUNT)*THEME_SEC_STEP+((panel_focus%THEME_PRESET_COUNT)/2)*54;
  if (top < 43+panel_scroll) panel_scroll = top-43;
  else if (top+60 > height+panel_scroll) panel_scroll = top+60-height;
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
