#include "agenticos-video-blend-row.h"
#include "agenticos-graphics/image-scale.h"

_Static_assert(sizeof(struct GraphicsImageScale) == 40, "ARM64 Linux image scale ABI");

/* 整個可見影像區塊共用同一張取樣表。每一個位址範圍通過檢查後才寫入畫布。 */
static void aos_scale_bitmap_hook(uc_engine *uc, uint64_t address, uint32_t size, void *opaque)
{
    struct aos_video_blend_row *op = opaque;
    const uint64_t *regs = aos_aarch64_xregs(uc->cpu->env_ptr);
    uint64_t link = regs[30];
    if (!link || link == address || link % 4 || !aos_direct_memory(uc)) return;
    const uint8_t *code = aos_bulk_ram(uc, address, op->length, UC_PROT_EXEC);
    const uint8_t *plan = aos_bulk_ram(uc, regs[2], sizeof(struct GraphicsImageScale), UC_PROT_READ);
    if (!code || !plan || memcmp(code, op->code, op->length)) return;

    struct GraphicsImageScale scale;
    memcpy(&scale, plan, sizeof scale);
    struct ImageSamples rows = scale.rows;
    unsigned width = scale.width, height = scale.height, stride = scale.stride;
    uint64_t source_count = (uint64_t)scale.source_width * scale.source_height;
    if (width < 32 || width > AOS_MAX_ROW_PIXELS || height < 2 || height > AOS_MAX_ROW_PIXELS ||
        stride < width || stride > AOS_MAX_ROW_PIXELS || !source_count || source_count > GFX_LAYER_INDEX_COUNT ||
        !rows.extent || rows.extent > INT32_MAX || rows.remainder >= rows.extent || rows.fraction >= rows.extent)
        return;
    const uint64_t lines = height - 1;
    const uint64_t last = rows.index + lines * rows.step + (rows.remainder + lines * rows.fraction) / rows.extent;
    if (last >= scale.source_height) return;

    const size_t extent = (lines * stride + width) * sizeof(uint32_t);
    const size_t source_bytes = (size_t)source_count * sizeof(uint32_t);
    const size_t column_bytes = width * sizeof(uint32_t);
    uint32_t *out = (void *)aos_bulk_ram(uc, regs[0], extent, UC_PROT_READ | UC_PROT_WRITE);
    const uint32_t *columns = (void *)aos_bulk_ram(uc, regs[1], column_bytes, UC_PROT_READ);
    const uint32_t *source = regs[3] ? (void *)aos_bulk_ram(uc, regs[3], source_bytes, UC_PROT_READ) : NULL;
    if (!out || !columns || (regs[3] && !source) || ((uintptr_t)out | (uintptr_t)columns | (uintptr_t)source) % 4 ||
        aos_glyph_overlap(out, extent, code, op->length) || aos_glyph_overlap(out, extent, plan, sizeof scale) ||
        aos_glyph_overlap(out, extent, columns, column_bytes) ||
        (source && aos_glyph_overlap(out, extent, source, source_bytes))) return;
    for (unsigned x = 0; x < width; ++x)
        if (columns[x] >= scale.source_width) return;

    graphics_scale_bitmap(out, columns, &scale, source);
    op->calls++;
    op->bytes += (uint64_t)width * height * sizeof(uint32_t);
    const uint64_t complete = 1;
    uc_reg_write(uc, UC_ARM64_REG_X0, &complete);
    uc_reg_write(uc, UC_ARM64_REG_PC, &link);
}

UNICORN_EXPORT
uc_err uc_aos_scale_bitmap_install(uc_engine *uc, uc_hook *hook, uint64_t entry, struct aos_video_blend_row *op)
{
    if (uc->arch != UC_ARCH_ARM64 || !op || !op->code || entry % 4 ||
        op->length < 32 || op->length > 4096 || op->length % 4) return UC_ERR_ARG;
    return uc_hook_add(uc, hook, UC_HOOK_CODE, aos_scale_bitmap_hook, op, entry, entry);
}

static unsigned aos_index_base_register(const uint8_t *instruction)
{
    return ((instruction[1] << 3) | (instruction[0] >> 5)) & 31;
}

