// 本機站台庫。視窗與輸入事件使用同一組座標，站台資料與 MCP 共用。
#include "yourdesk-ui.h"
enum YdPage { YD_HOME,YD_LOGIN,YD_EDIT };
static struct ControlRect yd_quick(int w) { return (struct ControlRect){w>=740?208:112,54,w-(w>=740?406:310),34}; }
static struct ControlRect yd_search(int w) { return (struct ControlRect){w-(w>=760?272:216),110,w>=760?246:190,32}; }
static struct ControlRect yd_copy(int w) { return (struct ControlRect){w/2+142,5,30,32}; }
static int yd_sidebar(int w) { return w>=740?156:118; }
static int yd_left(int w) { return 26+yd_sidebar(w); }
static struct ControlRect yd_edit_field(int w,enum Field f) {
  return (struct ControlRect){w/2-96,97+(f==SITE_NAME?44:f==SITE_GROUP?88:0),284,34};
}
static struct ControlRect yd_submit(int w,bool edit) {
  return (struct ControlRect){w/2+76,edit?234:158,112,34};
}
static struct ControlRect yd_item_action(struct ControlRect b,int slot) {
  return (struct ControlRect){b.x+b.w-36-slot*31,b.y+11,30,32};
}
static int yd_rows(int h) { return h<235 ? 1:(h-176)/60; }
static struct ControlRect yd_item(int w,int n) {
  int left=yd_left(w);
  return (struct ControlRect){left,152+n*60,w-left-26,54};
}
static struct ControlRect yd_arrow(int w,bool next) {
  return (struct ControlRect){yd_search(w).x-(next?34:66),110,30,32};
}
static void yd_input(struct RemoteViewer *v,struct ControlRect b,enum Field f,const char *hint) {
  bool focus=v->field==f && window_focus()==v->window;
  const char *value=v->address;
  char mask[PASSWORD_BYTES]={0};
  if (f==PASSWORD) { memset(mask,'*',strlen(v->password)); value=mask; }
  if (f==SITE_NAME) value=v->site_name;
  if (f==SITE_SEARCH) value=v->query;
  if (f==SITE_GROUP) value=v->group_name;
  yd_box(b,YD_PAPER,focus?YD_GREEN:YD_LINE);
  input_draw_line(b.x+8,b.y+7,b.x+b.w-(f==SITE_SEARCH?32:8),value,hint,focus);
}
static bool yd_focus(struct RemoteViewer *v,int x,int y,int w) {
  enum Field f;
  if (v->page==YD_LOGIN) f=PASSWORD;
  else if (v->page==YD_EDIT) f=y<139?ADDRESS:y<183?SITE_NAME:SITE_GROUP;
  else f=y<99?ADDRESS:SITE_SEARCH;
  struct ControlRect b=v->page==YD_HOME ? (f==ADDRESS?yd_quick(w):yd_search(w)):yd_edit_field(w,f);
  if (!control_contains(b,x,y)) return false;
  v->field=f;
  input_caret_reset();
  desktop_invalidate();
  return true;
}
static void yd_close_sheet(struct RemoteViewer *v) {
  explicit_bzero(v->password,sizeof v->password);
  v->page=YD_HOME;
  v->field=ADDRESS;
  v->status=0;
  v->group_address[0]=0;
  desktop_invalidate();
}
static void yd_edit(struct RemoteViewer *v,const struct SavedSite *site) {
  yd_close_sheet(v);
  v->page=YD_EDIT;
  if (site) {
    strcpy(v->address,site->address);
    strcpy(v->group_address,site->address);
  }
  strcpy(v->site_name,site?site->label:"");
  strcpy(v->group_name,site?site->group:v->filter_group);
  v->field=*v->address?SITE_NAME:ADDRESS;
}
static void yd_save(struct RemoteViewer *v) {
  char address[SITE_BYTES];
  if (!site_address(v->address,address) || !site_label_valid(v->site_name) ||
      (*v->group_name && !site_label_valid(v->group_name))) { v->status=T_yd_site_invalid; return; }
  if (sites_failed) { v->status=T_yd_site_io; return; }
  unsigned index=*v->group_address?site_find(v->group_address):sites.count;
  if ((*v->group_address && index==sites.count) ||
      (site_find(address)<sites.count && site_find(address)!=index)) { v->status=T_yd_site_invalid; return; }
  if (index>=SITE_LIMIT) { v->status=T_yd_site_full; return; }
  struct SiteBook next=sites;
  if (index==next.count) ++next.count;
  strcpy(next.items[index].address,address);
  strcpy(next.items[index].label,v->site_name);
  strcpy(next.items[index].group,v->group_name);
  v->status=site_commit(&next);
  if (!v->status) {
    yd_close_sheet(v);
    v->query[0]=v->filter_group[0]=0;
    v->ungrouped=false;
    v->status=T_yd_site_saved;
  }
}
static struct SiteResults yd_matches(struct RemoteViewer *v) {
  struct SiteResults matches=site_search(v->query);
  unsigned count=0;
  for (unsigned i=0;i<matches.count;i++) {
    const char *group=sites.items[matches.index[i]].group;
    if (v->ungrouped ? !*group : !*v->filter_group || !strcmp(group,v->filter_group))
      matches.index[count++]=matches.index[i];
  }
  matches.count=count;
  return matches;
}
struct YdGroups { const char *name[SITE_LIMIT+2]; unsigned size[SITE_LIMIT+2],n; };
static struct YdGroups yd_groups(void) {
  struct YdGroups groups={.n=2};
  groups.name[0]=tr(T_yd_all);
  groups.name[1]=tr(T_yd_none);
  groups.size[0]=sites.count;
  for (unsigned i=0;i<sites.count;i++) {
    const char *g=sites.items[i].group;
    unsigned k=1;
    if (*g) {
      for (k=2;k<groups.n && strcmp(g,groups.name[k]);k++) {}
      if (k==groups.n) groups.name[groups.n++]=g;
    }
    groups.size[k]++;
  }
  return groups;
}
static void yd_draw_sheet(struct RemoteViewer *v,int w) {
  bool edit=v->page==YD_EDIT;
  int x=w/2-208;
  struct ControlRect card={x,42,416,edit?240:164};
  rounded(x+2,46,416,card.h,8,YD_LINE);
  yd_box(card,YD_PAPER,YD_LINE);
  yd_text(x+18,46,340,40,edit?tr(*v->group_address?T_yd_edit:T_yd_add):v->address,YD_TEXT,16,true);
  const enum Field fields[]={ADDRESS,SITE_NAME,SITE_GROUP};
  const unsigned keys[]={T_yourdesk_address,T_yd_site_name,T_yd_groups};
  for (int i=0;i<(edit?3:1);i++) {
    enum Field field=edit?fields[i]:PASSWORD;
    struct ControlRect b=yd_edit_field(w,field);
    yd_text(x+16,b.y,94,34,tr(edit?keys[i]:T_password),YD_SUB,13,false);
    yd_input(v,b,field,NULL);
  }
  struct ControlRect submit=yd_submit(w,edit);
  yd_button(submit,edit?T_yd_save:T_connect,true);
  yd_button((struct ControlRect){submit.x-99,submit.y,90,34},T_cancel_action,false);
  if (v->status) yd_text(x+12,submit.y,159,34,tr(v->status),YD_RED,12,false);
}
static void yd_library(struct RemoteViewer *v,int w,int h) {
  sites_load();
  const int side=yd_sidebar(w),left=yd_left(w),rows=yd_rows(h);
  struct YdGroups groups=yd_groups();
  unsigned selected=v->ungrouped?1:0;
  for (unsigned i=2;i<groups.n;i++) if (!strcmp(groups.name[i],v->filter_group)) selected=i;
  if (!selected) v->filter_group[0]=0;
  struct SiteResults m=yd_matches(v);
  if (site_page*rows>=m.count) site_page=0;
  unsigned first=site_page*rows;
  rounded(0,0,w,h,0,YD_BG);
  rounded(0,0,w,43,0,YD_PAPER);
  rounded(0,42,w,1,0,YD_LINE);
  rounded(16,9,24,24,5,0x176d52);
  linux_icon(IC_MONITOR,19,12,18,0xffffff,0);
  yd_text(49,0,120,42,"YourDesk",YD_TEXT,19,true);
  if (w>=900) yd_text(157,0,120,42,tr(T_yd_space),YD_SUB,12,false);
  struct ControlRect copy=yd_copy(w);
  const char *uid=yourdesk_local_id();
  yd_text(copy.x-307,0,67,42,tr(T_yd_my_id),YD_SUB,12,true);
  yd_text(copy.x-238,0,240,42,uid,YD_TEXT,13,false);
  if (strlen(uid)==27) yd_icon(copy,IC_COPY,T_clipboard_copy,YD_SUB);
  int badge=w>=730?w-155:copy.x+34;
  rounded(badge,18,6,6,3,yourdesk_host_sharing()?YD_GREEN:YD_SUB);
  yd_text(badge+12,0,w-badge-16,42,tr(yourdesk_sharing_label()),YD_SUB,12,false);
  yd_icon((struct ControlRect){10,51,38,38},IC_SETTINGS,T_yd_settings,YD_SUB);
  struct ControlRect quick=yd_quick(w);
  if (quick.x>=208) yd_text(quick.x-10-text_width_pixels(tr(T_yd_quick),13),54,138,34,tr(T_yd_quick),YD_SUB,13,true);
  yd_input(v,quick,ADDRESS,tr(T_yd_target));
  yd_button((struct ControlRect){w-190,54,74,34},T_connect,false);
  yd_button((struct ControlRect){w-108,54,94,34},T_yd_add,true);
  yd_box((struct ControlRect){14,99,w-28,h-126},YD_PAPER,YD_LINE);
  rounded(15,100,side-1,h-128,5,YD_SIDE);
  rounded(14+side,100,1,h-128,0,YD_LINE);
  yd_text(27,105,side-42,34,tr(T_yd_groups),YD_SUB,13,true);
  yd_icon((struct ControlRect){side-20,106,30,30},IC_ADD,T_yd_add_group,YD_SUB);
  unsigned slots=(h-176)/34;
  if (v->group_top+slots>groups.n) v->group_top=groups.n>slots?groups.n-slots:0;
  for (unsigned n=0;n<slots && n+v->group_top<groups.n;n++) {
    unsigned i=n+v->group_top;
    int y=144+34*(int)n;
    if (selected==i) rounded(21,y,side-14,32,5,YD_PALE);
    linux_icon(i==0?IC_GRID_VIEW:IC_FOLDER,26,y+9,14,YD_SUB,0);
    yd_text(46,y,side-62,32,groups.name[i],selected==i?YD_GREEN:YD_TEXT,13,selected==i);
    char count[12]; snprintf(count,sizeof count,"%u",groups.size[i]);
    yd_text(side-12,y,24,32,count,YD_SUB,12,false);
  }
  if (groups.n>slots) {
    yd_icon((struct ControlRect){22,h-60,32,30},IC_UP,T_previous,YD_SUB);
    yd_icon((struct ControlRect){side-30,h-60,32,30},IC_DOWN,T_next,YD_SUB);
  }
  struct ControlRect search=yd_search(w);
  char title[128];
  snprintf(title,sizeof title,"%s  ·  %u",groups.name[selected],m.count);
  yd_text(left,109,search.x-left-69,34,title,YD_TEXT,14,true);
  if (first) yd_icon(yd_arrow(w,false),IC_BACK,T_previous,YD_SUB);
  if (first+rows<m.count) yd_icon(yd_arrow(w,true),IC_FORWARD,T_next,YD_SUB);
  yd_input(v,search,SITE_SEARCH,tr(T_yd_site_search));
  yd_icon((struct ControlRect){search.x+search.w-32,110,32,32},*v->query?IC_CLOSE:IC_SEARCH,T_yd_site_search,YD_SUB);
  if (!m.count) yd_text(left,154,w-left-40,38,tr(sites_failed?T_yd_site_io:T_yd_site_empty),YD_SUB,14,false);
  for (int n=0;n<rows && first+n<m.count;n++) {
    unsigned i=m.index[first+n];
    const struct SavedSite *site=&sites.items[i];
    struct ControlRect r=yd_item(w,n);
    bool confirm=site_confirm==i+1;
    yd_box(r,!strcmp(site->address,v->address)?YD_PALE:YD_PAPER,YD_LINE);
    rounded(left+10,r.y+13,28,28,5,YD_PALE);
    linux_icon(IC_DISPLAY,left+15,r.y+18,18,YD_SUB,0);
    int span=r.w-181, name=span>=300?span/2:span;
    if (confirm) name=span/2;
    yd_text(left+46,r.y+5,name,23,site->label,YD_TEXT,14,true);
    yd_text(left+46,r.y+26,name,22,*site->group?site->group:tr(T_yd_none),YD_SUB,12,false);
    if (confirm) yd_text(left+46+name,r.y,span-name+22,54,tr(T_yd_site_confirm),YD_RED,13,true);
    else if (name<span) yd_text(left+48+name,r.y,span-name-4,54,site->address,YD_SUB,13,false);
    if (!confirm && i) yd_icon(yd_item_action(r,3),IC_UP,T_yd_site_first,YD_SUB);
    yd_icon(yd_item_action(r,2),confirm?IC_CHECK:IC_DELETE,confirm?T_yd_site_confirm:T_delete_action,YD_RED);
    yd_icon(yd_item_action(r,1),confirm?IC_CLOSE:IC_NEW,confirm?T_cancel_action:T_yd_edit,YD_SUB);
    if (!confirm) yd_icon(yd_item_action(r,0),IC_DISPLAY,T_connect,YD_SUB);
  }
  yd_text(14,h-26,w-166,26,v->status?tr(v->status):"YourDesk · P2P",YD_SUB,12,false);
  yd_text(w-150,h-26,142,26,AGENTICOS_RELEASE,YD_SUB,11,false);
  if (v->fd>=0) {
    int x=(w-360)/2,y=(h-222)/2;
    yd_box((struct ControlRect){x,y,360,222},YD_PAPER,YD_LINE);
    linux_activity(x+169,y+22,YD_GREEN);
    row_label_pixels_weight(x+10,y+52,340,32,tr(T_yd_connecting),YD_TEXT,17,true,true);
    row_label_pixels_weight(x+10,y+86,340,26,*v->site_name?v->site_name:v->address,YD_TEXT,15,true,true);
    row_label_pixels(x+10,y+119,340,24,tr(T_yd_secure),YD_SUB,14,true);
    rounded(x+22,y+155,316,1,0,YD_LINE);
    yd_button((struct ControlRect){w/2-60,y+171,120,34},T_yd_cancel,false);
  } else if (v->page!=YD_HOME) yd_draw_sheet(v,w);
}
static void yd_tap(struct RemoteViewer *v,int x,int y,int w,int h) {
  sites_load();
  if (v->page!=YD_HOME) {
    bool edit=v->page==YD_EDIT;
    struct ControlRect b=yd_submit(w,edit);
    if (control_contains(b,x,y)) remote_viewer_accept(v);
    else if (control_contains((struct ControlRect){b.x-99,b.y,90,34},x,y)) yd_close_sheet(v);
    else yd_focus(v,x,y,w);
    desktop_invalidate();
    return;
  }
  unsigned confirm=site_confirm;
  site_confirm=0;
  desktop_invalidate();
  if (control_contains(yd_copy(w),x,y)) {
    const char *id=yourdesk_local_id();
    if (strlen(id)==27) clipboard_copy(id);
    return;
  }
  if (control_contains((struct ControlRect){10,51,38,38},x,y)) { yourdesk_preferences_open(); return; }
  if (control_contains((struct ControlRect){w-108,54,94,34},x,y)) { yd_edit(v,NULL);return; }
  if (control_contains((struct ControlRect){w-190,54,74,34},x,y)) { v->field=ADDRESS; remote_viewer_accept(v);return; }
  if (control_contains(yd_search(w),x,y) && x>=w-58) { v->query[0]=0; site_filter_changed(); v->field=SITE_SEARCH;return; }
  if (yd_focus(v,x,y,w)) return;
  int side=yd_sidebar(w);
  if (x>=14 && x<side+14 && y>=99) {
    struct YdGroups groups=yd_groups();
    unsigned slots=(h-176)/34;
    if (y<144 && x>=side-20) { yd_edit(v,NULL); v->field=SITE_GROUP; return; }
    if (groups.n>slots && y>=h-60) {
      if (x<side/2 && v->group_top) --v->group_top;
      else if (x>=side/2 && v->group_top+slots<groups.n) ++v->group_top;
    } else if (y>=144) {
      unsigned n=(y-144)/34,i=n+v->group_top;
      if (n<slots && i<groups.n) {
        strcpy(v->filter_group,i>=2?groups.name[i]:"");
        v->ungrouped=i==1;
        site_filter_changed();
      }
    }
    return;
  }
  struct SiteResults m=yd_matches(v);
  int rows=yd_rows(h);
  unsigned first=site_page*rows;
  if (first && control_contains(yd_arrow(w,false),x,y)) { --site_page;return; }
  if (first+rows<m.count && control_contains(yd_arrow(w,true),x,y)) { ++site_page;return; }
  for (int n=0;n<rows && first+n<m.count;n++) {
    struct ControlRect r=yd_item(w,n);
    if (!control_contains(r,x,y)) continue;
    unsigned i=m.index[first+n];
    struct SavedSite *site=&sites.items[i];
    if (control_contains(yd_item_action(r,2),x,y)) {
      if (confirm==i+1) v->status=site_change(site->address,NULL);
      else site_confirm=i+1;
    } else if (confirm!=i+1) {
      if (control_contains(yd_item_action(r,1),x,y)) yd_edit(v,site);
      else if (i && control_contains(yd_item_action(r,3),x,y)) v->status=site_first(site->address);
      else { site_select(v,site); v->page=YD_LOGIN; }
    }
    return;
  }
}
