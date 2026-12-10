/* 玻璃面板的兩條取樣列已經由客體準備好。以相同的整數捨入批次混色。 */
static uint32_t aos_backdrop_blend(uint32_t old, uint32_t fg, uint32_t alpha, bool bar)
{
    const uint32_t mask = 0x00ff00ff;
    uint32_t rb = (old & mask) * (255 - alpha) + (fg & mask) * alpha + 0x00800080;
    uint32_t ga = ((old >> 8) & mask) * (255 - alpha) +
                  (((fg >> 8) & 255) | (bar ? 0xff0000 : 0)) * alpha + 0x00800080;
    rb += (rb >> 8) & mask;
    ga += (ga >> 8) & mask;
    uint32_t value = ((rb >> 8) & mask) | (ga & 0xff00ff00);
    return bar ? value : value & 0xffffff;
}

static uint32_t *aos_backdrop_view(uc_engine *uc, uint64_t base, size_t x, size_t bytes, unsigned access)
{
    if (base > UINT64_MAX - 4 * x) return NULL;
    uint8_t *memory = aos_bulk_ram(uc, base + 4 * x, bytes, access);
    return (uintptr_t)memory % 4 ? NULL : (uint32_t *)memory;
}

static void aos_backdrop_row_hook(uc_engine *uc, uint64_t address, uint32_t size, void *opaque)
{
    struct aos_glyph_row *op = opaque;
    uint64_t *r = aos_aarch64_xregs(uc->cpu->env_ptr);
    uint64_t first = r[17], end = r[2];
    if ((int64_t)r[0] < (int64_t)end) end = r[0];
    bool bar = (uint32_t)r[8] != 0;
    uint32_t alpha = r[9];
    if (end > AOS_MAX_ROW_PIXELS || first >= end || end - first < 12 ||
        (int64_t)first < (int64_t)r[1] || (uint32_t)r[27] != 1 || !r[23] ||
        alpha > 255 || (uint32_t)r[14] != 255 - alpha || (uint32_t)r[21] != 0x00ff00ff ||
        (uint32_t)r[10] != (bar ? 0xff0000u : 0) || r[29] < 0x50 || !aos_direct_memory(uc)) return;
    const uint8_t *code = aos_bulk_ram(uc, op->start, op->length, UC_PROT_EXEC);
    const uint8_t *stack = aos_bulk_ram(uc, r[29] - 0x50, sizeof(uint64_t), UC_PROT_READ);
    if (!code || !stack || memcmp(code, op->code, op->length)) return;
    uint64_t blurred;
    memcpy(&blurred, stack, sizeof blurred);
    if (blurred != r[23]) return;

    size_t pixels = end - first, bytes = pixels * 4;
    uint32_t *out = aos_backdrop_view(uc, r[3], first, bytes, UC_PROT_WRITE);
    const uint32_t *upper = aos_backdrop_view(uc, r[4], first, bytes, UC_PROT_READ);
    const uint32_t *lower = aos_backdrop_view(uc, r[5], first, bytes, UC_PROT_READ);
    if (!out || !upper || !lower || aos_glyph_overlap(out, bytes, upper, bytes) ||
        aos_glyph_overlap(out, bytes, lower, bytes) || aos_glyph_overlap(out, bytes, stack, sizeof blurred) ||
        aos_glyph_overlap(out, bytes, code, op->length)) return;

    uint32_t horizontal = r[18], step = r[24], vertical = r[11];
    bool grain = (uint32_t)r[25] != 0;
    bool used_grain = false;
    // 留下最後一個像素，由客體原始指令產生完整的暫存器與旗標狀態。
    for (size_t i = 0; i < pixels - 1; i++, horizontal += step) {
        uint32_t value = aos_backdrop_blend(upper[i], lower[i], alpha, bar);
        if (grain) {
            uint32_t seed = horizontal ^ vertical;
            unsigned tone = (seed ^ (seed >> 16)) & 3;
            if (tone != 1) {
                value = aos_backdrop_blend(value, tone ? 0xffffff : 0, 3, bar);
                used_grain = true;
            }
        }
        out[i] = value;
    }
    if (used_grain) r[28] = 252;
    r[17] = end - 1;
    r[18] = horizontal;
    r[6] = upper[pixels - 1];
    op->calls++;
    op->bytes += (pixels - 1) * 4;
    uc_reg_write(uc, UC_ARM64_REG_PC, &op->resume);
}

