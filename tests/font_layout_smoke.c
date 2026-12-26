/* 用系統的四種 Noto 字型核對排版、按需點陣化及跨語系快取。 */
#define _POSIX_C_SOURCE 200809L
#undef NDEBUG
#include <assert.h>
#include <stdlib.h>
#include <string.h>
static unsigned allocations, live, fail_at, checked_failures;
static void *font_alloc(size_t bytes) {
    allocations++;
    if (allocations == fail_at) return NULL;
    void *block = malloc(bytes);
    if (block) { live++; memset(block, 0xcd, bytes); }
    return block;
}
static void font_free(void *block) {
    if (block) { assert(live); live--; free(block); }
}
#define FONT_MALLOC font_alloc
#define FONT_FREE font_free
#include "../linux/ui/font.c"

enum { WIDTH = 160, HEIGHT = 160 };
static unsigned lang;
static unsigned single_pass_attempts;
static uint32_t surface[HEIGHT][WIDTH];
unsigned desktop_locale(void) { return lang; }
bool linux_host_fullscreen_supported(void) { return lang != 0; }
void linux_blend(int x, int y, unsigned rgb, uint8_t alpha) {
    assert(x >= 0 && x < WIDTH && y >= 0 && y < HEIGHT && rgb == 0x182736);
    surface[y][x] = surface[y][x] * 257u + alpha;
}
bool linux_try_blend_bitmap(int x,int y,unsigned rgb,const uint8_t *alpha,int w,int h,int pitch) {
  /* 讓位移一像素的粗體兩次混色遇到不同的可用區域。 */
  if (!lang || (lang == 2 && (x & 1))) return false;
  for (int row=0; row<h; ++row)
    for (int col=0; col<w; ++col)
      if (alpha[row*pitch+col]) linux_blend(x+col,y+row,rgb,alpha[row*pitch+col]);
  return true;
}
bool linux_try_blend_single_pass_bitmap(int x,int y,unsigned rgb,const uint8_t *alpha,int w,int h,int pitch) {
    ++single_pass_attempts;
    return linux_try_blend_bitmap(x,y,rgb,alpha,w,h,pitch);
}
void linux_blend_row(int x, int y, unsigned rgb, const uint8_t *alpha, int count) {
    for (int i = 0; i < count; i++) if (alpha[i]) linux_blend(x+i, y, rgb, alpha[i]);
}
void linux_blend_bold_row(int x, int y, unsigned rgb, const uint8_t *alpha, int count) {
    linux_blend_row(x+1,y,rgb,alpha,count);
    linux_blend_row(x,y,rgb,alpha,count);
}
static void check_glyph(unsigned cp, int scale) {
    int order[] = {0, lang <= 1 ? 1 : (int)lang, 1, 2, 3};
    const stbtt_fontinfo *face = NULL;
    int index = 0;
    for (unsigned i = 0; i < sizeof order / sizeof *order && !index; i++) {
        face = &faces[order[i]];
        index = stbtt_FindGlyphIndex(face, (int)cp);
    }
    int x, y, w, h;
    if (!index) {
        assert(!linux_font_size(cp, 15*scale));
        assert(!linux_font_ink(cp, scale, &x, &y, &w, &h));
        assert(!linux_font_draw(5, 10, cp, 0x182736, scale));
        return;
    }
    float em = stbtt_ScaleForMappingEmToPixels(face, 15.0f * scale);
    int advance, lsb, left, top, ww, hh;
    stbtt_GetGlyphHMetrics(face, index, &advance, &lsb);
    int expected = (int)lroundf(advance * em);
    unsigned char *alpha = stbtt_GetGlyphBitmap(face, em, em, index, &ww, &hh, &left, &top);
    assert(alpha || !ww || !hh);
    unsigned before = allocations;
    assert(linux_font_size(cp, 15*scale) == (expected > 0 ? expected : 1));
    assert(linux_font_ink(cp, scale, &x, &y, &w, &h));
    assert(x == left && y == top+13*scale && w == ww && h == hh);
    assert(allocations == before);
    const unsigned styles[] = {0, RT_ITALIC, RT_BOLD, RT_BOLD | RT_ITALIC};
    for (unsigned i = 0; i < sizeof styles / sizeof *styles; i++) {
        unsigned attempts = single_pass_attempts;
        memset(surface, 0, sizeof surface);
        assert(linux_font_paint(10, 40, cp, 0x182736, 15*scale, styles[i]));
        assert(single_pass_attempts - attempts == (lang != 0 && styles[i] == 0 && ww > 0));
        static uint32_t reference[HEIGHT][WIDTH];
        memset(reference, 0, sizeof reference);
        for (int row = 0; row < hh; row++) for (int col = 0; col < ww; col++) {
            unsigned char a = alpha[row*ww+col];
            if (!a) continue;
            int px = 10+left+col - (styles[i]&RT_ITALIC ? (top+row)/5 : 0);
            int py = 40+top+row;
            reference[py][px] = reference[py][px]*257u+a;
            if (styles[i]&RT_BOLD) reference[py][px+1] = reference[py][px+1]*257u+a;
        }
        assert(!memcmp(surface, reference, sizeof surface));
        unsigned drawn = allocations;
        assert(linux_font_size(cp, 15*scale) > 0);
        assert(linux_font_ink(cp, scale, &x, &y, &w, &h));
        assert(allocations == drawn);
    }
    stbtt_FreeBitmap(alpha, NULL);
}

