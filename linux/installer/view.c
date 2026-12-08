#define _GNU_SOURCE
#include "../password-hash.h"
#include <pwd.h>
#include <grp.h>
#include <stdlib.h>
#include "view.h"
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
static char status[32], edition[80], location[256], disks[24][120], models[24][64];
static int count, chosen, page;
static bool confirm, tools, capacity_error;
static enum { ACCOUNT, TOOLS, DISK } step;
static enum { NO_FIELD, LOGIN, PASSWORD, REPEAT, CAPACITY } field;
static char login[33], password[128], repeat[128], capacity[10]="0";
static unsigned long long capacity_limit;
static unsigned account_error;
static const unsigned titles[]={0,T_monitor_user,T_password,T_setup_repeat,T_setup_capacity};
bool install_view_editing(void) {
  return (step==ACCOUNT && field!=NO_FIELD) || (step==DISK && field==CAPACITY);
}
const char *install_view_copy_text(void) { return field==CAPACITY ? capacity : field==LOGIN ? login : NULL; }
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
  char *value=field==LOGIN ? login : field==PASSWORD ? password : repeat;
  size_t cap=field==LOGIN ? sizeof login : sizeof password, n=strlen(value);
  if (c=='\b' && n) value[n-1]=0;
  else if (c>=32 && c<127 && n+1<cap) { value[n]=c; value[n+1]=0; }
  account_error=0; desktop_invalidate();
}
void install_view_accept(void) {
  if (field==NO_FIELD || field==REPEAT || field==CAPACITY) field=NO_FIELD;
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
  account_error=T_setup_account_error;
  const char *hash=password_hash(password);
  if (!hash) return false;
  char path[]=STATE ".account.XXXXXX";
  int fd=mkstemp(path);
  if (fd<0) return false;
  bool ok=dprintf(fd,"%s\n%s\n",login,hash)>0 && fsync(fd)==0;
  if (close(fd)!=0) ok=false;
  if (ok) ok=rename(path,STATE "account")==0;
  if (!ok) { unlink(path); return false; }
  explicit_bzero(password,sizeof password);
  explicit_bzero(repeat,sizeof repeat);
  account_error=0; field=NO_FIELD; return true;
}
static void advance_from_account(void) {
  if (!save_account()) return;
  step=TOOLS;
  linux_open_panel(WIN_PROVIDER);
}
static bool show_provider_action(void) {
  return step!=ACCOUNT && strcmp(status,"working") && strcmp(status,"running") && strcmp(status,"done");
}
static struct ControlRect header_shortcut(int w,bool language) {
  return (struct ControlRect){w-(language ? 54 : 102),18,40,36};
}
static void account_draw(int w,int h) {
  control_card(8,106,w-16,220);
  label(24,118,tr(T_setup_local_admin),INK,1,w-24);
  label(24,144,tr(T_setup_local_hint),DIM,1,w-24);
  for (int i=LOGIN;i<=REPEAT;++i) {
    int y=169+(i-LOGIN)*42;
    row_label(24,y,144,36,tr(titles[i]),INK,1,false);
    bool focused = (int)field == i && window_focus() == WIN_INSTALL;
    control_field(170,y,w-200,36,focused);
    char mask[sizeof password];
    size_t n=strlen(i==PASSWORD ? password : repeat);
    memset(mask,'*',n); mask[n]=0;
    const char *value = i==LOGIN ? login : mask;
    input_draw_line(181,y+10,w-42,value,NULL,focused);
  }
  if (account_error) wrap(24,302,w-22,tr(account_error),200,h-58,INK);
  control_action(w-206,h-54,192,IC_OPEN,tr(T_next_step),true);
}
enum { PER_PAGE=4, TOP=152, ROW=34, CAPACITY_Y=TOP+PER_PAGE*ROW+9 };
static struct ControlRect disk_shortcut(int h,int index) {
  return (struct ControlRect){12+index*46,h-54,40,36};
}
bool install_view_active(void) { return !access(STATE "edition", R_OK); }
static void read_line(const char *path, char *out, size_t cap) {
  out[0]=0;
  FILE *f=fopen(path,"r");
  if (!f) return;
  if (fgets(out,(int)cap,f)) out[strcspn(out,"\r\n")]=0;
  fclose(f);
}
static bool disk_path(int index,const char *entry,char path[112]) {
  char device[64];
  if (index>=count || sscanf(disks[index],"/dev/%63[A-Za-z0-9._-]",device)!=1) return false;
  snprintf(path,112,"/sys/block/%s/%s",device,entry);
  return true;
}
static void choose_disk(int index) {
  chosen=index;
  confirm=capacity_error=false;
  if (field==CAPACITY) field=NO_FIELD;
  strcpy(capacity,"0");
  capacity_limit=0;
  char path[112];
  if (!disk_path(index,"size",path)) return;
  FILE *size=fopen(path,"r");
  if (size) {
    unsigned long long sectors;
    if (fscanf(size,"%llu",&sectors)==1) capacity_limit=sectors/1953125;
    fclose(size);
  }
}
void install_view_poll(void) {
  char state[32], list[24][120]={{0}};
  read_line(STATE "status",state,sizeof state);
  read_line(STATE "edition",edition,sizeof edition);
  read_line(STATE "source-location",location,sizeof location);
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
    page=0; count=found; memcpy(disks,list,sizeof disks); choose_disk(0);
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
    else if (strcmp(status,"ready") && field==CAPACITY) field=NO_FIELD;
    desktop_invalidate();
  }
}
static void command(const char *action,const char *disk) {
  FILE *f=fopen(STATE "request.tmp","w");
  if (!f) return;
  int ok=fprintf(f,"%s\n%s\n%s\n%s\n",action,disk,tools?"yes":"no",capacity)>0;
  if (!fclose(f) && ok) rename(STATE "request.tmp",STATE "request");
}
static bool disk_on_page(void) { return chosen<count && chosen/PER_PAGE==page; }
static bool ready_to_install(void) {
  return (!strcmp(status,"ready") || !strcmp(status,"capacity")) && disk_on_page();
}
static bool valid_capacity(void) {
  unsigned long requested=strtoul(capacity,NULL,10);
  return *capacity && (!requested || (requested>=13 && (!capacity_limit || requested<=capacity_limit)));
}
static void action(void) {
  if (!strcmp(status,"done")) { power_restart(); return; }
  if (step==TOOLS) { step=DISK; return; }
  if (!ready_to_install()) return;
  field=NO_FIELD;
  if (!valid_capacity()) { capacity_error=true; return; }
  if (confirm) { command("install",disks[chosen]); confirm=false; }
  else confirm=true;
}
void install_view_draw(int w,int h) {
  control_card(8,8,w-16,88);
  bool show_provider = show_provider_action();
  label(22,21,edition,INK,1,header_shortcut(w,!show_provider).x-12);
  if (show_provider)
    control_icon_action(header_shortcut(w,false),IC_CHAT,T_provider_title,false);
  label(22,54,tr(T_setup_source),DIM,1,160);
  label(155,54,!strcmp(status,"source")?tr(T_setup_source_wait):location,INK,1,w-16);
  control_icon_action(header_shortcut(w,true),linux_locale_icon(desktop_locale()),T_sys_language,false);
  if (!strcmp(status,"running") || !strcmp(status,"working")) {
    linux_activity(22,122,ACCENT);
    label(53,124,tr(T_setup_busy),INK,1,w-20);
    return;
  }
  if (step==ACCOUNT && strcmp(status,"done") && strcmp(status,"failed")) { account_draw(w,h); return; }
  if (step==TOOLS && strcmp(status,"done") && strcmp(status,"failed")) {
    control_card(8,106,w-16,158);
    label(24,121,tr(T_dev_choice),INK,1,w-24);
    control_row(20,154,w-40,42,tools);
    control_field(30,165,20,20,tools);
    if (tools) linux_icon(IC_CHECK,31,166,18,ACCENT,0);
    row_label(60,154,w-86,42,tr(T_dev_compilers),INK,1,false);
    wrap(24,207,w-24,tr(T_dev_later),200,259,DIM);
    control_action(12,h-54,136,IC_BACK,tr(T_back),false);
    control_action(w-206,h-54,192,IC_OPEN,tr(T_next_step),true);
    return;
  }
  if (!strcmp(status,"done") || !strcmp(status,"failed")) {
    label(22,124,tr(!strcmp(status,"done")?T_setup_ok:T_setup_failed),INK,1,w-20);
    if (!strcmp(status,"done") && access(STATE "provider.json",R_OK))
      wrap(22,158,w-22,tr(T_local_ai_after_restart),158,h-60,DIM);
  } else {
    control_card(8,106,w-16,TOP-106+PER_PAGE*ROW+10);
    label(22,119,tr(confirm?T_setup_confirm:T_setup_target),INK,1,w-24);
    if (!count) label(22,TOP,tr(T_setup_empty),DIM,1,w-22);
    for (int i=0;i<PER_PAGE && page*PER_PAGE+i<count;++i) {
      int n=page*PER_PAGE+i, y=TOP+i*ROW;
      control_row(18,y,w-36,ROW-4,n==chosen);
      char title[184];
      const char *sequence=strstr(disks[n],"  #");
      int length=sequence ? (int)(sequence-disks[n]) : (int)strlen(disks[n]);
      if (*models[n]) snprintf(title,sizeof title,"%.*s  %s",length,disks[n],models[n]);
      else snprintf(title,sizeof title,"%.*s",length,disks[n]);
      label(30,y+8,title,INK,1,w-30);
    }
    if (disk_on_page()) {
      control_card(8,CAPACITY_Y-3,w-16,59);
      row_label(22,CAPACITY_Y,145,36,tr(T_setup_capacity),INK,1,false);
      bool focused=field==CAPACITY && window_focus()==WIN_INSTALL && !confirm;
      control_field(170,CAPACITY_Y,w-192,36,focused);
      input_draw_line(180,CAPACITY_Y+10,w-31,capacity,NULL,focused);
      label(22,CAPACITY_Y+43,tr(capacity_error?T_setup_capacity_invalid:T_setup_capacity_hint),
            capacity_error?INK:DIM,1,w-22);
    }
    label(22,CAPACITY_Y+62,tr(tools?T_dev_selected:T_dev_skipped),DIM,1,w-22);
  }
  control_icon_action(disk_shortcut(h,0),IC_RELOAD,T_hardware_refresh,false);
  if (!confirm && strcmp(status,"done"))
    control_icon_action(disk_shortcut(h,3),IC_CONSOLE,T_dev_tools,false);
  if (!confirm && page>0)
    control_icon_action(disk_shortcut(h,1),IC_BACK,T_previous,false);
  if (!confirm && (page+1)*PER_PAGE<count)
    control_icon_action(disk_shortcut(h,2),IC_FORWARD,T_next,false);
  if (confirm) control_action(155,h-54,126,IC_BACK,tr(T_cancel_action),false);
  if (!strcmp(status,"done") || ready_to_install())
    control_action(w-206,h-54,192,IC_CHECK,tr(!strcmp(status,"done")?T_setup_restart:confirm?T_setup_write:T_install),true);
}
bool install_view_focus_input(int x, int y, int w) {
  if (step==DISK && ready_to_install() && !confirm && x>=170 && x<w-22 &&
      y>=CAPACITY_Y && y<CAPACITY_Y+36) {
    field=CAPACITY; desktop_invalidate();
    return true;
  }
  if (step != ACCOUNT || !strcmp(status,"working") || !strcmp(status,"running") ||
      !strcmp(status,"done") || !strcmp(status,"failed") ||
      x < 170 || x >= w - 30 || y < 169 || y >= 169 + 3 * 42 || (y - 169) % 42 >= 36)
    return false;
  field = LOGIN + (y - 169) / 42;
  desktop_invalidate();
  return true;
}
void install_view_tap(int x,int y,int w,int h) {
  if (show_provider_action() && control_contains(header_shortcut(w,false),x,y)) {
    linux_open_panel(WIN_PROVIDER);
    return;
  }
  if (control_contains(header_shortcut(w,true),x,y)) {
    linux_open_panel(WIN_LANGUAGE);
    return;
  }
  if (!strcmp(status,"running") || !strcmp(status,"working")) return;
  if (step==DISK && install_view_focus_input(x,y,w)) return;
  if (step==ACCOUNT && strcmp(status,"done") && strcmp(status,"failed")) {
    if (install_view_focus_input(x, y, w)) return;
    field=NO_FIELD;
    if (x>=w-206 && x<w-14 && y>=h-54 && y<h-18) advance_from_account();
    desktop_invalidate(); return;
  }
  if (step==TOOLS && strcmp(status,"done") && strcmp(status,"failed")) {
    if (x>=12 && x<148 && y>=h-54 && y<h-18) step=ACCOUNT;
    if (x>=20 && x<w-20 && y>=154 && y<196) tools=!tools;
    if (x>=w-206 && x<w-14 && y>=h-54 && y<h-18) step=DISK;
    desktop_invalidate(); return;
  }
  if (!confirm && strcmp(status,"done") && control_contains(disk_shortcut(h,3),x,y)) {
    step=TOOLS; field=NO_FIELD; desktop_invalidate(); return;
  }
  if (y>=h-54 && y<h-18) {
    if (x>=w-206 && x<w-14) action();
    else if (control_contains(disk_shortcut(h,0),x,y)) { confirm=false; command("refresh",""); }
    else if (confirm && x>=155 && x<281) confirm=false;
    else if (!confirm && page>0 && control_contains(disk_shortcut(h,1),x,y)) { --page; field=NO_FIELD; }
    else if (!confirm && (page+1)*PER_PAGE<count && control_contains(disk_shortcut(h,2),x,y)) { ++page; field=NO_FIELD; }
  } else if (x>=18 && x<w-18 && y>=TOP && y<TOP+PER_PAGE*ROW) {
    int n=page*PER_PAGE+(y-TOP)/ROW;
    if (n<count && chosen!=n) choose_disk(n);
  }
  desktop_invalidate();
}
bool install_view_key(unsigned key,bool down) {
  if (!strcmp(status,"running") || !strcmp(status,"working")) return true;
  if (step==ACCOUNT && strcmp(status,"done") && strcmp(status,"failed")) {
    if (key==KEY_TAB || key==KEY_ENTER || key==KEY_KP_ENTER || key==KEY_ESCAPE) {
      if (down) {
        if (key==KEY_ESCAPE) field=NO_FIELD;
        else if (key==KEY_TAB) field=field==REPEAT ? LOGIN : field+1;
        else if (field==LOGIN || field==PASSWORD) install_view_accept();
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
      if (down) install_view_accept();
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
  if (key==KEY_F5) command("refresh","");
  if (key==KEY_TAB && ready_to_install() && !confirm) field=CAPACITY;
  if (key==KEY_DOWN && chosen+1<count) choose_disk(chosen+1);
  if (key==KEY_UP && chosen>0) choose_disk(chosen-1);
  if (key==KEY_ENTER || key==KEY_KP_ENTER) action();
  page=chosen/PER_PAGE; desktop_invalidate(); return true;
}
