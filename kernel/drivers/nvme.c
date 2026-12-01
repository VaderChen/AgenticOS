#include "../system.h"
/* 開機韌體已配置 PCI BAR。資料面只由核心透過提交與完成佇列存取。 */
enum { DEPTH = 16 };
typedef struct {
    uint8_t opcode, flags;
    uint16_t id;
    uint32_t nsid, reserved[2];
    uint64_t metadata, data, data2;
    uint32_t arg[6];
} Command;
typedef struct {
    uint32_t result, reserved;
    uint16_t head, queue, id, status;
} Completion;
_Static_assert(sizeof(Command) == 64 && sizeof(Completion) == 16, "NVMe ABI");
typedef struct {
    Command *submit;
    volatile Completion *complete;
    unsigned index, tail, head, phase;
    uint16_t next;
} Queue;
static volatile uint8_t *regs;
static unsigned spacing;
static uint8_t *buffer;
static Queue admin, io;
static bool failed;
static BlockDevice disk;
static volatile uint32_t *reg(unsigned offset) { return (volatile uint32_t *)(regs + offset); }
static void fence(void) { __atomic_thread_fence(__ATOMIC_SEQ_CST); }
static bool ready(unsigned expected) {
    uint64_t until = hal.millis() + 3000;
    for (unsigned i = 0; i < 10000000 && hal.millis() < until; i++)
        if ((*reg(0x1c) & 1) == expected)
            return true;
    return false;
}
static void doorbell(unsigned i, unsigned value) { *reg(0x1000 + i * spacing) = value; }
static bool issue(Queue *q, Command c) {
    if (failed)
        return false;
    c.id = ++q->next;
    q->submit[q->tail] = c;
    q->tail = (q->tail + 1) % DEPTH;
    fence();
    doorbell(q->index * 2, q->tail);
    volatile Completion *entry = &q->complete[q->head];
    uint64_t until = hal.millis() + 3000;
    for (unsigned i = 0; i < 10000000 && hal.millis() < until; i++) {
        unsigned status = entry->status;
        if ((status & 1) != q->phase)
            continue;
        fence();
        bool matched = entry->id == c.id && entry->queue == q->index;
        if (++q->head == DEPTH) {
            q->head = 0;
            q->phase ^= 1;
        }
        doorbell(q->index * 2 + 1, q->head);
        if (!matched)
            failed = true;
        return matched && !(status >> 1);
    }
    failed = true; /* 逾時後 DMA 所有權不明，本次開機停止使用該控制器。 */
    return false;
}
static bool transfer(bool write, uint64_t lba, unsigned count, void *bytes) {
    if (!count || count > 8 || count > disk.sectors || lba > disk.sectors - count)
        return false;
    Command c = {.opcode = write ? 1 : 2,
                 .nsid = 1,
                 .data = (uintptr_t)buffer,
                 .arg = {(uint32_t)lba, (uint32_t)(lba >> 32), count - 1}};
    if (write)
        memcpy(buffer, bytes, count * SECTOR);
    if (!issue(&io, c))
        return false;
    if (!write)
        memcpy(bytes, buffer, count * SECTOR);
    return true;
}
static bool flush(void) { return issue(&io, (Command){.opcode = 0, .nsid = 1}); }
const BlockDevice *platform_disk(void) {
    for (unsigned slot = 0; slot < 32; slot++) {
        if ((hal.pci_read(slot, 8) >> 8) != 0x010802)
            continue;
        uint32_t low = hal.pci_read(slot, 0x10);
        if (low & 1)
            continue;
        uintptr_t bar = low & ~15u;
        if ((low & 6) == 4)
            bar |= (uint64_t)hal.pci_read(slot, 0x14) << 32;
        if (!bar)
            continue;
        hal.pci_enable(slot);
        regs = (void *)bar;
        break;
    }
    if (!regs)
        return 0;
    uint64_t cap = *(volatile uint64_t *)regs;
    if ((cap & 65535) < DEPTH - 1 || ((cap >> 48) & 15) != 0)
        return 0;
    spacing = 4u << ((cap >> 32) & 15);
    uint8_t *pages = allocate_pages(5);
    if (!pages)
        return 0;
    memset(pages, 0, 5 * 4096);
    admin = (Queue){.submit = (void *)pages, .complete = (void *)(pages + 4096), .phase = 1};
    io = (Queue){.submit = (void *)(pages + 8192),
                 .complete = (void *)(pages + 12288),
                 .index = 1,
                 .phase = 1};
    buffer = pages + 16384;
    *reg(0x14) = 0;
    if (!ready(0))
        return 0;
    *reg(0x24) = (DEPTH - 1) | ((DEPTH - 1) << 16);
    *(volatile uint64_t *)(regs + 0x28) = (uintptr_t)admin.submit;
    *(volatile uint64_t *)(regs + 0x30) = (uintptr_t)admin.complete;
    fence();
    *reg(0x14) = 1 | (6u << 16) | (4u << 20);
    if (!ready(1))
        return 0;
    if (!issue(&admin, (Command){.opcode = 6, .data = (uintptr_t)buffer, .arg = {1}}))
        return 0;
    const char serial[] = "AGENTICOS-DATA";
    for (unsigned i = 0; i < sizeof(serial) - 1; i++)
        if (buffer[4 + i] != (uint8_t)serial[i])
            return 0;
    if (!issue(&admin, (Command){.opcode = 6, .nsid = 1, .data = (uintptr_t)buffer}))
        return 0;
    unsigned format = buffer[26] & 15, off = 128 + 4 * format;
    if (buffer[off] || buffer[off + 1] || buffer[off + 2] != 9)
        return 0;
    memcpy(&disk.sectors, buffer, 8);
    if (!issue(&admin, (Command){.opcode = 5,
                                 .data = (uintptr_t)io.complete,
                                 .arg = {1 | ((DEPTH - 1) << 16), 1}}))
        return 0;
    if (!issue(&admin, (Command){.opcode = 1,
                                 .data = (uintptr_t)io.submit,
                                 .arg = {1 | ((DEPTH - 1) << 16), 1 | (1u << 16)}}))
        return 0;
    disk.transfer = transfer;
    disk.flush = flush;
    return &disk;
}
