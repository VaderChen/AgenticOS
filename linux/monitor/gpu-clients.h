#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <sys/types.h>
#include "../shell/windows.h"

enum { GPU_BROWSER, GPU_X11, GPU_WEB, GPU_CHAT, GPU_ROLES, GPU_NODES=12 };
struct GpuNode { uint8_t role, minor, vendor_hi, vendor_lo; };
enum { GPU_RESIDENT, GPU_VRAM, GPU_GTT, GPU_MEMORY_FIELDS };
struct GpuBuffers {
    uint64_t bytes[GPU_MEMORY_FIELDS];
    uint16_t reporting[GPU_MEMORY_FIELDS];
    uint8_t incomplete;
};
struct GpuClients {
    struct GpuBuffers buffers[GPU_NODES];
    uint8_t active, partial, app, count;
    struct GpuNode nodes[GPU_NODES];
    uint16_t reporting[GPU_NODES];
    uint8_t incomplete[GPU_NODES];
    uint64_t engine_ns[GPU_NODES], delta_ns[GPU_NODES];
    uint16_t interval_ms[GPU_NODES];
    uint16_t sampled[GPU_ROLES];
    uint64_t rss[GPU_ROLES], anon[GPU_ROLES];
};
struct GpuRoots { pid_t browser, web[CONTENT_LIMIT], chat; unsigned app; };
void browser_gpu_root(struct GpuRoots *roots);
void webview_gpu_roots(struct GpuRoots *roots);
bool gpu_clients_read(struct GpuClients *result,bool allow_cached);
