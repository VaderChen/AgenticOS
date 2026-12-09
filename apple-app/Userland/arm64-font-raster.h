// 在相容層原生執行已驗證的 stbtt_Rasterize。Linux 保留字型載入、輪廓解析與快取。
#include <setjmp.h>
#include <stddef.h>

enum {
    AOS_GLYPH_SIDE = 192,
    AOS_GLYPH_VERTICES = 2048,
    AOS_GLYPH_SCRATCH = 512 * 1024,
};

struct aos_raster_scratch {
    jmp_buf failed;
    size_t used;
    uint8_t bitmap[AOS_GLYPH_SIDE * AOS_GLYPH_SIDE];
    max_align_t arena[];
};

static void *aos_raster_alloc(size_t bytes, struct aos_raster_scratch *scratch)
{
    size_t available = AOS_GLYPH_SCRATCH - scratch->used;
    if (bytes > available) {
        longjmp(scratch->failed, 1);
    }
    void *allocation = (uint8_t *)scratch->arena + scratch->used;
    scratch->used += (bytes + sizeof(max_align_t) - 1) / sizeof(max_align_t) * sizeof(max_align_t);
    return allocation;
}

static _Thread_local struct aos_raster_scratch *aos_active_raster;

#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_assert(condition) ((condition) ? (void)0 : longjmp(aos_active_raster->failed, 1))
#define STBTT_STATIC
#define STBTT_malloc(bytes, scratch) aos_raster_alloc((bytes), (scratch))
#define STBTT_free(ptr, scratch) ((void)(ptr), (void)(scratch))
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#include "agenticos-stb_truetype.h"
#pragma clang diagnostic pop
#undef STBTT_free
#undef STBTT_malloc
#undef STBTT_STATIC
#undef STBTT_assert
#undef STB_TRUETYPE_IMPLEMENTATION

struct aos_font_raster {
    const uint8_t *code;
    size_t length;
    uint64_t calls, bytes;
};

struct aos_raster_target {
    int32_t width, height, stride, padding;
    uint64_t pixels;
};

_Static_assert(sizeof(stbtt_vertex) == 14, "ARM64 Linux vertex ABI");
_Static_assert(sizeof(struct aos_raster_target) == 24, "ARM64 Linux bitmap ABI");

static bool aos_font_vertices(const stbtt_vertex *vertices, size_t count)
{
    if (vertices[0].type != STBTT_vmove) {
        return false;
    }
    for (size_t i = 0; i < count; ++i) {
        const stbtt_vertex *vertex = &vertices[i];
        if (vertex->type < STBTT_vmove || vertex->type > STBTT_vcubic) {
            return false;
        }
    }
    return true;
}

static bool aos_raster_bitmap(struct aos_raster_scratch *scratch, const struct aos_raster_target *target,
                              uint8_t *pixels, stbtt_vertex *vertices, unsigned count,
                              const float scale[5], int x, int y, int invert)
{
    if (setjmp(scratch->failed)) {
        return false;
    }
    stbtt__bitmap bitmap = {target->width, target->height, target->width, scratch->bitmap};
    size_t width = target->width;
    for (int row = 0; row < target->height; ++row) {
        memcpy(bitmap.pixels + row * width, pixels + row * target->stride, width);
    }
    stbtt_Rasterize(&bitmap, scale[0], vertices, count, scale[1], scale[2], scale[3], scale[4], x, y, invert, scratch);
    for (int row = 0; row < target->height; ++row) {
        memcpy(pixels + row * target->stride, bitmap.pixels + row * width, width);
    }
    return true;
}

static void aos_font_raster_hook(uc_engine *uc, uint64_t address, uint32_t size, void *opaque)
{
    (void)size;
    struct aos_font_raster *raster = opaque;
    const uint64_t *registers = aos_aarch64_xregs(uc->cpu->env_ptr);
    unsigned count = (uint32_t)registers[2];
    int x = (int32_t)registers[3], y = (int32_t)registers[4], invert = (int32_t)registers[5];
    uint64_t link = registers[30], fpcr = 0;
    if (!count || count > AOS_GLYPH_VERTICES || x < -256 || x > 256 || y < -256 || y > 256 ||
        (invert != 0 && invert != 1) || !link || link == address || link % 4 || !aos_direct_memory(uc) ||
        uc_reg_read(uc, UC_ARM64_REG_FPCR, &fpcr) != UC_ERR_OK || fpcr) {
        return;
    }
    float scale[5];
    for (unsigned i = 0; i < 5; ++i) {
        if (uc_reg_read(uc, UC_ARM64_REG_S0 + i, &scale[i]) != UC_ERR_OK) {
            return;
        }
    }
    if (scale[0] != 0.35f || !(scale[1] >= 0.001f && scale[1] <= 0.2f) ||
        !(scale[2] >= 0.001f && scale[2] <= 0.2f) ||
        !(scale[3] >= -1 && scale[3] <= 1) || !(scale[4] >= -1 && scale[4] <= 1)) {
        return;
    }
    const uint8_t *code = aos_bulk_ram(uc, address, raster->length, UC_PROT_EXEC);
    const uint8_t *target_memory = aos_bulk_ram(uc, registers[0], sizeof(struct aos_raster_target), UC_PROT_READ);
    if (!code || !target_memory || memcmp(code, raster->code, raster->length)) {
        return;
    }
    struct aos_raster_target target;
    memcpy(&target, target_memory, sizeof(target));
    if (target.width <= 0 || target.width > AOS_GLYPH_SIDE || target.height <= 0 ||
        target.height > AOS_GLYPH_SIDE || target.stride < target.width || target.stride > 4096) {
        return;
    }
    size_t span = (target.height - 1) * target.stride + target.width, vertex_bytes = count * sizeof(stbtt_vertex);
    uint8_t *pixels = aos_bulk_ram(uc, target.pixels, span, UC_PROT_READ | UC_PROT_WRITE);
    const uint8_t *outline = aos_bulk_ram(uc, registers[1], vertex_bytes, UC_PROT_READ);
    if (!pixels || !outline || aos_glyph_overlap(pixels, span, target_memory, sizeof(target)) ||
        aos_glyph_overlap(pixels, span, outline, vertex_bytes) || aos_glyph_overlap(pixels, span, code, raster->length)) {
        return;
    }

    stbtt_vertex vertices[AOS_GLYPH_VERTICES];
    memcpy(vertices, outline, vertex_bytes);
    if (!aos_font_vertices(vertices, count)) {
        return;
    }
    struct aos_raster_scratch *scratch = malloc(sizeof(*scratch) + AOS_GLYPH_SCRATCH);
    if (!scratch) {
        return;
    }
    scratch->used = 0;
    aos_active_raster = scratch;
    bool painted = aos_raster_bitmap(scratch, &target, pixels, vertices, count, scale, x, y, invert);
    aos_active_raster = NULL;
    free(scratch);
    if (painted) {
        raster->calls++;
        raster->bytes += target.width * target.height;
        uc_reg_write(uc, UC_ARM64_REG_PC, &link);
    }
}

UNICORN_EXPORT
uc_err uc_aos_font_raster_install(uc_engine *uc, uc_hook *hook, uint64_t entry, struct aos_font_raster *raster)
{
    if (uc->arch != UC_ARCH_ARM64 || entry % 4 || !raster ||
        !raster->code || raster->length < 64 || raster->length > 32768) {
        return UC_ERR_ARG;
    }
    return uc_hook_add(uc, hook, UC_HOOK_CODE, aos_font_raster_hook, raster, entry, entry);
}

#include "agenticos-font-bitmap.h"
