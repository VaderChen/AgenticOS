#define _POSIX_C_SOURCE 200809L
#include "font.h"
#include "../graphics/pixels.h"
#include "../display/host-display.h"
#include "surface.h"
#include "../../kernel/richtext.h"
#include <fcntl.h>
#include <math.h>
#include <setjmp.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef FONT_MALLOC
#define FONT_MALLOC malloc
#define FONT_FREE free
#endif

/* STB 的部分點陣化步驟無法回報配置失敗。中止這個字形的繪製，
   由呼叫端回收仍存活的暫存配置，下一次重畫可重新嘗試。 */
typedef union FontBlock FontBlock;
union FontBlock {
  struct { FontBlock *prev, *next; } list;
  max_align_t alignment;
};
typedef struct {
  jmp_buf failed;
  FontBlock *first;
} FontScratch;

static void *scratch_alloc(size_t bytes, FontScratch *s) {
  if (!s) return FONT_MALLOC(bytes);
  FontBlock *b = bytes <= SIZE_MAX - sizeof(*b) ? FONT_MALLOC(sizeof(*b) + bytes) : NULL;
  if (!b) longjmp(s->failed, 1);
  b->list.prev = NULL;
  b->list.next = s->first;
  if (s->first) s->first->list.prev = b;
  s->first = b;
  return b + 1;
}
static void scratch_free(void *ptr, FontScratch *s) {
  if (!ptr) return;
  if (!s) { FONT_FREE(ptr); return; }
  FontBlock *b = (FontBlock *)ptr - 1;
  if (b->list.prev) b->list.prev->list.next = b->list.next;
  else s->first = b->list.next;
  if (b->list.next) b->list.next->list.prev = b->list.prev;
  FONT_FREE(b);
}
#define STBTT_malloc(n,u) scratch_alloc((n),(u))
#define STBTT_free(p,u) scratch_free((p),(u))
#define STB_TRUETYPE_IMPLEMENTATION
#include "../third_party/stb_truetype.h"

