#define _POSIX_C_SOURCE 200809L
#include "firewall-view.h"
#include "../ui/collection.h"
#include "../ui/input-text.h"
#include "strings.h"
#include "../ui/surface.h"
#include <errno.h>
#include <ctype.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

enum { MAX_RULES = 128, LIST_Y = 142, ROW_H = 42, MANUAL_SERVICE = 5, ORIGINAL_SERVICE_MASK = 15 };
enum Page { RULES, RULE_FORM, REMOVE_RULE, SERVICE_RULES };
enum Focus { BACK, SWITCH, ADD, REFRESH, ROW, TCP, UDP, PORT, SOURCE, INTERFACE, SAVE, CANCEL, REMOVE,
             SERVICE_BUTTON, SERVICE_FIRST, SERVICE_LAST = SERVICE_FIRST + MANUAL_SERVICE - 1 };
static const struct { const char *id; unsigned caption; } services[] = {
  {"ipmi",T_settings_ipmi},{"redfish",T_settings_redfish},{"ssh",T_firewall_ssh},
  {"yourdesk",T_firewall_yourdesk},{"local-ai-api",T_local_ai_api_switch},
  [MANUAL_SERVICE]={"manual",T_firewall_manual},
  {"airdrop",0},
};
struct Rule {
  unsigned service;
  bool udp, paused;
  char port[FIREWALL_PORT_CAP], source[48], destination[48], interface[FIREWALL_INTERFACE_CAP];
};
struct Snapshot {
  bool valid, enabled, backend, counted, interfaces, port_ranges;
  char active;
  size_t count;
  unsigned service_mask, service_enabled;
  uint64_t blocked;
  struct Rule rows[MAX_RULES];
};
struct Request { enum FirewallCommand command; struct FirewallRuleInput rule, original; const char *service; };
static struct {
  struct Snapshot shown, incoming;
  bool pending, foreground, error, malformed, eof, editing;
  size_t used, first;
  int fd;
  pid_t child;
  enum Page page;
  enum Focus focus;
  enum FirewallStatusFormat format;
  struct Request queued, request;
  struct FirewallRuleInput form;
  struct Rule selected;
  unsigned issue;
  unsigned rejected;
  uint64_t refresh;
  struct ScrollBarInput scroll;
  char line[160];
} view = {.fd=-1,.focus=SWITCH};

static struct ControlRect back_box(void) { return control_quick_button(12,8); }
static struct ControlRect refresh_box(int w) { return control_quick_button(w-52,8); }
static struct ControlRect add_box(int w) { return control_quick_button(w-100,8); }
static struct ControlRect services_box(int w) { return control_quick_button(w-148,8); }
static struct ControlRect service_box(int w,unsigned i) { return (struct ControlRect){12,92+42*(int)i,w-24,40}; }
static struct ControlRect switch_box(int w) { return (struct ControlRect){12,52,w-24,40}; }
static struct ListView rules(int w,int h) {
  return list_view((struct ControlRect){12,LIST_Y,w-36,h-LIST_Y-10},ROW_H);
}
static struct ScrollBar rule_bar(int w,int h) {
  struct ListView list = rules(w,h);
  return scroll_bar((struct ControlRect){w-24,LIST_Y,16,list.area.h},view.shown.count,(size_t)list.rows,view.first);
}

static bool busy(void) { return (view.pending && view.foreground) || view.queued.command; }

static void start_request(struct Request request,bool foreground) {
  if (view.child > 0) return;
  view.request = request;
  view.child = desktop_start_firewall(request.command,request.rule,request.original,
                                      request.service,view.format,&view.fd);
  view.pending = view.child > 0;
  view.foreground = foreground;
  if (foreground) view.error = false;
  view.malformed = view.eof = false;
  view.used = 0;
  view.incoming = (struct Snapshot){0};
  if (!view.pending || fcntl(view.fd,F_SETFL,O_NONBLOCK)<0) {
    if (view.fd >= 0) close(view.fd);
    view.fd = -1;
    view.eof = view.malformed = true;
    view.error = foreground;
  } else shutdown(view.fd,SHUT_WR);
  if (foreground) desktop_invalidate();
}

static void query(enum FirewallCommand command,bool foreground) {
  if (command==FIREWALL_STATUS && view.format!=BASIC_STATUS) command = FIREWALL_STATUS_STATS;
  start_request((struct Request){.command=command},foreground);
}

static void mutate(struct Request request) {
  if (busy()) return;
  if (view.pending) view.queued = request;
  else start_request(request,true);
  desktop_invalidate();
}

void firewall_view_close(void) {
  view.page = RULES;
  view.focus = SWITCH;
  view.form = (struct FirewallRuleInput){0};
  view.selected = (struct Rule){0};
  view.queued = (struct Request){0};
  view.issue = 0;
  view.rejected = 0;
  view.error = false;
  view.editing = false;
  view.scroll = (struct ScrollBarInput){0};
}

