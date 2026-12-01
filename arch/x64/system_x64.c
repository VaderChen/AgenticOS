#include "../../kernel/system.h"
#include "io.h"
static uint64_t origin, ticks_ms;
static uint64_t counter(void) {
    unsigned a, d;
    __asm__ volatile("lfence; rdtsc" : "=a"(a), "=d"(d)::"memory");
    return ((uint64_t)d << 32) | a;
}
void x64_clock_init(void) {
    /* PIT 通道 2 單次倒數約 10ms，以同一參考時鐘校準 TSC。 */
    uint8_t saved = in8(0x61);
    out8(0x61, saved & ~3u);
    out8(0x43, 0xb0);
    out8(0x42, 11932 & 255);
    out8(0x42, 11932 >> 8);
    uint64_t a = counter();
    out8(0x61, (saved & ~2u) | 1);
    for (unsigned i = 0; i < 1000000; i++) {
        if (in8(0x61) & 32) {
            ticks_ms = (counter() - a) / 10;
            break;
        }
    }
    out8(0x61, saved);
    origin = counter();
}
uint64_t x64_millis(void) { return ticks_ms ? (counter() - origin) / ticks_ms : 0; }
void x64_cpu_info(char *out, unsigned n) {
    unsigned a, b, c, d;
    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0), "c"(0));
    char vendor[13] = {0};
    memcpy(vendor, &b, 4);
    memcpy(vendor + 4, &d, 4);
    memcpy(vendor + 8, &c, 4);
    append(out, n, "vendor=");
    append(out, n, vendor);
    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(1), "c"(0));
    append(out, n, " cpuid_signature=");
    append_number(out, n, a);
}
static void select_cfg(unsigned slot, unsigned offset) {
    uint32_t address = 0x80000000u | (slot << 11) | offset;
    __asm__ volatile("outl %0,%1" ::"a"(address), "Nd"((uint16_t)0xcf8));
}
uint32_t x64_pci_read(unsigned slot, unsigned offset) {
    uint32_t value;
    select_cfg(slot, offset);
    __asm__ volatile("inl %1,%0" : "=a"(value) : "Nd"((uint16_t)0xcfc));
    return value;
}
void x64_pci_enable(unsigned slot) {
    uint16_t command = x64_pci_read(slot, 4) | 6u;
    __asm__ volatile("outw %0,%1" ::"a"(command), "Nd"((uint16_t)0xcfc));
}
