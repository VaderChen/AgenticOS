#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../kernel/richtext.c"

enum { W = 760, H = 480 };
static uint32_t pixels[W * H];
unsigned desktop_locale(void) {
    return 1;
}
void rect(int x, int y, int w, int h, unsigned color) {
    for (int j = max(0, y); j < min(y + h, H); j++)
        for (int i = max(0, x); i < min(x + w, W); i++)
            pixels[j * W + i] = color;
}
#ifdef AGENTICOS_LINUX
void linux_blend(int x, int y, unsigned fg, uint8_t a) {
    if (x < 0 || y < 0 || x >= W || y >= H)
        return;
    uint32_t *p = &pixels[y * W + x], bg = *p;
    *p = 0;
    for (int s = 0; s < 24; s += 8)
        *p |= ((((fg >> s & 255) * a + (bg >> s & 255) * (255 - a) + 127) / 255) << s);
}
bool linux_try_blend_bitmap(int x,int y,unsigned rgb,const uint8_t *alpha,int w,int h,int pitch) {
  (void)x; (void)y; (void)rgb; (void)alpha; (void)w; (void)h; (void)pitch;
  return false;
}
void linux_blend_row(int x, int y, unsigned rgb, const uint8_t *alpha, int count) {
    for (int i = 0; i < count; i++) if (alpha[i]) linux_blend(x+i, y, rgb, alpha[i]);
}
void linux_blend_bold_row(int x, int y, unsigned rgb, const uint8_t *alpha, int count) {
    linux_blend_row(x+1,y,rgb,alpha,count);
    linux_blend_row(x,y,rgb,alpha,count);
}
#endif
static void glyphs(Page *p, char *out, size_t cap) {
    *out = 0;
    for (int i = 0; i < p->count; i++)
        if (p->ops[i].cp)
            append_unicode(out, cap, p->ops[i].cp);
}
int main(int argc, char **argv) {
#ifdef AGENTICOS_LINUX
    assert(argc >= 2 && linux_font_load(argv[1]) >= 2);
#endif
    char raw[4096];
    Page *p = layout("**粗體** 與 `a*b`\n\n- 清單\n\n[來源](https://example.com)", 650, 1, RICH_BODY);
    glyphs(p, raw, sizeof raw);
    assert(!p->fallback && strstr(raw, "粗體") && strstr(raw, "a*b") && strstr(raw, "來源") &&
           !strstr(raw, "**"));
    int bold = 0, mono = 0;
    for (int i = 0; i < p->count; i++) {
        bold += !!(p->ops[i].style & RT_BOLD);
        mono += !!(p->ops[i].style & RT_CODE);
    }
    assert(bold == 2 && mono == 3);
    const char *sample =
        "## 二次方程式\n\n當 **a ≠ 0** 時，可用以下公式求根。\n\n\\[x = \\frac{-b \\pm \\sqrt{b^2 "
        "- 4ac}}{2a}\\]\n\n"
        "### 累加與平均\n\n- 行內分數 $\\frac{1}{2}$，以及上標 $x^2$ 和下標 $a_i$。\n"
        "- 前 $n$ 個正整數的和為\n\n$$\\sum_{i=1}^{n} i = \\frac{n(n+1)}{2}$$\n\n"
        "| 符號 | 意義 |\n|---|---|\n| $\\pi$ | 圓周率 |\n| $\\sqrt{x}$ | 平方根 |";
    p = layout(sample, 660, 1, RICH_BODY);
    glyphs(p, raw, sizeof raw);
    assert(!p->fallback && strstr(raw, "∑") && strstr(raw, "π") && !strstr(raw, "frac") &&
           !strstr(raw, "sqrt"));
    assert(p->height > 190 && p->height < H);
    MathBox f, s;
    assert(math_layout("\\frac{1}{2}", strlen("\\frac{1}{2}"), false, 16, &f, NULL));
    assert(math_layout("x^2", 3, false, 16, &s, NULL));
    assert(f.up + f.down > 20 && s.up > 13);
    p = layout("```tex\n\\[\\frac{1}{2}\\]\n```", 650, 1, RICH_BODY);
    glyphs(p, raw, sizeof raw);
    assert(strstr(raw, "\\[\\frac"));
    assert(!math_layout("\\frac{1}", 8, false, 16, &f, NULL));
    p = layout("x $$\\frac{1}{2", 120, 1, RICH_BODY);
    assert(p->height > 0);
    rect(0, 0, W, H, 0xfbfbfc);
    rich_draw(sample, 44, 25, 660, 0, H, 1, RICH_BODY, false);
    const char *sized = "一行文字與 \\(\\frac{1}{2}\\)\n\n第二段";
    int regular = rich_height(sized, 380, 1, RICH_BODY);
    assert(rich_height(sized,380,1,30) > regular);
    assert(rich_height(sized,380,1,RICH_BODY) == regular);
    if (argc > 2) {
        FILE *out = fopen(argv[2], "wb");
        assert(out);
        fprintf(out, "P6\n%d %d\n255\n", W, H);
        for (int i = 0; i < W * H; i++) {
            unsigned char rgb[] = {pixels[i] >> 16, pixels[i] >> 8, pixels[i]};
            assert(fwrite(rgb, 1, 3, out) == 3);
        }
        assert(!fclose(out));
    }
    puts("Markdown、公式基線、分式、程式碼與未完整串流通過");
    return 0;
}