void firewall_view_open(void) {
  firewall_view_close();
  view.first = 0;
  view.refresh = 0;
  if (!view.pending) view.format = PORT_RANGE_STATUS;
  query(FIREWALL_STATUS,true);
}

static bool form_request(void) {
  return view.page==RULE_FORM &&
         view.request.command==(view.editing ? FIREWALL_REPLACE : FIREWALL_ALLOW);
}

static unsigned port_issue(void) {
  return view.shown.port_ranges ? T_firewall_ports_invalid : T_settings_port_range;
}

static bool valid_ports(const char *text,bool range) {
  if (*text<'0' || *text>'9') return false;
  char *end;
  unsigned long first = strtoul(text,&end,10);
  if (!first || first>UINT16_MAX) return false;
  if (!*end) return true;
  if (!range || *end!='-' || end[1]<'0' || end[1]>'9') return false;
  unsigned long last = strtoul(end+1,&end,10);
  return !*end && last>first && last<=UINT16_MAX;
}

static bool event(char *line) {
  struct Snapshot *s = &view.incoming;
  if (!s->valid) {
    if (!strncmp(line,"E\t",2) && form_request()) {
      view.issue = !strcmp(line+2,"port") ? port_issue() :
                   !strcmp(line+2,"source") ? T_firewall_source_invalid :
                   !strcmp(line+2,"interface") ? T_firewall_interface_invalid :
                   !strcmp(line+2,"missing") ? T_firewall_rule_missing :
                   !strcmp(line+2,"exists") ? T_firewall_rule_exists : T_firewall_failed;
      return true;
    }
    if (strlen(line)!=7 || line[0]!='S' || line[1]!='\t' || line[3]!='\t' || line[5]!='\t' ||
        !strchr("01",line[2]) || !strchr("01",line[4]) || !strchr("01?",line[6])) return false;
    s->valid = true;
    s->enabled = line[2]=='1';
    s->backend = line[4]=='1';
    s->active = line[6];
    return true;
  }
  if (!strcmp(line,"I")) {
    if (s->interfaces) return false;
    s->interfaces = true;
    return true;
  }
  if (!strcmp(line,"V\tport-ranges")) {
    if (s->port_ranges) return false;
    s->port_ranges = true;
    return true;
  }
  if (!strncmp(line,"B\t",2)) {
    char *end;
    const char *packets = line+2;
    if (s->counted || s->active!='1' || *packets<'0' || *packets>'9') return false;
    errno = 0;
    uintmax_t value = strtoumax(packets,&end,10);
    if (errno || *end!='\t' || value>UINT64_MAX) return false;
    const char *bytes = end+1;
    if (*bytes<'0' || *bytes>'9') return false;
    errno = 0;
    strtoumax(bytes,&end,10);
    if (errno || *end) return false;
    s->counted = true;
    s->blocked = (uint64_t)value;
    return true;
  }
  if (!strncmp(line,"A\t",2)) {
    char *setting = strchr(line+2,'\t');
    if (!setting || strlen(setting)!=2 || !strchr("01",setting[1])) return false;
    for (unsigned i=0;i<MANUAL_SERVICE;++i) {
      size_t size = strlen(services[i].id);
      if (size!=(size_t)(setting-(line+2)) || strncmp(line+2,services[i].id,size)) continue;
      unsigned bit = 1u<<i;
      if (s->service_mask & bit) return false;
      s->service_mask |= bit;
      if (setting[1]=='1') s->service_enabled |= bit;
      return true;
    }
    return false;
  }
  if (s->count==MAX_RULES) return true;
  struct Rule *r = &s->rows[s->count];
  if (s->interfaces) {
    char *separator = strrchr(line,'\t');
    if (!separator) return false;
    *separator = 0;
    const char *name = separator+1;
    size_t length = strlen(name);
    if (!length || length>=sizeof r->interface ||
        (strcmp(name,"-") && (name[0]=='-' || strspn(name,"0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz._-")!=length)))
      return false;
    if (strcmp(name,"-")) memcpy(r->interface,name,length+1);
  }
  char kind, service[12], protocol[4], extra;
  if (sscanf(line,"%c\t%11s\t%3s\t%11s\t%47s\t%47s %c",&kind,service,protocol,r->port,
             r->source,r->destination,&extra)!=6 || (kind!='R' && kind!='P') ||
      (kind=='P' && strcmp(service,services[MANUAL_SERVICE].id)) || !valid_ports(r->port,s->port_ranges) ||
      (strcmp(protocol,"tcp") && strcmp(protocol,"udp"))) return false;
  for (unsigned i=0;i<sizeof services/sizeof *services;++i) {
    if (strcmp(service,services[i].id)) continue;
    r->service = i;
    r->udp = !strcmp(protocol,"udp");
    r->paused = kind=='P';
    ++s->count;
    return true;
  }
  return false;
}

