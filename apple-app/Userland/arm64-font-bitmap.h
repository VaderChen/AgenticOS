// 使用 App 打包時核對的 TrueType 資料。每次仍比對客體當下會用到的輪廓。
enum { AOS_FONT_SOURCES = 8 };
struct aos_font_source {
    uint64_t guest;
    const uint8_t *data;
    size_t length;
};

struct aos_font_bitmap {
    const uint8_t *code;
    size_t length;
    uint64_t calls, bytes;
    struct aos_font_source sources[AOS_FONT_SOURCES];
};

enum {
    AOS_TT_WORD_ARGUMENTS = 1,
    AOS_TT_XY_ARGUMENTS = 2,
    AOS_TT_SCALE = 8,
    AOS_TT_MORE_COMPONENTS = 32,
    AOS_TT_XY_SCALE = 64,
    AOS_TT_TRANSFORM = 128,
};

static bool aos_same_outline(const stbtt_fontinfo *face, const uint8_t *guest, size_t length,
                             unsigned glyph, unsigned depth, unsigned *remaining)
{
    if (depth > 8 || !*remaining || glyph >= (unsigned)face->numGlyphs) {
        return false;
    }
    --*remaining;
    bool short_offsets = face->indexToLocFormat == 0;
    size_t unit = short_offsets ? 2 : 4;
    size_t index = face->loca + glyph * unit;
    if (index > length || unit * 2 > length - index ||
        memcmp(face->data + index, guest + index, 2 * unit)) {
        return false;
    }
    uint8_t *loca = face->data + index;
    size_t start = (size_t)face->glyf + (short_offsets ? 2 * ttUSHORT(loca) : ttULONG(loca));
    size_t end = (size_t)face->glyf + (short_offsets ? 2 * ttUSHORT(loca + 2) : ttULONG(loca + 4));
    if (start == end) {
        return end <= length;
    }
    if (start > end || end > length || end - start < 10 ||
        memcmp(face->data + start, guest + start, end - start)) {
        return false;
    }
    if (ttSHORT(face->data + start) >= 0) {
        return true;
    }
    size_t cursor = start + 10;
    unsigned flags;
    do {
        if (end - cursor < 4) {
            return false;
        }
        flags = ttUSHORT(face->data + cursor);
        unsigned component = ttUSHORT(face->data + cursor + 2);
        size_t record = 4 + (flags & AOS_TT_WORD_ARGUMENTS ? 4 : 2);
        if (flags & AOS_TT_SCALE) {
            record += 2;
        } else if (flags & AOS_TT_XY_SCALE) {
            record += 4;
        } else if (flags & AOS_TT_TRANSFORM) {
            record += 8;
        }
        if (end - cursor < record || !(flags & AOS_TT_XY_ARGUMENTS) ||
            !aos_same_outline(face, guest, length, component, depth + 1, remaining)) {
            return false;
        }
        cursor += record;
    } while (flags & AOS_TT_MORE_COMPONENTS);
    return true;
}

static bool aos_make_bitmap(struct aos_raster_scratch *scratch, stbtt_fontinfo *face,
                            uint8_t *pixels, const struct aos_raster_target *target, const float terms[4], int glyph)
{
    size_t width = target->width;
    face->userdata = scratch;
    if (setjmp(scratch->failed)) {
        return false;
    }
    for (int row = 0; row < target->height; ++row) {
        memcpy(scratch->bitmap + row * width, pixels + row * target->stride, width);
    }
    stbtt_MakeGlyphBitmapSubpixel(face, scratch->bitmap, target->width, target->height, target->width,
                                 terms[0], terms[1], terms[2], terms[3], glyph);
    for (int row = 0; row < target->height; ++row) {
        memcpy(pixels + row * target->stride, scratch->bitmap + row * width, width);
    }
    return true;
}