enum { SYSTEM_FACES=4, ANDROID_START=4, FACE_COUNT=8 };
static stbtt_fontinfo faces[FACE_COUNT];
static bool loaded[FACE_COUNT];
static unsigned nface;
enum GlyphState { EMPTY, MEASURED, BOUNDED, RASTERIZED };
typedef struct {
  unsigned cp, scale;
  uint8_t language, face, state;
  int x, y, w, h, advance, index;
  float em;
  unsigned char *alpha;
} Glyph;
enum { GLYPH_SETS = 256, GLYPH_WAYS = 4 };
static Glyph glyphs[GLYPH_SETS][GLYPH_WAYS];
static uint8_t next_slot[GLYPH_SETS];
static const unsigned char *map_font(const char *dir,const char *name,size_t *length) {
  char path[512];
  int n=snprintf(path,sizeof path,"%s/%s",dir,name);
  if (n<0 || (size_t)n>=sizeof path) return NULL;
  int fd=open(path,O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK);
  if (fd<0) return NULL;
  struct stat s;
  void *data=MAP_FAILED;
  if (!fstat(fd,&s) && S_ISREG(s.st_mode) && s.st_size>=1024 &&
      s.st_size<=32*1024*1024 && !(s.st_mode&022)) {
    *length=(size_t)s.st_size;
    data=mmap(NULL,*length,PROT_READ,MAP_PRIVATE,fd,0);
  }
  close(fd);
  return data==MAP_FAILED ? NULL:data;
}
static void load_regular(const char *dir,const char *name,unsigned slot) {
  size_t length=0;
  const unsigned char *data=map_font(dir,name,&length);
  if (!data) return;
  if (stbtt_InitFont(&faces[slot],data,0)) {
    loaded[slot]=true;
    ++nface;
  } else munmap((void *)data,length);
}
// 同一個字型合集中各語系的順序可能不同，以 PostScript 名稱辨識，三個字面只映射一次。
static void load_cjk(const char *dir) {
  static const char *const names[]={"NotoSansCJKtc-Regular","NotoSansCJKjp-Regular","NotoSansCJKkr-Regular"};
  size_t length=0;
  const unsigned char *data=map_font(dir,"NotoSansCJK-Regular.ttc",&length);
  if (!data) return;
  int count=stbtt_GetNumberOfFonts(data);
  unsigned before=nface;
  for (int i=0;i<count && count<=32;++i) {
    int offset=stbtt_GetFontOffsetForIndex(data,i);
    stbtt_fontinfo face={0};
    if (offset<0 || (size_t)offset>length-12 || !stbtt_InitFont(&face,data,offset)) continue;
    int bytes=0;
    const char *value=stbtt_GetFontNameString(&face,&bytes,3,1,0x409,6);
    if (!value || bytes<=0 || bytes>128 || bytes%2) continue;
    for (unsigned j=0;j<sizeof names/sizeof *names;++j) {
      unsigned slot=ANDROID_START+1+j;
      if (loaded[slot] || strlen(names[j])!=(size_t)bytes/2) continue;
      int k=0;
      while (k<bytes && !value[k] && value[k+1]==names[j][k/2]) k+=2;
      if (k!=bytes) continue;
      faces[slot]=face;
      loaded[slot]=true;
      ++nface;
    }
  }
  if (before==nface) munmap((void *)data,length);
}
int linux_font_load(const char *dir) {
  const char *names[]={"NotoSans-Regular.ttf","NotoSansTC-Regular.ttf",
                       "NotoSansJP-Regular.ttf","NotoSansKR-Regular.ttf"};
  nface=0;
  if (!strcmp(dir,"/usr/share/fonts/agenticos")) {
    const char *android="/usr/share/fonts/android";
    load_regular(android,"Roboto-Regular.ttf",ANDROID_START);
    load_cjk(android);
    if (nface) fprintf(stderr,"Android 共用字型 Roboto=%d TC=%d JP=%d KR=%d\n",
                      loaded[4],loaded[5],loaded[6],loaded[7]);
  }
  for (unsigned i=0;i<SYSTEM_FACES;++i) load_regular(dir,names[i],i);
  return (int)nface;
}
static Glyph *lookup(unsigned cp, unsigned zoom) {
  unsigned language = desktop_locale();
  unsigned set = (((cp * 2654435761u) >> 24) ^ (zoom * 127u)) % GLYPH_SETS;
  for (unsigned i = 0; i < GLYPH_WAYS; i++) {
    Glyph *g = &glyphs[set][i];
    if (g->state && g->cp == cp && g->scale == zoom && g->language == language)
      return g;
  }
  Glyph *g = &glyphs[set][next_slot[set]];
  next_slot[set] = (next_slot[set] + 1u) % GLYPH_WAYS;
  FONT_FREE(g->alpha);
  *g = (Glyph){.cp = cp, .scale = zoom, .language = language, .state = MEASURED};
  static const unsigned order[][4] = {
      {0, 1, 2, 3}, {0, 1, 2, 3}, {0, 2, 1, 3}, {0, 3, 1, 2}};
  if (language>=sizeof order/sizeof *order) language=0;
  for (unsigned i=0;i<FACE_COUNT;++i) {
    unsigned face_index=order[language][i%SYSTEM_FACES]+(i<SYSTEM_FACES ? ANDROID_START:0);
    if (!loaded[face_index])
      continue;
    const stbtt_fontinfo *face = &faces[face_index];
    int index = stbtt_FindGlyphIndex(face, (int)cp);
    if (!index)
      continue;
    int advance, lsb;
    stbtt_GetGlyphHMetrics(face, index, &advance, &lsb);
    g->face = face_index;
    g->index = index;
    g->em = stbtt_ScaleForMappingEmToPixels(face, (float)zoom);
    g->advance = (int)lroundf(advance * g->em);
    if (g->advance < 1)
      g->advance = 1;
    break;
  }
  return g;
}
void linux_font_release_bitmaps(void) {
  for (unsigned s = 0; s < GLYPH_SETS; s++) {
    for (unsigned i = 0; i < GLYPH_WAYS; i++) {
      Glyph *g = &glyphs[s][i];
      if (!g->alpha) continue;
      FONT_FREE(g->alpha);
      g->alpha = NULL;
      g->state = BOUNDED;
    }
  }
}
static unsigned font_percent = 100;
unsigned linux_font_percent(void) { return font_percent; }
void linux_font_set_percent(unsigned percent) {
  if (percent == font_percent) return;
  font_percent = percent;
  linux_font_release_bitmaps();
}
int linux_font_pixels(int nominal) { return (nominal * (int)font_percent + 50) / 100; }
int linux_font_size(unsigned cp, int pixels) { return lookup(cp, (unsigned)pixels)->advance; }
int linux_font_advance(unsigned cp) { return linux_font_size(cp, linux_font_pixels(15)); }
void linux_font_vertical_ink(int pixels,int baseline,int *top,int *bottom) {
  for (unsigned i=0;i<sizeof loaded/sizeof *loaded;++i) {
    if (!loaded[i]) continue;
    int left, low, right, high;
    const stbtt_fontinfo *face=&faces[i];
    stbtt_GetFontBoundingBox(face,&left,&low,&right,&high);
    float scale=stbtt_ScaleForMappingEmToPixels(face,(float)pixels);
    int ink_top=baseline+(int)floorf(-high*scale);
    int ink_bottom=baseline+(int)ceilf(-low*scale);
    if (ink_top<*top) *top=ink_top;
    if (ink_bottom>*bottom) *bottom=ink_bottom;
  }
}
static void measure_ink(Glyph *g) {
  if (g->state == MEASURED) {
    int right, bottom;
    stbtt_GetGlyphBitmapBox(&faces[g->face], g->index, g->em, g->em,
                            &g->x, &g->y, &right, &bottom);
    g->w = right - g->x;
    g->h = bottom - g->y;
    g->state = BOUNDED;
  }
}
int linux_font_pixel_ink(unsigned cp, int pixels, int *x, int *y, int *w, int *h) {
  Glyph *g = lookup(cp, (unsigned)pixels);
  if (!g->advance) return 0;
  measure_ink(g);
  *x = g->x; *y = g->y; *w = g->w; *h = g->h;
  return 1;
}
int linux_font_ink(unsigned cp, int scale, int *x, int *y, int *w, int *h) {
  if (!linux_font_pixel_ink(cp, linux_font_pixels(15)*scale, x, y, w, h)) return 0;
  *y += linux_font_pixels(13)*scale;
  return 1;
}
int linux_font_draw(int x, int y, unsigned cp, unsigned rgb, int scale) {
  return linux_font_paint(x, y+linux_font_pixels(13)*scale, cp, rgb, linux_font_pixels(15)*scale, 0);
}

