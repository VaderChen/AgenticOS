#include "../../kernel/kernel.h"
#include "io.h"
/* xAPIC 與 x2APIC 共用計時器事件。主迴圈可在兩次硬體事件之間休眠。 */
volatile uint32_t *lapic_eoi;
static volatile uint32_t *apic;
static uint64_t rdmsr(unsigned number) {
    unsigned lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(number));
    return ((uint64_t)hi << 32) | lo;
}
static void reg(unsigned offset, unsigned value) {
    if (apic)
        apic[offset / 4] = value;
    else
        __asm__ volatile("wrmsr" ::"c"(0x800 + offset / 16), "a"(value), "d"(0));
}
void timer_start(void) {
    uint64_t base = rdmsr(0x1b);
    if (!(base & (1u << 10))) {
        apic = (volatile uint32_t *)(uintptr_t)(base & 0xfffff000ULL);
        lapic_eoi = &apic[0xb0 / 4];
    }
    reg(0x80, 0);                  /* 允許一般外部中斷。 */
    reg(0xf0, 0x1ff);              /* 開啟 APIC 並指定 spurious vector。 */
    reg(0x3e0, 3);                 /* 除頻 16。 */
    reg(0x320, (1u << 17) | 0xef); /* 週期性事件。 */
    reg(0x380, 312500);
}