void firewall_view_poll(bool visible,uint64_t now) {
  if (view.pending) {
    bool changed = false;
    char buffer[512];
    for (int chunk=0;view.fd>=0 && chunk<8;++chunk) {
      ssize_t len = read(view.fd,buffer,sizeof buffer);
      if (len<0 && (errno==EAGAIN || errno==EINTR)) break;
      if (len<=0) {
        close(view.fd);
        view.fd = -1;
        view.eof = true;
        view.malformed |= len<0 || view.used!=0;
        break;
      }
      for (ssize_t i=0;i<len && !view.malformed;++i) {
        char ch = buffer[i];
        if (ch=='\n') {
          view.line[view.used] = 0;
          view.malformed = !event(view.line);
          view.used = 0;
        } else if (view.used+1<sizeof view.line) view.line[view.used++] = ch;
        else view.malformed = true;
      }
    }
    if (view.eof) {
      int status;
      pid_t done = waitpid(view.child,&status,WNOHANG);
      if (done>0 || (done<0 && errno==ECHILD)) {
        bool ok = done>0 && WIFEXITED(status) && WEXITSTATUS(status)==0 &&
                  view.incoming.valid && !view.malformed &&
                  (view.format>SERVICE_STATUS ||
                   (view.incoming.service_mask & ORIGINAL_SERVICE_MASK)==ORIGINAL_SERVICE_MASK) &&
                  (view.format>INTERFACE_STATUS || view.incoming.interfaces) &&
                  (view.format!=PORT_RANGE_STATUS || view.incoming.port_ranges);
        if (!view.incoming.valid && view.request.command==FIREWALL_STATUS_STATS &&
            !view.queued.command) {
          view.child = 0;
          view.pending = false;
          ++view.format;
          query(FIREWALL_STATUS,view.foreground);
          return;
        }
        changed = view.foreground;
        if (ok) {
          changed |= memcmp(&view.shown,&view.incoming,sizeof view.shown)!=0;
          view.shown = view.incoming;
          if (form_request() || (view.page==REMOVE_RULE && view.request.command==FIREWALL_REMOVE)) {
            view.page = RULES;
            view.focus = ADD;
            view.selected = (struct Rule){0};
            view.first = 0;
          }
        } else if (view.foreground || !view.shown.valid) {
          view.error = true;
          if (form_request()) {
            if (view.issue==port_issue()) view.focus=PORT;
            if (view.issue==T_firewall_source_invalid) view.focus=SOURCE;
            if (view.issue==T_firewall_interface_invalid) view.focus=INTERFACE;
          }
        }
        view.child = 0;
        view.pending = false;
        view.refresh = now+2000;
        if (view.queued.command) {
          struct Request request = view.queued;
          view.queued = (struct Request){0};
          start_request(request,true);
        }
      }
    }
    if (visible && changed) desktop_invalidate();
  } else if (visible && now>=view.refresh) {
    view.refresh = now+2000;
    query(FIREWALL_STATUS,!view.shown.valid && !view.error);
  }
  if (scroll_bar_tick(&view.scroll,now) && visible) desktop_invalidate();
}

static void toggle(void) {
  if (!busy() && view.shown.valid && (view.shown.enabled || view.shown.backend)) {
    enum FirewallCommand command = view.shown.enabled ? FIREWALL_DISABLE : FIREWALL_ENABLE;
    mutate((struct Request){.command=command});
  }
}

static struct ControlRect form_field(int w,enum Focus focus) {
  if (focus==INTERFACE) return (struct ControlRect){24,182,w-48,36};
  int port_w = view.shown.port_ranges ? 136 : 104;
  return focus==PORT ? (struct ControlRect){24,120,port_w,36} :
                        (struct ControlRect){40+port_w,120,w-64-port_w,36};
}
static struct ControlRect protocol_box(enum Focus focus) {
  return (struct ControlRect){focus==TCP ? 24 : 104,54,72,34};
}
static struct ControlRect confirm_box(int w,enum Focus focus) {
  return (struct ControlRect){w-(focus==CANCEL ? 272 : 140),132,120,36};
}
static struct ControlRect remove_box(struct ControlRect row) {
  return control_quick_button(row.x+row.w-CONTROL_QUICK_WIDTH-6,row.y+3);
}
static struct ControlRect edit_box(struct ControlRect row) {
  struct ControlRect r = remove_box(row);
  r.x -= CONTROL_QUICK_WIDTH+CONTROL_QUICK_GAP;
  return r;
}
static struct ControlRect rule_switch_box(struct ControlRect row) {
  struct ControlRect r = edit_box(row);
  r.x -= CONTROL_QUICK_WIDTH+CONTROL_QUICK_GAP;
  return r;
}

