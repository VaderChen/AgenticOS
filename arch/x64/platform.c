#include "../../kernel/kernel.h"
#include "io.h"
static void trace(const char *s) {
    while (*s)
        out8(0xe9, *s++);
    out8(0xe9, '\n');
}
static void cpu_init(void) {
    struct __attribute__((packed)) Gate {
        uint16_t low, cs;
        uint8_t ist, flags;
        uint16_t mid;
        uint32_t high, zero;
    };
    static struct Gate gates[256];
    extern void fault_stop(void), timer_irq(void), spurious_irq(void);
    for (unsigned i = 0; i < 256; i++) {
        uintptr_t fn = (uintptr_t)(i == 0xef ? timer_irq : i == 0xff ? spurious_irq : fault_stop);
        gates[i] = (struct Gate){fn, 8, 0, 0x8e, fn >> 16, fn >> 32, 0};
    }
    struct __attribute__((packed)) {
        uint16_t limit;
        uintptr_t base;
    } idtr = {sizeof(gates) - 1, (uintptr_t)gates};
    __asm__ volatile("lidt %0" ::"m"(idtr));
    out8(0x21, 0xff);
    out8(0xa1, 0xff);
}

enum { PORT = 0x3f8 };
static void serial_init(void) {
    out8(PORT + 1, 0);
    out8(PORT + 3, 0x80);
    out8(PORT, 1);
    out8(PORT + 1, 0);
    out8(PORT + 3, 3);
    out8(PORT + 2, 7);
    out8(PORT + 4, 3);
}
static void put(uint8_t value) {
    for (unsigned i = 0; i < 100000; i++)
        if (in8(PORT + 5) & 0x20) {
            out8(PORT, value);
            return;
        }
}

static int get(void) { return (in8(PORT + 5) & 1) ? in8(PORT) : -1; }
void ps2_init(void), ps2_poll(void), timer_start(void);
void x64_clock_init(void), x64_cpu_info(char *, unsigned), x64_pci_enable(unsigned);
uint64_t x64_millis(void);
uint32_t x64_pci_read(unsigned, unsigned);
static void init(void) {
    cpu_init();
    serial_init();
    ps2_init();
    x64_clock_init();
    timer_start();
}
static void idle(void) { __asm__ volatile("sti; hlt; cli" ::: "memory"); }
void arch_mask_interrupts(void) { __asm__ volatile("cli"); }
void arch_early_init(const void *fdt) { (void)fdt; }
const Hardware hal = {"X64",      "i8042 PS/2", "16550 UART",  init,  ps2_poll,
                      get,        put,          idle,          trace, x64_cpu_info,
                      x64_millis, x64_pci_read, x64_pci_enable};
