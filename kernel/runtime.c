#include "kernel.h"
void *memset(void *out, int value, size_t n) {
    unsigned char *p = out;
    while (n--)
        *p++ = value;
    return out;
}
void *memcpy(void *out, const void *in, size_t n) {
    unsigned char *p = out;
    const unsigned char *q = in;
    while (n--)
        *p++ = *q++;
    return out;
}
size_t length(const char *s) {
    size_t n = 0;
    while (s[n])
        n++;
    return n;
}
void append(char *out, size_t cap, const char *text) {
    size_t n = length(out);
    while (*text && n + 1 < cap)
        out[n++] = *text++;
    if (*text && ((uint8_t)*text & 0xc0) == 0x80) {
        while (n && ((uint8_t)out[n - 1] & 0xc0) == 0x80)
            n--;
        if (n)
            n--;
    }
    out[n] = 0;
}
void erase_char(char *s) {
    size_t n = length(s);
    if (!n)
        return;
    do {
        n--;
    } while (n && ((uint8_t)s[n] & 0xc0) == 0x80);
    s[n] = 0;
}
unsigned next_unicode(const char **s) {
    const unsigned char *p = (const unsigned char *)*s;
    unsigned c = *p++;
    unsigned rest = 0;
    if (c >= 0xf0) {
        c &= 7;
        rest = 3;
    } else if (c >= 0xe0) {
        c &= 15;
        rest = 2;
    } else if (c >= 0xc0) {
        c &= 31;
        rest = 1;
    }
    while (rest-- && (*p & 0xc0) == 0x80)
        c = (c << 6) | (*p++ & 63);
    *s = (const char *)p;
    return c;
}
void append_unicode(char *s, size_t cap, unsigned c) {
    char a[4] = {0};
    if (c < 128)
        a[0] = c;
    else if (c < 2048) {
        a[0] = 0xc0 | (c >> 6);
        a[1] = 0x80 | (c & 63);
    } else {
        a[0] = 0xe0 | (c >> 12);
        a[1] = 0x80 | ((c >> 6) & 63);
        a[2] = 0x80 | (c & 63);
    }
    if (length(s) + length(a) < cap)
        append(s, cap, a);
}
void append_number(char *s, size_t capacity, unsigned number) {
    char digits[12];
    unsigned pos = sizeof digits - 1;
    digits[pos] = 0;
    do {
        digits[--pos] = '0' + number % 10;
        number /= 10;
    } while (number);
    append(s, capacity, digits + pos);
}
void debug(const char *message) { hal.trace(message); }

void append_u64(char *out, size_t cap, uint64_t number) {
    char digits[21];
    unsigned i = sizeof digits - 1;
    digits[i] = 0;
    do {
        digits[--i] = '0' + number % 10;
        number /= 10;
    } while (number);
    append(out, cap, digits + i);
}
