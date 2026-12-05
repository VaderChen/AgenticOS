#include "display-info.h"
#include "clipboard.h"
#include "controls.h"
#include "strings.h"
#include "surface.h"
#include <stdio.h>

static void visible_name(char *out,size_t length,const char *value) {
  out[0] = 0;
  clipboard_append(out,length,value ? value : "");
  for (char *p = out; *p; ++p)
    if (*p == '\n' || *p == '\t') *p = ' ';
}

size_t display_info_line(char *out,size_t capacity) {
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
  char device[256], output[sizeof info.output];
  visible_name(device,sizeof device,info.device);
  visible_name(output,sizeof output,info.output);
  int used = snprintf(out,capacity,"v1\t%u\t%u\t%u\t%u\t%u\t%u\t%d\t%s\t%s\t%s\t%s\t%s\n",
    info.width,info.height,info.output_width,info.output_height,info.bits,info.rotation,
    info.awake,states[info.state],kinds[info.kind],frames[info.last_frame],device,output);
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

void display_info_draw(int w,int y) {
  struct DisplayInfo info = linux_display_info();
  int width = (w-42)/2, x = 16, right = 26+width;
  const int height = 167;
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
  visible_name(output,sizeof output,info.output);
  snprintf(value,sizeof value,"fbdev%s%s",*output ? " · " : "",output);
  row_label(x+11,y+135,width-22,25,value,DIM,1,false);

  row_label(right+11,y+39,width-22,25,tr(compositor_label(&info)),INK,1,false);
  if (info.state == GFX_STATE_STARTING) {
    linux_activity(right+11,y+70,ACCENT);
    row_label(right+36,y+67,width-47,26,tr(T_display_graphics_starting),DIM,1,false);
  } else if (info.state == GFX_STATE_RETRY) {
    row_label(right+11,y+67,width-22,26,tr(T_display_graphics_retry),DIM,1,false);
  } else if (info.device) {
    char device[256];
    visible_name(device,sizeof device,info.device);
    row_label(right+11,y+67,width-22,26,device,DIM,1,false);
  }
  row_label(right+11,y+104,width-22,24,tr(T_display_previous_frame),DIM,1,false);
  const char *frame = info.last_frame == DISPLAY_VULKAN_FRAME ? "Vulkan" :
                      info.last_frame == DISPLAY_SOFTWARE_FRAME ? tr(T_display_software_composition) : "—";
  row_label(right+11,y+130,width-22,24,frame,INK,1,false);
}
