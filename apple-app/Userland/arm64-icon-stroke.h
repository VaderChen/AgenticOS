#include "agenticos-linux-icon-stroke.h"

_Static_assert(sizeof(Pen) == 32 && offsetof(Pen, samples) == 16 && offsetof(Pen, pitch) == 24,
               "ARM64 Linux icon pen ABI");

struct aos_icon_stroke {
    const uint8_t *code;
    size_t length;
    uint64_t calls, bytes;
};

/* 筆畫覆蓋率維持 Linux 的 8 × 8 取樣，直接更新原有遮罩。 */
static void aos_icon_stroke_hook(uc_engine *uc, uint64_t address, uint32_t size, void *opaque)
{
    (void)size;
    struct aos_icon_stroke *operation = opaque;
    const uint64_t *registers = aos_aarch64_xregs(uc->cpu->env_ptr);
    uint64_t link = registers[30], fpcr = 0;
    if (!link || link == address || link % 4 || !aos_direct_memory(uc) ||
        uc_reg_read(uc, UC_ARM64_REG_FPCR, &fpcr) != UC_ERR_OK || fpcr) {
        return;
    }
    const uint8_t *code = aos_bulk_ram(uc, address, operation->length, UC_PROT_EXEC);
    const uint8_t *parameters = aos_bulk_ram(uc, registers[0], sizeof(Pen), UC_PROT_READ);
    if (!code || !parameters || memcmp(code, operation->code, operation->length)) {
        return;
    }

    Pen pen;
    memcpy(&pen, parameters, sizeof(pen));
    uint64_t guest_samples = (uintptr_t)pen.samples;
    if (pen.s < 1 || pen.s > 256 || pen.pitch != pen.s + 4 || guest_samples % sizeof(uint64_t)) {
        return;
    }
    size_t bytes = (size_t)pen.pitch * pen.pitch * sizeof(uint64_t);
    uint8_t *samples = aos_bulk_ram(uc, guest_samples, bytes, UC_PROT_READ | UC_PROT_WRITE);
    if (!samples || (uintptr_t)samples % sizeof(uint64_t) ||
        aos_glyph_overlap(samples, bytes, parameters, sizeof(Pen)) ||
        aos_glyph_overlap(samples, bytes, code, operation->length)) {
        return;
    }

    float arguments[5];
    for (unsigned i = 0; i < 5; ++i) {
        if (uc_reg_read(uc, UC_ARM64_REG_S0 + i, &arguments[i]) != UC_ERR_OK ||
            !(arguments[i] >= -128.f && arguments[i] <= 128.f)) {
            return;
        }
    }
    if (arguments[4] <= 0 || arguments[4] > 32.f) {
        return;
    }

    pen.samples = (uint64_t *)samples;
    stroke(pen, arguments[0], arguments[1], arguments[2], arguments[3], arguments[4]);
    operation->calls++;
    operation->bytes += bytes;
    uc_reg_write(uc, UC_ARM64_REG_PC, &link);
}

UNICORN_EXPORT
uc_err uc_aos_icon_stroke_install(uc_engine *uc, uc_hook *hook, uint64_t entry, struct aos_icon_stroke *operation)
{
    if (uc->arch != UC_ARCH_ARM64 || entry % 4 || !operation ||
        !operation->code || operation->length < 64 || operation->length > 32768) {
        return UC_ERR_ARG;
    }
    return uc_hook_add(uc, hook, UC_HOOK_CODE, aos_icon_stroke_hook, operation, entry, entry);
}
