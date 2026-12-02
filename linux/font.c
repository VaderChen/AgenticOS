#define _POSIX_C_SOURCE 200809L
#include "font.h"
#include "surface.h"
#include "../kernel/richtext.h"
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#define STB_TRUETYPE_IMPLEMENTATION
#include "third_party/stb_truetype.h"

static stbtt_fontinfo faces[4];
static bool loaded[4];
static unsigned nface;
typedef struct {
  unsigned cp, scale, language;
  int x, y, w, h, advance;
  unsigned char *alpha;
  int ready;
} Glyph;
static Glyph glyphs[1024];
int linux_font_load(const char *dir) {
  const char *names[] = {"NotoSans-Regular.ttf", "NotoSansTC-Regular.ttf",
                         "NotoSansJP-Regular.ttf", "NotoSansKR-Regular.ttf"};
  nface = 0;
  for (size_t i = 0; i < sizeof(names) / sizeof(*names); i++) {
    char file[512];
    snprintf(file, sizeof file, "%s/%s", dir, names[i]);
    int fd = open(file, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    struct stat s;
    if (fd < 0)
      continue;
    if (fstat(fd, &s) || !S_ISREG(s.st_mode) || s.st_size < 1024 ||
        s.st_size > 32 * 1024 * 1024 || (s.st_mode & 022)) {
      close(fd);
      continue;
    }
    const void *data = mmap(NULL, s.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (data == MAP_FAILED)
      continue;
    if (!stbtt_InitFont(&faces[i], data, 0)) {
      munmap((void *)data, s.st_size);
      continue;
    }
    loaded[i] = true;
    nface++;
  }
  return (int)nface;
}
static Glyph *lookup(unsigned cp, unsigned zoom) {
  Glyph *g = &glyphs[((cp * 2654435761u) ^ (zoom * 127u)) % 1024];
  unsigned language = desktop_locale();
  if (g->ready && g->cp == cp && g->scale == zoom && g->language == language)
    return g;
  free(g->alpha);
  *g = (Glyph){.cp = cp, .scale = zoom, .language = language, .ready = 1};
  static const unsigned order[][4] = {
      {0, 1, 2, 3}, {0, 1, 2, 3}, {0, 2, 1, 3}, {0, 3, 1, 2}};
  for (unsigned i = 0; i < 4; i++) {
    unsigned face_index = order[language][i];
    if (!loaded[face_index])
      continue;
    const stbtt_fontinfo *face = &faces[face_index];
    int index = stbtt_FindGlyphIndex(face, (int)cp);
    if (!index)
      continue;
    int advance, lsb;
    stbtt_GetGlyphHMetrics(face, index, &advance, &lsb);
    float em = stbtt_ScaleForMappingEmToPixels(face, (float)zoom);
    g->advance = (int)lroundf(advance * em);
    if (g->advance < 1)
      g->advance = 1;
    g->alpha =
        stbtt_GetGlyphBitmap(face, em, em, index, &g->w, &g->h, &g->x, &g->y);
    break;
  }
  return g;
}
int linux_font_size(unsigned cp, int pixels) { return lookup(cp, (unsigned)pixels)->advance; }
int linux_font_advance(unsigned cp) { return linux_font_size(cp, 15); }
int linux_font_ink(unsigned cp, int scale, int *x, int *y, int *w, int *h) {
  Glyph *g = lookup(cp, (unsigned)(15 * scale));
  if (!g->advance) return 0;
  *x = g->x; *y = 13 * scale + g->y; *w = g->w; *h = g->h;
  return 1;
}
int linux_font_draw(int x, int y, unsigned cp, unsigned rgb, int scale) {
  return linux_font_paint(x, y+13*scale, cp, rgb, 15*scale, 0);
}
int linux_font_paint(int x, int baseline, unsigned cp, unsigned rgb, int pixels, unsigned style) {
  Glyph *g = lookup(cp, (unsigned)pixels);
  if (!g->advance)
    return 0;
  int left = x + g->x, top = baseline + g->y;
  for (int row = 0; row < g->h; row++)
    for (int col = 0; col < g->w; col++) {
      unsigned char alpha = g->alpha[row * g->w + col];
      if (alpha) {
        int shift = style & RT_ITALIC ? -(g->y + row)/5 : 0;
        linux_blend(left + col + shift, top + row, rgb, alpha);
        if (style & RT_BOLD) linux_blend(left + col + shift + 1, top + row, rgb, alpha);
      }
    }
  return 1;
}