/* 已裁切的縮放影像將來源行號加到每個欄索引。保留逐通道的模 2^32 加法。 */
static void aos_image_index_row_hook(uc_engine *uc, uint64_t address, uint32_t size, void *opaque)
{
    struct aos_glyph_row *op = opaque;
    uint64_t *r = aos_aarch64_xregs(uc->cpu->env_ptr);
    bool legacy = op->length == 40;
    unsigned source_reg = legacy ? 5 : aos_index_base_register(op->code);
    unsigned count_reg = legacy ? 11 : aos_index_base_register(op->code + 4);
    unsigned dest_reg = legacy ? 18 : aos_index_base_register(op->code + 20);
    size_t count = r[count_reg];
    if (count < 32 || count > AOS_MAX_ROW_PIXELS || count % 8 ||
        r[source_reg] < 16 || r[dest_reg] < 16 || !aos_direct_memory(uc)) return;

    size_t bytes = count * sizeof(uint32_t);
    const uint8_t *code = aos_bulk_ram(uc, address, op->length, UC_PROT_EXEC);
    const uint8_t *src = aos_bulk_ram(uc, r[source_reg] - 16, bytes, UC_PROT_READ);
    uint8_t *dst = aos_bulk_ram(uc, r[dest_reg] - 16, bytes, UC_PROT_WRITE);
    if (!code || !src || !dst || memcmp(code, op->code, op->length) ||
        aos_glyph_overlap(dst, bytes, src, bytes) || aos_glyph_overlap(dst, bytes, code, op->length)) return;

    typedef uint32_t Lanes __attribute__((vector_size(16)));
    Lanes base;
    if (uc_reg_read(uc, UC_ARM64_REG_Q0, &base) != UC_ERR_OK) return;
    /* 最後八個像素由原指令寫入，以保留 SIMD 暫存器、條件旗標與畫布尾端。 */
    size_t prefix = bytes - 8 * sizeof(uint32_t);
    for (size_t offset = 0; offset < prefix; offset += sizeof(Lanes)) {
        Lanes indices;
        memcpy(&indices, src + offset, sizeof indices);
        indices += base;
        memcpy(dst + offset, &indices, sizeof indices);
    }
    r[legacy ? 0 : source_reg] = r[source_reg] + prefix;
    r[legacy ? 1 : count_reg] = 8;
    r[dest_reg] += prefix;
    op->calls++;
    op->bytes += prefix;
    uc_reg_write(uc, UC_ARM64_REG_PC, &op->resume);
}

UNICORN_EXPORT
uc_err uc_aos_image_index_row_install(uc_engine *uc, uc_hook *hook, uint64_t entry, struct aos_glyph_row *op)
{
    if (uc->arch != UC_ARCH_ARM64 || !op || !op->code || entry % 4 || entry != op->start) return UC_ERR_ARG;
    if (op->length == 40 && op->resume - entry == 8) {
        const uint32_t legacy[] = {
            0xaa0503e0, 0xaa0b03e1, 0xad7f8801, 0xf1002021, 0x91008000,
            0x4ea18401, 0x4ea28402, 0xad3f8a41, 0x91008252, 0x54ffff21,
        };
        if (memcmp(legacy, op->code, sizeof legacy)) return UC_ERR_ARG;
    } else if (op->length == 32 && op->resume == entry) {
        unsigned source = aos_index_base_register(op->code);
        unsigned count = aos_index_base_register(op->code + 4);
        unsigned dest = aos_index_base_register(op->code + 20);
        if (source == 31 || count == 31 || dest == 31 || source == count || source == dest || count == dest)
            return UC_ERR_ARG;
        const uint32_t loop[] = {
            0xad7f8801 | source << 5,
            0xf1002000 | count << 5 | count,
            0x91008000 | source << 5 | source,
            0x4ea18401, 0x4ea28402,
            0xad3f8801 | dest << 5,
            0x91008000 | dest << 5 | dest,
            0x54ffff21,
        };
        if (memcmp(loop, op->code, sizeof loop)) return UC_ERR_ARG;
    } else return UC_ERR_ARG;
    return uc_hook_add(uc, hook, UC_HOOK_CODE, aos_image_index_row_hook, op, entry, entry);
}

