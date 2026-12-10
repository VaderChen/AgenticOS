#include "display-info.h"
#include "clipboard.h"
#include "controls.h"
#include "strings.h"
#include "surface.h"
#include <inttypes.h>
#include <stdio.h>

static void visible_name(char *out,size_t length,const char *value) {
  out[0] = 0;
  clipboard_append(out,length,value ? value : "");
  for (char *p = out; *p; ++p)
    if (*p == '\n' || *p == '\t') *p = ' ';
}

size_t display_info_line(char *out,size_t capacity,unsigned version) {
  static const char *const states[] = {
    [GFX_STATE_SOFTWARE]="software", [GFX_STATE_STARTING]="starting",
    [GFX_STATE_RETRY]="retrying", [GFX_STATE_VULKAN]="vulkan"
  };
  static const char *const kinds[] = {
    [GFX_DEVICE_UNKNOWN]="unknown", [GFX_DEVICE_INTEGRATED]="integrated_gpu",
    [GFX_DEVICE_DISCRETE]="discrete_gpu", [GFX_DEVICE_VIRTUAL]="virtual_gpu", [GFX_DEVICE_CPU]="cpu"
  };
  static const char *const frames[] = {
    [DISPLAY_NO_FRAME]="none", [DISPLAY_SOFTWARE_FRAME]="software", [DISPLAY_VULKAN_FRAME]="vulkan"
  };
  struct DisplayInfo info = linux_display_info();
  char device[256], output[sizeof info.output], suffix[192] = "\n";
  visible_name(device,sizeof device,info.device);
  visible_name(output,sizeof output,info.output);
  if (version >= 3) {
    char submit[24] = "-";
    if (info.last_submit_us != UINT64_MAX) snprintf(submit,sizeof submit,"%" PRIu64,info.last_submit_us);
    if (version == 4) {
      const struct DisplayFrameWork *work = &info.last_work;
      snprintf(suffix,sizeof suffix,"\t%u\t%" PRIu64 "\t%s\t%u\t%" PRIu64
               "\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\n",info.frame_flags,info.refresh_millihertz,submit,
               work->regions,work->pixels,work->vulkan.requests,work->vulkan.input_bytes,work->vulkan.output_bytes);
    } else snprintf(suffix,sizeof suffix,"\t%u\t%" PRIu64 "\t%s\n",info.frame_flags,info.refresh_millihertz,submit);
  } else if (version == 2) snprintf(suffix,sizeof suffix,"\t%u\n",info.frame_flags);
  int used = snprintf(out,capacity,"v%u\t%u\t%u\t%u\t%u\t%u\t%u\t%d\t%s\t%s\t%s\t%s\t%s%s",
    version,
    info.width,info.height,info.output_width,info.output_height,info.bits,info.rotation,
    info.awake,states[info.state],kinds[info.kind],frames[info.last_frame],device,output,suffix);
  return used > 0 && (size_t)used < capacity ? (size_t)used : 0;
}

static void display_row(int x,int y,int w,unsigned label,const char *value) {
  int right = text_width(value)+6;
  if (right > w*3/5) right = w*3/5;
  row_label(x+11,y,w-right-24,25,tr(label),DIM,1,false);
  row_label(x+w-right-11,y,right,25,value,INK,1,false);
}

static unsigned compositor_label(const struct DisplayInfo *info) {
  if (info->state != GFX_STATE_VULKAN) return T_display_software_composition;
  static const unsigned names[] = {
    [GFX_DEVICE_UNKNOWN]=T_display_vulkan_unknown, [GFX_DEVICE_INTEGRATED]=T_display_vulkan_integrated,
    [GFX_DEVICE_DISCRETE]=T_display_vulkan_discrete, [GFX_DEVICE_VIRTUAL]=T_display_vulkan_virtual,
    [GFX_DEVICE_CPU]=T_display_vulkan_cpu
  };
  return names[info->kind];
}

static unsigned frame_detail_label(unsigned flags) {
  if (flags & DISPLAY_FRAME_VULKAN_FALLBACK) return T_display_frame_fallback;
  if (flags & DISPLAY_FRAME_CPU_COLOR)
    return flags & DISPLAY_FRAME_CPU_MAGNIFIER ? T_display_frame_cpu_both : T_display_frame_cpu_color;
  return flags & DISPLAY_FRAME_CPU_MAGNIFIER ? T_display_frame_cpu_magnifier : 0;
}