static char *field_value(void) {
  if (view.page!=RULE_FORM || busy()) return NULL;
  if (view.focus==PORT) return view.form.port;
  if (view.focus==SOURCE) return view.form.source;
  if (view.focus==INTERFACE && view.shown.interfaces) return view.form.interface;
  return NULL;
}
const char *firewall_view_editor(void) { return field_value(); }
unsigned firewall_view_input_label(void) {
  return view.focus==PORT ? (view.shown.port_ranges ? T_firewall_rule_ports : T_firewall_rule_port) :
         view.focus==INTERFACE ? T_firewall_rule_interface : T_firewall_rule_source;
}
bool firewall_view_focus_input(int x,int y,int w) {
  if (view.page!=RULE_FORM || busy()) return false;
  if (control_contains(form_field(w,PORT),x,y)) view.focus=PORT;
  else if (control_contains(form_field(w,SOURCE),x,y)) view.focus=SOURCE;
  else if (view.shown.interfaces && control_contains(form_field(w,INTERFACE),x,y)) view.focus=INTERFACE;
  else return false;
  input_caret_reset();
  desktop_invalidate();
  return true;
}

static bool field_byte(unsigned char ch) {
  if (view.focus==PORT) return (ch>='0' && ch<='9') || (view.shown.port_ranges && (ch=='-' || ch==':'));
  if (view.focus==INTERFACE) return (ch>='a' && ch<='z') || (ch>='A' && ch<='Z') ||
                                    (ch>='0' && ch<='9') || ch=='.' || ch=='_' || ch=='-';
  return isxdigit(ch) || ch==':' || ch=='.' || ch=='/';
}
static void append_field(const char *text,size_t length) {
  char *field = field_value();
  if (!field || !length) return;
  size_t used = strlen(field), cap = view.focus==PORT ? (view.shown.port_ranges ? sizeof view.form.port : 6) :
    view.focus==INTERFACE ? sizeof view.form.interface : sizeof view.form.source;
  bool valid = length < cap-used;
  for (size_t i=0;i<length && valid;++i) valid = field_byte((unsigned char)text[i]);
  if (valid) {
    memcpy(field+used,text,length);
    field[used+length] = 0;
    view.issue = 0;
    view.rejected &= ~(1u<<view.focus);
  } else {
    view.rejected |= 1u<<view.focus;
    view.issue = view.focus==PORT ? port_issue() :
                 view.focus==INTERFACE ? T_firewall_interface_invalid : T_firewall_source_invalid;
  }
  input_caret_reset();
  desktop_invalidate();
}
void firewall_view_character(char ch) {
  char *field = field_value();
  if (!field) return;
  if (ch=='\b') {
    size_t used = strlen(field);
    if (used) field[used-1] = 0;
    view.rejected &= ~(1u<<view.focus);
    view.issue = 0;
    input_caret_reset();
    desktop_invalidate();
  } else if (ch>=32 && ch<127) append_field(&ch,1);
}
void firewall_view_paste(const char *text) {
  while (isspace((unsigned char)*text)) ++text;
  size_t length = strlen(text);
  while (length && isspace((unsigned char)text[length-1])) --length;
  append_field(text,length);
}