static void aos_font_bitmap_hook(uc_engine *uc, uint64_t address, uint32_t size, void *opaque)
{
    (void)size;
    struct aos_font_bitmap *operation = opaque;
    const uint64_t *registers = aos_aarch64_xregs(uc->cpu->env_ptr);
    struct aos_raster_target target = {
        .width = (int32_t)registers[2], .height = (int32_t)registers[3],
        .stride = (int32_t)registers[4], .pixels = registers[1],
    };
    unsigned glyph = (uint32_t)registers[5];
    uint64_t link = registers[30], fpcr = 0;
    if (target.width <= 0 || target.width > AOS_GLYPH_SIDE || target.height <= 0 ||
        target.height > AOS_GLYPH_SIDE || target.stride < target.width || target.stride > 4096 ||
        !link || link == address || link % 4 || !aos_direct_memory(uc) ||
        uc_reg_read(uc, UC_ARM64_REG_FPCR, &fpcr) != UC_ERR_OK || fpcr) {
        return;
    }
    float terms[4];
    for (unsigned i = 0; i < 4; ++i) {
        if (uc_reg_read(uc, UC_ARM64_REG_S0 + i, &terms[i]) != UC_ERR_OK) {
            return;
        }
    }
    if (!(terms[0] >= 0.001f && terms[0] <= 0.2f) || !(terms[1] >= 0.001f && terms[1] <= 0.2f) ||
        !(terms[2] >= -1 && terms[2] <= 1) || !(terms[3] >= -1 && terms[3] <= 1)) {
        return;
    }
    const uint8_t *code = aos_bulk_ram(uc, address, operation->length, UC_PROT_EXEC);
    const uint8_t *info = aos_bulk_ram(uc, registers[0], sizeof(stbtt_fontinfo), UC_PROT_READ);
    size_t span = (target.height - 1) * target.stride + target.width;
    uint8_t *pixels = aos_bulk_ram(uc, target.pixels, span, UC_PROT_READ | UC_PROT_WRITE);
    if (!code || !info || !pixels || memcmp(code, operation->code, operation->length) ||
        aos_glyph_overlap(pixels, span, code, operation->length) ||
        aos_glyph_overlap(pixels, span, info, sizeof(stbtt_fontinfo))) {
        return;
    }

    stbtt_fontinfo guest;
    memcpy(&guest, info, sizeof(guest));
    const struct aos_font_source *source = NULL;
    for (unsigned i = 0; i < AOS_FONT_SOURCES; ++i) {
        if (operation->sources[i].data && operation->sources[i].guest == (uintptr_t)guest.data) {
            source = &operation->sources[i];
            break;
        }
    }
    if (!source || guest.cff.size || guest.fontstart || source->length < 1024) {
        return;
    }
    const uint8_t *mapped = aos_bulk_ram(uc, source->guest, source->length, UC_PROT_READ);
    if (!mapped || aos_glyph_overlap(pixels, span, mapped, source->length)) {
        return;
    }
    stbtt_fontinfo face = {0};
    if (!stbtt_InitFont(&face, source->data, 0) || face.cff.size ||
        guest.numGlyphs != face.numGlyphs || guest.glyf != face.glyf || guest.loca != face.loca ||
        guest.indexToLocFormat != face.indexToLocFormat ||
        (face.indexToLocFormat != 0 && face.indexToLocFormat != 1)) {
        return;
    }
    unsigned remaining = 128;
    if (!aos_same_outline(&face, mapped, source->length, glyph, 0, &remaining)) {
        return;
    }

    struct aos_raster_scratch *scratch = malloc(sizeof(*scratch) + AOS_GLYPH_SCRATCH);
    if (!scratch) {
        return;
    }
    scratch->used = 0;
    aos_active_raster = scratch;
    bool painted = aos_make_bitmap(scratch, &face, pixels, &target, terms, glyph);
    aos_active_raster = NULL;
    free(scratch);
    if (painted) {
        operation->calls++;
        operation->bytes += target.width * target.height;
        uc_reg_write(uc, UC_ARM64_REG_PC, &link);
    }
}

UNICORN_EXPORT
uc_err uc_aos_font_bitmap_install(uc_engine *uc, uc_hook *hook, uint64_t entry, struct aos_font_bitmap *operation)
{
    if (uc->arch != UC_ARCH_ARM64 || entry % 4 || !operation ||
        !operation->code || operation->length < 64 || operation->length > 32768) {
        return UC_ERR_ARG;
    }
    return uc_hook_add(uc, hook, UC_HOOK_CODE, aos_font_bitmap_hook, operation, entry, entry);
}
