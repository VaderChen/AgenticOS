#include "richtext.h"
#include "math-layout.h"
#include "ui.h"
#include "md-parser.h"
#ifdef AGENTICOS_LINUX
#include "../linux/ui/font.h"
#include <string.h>
#endif
extern const uint8_t font_width[], font_bitmap[];
static int max(int a, int b) {
    return a > b ? a : b;
}
static int min(int a, int b) {
    return a < b ? a : b;
}
int rich_advance(unsigned c, int size) {
#ifdef AGENTICOS_LINUX
    int w = linux_font_size(c, size);
    if (w)
        return w;
#endif
    unsigned cp = c < 65536 && font_width[c] ? c : 0xfffd;
    return max(1, (font_width[cp] * size + 7) / 15);
}
static int code_width(unsigned c, int size) {
    return ((c < 65536 && font_width[c] ? font_width[c] : 16) * size + 7) / 15;
}
void rich_glyph(int x, int baseline, unsigned c, int size, unsigned flags, uint32_t color) {
#ifdef AGENTICOS_LINUX
    if (flags & RT_CODE) {
        int cell = code_width(c, size);
        if (linux_font_cell(x, baseline, c, color, size, cell, flags & RT_BOLD))
            return;
    } else if (linux_font_paint(x, baseline, c, color, size, flags))
        return;
#endif
    unsigned cp = c < 65536 && font_width[c] ? c : 0xfffd;
    int w = max(1, (font_width[cp] * size + 7) / 15), h = max(1, (16 * size + 7) / 15);
    for (int j = 0; j < h; j++) {
        unsigned row = (unsigned)(j * 16 / h), address = cp * 32 + row * 2;
        unsigned mask = (unsigned)font_bitmap[address] << 8 | font_bitmap[address + 1];
        int shift = flags & RT_ITALIC ? (h - j) / 5 : 0;
        for (int i = 0; i < w; i++)
            if (mask & (0x8000u >> (i * font_width[cp] / w)))
                rect(x + i + shift, baseline - size * 13 / 15 + j, 1 + !!(flags & RT_BOLD), 1,
                     color);
    }
}

