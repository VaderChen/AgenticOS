#include "display-info.h"
#include "clipboard.h"
#include "collection.h"
#include "controls.h"
#include "display-gpu.h"
#include "keyboard.h"
#include "strings.h"
#include "surface.h"
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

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
  char device[256], output[sizeof info.output], suffix[256] = "\n";
  visible_name(device,sizeof device,info.device);
  visible_name(output,sizeof output,info.output);
  unsigned flags = info.frame_flags;
  if (version < 5) flags &= ~DISPLAY_FRAME_DRM_KMS;
  if (version >= 3) {
    char submit[24] = "-";
    if (info.last_submit_us != UINT64_MAX) snprintf(submit,sizeof submit,"%" PRIu64,info.last_submit_us);
    if (version >= 4) {
      const struct DisplayFrameWork *work = &info.last_work;
      /* v4 的讀取端要求 Vulkan 工作一定回傳像素。 */
      struct GraphicsTransfer transfer = (info.frame_flags != flags) ?
        (struct GraphicsTransfer){0} : work->vulkan;
      char reused[96] = "";
      if (version >= 6)
        snprintf(reused,sizeof reused,"\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64,
                 work->reused_pixels,info.scanout.presented_frames,info.scanout.reused_frames,info.scanout.reused_pixels);
      snprintf(suffix,sizeof suffix,"\t%u\t%" PRIu64 "\t%s\t%u\t%" PRIu64
               "\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "%s\n",flags,info.refresh_millihertz,submit,
               work->regions,work->pixels,transfer.requests,transfer.input_bytes,transfer.output_bytes,reused);
    } else snprintf(suffix,sizeof suffix,"\t%u\t%" PRIu64 "\t%s\n",flags,info.refresh_millihertz,submit);
  } else if (version == 2) snprintf(suffix,sizeof suffix,"\t%u\n",flags);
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

enum { INFO_CARD_HEIGHT=192, INFO_GAP=10 };
static struct ControlRect info_card(int w,int y,bool compositor) {
  bool stacked=w<530;
  int width=stacked ? w-32 : (w-32-INFO_GAP)/2;
  int x=16+(compositor && !stacked ? width+INFO_GAP : 0);
  return (struct ControlRect){x,y+(compositor && stacked ? INFO_CARD_HEIGHT+INFO_GAP : 0),width,INFO_CARD_HEIGHT};
}
int display_info_bottom(int w,int y) {
  struct ControlRect card=info_card(w,y,true);
  return card.y+card.h;
}
struct ControlRect display_info_retry_button(int w,int y) {
  struct ControlRect r=info_card(w,y,true);
  return (struct ControlRect){r.x+r.w-40,r.y+129,30,26};
}
struct ControlRect display_info_gpu_button(int w,int y) {
  struct ControlRect r=info_card(w,y,true);
  return (struct ControlRect){r.x+10,r.y+159,r.w-20,26};
}
void display_info_draw(int w,int y,bool retry_focused,bool gpu_focused) {
  struct DisplayInfo info=linux_display_info();
  struct ControlRect out=info_card(w,y,false), comp=info_card(w,y,true);
  int width=out.w,x=out.x,right=comp.x;
  control_card(x,y,width,out.h);
  control_card(right,comp.y,width,comp.h);
  row_label(x+11,y+2,width-22,30,tr(T_display_output),INK,1,false);
  row_label(right+11,comp.y+2,width-22,30,tr(T_display_compositor),INK,1,false);
  rect(x+11,y+33,width-22,1,LINE);
  rect(right+11,comp.y+33,width-22,1,LINE);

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
  snprintf(value,sizeof value,"%s%s%s",(info.frame_flags & DISPLAY_FRAME_DRM_KMS) ? "DRM/KMS" : "fbdev",*output ? " · " : "",output);
  display_row(x,y+160,width,T_display_driver,value);

  int top=y;
  y=comp.y;

  display_row(right,y+36,width,T_display_renderer,tr(compositor_label(&info)));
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
    display_row(right,y+62,width,T_display_accelerator,device);
  }
  else display_row(right,y+62,width,T_display_accelerator,"—");
  if (graphics_gpu_fallback())
    row_label(right+11,y+87,width-22,16,tr(T_display_gpu_fallback),DIM,1,false);
  int frame_width = width-22;
  if (graphics_can_retry()) {
    struct ControlRect retry = display_info_retry_button(w,top);
    frame_width = retry.x-right-17;
    if (retry_focused) control_focus_outline(retry);
    control_icon_action(retry,IC_RELOAD,T_display_retry_graphics,false);
  }
  const char *frame = info.last_frame == DISPLAY_VULKAN_FRAME ? "Vulkan" :
                      info.last_frame == DISPLAY_SOFTWARE_FRAME ? tr(T_display_software_composition) : "—";
  display_row(right,y+103,width,T_display_previous_frame,frame);
  unsigned detail = frame_detail_label(info.frame_flags);
  if (detail) row_label(right+11,y+133,frame_width,18,tr(detail),DIM,1,false);
  else if (info.frame_flags & DISPLAY_FRAME_DRM_KMS) {
    snprintf(value,sizeof value,"%" PRIu64 " / %" PRIu64,info.scanout.reused_frames,info.scanout.presented_frames);
    display_row(right,y+129,frame_width+22,T_display_scanout_reuse,value);
  }
  struct ControlRect choice = display_info_gpu_button(w,top);
  if (gpu_focused) control_focus_outline(choice);
  control_face(choice.x,choice.y,choice.w,choice.h,false);
  linux_icon(IC_MONITOR,choice.x+7,choice.y+5,16,DIM,0);
  row_label_pixels(choice.x+30,choice.y,choice.w-54,choice.h,tr(T_display_gpu_details),INK,13,false);
  linux_icon(IC_FORWARD,choice.x+choice.w-22,choice.y+4,16,INK,0);
}

