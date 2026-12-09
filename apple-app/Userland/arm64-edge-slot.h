struct aos_edge_slot {
    const uint8_t *code;
    size_t length;
    uint64_t calls, bytes;
    uint64_t index, columns, slots, tiles;
};

static bool aos_find_edge_slot(uc_engine *uc, struct aos_edge_slot *operation,
                               uint32_t x, uint32_t y, bool create, uint64_t *result)
{
    const uint8_t *value = aos_bulk_ram(uc, operation->index, sizeof(uint64_t), UC_PROT_READ);
    if (!value) {
        return false;
    }
    uint64_t index;
    memcpy(&index, value, sizeof(index));
    if (!index) {
        return true;
    }
    const uint8_t *columns_address = aos_bulk_ram(uc, operation->columns, sizeof(uint32_t), UC_PROT_READ);
    const uint8_t *slots_address = aos_bulk_ram(uc, operation->slots, sizeof(uint32_t), UC_PROT_READ);
    if (!columns_address || !slots_address) {
        return false;
    }
    uint32_t columns, slots;
    memcpy(&columns, columns_address, sizeof(columns));
    memcpy(&slots, slots_address, sizeof(slots));
    uint32_t row = y / AOS_EDGE_TILE_WIDTH, column = x / AOS_EDGE_TILE_WIDTH;
    if (columns > AOS_MAX_TILE_COLUMNS || slots > UINT16_MAX ||
        column >= columns || row >= AOS_MAX_TILE_COLUMNS || row * columns + column >= slots) {
        return false;
    }

    uint64_t offset = (row * columns + column) * sizeof(uint16_t);
    if (index > UINT64_MAX - offset || index % sizeof(uint16_t)) {
        return false;
    }
    uint8_t *index_entry = aos_bulk_ram(uc, index + offset, sizeof(uint16_t), UC_PROT_READ);
    if (!index_entry) {
        return false;
    }
    uint16_t id;
    memcpy(&id, index_entry, sizeof(id));
    // 缺少圖磚時，由 Linux 維護配置、涵蓋區間與失敗行為。
    if (!id) {
        return !create;
    }
    const uint8_t *tiles_address = aos_bulk_ram(uc, operation->tiles, sizeof(uint64_t), UC_PROT_READ);
    if (!tiles_address) {
        return false;
    }
    uint64_t tiles;
    memcpy(&tiles, tiles_address, sizeof(tiles));
    if (!tiles || tiles % sizeof(uint32_t)) {
        return false;
    }

    unsigned cell = (y % AOS_EDGE_TILE_WIDTH) * AOS_EDGE_TILE_WIDTH + x % AOS_EDGE_TILE_WIDTH;
    uint64_t location = (id - 1) * AOS_EDGE_TILE_BYTES + cell * sizeof(uint32_t);
    if (tiles > UINT64_MAX - location) {
        return false;
    }
    *result = tiles + location;
    return true;
}

static void aos_edge_slot_hook(uc_engine *uc, uint64_t address, uint32_t size, void *opaque)
{
    (void)size;
    struct aos_edge_slot *operation = opaque;
    const uint64_t *registers = aos_aarch64_xregs(uc->cpu->env_ptr);
    uint64_t link = registers[30];
    if (!link || link == address || link % 4 || !aos_direct_memory(uc)) {
        return;
    }
    const uint8_t *code = aos_bulk_ram(uc, address, operation->length, UC_PROT_EXEC);
    uint64_t result = 0;
    if (!code || memcmp(code, operation->code, operation->length) ||
        !aos_find_edge_slot(uc, operation, registers[0], registers[1], registers[2] & 1, &result)) {
        return;
    }
    operation->calls++;
    uc_reg_write(uc, UC_ARM64_REG_X0, &result);
    uc_reg_write(uc, UC_ARM64_REG_PC, &link);
}

UNICORN_EXPORT
uc_err uc_aos_edge_slot_install(uc_engine *uc, uc_hook *hook, uint64_t entry, struct aos_edge_slot *operation)
{
    if (uc->arch != UC_ARCH_ARM64 || entry % 4 || !operation ||
        !operation->code || operation->length < 64 || operation->length > 32768) {
        return UC_ERR_ARG;
    }
    return uc_hook_add(uc, hook, UC_HOOK_CODE, aos_edge_slot_hook, operation, entry, entry);
}
