#include "third_party/md4c/md4c.h"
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
#include "third_party/md4c/md4c.c"
int rich_parse(const char *s, unsigned n, const MD_PARSER *parser, void *state) {
#ifndef AGENTICOS_LINUX
    used = 0;
#endif
    return md_parse(s, n, parser, state);
}
