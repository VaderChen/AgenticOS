struct aos_coverage_tail {
    const uint8_t *code;
    size_t length;
    uint64_t calls, bytes;
    uint64_t index, columns, slots, tiles;
    uint64_t edges, count, capacity, bar, resume;
};

struct aos_coverage_edge {
    uint16_t x, y;
    uint32_t expected;
    uint32_t quadrants[4];
};
_Static_assert(sizeof(struct aos_coverage_edge) == 24, "ARM64 Linux edge pixel ABI");

struct aos_coverage_sample {
    uint32_t x, y, original, background, foreground, mixed;
    uint64_t mask;
    bool bar;
};

static void aos_glyph_pixels(uint32_t *pixels, const uint8_t *alpha, size_t count, uint32_t solid, bool bar);

/* 共用已裁切像素的混色與寫入。需要配置或擴張時，由 Linux 處理。 */
static bool aos_commit_coverage(uc_engine *uc, const struct aos_coverage_tail *operation,
                                const uint8_t *code, size_t length, uint8_t *pixel,
                                const struct aos_coverage_sample *sample)
{
    struct aos_edge_slot lookup = {
        .index = operation->index, .columns = operation->columns, .slots = operation->slots, .tiles = operation->tiles,
    };
    uint64_t slot_address = 0;
    if (!aos_find_edge_slot(uc, &lookup, sample->x, sample->y, true, &slot_address) ||
        !slot_address || slot_address % sizeof(uint32_t)) {
        return false;
    }

    uint8_t *slot = aos_bulk_ram(uc, slot_address, 4, UC_PROT_READ);
    uint8_t *count_address = aos_bulk_ram(uc, operation->count, 4, UC_PROT_READ);
    const uint8_t *edges_address = aos_bulk_ram(uc, operation->edges, 8, UC_PROT_READ);
    if (!slot || !count_address || !edges_address || aos_glyph_overlap(slot, 4, pixel, 4) ||
        aos_glyph_overlap(count_address, 4, pixel, 4)) {
        return false;
    }
    uint64_t edges;
    uint32_t edge_count, id;
    memcpy(&edges, edges_address, sizeof(edges));
    memcpy(&edge_count, count_address, sizeof(edge_count));
    memcpy(&id, slot, sizeof(id));
    if (!edges || edges % 4 || id > edge_count || edge_count >= (1u << 24)) {
        return false;
    }

    struct aos_coverage_edge edge = {0};
    uint8_t *record = NULL;
    bool create = !id;
    if (!create) {
        uint64_t offset = (id - 1) * sizeof(edge);
        if (edges > UINT64_MAX - offset) {
            return false;
        }
        record = aos_bulk_ram(uc, edges + offset, sizeof(edge), UC_PROT_READ | UC_PROT_WRITE);
        if (!record) {
            return false;
        }
        memcpy(&edge, record, sizeof(edge));
        create = edge.expected != sample->original;
    }
    if (create) {
        const uint8_t *capacity_address = aos_bulk_ram(uc, operation->capacity, 4, UC_PROT_READ);
        if (!capacity_address) {
            return false;
        }
        uint32_t capacity;
        memcpy(&capacity, capacity_address, sizeof(capacity));
        uint64_t offset = edge_count * sizeof(edge);
        if (edge_count >= capacity || edges > UINT64_MAX - offset ||
            !aos_bulk_ram(uc, slot_address, 4, UC_PROT_WRITE) ||
            !aos_bulk_ram(uc, operation->count, 4, UC_PROT_WRITE)) {
            return false;
        }
        record = aos_bulk_ram(uc, edges + offset, sizeof(edge), UC_PROT_WRITE);
        if (!record || aos_glyph_overlap(slot, 4, count_address, 4) ||
            aos_glyph_overlap(slot, 4, code, length) || aos_glyph_overlap(count_address, 4, code, length)) {
            return false;
        }
        uint32_t bg = sample->background;
        edge = (struct aos_coverage_edge){sample->x, sample->y, 0, {bg, bg, bg, bg}};
        id = edge_count + 1;
    }
    if (aos_glyph_overlap(record, sizeof(edge), code, length) ||
        aos_glyph_overlap(record, sizeof(edge), pixel, 4) ||
        aos_glyph_overlap(record, sizeof(edge), slot, 4) ||
        aos_glyph_overlap(record, sizeof(edge), count_address, 4)) {
        return false;
    }
    edge.expected = sample->mixed;
    uint32_t ga = ((sample->foreground >> 8) & 255) | (sample->bar ? 0xff0000 : 0);
    aos_coverage_mix_quadrants(edge.quadrants, sample->mask, sample->foreground & aos_channel_mask, ga, sample->bar);
    memcpy(pixel, &sample->mixed, sizeof(sample->mixed));
    if (create) {
        memcpy(count_address, &id, sizeof(id));
        memcpy(slot, &id, sizeof(id));
    }
    memcpy(record, &edge, sizeof(edge));
    return true;
}

