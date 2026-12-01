#include "../../kernel/kernel.h"
/* QEMU virt 的板級描述。韌體有提供 FDT 時以裝置節點為準。 */
static uintptr_t uart = 0x09000000;
static uintptr_t distributor = 0x08000000;
uintptr_t arm_cpuif = 0x08010000;
unsigned arm_interval;
static bool interrupt_idle;
static uintptr_t virtio_ports[64];
static unsigned port_count;
static uintptr_t ecam = 0x3f000000;
static uint64_t origin, clock_frequency;
static uint32_t be32(const uint8_t *v) {
    return (uint32_t)v[0] << 24 | (uint32_t)v[1] << 16 | (uint32_t)v[2] << 8 | v[3];
}
static bool equal(const char *a, const char *b) {
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}
static bool compatible(const uint8_t *p, unsigned len, const char *name) {
    for (unsigned i = 0; i < len;) {
        if (equal((const char *)p + i, name))
            return true;
        while (i < len && p[i])
            i++;
        i++;
    }
    return false;
}
void arch_early_init(const void *tree) {
    const uint8_t *f = tree;
    if (!f || be32(f) != 0xd00dfeed)
        return;
    const uint8_t *p = f + be32(f + 8), *end = p + be32(f + 36), *names = f + be32(f + 12);
    struct Node {
        uintptr_t address, next_address;
        bool uart, input, gic, pci;
    } nodes[32] = {0};
    unsigned depth = 0;
    while (p + 4 <= end) {
        unsigned tag = be32(p);
        p += 4;
        if (tag == 1) {
            if (depth == 32)
                return;
            nodes[depth++] = (struct Node){0};
            while (p < end && *p)
                p++;
            p = (const uint8_t *)(((uintptr_t)p + 4) & ~(uintptr_t)3);
        } else if (tag == 2 && depth) {
            struct Node *n = &nodes[--depth];
            if (n->address && n->next_address && n->gic) {
                distributor = n->address;
                arm_cpuif = n->next_address;
            }
            if (n->address && n->uart)
                uart = n->address;
            if (n->address && n->pci)
                ecam = n->address;
            if (n->address && n->input && port_count < 64)
                virtio_ports[port_count++] = n->address;
        } else if (tag == 3 && depth && p + 8 <= end) {
            unsigned len = be32(p), off = be32(p + 4);
            p += 8;
            if (p + len > end || off >= be32(f + 32))
                return;
            struct Node *n = &nodes[depth - 1];
            const char *key = (const char *)names + off;
            if (equal(key, "compatible")) {
                n->uart = compatible(p, len, "arm,pl011");
                n->input = compatible(p, len, "virtio,mmio");
                n->pci = compatible(p, len, "pci-host-ecam-generic");
                n->gic = compatible(p, len, "arm,cortex-a15-gic");
            }
            if (equal(key, "reg") && len >= 16) {
                n->address = ((uint64_t)be32(p) << 32) | be32(p + 4);
                if (len >= 32)
                    n->next_address = ((uint64_t)be32(p + 16) << 32) | be32(p + 20);
            }
            p += (len + 3) & ~3u;
        } else if (tag != 4)
            break;
    }
}
void arch_mask_interrupts(void) { __asm__ volatile("msr daifset, #15"); }
static volatile uint32_t *reg(unsigned off) { return (volatile uint32_t *)(uart + off); }
static void put(uint8_t val) {
    while (*reg(0x18) & 32) {
    }
    *reg(0) = val;
}
static int get(void) { return (*reg(0x18) & 16) ? -1 : (int)(*reg(0) & 255); }
static void trace(const char *s) { send_frame('#', s); }
void virtio_probe(uintptr_t base), virtio_poll(void);
static void init(void) {
    extern uint8_t arm_vectors[];
    __asm__ volatile("mrs %0,cntvct_el0" : "=r"(origin));
    __asm__ volatile("mrs %0,cntfrq_el0" : "=r"(clock_frequency));
    uint64_t el;
    __asm__ volatile("mrs %0, CurrentEL" : "=r"(el));
    if (el == 8)
        __asm__ volatile("msr vbar_el2,%0; isb" ::"r"(arm_vectors));
    else
        __asm__ volatile("msr vbar_el1,%0; isb" ::"r"(arm_vectors));
    *reg(0x30) = 0;
    *reg(0x44) = 0x7ff;
    *reg(0x24) = 13;
    *reg(0x28) = 1;
    *reg(0x2c) = 0x70;
    *reg(0x30) = 0x301;
    if (el == 4) {
        volatile uint32_t *gicd = (volatile uint32_t *)distributor,
                          *gicc = (volatile uint32_t *)arm_cpuif;
        uint64_t frequency;
        __asm__ volatile("mrs %0,cntfrq_el0" : "=r"(frequency));
        arm_interval = (unsigned)(frequency / 200);
        ((volatile uint8_t *)gicd)[0x400 + 27] = 0x80;
        gicd[0x100 / 4] = 1u << 27;
        gicd[0] |= 1;
        gicc[1] = 0xff;
        gicc[0] |= 1;
        __asm__ volatile(
            "msr cntv_tval_el0,%0; msr cntv_ctl_el0,%1; isb" ::"r"((uint64_t)arm_interval),
            "r"(1ULL));
        interrupt_idle = true;
    }
    if (port_count) {
        for (unsigned i = 0; i < port_count; i++)
            virtio_probe(virtio_ports[i]);
    } else {
        for (unsigned i = 0; i < 32; i++)
            virtio_probe(0x0a000000 + i * 0x200);
    }
}
static void idle(void) {
    if (interrupt_idle)
        __asm__ volatile("msr daifclr,#2; wfi; msr daifset,#2" ::: "memory");
    else
        __asm__ volatile("yield" ::: "memory");
}
static void cpu_info(char *out, unsigned capacity) {
    uint64_t midr;
    __asm__ volatile("mrs %0,midr_el1" : "=r"(midr));
    append(out, capacity, "implementer=");
    append_number(out, capacity, midr >> 24);
    append(out, capacity, " part=");
    append_number(out, capacity, (midr >> 4) & 4095);
}
static uint64_t millis(void) {
    uint64_t now;
    __asm__ volatile("isb; mrs %0,cntvct_el0" : "=r"(now));
    return (now - origin) / (clock_frequency / 1000);
}
static uint32_t pci_read(unsigned slot, unsigned offset) {
    return *(volatile uint32_t *)(ecam + (slot << 15) + offset);
}
static void pci_enable(unsigned slot) {
    volatile uint16_t *command = (void *)(ecam + (slot << 15) + 4);
    *command |= 6;
    __asm__ volatile("dsb sy" ::: "memory");
}
const Hardware hal = {"ARM64", "VirtIO input", "PL011 UART", init,   virtio_poll, get,       put,
                      idle,    trace,          cpu_info,     millis, pci_read,    pci_enable};
