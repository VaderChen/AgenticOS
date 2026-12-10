/* 已裁切的二維遮罩在同一次呼叫內完成混色，保留每列間距與透明像素。 */
struct aos_alpha_mask {
    const uint8_t *code;
    size_t length;
    uint64_t calls, bytes;
};
static void aos_glyph_pixels(uint32_t *, const uint8_t *, size_t, uint32_t, bool);

static void aos_alpha_mask_hook(uc_engine *uc, uint64_t address, uint32_t size, void *opaque)
{
    struct aos_alpha_mask *op = opaque;
    uint64_t *r = aos_aarch64_xregs(uc->cpu->env_ptr);
    uint32_t w = r[2], h = r[3], stride = r[4], pitch = r[5], solid = r[6];
    uint64_t link = r[30];
    if (!w || !h || w > stride || w > pitch || stride > 16384 || pitch > 4096 ||
        h > 4096 || w * h > 1048576 || (solid >> 24 != 0 && solid >> 24 != 255) ||
        r[0] % 4 || link % 4 || link == address || !aos_direct_memory(uc)) return;
    size_t dest_bytes = ((size_t)(h - 1) * stride + w) * sizeof(uint32_t);
    size_t mask_bytes = (size_t)(h - 1) * pitch + w;
    const uint8_t *code = aos_bulk_ram(uc, address, op->length, UC_PROT_EXEC);
    uint32_t *dest = (uint32_t *)aos_bulk_ram(uc, r[0], dest_bytes, UC_PROT_READ | UC_PROT_WRITE);
    const uint8_t *mask = aos_bulk_ram(uc, r[1], mask_bytes, UC_PROT_READ);
    if (!code || !dest || (uintptr_t)dest % 4 || !mask || memcmp(code, op->code, op->length) ||
        aos_glyph_overlap(dest, dest_bytes, code, op->length) ||
        aos_glyph_overlap(dest, dest_bytes, mask, mask_bytes)) return;
    for (size_t y = 0; y < h; ++y)
        aos_glyph_pixels(dest + y * stride, mask + y * pitch, w, solid, solid >> 24 == 255);
    op->calls++;
    op->bytes += (uint64_t)w * h * sizeof(uint32_t);
    uc_reg_write(uc, UC_ARM64_REG_PC, &link);
}

UNICORN_EXPORT
uc_err uc_aos_alpha_mask_install(uc_engine *uc, uc_hook *hook, uint64_t entry, struct aos_alpha_mask *op)
{
    if (uc->arch != UC_ARCH_ARM64 || !op || !op->code || !op->length ||
        op->length > 2048 || op->length % 4 || entry % 4) return UC_ERR_ARG;
    return uc_hook_add(uc, hook, UC_HOOK_CODE, aos_alpha_mask_hook, op, entry, entry);
}