/* 主題色、畫布色序、底圖索引及裁切已由客體解析，沿用其結果。 */
static void aos_resolved_coverage_hook(uc_engine *uc, uint64_t address, uint32_t size, void *opaque)
{
    struct aos_coverage_tail *op = opaque;
    const uint64_t *r = aos_aarch64_xregs(uc->cpu->env_ptr);
    uint64_t x = r[19], y = r[20], mask = r[23], sp = r[31];
    uint32_t fg = (uint32_t)r[0], bg = (uint32_t)r[28];
    if (x >= 4096 || y >= 4096 || !mask || mask == UINT64_MAX || mask != r[9] ||
        fg > 0xffffff || r[8] > 1 || (uint32_t)r[10] != (r[8] ? 0xff0000u : 0) ||
        sp > UINT64_MAX - 16 || !aos_direct_memory(uc)) return;
    const uint8_t *code = aos_bulk_ram(uc, address, op->length, UC_PROT_EXEC);
    const uint8_t *bar = aos_bulk_ram(uc, op->bar, 1, UC_PROT_READ);
    const uint8_t *saved = aos_bulk_ram(uc, sp + 8, sizeof(uint64_t), UC_PROT_READ);
    if (!code || !bar || *bar != r[8] || !saved || memcmp(code, op->code, op->length)) return;
    uint64_t row;
    memcpy(&row, saved, sizeof(row));
    if (row % 4 || row > UINT64_MAX - x * 4) return;
    uint8_t *pixel = aos_bulk_ram(uc, row + x * 4, 4, UC_PROT_READ | UC_PROT_WRITE);
    if (!pixel || aos_glyph_overlap(pixel, 4, code, op->length) ||
        aos_glyph_overlap(pixel, 4, saved, sizeof(row)) || aos_glyph_overlap(pixel, 4, bar, 1)) return;
    uint32_t original;
    memcpy(&original, pixel, sizeof(original));
    if (original != (uint32_t)r[22]) return;
    unsigned alpha = (__builtin_popcountll(mask) * 255 + 32) / 64;
    uint32_t ga = (uint32_t)r[10] | ((fg >> 8) & 255);
    uint32_t mixed = aos_blend_pixel(bg, fg & aos_channel_mask, ga, alpha, *bar);
    struct aos_coverage_sample sample = {(uint32_t)x, (uint32_t)y, original, bg, fg, mixed, mask, *bar};
    if (aos_commit_coverage(uc, op, code, op->length, pixel, &sample)) {
        op->calls++;
        op->bytes += sizeof(struct aos_coverage_edge);
        uc_reg_write(uc, UC_ARM64_REG_PC, &op->resume);
    }
}

UNICORN_EXPORT
uc_err uc_aos_resolved_coverage_install(uc_engine *uc, uc_hook *hook, uint64_t entry,
                                        struct aos_coverage_tail *op)
{
    if (uc->arch != UC_ARCH_ARM64 || entry % 4 || !op || !op->code ||
        op->length != 177 * 4 || op->resume - entry != 169 * 4) return UC_ERR_ARG;
    return uc_hook_add(uc, hook, UC_HOOK_CODE, aos_resolved_coverage_hook, op, entry, entry);
}