static size_t selected_index(void) {
  for (size_t i=0;i<view.shown.count;++i) {
    const struct Rule *rule = &view.shown.rows[i], *selected = &view.selected;
    if (rule->service==selected->service && !strcmp(rule->port,selected->port) && rule->udp==selected->udp &&
        !strcmp(rule->source,selected->source) && !strcmp(rule->destination,selected->destination) &&
        !strcmp(rule->interface,selected->interface)) return i;
  }
  return view.shown.count;
}
static struct FirewallRuleInput rule_input(const struct Rule *rule) {
  struct FirewallRuleInput input = {.udp=rule->udp};
  memcpy(input.port,rule->port,sizeof input.port);
  if (*rule->source!='-') snprintf(input.source,sizeof input.source,"%s",rule->source);
  memcpy(input.interface,rule->interface,sizeof input.interface);
  return input;
}
static void toggle_rule(const struct Rule *rule) {
  if (rule->service!=MANUAL_SERVICE) return;
  mutate((struct Request){
    .command=rule->paused ? FIREWALL_RESUME : FIREWALL_PAUSE,
    .rule=rule_input(rule),
  });
}
static void open_services(void) {
  if (busy() || !view.shown.service_mask) return;
  view.page = SERVICE_RULES;
  view.focus = SERVICE_FIRST;
  view.error = false;
}
static void toggle_service(unsigned i) {
  if (i>=MANUAL_SERVICE || !(view.shown.service_mask & (1u<<i))) return;
  bool enabled = (view.shown.service_enabled & (1u<<i))!=0;
  mutate((struct Request){
    .command=enabled ? FIREWALL_PAUSE_SERVICE : FIREWALL_RESUME_SERVICE,
    .service=services[i].id,
  });
}
static void open_rule_form(const struct Rule *rule) {
  if (busy() || !view.shown.valid || (rule && rule->service!=MANUAL_SERVICE)) return;
  view.page = RULE_FORM;
  view.focus = PORT;
  view.editing = rule!=NULL;
  if (rule) view.selected = *rule;
  view.form = rule ? rule_input(rule) : (struct FirewallRuleInput){0};
  view.issue = view.rejected = 0;
  view.error = false;
  input_caret_reset();
}
static void open_remove(const struct Rule *rule) {
  if (busy() || rule->service!=MANUAL_SERVICE) return;
  view.selected = *rule;
  view.page = REMOVE_RULE;
  view.focus = CANCEL;
  view.issue = 0;
  view.error = false;
}
static bool go_back(void) {
  if (view.page==RULES) return false;
  if (!busy()) {
    view.focus = view.page==SERVICE_RULES ? SERVICE_BUTTON :
                 view.page==RULE_FORM && !view.editing ? ADD : ROW;
    view.page = RULES;
    view.issue = view.rejected = 0;
    view.error = false;
  }
  return true;
}
static void submit_rule(void) {
  if (busy()) return;
  if (view.page==REMOVE_RULE) {
    mutate((struct Request){.command=FIREWALL_REMOVE,.rule=rule_input(&view.selected)});
    return;
  }
  if (!*view.form.port || view.rejected) {
    view.focus = !*view.form.port || (view.rejected&(1u<<PORT)) ? PORT :
                 (view.rejected&(1u<<SOURCE)) ? SOURCE : INTERFACE;
    view.issue = view.focus==PORT ? port_issue() :
                 view.focus==SOURCE ? T_firewall_source_invalid : T_firewall_interface_invalid;
    return;
  }
  view.issue = 0;
  struct Request request = {.command=view.editing ? FIREWALL_REPLACE : FIREWALL_ALLOW,.rule=view.form};
  if (view.editing) request.original = rule_input(&view.selected);
  mutate(request);
}

static void draw_editor(int w,bool focused) {
  int message_y = view.page==RULE_FORM && view.shown.interfaces ? 232 : 186;
  if (view.page==RULE_FORM) {
    control_card(12,46,w-24,view.shown.interfaces ? 184 : 146);
    for (enum Focus item=TCP;item<=UDP;++item) {
      struct ControlRect box = protocol_box(item);
      if (focused && view.focus==item) control_focus_outline(box);
      bool selected = (item==UDP)==view.form.udp;
      control_face(box.x,box.y,box.w,box.h,selected);
      row_label(box.x,box.y,box.w,box.h,item==TCP ? "TCP" : "UDP",selected ? PAPER : INK,1,true);
    }
    for (enum Focus item=PORT;item<=(view.shown.interfaces ? INTERFACE : SOURCE);++item) {
      struct ControlRect box = form_field(w,item);
      bool active = focused && view.focus==item && !busy();
      unsigned caption = item==PORT ? (view.shown.port_ranges ? T_firewall_rule_ports : T_firewall_rule_port) :
                         item==INTERFACE ? T_firewall_rule_interface : T_firewall_rule_source;
      row_label(box.x,box.y-24,box.w,22,tr(caption),DIM,1,false);
      control_field(box.x,box.y,box.w,box.h,active);
      const char *text = item==PORT ? view.form.port : item==INTERFACE ? view.form.interface : view.form.source;
      const char *placeholder = item==PORT ? (view.shown.port_ranges ? "5000-5010" : "") :
        tr(item==INTERFACE ? T_firewall_rule_any_interface : T_firewall_rule_any_source);
      input_draw_line(box.x+8,box.y+10,box.x+box.w-8,text,placeholder,active);
    }
  } else {
    control_card(12,46,w-24,76);
    char rule[120];
    snprintf(rule,sizeof rule,"%s %s%s%s  ·  %s",view.selected.udp ? "UDP" : "TCP",view.selected.port,
             *view.selected.interface ? "  ·  " : "",view.selected.interface,
             *view.selected.source=='-' ? tr(T_firewall_any) : view.selected.source);
    row_label(24,53,w-48,26,tr(T_firewall_remove_prompt),INK,1,false);
    row_label(24,80,w-48,26,rule,DIM,1,false);
    for (enum Focus item=CANCEL;item<=REMOVE;++item) {
      struct ControlRect box = confirm_box(w,item);
      if (focused && view.focus==item) control_focus_outline(box);
      control_action(box.x,box.y,box.w,item==CANCEL ? IC_CLOSE : IC_DELETE,
                     tr(item==CANCEL ? T_cancel_action : T_firewall_remove),item==REMOVE && !busy());
    }
  }
  if (busy()) {
    linux_activity(14,message_y+13,ACCENT);
    row_label(42,message_y+7,w-54,30,tr(T_firewall_working),DIM,1,false);
  } else if (view.issue || view.error) {
    row_label(22,message_y,w-42,36,tr(view.issue ? view.issue : T_firewall_failed),DIM,1,false);
  }
}

