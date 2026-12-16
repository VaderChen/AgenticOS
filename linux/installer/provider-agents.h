#pragma once
// 所有帳號型 Agent 共用同一組繪圖與點擊範圍，安裝和移除永遠占同一欄。
enum AgentPart { AGENT_PACKAGE, AGENT_SWITCH, AGENT_STATUS };
static int agent_top(int h) { return h>=440 ? 120 : h>=340 ? 88 : 62; }
static int agent_pitch(int h) {
  int pitch=(h-agent_top(h)-66)/3;
  return pitch>108 ? 108 : pitch;
}
static struct ControlRect agent_box(int i,int part,int w,int h) {
  int x=w-32, pitch=agent_pitch(h), y=agent_top(h)+(i-CODEX)*pitch+pitch/2;
  int a=w>=680 ? 126 : 98, b=w>=680 ? 92 : 76;
  if (part==AGENT_SWITCH) return (struct ControlRect){x-b,y-18,b,36};
  if (part==AGENT_PACKAGE) return (struct ControlRect){x-b-8-a,y-18,a,36};
  int left=w>=680 ? 24+(w-40)*39/100 : 20+(w-40)*36/100;
  return (struct ControlRect){left,y-20,x-b-a-20-left,40};
}
static struct ControlRect agent_refresh(void) { return (struct ControlRect){14,10,36,36}; }
static struct ControlRect agent_exit(int w,int h) { return (struct ControlRect){w-150,h-46,134,36}; }
static bool agent_ready(int i) {
  return account_kind(i) && (agent_state[i]==T_agent_signed_in || agent_state[i]==T_agent_signed_out);
}
static void agent_action(int i,int part) {
  if (op==ACCOUNT_INSTALL && kind==i && part==AGENT_PACKAGE && worker>0) {
    agent_cancelled=true; kill(worker,SIGTERM);
    return;
  }
  if (op!=IDLE || !account_kind(i)) return;
  if (kind!=i) agent_confirm=false;
  kind=choice_focus=i;
  remove_current=false;
  error=0;
  if (agent_confirm) {
    agent_confirm=false;
    if (part==AGENT_PACKAGE) start(ACCOUNT_REMOVE);
  } else if (part==AGENT_STATUS) {
    if (agent_state[i]==T_agent_signed_out) terminal_agent_login(kinds[i]);
  } else if (part==AGENT_SWITCH) {
    if (i!=active_kind && agent_ready(i)) start(ACTIVATE);
  } else if (agent_state[i]==T_dev_missing) {
    percent=-1;
    start(ACCOUNT_INSTALL);
  } else if (i==active_kind) error=T_agent_first_switch;
  else if (agent_managed[i]) agent_confirm=true;
  else error=T_agent_external;
  desktop_invalidate();
}
static void agent_tap(int x,int y,int w,int h) {
  if (op==IDLE && control_contains(agent_exit(w,h),x,y)) { window_close(WIN_PROVIDER); return; }
  if (op==IDLE && control_contains(agent_refresh(),x,y)) {
    agent_confirm=false; start(ACCOUNT_STATUS); return;
  }
  for (int i=CODEX;i<=ANTIGRAVITY;++i)
    for (int part=AGENT_PACKAGE;part<=AGENT_STATUS;part++)
      if (control_contains(agent_box(i,part,w,h),x,y)) { agent_action(i,part); return; }
}
static void agent_draw_button(struct ControlRect b,unsigned title,enum Icon icon,bool enabled,bool primary,bool danger) {
  control_face(b.x,b.y,b.w,b.h,primary && enabled);
  unsigned color=!enabled ? DIM : danger ? DANGER_INK : primary ? ON_ACCENT : INK;
  int pad=9;
  if (b.w>=94 && text_width_pixels(tr(title),14)<=b.w-37) {
    linux_icon(icon,b.x+10,b.y+10,16,color,0); pad=30;
  }
  control_fit_caption((struct ControlRect){b.x+pad,b.y,b.w-pad-7,b.h},tr(title),color,14,true);
}
static void agent_draw(int w,int h) {
  const int top=agent_top(h),pitch=agent_pitch(h),head=h>=440 ? 36 : 24;
  const char *const vendors[]={"OpenAI","Anthropic","Google"};
  struct ControlRect col=agent_box(CODEX,AGENT_STATUS,w,h);
  if (op==IDLE) control_icon_action(agent_refresh(),IC_RELOAD,T_hardware_refresh,false);
  else linux_activity(24,18,ACCENT);
  provider_caption_fit((struct ControlRect){62,10,w-86,32},tr(T_provider_accounts),INK,21);
  if (h>=440) control_fit_caption((struct ControlRect){62,43,w-84,24},tr(T_agent_apps_hint),DIM,15,false);
  control_card(18,top-head,w-36,head+3*pitch+2);
  if (h>=340) {
    control_fit_caption((struct ControlRect){32,top-head,col.x-40,head},tr(T_agent_vendor),DIM,14,false);
    control_fit_caption((struct ControlRect){col.x,top-head,col.w,head},tr(T_agent_install_state),DIM,14,false);
    control_fit_caption((struct ControlRect){w-83,top-head,58,head},tr(T_agent_actions),DIM,14,true);
  }
  for(int i=CODEX;i<=ANTIGRAVITY;i++) {
    struct ControlRect a=agent_box(i,AGENT_PACKAGE,w,h), b=agent_box(i,AGENT_SWITCH,w,h);
    int mid=a.y+18,y=mid-pitch/2,size=w>=680 ? 40 : 26;
    bool pending=kind==i && op==ACCOUNT_INSTALL, confirm=kind==i && agent_confirm;
    unsigned state=agent_state[i];
    bool installed=state && state!=T_dev_missing;
    if (kind==i) {
      rect(20,y,w-40,pitch,TINT);
      rect(19,y,3,pitch,ACCENT);
    }
    if (h>=340 || i!=CODEX) rect(20,y,w-40,1,LINE);
    provider_badge(i,30,mid-size/2,size);
    int left=38+size;
    provider_caption_fit((struct ControlRect){left,mid-(pitch>=66?23:12),col.x-left-5,24},kind_label(i),INK,16);
    if (pitch>=66) control_fit_caption((struct ControlRect){left,mid,col.x-left-5,22},vendors[i-CODEX],DIM,14,false);
    if (pending) {
      char pct[64]; snprintf(pct,sizeof pct,"%s %d%%",tr(T_gen_download),percent<0 ? 0 : percent);
      control_fit_caption((struct ControlRect){col.x,mid-18,col.w,22},percent<0 ? tr(T_provider_loading) : percent==99 ? tr(T_agent_checking) : pct,ACCENT,14,false);
      rounded(col.x,mid+8,col.w,5,2,LINE);
      if (percent>0) rounded(col.x,mid+8,col.w*percent/100,5,2,ACCENT);
    } else {
      bool detail=installed && !confirm && pitch>=56;
      int cy=mid-(detail?10:0);
      unsigned caption=confirm ? T_agent_remove_confirm : !state ? T_provider_loading :
                       detail ? T_dev_installed : state;
      unsigned color=confirm ? DANGER_INK : installed ? SUCCESS_INK : DIM;
      rounded(col.x,cy-4,8,8,4,color);
      control_fit_caption((struct ControlRect){col.x+13,cy-10,col.w-13,21},tr(caption),color,14,false);
      if (detail) {
        const char *label=tr(state);
        char hint[128];
        if (state==T_agent_signed_out) { snprintf(hint,sizeof hint,"%s · %s ↗",label,tr(T_signin)); label=hint; }
        control_fit_caption((struct ControlRect){col.x+12,mid,col.w-12,23},label,state==T_agent_signed_out ? ACCENT : DIM,13,false);
      }
    }
    agent_draw_button(a,pending ? T_agent_cancel_download : !installed ? T_agent_install :
                      confirm ? T_provider_confirm : T_files_tag_remove,installed ? IC_DELETE : IC_INSTALL,
                      pending || (op==IDLE && state && (!installed || agent_managed[i])),!installed && !pending,installed);
    agent_draw_button(b,confirm ? T_cancel_action : i==active_kind ? T_proc_gpu_active : T_agent_switch,
                      IC_CHECK,op==IDLE && (confirm || (agent_ready(i) && active_kind!=i)),!confirm,false);
  }
  rect(0,h-57,w,1,LINE);
  char status[620];
  snprintf(status,sizeof status,"%s %s",tr(T_provider_enabled),*current ? current : tr(T_provider_unset));
  control_fit_caption((struct ControlRect){63,h-46,w-222,36},error ? tr(error) : status,error ? DANGER_INK : DIM,14,false);
  if(op==IDLE) {
    control_icon_action(navigation_button(h),IC_BACK,T_provider_back,false);
    control_action(w-150,h-46,134,IC_MONITOR,tr(T_agent_desktop),false);
  }
}
