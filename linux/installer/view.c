#define _GNU_SOURCE
#include "../password-hash.h"
#include <pwd.h>
#include <grp.h>
#include <stdlib.h>
#include "view.h"
#include "setup-style.h"
#include "../clipboard.h"
#include "../collection.h"
#include "../controls.h"
#include "../input-text.h"
#include "../power.h"
#include "../surface.h"
#include "../shell-menu.h"
#include "strings.h"
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define STATE "/run/agenticos-installer/"
static char status[32], edition[80], disks[24][120], models[24][64];
static int count, chosen, page;
static bool confirm, erase_accept_focused, tools, capacity_error, restart_elapsed, embedded_source;
static bool auto_restart=true;
static uint64_t restart_at;
static enum { ACCOUNT, TOOLS, DISK } step;
static enum { EMPTY_DISK, ALONGSIDE, ERASE_DISK } method;
static enum { NO_FIELD, LOGIN, DISPLAY_NAME, PASSWORD, REPEAT, CAPACITY } field;
static char login[33], display_name[97], password[128], repeat[128], capacity[10]="0";
static bool show_password, show_repeat;
static char planned_disk[120], planned_gib[20], plan_token[65];
static unsigned long long capacity_limit;
static unsigned account_error;
static const unsigned titles[]={0,T_setup_login_name,T_setup_display_name,T_password,T_setup_repeat,T_setup_capacity};
bool install_view_editing(void) {
  return (step==ACCOUNT && field!=NO_FIELD) || (step==DISK && field==CAPACITY);
}
const char *install_view_copy_text(void) {
  if (field==CAPACITY) return capacity;
  if (field==DISPLAY_NAME) return display_name;
  return field==LOGIN ? login : NULL;
}
const char *install_view_caption(void) { return tr(titles[field]); }
void install_view_character(char c) {
  if (!install_view_editing()) return;
  if (field==CAPACITY) {
    size_t n=strlen(capacity);
    if (c=='\b' && n) capacity[n-1]=0;
    else if (c>='0' && c<='9') {
      if (n==1 && capacity[0]=='0') n=0;
      if (n+1<sizeof capacity) { capacity[n]=c; capacity[n+1]=0; }
    }
    capacity_error=false;
    desktop_invalidate();
    return;
  }
  char *value=field==LOGIN ? login : field==DISPLAY_NAME ? display_name : field==PASSWORD ? password : repeat;
  size_t cap=field==LOGIN ? sizeof login : field==DISPLAY_NAME ? sizeof display_name : sizeof password;
  size_t n=strlen(value);
  if (c=='\b' && n) {
    do { --n; } while (n && ((unsigned char)value[n]&0xc0)==0x80);
    value[n]=0;
  }
  else if (c>=32 && c<127 && n+1<cap) { value[n]=c; value[n+1]=0; }
  account_error=0; desktop_invalidate();
}
void install_view_paste(const char *text) {
  if (field!=DISPLAY_NAME) { input_paste_line(text,install_view_character); return; }
  clipboard_append(display_name,sizeof display_name,text);
  account_error=0;
  desktop_invalidate();
}
void install_view_accept(void) {
  if (field==NO_FIELD || field>=REPEAT) field=NO_FIELD;
  else field++;
  desktop_invalidate();
}
static bool save_account(void) {
  if (login[0]<'a' || login[0]>'z' || login[strspn(login,"abcdefghijklmnopqrstuvwxyz0123456789_-")] ||
      !strcmp(login,"agenticos") || !strncmp(login,"agenticos-",10) || !strcmp(login,"sshd") ||
      getpwnam(login) || getgrnam(login)) {
    account_error=T_setup_name_invalid; field=LOGIN; return false;
  }
  if (!*password || strcmp(password,repeat)) {
    account_error=T_setup_pass_invalid; field=*password ? REPEAT : PASSWORD; return false;
  }
  if (strpbrk(display_name,":,\t\r\n")) {
    account_error=T_setup_display_invalid; field=DISPLAY_NAME; return false;
  }
  account_error=T_setup_account_error;
  const char *hash=password_hash(password);
  if (!hash) return false;
  char path[]=STATE ".account.XXXXXX";
  int fd=mkstemp(path);
  if (fd<0) return false;
  bool ok=dprintf(fd,"%s\n%s\n%s\n",login,hash,display_name)>0 && fsync(fd)==0;
  if (close(fd)!=0) ok=false;
  if (ok) ok=rename(path,STATE "account")==0;
  if (!ok) { unlink(path); return false; }
  explicit_bzero(password,sizeof password);
  explicit_bzero(repeat,sizeof repeat);
  show_password=show_repeat=false;
  account_error=0; field=NO_FIELD; return true;
}
static void advance_from_account(void) {
  if (!save_account()) return;
  step=TOOLS;
  linux_open_panel(WIN_PROVIDER);
}
static bool installer_busy(void) {
  return !strcmp(status,"working") || !strcmp(status,"running") || !strcmp(status,"checking-disk");
}
static bool show_provider_action(void) {
  return step!=ACCOUNT && !installer_busy() && strcmp(status,"done");
}
static struct ControlRect header_shortcut(int w,bool language) {
  return language?setup_language_button(w):(struct ControlRect){w-100,72,32,30};
}
static struct ControlRect network_shortcut(int w) {
  return (struct ControlRect){w-61,72,32,30};
}
static struct ControlRect account_field(int w,int index) {
  int width=(w-72)/2;
  return (struct ControlRect){27+((index-LOGIN)%2)*(width+18),174+((index-LOGIN)/2)*106,width,39};
}
static struct ControlRect password_eye(struct ControlRect box) {
  return (struct ControlRect){box.x+box.w-34,box.y+5,29,29};
}
static int password_strength(void) {
  unsigned kinds=0;
  for (const unsigned char *p=(const unsigned char *)password;*p;++p) {
    if (*p>='a' && *p<='z') kinds|=1;
    else if (*p>='A' && *p<='Z') kinds|=2;
    else if (*p>='0' && *p<='9') kinds|=4;
    else kinds|=8;
  }
  size_t length=strlen(password);
  if (!length) return 0;
  if (length>=12 && kinds==15) return 3;
  if (length>=8 && (kinds&(kinds-1))) return 2;
  return 1;
}
static void account_draw(int w,int h) {
  int card_height=h-215;
  if (card_height<235) card_height=235;
  if (card_height>304) card_height=304;
  control_card(14,130,w-28,card_height);
  for (int i=LOGIN;i<=REPEAT;++i) {
    struct ControlRect box=account_field(w,i);
    bool focused=(int)field==i && window_focus()==WIN_INSTALL;
    bool sensitive=i==PASSWORD || i==REPEAT;
    label(box.x,box.y-23,tr(titles[i]),INK,1,box.x+box.w);
    control_field(box.x,box.y,box.w,box.h,focused);
    const char *value=i==LOGIN?login:i==DISPLAY_NAME?display_name:i==PASSWORD?password:repeat;
    char mask[sizeof password];
    if (sensitive && (window_focus()!=WIN_INSTALL || !(i==PASSWORD?show_password:show_repeat))) {
      size_t n=strlen(value); memset(mask,'*',n); mask[n]=0;
      value=mask;
    }
    if (sensitive) {
      struct ControlRect eye=password_eye(box);
      linux_icon(IC_VISIBILITY,eye.x+5,eye.y+5,19,DIM,0);
      control_hint(eye,(i==PASSWORD?show_password:show_repeat)?T_setup_hide_password:T_setup_show_password);
    } else linux_icon(IC_ACCOUNT,box.x+10,box.y+10,19,DIM,0);
    input_draw_line(box.x+(sensitive?11:36),box.y+11,box.x+box.w-(sensitive?37:9),value,NULL,focused);
  }
  label(27,222,tr(T_setup_login_hint),DIM,1,w/2-4);
  label(account_field(w,DISPLAY_NAME).x,222,tr(T_setup_display_hint),DIM,1,w-28);
  if (account_error) label(27,337,tr(account_error),INK,1,w-28);
  else {
    int strength=password_strength();
    if (strength) {
      unsigned labels[]={0,T_setup_strength_low,T_setup_strength_medium,T_setup_strength_high};
      const char *text=tr(labels[strength]);
      unsigned shade=strength==3?0x338756u:strength==2?ACCENT:DIM;
      label(27,337,text,shade,1,w-28);
      int x=39+text_width(text);
      rounded(x,343,64,5,2,CONTROL_BOUNDARY);
      rounded(x,343,21*strength,5,2,shade);
    }
  }
  control_action(w-196,h-54,177,IC_FORWARD,tr(T_next_step),true);
}
enum { MAX_DISK_ROWS=3, TOP=151, ROW=58, DISK_CARD_GAP=6, DISK_OPTIONS_HEIGHT=96 };
static int disks_per_page=MAX_DISK_ROWS;
static void fit_disk_list(int h) {
  int rows=(h-SETUP_FOOTER_HEIGHT-10-TOP-DISK_CARD_GAP-DISK_OPTIONS_HEIGHT)/ROW;
  if (rows<1) rows=1;
  if (rows>MAX_DISK_ROWS) rows=MAX_DISK_ROWS;
  if (rows==disks_per_page) return;
  int first=page*disks_per_page;
  int anchor=chosen>=first && chosen<first+disks_per_page ? chosen : first;
  disks_per_page=rows;
  page=anchor/rows;
}
static struct ControlRect disk_shortcut(int h,int index) {
  return (struct ControlRect){12+index*46,h-54,40,36};
}
static int disk_rows(void) {
  int remaining=count-page*disks_per_page;
  if (remaining<1) return 1;
  return remaining>disks_per_page ? disks_per_page : remaining;
}
static struct ControlRect disk_row(int w,int row) {
  return (struct ControlRect){26,TOP+row*ROW,w-52,ROW-6};
}
static int disk_options_top(void) { return TOP+disk_rows()*ROW+DISK_CARD_GAP; }
static struct ControlRect capacity_box(int w) {
  return (struct ControlRect){159,disk_options_top()+8,w-185,34};
}
static struct ControlRect restart_option(int w) {
  return (struct ControlRect){27,disk_options_top()+67,w-54,23};
}
static struct ControlRect disk_help_line(int w) {
  return (struct ControlRect){27,disk_options_top()+44,w-54,21};
}
static struct ControlRect disk_primary_button(int w,int h) {
  return (struct ControlRect){w-206,h-54,192,36};
}
bool install_view_active(void) { return !access(STATE "edition", R_OK); }
static void read_line(const char *path, char *out, size_t cap) {
  out[0]=0;
  FILE *f=fopen(path,"r");
  if (!f) return;
  if (fgets(out,(int)cap,f)) out[strcspn(out,"\r\n")]=0;
  fclose(f);
}
static bool disk_name(int index, char device[64]) {
  return index<count && sscanf(disks[index],"/dev/%63[A-Za-z0-9._-]",device)==1;
}
static bool disk_path(int index,const char *entry,char path[112]) {
  char device[64];
  if (!disk_name(index,device)) return false;
  snprintf(path,112,"/sys/block/%s/%s",device,entry);
  return true;
}
static unsigned disk_unavailable(int index) {
  const char *reason=strchr(disks[index],'\t');
  if (!reason) return 0;
  ++reason;
  if (!strcmp(reason,"partitioned")) return T_setup_disk_partitioned;
  if (!strcmp(reason,"has-signature")) return T_setup_disk_signature;
  if (!strcmp(reason,"read-only")) return T_setup_disk_readonly;
  if (!strcmp(reason,"in-use")) return T_setup_disk_busy;
  if (!strcmp(reason,"too-small")) return T_setup_disk_small;
  return T_setup_disk_unverified;
}
static void choose_disk(int index) {
  chosen=index;
  method=EMPTY_DISK;
  confirm=capacity_error=false;
  if (field>=CAPACITY) field=NO_FIELD;
  strcpy(capacity,"0");
  capacity_limit=0;
  char path[112];
  if (!disk_path(index,"size",path) || disk_unavailable(index)) return;
  FILE *size=fopen(path,"r");
  if (size) {
    unsigned long long sectors;
    if (fscanf(size,"%llu",&sectors)==1) capacity_limit=sectors/1953125;
    fclose(size);
  }
}
static void poll_plan(void) {
  char disk[120]="", gib[20]="", token[65]="";
  FILE *f=fopen(STATE "alongside-plan","r");
  if (f) {
    if (!fgets(disk,sizeof disk,f) || !fgets(gib,sizeof gib,f) || !fgets(token,sizeof token,f)) *token=0;
    fclose(f);
    disk[strcspn(disk,"\r\n")]=0;
    gib[strcspn(gib,"\r\n")]=0;
    token[strcspn(token,"\r\n")]=0;
  }
  if (strcmp(token,plan_token)) {
    strcpy(planned_disk,disk); strcpy(planned_gib,gib); strcpy(plan_token,token);
    desktop_invalidate();
  }
}
void install_view_poll(void) {
  char state[32], list[24][120]={{0}};
  read_line(STATE "status",state,sizeof state);
  read_line(STATE "edition",edition,sizeof edition);
  char source[512];
  read_line(STATE "source-location",source,sizeof source);
  bool embedded=strstr(source,"/agenticos-offline/")!=NULL;
  if (embedded!=embedded_source) {
    embedded_source=embedded;
    desktop_invalidate();
  }
  int found=0;
  FILE *f=fopen(STATE "disks","r");
  if (f) {
    while (found<24 && fgets(list[found],sizeof list[0],f)) {
      list[found][strcspn(list[found],"\r\n")]=0;
      if (*list[found]) ++found;
    }
    fclose(f);
  }
  if (found!=count || memcmp(disks,list,sizeof disks)) {
    count=found; memcpy(disks,list,sizeof disks);
    int first=0;
    while (first<count && disk_unavailable(first)) ++first;
    choose_disk(first<count ? first : 0);
    page=chosen/disks_per_page;
    for (int i=0;i<count;++i) {
      char path[112];
      models[i][0]=0;
      if (disk_path(i,"device/model",path)) read_line(path,models[i],sizeof models[i]);
    }
    desktop_invalidate();
  }
  if (strcmp(state,status)) {
    snprintf(status,sizeof status,"%s",state); confirm=false;
    if (!strcmp(status,"capacity")) capacity_error=true;
    else if (strcmp(status,"ready") && field>=CAPACITY) field=NO_FIELD;
    desktop_invalidate();
  }
  poll_plan();
  if (auto_restart && !restart_elapsed && !strcmp(status,"done")) {
    uint64_t now=hal.millis();
    if (!restart_at) restart_at=now+10000;
    restart_elapsed=now>=restart_at;
    desktop_invalidate();
  }
}
static void command(const char *action,const char *disk,const char *proof,const char *language) {
  if (!access(STATE "request",F_OK) || !access(STATE "processing",F_OK)) return;
  FILE *f=fopen(STATE "request.tmp","w");
  if (!f) return;
  int ok=fprintf(f,"%s\n%.*s\n%s\n%s\n",action,(int)strcspn(disk,"\t"),disk,tools?"yes":"no",
                 method==ERASE_DISK?"0":capacity)>0;
  if (language && fprintf(f,"%s\n%s\n%s\n",proof?proof:"",language,auto_restart?"yes":"no")<0) ok=0;
  if (!fclose(f) && ok) rename(STATE "request.tmp",STATE "request");
}
static bool disk_on_page(void) { return chosen<count && chosen/disks_per_page==page; }
static bool disk_has_options(void) {
  if (!disk_on_page() || !strcmp(status,"done") || !strcmp(status,"failed")) return false;
  unsigned reason=disk_unavailable(chosen);
  return !reason || reason==T_setup_disk_partitioned || reason==T_setup_disk_signature;
}
static bool recoverable_storage_status(void) {
  return !strcmp(status,"disk-layout") || !strcmp(status,"disk-space") || !strcmp(status,"disk-changed");
}
static bool planned(void) {
  return *plan_token && disk_on_page() && !strncmp(disks[chosen],planned_disk,strcspn(disks[chosen],"\t")) &&
         strlen(planned_disk)==strcspn(disks[chosen],"\t");
}
static bool ready_to_install(void) {
  if (strcmp(status,"ready") && strcmp(status,"capacity") && !recoverable_storage_status()) return false;
  if (!disk_on_page()) return false;
  const unsigned reason=disk_unavailable(chosen);
  if (method==ALONGSIDE) return reason==T_setup_disk_partitioned;
  if (method==ERASE_DISK) return reason==T_setup_disk_partitioned || reason==T_setup_disk_signature;
  return !reason;
}
static bool erase_dialog(void) { return step==DISK && confirm && method==ERASE_DISK; }
static bool valid_capacity(void) {
  unsigned long requested=strtoul(capacity,NULL,10);
  return *capacity && (!requested || (requested>=13 && (!capacity_limit || requested<=capacity_limit)));
}
static bool disk_primary_enabled(void) {
  if (!strcmp(status,"done") || !strcmp(status,"source")) return true;
  return ready_to_install();
}
static unsigned disk_primary_title(void) {
  if (!strcmp(status,"done")) return T_setup_restart;
  if (!strcmp(status,"source")) return T_setup_retry_source;
  if (!strcmp(status,"checking-source")) return T_setup_checking_source;
  if (method==ALONGSIDE && !planned()) return T_setup_probe_space;
  return T_setup_install_now;
}
static void action(void) {
  if (!strcmp(status,"done")) { power_restart(); return; }
  if (step==TOOLS) { step=DISK; return; }
  if (!disk_primary_enabled()) return;
  if (!strcmp(status,"source")) { command("refresh","",NULL,NULL); return; }
  if (method==ALONGSIDE && !planned()) { command("inspect",disks[chosen],NULL,NULL); return; }
  if (method==EMPTY_DISK && !valid_capacity()) { field=NO_FIELD; capacity_error=true; return; }
  if (!confirm) {
    confirm=true;
    field=NO_FIELD;
    erase_accept_focused=false;
    return;
  }
  char device[64];
  if (method==ERASE_DISK && !disk_name(chosen,device)) return;
  const char *operation=method==ALONGSIDE?"alongside":method==ERASE_DISK?"erase":"install";
  const char *proof=method==ALONGSIDE?plan_token:method==ERASE_DISK?device:NULL;
  command(operation,disks[chosen],proof,desktop_locale_tag(desktop_locale()));
  confirm=false;
  field=NO_FIELD;
}
static struct ControlRect method_button(int w,bool erase) {
  const int width=(w-66)/2;
  return (struct ControlRect){27+(erase?width+12:0),disk_options_top()+8,width,36};
}
static void select_method(bool erase) {
  method=erase?ERASE_DISK:ALONGSIDE;
  confirm=false;
  field=NO_FIELD;
}
static struct ControlRect erase_panel(int w,int h) {
  int width=w-56<550?w-56:550;
  return (struct ControlRect){(w-width)/2,(h-168)/2,width,168};
}
static struct ControlRect erase_button(int w,int h,bool accept) {
  struct ControlRect panel=erase_panel(w,h);
  return (struct ControlRect){panel.x+panel.w-(accept?208:330),panel.y+112,accept?192:112,36};
}
static void draw_erase_dialog(int w,int h) {
  struct ControlRect panel=erase_panel(w,h);
  struct ControlRect cancel=erase_button(w,h,false), install=erase_button(w,h,true);
  int x=panel.x+20, width=panel.w-40;
  control_hint_block((struct ControlRect){0,0,w,h});
  control_card(panel.x,panel.y,panel.w,panel.h);
  linux_icon(IC_DISK,x,panel.y+18,22,INK,0);
  setup_fit_line((struct ControlRect){x+32,panel.y+16,width-32,27},tr(T_setup_erase_disk),INK);
  char device[64], target[152];
  if (disk_name(chosen,device)) {
    snprintf(target,sizeof target,"%s%s/dev/%s",models[chosen],*models[chosen]?"  ·  ":"",device);
    setup_fit_line((struct ControlRect){x,panel.y+49,width,24},target,INK);
  }
  setup_fit_line((struct ControlRect){x,panel.y+76,width,23},tr(T_setup_erase_warning),DIM);
  control_focus_outline(erase_accept_focused?install:cancel);
  control_action(cancel.x,cancel.y,cancel.w,IC_CLOSE,tr(T_cancel_action),false);
  setup_action(install,IC_CHECK,tr(T_setup_install_now),true);
}
static void draw_disk_method(int w) {
  const unsigned reason=disk_unavailable(chosen);
  if (reason!=T_setup_disk_partitioned && reason!=T_setup_disk_signature) return;
  if (!confirm || erase_dialog()) {
    struct ControlRect preserve=method_button(w,false), erase=method_button(w,true);
    if (reason==T_setup_disk_partitioned)
      control_action(preserve.x,preserve.y,preserve.w,IC_LOCK,tr(T_setup_keep_windows),method==ALONGSIDE);
    control_action(erase.x,erase.y,erase.w,IC_DISK,tr(T_setup_erase_disk),method==ERASE_DISK);
  }
  if (method==ALONGSIDE && planned()) {
    char summary[192];
    snprintf(summary,sizeof summary,tr(T_setup_plan_space),planned_gib);
    struct ControlRect explanation=disk_help_line(w);
    if (confirm) explanation.y=disk_options_top()+17;
    setup_fit_line(explanation,summary,INK);
  } else {
    const unsigned message=!strcmp(status,"disk-space")?T_setup_space_required:
      !strcmp(status,"disk-layout")?T_setup_layout_required:!strcmp(status,"disk-changed")?T_setup_disk_changed:
      method==ALONGSIDE?T_setup_space_required:method==ERASE_DISK?T_setup_erase_warning:T_setup_choose_method;
    setup_fit_line(disk_help_line(w),tr(message),DIM);
  }
}
void install_view_draw(int w,int h) {
  bool finished=!strcmp(status,"done") || !strcmp(status,"failed");
  bool disk_step=step==DISK || finished;
  bool show_provider = show_provider_action();
  unsigned heading=disk_step?T_setup_pick_disk:step==TOOLS?T_dev_choice:T_setup_account_heading;
  unsigned subtitle=disk_step?(embedded_source?T_setup_offline_intro:T_setup_disk_intro):
                    step==TOOLS?T_dev_later:T_setup_account_intro;
  if (disk_step) {
    fit_disk_list(h);
    if (!strcmp(status,"source")) subtitle=T_setup_source_wait;
    else if (!strcmp(status,"checking-source")) subtitle=T_setup_checking_source;
  }
  setup_header(w,disk_step?IC_DISK:step==TOOLS?IC_CONSOLE:IC_ACCOUNT,heading,subtitle);
  setup_steps(w,disk_step);
  setup_footer(w,h);
  if (show_provider)
    control_icon_action(header_shortcut(w,false),IC_CHAT,T_provider_title,false);
  control_icon_action(network_shortcut(w),IC_WIFI,T_setup_network,false);
  if (installer_busy()) {
    control_card(14,130,w-28,78);
    linux_activity(26,153,ACCENT);
    label(59,156,tr(!strcmp(status,"checking-disk")?T_setup_checking_disk:T_setup_busy),INK,1,w-28);
    return;
  }
  if (step==ACCOUNT && !finished) {
    account_draw(w,h);
    control_action(w-306,h-54,100,IC_CLOSE,tr(T_cancel_action),false);
    label(22,h-42,edition,DIM,1,w-315);
    return;
  }
  if (step==TOOLS && !finished) {
    control_card(14,130,w-28,136);
    control_switch_row((struct ControlRect){26,151,w-52,50},tr(T_dev_compilers),tools,false);
    label(27,220,tr(T_dev_later),DIM,1,w-28);
    control_action(w-327,h-54,112,IC_BACK,tr(T_previous),false);
    control_action(w-206,h-54,192,IC_FORWARD,tr(T_next_step),true);
    label(22,h-42,edition,DIM,1,w-335);
    return;
  }
  if (finished) {
    control_card(14,130,w-28,88);
    const char *message=tr(!strcmp(status,"done")?T_setup_ok:T_setup_failed);
    char countdown[160];
    if (restart_at && !restart_elapsed && !strcmp(status,"done")) {
      uint64_t now=hal.millis();
      unsigned seconds=now<restart_at ? (unsigned)((restart_at-now+999)/1000) : 0;
      snprintf(countdown,sizeof countdown,tr(T_setup_restart_countdown),seconds);
      message=countdown;
    }
    setup_fit_line((struct ControlRect){29,147,w-58,26},message,INK);
    if (!strcmp(status,"done") && access(STATE "provider.json",R_OK))
      setup_fit_line((struct ControlRect){29,176,w-58,26},tr(T_local_ai_after_restart),DIM);
  } else {
    control_card(14,126,w-28,TOP-126+disk_rows()*ROW+1);
    unsigned target=!confirm || erase_dialog()?T_setup_target:method==ALONGSIDE?T_setup_alongside_confirm:T_setup_confirm;
    setup_fit_line((struct ControlRect){27,128,w-54,21},tr(target),INK);
    if (!count) setup_fit_line((struct ControlRect){27,TOP+8,w-54,28},tr(T_setup_empty),DIM);
    for (int i=0;i<disk_rows() && page*disks_per_page+i<count;++i) {
      int n=page*disks_per_page+i;
      struct ControlRect row=disk_row(w,i);
      bool selected=n==chosen;
      control_field(row.x,row.y,row.w,row.h,selected);
      if (selected) control_row(row.x+2,row.y+2,row.w-4,row.h-4,true);
      linux_icon(IC_DISK,row.x+11,row.y+(row.h-24)/2,24,selected?ACCENT:DIM,0);
      if (selected) linux_icon(IC_CHECK,w-59,row.y+(row.h-20)/2,20,ACCENT,0);
      const char *sequence=strstr(disks[n],"  #");
      int length=sequence ? (int)(sequence-disks[n]) : (int)strlen(disks[n]);
      unsigned reason=disk_unavailable(n);
      char name[64], detail[240];
      snprintf(detail,sizeof detail,"%.*s%s%s",length,disks[n],reason?"  ·  ":"",reason?tr(reason):"");
      setup_fit_line((struct ControlRect){74,row.y+3,w-143,23},
                     *models[n]?models[n]:disk_name(n,name)?name:disks[n],INK);
      setup_fit_line((struct ControlRect){74,row.y+26,w-143,23},detail,DIM);
    }
    if (disk_has_options()) {
      control_card(14,disk_options_top(),w-28,DISK_OPTIONS_HEIGHT);
      if (!disk_unavailable(chosen)) {
        struct ControlRect box=capacity_box(w);
        setup_fit_line((struct ControlRect){27,box.y,box.x-35,box.h},tr(T_setup_capacity),INK);
        bool focused=field==CAPACITY && window_focus()==WIN_INSTALL && !confirm;
        control_field(box.x,box.y,box.w,box.h,focused);
        input_draw_line(box.x+10,box.y+9,box.x+box.w-9,capacity,NULL,focused);
        setup_fit_line(disk_help_line(w),tr(capacity_error?T_setup_capacity_invalid:T_setup_capacity_hint),
                       capacity_error?INK:DIM);
      } else draw_disk_method(w);
      struct ControlRect restart=restart_option(w);
      const int label_inset=CONTROL_SWITCH_WIDTH+10;
      control_switch((struct ControlRect){restart.x,restart.y,CONTROL_SWITCH_WIDTH,restart.h},auto_restart,false);
      setup_fit_line((struct ControlRect){restart.x+label_inset,restart.y,restart.w-label_inset,restart.h},
                     tr(T_setup_auto_restart),INK);
    }
  }
  if (strcmp(status,"done")) control_icon_action(disk_shortcut(h,0),IC_RELOAD,T_hardware_refresh,false);
  if (!confirm && strcmp(status,"done"))
    control_action(w-327,h-54,112,IC_BACK,tr(T_previous),false);
  if (!confirm && page>0)
    control_icon_action(disk_shortcut(h,1),IC_BACK,T_previous,false);
  if (!confirm && (page+1)*disks_per_page<count)
    control_icon_action(disk_shortcut(h,2),IC_FORWARD,T_next,false);
  if (confirm && !erase_dialog()) control_action(155,h-54,126,IC_BACK,tr(T_cancel_action),false);
  unsigned primary=disk_primary_title();
  enum Icon icon=primary==T_setup_retry_source || primary==T_setup_checking_source ? IC_RELOAD :
                 primary==T_setup_restart ? IC_POWER : IC_CHECK;
  if (erase_dialog()) draw_erase_dialog(w,h);
  else setup_action(disk_primary_button(w,h),icon,tr(primary),disk_primary_enabled());
}
bool install_view_focus_input(int x, int y, int w) {
  if (step==DISK && ready_to_install() && control_contains(capacity_box(w),x,y)) {
    if (!confirm && method==EMPTY_DISK) field=CAPACITY;
    else return false;
    desktop_invalidate(); return true;
  }
  if (step!=ACCOUNT || installer_busy() || !strcmp(status,"done") || !strcmp(status,"failed")) return false;
  for (int i=LOGIN;i<=REPEAT;++i) {
    struct ControlRect box=account_field(w,i);
    if (!control_contains(box,x,y)) continue;
    if (i>=PASSWORD && control_contains(password_eye(box),x,y)) return false;
    field=i;
    desktop_invalidate();
    return true;
  }
  return false;
}
void install_view_tap(int x,int y,int w,int h) {
  if (step==DISK) fit_disk_list(h);
  if (erase_dialog()) {
    if (control_contains(erase_button(w,h,false),x,y)) confirm=false;
    if (control_contains(erase_button(w,h,true),x,y)) action();
    desktop_invalidate();
    return;
  }
  if (show_provider_action() && control_contains(header_shortcut(w,false),x,y)) {
    linux_open_panel(WIN_PROVIDER);
    return;
  }
  if (control_contains(header_shortcut(w,true),x,y)) {
    linux_open_panel(WIN_LANGUAGE);
    return;
  }
  if (control_contains(network_shortcut(w),x,y)) {
    linux_open_panel(WIN_WIFI);
    return;
  }
  if (installer_busy()) return;
  if (step==DISK && install_view_focus_input(x,y,w)) return;
  if (step==ACCOUNT && strcmp(status,"done") && strcmp(status,"failed")) {
    if (control_contains(password_eye(account_field(w,PASSWORD)),x,y)) {
      show_password=!show_password; desktop_invalidate(); return;
    }
    if (control_contains(password_eye(account_field(w,REPEAT)),x,y)) {
      show_repeat=!show_repeat; desktop_invalidate(); return;
    }
    if (install_view_focus_input(x, y, w)) return;
    field=NO_FIELD;
    if (x>=w-206 && x<w-14 && y>=h-54 && y<h-18) advance_from_account();
    else if (x>=w-306 && x<w-206 && y>=h-54 && y<h-18) {
      explicit_bzero(password,sizeof password); explicit_bzero(repeat,sizeof repeat);
      show_password=show_repeat=false;
      *login=*display_name=0;
      account_error=0;
    }
    desktop_invalidate(); return;
  }
  if (step==TOOLS && strcmp(status,"done") && strcmp(status,"failed")) {
    if (x>=w-327 && x<w-215 && y>=h-54 && y<h-18) step=ACCOUNT;
    if (x>=26 && x<w-26 && y>=151 && y<201) tools=!tools;
    if (x>=w-206 && x<w-14 && y>=h-54 && y<h-18) step=DISK;
    desktop_invalidate(); return;
  }
  if (!confirm && strcmp(status,"done") && x>=w-327 && x<w-215 && y>=h-54 && y<h-18) {
    step=TOOLS; field=NO_FIELD; desktop_invalidate(); return;
  }
  if (disk_has_options() && control_contains(restart_option(w),x,y)) {
    auto_restart=!auto_restart; desktop_invalidate(); return;
  }
  if (!confirm && disk_on_page()) {
    const unsigned reason=disk_unavailable(chosen);
    if (reason==T_setup_disk_partitioned && control_contains(method_button(w,false),x,y)) select_method(false);
    if ((reason==T_setup_disk_partitioned || reason==T_setup_disk_signature) &&
        control_contains(method_button(w,true),x,y)) select_method(true);
  }
  if (y>=h-54 && y<h-18) {
    if (control_contains(disk_primary_button(w,h),x,y)) action();
    else if (strcmp(status,"done") && control_contains(disk_shortcut(h,0),x,y)) {
      confirm=false; field=NO_FIELD; command("refresh","",NULL,NULL);
    }
    else if (confirm && x>=155 && x<281) { confirm=false; field=NO_FIELD; }
    else if (!confirm && page>0 && control_contains(disk_shortcut(h,1),x,y)) { --page; field=NO_FIELD; }
    else if (!confirm && (page+1)*disks_per_page<count && control_contains(disk_shortcut(h,2),x,y)) { ++page; field=NO_FIELD; }
  } else if (!confirm && y>=TOP && y<TOP+disks_per_page*ROW) {
    int row=(y-TOP)/ROW, n=page*disks_per_page+row;
    if (n<count && chosen!=n && control_contains(disk_row(w,row),x,y)) choose_disk(n);
  }
  desktop_invalidate();
}
bool install_view_key(unsigned key,bool down) {
  if (installer_busy()) return true;
  if (erase_dialog()) {
    if (!down) return true;
    if (key==KEY_TAB) erase_accept_focused=!erase_accept_focused;
    if (key==KEY_LEFT || key==KEY_RIGHT) erase_accept_focused=key==KEY_RIGHT;
    if (key==KEY_ESCAPE) confirm=false;
    if (key==KEY_ENTER || key==KEY_KP_ENTER || key==KEY_SPACE) {
      if (erase_accept_focused) action();
      else confirm=false;
    }
    desktop_invalidate();
    return true;
  }
  if (step==ACCOUNT && strcmp(status,"done") && strcmp(status,"failed")) {
    if (key==KEY_TAB || key==KEY_ENTER || key==KEY_KP_ENTER || key==KEY_ESCAPE) {
      if (down) {
        if (key==KEY_ESCAPE) field=NO_FIELD;
        else if (key==KEY_TAB) field=field==REPEAT ? LOGIN : field+1;
        else if (field>=LOGIN && field<REPEAT) install_view_accept();
        else advance_from_account();
        desktop_invalidate();
      }
      return true;
    }
    if (down && field==NO_FIELD) field=LOGIN;
    return false;
  }
  if (step==DISK && field==CAPACITY) {
    if (key==KEY_TAB || key==KEY_ENTER || key==KEY_KP_ENTER || key==KEY_ESCAPE) {
      if (down) {
        install_view_accept();
      }
      return true;
    }
    return false;
  }
  if (!down) return true;
  if (step==TOOLS && strcmp(status,"done") && strcmp(status,"failed")) {
    if (key==KEY_ESCAPE) step=ACCOUNT;
    if (key==KEY_SPACE) tools=!tools;
    if (key==KEY_ENTER || key==KEY_KP_ENTER) step=DISK;
    desktop_invalidate(); return true;
  }
  if (key==KEY_ESCAPE) { if(confirm) confirm=false; else if(strcmp(status,"done"))step=TOOLS; }
  if (key==KEY_F5 && strcmp(status,"done")) { confirm=false; command("refresh","",NULL,NULL); }
  if (step==DISK && key==KEY_SPACE && disk_has_options()) auto_restart=!auto_restart;
  if (key==KEY_TAB && ready_to_install()) {
    if (!confirm && method==EMPTY_DISK) field=CAPACITY;
  }
  if (!confirm && disk_on_page()) {
    const unsigned reason=disk_unavailable(chosen);
    if (key==KEY_LEFT && reason==T_setup_disk_partitioned) select_method(false);
    if (key==KEY_RIGHT && (reason==T_setup_disk_partitioned || reason==T_setup_disk_signature)) select_method(true);
  }
  if (!confirm && key==KEY_DOWN && chosen+1<count) choose_disk(chosen+1);
  if (!confirm && key==KEY_UP && chosen>0) choose_disk(chosen-1);
  if (key==KEY_ENTER || key==KEY_KP_ENTER) action();
  page=chosen/disks_per_page; desktop_invalidate(); return true;
}
