#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

typedef struct {
    uint32_t *pixels;
    unsigned width, height, stride;
    bool rgb;
    size_t usable_mib;
} Display;

#include "hal.h"
#ifdef AGENTICOS_LINUX
#define AGENTICOS_KERNEL_NAME "Linux"
#define AGENTICOS_PLATFORM_NAME "Linux userspace"
enum { APP_IMPORT_FRAME = 0x0f, APP_MANIFEST_LIMIT = 64 * 1024 * 1024 };
#else
#define AGENTICOS_KERNEL_NAME "AgenticOS"
#define AGENTICOS_PLATFORM_NAME "UEFI"
#endif
size_t length(const char *s);
void append(char *dest, size_t capacity, const char *src);
void erase_char(char *s);
void append_unicode(char *s, size_t capacity, unsigned code);
unsigned next_unicode(const char **s);
void append_number(char *s, size_t capacity, unsigned number);
void debug(const char *s);
size_t memory_init(void *map, size_t bytes, size_t stride);
void *allocate_pages(size_t pages);
void serial_poll(void);
void send_frame(char type, const char *text);
#include "input.h"
void on_mouse(int dx, int dy, bool click);
void on_frame(char type, const char *text);
void desktop(Display *screen) __attribute__((noreturn));