static void fail_each_allocation(unsigned cp, int scale) {
    int size = 15 * scale, x, y, w, h;
    if (!linux_font_ink(cp, scale, &x, &y, &w, &h) || !w || !h) return;
    assert(w+2 <= WIDTH && h+2 <= HEIGHT);
    if (scale == 8) assert(w > 64);  /* 大字形會配置額外的掃描列。 */
    int left = 1-x, baseline = 1-(y-13*scale);
    linux_font_release_bitmaps();
    assert(!live);
    memset(surface, 0, sizeof surface);
    unsigned start = allocations;
    assert(linux_font_paint(left, baseline, cp, 0x182736, size, 0));
    unsigned count = allocations - start;
    assert(count > 2);
    static uint32_t expected[HEIGHT][WIDTH], empty[HEIGHT][WIDTH];
    memcpy(expected, surface, sizeof surface);
    assert(memcmp(expected, empty, sizeof surface));
    for (unsigned i = 1; i <= count; i++) {
        linux_font_release_bitmaps();
        assert(!live);
        memset(surface, 0, sizeof surface);
        fail_at = allocations + i;
        assert(!linux_font_paint(left, baseline, cp, 0x182736, size, 0));
        assert(allocations == fail_at && !live && !memcmp(surface, empty, sizeof surface));
        Glyph *g = lookup(cp, size);
        assert(g->state == BOUNDED && !g->alpha);
        fail_at = 0;
        assert(linux_font_paint(left, baseline, cp, 0x182736, size, 0));
        assert(!memcmp(surface, expected, sizeof surface));
        ++checked_failures;
    }
    linux_font_release_bitmaps();
    assert(!live);
}
int main(int argc, char **argv) {
    assert(argc == 2 && linux_font_load(argv[1]) == 4);
    unsigned chars[] = {'A', 'M', ' ', 0xe9, 0x4e2d, 0x9aa8, 0x3042, 0xd55c, 0x2211, 0x10ffff};
    for (lang = 0; lang < 4; lang++)
        for (unsigned i = 0; i < sizeof chars/sizeof *chars; i++)
            for (int scale = 1; scale <= 2; scale++) {
                check_glyph(chars[i], scale);
                fail_each_allocation(chars[i], scale);
            }
    lang = 1;
    fail_each_allocation(0x9aa8, 8);
    check_glyph(0x4e2d, 1);
    linux_font_release_bitmaps();
    linux_font_release_bitmaps();
    for (unsigned s = 0; s < GLYPH_SETS; s++)
        for (unsigned i = 0; i < GLYPH_WAYS; i++) assert(!glyphs[s][i].alpha);
    check_glyph(0x4e2d, 1);
    linux_font_release_bitmaps();
    assert(!live);
    printf("四語字寬、外框、可見像素、樣式、缺字、關屏後重畫與 %u 次配置失敗回復通過\n", checked_failures);
}
