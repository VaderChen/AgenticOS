#include "yourdesk-ui.h"
#include "../graphics/client.h"
#include "../shell/shell-menu.h"
#include "../agent/tool-catalog.h"

enum YdTab { YD_GENERAL,YD_ADVANCED,YD_SECURITY,YD_STREAM,YD_IMAGE,YD_MCP,YD_CODEC,YD_ABOUT,YD_TABS };
static enum YdTab yd_tab=YD_SECURITY;
static const unsigned yd_titles[]={T_yd_general,T_yd_advanced,T_yd_security,T_yd_stream,T_yd_image,T_yd_mcp,T_yd_codec,T_yd_about};

static int yd_side(int w) { return w>=600 ? 145:w>=500 ? 120:0; }
static struct ControlRect yd_option(int w,int n) {
  int x=yd_side(w)+24;
  return (struct ControlRect){x,66+n*54,w-x-24,44};
}
static void yd_property(int w,int n,unsigned title,const char *value) {
  struct ControlRect box=yd_option(w,n);
  yd_box(box,YD_SIDE,YD_LINE);
  int label=box.w*2/5;
  yd_text(box.x+12,box.y,label-16,box.h,tr(title),YD_SUB,13,false);
  int px=14;
  while (px>10 && text_width_pixels(value,px)>box.w-label-8) --px;
  yd_text(box.x+label,box.y,box.w-label-8,box.h,value,YD_TEXT,px,true);
}
static unsigned yd_link(int n) {
  switch (yd_tab) {
    case YD_GENERAL:return n==0?T_yd_language:n==1?T_sys_settings:0;
    case YD_ADVANCED:return n==1?T_yd_security:0;
    case YD_IMAGE:return n==1?T_display_panel:n==2?T_hardware_info:0;
    case YD_MCP:return n==2?T_tool_catalog_title:0;
    case YD_CODEC:return n==3?T_monitor:0;
    case YD_ABOUT:return n==1?T_ota_title:n==2?T_about:0;
    default:return 0;
  }
}
static void yd_preferences_draw(int w,int h) {
  int side=yd_side(w),x=side+24;
  rounded(0,0,w,h,0,YD_PAPER);
  rounded(0,0,side,h,0,YD_SIDE);
  rounded(side,0,1,h,0,YD_LINE);
  for (unsigned i=0;i<YD_TABS;i++) {
    int y=10+(int)i*36;
    if (yd_tab==i) rounded(8,y,side-16,33,6,YD_PALE);
    unsigned color=yd_tab==i?YD_GREEN:YD_SUB;
    int px=14;
    while (px>10 && text_width_pixels(tr(yd_titles[i]),px)>side-36) --px;
    yd_text(19,y,side-35,33,tr(yd_titles[i]),color,px,i==yd_tab);
  }
  if (yd_tab==YD_SECURITY) return;
  yd_text(x,11,w-x-16,38,tr(yd_titles[yd_tab]),YD_TEXT,18,true);
  rounded(x,51,w-x-24,1,0,YD_LINE);
  int hint=0;
  switch (yd_tab) {
    case YD_GENERAL: hint=T_yd_follow;break;
    case YD_ADVANCED:
      control_switch_row(yd_option(w,0),tr(T_yd_original),yourdesk_original_size(),false);
      hint=T_yd_resident_help;break;
    case YD_STREAM:
      yd_property(w,0,T_yd_transport,"WebRTC / P2P");
      yd_property(w,1,T_yd_channel,"WebRTC DataChannel");
      yd_property(w,2,T_yd_encoder,yourdesk_encoder() ? yourdesk_encoder():"HEVC / H.264 / JPEG");break;
    case YD_IMAGE:{
      const char *device=graphics_device();
      yd_property(w,0,T_yd_accel,device && *device ? device:"CPU");
      break;
    }
    case YD_MCP:
      yd_property(w,0,T_yd_site_list,"desktop_yourdesk_sites");
      yd_property(w,1,T_yd_device_id,"desktop_yourdesk_device_id");
      hint=T_yd_mcp_help;break;
    case YD_CODEC:
      yd_property(w,0,T_yd_encoder,yourdesk_encoder() ? yourdesk_encoder():"—");
      yd_property(w,1,T_yd_decoder,yourdesk_decoder());
      yd_property(w,2,T_yd_accel,graphics_device()?graphics_device():"CPU");break;
    case YD_ABOUT:
      yd_property(w,0,T_yourdesk_title,"AgenticOS " AGENTICOS_RELEASE);
      hint=T_yd_about_hint;break;
    default:break;
  }
  for (int i=0;i<4;i++) {
    unsigned title=yd_link(i);
    if (!title) continue;
    struct ControlRect box=yd_option(w,i);
    yd_box(box,YD_PAPER,YD_LINE);
    yd_text(box.x+12,box.y,box.w-52,box.h,tr(title),YD_TEXT,14,false);
    linux_icon(IC_FORWARD,w-54,box.y+13,18,YD_SUB,0);
  }
  if (hint) wrap(x,238,w-24,tr(hint),238,h-12,YD_SUB);
}
static void yd_set_tab(enum YdTab tab) {
  clear_draft();
  yd_tab=tab;
  desktop_invalidate();
}
static bool yd_preferences_tap(int x,int y,int w) {
  int side=yd_side(w);
  if (!side) return false;
  if (x<side) {
    int tab=(y-10)/36;
    if (y>=10 && tab<YD_TABS) yd_set_tab((enum YdTab)tab);
    return true;
  }
  if (yd_tab==YD_SECURITY) return false;
  for (int n=0;n<4;n++) if (control_contains(yd_option(w,n),x,y)) {
    if (yd_tab==YD_ADVANCED && n==0) yourdesk_toggle_size();
    switch (yd_link(n)) {
      case T_yd_language: linux_open_panel(WIN_LANGUAGE);break;
      case T_sys_settings: linux_open_panel(WIN_SETTINGS);break;
      case T_yd_security: yd_set_tab(YD_SECURITY);break;
      case T_display_panel: linux_open_panel(WIN_DISPLAY);break;
      case T_hardware_info: linux_open_panel(WIN_HARDWARE);break;
      case T_tool_catalog_title: linux_open_panel(WIN_TOOL_LOG);tool_catalog_open();break;
      case T_monitor: linux_open_panel(WIN_MONITOR);break;
      case T_ota_title: linux_open_panel(WIN_OTA);break;
      case T_about: linux_open_panel(WIN_ABOUT);break;
      default:break;
    }
  }
  return true;
}