enum { MAX_OPS = 24000, INPUT_MAX = 16384, LEVELS = 32, OPS_PER_GROUP = 64 };
enum Shade { FOREGROUND, SECONDARY, LINK, CODE_BG, RULE };
typedef struct {
    int x, y, w, h;
    unsigned cp;
    uint8_t size, style, shade;
} Op;
typedef struct {
    const char *source;
    unsigned hash, language, age;
    uint64_t block_id;
    unsigned bytes, prefix_bytes;
    int prefix_ops, prefix_height;
    int width, font, height, count;
    bool fallback;
    struct { int top, bottom; } bounds[(MAX_OPS + OPS_PER_GROUP - 1) / OPS_PER_GROUP];
    Op ops[MAX_OPS];
} Page;
static Page pages[3];
static unsigned age;
static char normalized[INPUT_MAX + 1], formula[INPUT_MAX + 1];
typedef struct {
    Page *page;
    int unchanged_ops, code_background;
    int y, x, left, right, line_start, up, down, size, quote, depth, code, bold, italic, link,
        strike, mono;
    int cols, col, cell_left, cell_right, row_y, row_bottom;
    unsigned number[LEVELS];
    bool ordered[LEVELS], header, in_cell, plain_cell;
    bool display_math, error, has_line;
    size_t math_used;
} Layout;
#ifdef AGENTICOS_LINUX
static Layout saved_layout;
static int saved_op_count;
static void transfer_layout(void *state, int restore) {
    Layout *layout = state;
    if (restore) {
        *layout = saved_layout;
        layout->page->count = saved_op_count;
        layout->unchanged_ops = layout->line_start;
    } else {
        saved_layout = *layout;
        saved_op_count = layout->page->count;
    }
}
static RichParsePrefix formatted_prefix = {.layout = transfer_layout};
#endif
static int text_scale(const Layout *l, int units) {
    return (units * l->page->font + RICH_BODY / 2) / RICH_BODY;
}
static Op *op(Layout *l, int x, int y, int w, int h, unsigned cp, int size, unsigned style,
              enum Shade shade) {
    if (l->page->count >= MAX_OPS) {
        l->error = true;
        return NULL;
    }
    Op *o = &l->page->ops[l->page->count++];
    *o = (Op){x, y, w, h, cp, (uint8_t)size, (uint8_t)style, (uint8_t)shade};
    return o;
}
static void margins(Layout *l) {
    int indent = min(l->page->width / 3, text_scale(l, l->quote * 14 + l->depth * 20));
    l->left = l->in_cell ? l->cell_left : indent + (l->code ? text_scale(l,9) : 0);
    l->right = l->in_cell ? l->cell_right : l->page->width - (l->code ? text_scale(l,9) : 0);
    l->x = l->left;
}
static void line(Layout *l, bool force) {
    if (!l->has_line && !force) {
        margins(l);
        return;
    }
    int up = max(text_scale(l,13), l->up), down = max(text_scale(l,4), l->down);
    int h = up + down + text_scale(l, l->in_cell || l->code ? 4 : 6);
    for (int i = l->line_start; i < l->page->count; i++)
        l->page->ops[i].y += l->y + up;
    if (l->quote)
        op(l, 3, l->y, 2, h, 0, 0, 0, RULE);
    l->y += h;
    l->line_start = l->page->count;
    l->up = l->down = 0;
    l->has_line = false;
    margins(l);
}
static unsigned style(const Layout *l) {
    return (l->bold || l->header ? RT_BOLD : 0) | (l->italic ? RT_ITALIC : 0) |
           (l->link ? RT_LINK : 0) | (l->strike ? RT_STRIKE : 0) |
           (l->code ? RT_CODE | RT_BLOCK_CODE : l->mono ? RT_CODE : 0);
}
static bool closing_mark(unsigned c) {
    switch (c) {
    case ',': case '.': case '!': case '?': case ':': case ';': case ')': case ']':
    case 0x3001: case 0x3002: case 0x3009: case 0x300b: case 0x300d: case 0x300f:
    case 0x3011: case 0x2019: case 0x201d: case 0xff01: case 0xff09: case 0xff0c:
    case 0xff1a: case 0xff1b: case 0xff1f:
        return true;
    default: return false;
    }
}
static bool opening_mark(unsigned c) {
    return c == '(' || c == '[' || c == 0x3008 || c == 0x300a || c == 0x300c ||
           c == 0x300e || c == 0x3010 || c == 0x2018 || c == 0x201c || c == 0xff08;
}
static bool word_char(unsigned c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '_' || c == 39;
}
/* 只在溢位時回看已排好的字形，不重測整段文字。過長單字仍可逐字折行。 */
static void wrap_text(Layout *l, unsigned c, int width) {
    Page *p = l->page;
    int end = p->count, cut = end;
    if (l->code || l->mono || end == l->line_start) {
        line(l, false);
        return;
    }
    bool join = closing_mark(c);
    if (join) {
        while (cut > l->line_start && closing_mark(p->ops[cut-1].cp)) --cut;
        if (cut > l->line_start) --cut;
    }
    if (join && cut < end && (p->ops[cut].style & RT_CODE)) {
        while (cut > l->line_start && p->ops[cut-1].style == p->ops[cut].style &&
               p->ops[cut-1].x + p->ops[cut-1].w == p->ops[cut].x) --cut;
    } else if (word_char(join && cut < end ? p->ops[cut].cp : c)) {
        while (cut > l->line_start && word_char(p->ops[cut-1].cp) && !(p->ops[cut-1].style & RT_CODE)) --cut;
    } else if (join && cut > l->line_start && cut < end &&
               p->ops[cut].cp >= 0x3400 && p->ops[cut].cp <= 0x9fff &&
               p->ops[cut-1].cp >= 0x3400 && p->ops[cut-1].cp <= 0x9fff &&
               l->x - p->ops[cut-1].x + width <= l->right - l->left) {
        --cut;
    }
    while (cut > l->line_start && opening_mark(p->ops[cut-1].cp)) --cut;
    /* 不搬移公式、程式碼區塊或清單標記，亦不將整行移到空白行之後。 */
    if (cut == end || cut == l->line_start || p->ops[cut].x <= l->left ||
        l->x - p->ops[cut].x + width > l->right - l->left ||
        (l->quote && end == MAX_OPS)) {
        line(l, false);
        return;
    }
    for (int i = cut; i < end; ++i) {
        const Op *o = &p->ops[i];
        if (!o->cp || !o->w || o->y || (o->cp == ' ' && !(o->style & RT_CODE)) || (o->style & RT_BLOCK_CODE)) {
            line(l, false);
            return;
        }
    }
    int shift = p->ops[cut].x - l->left;
    int next_x = l->x - shift;
    /* 引用線由 line() 在文末加入，須先預留一格。 */
    if (l->quote)
        for (int i = end; i > cut; --i) p->ops[i] = p->ops[i-1];
    p->count = cut;
    line(l, false);
    p->count += end - cut;
    for (int i = l->line_start; i < p->count; ++i) {
        Op *o = &p->ops[i];
        o->x -= shift;
        l->up = max(l->up, o->size * 13 / 15);
        l->down = max(l->down, (o->size + 3) / 4);
    }
    l->has_line = true;
    l->x = next_x;
}
static void next_char(Layout *l, unsigned c) {
    /* 變體選擇符和零寬連接符不應單獨顯示為缺字框。 */
    if ((c >= 0xfe00 && c <= 0xfe0f) || (c >= 0xe0100 && c <= 0xe01ef) ||
        (c >= 0x200b && c <= 0x200d) || c == 0xfeff)
        return;
    int size = l->size;
    unsigned flags = style(l);
    int w = flags & RT_CODE ? code_width(c, size) : rich_advance(c, size);
    w = max(1, w);
    if (c == '\t')
        w = 32 - (l->x - l->left) % 32;
    if (l->x > l->left && l->x + w > l->right) {
        wrap_text(l, c, w);
        if (c == ' ' && !l->code && !l->mono && !l->has_line) return;
    }
    if (c != '\t')
        op(l, l->x, 0, w, 0, c, size, flags, l->link ? LINK : FOREGROUND);
    l->x += w;
    l->up = max(l->up, size * 13 / 15);
    l->down = max(l->down, (size + 3) / 4);
    l->has_line = true;
}
static void text_run(Layout *l, const char *s, size_t n) {
    const char *end = s + n;
    while (s < end && !l->error) {
        unsigned c = next_unicode(&s);
        if (c == '\n')
            line(l, true);
        else if (c != '\r')
            next_char(l, c);
    }
}
static void math_glyph(void *v, int x, int y, unsigned cp, int size, unsigned flags) {
    Layout *l = v;
    op(l, l->x + x, y, 0, 0, cp, size, flags, FOREGROUND);
}
static void math_rule(void *v, int x, int y, int w, int h) {
    Layout *l = v;
    op(l, l->x + x, y, w, h, 0, 0, 0, FOREGROUND);
}
static void equation(Layout *l) {
    if (!l->math_used)
        return;
    MathBox b;
    int size = text_scale(l, l->display_math ? 19 : 16);
    int width = max(1, l->right - l->left);
    while (size >= 11 && math_layout(formula, l->math_used, l->display_math, size, &b, NULL) &&
           b.width + 4 > width)
        size -= 2;
    if (size < 11 || !math_layout(formula, l->math_used, l->display_math, size, &b, NULL)) {
        text_run(l, formula, l->math_used);
        return;
    }
    if (l->display_math || l->x + b.width + 4 > l->right)
        line(l, false);
    if (l->display_math) {
        l->y += 4;
        l->x += max(0, (width - b.width) / 2);
    } else
        l->x += 2;
    MathInk ink = {math_glyph, math_rule, l};
    math_layout(formula, l->math_used, l->display_math, size, &b, &ink);
    l->up = max(l->up, b.up);
    l->down = max(l->down, b.down);
    l->x += b.width + 2;
    l->has_line = true;
    if (l->display_math) {
        line(l, false);
        l->y += 4;
    }
}
static int enter_block(MD_BLOCKTYPE type, void *d, void *ctx) {
    Layout *l = ctx;
    switch (type) {
    case MD_BLOCK_H:
        line(l, false);
        if (l->y) l->y += text_scale(l, 5);
        l->size = text_scale(l, max(16, 25 - (int)((MD_BLOCK_H_DETAIL *)d)->level * 2));
        l->bold++;
        break;
    case MD_BLOCK_QUOTE:
        line(l, false);
        l->quote++;
        margins(l);
        break;
    case MD_BLOCK_UL:
    case MD_BLOCK_OL:
        line(l, false);
        if (l->depth >= LEVELS)
            return 1;
        l->ordered[l->depth] = type == MD_BLOCK_OL;
        l->number[l->depth] = type == MD_BLOCK_OL ? ((MD_BLOCK_OL_DETAIL *)d)->start : 0;
        l->depth++;
        margins(l);
        break;
    case MD_BLOCK_LI: {
        line(l, false);
        int level = l->depth - 1;
        if (level < 0)
            return 1;
        char mark[20] = "";
        MD_BLOCK_LI_DETAIL *li = d;
        if (li->is_task)
            append_unicode(mark, sizeof mark, li->task_mark == ' ' ? 0x2610 : 0x2611);
        else if (l->ordered[level]) {
            append_number(mark, sizeof mark, l->number[level]++);
            append(mark, sizeof mark, ".");
        } else
            append_unicode(mark, sizeof mark, 0x2022);
        l->x = max(0, l->left - text_scale(l,18));
        text_run(l, mark, length(mark));
        l->x = max(l->left, l->x + 3);
        break;
    }
    case MD_BLOCK_CODE:
        line(l, false);
        l->code_background = l->page->count;
        op(l, l->left, l->y, max(1,l->right - l->left), 0, 0, 0, 0, CODE_BG);
        l->line_start = l->page->count;
        l->y += text_scale(l, 7);
        l->code++;
        margins(l);
        break;
    case MD_BLOCK_HR:
        line(l, false);
        op(l, l->left, l->y + 5, l->right - l->left, 1, 0, 0, 0, RULE);
        l->y += 12;
        l->line_start = l->page->count;
        break;
    case MD_BLOCK_TABLE:
        line(l, false);
        l->cols = (int)((MD_BLOCK_TABLE_DETAIL *)d)->col_count;
        break;
    case MD_BLOCK_TR:
        line(l, false);
        l->row_y = l->row_bottom = l->y;
        l->col = 0;
        break;
    case MD_BLOCK_TD:
    case MD_BLOCK_TH: {
        int left = l->left, span = l->right - left;
        l->plain_cell = l->cols > max(1, span / text_scale(l,48));
        l->cell_left = left + (l->plain_cell ? 0 : span * l->col / l->cols) + 3;
        l->cell_right = left + (l->plain_cell ? span : span * (l->col + 1) / l->cols) - 3;
        l->y = l->plain_cell ? l->row_bottom : l->row_y;
        l->in_cell = true;
        l->header = type == MD_BLOCK_TH;
        margins(l);
        break;
    }
    default:
        break;
    }
    return l->error;
}
static int leave_block(MD_BLOCKTYPE type, void *d, void *ctx) {
    (void)d;
    Layout *l = ctx;
    switch (type) {
    case MD_BLOCK_H:
        line(l, false);
        l->size = l->page->font;
        l->bold--;
        l->y += text_scale(l, 6);
        break;
    case MD_BLOCK_P:
        line(l, false);
        l->y += text_scale(l, l->depth ? 2 : 6);
        break;
    case MD_BLOCK_LI:
        line(l, false);
        l->y += text_scale(l, 3);
        break;
    case MD_BLOCK_UL:
    case MD_BLOCK_OL:
        line(l, false);
        l->depth--;
        margins(l);
        break;
    case MD_BLOCK_QUOTE:
        line(l, false);
        l->quote--;
        margins(l);
        break;
    case MD_BLOCK_CODE:
        line(l, false);
        l->code--;
        l->y += text_scale(l, 4);
        if (l->code_background < l->page->count) {
            Op *bg = &l->page->ops[l->code_background];
            bg->h = l->y - bg->y;
        }
        margins(l);
        l->y += text_scale(l, 7);
        break;
    case MD_BLOCK_TH:
    case MD_BLOCK_TD:
        line(l, false);
        l->row_bottom = max(l->row_bottom, l->y);
        l->col++;
        l->in_cell = l->header = false;
        margins(l);
        break;
    case MD_BLOCK_TR:
        l->y = max(l->row_y + 20, l->row_bottom) + 2;
        op(l, l->left, l->y, l->right - l->left, 1, 0, 0, 0, RULE);
        l->line_start = l->page->count;
        l->y += 3;
        break;
    default:
        break;
    }
    return l->error;
}
static int enter_span(MD_SPANTYPE t, void *d, void *v) {
    Layout *l = v;
    (void)d;
    switch (t) {
    case MD_SPAN_STRONG:
        l->bold++;
        break;
    case MD_SPAN_EM:
        l->italic++;
        break;
    case MD_SPAN_A:
        l->link++;
        break;
    case MD_SPAN_CODE:
        l->mono++;
        break;
    case MD_SPAN_DEL:
        l->strike++;
        break;
    case MD_SPAN_LATEXMATH:
    case MD_SPAN_LATEXMATH_DISPLAY:
        l->math_used = 0;
        l->display_math = t == MD_SPAN_LATEXMATH_DISPLAY;
        break;
    default:
        break;
    }
    return 0;
}
static int leave_span(MD_SPANTYPE t, void *d, void *v) {
    Layout *l = v;
    switch (t) {
    case MD_SPAN_STRONG:
        l->bold--;
        break;
    case MD_SPAN_EM:
        l->italic--;
        break;
    case MD_SPAN_A: {
        const MD_SPAN_A_DETAIL *a = d;
        l->link--;
        if (!a->is_autolink && a->href.size) {
            next_char(l, ' ');
            next_char(l, '(');
            text_run(l, a->href.text, a->href.size);
            next_char(l, ')');
        }
        break;
    }
    case MD_SPAN_CODE:
        l->mono--;
        break;
    case MD_SPAN_DEL:
        l->strike--;
        break;
    case MD_SPAN_LATEXMATH:
    case MD_SPAN_LATEXMATH_DISPLAY:
        equation(l);
        break;
    default:
        break;
    }
    return l->error;
}
static int token(MD_TEXTTYPE t, const char *s, MD_SIZE n, void *v) {
    Layout *l = v;
    /* 短行內程式碼盡量整段換行，過長的片段仍可逐字折行。 */
    if (l->mono && l->x > l->left && n && n <= (unsigned)(l->right - l->left)) {
        int width = 0;
        const char *at = s;
        while (at < s + n && width <= l->right - l->left) {
            unsigned c = next_unicode(&at);
            width += code_width(c, l->size);
        }
        if (width <= l->right - l->left && l->x + width > l->right)
            line(l, false);
    }
    if (t == MD_TEXT_LATEXMATH) {
        if (n > sizeof formula - 1 - l->math_used)
            return 1;
        for (unsigned i = 0; i < n; i++)
            formula[l->math_used++] = s[i];
        formula[l->math_used] = 0;
    } else if (t == MD_TEXT_BR || t == MD_TEXT_SOFTBR)
        line(l, true);
    else if (t == MD_TEXT_NULLCHAR)
        next_char(l, 0xfffd);
    else if (t == MD_TEXT_ENTITY && n == 5 && s[1] == 'a' && s[2] == 'm' && s[3] == 'p')
        next_char(l, '&');
    else
        text_run(l, s, n);
    return l->error;
}
/* 保留程式碼中的反斜線，將數學稿件慣用的兩種 TeX 定界符交給 MD4C。 */
static unsigned normalize(const char *s, unsigned n) {
    unsigned i = 0, j = 0, inline_ticks = 0, fence = 0;
    char fence_char = 0, math = 0;
    bool bol = true, indent_code = false;
    while (i < n) {
        char c = s[i];
        if (bol) {
            unsigned k = i;
            while (k < n && s[k] == ' ')
                k++;
            indent_code = k - i >= 4 || (k < n && s[k] == '\t');
            if (!inline_ticks && !indent_code && k < n && (s[k] == '`' || s[k] == '~')) {
                unsigned e = k;
                while (e < n && s[e] == s[k])
                    e++;
                if (e - k >= 3 && (!fence || (s[k] == fence_char && e - k >= fence))) {
                    if (fence)
                        fence = 0;
                    else {
                        fence = e - k;
                        fence_char = s[k];
                    }
                    while (i < n && s[i] != '\n')
                        normalized[j++] = s[i++];
                    continue;
                }
            }
            bol = false;
        }
        if (!fence && !indent_code && c == '`' && !math) {
            unsigned start = i;
            while (i < n && s[i] == '`')
                normalized[j++] = s[i++];
            unsigned run = i - start;
            if (!inline_ticks)
                inline_ticks = run;
            else if (inline_ticks == run)
                inline_ticks = 0;
            continue;
        }
        if (!fence && !indent_code && !inline_ticks && c == '\\' && i + 1 < n) {
            char k = s[i + 1];
            if (k == '\\') {
                normalized[j++] = s[i++];
                normalized[j++] = s[i++];
                continue;
            }
            if ((!math && (k == '(' || k == '[')) || (math && k == math)) {
                normalized[j++] = '$';
                if (k == '[' || k == ']')
                    normalized[j++] = '$';
                math = math ? 0 : k == '(' ? ')' : ']';
                i += 2;
                continue;
            }
        }
        normalized[j++] = s[i++];
        if (c == '\n')
            bol = true;
    }
    normalized[j] = 0;
    return j;
}
static const MD_PARSER parser = {.flags = MD_DIALECT_GITHUB | MD_FLAG_NOHTML | MD_FLAG_LATEXMATHSPANS,
                                 .enter_block = enter_block, .leave_block = leave_block,
                                 .enter_span = enter_span, .leave_span = leave_span, .text = token};

