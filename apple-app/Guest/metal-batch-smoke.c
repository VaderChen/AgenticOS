#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "../../linux/graphics/damage.h"

#define CHECK(expression) do { if (!(expression)) { fprintf(stderr, "METAL_BATCH_FAIL %s\n", #expression); return 1; } } while (0)
enum { capacity = GFX_LARGE_BATCH_MAX_BYTES, repetitions = 80 };

static uint64_t now_ns(void) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t)now.tv_sec * 1000000000 + now.tv_nsec;
}

static bool submit(int fd, struct GraphicsRequest request, uint32_t expected) {
    uint32_t result;
    return send(fd, &request, sizeof(request), 0) == sizeof(request) &&
           recv(fd, &result, sizeof(result), 0) == sizeof(result) && result == expected;
}

static void pixels(uint32_t *dest, struct Region area, unsigned style) {
    for (unsigned y = area.y; y < area.y + area.h; y++) {
        for (unsigned x = area.x; x < area.x + area.w; x++) {
            uint32_t rgb = ((x * 13u + y * 41u) & 255u) * 0x10000u |
                           ((x * 17u + y * 37u) & 255u) * 0x100u |
                           ((x * 19u + y * 61u) & 255u);
            *dest++ = (style && (x+y) % 5u != 0) ? GFX_ORB_PIXEL : rgb | 0xff000000u;
        }
    }
}

static int compare(int fd, uint8_t *storage, struct FrameSpec base, bool shared) {
    const struct Region areas[] = {{12,33,35,27}, {47,33,33,27}};
    struct BatchLayout layout;
    bool fits = shared ? graphics_batch_shared_layout(&base, areas, 2, capacity, &layout)
                       : graphics_batch_layout(&base, areas, 2, capacity, &layout);
    CHECK(fits);
    const unsigned style = base.orb.span != 0;
    uint32_t expected[2][35 * 27];
    uint32_t source[2][35 * 27];
    struct GraphicsRequest singles[2];
    size_t input_bytes[2];

    for (unsigned i = 0; i < 2; i++) {
        struct FrameSpec region = base;
        region.x = areas[i].x;
        region.y = areas[i].y;
        region.w = areas[i].w;
        region.h = areas[i].h;
        struct Region tile = graphics_source_tile(&region);
        input_bytes[i] = (size_t)tile.w * tile.h * sizeof(uint32_t);
        CHECK(input_bytes[i] <= sizeof(source[i]));
        pixels(source[i], tile, style);
        memcpy(storage, source[i], input_bytes[i]);
        singles[i] = (struct GraphicsRequest){.op = GFX_UI_TILE, .frame = region};
        CHECK(submit(fd, singles[i], GFX_OK));
        memcpy(expected[i], storage + input_bytes[i],
               (size_t)region.w * region.h * sizeof(uint32_t));
    }

    uint64_t began = now_ns();
    for (unsigned i = 0; i < repetitions; i++) {
        for (unsigned j = 0; j < 2; j++) {
            memcpy(storage, source[j], input_bytes[j]);
            CHECK(submit(fd, singles[j], GFX_OK));
        }
    }
    uint64_t single_ns = now_ns() - began;

    memcpy(storage, areas, sizeof areas);
    for (unsigned i = 0; i < 2; i++) {
        const struct BatchTile *tile = &layout.tiles[i];
        if (layout.source_copies & (1u << i))
            pixels((uint32_t *)(storage + tile->input_offset), tile->source, style);
    }
    struct GraphicsRequest batch = {.op = shared ? GFX_UI_BATCH_SHARED : GFX_UI_BATCH, .count = 2, .frame = base};
    CHECK(submit(fd, batch, GFX_OK));
    for (unsigned i = 0; i < 2; i++) {
        size_t bytes = (size_t)areas[i].w * areas[i].h * sizeof(uint32_t);
        CHECK(memcmp(storage + layout.input_bytes + layout.tiles[i].output_offset, expected[i], bytes) == 0);
    }

    began = now_ns();
    for (unsigned i = 0; i < repetitions; i++) {
        CHECK(submit(fd, batch, GFX_OK));
    }
    printf("METAL_BATCH_TIMING shared=%u samples=%u single_ns=%llu batch_ns=%llu\n", shared, repetitions,
           (unsigned long long)single_ns, (unsigned long long)(now_ns() - began));
    return 0;
}

int main(void) {
    int memory = memfd_create("agenticos-frame", MFD_CLOEXEC);
    CHECK(memory >= 0 && ftruncate(memory, capacity) == 0);
    uint8_t *storage = mmap(NULL, capacity, PROT_READ | PROT_WRITE, MAP_SHARED, memory, 0);
    CHECK(storage != MAP_FAILED);
    int ports[2];
    CHECK(socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, ports) == 0);
    pid_t worker = fork();
    if (worker == 0) _exit(2);
    CHECK(worker > 0 && close(ports[1]) == 0);
    struct GraphicsReply reply;
    CHECK(recv(ports[0], &reply, sizeof(reply), 0) == sizeof(reply) && reply.abi == GRAPHICS_ABI);
    CHECK(reply.device[GFX_CAPABILITIES_BYTE] & GFX_CAP_UI_BATCH);
    CHECK((uint8_t)reply.device[GFX_BATCH_SHARED_BYTE] == GFX_EXTENSION_BATCH_SHARED);

    struct FrameSpec frame = {.sw=100, .sh=128, .dw=180, .dh=192, .rotation=90,
        .format={136,72,8,200}, .bar_height=24, .layer_rgba=graphics_color_flags(COLOR_FILTER_INVERT,27)};
    const struct Region invalid[] = {{1,1,2,2}, {2000,0,1,1}};
    memcpy(storage, invalid, sizeof invalid);
    struct GraphicsRequest broken = {.op=GFX_UI_BATCH,.count=2,.frame=frame};
    CHECK(submit(ports[0], broken, GFX_RETRY_TILES));
    CHECK(compare(ports[0], storage, frame, false) == 0);
    frame.orb = (struct OrbSpec){.cx=46,.cy=64,.span=40,.tick=777,.level=ORB_RIBBON|89,
                                .left=0x91deff,.middle=0xdc7ced,.right=0xff8461};
    CHECK(compare(ports[0], storage, frame, true) == 0);

    struct GraphicsRequest closing = {.op = GFX_CLOSE};
    CHECK(send(ports[0], &closing, sizeof(closing), 0) == sizeof(closing));
    puts("METAL_BATCH_PASS pixel_identity rotation ribbon shared retry");
    return 0;
}