static unsigned protection_status(const struct Snapshot *snapshot,bool error) {
  if (error) return T_firewall_failed;
  if (!snapshot->backend) return T_firewall_unavailable;
  switch (snapshot->active) {
  case '1': return snapshot->enabled ? T_firewall_enabled : T_firewall_still_protected;
  case '0': return snapshot->enabled ? T_firewall_rules_inactive : T_settings_switch_off;
  default: return T_firewall_unverified;
  }
}

void firewall_view_draw(int w,int h,bool focused) {
  struct ControlRect back = back_box(), refresh = refresh_box(w), sw = switch_box(w);
  if (focused && view.focus == BACK) control_focus_outline(back);
  control_icon_action(back,IC_BACK,T_back,false);
  if (view.page==SERVICE_RULES) {
    row_label(62,8,w-126,36,tr(T_firewall_service_policies),INK,1,false);
    if (focused && view.focus==REFRESH) control_focus_outline(refresh);
    control_draw_icon(refresh,IC_RELOAD,false,!busy());
    control_hint(refresh,T_hardware_refresh);
    row_label(14,55,w-28,28,tr(T_firewall_service_policy_note),DIM,1,false);
    for (unsigned i=0;i<MANUAL_SERVICE;++i) {
      if (!(view.shown.service_mask & (1u<<i))) continue;
      struct ControlRect box = service_box(w,i);
      bool enabled = (view.shown.service_enabled & (1u<<i))!=0;
      control_switch_row(box,tr(services[i].caption),enabled,
                         focused && (unsigned)view.focus==SERVICE_FIRST+i);
      control_hint(box,enabled ? T_firewall_pause_rule : T_firewall_resume_rule);
    }
    if (busy()) {
      linux_activity(14,310,ACCENT);
      row_label(42,306,w-54,26,tr(T_firewall_working),DIM,1,false);
    } else if (view.error) {
      row_label(14,306,w-28,26,tr(T_firewall_failed),DIM,1,false);
    }
    return;
  }
  if (view.page != RULES) {
    unsigned title = view.page==REMOVE_RULE ? T_firewall_remove : view.editing ? T_firewall_edit : T_firewall_add;
    row_label(62,8,w-120,36,tr(title),INK,1,false);
    if (view.page==RULE_FORM) {
      if (focused && view.focus==SAVE) control_focus_outline(refresh);
      control_draw_icon(refresh,IC_CHECK,false,!busy());
      control_hint(refresh,T_settings_port_save);
    }
    draw_editor(w,focused);
    return;
  }
  struct ControlRect add = add_box(w);
  if (focused && view.focus == REFRESH) control_focus_outline(refresh);
  if (focused && view.focus == ADD) control_focus_outline(add);
  control_icon_action(refresh,IC_RELOAD,T_hardware_refresh,false);
  control_draw_icon(add,IC_ADD,false,!busy() && view.shown.valid);
  control_hint(add,T_firewall_add);
  if (view.shown.service_mask) {
    struct ControlRect policy = services_box(w);
    if (focused && view.focus==SERVICE_BUTTON) control_focus_outline(policy);
    control_icon_action(policy,IC_SETTINGS,T_firewall_service_policies,false);
  }
  row_label(62,8,w-(view.shown.service_mask ? 216 : 168),36,tr(T_firewall_title),INK,1,false);
  control_switch_row(sw,tr(T_firewall_inbound),view.shown.enabled,focused && view.focus==SWITCH);
  if (busy()) {
    linux_activity(14,99,ACCENT);
    row_label(42,94,w-54,30,tr(T_firewall_working),DIM,1,false);
  } else {
    unsigned state = protection_status(&view.shown,view.error);
    char status[256];
    const char *label = tr(state);
    if (state==T_firewall_enabled && view.shown.counted) {
      snprintf(status,sizeof status,"%s  ·  %s %" PRIu64,
               tr(T_firewall_protected),tr(T_firewall_blocked_packets),view.shown.blocked);
      label = status;
    }
    row_label(14,96,w-28,26,label,DIM,1,false);
  }
  row_label(14,119,w-28,22,tr(T_firewall_rules),DIM,1,false);
  struct ListView list = rules(w,h);
  size_t count = view.shown.count;
  size_t last = scroll_last(count,(size_t)list.rows);
  if (view.first>last) view.first=last;
  if (!count && view.shown.valid)
    row_label(list.area.x,LIST_Y,w-28,30,tr(T_firewall_empty),DIM,1,false);
  size_t selected = focused && view.focus==ROW ? selected_index() : count;
  for (int i=0;i<list.rows && view.first+(size_t)i<count;++i) {
    const struct Rule *r = &view.shown.rows[view.first+i];
    struct ControlRect row = list_view_row(list,i);
    char title[104], address[128];
    snprintf(title,sizeof title,"%s · %s %s%s%s",services[r->service].caption ? tr(services[r->service].caption) : "AirDrop",r->udp ? "UDP" : "TCP",r->port,
             *r->interface ? " · " : "",r->interface);
    snprintf(address,sizeof address,"%s  →  %s",*r->source=='-' ? tr(T_firewall_any) : r->source,
             *r->destination=='-' ? tr(T_firewall_any) : r->destination);
    bool manual = r->service==MANUAL_SERVICE;
    int text = row.w-16-(manual ? 3*CONTROL_QUICK_WIDTH+2*CONTROL_QUICK_GAP+4 : 0);
    list_view_row_draw(row,selected==view.first+(size_t)i,i%2==0);
    row_label(row.x+8,row.y+1,text,22,title,r->paused ? DIM : INK,1,false);
    row_label(row.x+8,row.y+20,text,20,address,DIM,1,false);
    if (manual) {
      struct ControlRect sw = rule_switch_box(row);
      struct ControlRect track = sw;
      track.w -= (sw.w-CONTROL_SWITCH_WIDTH)/2;
      control_switch(track,!r->paused,false);
      control_hint(sw,r->paused ? T_firewall_resume_rule : T_firewall_pause_rule);
      struct ControlRect edit = edit_box(row);
      control_draw_icon(edit,IC_NEW,false,!busy());
      control_hint(edit,T_firewall_edit);
      struct ControlRect remove = remove_box(row);
      control_draw_icon(remove,IC_DELETE,false,!busy());
      control_hint(remove,T_firewall_remove);
    }
  }
  scroll_bar_draw(rule_bar(w,h),&view.scroll);
}

