#pragma once
/* 對話與圖片模型共用同一組欄位、選取範圍、移除確認與鍵盤操作。 */
static bool model_page(void) { return page==LOCAL_AI || page==LOCAL_IMAGES; }
static int model_index(void) { return page==LOCAL_IMAGES ? image_index : local_index; }
static const char *model_caption(int i) {
  return page==LOCAL_IMAGES ? image_choices[i].label : local_models[i].alias;
}
static unsigned model_state(int i) {
  if (page==LOCAL_IMAGES) return image_state(i);
  if (!local_models[i].installed) return T_gen_download;
  return active_kind==LOCAL_LLM && !strcmp(saved_local,local_models[i].id) ? T_gen_active : T_gen_select;
}
static void model_select(int i) {
  if (page==LOCAL_IMAGES) image_index=i;
  else { local_index=i; local_offset=i/ROWS*ROWS; }
  strata_focus=local_api_focus=false;
  error=phase=0;
}
static void model_request_remove(int i) {
  if (!model_page() || live || op!=IDLE || model_state(i)==T_gen_download) return;
  model_select(i);
  if (page==LOCAL_AI && !strcmp(saved_local,local_models[i].id)) {
    error=T_local_model_in_use;
    return;
  }
  model_confirm=true;
  confirm_delete=false;
}
static void model_answer(bool remove) {
  model_confirm=false;
  if (remove) start(REMOVE_MODEL);
  desktop_invalidate();
}
static struct ControlRect model_answer_box(int w,int h,bool remove) {
  int right=w/2+(w>532 ? 222 : w/2-44);
  return (struct ControlRect){right-(remove?112:234),h/2+40,112,36};
}
static void model_confirmation(int w,int h) {
  int width=w>532 ? 492 : w-40,x=(w-width)/2,y=h/2-100;
  control_card(x,y,width,200);
  linux_icon(IC_DELETE,x+24,y+23,22,DANGER_INK,0);
  provider_caption_fit((struct ControlRect){x+58,y+16,width-82,36},tr(T_local_model_remove),INK,19);
  provider_caption_fit((struct ControlRect){x+24,y+56,width-48,32},model_caption(model_index()),INK,17);
  control_fit_caption((struct ControlRect){x+24,y+88,width-48,28},tr(T_local_model_remove_hint),DIM,14,false);
  rect(x+24,y+125,width-48,1,LINE);
  agent_draw_button(model_answer_box(w,h,false),T_cancel_action,IC_CLOSE,true,!confirm_delete,false);
  struct ControlRect b=model_answer_box(w,h,true);
  agent_draw_button(b,T_files_tag_remove,IC_DELETE,true,false,true);
  if (confirm_delete) rect(b.x+6,b.y+b.h-3,b.w-12,2,DANGER_INK);
}