enum { GPU_BACK, GPU_PREVIOUS, GPU_NEXT, GPU_APPLY, GPU_CONTROLS };
static struct {
  struct DisplayGpu cards[DISPLAY_GPU_MAX];
  unsigned count, draft, focus;
  bool save_failed;
} gpu_panel;

void display_gpu_panel_open(void) {
  gpu_panel.count = display_gpu_list(gpu_panel.cards,DISPLAY_GPU_MAX);
  gpu_panel.draft = 0;
  gpu_panel.focus = GPU_NEXT;
  gpu_panel.save_failed = false;
  const char *saved = display_gpu_load();
  for (unsigned i = 0; i < gpu_panel.count; ++i)
    if (!strcmp(saved,gpu_panel.cards[i].pci)) gpu_panel.draft = i+1;
}

static struct ControlRect gpu_control(unsigned choice,int w) {
  switch (choice) {
  case GPU_BACK: return control_quick_button(14,8);
  case GPU_PREVIOUS: return control_quick_button(25,98);
  case GPU_NEXT: return control_quick_button(w-65,98);
  default: return (struct ControlRect){25,154,w-50,36};
  }
}

static const char *gpu_label(unsigned choice,char *name,size_t length) {
  if (!choice) return tr(T_display_gpu_auto);
  const struct DisplayGpu *gpu = &gpu_panel.cards[choice-1];
  const char *vendor = gpu->vendor == 0x1002 ? "AMD" : gpu->vendor == 0x10de ? "NVIDIA" :
                       gpu->vendor == 0x8086 ? "Intel" : "PCI";
  snprintf(name,length,"%s · %s",vendor,gpu->pci);
  return name;
}

void display_gpu_panel_draw(int w,bool focused) {
  row_label(66,8,w-80,36,tr(T_display_gpu),INK,1,false);
  control_card(14,55,w-28,148);
  row_label(25,61,w-50,26,tr(T_display_gpu_hint),DIM,1,false);
  struct ControlRect back = gpu_control(GPU_BACK,w), prev = gpu_control(GPU_PREVIOUS,w);
  struct ControlRect next = gpu_control(GPU_NEXT,w), apply = gpu_control(GPU_APPLY,w);
  if (focused) control_focus_outline(gpu_control(gpu_panel.focus,w));
  control_icon_action(back,IC_BACK,T_back,false);
  control_draw_icon(prev,IC_BACK,false,gpu_panel.count != 0);
  control_draw_icon(next,IC_FORWARD,false,gpu_panel.count != 0);
  char label[64];
  row_label(75,98,w-150,36,gpu_label(gpu_panel.draft,label,sizeof label),INK,1,true);
  control_action(apply.x,apply.y,apply.w,IC_CHECK,tr(T_display_gpu_apply),true);
  if (gpu_panel.save_failed)
    row_label(25,210,w-50,24,tr(T_display_gpu_save_failed),DIM,1,false);
}

static void gpu_step(bool forward) {
  unsigned choices = gpu_panel.count+1;
  gpu_panel.draft = (gpu_panel.draft+(forward ? 1 : choices-1))%choices;
  gpu_panel.save_failed = false;
}

static bool gpu_activate(unsigned action) {
  if (action == GPU_BACK) return false;
  if (action != GPU_APPLY) {
    gpu_step(action == GPU_NEXT);
    return true;
  }
  const char *pci = gpu_panel.draft ? gpu_panel.cards[gpu_panel.draft-1].pci : "";
  gpu_panel.save_failed = !linux_select_display_gpu(pci);
  return gpu_panel.save_failed;
}

bool display_gpu_panel_tap(int x,int y,int w) {
  for (unsigned i = 0; i < GPU_CONTROLS; ++i)
    if (control_contains(gpu_control(i,w),x,y)) {
      gpu_panel.focus = i;
      return gpu_activate(i);
    }
  return true;
}

bool display_gpu_panel_key(unsigned key,bool reverse) {
  if (key == KEY_ESCAPE) return false;
  if (key == KEY_ENTER || key == KEY_KP_ENTER || key == KEY_SPACE)
    return gpu_activate(gpu_panel.focus);
  if (key == KEY_TAB || key == KEY_UP || key == KEY_DOWN) {
    bool back = key == KEY_UP || (key == KEY_TAB && reverse);
    gpu_panel.focus = (gpu_panel.focus+(back ? GPU_CONTROLS-1 : 1))%GPU_CONTROLS;
  } else if (key == KEY_LEFT || key == KEY_RIGHT) {
    gpu_step(key == KEY_RIGHT);
  }
  return true;
}