bool firewall_view_tap(int x,int y,int w,int h) {
  if (control_contains(back_box(),x,y)) return go_back();
  if (view.page!=RULES) {
    if (busy()) return true;
    if (view.page==SERVICE_RULES) {
      if (control_contains(refresh_box(w),x,y)) { view.focus=REFRESH; query(FIREWALL_STATUS,true); }
      for (unsigned i=0;i<MANUAL_SERVICE;++i) {
        if (!control_contains(service_box(w,i),x,y)) continue;
        view.focus = SERVICE_FIRST+i;
        toggle_service(i);
        break;
      }
    } else if (view.page==RULE_FORM) {
      if (firewall_view_focus_input(x,y,w)) return true;
      if (control_contains(refresh_box(w),x,y)) { view.focus=SAVE; submit_rule(); }
      else if (control_contains(protocol_box(TCP),x,y)) { view.focus=TCP; view.form.udp=false; }
      else if (control_contains(protocol_box(UDP),x,y)) { view.focus=UDP; view.form.udp=true; }
    } else if (control_contains(confirm_box(w,CANCEL),x,y)) go_back();
    else if (control_contains(confirm_box(w,REMOVE),x,y)) { view.focus=REMOVE; submit_rule(); }
    return true;
  }
  if (control_contains(add_box(w),x,y)) open_rule_form(NULL);
  else if (view.shown.service_mask && control_contains(services_box(w),x,y)) open_services();
  else if (control_contains(refresh_box(w),x,y)) { view.focus=REFRESH; query(FIREWALL_STATUS,true); }
  else if (control_contains(switch_box(w),x,y)) { view.focus=SWITCH; toggle(); }
  else if (scroll_bar_press(rule_bar(w,h),&view.scroll,x,y,hal.millis(),&view.first)) desktop_invalidate();
  else {
    struct ListView list = rules(w,h);
    int row = list_view_hit(list,x,y);
    if (row>=0 && view.first+(size_t)row<view.shown.count) {
      const struct Rule *rule = &view.shown.rows[view.first+row];
      view.selected = *rule;
      view.focus = ROW;
      struct ControlRect box = list_view_row(list,row);
      if (control_contains(remove_box(box),x,y)) open_remove(rule);
      else if (control_contains(edit_box(box),x,y)) open_rule_form(rule);
      else if (control_contains(rule_switch_box(box),x,y)) toggle_rule(rule);
    }
  }
  return true;
}

void firewall_view_scroll(int steps,int h) {
  if (view.page!=RULES) return;
  size_t last = scroll_last(view.shown.count,(size_t)rules(0,h).rows);
  if (!last) return;
  view.first = scroll_step(view.first,last,steps);
  scroll_bar_show(&view.scroll,hal.millis());
  desktop_invalidate();
}

void firewall_view_hover(int x,int y,int w,int h) {
  if (view.page==RULES && scroll_bar_hover(rule_bar(w,h),&view.scroll,x,y,hal.millis())) desktop_invalidate();
}