/* 表格與數學式的繪圖順序未必依高度排列，以整組指令的最小和最大座標裁切。 */
static void index_op_bounds(Page *p, int unchanged) {
    /* 保留前幀未變動的整組索引，重算從第一筆變更開始涵蓋的群組。 */
    for (int first = unchanged - unchanged % OPS_PER_GROUP;
         first + OPS_PER_GROUP <= p->count; first += OPS_PER_GROUP) {
        int end = first + OPS_PER_GROUP;
        const Op *op = &p->ops[first];
        int top = op->y - op->size, bottom = op->y + max(op->h, op->size);
        for (int i = first + 1; i < end; ++i) {
            op = &p->ops[i];
            top = min(top, op->y - op->size);
            bottom = max(bottom, op->y + max(op->h, op->size));
        }
        p->bounds[first / OPS_PER_GROUP].top = top;
        p->bounds[first / OPS_PER_GROUP].bottom = bottom;
    }
}

static Page *prepare(const char *s, int w, unsigned language, int font, unsigned n, uint64_t block_id) {
    unsigned hash = 2166136261u;
    if (!block_id) {
        n = 0;
        while (n < INPUT_MAX && s[n]) {
            hash = (hash ^ (unsigned char)s[n]) * 16777619u;
            n++;
        }
    }
    Page *p = &pages[0];
    bool appended = false;
    for (unsigned i = 0; i < 3; i++) {
        Page *q = &pages[i];
        if (q->source == s && q->block_id == block_id && q->width == w &&
            q->language == language && q->font == font) {
            if (q->bytes == n && q->hash == hash) {
                q->age = ++age;
                return q;
            }
            if (block_id && n > q->bytes) {
                p = q;
                appended = true;
                break;
            }
        }
        if (q->age < p->age) p = q;
    }
    if (!appended) {
        p->prefix_bytes = 0;
        p->prefix_ops = p->prefix_height = 0;
    }
    p->source = s;
    p->hash = hash;
    p->bytes = n;
    p->block_id = block_id;
    p->width = w;
    p->font = font;
    p->language = language;
    p->age = ++age;
    p->count = p->prefix_ops;
    p->fallback = false;
    Layout l = {.page = p, .right = w, .size = font, .y = p->prefix_height,
                .line_start = p->count, .unchanged_ops = p->prefix_ops};
    unsigned start = p->prefix_bytes;
    unsigned end = block_id ? rich_plain_paragraph_end(s, start, n) : start;
#ifdef AGENTICOS_LINUX
    if (saved_layout.page == p && (!appended || end > start)) rich_prefix_reset(&formatted_prefix);
#endif
    bool ok = true;
    if (end > start) {
        ok = rich_parse(s + start, end - start, &parser, &l) == 0;
        if (ok) {
            p->prefix_bytes = end;
            p->prefix_ops = p->count;
            p->prefix_height = l.y;
        }
    }
    unsigned len = n - end;
#ifdef AGENTICOS_LINUX
    if (block_id && !memchr(s + end, '\\', len)) {
        /* 串流可能停在 UTF-8 字元中途。解碼器使用結尾的零位元組。 */
        memcpy(normalized, s + end, len);
        normalized[len] = 0;
    } else
#endif
        len = normalize(s + end, len);
#ifdef AGENTICOS_LINUX
    if (block_id && len && ok) {
        if (saved_layout.page != p)
            rich_prefix_reset(&formatted_prefix);
        ok = rich_parse_cached(normalized, len, &parser, &l, &formatted_prefix) == 0;
    } else
#endif
    if (ok) ok = rich_parse(normalized, len, &parser, &l) == 0;
    if (!ok) {
#ifdef AGENTICOS_LINUX
        rich_prefix_reset(&formatted_prefix);
#endif
        p->prefix_bytes = 0;
        p->prefix_ops = p->prefix_height = 0;
        l = (Layout){.page = p, .right = w, .size = font};
        p->count = 0;
        p->fallback = true;
        text_run(&l, s, n);
    }
    line(&l, false);
    p->height = max(text_scale(&l,20), l.y);
    if (block_id) index_op_bounds(p, l.unchanged_ops);
    return p;
}
static Page *layout(const char *s, int width, unsigned lang, int font) {
    return prepare(s, width, lang, font, 0, 0);
}