enum ModelColumn { MODEL_NAME, MODEL_SIZE, MODEL_RAM, MODEL_STATE, MODEL_USE, MODEL_REMOVE };
static int model_rows(void) { return page==LOCAL_IMAGES ? IMAGE_COUNT : ROWS; }
static int model_pitch(int h) {
  int pitch=(h-62-LOCAL_TOP)/model_rows();
  return pitch>108 ? 108 : pitch;
}
static struct ControlRect model_cell(int i,int part,int w,int h) {
  int pitch=model_pitch(h),y=LOCAL_TOP+i*pitch;
  int bw=w>=704 ? 100 : w>=560 ? 84 : 72;
  int right=w-30,actions=right-2*bw-8,state=actions-(w>=704 ? 102 : 87);
  bool details=page==LOCAL_AI && w>=704;
  int ram=state-(details ? 96 : 0),size=ram-(details ? 90 : 0);
  int height=pitch<42 ? pitch-6 : 36;
  switch (part) {
  case MODEL_NAME: return (struct ControlRect){32,y,size-38,pitch};
  case MODEL_SIZE: return (struct ControlRect){size,y,ram-size,pitch};
  case MODEL_RAM: return (struct ControlRect){ram,y,state-ram,pitch};
  case MODEL_STATE: return (struct ControlRect){state,y,actions-state-6,pitch};
  default: return (struct ControlRect){part==MODEL_REMOVE ? right-bw : actions,
                                       y+(pitch-height)/2,bw,height};
  }
}
static void model_table(int w,int h) {
  const bool image=page==LOCAL_IMAGES,supported=!image || image_supported();
  int first=image ? 0 : local_offset,count=image ? IMAGE_COUNT : local_count-first;
  if (count>model_rows()) count=model_rows();
  int pitch=model_pitch(h),header=LOCAL_TOP-29;
  const unsigned labels[]={T_local_model_name,T_proc_limit_file_size,T_local_ai_ram,T_svn_status,T_agent_actions};
  rounded(20,header,w-40,29,5,TINT);
  for (int j=0;j<=MODEL_USE;j++) {
    struct ControlRect b=model_cell(0,j,w,h);
    if (!b.w) continue;
    b.y=header; b.h=29;
    if (j==MODEL_USE) b.w=2*b.w+8;
    control_fit_caption(b,tr(labels[j]),DIM,14,j!=MODEL_NAME);
  }
  for (int row=0;row<count;row++) {
    int i=first+row,y=LOCAL_TOP+pitch*row;
    unsigned state=model_state(i);
    bool selected=i==model_index(),installed=state!=T_gen_download,active=state==T_gen_active;
    if (selected) {
      rounded(20,y,w-40,pitch,5,TINT);
      rounded(20,y+3,3,pitch-6,1,ACCENT);
    } else if (row && i!=model_index()+1) rect(22,y,w-44,1,LINE);
    struct ControlRect name=model_cell(row,MODEL_NAME,w,h);
    if (!image) {
      const struct LocalChoice *choice=&local_models[i];
      char size[32],ram[32];
      bool large=choice->bytes>=UINT64_C(1000000000);
      snprintf(size,sizeof size,large ? "%.1f GB" : "%.0f MB",choice->bytes/(large ? 1e9 : 1e6));
      snprintf(ram,sizeof ram,"%u GiB",(choice->ram_mib+1023)/1024);
      struct ControlRect bytes=model_cell(row,MODEL_SIZE,w,h);
      if (bytes.w) {
        control_fit_caption(bytes,size,INK,14,true);
        control_fit_caption(model_cell(row,MODEL_RAM,w,h),ram,INK,14,true);
      } else {
        char info[112];
        snprintf(info,sizeof info,"%s  ·  %s %s",size,tr(T_local_ai_ram),ram);
        name.h=pitch/2;
        control_fit_caption((struct ControlRect){name.x,name.y+name.h,name.w,pitch-name.h},info,DIM,13,false);
      }
    }
    provider_caption_fit(name,model_caption(i),selected ? ACCENT : INK,w>=704 ? 16 : 14);
    struct ControlRect status=model_cell(row,MODEL_STATE,w,h);
    unsigned title=installed ? T_app_category_installed : T_dev_missing;
    if (active && image) title=!strcmp(image_choices[i].id,"qwen-edit") ? T_local_image_edit : T_local_image_generate;
    control_fit_caption(status,tr(title),active ? ACCENT : installed ? SUCCESS_INK : DIM,14,true);
    struct ControlRect use=model_cell(row,MODEL_USE,w,h),del=model_cell(row,MODEL_REMOVE,w,h);
    if (!installed) use.x=del.x;
    if (active) {
      int pad=text_width_pixels(tr(T_gen_active),14)<=use.w-26 ? 18 : 0;
      if (pad) linux_icon(IC_CHECK,use.x+4,y+pitch/2-8,16,ACCENT,0);
      use.x+=pad; use.w-=pad;
      control_fit_caption(use,tr(T_gen_active),ACCENT,14,true);
    }
    else agent_draw_button(use,installed ? T_gen_select : T_agent_install,installed ? IC_OPEN : IC_INSTALL,
                           op==IDLE && supported,selected,false);
    if (installed) agent_draw_button(del,T_files_tag_remove,IC_DELETE,op==IDLE,false,true);
  }
}
static void model_table_tap(int x,int y,int w,int h) {
  int pitch=model_pitch(h);
  if (y<LOCAL_TOP || y>=LOCAL_TOP+model_rows()*pitch) return;
  int row=(y-LOCAL_TOP)/pitch,i=page==LOCAL_IMAGES ? row : local_offset+row;
  if (page==LOCAL_AI && i>=local_count) return;
  unsigned state=model_state(i);
  bool right=control_contains(model_cell(row,MODEL_REMOVE,w,h),x,y);
  if (right && state!=T_gen_download) { model_request_remove(i); return; }
  model_select(i);
  if ((page==LOCAL_AI || image_supported()) &&
      ((state==T_gen_download && right) ||
       (state==T_gen_select && control_contains(model_cell(row,MODEL_USE,w,h),x,y))))
    primary_action();
}
static struct ControlRect model_turn_box(int w,bool next) {
  return (struct ControlRect){w-(next ? 50 : 84),51,29,29};
}
static bool model_turn_page(bool next) {
  int start=local_offset+(next ? ROWS : -ROWS);
  if (start<0 || start>=local_count) return false;
  model_select(start);
  return true;
}
static bool model_page_tap(int x,int y,int w) {
  for (int i=0;i<2;i++) if (control_contains(model_turn_box(w,i),x,y)) return model_turn_page(i);
  return false;
}
static void local_model_list(int w,int h) {
  bool image=page==LOCAL_IMAGES;
  int end=budget_entry(w).x-8;
  if (generation_visible()) {
    struct ControlRect r=generation_entry(w);
    control_action(r.x,r.y,r.w,IC_OPEN,tr(T_gen_models),false);
    end=r.x-8;
  }
  provider_caption_fit((struct ControlRect){22,13,end-22,36},kind_label(image ? IMAGE_CHOICE : LOCAL_LLM),INK,18);
  if (budget_visible()) control_icon_action(budget_entry(w),IC_INFO,T_local_ai_budget,false);
  if (api_entry_visible()) {
    struct ControlRect box=api_entry(w);
    control_action(box.x,box.y,box.w,IC_LINK,tr(T_local_ai_api_title),local_api_focus);
  }
  int right=w;
  if (!image && local_count>ROWS) {
    if (local_offset) control_icon_action(model_turn_box(w,false),IC_BACK,T_previous,false);
    if (local_offset+ROWS<local_count) control_icon_action(model_turn_box(w,true),IC_FORWARD,T_next,false);
    right-=70;
  }
  struct ControlRect info={22,51,right-44,30};
  if (error || phase) {
    unsigned msg=error ? error : phase;
    if (msg==T_local_ai_failed && model_state(model_index())!=T_gen_download) msg=T_local_ai_switch_failed;
    bool good=msg==T_local_ai_ready || msg==T_local_model_removed;
    if (msg==T_local_ai_ready) msg=image ? T_image_install_ready : T_local_ai_selected;
    linux_icon(good ? IC_CHECK : IC_INFO,22,57,18,good ? SUCCESS_INK : DANGER_INK,0);
    info.x+=26; info.w-=26;
    control_fit_caption(info,tr(msg),good ? SUCCESS_INK : DANGER_INK,14,false);
  } else if (runtime_visible()) runtime_draw(right);
  else control_fit_caption(info,tr(!image ? T_local_ai_intro : image_supported() ? T_local_image_hint :
                                    T_image_install_device),DIM,14,false);
  model_table(w,h);
}
