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
bool linux_host_fullscreen_supported(void) { return false; }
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
bool linux_try_blend_single_pass_bitmap(int x,int y,unsigned rgb,const uint8_t *alpha,int w,int h,int pitch) {
  return linux_try_blend_bitmap(x,y,rgb,alpha,w,h,pitch);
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
static void check_same_layout(const Page *cached, const Page *fresh) {
    assert(fresh != cached && fresh->height == cached->height && fresh->count == cached->count &&
           fresh->fallback == cached->fallback);
    for (int j = 0; j < fresh->count; ++j) {
        const Op *a = &cached->ops[j], *b = &fresh->ops[j];
        assert(a->x == b->x && a->y == b->y && a->w == b->w && a->h == b->h &&
               a->cp == b->cp && a->size == b->size && a->style == b->style && a->shade == b->shade);
        int group = j / OPS_PER_GROUP;
        if (cached->block_id && group < cached->count / OPS_PER_GROUP) {
            assert(cached->bounds[group].top <= b->y - b->size);
            assert(cached->bounds[group].bottom >= b->y + max(b->h, b->size));
        }
    }
}
static void check_streamed_layout(void) {
    const char *samples[] = {
        "第一段。\n\n第二段。\n\nA plain sentence!\nStill the same paragraph.\n\nThird",
        "> test **word** wrapping in quoted paragraphs.\n\n是否適用。後續驗證，請確認。\n\n~~~sh\n  x\n\ny\n~~~",
        "Opening.\n\nwww.example.com\n\n[來源][id]\n\n[id]: https://example.com",
        "Intro\n\n- loose item\n\n  continuation\n- **bold**\n\n後記",
        "Intro\n\n標題\n===\n\n| A | B |\n|---|---|\n| a | b |",
        "\n\nMixed 42.\n\n逗點，\n後段。\n\n`code` and $x^2$",
        "    indented\n\n    still code\n\n一般段落",
        "[forward]\n\nParagraph.\n\n[forward]: https://example.com",
        "Before\n\n```tex\n\\[a+b\\]\n\n```\n\n尾端",
    };
    char stream[256];
    for (unsigned i = 0; i < sizeof samples / sizeof *samples; ++i) {
        unsigned n = 0;
        while (samples[i][n]) {
            do { stream[n] = samples[i][n]; ++n; } while (((unsigned char)samples[i][n] & 0xc0) == 0x80);
            stream[n] = 0;
            Page *cached = prepare(stream, 80, 1, RICH_BODY, n, i + 1);
            assert(prepare(stream, 80, 1, RICH_BODY, n, i + 1) == cached);
            Page *fresh = layout(stream, 80, 1, RICH_BODY);
            check_same_layout(cached, fresh);
            if (i == 0 && n == strlen(samples[i])) assert(cached->prefix_ops && cached->prefix_height > 0);
        }
        for (int j = 0; j < 5; ++j) {
            int width = 100 + (j % 2) * 60, font = RICH_BODY + j;
            int saved = rich_render(stream, n, i + 1, 9, -30, width, 20, 100, j % 2, font, true);
            assert(saved == rich_height(stream, width, j % 2, font));
        }
    }
}
#ifdef AGENTICOS_LINUX
static void check_formatted_history(void) {
    char document[2048] = "";
    const char *chunks[] = {
        "## 測試\n\n> **前言**與 [未定義][id]。\n\n",
        "- [x] 第一項\n- 第二項", "\n\n  接續同一項。\n\n",
        "| A | B |\n|---|---|\n| 內容 | $x^2$ |\n\n",
        "```tex\n\\[a+b\\]\n```\n\n尾端", "\r", "\n\r\n",
        "[id]: https://example.com\n\n", "[id] 與 `程式碼`。"
    };
    for (unsigned i = 0; i < sizeof chunks / sizeof chunks[0]; ++i) {
        strcat(document, chunks[i]);
        Page *cached = prepare(document, 137, 1, 18, (unsigned)strlen(document), 707);
        Page *fresh = layout(document, 137, 1, 18);
        check_same_layout(cached, fresh);
        if (i == 3) assert(formatted_prefix.record_bytes && saved_op_count > 0);
        if (i >= 7) assert(!formatted_prefix.record_bytes);
    }
    /* 捨棄舊頁後在相同位址寫入另一則訊息，再更動字級與欄寬。 */
    for (int i = 0; i < 5; ++i) layout(document, 70+i, 0, 15);
    strcpy(document, "## 新訊息\n\n> 區塊\n\n尾");
    for (int i = 0; i < 5; ++i) {
        strcat(document, "。");
        int width = i < 2 ? 105 : 90, font = i < 3 ? 16 : 22;
        Page *cached = prepare(document, width, 1, font, (unsigned)strlen(document), 708);
        check_same_layout(cached, layout(document, width, 1, font));
    }
}

static void check_paragraph_continuation(void) {
    char document[1024] = "## 摘要\n\n> 待解析的 [文件][id]\n\n進度";
    const char *chunks[] = {"", " **處理", "中**，請見 [文件", "](https://example.com)",
                            " 與 \\(x^2", "\\)", "\n下一行", "\n---\n", "\n[id]: /doc\n"};
    for (unsigned i = 0; i < sizeof chunks / sizeof chunks[0]; ++i) {
        strcat(document, chunks[i]);
        Page *cached = prepare(document, 107, 1, 18, (unsigned)strlen(document), 709);
        check_same_layout(cached, layout(document, 107, 1, 18));
        if (i < 6) assert(formatted_prefix.paragraph_start && formatted_prefix.record_bytes);
        if (i == 8) assert(!formatted_prefix.record_bytes);
    }
    /* 只收到「尾」的第一個位元組時，不可把緩衝區後方的資料當作輸入。 */
    const char full[] = "## 標題\n\n末段尾";
    char cut[sizeof full];
    unsigned bytes = sizeof full - 3;
    memcpy(cut, full, bytes);
    cut[bytes] = 0;
    Page *cached = prepare(full, 107, 1, 18, bytes, 710);
    check_same_layout(cached, layout(cut, 107, 1, 18));
}
static void check_committed_paragraphs(void) {
    char text[1024] = "# Notes\n\n> [source][id]\n\n第一段";
    const char *chunks[] = {"", "\n\n第二段", "。", "\n下一行", "\n\nA new paragraph",
                            "\n---", "\n\n- item\n\n  continuation", "\n\n[id]: /resolved\n"};
    unsigned previous = 0;
    for (unsigned i = 0; i < sizeof chunks / sizeof chunks[0]; ++i) {
        strcat(text, chunks[i]);
        Page *cached = prepare(text, 107, 1, 18, (unsigned)strlen(text), 711);
        check_same_layout(cached, layout(text, 107, 1, 18));
        if (i == 1 || i == 4) {
            assert(!formatted_prefix.record_bytes && formatted_prefix.text_bytes);
            assert(formatted_prefix.paragraph_start > previous);
        }
        if (i == 7) assert(!formatted_prefix.text_bytes);
        previous = formatted_prefix.paragraph_start;
    }
}
/* 程式碼與清單內的空行不能作為起點。頂層文字段落則可接手先前的格式區塊。 */
static void check_formatted_boundaries(void) {
    char doc[2048] = "# Notes\n\n> Original [label][ref]\n\nBegin";
    const char *parts[] = {"", " **bold**.\n\n- item\n  - child", "\n\nNext paragraph",
        " with math $x^2$\n\n~~~c\n\nInside the fence", "\n~~~\n\nAfter fence",
        "\n\n| A | B |\n|---|---|\n| 1 | 2 |\n\nAfter table", "\n---", "\n\n[ref]: /destination\n"};
    unsigned boundary = 0;
    for (unsigned i = 0; i < sizeof parts / sizeof *parts; ++i) {
        strcat(doc, parts[i]);
        Page *cached = prepare(doc, 124, 1, 18, (unsigned)strlen(doc), 712);
        check_same_layout(cached, layout(doc, 124, 1, 18));
        if (i == 2 || i == 4 || i == 5) {
            assert(formatted_prefix.paragraph_start > boundary && !formatted_prefix.record_bytes);
            assert(!strncmp(doc + formatted_prefix.paragraph_start,
                            i == 2 ? "Next" : "After", i == 2 ? 4 : 5));
        }
        if (i == 3) assert(formatted_prefix.paragraph_start == boundary);
        if (i == 7) assert(!formatted_prefix.text_bytes);
        boundary = formatted_prefix.paragraph_start;
    }
}

static void check_reference_delimiter(void) {
    char doc[1024] = "# Intro\n\n> Match [earlier][two words]\n\nFirst";
    const char *parts[] = {"", " with **style**\n\nSecond", "\n\n[inline](https://a.b)",
        "\n\nUse [two words].", "\n\n[two", "\nwords]", ":", "\n  /resolved", "\n"};
    for (unsigned i = 0; i < sizeof parts / sizeof *parts; ++i) {
        strcat(doc, parts[i]);
        Page *cached = prepare(doc, 120, 1, 18, (unsigned)strlen(doc), 713);
        check_same_layout(cached, layout(doc, 120, 1, 18));
        if (i == 3) assert(formatted_prefix.paragraph_start == (unsigned)(strstr(doc,"Use")-doc));
        if (i >= 7) assert(!formatted_prefix.text_bytes);
    }
}

#endif
/* 逐次延長同一段 Markdown，檢查捲到開頭、中段、結尾與頁面以外的畫面。 */
static void check_clipped_stream(void) {
    static uint32_t reference[W * H];
    char document[8192] = "";
    const char *part[] = {
        "Paragraph of ordinary text that spans several lines.\n\n",
        "| A | B |\n|---|---|\n| longer cell with text that wraps | 短 |\n\n",
        "> **粗體**、刪除 ~~text~~、連結 [ABC](https://example.com) 與 $\\frac{x}{2}$。\n\n",
    };
    for (unsigned i = 0; i < 30; ++i) {
        strcat(document, part[i < 12 ? 0 : i % 3]);
        int width = i < 20 ? 120 : 190;
        Page *indexed = prepare(document, width, 1, 17, (unsigned)strlen(document), 500);
        Page *full = layout(document, width, 1, 17);
        assert(full != indexed && full->height == indexed->height);
        int offsets[] = {0, 35, -full->height / 2, 44 - full->height, -full->height - 80};
        for (unsigned j = 0; j < sizeof offsets / sizeof offsets[0]; ++j) {
            memset(pixels, 0, sizeof pixels);
            draw_page(full, 12, offsets[j], 20, 70, false);
            memcpy(reference, pixels, sizeof pixels);
            memset(pixels, 0, sizeof pixels);
            draw_page(indexed, 12, offsets[j], 20, 70, false);
            assert(memcmp(reference, pixels, sizeof pixels) == 0);
        }
    }
}
static void check_word_wrap(void) {
    char text[128];
    Page *p = layout("alpha tools", 400, 1, 18);
    int width = p->ops[9].x;
    p = layout("alpha tools", width, 1, 18);
    assert(p->count == 11 && p->ops[6].x == 0 && p->ops[6].y > p->ops[0].y);
    assert(p->ops[6].y == p->ops[10].y);
    p = layout("確認是否適用。", rich_advance(0x78ba,18)*6, 1, 18);
    assert(p->ops[6].y == p->ops[5].y && p->ops[6].y > p->ops[0].y);
    p = layout("> alpha tools", width+17, 1, 18);
    glyphs(p,text,sizeof text);
    assert(!strcmp(text,"alpha tools"));
    p = layout("~~~sh\n  one\n\ntwo\n~~~", 220, 1, 18);
    assert(p->ops[0].shade == CODE_BG && p->ops[0].w == 220);
    assert(p->ops[0].h > p->ops[p->count-1].y);
    p = layout("abcdefghijklmnopqrst", 48, 1, 18);
    glyphs(p,text,sizeof text);
    assert(!strcmp(text,"abcdefghijklmnopqrst") && p->ops[0].y < p->ops[p->count-1].y);
}
int main(int argc, char **argv) {
#ifdef AGENTICOS_LINUX
    assert(argc >= 2 && linux_font_load(argv[1]) >= 2);
#endif
    check_word_wrap();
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
    p = layout("正常 **重點** ⚠️ `start.sh`", 650, 1, 18);
    assert(!p->fallback && !(p->ops[0].style & RT_BOLD));
    bold = 0;
    for (int i = 0; i < p->count; i++) {
        assert(p->ops[i].cp != 0xfe0f);
        bold += !!(p->ops[i].style & RT_BOLD);
    }
    assert(bold == 2);
    p = layout("中文中文 `start.sh`", 120, 1, 18);
    int baseline = -1;
    for (int i = 0; i < p->count; i++) if (p->ops[i].style & RT_CODE) {
        if (baseline < 0) baseline = p->ops[i].y;
        assert(p->ops[i].y == baseline);
    }
    assert(baseline > p->ops[0].y);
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
    check_streamed_layout();
#ifdef AGENTICOS_LINUX
    check_formatted_history();
    check_paragraph_continuation();
    check_committed_paragraphs();
    check_formatted_boundaries();
    check_reference_delimiter();
#endif
    check_clipped_stream();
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
    if (argc > 3) {
        rect(0, 0, W, H, 0xffffff);
        rich_draw(argv[3], 44, 25, 660, 0, H, 1, 18, false);
    }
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