static bool aos_finish_coverage(uc_engine *uc, uint64_t address, struct aos_coverage_tail *operation,
                                uint8_t *pixel, uint32_t mixed)
{
    const uint64_t *r = aos_aarch64_xregs(uc->cpu->env_ptr);
    if (r[19] >= 4096 || r[20] >= 4096 || !r[3] || r[3] == UINT64_MAX || operation->length != 141 * 4 ||
        operation->resume <= address || operation->resume - address != 130 * 4) {
        return false;
    }
    const uint8_t *code = aos_bulk_ram(uc, address, operation->length, UC_PROT_EXEC);
    const uint8_t *bar = aos_bulk_ram(uc, operation->bar, 1, UC_PROT_READ);
    if (!code || !bar || *bar != r[8] || memcmp(code, operation->code, operation->length)) {
        return false;
    }
    struct aos_coverage_sample sample = {r[19], r[20], r[22], r[27], r[2], mixed, r[3], *bar};
    if (!aos_commit_coverage(uc, operation, code, operation->length, pixel, &sample)) {
        return false;
    }
    operation->calls++;
    operation->bytes += sizeof(struct aos_coverage_edge);
    uc_reg_write(uc, UC_ARM64_REG_PC, &operation->resume);
    return true;
}

enum { AOS_COVERAGE_TX, AOS_COVERAGE_TY, AOS_COVERAGE_WIDTH, AOS_COVERAGE_HEIGHT,
       AOS_COVERAGE_CW, AOS_COVERAGE_CX, AOS_COVERAGE_CY, AOS_COVERAGE_CH,
       AOS_COVERAGE_CANVAS, AOS_COVERAGE_DISPLAY, AOS_COVERAGE_LAYERS, AOS_COVERAGE_FIELDS };

struct aos_coverage_entry {
    const uint8_t *code;
    size_t length;
    uint64_t calls, bytes;
    uint64_t layout, bar_height;
    uint32_t layout_length, offsets[AOS_COVERAGE_FIELDS];
    const struct aos_coverage_tail *tail;
};

