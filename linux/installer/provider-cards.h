#pragma once
#include "provider-logos.h"

static void provider_symbol(int x,int y,int size,bool atom) {
  const uint8_t *alpha=atom ? (size==44 ? logo_atom_44 : logo_atom_32) :
                              (size==26 ? logo_key_26 : logo_key_16);
  for (int i=0;i<size;i++)
    linux_blend_row(x,y+i,atom ? 0x52bada+i*0x010000-i*0x000200 : INK,alpha+i*size,size);
}
static void provider_badge(int i,int x,int y,int size) {
  int n=size>=30 ? 26 : 16;
  bool big=n==26;
  const uint32_t *pixels=i==CODEX ? (big ? logo_codex_26 : logo_codex_16) :
                         i==ANTIGRAVITY ? (big ? logo_antigravity_26 : logo_antigravity_16) :
                         i==OPENAI ? (big ? logo_openai_26 : logo_openai_16) :
                         (big ? logo_claude_26 : logo_claude_16);
  rounded(x,y+1,size,size,size/4,LINE);
  rounded(x,y,size,size,size/4,i==CUSTOM ? LINE : i==CLAUDE || i==CLAUDE_CODE ? 0xd87c55 : 0xffffff);
  int pad=(size-n)/2;
  if (i==CUSTOM) {
    provider_symbol(x+pad,y+pad,n,false);
    return;
  }
  for (int r=0;r<n;r++) for (int c=0;c<n;c++) {
    unsigned pixel=pixels[r*n+c];
    if (pixel>>24) linux_blend(x+pad+c,y+pad+r,(i==CLAUDE || i==CLAUDE_CODE) ? 0xffffff : pixel&0xffffff,pixel>>24);
  }
}
static struct ControlRect settings_box(struct ControlRect b,bool http) {
  return (struct ControlRect){b.x+b.w-82,b.y+b.h/2-15-(http && b.h>=46 ? 10 : 0),30,30};
}
static void provider_gear(struct ControlRect b) {
  int x=b.x+15,y=b.y+15;
  static const int teeth[][2]={{0,8},{6,6},{8,0},{6,-6},{0,-8},{-6,-6},{-8,0},{-6,6}};
  for (int i=0;i<8;i++) rounded(x+teeth[i][0]-2,y+teeth[i][1]-2,4,4,1,DIM);
  rounded(x-8,y-8,16,16,8,DIM);
  rounded(x-6,y-6,12,12,6,PAPER);
  rounded(x-4,y-4,8,8,4,DIM);
  rounded(x-2,y-2,4,4,2,PAPER);
}
static void provider_caption_fit(struct ControlRect box,const char *text,unsigned color,int pixels) {
  while (pixels>10 && text_width_pixels(text,pixels)>box.w) --pixels;
  row_label_pixels_weight(box.x,box.y,box.w,box.h,text,color,pixels,false,true);
}
static void provider_card(int i,int w,int h) {
  struct ControlRect b=choice_box(i,w,h);

  bool active=i==active_kind, saved=(retained & (1u<<i))!=0;
  int height=b.h;
  int edge=active || i==choice_focus ? 2 : 1;
  if (h>=500) rounded(b.x,b.y+2,b.w,height,10,LINE);
  rounded(b.x,b.y,b.w,height,10,edge==2 ? 0x79ade0 : LINE);
  rounded(b.x+edge,b.y+edge,b.w-2*edge,height-2*edge,10-edge,active ? TINT : PAPER);
  int pad=b.w>=215 ? 13 : 7, left=b.x+pad,mid=b.y+b.h/2;
  if (b.h>=34) {
    int size=b.w>=210 && b.h>=48 ? 34 : 22;
    provider_badge(i,left,mid-size/2,size);
    left+=size+(size==34 ? 10 : 5);
  }
  int width=b.x+b.w-left-(active || saved ? 30 : pad);
  bool hint=(i==OPENAI || i==CLAUDE) && b.h>=46;
  provider_caption_fit((struct ControlRect){left,hint ? mid-21 : b.y,width,hint ? 22 : b.h},kind_label(i),INK,16);
  if (hint) control_fit_caption((struct ControlRect){left,mid+1,width,19},tr(T_provider_by_key),DIM,13,false);
  if (active || (saved && active_kind==LOCAL_LLM)) {
    rounded(b.x+b.w-28,mid-9,18,18,9,active ? ACCENT : 0x98a2ae);
    linux_icon(IC_CHECK,b.x+b.w-26,mid-7,14,ON_ACCENT,0);
  } else if (saved) linux_icon(IC_BOOKMARK,b.x+b.w-24,mid-8,16,DIM,0);
  if (saved) control_hint(b,T_provider_retained);
}
static void local_panel(bool web,int w,int h) {
  struct ControlRect first=web ? web_box(0,w,h) : choice_box(LOCAL_LLM,w,h);
  int head=local_header(h),y=first.y-head,height=head+2*first.h;
  if (h>=500) rounded(first.x,y+2,first.w,height,10,LINE);
  rounded(first.x,y,first.w,height,10,LINE);
  rounded(first.x+1,y+1,first.w-2,height-2,9,PAPER);
  provider_caption_fit((struct ControlRect){first.x+12,y,first.w-24,head},
                       tr(web ? T_provider_protocols : T_provider_features),INK,16);
  for (int i=0;i<2;i++) {
    int index=i ? IMAGE_CHOICE : LOCAL_LLM;
    struct ControlRect b=web ? web_box(i,w,h) : choice_box(index,w,h);
    bool ready=!web || (web_seen==3 && op!=WEB_STATUS);
    bool on=web ? ready && (web_enabled[i] || web_running[i]) : feature_enabled(i);
    bool running=web ? ready && web_running[i] : on && !i && runtime_state==T_local_ai_inference_ready;
    unsigned status=web ? (ready ? web_state(i) : T_provider_loading) :
                    running ? T_proc_running : on ? T_thermal_enabled : T_alarm_off;
    char name[160];
    if (web) snprintf(name,sizeof name,"%s %s",i ? "HTTPS" : "HTTP",tr(T_web_chat));
    else snprintf(name,sizeof name,"%s",kind_label(index));
    bool detail=b.h>=46;
    int mid=b.y+b.h/2, x=b.x+(b.w>=310 ? 46 : 10);
    int cy=mid-(detail ? 10 : 0),right=b.x+b.w-84;
    provider_gear(settings_box(b,web && !i));
    if (!i || !web) rect(b.x+12,b.y,b.w-24,1,LINE);
    if (b.w>=310) linux_icon(web ? (i ? IC_LOCK : IC_GLOBE) : (i ? IC_PAINT : IC_CHAT),
                             b.x+12,(web && !i ? cy : mid)-11,22,INK,0);
    int pixels=16,sw=text_width_pixels(tr(status),13)+22;
    if (sw>(right-x)/2) sw=(right-x)/2;
    while (pixels>10 && text_width_pixels(name,pixels)>right-x-sw) --pixels;
    provider_caption_fit((struct ControlRect){x,cy-11,right-x-sw,22},name,INK,pixels);
    int sx=x+text_width_pixels(name,pixels)+9;
    if (sx>right-sw+2) sx=right-sw+2;
    unsigned color=running || (!web && on) ? 0x248653 : DIM;
    rounded(sx,cy-4,8,8,4,color);
    if (!on) rounded(sx+2,cy-2,4,4,2,PAPER);
    if (right-sx-13>=text_width_pixels(tr(status),12)) control_fit_caption((struct ControlRect){sx+13,cy-10,right-sx-13,20},tr(status),color,13,false);
    if (ready)
      control_switch((struct ControlRect){b.x+b.w-12-CONTROL_SWITCH_WIDTH,web && !i ? cy-12 : mid-12,CONTROL_SWITCH_WIDTH,24},
                     on,choice_focus==(web ? KIND_COUNT+1+i : index));
    if (web && !i) {
      unsigned hint=web_failed ? T_web_switch_error : T_web_switch_warning;
      int top=detail ? mid+3 : mid-9;
      if (detail) {
        rounded(b.x+10,top,b.w-20,b.h/2-5,5,0xffefd4);
        int cx=b.x+26,cy=top+(b.h/2-5)/2;
        for (int j=0;j<13;j++) rect(cx-(j+1)/2,cy-6+j,2*((j+1)/2)+1,1,0xec901e);
        rect(cx,cy-2,1,4,0xffffff);
        rect(cx,cy+3,1,1,0xffffff);
        control_fit_caption((struct ControlRect){b.x+39,top,b.w-54,b.h/2-5},tr(hint),0x774411,13,false);
      } else control_hint(b,hint);
    } else if (detail)
      control_fit_caption((struct ControlRect){x,mid+1,right-x,19},
                          tr(web ? T_provider_tls : i ? T_provider_image_detail : T_provider_text_detail),DIM,13,false);
  }
}