static void draw_ops(const Page *p, int first, int end, int x, int y, int top, int bottom,
                     const uint32_t *shades) {
    for (int i = first; i < end; i++) {
        const Op *o = &p->ops[i];
        int yy = y + o->y;
        if (yy + max(o->h, o->size) < top || yy - o->size >= bottom)
            continue;
        if (!o->cp) {
            rect(x + o->x, yy, o->w, o->h, shades[o->shade]);
            continue;
        }
        if ((o->style & (RT_CODE | RT_BLOCK_CODE)) == RT_CODE) {
            /* 每列只填一次背景，避免逐字覆蓋前一個字形的反鋸齒邊緣。 */
            const Op *prev = i ? o - 1 : NULL;
            if (!prev || prev->style != o->style || prev->size != o->size || prev->y != o->y || prev->x + prev->w != o->x) {
                int right = o->x + o->w;
                for (int k = i + 1; k < p->count; k++) {
                    const Op *next = &p->ops[k];
                    if (next->style != o->style || next->size != o->size || next->y != o->y || next->x != right) break;
                    right += next->w;
                }
                rect(x + o->x, yy - o->size * 13 / 15, right - o->x,
                     o->size + 3, shades[CODE_BG]);
            }
        }
        rich_glyph(x + o->x, yy, o->cp, o->size, o->style, shades[o->shade]);
        if (o->style & RT_LINK)
            rect(x + o->x, yy + 2, o->w, 1, shades[LINK]);
        if (o->style & RT_STRIKE)
            rect(x + o->x, yy - o->size / 3, o->w, 1, shades[o->shade]);
    }
}

