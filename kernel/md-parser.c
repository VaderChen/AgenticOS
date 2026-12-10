#include "md-parser.h"
#include <stdbool.h>

static bool paragraph_letter(unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c >= 128;
}

/* 空白行結束的一般段落可獨立排版。縮排、Markdown 標記與參照定義交給完整解析器。 */
unsigned rich_plain_paragraph_end(const char *s, unsigned start, unsigned n) {
    unsigned end = start;
    bool line_start = true;
    for (unsigned i = start; i < n; ++i) {
        unsigned char c = (unsigned char)s[i];
        if (c == '\n') {
            if (line_start) end = i + 1;
            line_start = true;
            continue;
        }
        if (!paragraph_letter(c) && (line_start || !((c >= '0' && c <= '9') || c == ' ' ||
            c == '.' || c == ',' || c == '!' || c == '?' || c == ':' || c == ';'))) break;
        line_start = false;
    }
    return end;
}

#ifndef AGENTICOS_LINUX
#include "system.h"
#include <stdint.h>
/* UEFI 桌面單執行緒逐篇排版。解析完一則訊息即重用整個暫存區。 */
#define AGENTICOS_MD_FREESTANDING
static _Alignas(16) unsigned char arena[2 * 1024 * 1024];
static size_t used;
static void *md_alloc(size_t n) {
    if (n > sizeof arena - 16 || ((n + 15) & ~(size_t)15) + 16 > sizeof arena - used)
        return NULL;
    unsigned char *block = arena + used;
    *(size_t *)block = n;
    used += 16 + ((n + 15) & ~(size_t)15);
    return block + 16;
}
static void *md_resize(void *old, size_t n) {
    void *p = md_alloc(n);
    if (old && p) {
        size_t prev = *(size_t *)((unsigned char *)old - 16);
        memcpy(p, old, prev < n ? prev : n);
    }
    return p;
}
static int md_compare(const void *a, const void *b, size_t n) {
    const unsigned char *p = a, *q = b;
    for (size_t i = 0; i < n; i++)
        if (p[i] != q[i])
            return p[i] - q[i];
    return 0;
}
static char *md_char(const char *s, int c) {
    while (*s && *s != c)
        s++;
    return *s == c ? (char *)s : NULL;
}
static void *md_move(void *dst, const void *src, size_t n) {
    unsigned char *p = dst;
    const unsigned char *q = src;
    if ((uintptr_t)p <= (uintptr_t)q)
        for (size_t i = 0; i < n; i++)
            p[i] = q[i];
    else
        while (n) {
            n--;
            p[n] = q[n];
        }
    return dst;
}
typedef int (*Compare)(const void *, const void *);
static void md_sort(void *base, size_t n, size_t size, Compare cmp) {
    unsigned char *p = base;
    for (size_t i = 1; i < n; i++) {
        for (size_t j = i; j && cmp(p + j * size, p + (j - 1) * size) < 0; j--)
            for (size_t k = 0; k < size; k++) {
                unsigned char *a = p + j * size + k, *b = a - size, v = *a;
                *a = *b;
                *b = v;
            }
    }
}
static void *md_search(const void *key, const void *base, size_t n, size_t size, Compare cmp) {
    const unsigned char *p = base;
    while (n) {
        size_t m = n / 2;
        int c = cmp(key, p + m * size);
        if (!c)
            return (void *)(p + m * size);
        if (c < 0)
            n = m;
        else {
            p += (m + 1) * size;
            n -= m + 1;
        }
    }
    return NULL;
}
#define malloc md_alloc
#define realloc md_resize
#define free(p) ((void)(p))
#define strchr md_char
#define memcmp md_compare
#define memmove md_move
#define qsort md_sort
#define bsearch md_search
#endif
#ifdef AGENTICOS_LINUX
#include <string.h>
#define MD_BLOCK_PREFIX
/* 由完整解析器確認的頂層文字段落開始。跨行時若可能含參照定義，
 * 必須讓完整解析器判斷前面區塊中的連結是否受到影響。 */
static bool independent_tail(const RichParsePrefix *prefix, const char *text, unsigned size) {
    unsigned start = prefix->paragraph_start;
    if (!start || start >= prefix->text_bytes || prefix->text_bytes > size ||
        size > sizeof(prefix->text) || !paragraph_letter((unsigned char)text[start])) return false;
    /* MD4C 要求參照標籤的結尾緊接冒號。一般連結及未完的標籤仍可在尾段解析。 */
    const char *end = text + size;
    const char *scan = text + start;
    while ((scan = memchr(scan, ':', (size_t)(end - scan))) != NULL) {
        if (scan[-1] == ']') return false;
        ++scan;
    }
    return !memcmp(prefix->text, text, prefix->text_bytes);
}
static unsigned resume_prefix(RichParsePrefix *prefix, const void *blocks, unsigned bytes,
                              const char *text, unsigned size, void *state) {
    if (prefix->record_bytes && prefix->record_bytes <= bytes && prefix->text_bytes <= size &&
        !memcmp(prefix->text, text, prefix->text_bytes) &&
        !memcmp(prefix->records, blocks, prefix->record_bytes)) {
        prefix->layout(state, 1);
        return prefix->record_bytes;
    }
    rich_prefix_reset(prefix);
    return 0;
}
#endif
#include "third_party/md4c/md4c.c"
int rich_parse(const char *s, unsigned n, const MD_PARSER *parser, void *state) {
#ifndef AGENTICOS_LINUX
    used = 0;
#endif
    return md_parse(s, n, parser, state);
}

int rich_parse_cached(const char *s, unsigned n, const MD_PARSER *parser, void *state,
                      RichParsePrefix *prefix) {
#ifdef AGENTICOS_LINUX
    if (independent_tail(prefix, s, n)) {
        unsigned start = prefix->paragraph_start;
        prefix->layout(state, 1);
        int result = md_parse_impl(s + start, n - start, parser, state, prefix, start);
        /* 已保存的排版依賴前文與新段落的起點，後續更新必須再次核對。 */
        unsigned protected_bytes = prefix->paragraph_start + 1;
        if (!result && protected_bytes > prefix->text_bytes) {
            memcpy(prefix->text + prefix->text_bytes, s + prefix->text_bytes,
                   protected_bytes - prefix->text_bytes);
            prefix->text_bytes = protected_bytes;
        }
        return result;
    }
    return md_parse_impl(s, n, parser, state, prefix, 0);
#else
    (void)prefix;
    return rich_parse(s, n, parser, state);
#endif
}