enum { DISPLAY_INFO_Y = 160 };

struct ControlRect display_info_retry_button(int w) {
  int right_edge = 26 + 2*((w-42)/2);
  return control_quick_button(right_edge-10-CONTROL_QUICK_WIDTH,DISPLAY_INFO_Y+118);
}

void display_info_draw(int w,bool retry_focused) {
  struct DisplayInfo info = linux_display_info();
  const int y = DISPLAY_INFO_Y;
  int width = (w-42)/2, x = 16, right = 26+width;
  const int height = 192;
  control_card(x,y,width,height);
  control_card(right,y,width,height);
  row_label(x+11,y+2,width-22,30,tr(T_display_output),INK,1,false);
  row_label(right+11,y+2,width-22,30,tr(T_display_compositor),INK,1,false);
  rect(x+11,y+33,width-22,1,LINE);
  rect(right+11,y+33,width-22,1,LINE);

  char value[64], output[sizeof info.output];
  snprintf(value,sizeof value,"%u × %u",info.width,info.height);
  display_row(x,y+35,width,T_display_logical_size,info.width ? value : "—");
  snprintf(value,sizeof value,"%u × %u",info.output_width,info.output_height);
  display_row(x,y+60,width,T_display_output_size,info.output_width ? value : "—");
  snprintf(value,sizeof value,"%u°",info.rotation);
  display_row(x,y+85,width,T_display_rotation,value);
  snprintf(value,sizeof value,"%u bpp",info.bits);
  display_row(x,y+110,width,T_display_depth,info.bits ? value : "—");
  uint64_t centihertz = (info.refresh_millihertz + 5) / 10;
  unsigned fraction = (unsigned)(centihertz % 100);
  uint64_t hz = centihertz / 100;
  if (!fraction) snprintf(value,sizeof value,"%" PRIu64 " Hz",hz);
  else if (fraction % 10 == 0) snprintf(value,sizeof value,"%" PRIu64 ".%u Hz",hz,fraction/10);
  else snprintf(value,sizeof value,"%" PRIu64 ".%02u Hz",hz,fraction);
  display_row(x,y+135,width,T_display_refresh_rate,info.refresh_millihertz ? value : "—");
  visible_name(output,sizeof output,info.output);
  snprintf(value,sizeof value,"fbdev%s%s",*output ? " · " : "",output);
  row_label(x+11,y+160,width-22,25,value,DIM,1,false);

  row_label(right+11,y+39,width-22,25,tr(compositor_label(&info)),INK,1,false);
  if (info.state == GFX_STATE_STARTING) {
    linux_activity(right+11,y+70,ACCENT);
    row_label(right+36,y+67,width-47,26,tr(T_display_graphics_starting),DIM,1,false);
  } else if (info.state == GFX_STATE_RETRY) {
    row_label(right+11,y+67,width-22,26,tr(T_display_graphics_retry),DIM,1,false);
  } else if (graphics_retry_failed()) {
    row_label(right+11,y+67,width-22,26,tr(T_display_graphics_retry_failed),DIM,1,false);
  } else if (info.device) {
    char device[256];
    visible_name(device,sizeof device,info.device);
    row_label(right+11,y+67,width-22,26,device,DIM,1,false);
  }
  int frame_width = width-22;
  if (graphics_can_retry()) {
    struct ControlRect retry = display_info_retry_button(w);
    frame_width = retry.x-right-17;
    if (retry_focused) control_focus_outline(retry);
    control_icon_action(retry,IC_RELOAD,T_display_retry_graphics,false);
  }
  row_label(right+11,y+103,frame_width,20,tr(T_display_previous_frame),DIM,1,false);
  const char *frame = info.last_frame == DISPLAY_VULKAN_FRAME ? "Vulkan" :
                      info.last_frame == DISPLAY_SOFTWARE_FRAME ? tr(T_display_software_composition) : "—";
  row_label(right+11,y+124,frame_width,20,frame,INK,1,false);
  unsigned detail = frame_detail_label(info.frame_flags);
  if (detail) row_label(right+11,y+145,frame_width,20,tr(detail),DIM,1,false);
}