UNICORN_EXPORT
uc_err uc_aos_backdrop_row_install(uc_engine *uc, uc_hook *hook, uint64_t entry, struct aos_glyph_row *op)
{
    if (uc->arch != UC_ARCH_ARM64 || !op || !op->code || op->length != 0x180 || op->start % 4 ||
        entry - op->start != 0x30 || op->resume - entry != 4) return UC_ERR_ARG;
    return uc_hook_add(uc, hook, UC_HOOK_CODE, aos_backdrop_row_hook, op, entry, entry);
}

/* 以八個邏輯像素為一組，從已模糊的相鄰樣本內插。玻璃折射只移動兩側取樣點。 */
static void aos_backdrop_samples_hook(uc_engine *uc, uint64_t address, uint32_t size, void *opaque)
{
    struct aos_glyph_row *op = opaque;
    uint64_t *r = aos_aarch64_xregs(uc->cpu->env_ptr);
    uint64_t span = r[13];
    bool bar = (uint32_t)r[10] != 0;
    if (span < 8 || span > AOS_MAX_ROW_PIXELS || r[9] != 0 || (uint32_t)r[8] != span - 1 ||
        (uint32_t)r[11] != 0xff00ff || (uint32_t)r[12] != 0x800080 ||
        (uint32_t)r[14] != 0u - (uint32_t)span || (uint32_t)r[15] != (bar ? 0xff0000u : 0) ||
        (uint32_t)r[16] != 10 || (uint32_t)r[17] != 0x55555556 || (uint32_t)r[18] != (uint32_t)-11 ||
        !aos_direct_memory(uc)) return;
    const uint8_t *code = aos_bulk_ram(uc, address, op->length, UC_PROT_EXEC);
    size_t sample_bytes = ((span - 1) / 8 + 2) * sizeof(uint32_t);
    const uint32_t *samples = aos_backdrop_view(uc, r[1], 0, sample_bytes, UC_PROT_READ);
    uint32_t *out = aos_backdrop_view(uc, r[0], 0, span * sizeof(uint32_t), UC_PROT_WRITE);
    if (!code || !samples || !out || memcmp(code, op->code, op->length) ||
        aos_glyph_overlap(out, span * 4, samples, sample_bytes) || aos_glyph_overlap(out, span * 4, code, op->length)) return;

    int last = (int)span - 1;
    bool refract = (r[3] & 1) != 0;
    for (int n = 0; n < last; ++n) {
        int x = n;
        if (refract) {
            int left = MAX(10 - n, 0), right = MIN(MAX(n - last + 10, 0), 10);
            x = MIN(MAX(n + left / 3 - right / 3, 0), last);
        }
        out[n] = aos_backdrop_blend(samples[x / 8], samples[x / 8 + 1], (x % 8) * 32, bar);
    }
    // 原始迴圈處理末像素，並還原保存的 X19 與堆疊。
    r[0] += last * sizeof(uint32_t);
    r[9] = last;
    r[14] = (uint32_t)r[14] + (uint32_t)last;
    r[16] = (uint32_t)r[16] - (uint32_t)last;
    op->calls++;
    op->bytes += last * sizeof(uint32_t);
    uc_reg_write(uc, UC_ARM64_REG_PC, &op->resume);
}

UNICORN_EXPORT
uc_err uc_aos_backdrop_samples_install(uc_engine *uc, uc_hook *hook, uint64_t entry, struct aos_glyph_row *op)
{
    if (uc->arch != UC_ARCH_ARM64 || !op || !op->code || op->length != 53 * 4 ||
        entry % 4 || entry != op->start || op->resume - entry != 44 * 4) return UC_ERR_ARG;
    return uc_hook_add(uc, hook, UC_HOOK_CODE, aos_backdrop_samples_hook, op, entry, entry);
}