static void draw_page(const Page *p, int x, int y, int top, int bottom, bool dark) {
    const uint32_t shades[] = {dark ? 0xe4ecf5 : INK, dark ? 0xa4b3c2 : DIM,
                               dark ? 0x91caff : ACCENT, dark ? 0x22354a : 0xeaf2fb,
                               dark ? 0x607084 : LINE};
    int groups = p->block_id ? p->count / OPS_PER_GROUP : 0;
    int begin = 0, end = groups;
    while (begin < end && y + p->bounds[begin].bottom < top) ++begin;
    while (end > begin && y + p->bounds[end - 1].top >= bottom) --end;
    if (end < groups) {
        draw_ops(p, begin * OPS_PER_GROUP, end * OPS_PER_GROUP, x, y, top, bottom, shades);
        begin = groups;
    }
    draw_ops(p, begin * OPS_PER_GROUP, p->count, x, y, top, bottom, shades);
}

int rich_render(const char *s, unsigned bytes, uint64_t block_id, int x, int y, int width,
                int top, int bottom, unsigned lang, int font, bool dark) {
    Page *p = prepare(s, width, lang, font, bytes < INPUT_MAX ? bytes : INPUT_MAX, block_id);
    if (top < bottom && y < bottom && y + p->height > top)
        draw_page(p, x, y, top, bottom, dark);
    return p->height;
}

int rich_height(const char *s, int width, unsigned lang, int font) {
    return layout(s, width, lang, font)->height;
}

void rich_draw(const char *s, int x, int y, int width, int top, int bottom, unsigned lang, int font, bool dark) {
    draw_page(layout(s, width, lang, font), x, y, top, bottom, dark);
}