typedef uint32_t AOSPixelWords __attribute__((vector_size(16)));

/* 將 BGRX 畫格轉成桌面使用的 RGB 值，來源與目的區域均須可直接存取。 */
static void aos_rgb_copy_row_hook(uc_engine *uc, uint64_t address, uint32_t size, void *opaque)
{
    struct aos_glyph_row *op = opaque;
    uint64_t *r = aos_aarch64_xregs(uc->cpu->env_ptr);
    const uint8_t *code = aos_bulk_ram(uc, address, op->length, UC_PROT_EXEC);
    if (!code || memcmp(code, op->code, op->length) || !aos_direct_memory(uc)) return;

    unsigned source_reg = code[2] & 31, count_reg = code[6] & 31;
    if (source_reg >= 31 || count_reg >= 31) return;
    uint64_t source = r[source_reg], count = r[count_reg];
    if (count < 32 || count > AOS_MAX_ROW_PIXELS || count % 8 || source < 16 || r[4] < 16) return;

    size_t bytes = count * sizeof(uint32_t);
    const uint8_t *input = aos_bulk_ram(uc, source - 16, bytes, UC_PROT_READ);
    uint8_t *output = aos_bulk_ram(uc, r[4] - 16, bytes, UC_PROT_WRITE);
    if (!input || !output || aos_glyph_overlap(output, bytes, input, bytes) ||
        aos_glyph_overlap(output, bytes, code, op->length)) return;

    const AOSPixelWords mask = {0xffffff, 0xffffff, 0xffffff, 0xffffff};
    size_t prefix = bytes - 8 * sizeof(uint32_t);
    for (size_t i = 0; i < prefix; i += sizeof(AOSPixelWords)) {
        AOSPixelWords pixels;
        memcpy(&pixels, input + i, sizeof pixels);
        pixels &= mask;
        memcpy(output + i, &pixels, sizeof pixels);
    }
    /* 末組由客體原指令寫入，維持暫存器與條件旗標。 */
    r[4] += prefix;
    r[5] = source + prefix;
    r[6] = 8;
    op->calls++;
    op->bytes += prefix;
    uc_reg_write(uc, UC_ARM64_REG_PC, &op->resume);
}

/* 連續的磨砂索引用相同的向量步進填入，保留逐像素索引與整數溢位規則。 */
static void aos_contiguous_index_row_hook(uc_engine *uc, uint64_t address, uint32_t size, void *opaque)
{
    struct aos_glyph_row *op = opaque;
    uint64_t *r = aos_aarch64_xregs(uc->cpu->env_ptr);
    bool panel = op->resume == address;
    unsigned length = panel ? 28 : 14, offset = panel ? 27 : 13;
    uint64_t count = r[panel ? 28 : 12];
    if (count < 32 || count > AOS_MAX_ROW_PIXELS || count % 8 ||
        !aos_direct_memory(uc)) return;

    uint64_t destination;
    if (panel) {
        if (r[0] > UINT64_MAX - r[offset]) return;
        destination = r[0] + r[offset];
    } else {
        if (r[offset] < 16) return;
        destination = r[offset] - 16;
    }
    size_t bytes = count * sizeof(uint32_t);
    const uint8_t *code = aos_bulk_ram(uc, address, op->length, UC_PROT_EXEC);
    uint8_t *output = aos_bulk_ram(uc, destination, bytes, UC_PROT_WRITE);
    if (destination > UINT64_MAX - bytes || !code || !output || memcmp(code, op->code, op->length) ||
        aos_glyph_overlap(output, bytes, code, op->length)) return;

    AOSPixelWords value, second, step;
    int value_register = panel ? UC_ARM64_REG_Q4 : UC_ARM64_REG_Q0;
    if (uc_reg_read(uc, value_register, &value) != UC_ERR_OK ||
        uc_reg_read(uc, panel ? UC_ARM64_REG_Q0 : UC_ARM64_REG_Q3, &second) != UC_ERR_OK ||
        uc_reg_read(uc, panel ? UC_ARM64_REG_Q1 : UC_ARM64_REG_Q4, &step) != UC_ERR_OK) return;
    uint32_t groups = (uint32_t)(count / 8 - 1);
    AOSPixelWords last = value + groups * step;
    if (uc_reg_write(uc, value_register, &last) != UC_ERR_OK) return;

    size_t prefix = bytes - 8 * sizeof(uint32_t);
    for (size_t i = 0; i < prefix; i += 2 * sizeof(AOSPixelWords)) {
        AOSPixelWords next = value + second;
        memcpy(output + i, &value, sizeof value);
        memcpy(output + i + sizeof value, &next, sizeof next);
        value += step;
    }
    r[offset] += prefix;
    r[length] = 8;
    op->calls++;
    op->bytes += prefix;
    uc_reg_write(uc, UC_ARM64_REG_PC, &op->resume);
}

