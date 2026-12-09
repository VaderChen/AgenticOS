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