static bool make_bitmap(Glyph *g, FontScratch *s) {
  /* s 屬於呼叫端，在 longjmp 後仍可安全走訪配置清單。 */
  if (setjmp(s->failed)) return false;
  stbtt_fontinfo face = faces[g->face];
  face.userdata = s;
  stbtt_MakeGlyphBitmap(&face, g->alpha, g->w, g->h, g->w, g->em, g->em, g->index);
  return true;
}
static bool rasterize(Glyph *g) {
  measure_ink(g);
  if (g->w && g->h) {
    g->alpha = FONT_MALLOC((size_t)g->w * g->h);
    if (!g->alpha) return false;
    FontScratch scratch;
    scratch.first = NULL;
    if (!make_bitmap(g, &scratch)) {
      while (scratch.first) scratch_free(scratch.first + 1, &scratch);
      FONT_FREE(g->alpha);
      g->alpha = NULL;
      return false;
    }
  }
  g->state = RASTERIZED;
  return true;
}
/* 呼叫端已裁切範圍，並處理需要重算的輪廓與影像圖層。 */
void linux_blend_glyph_span(uint32_t *pixels, const uint8_t *alpha, unsigned count,
                           uint32_t solid, unsigned previous, bool bold) {
  bool bar = solid >> 24 == 255;
  for (; count >= 4; count -= 4, pixels += 4, alpha += 4) {
    uint32_t coverage;
    __builtin_memcpy(&coverage, alpha, sizeof coverage);
    graphics_blend_glyph_four(pixels, coverage, bold ? (coverage << 8) | previous : 0, solid, bar);
    previous = coverage >> 24;
  }
}