UNICORN_EXPORT
uc_err uc_aos_pixel_row_install(uc_engine *uc, uc_hook *hook, uint64_t entry, struct aos_glyph_row *op)
{
    if (uc->arch != UC_ARCH_ARM64 || !op || !op->code || entry % 4 || entry != op->start)
        return UC_ERR_ARG;
    if (op->length == 40 && op->resume - entry == 8)
        return uc_hook_add(uc, hook, UC_HOOK_CODE, aos_rgb_copy_row_hook, op, entry, entry);
    if (op->length == 32 && op->resume - entry == 4)
        return uc_hook_add(uc, hook, UC_HOOK_CODE, aos_contiguous_index_row_hook, op, entry, entry);
    if (op->length == 32 && op->resume == entry) {
        const uint32_t loop[] = {
            0x4ea08485, 0x8b1b001e, 0xf100239c, 0x9100837b, 0xad0017c4,
            0x4ea18484, 0x54ffff41, 0xeb1a033f,
        };
        if (memcmp(loop, op->code, sizeof loop)) return UC_ERR_ARG;
        return uc_hook_add(uc, hook, UC_HOOK_CODE, aos_contiguous_index_row_hook, op, entry, entry);
    }
    return UC_ERR_ARG;
}

/* 有序但不連續的圖層引用（例如放大的桌布）可整列解析。先取得所有取色
   所需的範圍，確認整列可以直接讀寫後才動到目的畫布。 */
static void aos_layer_color_row_hook(uc_engine *uc, uint64_t address, uint32_t size, void *opaque)
{
    struct aos_glyph_row *op = opaque;
    uint64_t *r = aos_aarch64_xregs(uc->cpu->env_ptr);
    size_t count = r[8];
    if (count < 16 || count > AOS_MAX_ROW_PIXELS || r[10] > UINT64_MAX - r[11] ||
        !aos_direct_memory(uc)) return;
    uint64_t source = r[11] + r[10];
    size_t bytes = count * sizeof(uint32_t);
    const uint8_t *code = aos_bulk_ram(uc, address, op->length, UC_PROT_EXEC);
    const uint8_t *row = aos_bulk_ram(uc, source, bytes, UC_PROT_READ);
    uint8_t *out = aos_bulk_ram(uc, r[9], bytes, UC_PROT_WRITE);
    if (!code || !row || !out || memcmp(code, op->code, op->length) ||
        aos_glyph_overlap(out, bytes, code, op->length) || aos_glyph_overlap(out, bytes, row, bytes)) return;

    uint32_t bias = (uint32_t)r[15], low = UINT32_MAX, high = 0;
    for (size_t i = 0; i < count; ++i) {
        uint32_t index;
        memcpy(&index, row + i * 4, 4);
        index += bias;
        if (index < low) low = index;
        if (index > high) high = index;
    }
    if (high - low >= (1u << 24) || r[27] > UINT64_MAX - ((uint64_t)high * 4 + 3)) return;
    size_t extent = ((size_t)high - low + 1) * 4;
    const uint8_t *colors = aos_bulk_ram(uc, r[27] + (uint64_t)low * 4, extent, UC_PROT_READ);
    if (!colors || aos_glyph_overlap(out, bytes, colors, extent)) return;

    /* 最後一筆重走客體的載入、轉色與回跳，留下完整的暫存器及旗標。 */
    bool rgba = op->length == 36;
    for (size_t i = 0; i + 1 < count; ++i) {
        uint32_t index, value;
        memcpy(&index, row + i * 4, 4);
        memcpy(&value, colors + (size_t)(index + bias - low) * 4, 4);
        value = rgba ? __builtin_bswap32(value) >> 8 : value & 0xffffffu;
        memcpy(out + i * 4, &value, 4);
    }
    size_t prefix = bytes - 4;
    r[8] = 1;
    r[9] += prefix;
    r[10] = source + prefix;
    op->calls++;
    op->bytes += prefix;
    uc_reg_write(uc, UC_ARM64_REG_PC, &op->resume);
}