static void aos_coverage_entry_hook(uc_engine *uc, uint64_t address, uint32_t size, void *opaque)
{
    (void)size;
    struct aos_coverage_entry *operation = opaque;
    const uint64_t *r = aos_aarch64_xregs(uc->cpu->env_ptr);
    uint64_t mask = r[3], link = r[30];
    uint32_t foreground = r[2];
    if (!mask || mask == UINT64_MAX || foreground > 0xffffff || !link || link == address ||
        link % 4 || !aos_direct_memory(uc)) {
        return;
    }
    const uint8_t *code = aos_bulk_ram(uc, address, operation->length, UC_PROT_EXEC);
    const uint8_t *layout = aos_bulk_ram(uc, operation->layout, operation->layout_length, UC_PROT_READ);
    const uint8_t *bar = aos_bulk_ram(uc, operation->tail->bar, 1, UC_PROT_READ);
    if (!code || !layout || !bar || *bar > 1 || memcmp(code, operation->code, operation->length)) {
        return;
    }

    int32_t geometry[AOS_COVERAGE_CANVAS];
    for (unsigned i = 0; i < ARRAY_SIZE(geometry); ++i) {
        memcpy(&geometry[i], layout + operation->offsets[i], sizeof(geometry[i]));
    }
    int64_t x = (int32_t)r[0] + (int64_t)geometry[AOS_COVERAGE_TX];
    int64_t y = (int32_t)r[1] + (int64_t)geometry[AOS_COVERAGE_TY];
    int width = geometry[AOS_COVERAGE_WIDTH], height = geometry[AOS_COVERAGE_HEIGHT];
    if (width < 1 || height < 1 || width > 4096 || height > 4096 || x < 0 || y < 0 || x >= width || y >= height) {
        return;
    }
    int cw = geometry[AOS_COVERAGE_CW], cx = geometry[AOS_COVERAGE_CX];
    int cy = geometry[AOS_COVERAGE_CY], ch = geometry[AOS_COVERAGE_CH];
    if (cw > 0 && (x < cx || x >= (int64_t)cx + cw || y < cy || y >= (int64_t)cy + ch)) {
        return;
    }

    uint64_t canvas, display;
    memcpy(&canvas, layout + operation->offsets[AOS_COVERAGE_CANVAS], sizeof(canvas));
    memcpy(&display, layout + operation->offsets[AOS_COVERAGE_DISPLAY], sizeof(display));
    if (!canvas || canvas % 4 || !display || display > UINT64_MAX - 16) return;
    const uint8_t *format = aos_bulk_ram(uc, display + 16, 5, UC_PROT_READ);
    if (!format || format[4] > 1) return;
    uint32_t stride = (uint32_t)width, bar_height = 0;
    const uint8_t *bar_height_address = NULL;
    if (*bar) {
        memcpy(&stride, format, sizeof(stride));
    } else {
        bar_height_address = aos_bulk_ram(uc, operation->bar_height, 4, UC_PROT_READ);
        if (!bar_height_address) return;
        memcpy(&bar_height, bar_height_address, sizeof(bar_height));
    }
    if (stride < (uint32_t)width || stride > 4096 || bar_height >= 4096 || y + bar_height >= 4096) return;
    uint64_t offset = ((uint64_t)y * stride + (uint64_t)x) * 4;
    if (canvas > UINT64_MAX - offset) return;
    uint8_t *pixel = aos_bulk_ram(uc, canvas + offset, 4, UC_PROT_READ | UC_PROT_WRITE);
    if (!pixel || aos_glyph_overlap(pixel, 4, layout, operation->layout_length) ||
        aos_glyph_overlap(pixel, 4, code, operation->length) || aos_glyph_overlap(pixel, 4, bar, 1) ||
        aos_glyph_overlap(pixel, 4, format, 5) ||
        (bar_height_address && aos_glyph_overlap(pixel, 4, bar_height_address, 4))) {
        return;
    }
    uint32_t original;
    memcpy(&original, pixel, sizeof(original));
    uint32_t background = original;
    if (!*bar) {
        background &= 0xffffff;
        if (original >> 24 == 254) {
            uint32_t layers;
            memcpy(&layers, layout + operation->offsets[AOS_COVERAGE_LAYERS], sizeof(layers));
            if (background < layers) return;
        }
    }
    if (format[4]) {
        foreground = (foreground >> 16) | ((foreground & 255) << 16) | (foreground & 0xff00);
    }
    unsigned alpha = (__builtin_popcountll(mask) * 255 + 32) / 64;
    uint32_t ga = ((foreground >> 8) & 255) | (*bar ? 0xff0000 : 0);
    uint32_t mixed = aos_blend_pixel(background, foreground & aos_channel_mask, ga, alpha, *bar);
    struct aos_coverage_sample sample = {(uint32_t)x, (uint32_t)y + bar_height, original, background,
                                         foreground, mixed, mask, *bar};
    if (aos_commit_coverage(uc, operation->tail, code, operation->length, pixel, &sample)) {
        operation->calls++;
        operation->bytes += sizeof(struct aos_coverage_edge);
        uc_reg_write(uc, UC_ARM64_REG_PC, &link);
    }
}

UNICORN_EXPORT
uc_err uc_aos_coverage_entry_install(uc_engine *uc, uc_hook *hook, uint64_t entry, struct aos_coverage_entry *operation)
{
    if (uc->arch != UC_ARCH_ARM64 || entry % 4 || !operation || !operation->tail || !operation->code ||
        operation->length != (104 + 41 + 141) * 4 || !operation->layout_length || operation->layout_length > 4096) {
        return UC_ERR_ARG;
    }
    for (unsigned i = 0; i < AOS_COVERAGE_FIELDS; ++i) {
        unsigned width = i == AOS_COVERAGE_CANVAS || i == AOS_COVERAGE_DISPLAY ? 8 : 4;
        if ((uint64_t)operation->offsets[i] + width > operation->layout_length) return UC_ERR_ARG;
    }
    return uc_hook_add(uc, hook, UC_HOOK_CODE, aos_coverage_entry_hook, operation, entry, entry);
}

static void aos_glyph_pixels(uint32_t *pixels, const uint8_t *alpha, size_t count, uint32_t solid, bool bar);