/* 呼叫端已核對裁切及底圖，透明像素須保留完整的舊值。 */
void linux_blend_bitmap_pixels(uint32_t *pixels,const uint8_t *alpha,unsigned w,unsigned h,
                               unsigned stride,unsigned pitch,uint32_t solid) {
  const uint32_t lanes=0x00ff00ffu;
  const uint32_t output_mask=solid>>24 ? UINT32_MAX : 0xffffffu;
  for (unsigned y=0; y<h; ++y) {
    uint32_t *row=pixels+(size_t)y*stride;
    const uint8_t *mask=alpha+(size_t)y*pitch;
    for (unsigned x=0; x<w; ++x) {
      unsigned a=mask[x];
      if (!a) continue;
      if (a==255) {
        row[x]=solid;
        continue;
      }
      uint32_t old=row[x];
      uint32_t rb=(old&lanes)*(255-a)+(solid&lanes)*a;
      uint32_t ga=((old>>8)&lanes)*(255-a)+((solid>>8)&lanes)*a;
      row[x]=(graphics_blend_channels(rb)|(graphics_blend_channels(ga)<<8))&output_mask;
    }
  }
}

/* 固定欄寬的終端機不可讓比例字型越過下一格。寬字只收窄橫向筆畫，保留基線。 */
bool linux_font_cell(int x,int baseline,unsigned cp,unsigned rgb,int pixels,int width,bool bold) {
  Glyph *g=lookup(cp,(unsigned)pixels);
  if (!g->advance || (g->state!=RASTERIZED && !rasterize(g))) return false;
  int span=width-1-bold;
  if (!g->w || span<1) return true;
  if (g->w<=span) {
    int offset=(width-g->advance)/2+g->x;
    if (offset<0) offset=0;
    if (offset>span-g->w) offset=span-g->w;
    return linux_font_paint(x+offset-g->x,baseline,cp,rgb,pixels,bold ? RT_BOLD : 0);
  }
  uint8_t mask[64];
  if (span>(int)sizeof mask) return false;
  for (int j=0;j<g->h;j++) {
    const uint8_t *src=g->alpha+j*g->w;
    for (int i=0;i<span;i++) {
      unsigned sum=0;
      int end=(i+1)*g->w;
      for (int a=i*g->w;a<end;) {
        int b=(a/span+1)*span;
        if (b>end) b=end;
        sum+=(b-a)*src[a/span];
        a=b;
      }
      mask[i]=(sum+g->w/2)/g->w;
    }
    if (bold) linux_blend_bold_row(x,baseline+g->y+j,rgb,mask,span);
    else linux_blend_row(x,baseline+g->y+j,rgb,mask,span);
  }
  return true;
}

int linux_font_paint(int x, int baseline, unsigned cp, unsigned rgb, int pixels, unsigned style) {
  Glyph *g = lookup(cp, (unsigned)pixels);
  if (!g->advance)
    return 0;
  /* 捲動範圍外的段落只需要字寬，置中標籤也可以先量外框。 */
  if (g->state != RASTERIZED && !rasterize(g)) return 0;
  int left = x + g->x, top = baseline + g->y;
  if (!g->w) return 1;
  if (!(style & RT_ITALIC)) {
    /* 粗體先畫右移的筆畫，再疊上原遮罩，保留逐列混色的順序與捨入。 */
    bool bold = (style & RT_BOLD) != 0;
    bool painted = !bold && linux_host_fullscreen_supported()
        ? linux_try_blend_single_pass_bitmap(left, top, rgb, g->alpha, g->w, g->h, g->w)
        : linux_try_blend_bitmap(left + bold, top, rgb, g->alpha, g->w, g->h, g->w);
    if (painted) {
      if (bold && !linux_try_blend_bitmap(left, top, rgb, g->alpha, g->w, g->h, g->w)) {
        for (int row = 0; row < g->h; row++)
          linux_blend_row(left, top + row, rgb, g->alpha + row * g->w, g->w);
      }
      return 1;
    }
  }
  for (int row = 0; row < g->h; row++) {
    const uint8_t *alpha = g->alpha + row * g->w;
    int start = left - (style & RT_ITALIC ? (g->y + row)/5 : 0);
    if (style & RT_BOLD)
      linux_blend_bold_row(start, top + row, rgb, alpha, g->w);
    else
      linux_blend_row(start, top + row, rgb, alpha, g->w);
  }
  return 1;
}