UNICORN_EXPORT
uc_err uc_aos_layer_color_row_install(uc_engine *uc, uc_hook *hook, uint64_t entry, struct aos_glyph_row *op)
{
    if (uc->arch != UC_ARCH_ARM64 || !op || !op->code || (op->length != 32 && op->length != 36) ||
        entry % 4 || entry != op->start || op->resume - entry != 4) return UC_ERR_ARG;
    return uc_hook_add(uc, hook, UC_HOOK_CODE, aos_layer_color_row_hook, op, entry, entry);
}

/* 桌面色值與圖層索引共用一列。核對完整迴圈並預讀索引，整列能安全處理才寫入。
 * 留最後一個像素給客體，讓它自己決定退出位置、旗標及暫存器。 */
static void aos_mixed_layer_hook(uc_engine *uc, uint64_t address, uint32_t size, void *opaque)
{
    struct aos_glyph_row *op = opaque;
    uint64_t *r = aos_aarch64_xregs(uc->cpu->env_ptr);
    if (r[8] || !aos_direct_memory(uc) || r[22] > UINT64_MAX - 8 || r[24] > UINT64_MAX - 40) return;
    const uint8_t *code = aos_bulk_ram(uc, address, op->length, UC_PROT_EXEC);
    const uint8_t *width = aos_bulk_ram(uc, r[22] + 8, 4, UC_PROT_READ);
    const uint8_t *fields = aos_bulk_ram(uc, r[24] + 40, 5, UC_PROT_READ);
    if (!code || !width || !fields || memcmp(code, op->code, op->length)) return;
    uint32_t count, limit;
    memcpy(&count, width, 4);
    memcpy(&limit, fields, 4);
    if (count < 16 || count > AOS_MAX_ROW_PIXELS || limit > GFX_LAYER_INDEX_COUNT) return;
    const size_t bytes = count * sizeof(uint32_t);
    const uint8_t *row = aos_bulk_ram(uc, r[9], bytes, UC_PROT_READ);
    uint8_t *out = aos_bulk_ram(uc, r[19], bytes, UC_PROT_WRITE);
    if (!row || !out || aos_glyph_overlap(out, bytes, row, bytes) ||
        aos_glyph_overlap(out, bytes, width, 4) || aos_glyph_overlap(out, bytes, fields, 5) ||
        aos_glyph_overlap(out, bytes, code, op->length)) return;

    uint32_t pixels[AOS_MAX_ROW_PIXELS];
    const uint32_t bias = (uint32_t)r[15];
    uint32_t low = UINT32_MAX, high = 0;
    memcpy(pixels, row, bytes);
    for (unsigned i = 0; i < count; ++i) {
        uint32_t index = pixels[i] + bias;
        if (index >= limit) continue;
        if (index < low) low = index;
        if (index > high) high = index;
    }
    if (low <= high) {
        if (r[27] > UINT64_MAX - ((uint64_t)high * 4 + 3)) return;
        size_t extent = ((size_t)high - low + 1) * 4;
        const uint8_t *colors = aos_bulk_ram(uc, r[27] + (uint64_t)low * 4, extent, UC_PROT_READ);
        if (!colors || aos_glyph_overlap(out, bytes, colors, extent)) return;
        bool rgba = fields[4] & 1;
        for (unsigned i = 0; i + 1 < count; ++i) {
            uint32_t index = pixels[i] + bias, value;
            if (index >= limit) continue;
            memcpy(&value, colors + (index - low) * 4, 4);
            pixels[i] = rgba ? __builtin_bswap32(value) >> 8 : value & 0xffffffu;
        }
    }
    memcpy(out, pixels, bytes - 4);
    r[8] = count - 1;
    op->calls++;
    op->bytes += bytes - 4;
    uc_reg_write(uc, UC_ARM64_REG_PC, &op->resume);
}