bool firewall_view_motion(int y,bool down,int w,int h) {
  if (!view.scroll.dragging) return false;
  if (scroll_bar_motion(rule_bar(w,h),&view.scroll,y,down,hal.millis(),&view.first)) desktop_invalidate();
  return true;
}

static void focus_step(bool reverse) {
  static const enum Focus overview[] = {BACK,SWITCH,SERVICE_BUTTON,ADD,REFRESH,ROW};
  static const enum Focus form[] = {BACK,TCP,UDP,PORT,SOURCE,INTERFACE,SAVE};
  static const enum Focus remove[] = {BACK,CANCEL,REMOVE};
  if (view.page==SERVICE_RULES) {
    unsigned i = view.focus==BACK ? 0 : view.focus==REFRESH ? 1 : 2+view.focus-SERVICE_FIRST;
    i = (i+(reverse ? MANUAL_SERVICE+1 : 1))%(MANUAL_SERVICE+2);
    view.focus = i==0 ? BACK : i==1 ? REFRESH : SERVICE_FIRST+i-2;
    return;
  }
  const enum Focus *targets = view.page==RULE_FORM ? form : view.page==REMOVE_RULE ? remove : overview;
  size_t count = view.page==RULE_FORM ? sizeof form/sizeof *form :
                 view.page==REMOVE_RULE ? sizeof remove/sizeof *remove : sizeof overview/sizeof *overview;
  if (view.page==RULES && !view.shown.count) --count;
  size_t i = 0;
  while (i+1<count && targets[i]!=view.focus) ++i;
  do {
    i = (i+(reverse ? count-1 : 1))%count;
    view.focus = targets[i];
  } while ((view.focus==SERVICE_BUTTON && !view.shown.service_mask) ||
           (view.focus==INTERFACE && !view.shown.interfaces));
  if (view.focus==ROW && selected_index()==view.shown.count && view.first<view.shown.count)
    view.selected = view.shown.rows[view.first];
  input_caret_reset();
}

static void select_row(int step,int h) {
  size_t count = view.shown.count, visible = (size_t)rules(0,h).rows;
  if (!count || !visible) return;
  size_t index = selected_index();
  index = index==count ? (view.first<count ? view.first : count-1) : scroll_step(index,count-1,step);
  if (index<view.first) view.first = index;
  else if (index-view.first>=visible) view.first = index-visible+1;
  view.selected = view.shown.rows[index];
  scroll_bar_show(&view.scroll,hal.millis());
}

bool firewall_view_key(unsigned key,bool shift,int h) {
  if (key==KEY_ESCAPE) {
    bool handled = go_back();
    desktop_invalidate();
    return handled;
  }
  if (view.page!=RULES && busy()) return true;
  if (key==KEY_TAB) {
    focus_step(shift);
  } else if (key==KEY_ENTER || key==KEY_KP_ENTER || (key==KEY_SPACE && !field_value())) {
    switch (view.focus) {
    case BACK: if (!go_back()) return false; break;
    case SWITCH: toggle(); break;
    case ADD: open_rule_form(NULL); break;
    case REFRESH: query(FIREWALL_STATUS,true); break;
    case ROW: {
      size_t index = selected_index();
      if (index<view.shown.count) {
        if (key==KEY_SPACE) toggle_rule(&view.shown.rows[index]);
        else open_rule_form(&view.shown.rows[index]);
      }
      break;
    }
    case TCP: case UDP: view.form.udp = view.focus==UDP; break;
    case PORT: view.focus = SOURCE; input_caret_reset(); break;
    case SOURCE: case INTERFACE: case SAVE: case REMOVE: submit_rule(); break;
    case CANCEL: go_back(); break;
    case SERVICE_BUTTON: open_services(); break;
    default:
      if (view.page==SERVICE_RULES && view.focus>=SERVICE_FIRST && view.focus<=SERVICE_LAST)
        toggle_service((unsigned)view.focus-SERVICE_FIRST);
      break;
    }
  } else if (view.page==RULE_FORM && field_value()) {
    firewall_view_character(text_key(key,shift));
  } else if (view.page==RULES && view.focus==ROW && key==KEY_DELETE) {
    size_t index = selected_index();
    if (index<view.shown.count) open_remove(&view.shown.rows[index]);
  } else if (view.page==RULES && key==KEY_F5) {
    query(FIREWALL_STATUS,true);
  } else if (key==KEY_UP || key==KEY_DOWN || key==KEY_PAGEUP || key==KEY_PAGEDOWN) {
    int step = key==KEY_PAGEUP || key==KEY_PAGEDOWN ? rules(0,h).rows : 1;
    if (key==KEY_UP || key==KEY_PAGEUP) step = -step;
    if (view.page==RULES && view.focus==ROW) select_row(step,h);
    else firewall_view_scroll(step,h);
  }
  desktop_invalidate();
  return true;
}
