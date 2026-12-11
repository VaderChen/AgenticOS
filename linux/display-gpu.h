#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { DISPLAY_GPU_PCI_SIZE = 16, DISPLAY_GPU_MAX = 32 };
enum { DISPLAY_GPU_RENDER_PATH = 32 };
struct DisplayGpu {
  char pci[DISPLAY_GPU_PCI_SIZE];
  unsigned vendor;
};

unsigned display_gpu_list(struct DisplayGpu *cards, unsigned capacity);
void display_gpu_output(int fd, char pci[DISPLAY_GPU_PCI_SIZE]);
void display_gpu_primary_node(const char *pci, char path[DISPLAY_GPU_RENDER_PATH]);
void display_gpu_render_node(const char *pci, char path[DISPLAY_GPU_RENDER_PATH]);
struct DisplayTiming {
  unsigned refresh_millihertz;
  uint64_t vblank_ns;
};
struct DisplayTiming display_gpu_timing(int framebuffer, unsigned width, unsigned height);
const char *display_gpu_load(void);
const char *display_gpu_site_default(void);
bool display_gpu_save(const char *pci);
bool display_gpu_valid_pci(const char *pci);