UNICORN_EXPORT
uc_err uc_aos_mixed_layer_install(uc_engine *uc, uc_hook *hook, uint64_t entry, struct aos_glyph_row *op)
{
    const uint32_t loop[] = {
        0x14000006, 0xb8287a6a, 0x91000508, 0xb9400aca, 0xeb0a011f, 0x54fffa22,
        0xb868792a, 0xb9402b0c, 0x0b0f014b, 0x6b0c017f, 0x54fffee2, 0xb86b5b6a,
        0x3940b30c, 0x5ac0094b, 0x12005d4a, 0x7200019f, 0x53087d6b, 0x1a8b014a, 0x17ffffef,
    };
    if (uc->arch != UC_ARCH_ARM64 || !op || !op->code || op->length != sizeof loop ||
        entry % 4 || entry != op->start || op->resume - entry != 24 ||
        memcmp(loop, op->code, sizeof loop)) return UC_ERR_ARG;
    return uc_hook_add(uc, hook, UC_HOOK_CODE, aos_mixed_layer_hook, op, entry, entry);
}

/* 逐四像素縮放接近平移比例的 RGB 影像。與客體共用已裁切的取樣位置。 */
typedef uint32_t AOSScalePixels __attribute__((vector_size(16)));

static void aos_scale_rgb_row_hook(uc_engine *uc, uint64_t address, uint32_t size, void *opaque)
{
    struct aos_glyph_row *op = opaque;
    uint64_t *r = aos_aarch64_xregs(uc->cpu->env_ptr);
    if (r[12] >= r[1] || r[1] > AOS_MAX_ROW_PIXELS || (r[1] - r[12]) % 4 ||
        r[13] < 4 || (r[21] != 4 && r[21] != UINT64_MAX - 3) || !aos_direct_memory(uc)) return;

    size_t groups = (r[1] - r[12]) / 4;
    if (groups <= 8) return;
    size_t bytes = groups * sizeof(AOSScalePixels);
    const uint8_t *code = aos_bulk_ram(uc, op->start, op->length, UC_PROT_EXEC);
    const uint8_t *columns = aos_bulk_ram(uc, r[13] - 4, bytes - 8, UC_PROT_READ);
    uint8_t *out = aos_bulk_ram(uc, r[14], bytes, UC_PROT_WRITE);
    if (!code || !columns || !out || memcmp(code, op->code, op->length) ||
        aos_glyph_overlap(out, bytes, code, op->length) ||
        aos_glyph_overlap(out, bytes, columns, bytes - 8)) return;

    static const AOSScalePixels masks[4] = {
        {0}, {0, UINT32_MAX, UINT32_MAX, UINT32_MAX},
        {0, 0, UINT32_MAX, UINT32_MAX}, {0, 0, 0, UINT32_MAX}
    };
    const uint8_t *guest_masks = aos_bulk_ram(uc, r[22], sizeof masks, UC_PROT_READ);
    if (!guest_masks || memcmp(guest_masks, masks, sizeof masks) ||
        aos_glyph_overlap(out, bytes, guest_masks, sizeof masks)) return;

    int step = r[21] == 4 ? 1 : -1;
    size_t native_groups = groups - 1;
    uint32_t first = UINT32_MAX, last = 0;
    for (size_t i = 0; i < groups; ++i) {
        uint32_t sample[2];
        memcpy(sample, columns + i * 16, sizeof sample);
        uint32_t x = sample[0], cut = sample[1];
        if (x >= AOS_MAX_ROW_PIXELS - 4 || (cut < 4 && step < 0 && !x)) return;
        // 保留最後一次寫入 Q1、Q2 的迴圈，並讓客體寫入末端以恢復 Q0 和條件旗標。
        if (cut < 4) native_groups = i;
        uint32_t low = x - (cut < 4 && step < 0);
        uint32_t high = x + 3 + (cut < 4 && step > 0);
        if (low < first) first = low;
        if (high > last) last = high;
    }
    if (native_groups < 8 || r[10] > UINT64_MAX - ((uint64_t)last * 4 + 3)) return;
    size_t extent = ((size_t)last - first + 1) * 4;
    const uint8_t *row = aos_bulk_ram(uc, r[10] + (uint64_t)first * 4, extent, UC_PROT_READ);
    if (!row || aos_glyph_overlap(out, bytes, row, extent)) return;

    const AOSScalePixels rgb = {0xffffffu, 0xffffffu, 0xffffffu, 0xffffffu};
    for (size_t i = 0; i < native_groups; ++i) {
        uint32_t sample[2];
        memcpy(sample, columns + i * 16, sizeof sample);
        const uint8_t *p = row + (size_t)(sample[0] - first) * 4;
        AOSScalePixels pixels;
        memcpy(&pixels, p, sizeof pixels);
        if (sample[1] < 4) {
            AOSScalePixels alternate, mask = masks[sample[1]];
            memcpy(&alternate, p + step * 4, sizeof alternate);
            pixels = (pixels & ~mask) | (alternate & mask);
        }
        pixels &= rgb;
        memcpy(out + i * 16, &pixels, sizeof pixels);
    }
    r[12] += native_groups * 4;
    r[13] += native_groups * 16;
    r[14] += native_groups * 16;
    op->calls++;
    op->bytes += native_groups * 16;
    uc_reg_write(uc, UC_ARM64_REG_PC, &op->resume);
}

