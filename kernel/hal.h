#pragma once
#include <stdint.h>
#include <stdbool.h>
/* 韌體退出後共用核心僅透過本介面存取平台。按鍵為統一的實體鍵位置。 */
typedef struct {
    const char *arch, *keyboard, *serial;
    void (*init)(void);
    void (*poll_input)(void);
    int (*read_byte)(void);
    void (*write_byte)(uint8_t);
    void (*idle)(void);
    void (*trace)(const char *);
    void (*cpu_info)(char *out, unsigned capacity);
    uint64_t (*millis)(void);
    uint32_t (*pci_read)(unsigned slot, unsigned offset);
    void (*pci_enable)(unsigned slot);
#ifdef AGENTICOS_LINUX
    void (*write_frame)(const uint8_t *header, unsigned h, const char *body, unsigned n);
#endif
} Hardware;
extern const Hardware hal;
void arch_mask_interrupts(void);
void arch_early_init(const void *device_tree);
