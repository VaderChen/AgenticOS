#pragma once
#include "../graphics/client.h"

enum DisplayFrame { DISPLAY_NO_FRAME, DISPLAY_SOFTWARE_FRAME, DISPLAY_VULKAN_FRAME };
enum DisplayFrameFlags {
  DISPLAY_FRAME_CPU_COLOR = 1u<<0,
  DISPLAY_FRAME_VULKAN_FALLBACK = 1u<<1,
  DISPLAY_FRAME_CPU_MAGNIFIER = 1u<<2,
  DISPLAY_FRAME_DRM_KMS = 1u<<3,
};
struct DisplayFrameWork {
  unsigned regions;
  uint64_t pixels, reused_pixels, direct_panel_bytes;
  struct GraphicsTransfer vulkan;
};
struct DisplayScanoutStats { uint64_t presented_frames, reused_frames, reused_pixels; };
enum { DISPLAY_SUBMIT_CAPACITY = 120 };
struct DisplaySubmissions {
  uint64_t us[DISPLAY_SUBMIT_CAPACITY];
  unsigned next, count;
};
struct DisplayInfo {
  const struct DisplaySubmissions *submissions;
  unsigned width, height, output_width, output_height, bits, rotation;
  enum GraphicsState state;
  enum GraphicsDeviceKind kind;
  enum DisplayFrame last_frame;
  unsigned frame_flags;
  uint64_t refresh_millihertz, last_submit_us; /* 0 and UINT64_MAX respectively denote unavailable. */
  struct DisplayFrameWork last_work;
  struct DisplayScanoutStats scanout;
  bool awake;
  const char *device;
  char output[17];
};

struct DisplayInfo linux_display_info(void);
enum GraphicsRetry linux_retry_graphics(void);
bool linux_select_display_gpu(const char *pci);
size_t display_sample_line(char *out,size_t capacity);
size_t display_info_line(char *out,size_t capacity,unsigned version);
struct ControlRect;
int display_info_bottom(int w,int y);
struct ControlRect display_info_retry_button(int w,int y);
struct ControlRect display_info_gpu_button(int w,int y);
void display_info_tick(int w,int y,int top,int bottom,uint64_t now);
void display_info_draw(int w,int y,int top,int bottom,bool retry_focused,bool gpu_focused);
void display_gpu_panel_open(void);
void display_gpu_panel_draw(int w,bool focused);
bool display_gpu_panel_tap(int x,int y,int w);
bool display_gpu_panel_key(unsigned key,bool reverse);