UNICORN_EXPORT
uc_err uc_aos_scale_rgb_row_install(uc_engine *uc, uc_hook *hook, uint64_t entry, struct aos_glyph_row *op)
{
    if (uc->arch != UC_ARCH_ARM64 || !op || !op->code || op->length != 68 ||
        entry % 4 || entry != op->start || op->resume - entry != 28) return UC_ERR_ARG;
    return uc_hook_add(uc, hook, UC_HOOK_CODE, aos_scale_rgb_row_hook, op, entry, entry);
}

/* musl 的 mallocng 搬移配置內容時，沿用原配置器並批次搬移已驗證的範圍。 */
static void aos_realloc_copy_hook(uc_engine *uc, uint64_t address, uint32_t size, void *opaque)
{
    struct aos_glyph_row *op = opaque;
    uint64_t *r = aos_aarch64_xregs(uc->cpu->env_ptr);
    size_t bytes = r[8];
    if (bytes < 256 || bytes > 128 * 1024 * 1024 || !aos_direct_memory(uc)) return;
    const uint8_t *code = aos_bulk_ram(uc, address, op->length, UC_PROT_EXEC);
    const uint8_t *source = aos_bulk_ram(uc, r[26], bytes, UC_PROT_READ);
    uint8_t *dest = aos_bulk_ram(uc, r[0], bytes, UC_PROT_WRITE);
    if (!code || !source || !dest || memcmp(code, op->code, op->length) ||
        aos_glyph_overlap(dest, bytes, source, bytes) ||
        aos_glyph_overlap(dest, bytes, code, op->length)) return;

    memcpy(dest, source, bytes - 1);
    r[9] = r[26];
    r[10] = bytes - 1;
    op->calls++;
    op->bytes += bytes - 1;
    uc_reg_write(uc, UC_ARM64_REG_PC, &op->resume);
}

UNICORN_EXPORT
uc_err uc_aos_realloc_copy_install(uc_engine *uc, uc_hook *hook, uint64_t entry, struct aos_glyph_row *op)
{
    if (uc->arch != UC_ARCH_ARM64 || !op || !op->code || op->length != 28 ||
        entry % 4 || entry != op->start || op->resume - entry != 8) return UC_ERR_ARG;
    return uc_hook_add(uc, hook, UC_HOOK_CODE, aos_realloc_copy_hook, op, entry, entry);
}