/* 在 Linux 函式入口取參數。留有四象限輪廓或需替換圖層索引時交回 Linux。 */
static void aos_bold_glyph_entry_hook(uc_engine *uc, uint64_t address, uint32_t size, void *opaque)
{
    (void)size;
    struct aos_coverage_entry *op = opaque;
    const uint64_t *r = aos_aarch64_xregs(uc->cpu->env_ptr);
    uint64_t link = r[30];
    uint32_t rgb = r[2];
    int32_t glyph_width = (int32_t)r[4];
    if (!link || link % 4 || link == address || rgb > 0xffffff || glyph_width <= 0 ||
        glyph_width > AOS_MAX_ROW_PIXELS || !aos_direct_memory(uc)) return;

    const uint8_t *code = aos_bulk_ram(uc, address, op->length, UC_PROT_EXEC);
    const uint8_t *layout = aos_bulk_ram(uc, op->layout, op->layout_length, UC_PROT_READ);
    const uint8_t *bar = aos_bulk_ram(uc, op->tail->bar, 1, UC_PROT_READ);
    if (!code || !layout || !bar || *bar > 1 || memcmp(code, op->code, op->length)) return;

    int32_t geometry[AOS_COVERAGE_CANVAS];
    for (unsigned i = 0; i < ARRAY_SIZE(geometry); ++i)
        memcpy(&geometry[i], layout + op->offsets[i], sizeof(geometry[i]));
    int64_t x = (int32_t)r[0] + (int64_t)geometry[AOS_COVERAGE_TX];
    int64_t y = (int32_t)r[1] + (int64_t)geometry[AOS_COVERAGE_TY];
    int width = geometry[AOS_COVERAGE_WIDTH], height = geometry[AOS_COVERAGE_HEIGHT];
    int cw = geometry[AOS_COVERAGE_CW], cx = geometry[AOS_COVERAGE_CX];
    int cy = geometry[AOS_COVERAGE_CY], ch = geometry[AOS_COVERAGE_CH];
    int64_t glyph_end = x + glyph_width;
    if (width < 1 || width > AOS_MAX_ROW_PIXELS || height < 1 || height > AOS_MAX_ROW_PIXELS ||
        x < INT32_MIN || glyph_end >= INT32_MAX || y < 0 || y >= height ||
        (cw > 0 && (y < cy || y >= (int64_t)cy + ch))) return;
    int64_t left = MAX(x, cw > 0 ? MAX(0, cx) : 0);
    int64_t right = MIN(glyph_end + 1, cw > 0 ? MIN(width, (int64_t)cx + cw) : width);
    if (right <= left) return;

    uint64_t canvas, display;
    uint32_t layers;
    memcpy(&canvas, layout + op->offsets[AOS_COVERAGE_CANVAS], sizeof(canvas));
    memcpy(&display, layout + op->offsets[AOS_COVERAGE_DISPLAY], sizeof(display));
    memcpy(&layers, layout + op->offsets[AOS_COVERAGE_LAYERS], sizeof(layers));
    if (!canvas || canvas % 4 || !display || display > UINT64_MAX - 16) return;
    const uint8_t *format = aos_bulk_ram(uc, display + 16, 5, UC_PROT_READ);
    if (!format || format[4] > 1) return;
    const uint8_t *height_address = NULL;
    uint32_t stride = width, bar_height = 0;
    if (*bar) {
        memcpy(&stride, format, sizeof(stride));
    } else {
        height_address = aos_bulk_ram(uc, op->bar_height, 4, UC_PROT_READ);
        if (!height_address) return;
        memcpy(&bar_height, height_address, sizeof(bar_height));
    }
    if (stride < (uint32_t)width || stride > AOS_MAX_ROW_PIXELS || bar_height >= AOS_MAX_ROW_PIXELS ||
        y + bar_height >= AOS_MAX_ROW_PIXELS) return;

    size_t count = right - left, bytes = count * sizeof(uint32_t);
    bool previous = left > x;
    size_t samples = MIN(right, glyph_end) - left;
    uint64_t offset = ((uint64_t)y * stride + left) * sizeof(uint32_t);
    uint64_t first_alpha = left - x - previous;
    if (canvas > UINT64_MAX - offset || r[3] > UINT64_MAX - first_alpha) return;
    uint32_t *pixels = (uint32_t *)aos_bulk_ram(uc, canvas + offset, bytes, UC_PROT_READ | UC_PROT_WRITE);
    const uint8_t *alpha = aos_bulk_ram(uc, r[3] + first_alpha, samples + previous, UC_PROT_READ);
    if (!pixels || (uintptr_t)pixels % 4 || !alpha ||
        aos_glyph_overlap(pixels, bytes, alpha, samples + previous) ||
        aos_glyph_overlap(pixels, bytes, code, op->length) ||
        aos_glyph_overlap(pixels, bytes, layout, op->layout_length) ||
        aos_glyph_overlap(pixels, bytes, format, 5) || aos_glyph_overlap(pixels, bytes, bar, 1) ||
        (height_address && aos_glyph_overlap(pixels, bytes, height_address, 4))) return;
    const uint8_t *count_address = aos_bulk_ram(uc, op->tail->count, 4, UC_PROT_READ);
    if (!count_address || aos_glyph_overlap(pixels, bytes, count_address, 4)) return;
    uint32_t edge_count;
    memcpy(&edge_count, count_address, sizeof(edge_count));
    if (edge_count) {
        const uint8_t *index_address = aos_bulk_ram(uc, op->tail->index, 8, UC_PROT_READ);
        if (!index_address || aos_glyph_overlap(pixels, bytes, index_address, 8)) return;
        uint64_t index;
        memcpy(&index, index_address, sizeof(index));
        if (index) {
            const uint8_t *columns_address = aos_bulk_ram(uc, op->tail->columns, 4, UC_PROT_READ);
            if (!columns_address || (index % 2) || aos_glyph_overlap(pixels, bytes, columns_address, 4)) return;
            uint32_t columns;
            memcpy(&columns, columns_address, sizeof(columns));
            uint32_t first = left / AOS_EDGE_TILE_WIDTH, last = (right - 1) / AOS_EDGE_TILE_WIDTH;
            if (last >= columns || columns > AOS_MAX_TILE_COLUMNS) return;
            uint64_t index_offset = ((y + bar_height) / AOS_EDGE_TILE_WIDTH * columns + first) * sizeof(uint16_t);
            size_t indices_bytes = (last - first + 1) * sizeof(uint16_t);
            if (index > UINT64_MAX - index_offset) return;
            const uint8_t *indices = aos_bulk_ram(uc, index + index_offset, indices_bytes, UC_PROT_READ);
            if (!indices || aos_glyph_overlap(pixels, bytes, indices, indices_bytes)) return;
            for (size_t i = 0; i < indices_bytes; ++i) if (indices[i]) return;
        }
    }
    if (!*bar && layers) {
        for (size_t i = 0; i < count; ++i)
            if (pixels[i] >> 24 == 254 && (pixels[i] & 0xffffff) < layers) return;
    }

    if (format[4]) rgb = (rgb >> 16) | ((rgb & 255) << 16) | (rgb & 0xff00);
    uint32_t solid = rgb | (*bar ? 0xff000000u : 0);
    if (previous) aos_glyph_pixels(pixels, alpha, 1, solid, *bar);
    if (count > 1) aos_glyph_pixels(pixels + 1, alpha + previous, count - 1, solid, *bar);
    if (samples) aos_glyph_pixels(pixels, alpha + previous, samples, solid, *bar);
    op->calls++;
    op->bytes += bytes;
    uc_reg_write(uc, UC_ARM64_REG_PC, &link);
}

UNICORN_EXPORT
uc_err uc_aos_bold_glyph_entry_install(uc_engine *uc, uc_hook *hook, uint64_t entry, struct aos_coverage_entry *op)
{
    if (uc->arch != UC_ARCH_ARM64 || entry % 4 || !op || !op->code || !op->tail ||
        op->length != 0x610 || !op->layout_length || op->layout_length > 4096) return UC_ERR_ARG;
    for (unsigned i = 0; i < AOS_COVERAGE_FIELDS; ++i) {
        unsigned width = i == AOS_COVERAGE_CANVAS || i == AOS_COVERAGE_DISPLAY ? 8 : 4;
        if ((uint64_t)op->offsets[i] + width > op->layout_length) return UC_ERR_ARG;
    }
    return uc_hook_add(uc, hook, UC_HOOK_CODE, aos_bold_glyph_entry_hook, op, entry, entry);
}
