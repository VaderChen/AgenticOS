/* 已核對的桌面先配置混色空間，Apple CPU 批次建立同一組 GPU 輸入。 */
#include "agenticos-graphics/video-blend-row.h"

struct aos_video_blend_row {
    const uint8_t *code;
    size_t length;
    uint64_t calls, bytes;
};

_Static_assert(sizeof(struct GraphicsVideoBlendSpan) == 40, "ARM64 Linux blend span ABI");

static void aos_video_blend(uc_engine *uc, uint64_t address, struct aos_video_blend_row *op, bool bitmap)
{
    const uint64_t *regs = aos_aarch64_xregs(uc->cpu->env_ptr);
    uint32_t width = (uint32_t)regs[4], color = (uint32_t)regs[5], layer_pixels = (uint32_t)regs[6];
    uint32_t height = bitmap ? (uint32_t)regs[3] : 1;
    uint32_t stride = bitmap ? regs[7] >> 32 : width, pitch = bitmap ? (uint32_t)regs[7] : width;
    uint64_t edge_address = bitmap ? 0 : regs[3];
    uint64_t link = regs[30];
    if (!width || width > AOS_MAX_ROW_PIXELS || height < (bitmap ? 2u : 1u) || height > AOS_MAX_ROW_PIXELS ||
        height > GFX_VIDEO_EFFECT_WORDS / 2 / width || width * height < 8 ||
        stride < width || stride > AOS_MAX_ROW_PIXELS ||
        pitch < width || pitch > AOS_MAX_ROW_PIXELS || color > 0xffffff || layer_pixels > GFX_LAYER_INDEX_COUNT ||
        !link || link == address || link % 4 || !aos_direct_memory(uc)) return;

    const uint8_t *code = aos_bulk_ram(uc, address, op->length, UC_PROT_EXEC);
    struct GraphicsVideoBlendSpan *guest = (void *)aos_bulk_ram(
        uc, regs[0], sizeof *guest, UC_PROT_READ | UC_PROT_WRITE);
    if (!code || !guest || (uintptr_t)guest % _Alignof(struct GraphicsVideoBlendSpan) ||
        memcmp(code, op->code, op->length)) return;
    struct GraphicsVideoBlendSpan span;
    memcpy(&span, guest, sizeof span);
    const uint32_t count = width * height;
    if (span.words > GFX_VIDEO_EFFECT_WORDS - 2 * count ||
        span.outputs > GFX_VIDEO_EFFECT_WORDS - count || span.added) return;

    const size_t bytes = (size_t)count * sizeof(uint32_t);
    const size_t pixel_bytes = ((size_t)(height - 1) * stride + width) * sizeof(uint32_t);
    const size_t alpha_bytes = (size_t)(height - 1) * pitch + width;
    uint32_t *row = (void *)aos_bulk_ram(uc, regs[1], pixel_bytes, UC_PROT_READ | UC_PROT_WRITE);
    const uint8_t *alpha = aos_bulk_ram(uc, regs[2], alpha_bytes, UC_PROT_READ);
    uint32_t *edges = edge_address ? (void *)aos_bulk_ram(uc, edge_address, bytes, UC_PROT_WRITE) : NULL;
    uint32_t *input = (void *)aos_bulk_ram(uc, (uintptr_t)span.input, 2 * bytes, UC_PROT_WRITE);
    struct GraphicsVideoEffect *previous = span.previous ? (void *)aos_bulk_ram(
        uc, (uintptr_t)span.previous, sizeof *previous, UC_PROT_READ | UC_PROT_WRITE) : NULL;
    struct GraphicsVideoEffect *next = (void *)aos_bulk_ram(uc, (uintptr_t)span.next, sizeof *next, UC_PROT_WRITE);
    if (!row || !alpha || !input || !next || (edge_address && !edges) || (span.previous && !previous) ||
        ((uintptr_t)row | (uintptr_t)edges | (uintptr_t)input | (uintptr_t)previous | (uintptr_t)next) % 4) return;

    const struct { const void *pointer; size_t length; } buffers[] = {
        {guest, sizeof *guest}, {row, pixel_bytes}, {edges, bytes}, {input, 2 * bytes},
        {previous, sizeof *previous}, {next, sizeof *next}, {alpha, alpha_bytes}, {code, op->length},
    };
    for (unsigned i = 0; i < 6; ++i)
        for (unsigned j = i + 1; j < sizeof buffers / sizeof buffers[0]; ++j)
            if (buffers[i].pointer && buffers[j].pointer &&
                aos_glyph_overlap(buffers[i].pointer, buffers[i].length, buffers[j].pointer, buffers[j].length))
                return;
    if (previous && (previous->kind != GFX_VIDEO_BLEND || !previous->w ||
                     previous->w > span.outputs || previous->output != span.outputs - previous->w ||
                     previous->w > span.words / 2 || previous->input != span.words - 2 * previous->w)) return;

    span.input = input;
    span.previous = previous;
    span.next = next;
    if (bitmap)
        graphics_video_blend_bitmap(&span, row, alpha, height, width, color, layer_pixels, regs[7]);
    else
        graphics_video_blend_row(&span, row, alpha, edges, width, color, layer_pixels);
    guest->words = span.words;
    guest->outputs = span.outputs;
    guest->added = span.added;
    op->calls++;
    op->bytes += bytes;
    uc_reg_write(uc, UC_ARM64_REG_PC, &link);
}

static void aos_video_blend_row_hook(uc_engine *uc, uint64_t address, uint32_t size, void *opaque)
{
    aos_video_blend(uc, address, opaque, false);
}

static void aos_video_blend_bitmap_hook(uc_engine *uc, uint64_t address, uint32_t size, void *opaque)
{
    aos_video_blend(uc, address, opaque, true);
}

static uc_err aos_video_blend_install(uc_engine *uc, uc_hook *hook, uint64_t entry,
                                     struct aos_video_blend_row *op, uc_cb_hookcode_t callback)
{
    if (uc->arch != UC_ARCH_ARM64 || !op || !op->code || entry % 4 ||
        op->length < 32 || op->length > 4096 || op->length % 4) return UC_ERR_ARG;
    return uc_hook_add(uc, hook, UC_HOOK_CODE, callback, op, entry, entry);
}

UNICORN_EXPORT
uc_err uc_aos_video_blend_row_install(uc_engine *uc, uc_hook *hook, uint64_t entry, struct aos_video_blend_row *op)
{
    return aos_video_blend_install(uc, hook, entry, op, aos_video_blend_row_hook);
}

UNICORN_EXPORT
uc_err uc_aos_video_blend_bitmap_install(uc_engine *uc, uc_hook *hook, uint64_t entry, struct aos_video_blend_row *op)
{
    return aos_video_blend_install(uc, hook, entry, op, aos_video_blend_bitmap_hook);
}
