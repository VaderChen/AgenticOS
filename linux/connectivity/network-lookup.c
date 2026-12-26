#define _POSIX_C_SOURCE 200809L
#include "network-lookup.h"
#include "../input/clipboard.h"
#include "../ui/collection.h"
#include "../ui/input-text.h"
#include "../monitor/monitor-view.h"
#include "strings.h"
#include "../ui/surface.h"
#include "../shell/windows.h"
#include "../../kernel/ui.h"
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

enum { MAX_ROWS = 64, ADDRESS_BYTES = 80, CONFIG_BYTES = 256, PING_PROBES = 4, TRACE_HOPS = 24, TCP_ATTEMPTS = 8, RESULT_Y = 200, ROW_H = 34 };
enum Mode { DNS_MODE, PING_MODE, TRACE_MODE, ROUTE_MODE, TCP_MODE, TLS_MODE, MODES, CONFIG_MODE = MODES,
            TABLE_MODE, MODE_COUNT };
enum Focus { HOST, LOOKUP, COPY, BACK, DNS_TAB, PING_TAB, TRACE_TAB, ROUTE_TAB, TCP_TAB, TLS_TAB,
             CONFIG_ACTION, TABLE_ACTION, TABLE_IPV4, TABLE_IPV6, FOCUS_COUNT };
static const struct { const char *command; unsigned tab, run, wait, failure, copy, copied; } modes[MODE_COUNT] = {
  [DNS_MODE] = {"resolve-host",T_net_lookup,T_net_lookup_run,T_net_lookup_wait,T_net_lookup_failed,
                T_net_lookup_copy,T_net_lookup_copied},
  [PING_MODE] = {"ping",T_net_ping,T_net_ping_run,T_net_lookup_wait,T_net_ping_failed,
                 T_clipboard_copy,T_net_ping_copied},
  [TRACE_MODE] = {"trace-route",T_net_trace,T_net_trace_run,T_net_trace_wait,T_net_trace_failed,
                  T_net_trace_copy,T_net_trace_copied},
  [ROUTE_MODE] = {"route-get",T_net_route,T_net_lookup_run,T_net_route_wait,T_net_route_failed,
                  T_clipboard_copy,T_net_route_copied},
  [TCP_MODE] = {"tcp-connect",T_net_tcp,T_net_tcp_run,T_net_tcp_wait,T_net_tcp_failed,
                T_clipboard_copy,T_net_tcp_copied},
  [TLS_MODE] = {"tls-check",T_net_tls,T_net_tls_run,T_net_tls_wait,T_net_tls_failed,
                T_clipboard_copy,T_net_tls_copied},
  [CONFIG_MODE] = {"dns-config",T_net_config,T_hardware_refresh,T_net_config_wait,T_net_config_failed,
                   T_clipboard_copy,T_net_config_copied},
  [TABLE_MODE] = {"routes",T_net_route_table,T_hardware_refresh,T_net_route_list_wait,T_net_route_list_failed,
                  T_clipboard_copy,T_net_route_list_copied},
};
struct KeyLabel { const char *key; unsigned label; };
static const struct KeyLabel config_fields[] = {
  {"server",T_net_config_server},{"local",T_net_config_local},{"search",T_net_config_search},
  {"option",T_net_config_option},{"invalid",T_net_config_invalid},
};
static const struct { const char *key; unsigned label, empty; } route_fields[] = {
  {"interface",T_net_interface,0},
  {"source",T_net_route_source,0},
  {"gateway",T_net_gateway,T_net_route_direct},
  {"table",T_net_route_table,0},
  {"metric",T_net_route_metric,0},
};
static const struct KeyLabel tcp_states[] = {
  {"connected",T_net_tcp_connected},{"refused",T_net_tcp_refused},
  {"timed_out",T_net_tcp_timed_out},{"unreachable",T_net_tcp_unreachable},
  {"denied",T_net_tcp_denied},{"failed",T_net_tcp_connect_failed},
};
static const struct KeyLabel tls_fields[] = {
  {"state",T_net_tls_result},{"address",T_net_tls_address},{"transport",T_net_tls_transport},
  {"protocol",T_net_tls_protocol},{"cipher",T_net_tls_cipher},{"alpn",T_net_tls_alpn},
  {"not_before",T_net_tls_not_before},{"not_after",T_net_tls_not_after},{"sha256",T_net_tls_sha256},
};
static const struct KeyLabel tls_states[] = {
  {"trusted",T_net_tls_trusted},{"tcp_failed",T_net_tls_tcp_failed},{"trust_store_empty",T_net_tls_trust_store},
  {"timed_out",T_net_tls_timed_out},{"unknown_issuer",T_net_tls_unknown_issuer},
  {"name_mismatch",T_net_tls_name_mismatch},{"expired",T_net_tls_expired},{"not_yet_valid",T_net_tls_not_yet_valid},
  {"invalid_certificate",T_net_tls_invalid_cert},{"handshake_failed",T_net_tls_handshake_failed},
};
enum { ROUTE_FIELDS = sizeof route_fields / sizeof *route_fields };

static int route_label_width(void) {
  int width = 0;
  for (size_t i = 0; i < ROUTE_FIELDS; ++i) {
    int caption = text_width(tr(route_fields[i].label));
    if (caption > width) width = caption;
  }
  return width+20;
}

static struct {
  char host[DESKTOP_EDIT_BYTES], endpoint[DESKTOP_EDIT_BYTES], submitted[DESKTOP_EDIT_BYTES];
  char rows[MAX_ROWS][CONFIG_BYTES], copied[CLIPBOARD_CAPACITY];
  unsigned captions[MAX_ROWS], value_labels[MAX_ROWS];
  char latency[TRACE_HOPS][32];
  char tcp_source[TCP_ATTEMPTS][ADDRESS_BYTES];
  char target[ADDRESS_BYTES];
  char line[CONFIG_BYTES+48];
  size_t used, count, replies, top, copied_bytes, last_hop_offset;
  bool pending, page_loading, limited, copied_notice, copy_limited, reached, routes_ipv6;
  unsigned error;
  enum Focus focus;
  enum Mode mode, previous_mode;
  struct ScrollBarInput scroll;
  pid_t child;
  int fd;
} lookup = {.fd = -1};

static struct ControlRect back_button(void) { return (struct ControlRect){12,7,40,36}; }
static struct ControlRect mode_button(int w,enum Mode mode) {
  int space = w-28-(MODES-1)*4;
  int total = 0, start = 0, width = 0;
  for (enum Mode item = DNS_MODE; item < MODES; ++item) {
    int wanted = text_width(tr(modes[item].tab))+12;
    if (item == mode) { start = total; width = wanted; }
    total += wanted;
  }
  int right = start+width, spare = space-total;
  if (spare >= 0) {
    start += (int)mode*spare/MODES;
    right += ((int)mode+1)*spare/MODES;
  } else {
    start = start*space/total;
    right = right*space/total;
  }
  return (struct ControlRect){14+start+(int)mode*4,51,right-start,35};
}
static struct ControlRect host_field(int w) { return (struct ControlRect){14,123,w-79,36}; }
static bool auxiliary_page(void) { return lookup.mode >= CONFIG_MODE; }
static struct ControlRect config_button(int w) { return control_quick_button(w-54,7); }
static struct ControlRect table_button(int w) { return control_quick_button(w-102,7); }
static struct ControlRect family_button(bool ipv6) { return (struct ControlRect){14+(ipv6 ? 96 : 0),52,88,36}; }
static struct ControlRect lookup_button(int w) {
  return auxiliary_page() ? table_button(w) : control_quick_button(w-54,123);
}
static struct ControlRect copy_button(int w) {
  return auxiliary_page() ? config_button(w) : control_quick_button(w-54,161);
}
struct ControlRect network_lookup_link(struct ControlRect card) {
  return (struct ControlRect){card.x+card.w-48,card.y+card.h-44,40,36};
}
static struct ListView results(int w, int h) {
  int top = lookup.mode == CONFIG_MODE ? 90 : lookup.mode == TABLE_MODE ? 130 : RESULT_Y;
  int height = lookup.mode == CONFIG_MODE || lookup.mode == TLS_MODE ? 42 :
               lookup.mode == TCP_MODE || lookup.mode == TABLE_MODE ? 56 : ROW_H;
  return list_view((struct ControlRect){14,top,w-48,h-top-12},height);
}
static struct ScrollBar result_bar(int w, int h) {
  struct ListView view = results(w,h);
  return scroll_bar((struct ControlRect){w-29,view.area.y,20,view.area.h},lookup.count,(size_t)view.rows,lookup.top);
}
static char *input_text(void) { return lookup.mode == TCP_MODE || lookup.mode == TLS_MODE ? lookup.endpoint : lookup.host; }
char *network_lookup_editor(void) { return !auxiliary_page() && lookup.focus == HOST ? input_text() : NULL; }
unsigned network_lookup_input_label(void) {
  if (lookup.mode == TCP_MODE) return T_net_tcp_endpoint;
  if (lookup.mode == TLS_MODE) return T_net_tls_endpoint;
  return lookup.mode == ROUTE_MODE ? T_net_route_destination : T_net_lookup_host;
}
static void clear_results(void) {
  lookup.count = lookup.replies = lookup.top = lookup.copied_bytes = 0;
  lookup.last_hop_offset = 0;
  lookup.target[0] = lookup.copied[0] = 0;
  lookup.limited = lookup.copied_notice = lookup.copy_limited = lookup.reached = false;
  lookup.scroll = (struct ScrollBarInput){0};
}
static void finish(unsigned error, bool terminate) {
  if (lookup.fd >= 0) close(lookup.fd);
  lookup.fd = -1;
  if (terminate && lookup.child > 0) kill(lookup.child,SIGKILL);
  lookup.pending = false;
  lookup.page_loading = false;
  lookup.error = error;
  lookup.used = 0;
  if (error && (lookup.mode == DNS_MODE || lookup.mode == ROUTE_MODE || auxiliary_page()))
    clear_results();
}
void network_lookup_close(void) {
  finish(0,true);
  clear_results();
  lookup.host[0] = lookup.endpoint[0] = lookup.submitted[0] = 0;
  lookup.mode = lookup.previous_mode = DNS_MODE;
  lookup.routes_ipv6 = false;
  lookup.focus = HOST;
}
void network_lookup_open(void) { network_lookup_close(); }

static void submit(void) {
  if (lookup.pending || (!auxiliary_page() && !*input_text())) return;
  if (lookup.child > 0) {
    lookup.page_loading = auxiliary_page();
    return;
  }
  lookup.page_loading = false;
  clear_results();
  strcpy(lookup.submitted,input_text());
  lookup.error = 0;
  char *args[] = {"agenticos-monitor",(char *)modes[lookup.mode].command,lookup.submitted,"--ui-events",NULL};
  if (lookup.mode == CONFIG_MODE) { args[2] = args[3]; args[3] = NULL; }
  else if (lookup.mode == TABLE_MODE) args[2] = lookup.routes_ipv6 ? "ipv6" : "ipv4";
  lookup.child = desktop_start_helper(MONITOR_CLI_PATH,args,&lookup.fd,false);
  if (lookup.child <= 0 || fcntl(lookup.fd,F_SETFL,O_NONBLOCK) < 0) {
    finish(modes[lookup.mode].failure,true);
    return;
  }
  shutdown(lookup.fd,SHUT_WR);
  lookup.pending = true;
}
static bool copy_available(void) { return lookup.count && !lookup.pending; }
static const char *field_value(size_t index) {
  return lookup.value_labels[index] ? tr(lookup.value_labels[index]) : lookup.rows[index];
}
static void prepare_field_copy(void) {
  lookup.copied_bytes = 0;
  lookup.copied[0] = 0;
  lookup.copy_limited = false;
  for (size_t i = 0; i < lookup.count; ++i) {
    const char *caption = tr(lookup.captions[i]);
    const char *value = field_value(i);
    size_t remaining = sizeof lookup.copied-lookup.copied_bytes;
    if (strlen(caption)+strlen(value)+2 >= remaining) {
      lookup.copy_limited = true;
      break;
    }
    int n = snprintf(lookup.copied+lookup.copied_bytes,sizeof lookup.copied-lookup.copied_bytes,
                     "%s\t%s\n",caption,value);
    lookup.copied_bytes += (size_t)n;
  }
}
const char *network_lookup_copy_text(void) {
  char *editor = network_lookup_editor();
  if (editor) return editor;
  if (!copy_available()) return NULL;
  if (lookup.mode == CONFIG_MODE || lookup.mode == TLS_MODE) prepare_field_copy();
  return lookup.copied;
}
static void copy_results(void) {
  if (!copy_available()) return;
  if (lookup.mode == CONFIG_MODE || lookup.mode == TLS_MODE) prepare_field_copy();
  clipboard_copy(lookup.copied);
  lookup.copied_notice = true;
}
static void switch_mode(enum Mode mode) {
  desktop_commit_input();
  if (mode != lookup.mode) {
    finish(0,true);
    clear_results();
    if (mode >= CONFIG_MODE && !auxiliary_page()) lookup.previous_mode = lookup.mode;
    lookup.mode = mode;
  }
  lookup.focus = auxiliary_page() ? LOOKUP : HOST;
  if (auxiliary_page()) submit();
  input_caret_reset();
}
void network_lookup_gateway(const char *gateway) {
  network_lookup_open();
  switch_mode(PING_MODE);
  snprintf(lookup.host,sizeof lookup.host,"%s",gateway);
  if (*gateway) submit();
}
bool network_gateway_result(const char *gateway,char *text,unsigned size) {
  if (lookup.mode!=PING_MODE || !*gateway || strcmp(lookup.submitted,gateway)) return false;
  if (lookup.pending) snprintf(text,size,"%s",tr(T_wifi_testing));
  else if (lookup.error) snprintf(text,size,"%s",tr(lookup.error));
  else {
    snprintf(text,size,tr(T_net_ping_received),(unsigned)lookup.replies,(unsigned)lookup.count);
    for (size_t i=lookup.count;i>0;--i) if (*lookup.rows[i-1]) {
      size_t n=strlen(text);
      snprintf(text+n,size-n,"  ·  %s",lookup.rows[i-1]); break;
    }
  }
  return true;
}
static void switch_route_family(bool ipv6) {
  if (ipv6 == lookup.routes_ipv6) return;
  finish(0,true);
  clear_results();
  lookup.routes_ipv6 = ipv6;
  submit();
}

static void accept_action(void) {
  if (lookup.focus == COPY) copy_results();
  else if (lookup.focus == CONFIG_ACTION) switch_mode(CONFIG_MODE);
  else if (lookup.focus == TABLE_ACTION) switch_mode(TABLE_MODE);
  else if (lookup.focus == TABLE_IPV4 || lookup.focus == TABLE_IPV6) switch_route_family(lookup.focus == TABLE_IPV6);
  else if (lookup.focus == BACK && auxiliary_page()) switch_mode(lookup.previous_mode);
  else if (lookup.focus >= DNS_TAB && lookup.focus <= TLS_TAB) switch_mode((enum Mode)(lookup.focus-DNS_TAB));
  else if (lookup.focus == LOOKUP && (lookup.pending || lookup.page_loading)) finish(T_net_lookup_cancelled,true);
  else submit();
}
bool network_lookup_accept(void) {
  if (lookup.focus == HOST && desktop_commit_input()) return false;
  accept_action();
  desktop_invalidate();
  return true;
}
static void append_copy(const char *value) {
  size_t length = strlen(value);
  if (length+1 >= sizeof lookup.copied-lookup.copied_bytes) return;
  memcpy(lookup.copied+lookup.copied_bytes,value,length);
  lookup.copied_bytes += length;
  lookup.copied[lookup.copied_bytes++] = '\n';
  lookup.copied[lookup.copied_bytes] = 0;
}
static bool ping_reply(const char *reply) {
  if (!*lookup.target || lookup.count >= PING_PROBES) return false;
  bool lost = !strcmp(reply,"-");
  const char *number = reply+(*reply=='<');
  if (!lost && (!*number || strspn(number,"0123456789.") != strlen(number) ||
                strlen(reply)+4 >= ADDRESS_BYTES)) return false;
  ++lookup.count;
  if (!lost) ++lookup.replies;
  char *row = lookup.rows[lookup.count-1];
  if (lost) row[0] = 0;
  else snprintf(row,ADDRESS_BYTES,"%s ms",reply);
  char copied[ADDRESS_BYTES+16];
  snprintf(copied,sizeof copied,"%zu\t%s",lookup.count,lost ? tr(T_net_ping_no_reply) : row);
  append_copy(copied);
  return true;
}
static bool route_hop(char *reply) {
  if (!*lookup.target) return false;
  char *cursor = NULL, *number = strtok_r(reply,"\t",&cursor);
  char *address = strtok_r(NULL,"\t",&cursor), *time = strtok_r(NULL,"\t",&cursor);
  char *note = strtok_r(NULL,"\t",&cursor);
  if (!number || !address || !time || !note || strtok_r(NULL,"\t",&cursor) ||
      strlen(number) > 2 || strspn(number,"0123456789") != strlen(number) ||
      strlen(address) >= ADDRESS_BYTES) return false;
  size_t index = strtoul(number,NULL,10);
  if (!index || index > TRACE_HOPS || index < lookup.count || index > lookup.count+1) return false;
  bool lost = !strcmp(address,"-");
  bool annotated = strcmp(note,"-") != 0;
  if (lost ? strcmp(time,"-") || annotated :
      strlen(time) >= 12 || strspn(time,"0123456789.") != strlen(time)) return false;
  if (annotated && (note[0] != '!' || strlen(note) > 13)) return false;
  char *row = lookup.rows[index-1], *latency = lookup.latency[index-1];
  if (index == lookup.count) {
    if (*row) lookup.replies--;
    lookup.copied_bytes = lookup.last_hop_offset;
  } else {
    lookup.count = index;
    lookup.last_hop_offset = lookup.copied_bytes;
  }
  if (!lost) {
    strcpy(row,address);
    snprintf(latency,sizeof lookup.latency[0],"%s ms%s%s",time,annotated ? " " : "",annotated ? note : "");
    lookup.replies++;
  } else row[0] = latency[0] = 0;
  char copied[ADDRESS_BYTES+48];
  snprintf(copied,sizeof copied,"%zu\t%s\t%s",index,
           lost ? tr(T_net_ping_no_reply) : row,latency);
  append_copy(copied);
  return true;
}
static const char *route_value(size_t row) {
  if (lookup.rows[row][0]) return lookup.rows[row];
  unsigned label = route_fields[row].empty;
  return label ? tr(label) : "—";
}
static bool route_field(const char *entry) {
  if (!*lookup.target || lookup.count >= ROUTE_FIELDS) return false;
  size_t row = lookup.count;
  const char *value = strchr(entry,'\t');
  if (!value || (size_t)(value-entry) != strlen(route_fields[row].key) ||
      strncmp(entry,route_fields[row].key,(size_t)(value-entry))) return false;
  ++value;
  size_t length = strlen(value);
  if ((!row && !length) || length >= ADDRESS_BYTES || strchr(value,'\t')) return false;
  memcpy(lookup.rows[row],value,length+1);
  ++lookup.count;
  char copied[ADDRESS_BYTES+80];
  snprintf(copied,sizeof copied,"%s\t%s",tr(route_fields[row].label),route_value(row));
  append_copy(copied);
  return true;
}
static bool tcp_event(char *address) {
  if (lookup.count >= TCP_ATTEMPTS) return false;
  char *state = strchr(address,'\t');
  char *time = state ? strchr(state+1,'\t') : NULL;
  char *source = time ? strchr(time+1,'\t') : NULL;
  if (!source) return false;
  *state++ = *time++ = *source++ = 0;
  if (!*address || strlen(address) >= ADDRESS_BYTES || !*time || strlen(time) >= 12 ||
      strspn(time,"0123456789.") != strlen(time) || !*source ||
      strlen(source) >= ADDRESS_BYTES || strchr(source,'\t')) return false;
  for (size_t i = 0; i < sizeof tcp_states/sizeof *tcp_states; ++i) {
    if (strcmp(state,tcp_states[i].key)) continue;
    size_t row = lookup.count++;
    strcpy(lookup.rows[row],address);
    lookup.captions[row] = tcp_states[i].label;
    snprintf(lookup.latency[row],sizeof lookup.latency[row],"%s ms",time);
    strcpy(lookup.tcp_source[row],strcmp(source,"-") ? source : "");
    lookup.reached |= tcp_states[i].label == T_net_tcp_connected;
    char copied[CONFIG_BYTES];
    bool has_source = *lookup.tcp_source[row] != 0;
    snprintf(copied,sizeof copied,"%s\t%s\t%s%s%s%s%s",address,tr(lookup.captions[row]),
             lookup.latency[row],has_source ? "\t" : "",has_source ? tr(T_net_route_source) : "",
             has_source ? "\t" : "",lookup.tcp_source[row]);
    append_copy(copied);
    return true;
  }
  return false;
}
static unsigned key_label(const struct KeyLabel *fields,size_t count,const char *key,size_t length) {
  for (size_t i = 0; i < count; ++i)
    if (strlen(fields[i].key) == length && !memcmp(fields[i].key,key,length)) return fields[i].label;
  return 0;
}
static bool labeled_event(const char *key,bool tls) {
  const char *end = strchr(key,'\t');
  if (!end || lookup.count >= MAX_ROWS) return false;
  const char *value = end+1;
  size_t length = strlen(value);
  if (!length || length >= CONFIG_BYTES || strchr(value,'\t')) return false;
  unsigned caption = tls ?
    key_label(tls_fields,sizeof tls_fields/sizeof *tls_fields,key,(size_t)(end-key)) :
    key_label(config_fields,sizeof config_fields/sizeof *config_fields,key,(size_t)(end-key));
  if (!caption || (tls && (lookup.count == 0) != (caption == T_net_tls_result))) return false;
  unsigned label = 0;
  if (caption == T_net_tls_result)
    label = key_label(tls_states,sizeof tls_states/sizeof *tls_states,value,length);
  else if (caption == T_net_tls_transport)
    label = key_label(tcp_states,sizeof tcp_states/sizeof *tcp_states,value,length);
  if ((caption == T_net_tls_result || caption == T_net_tls_transport) && !label) return false;
  size_t row = lookup.count++;
  lookup.captions[row] = caption;
  lookup.value_labels[row] = label;
  strcpy(lookup.rows[row],value);
  return true;
}
static void read_event(void) {
  const char *line = lookup.line;
  if (!strcmp(line,"END\t0") || !strcmp(line,"END\t1")) {
    bool flag = line[4] == '1';
    switch (lookup.mode) {
    case DNS_MODE:
      lookup.limited = flag;
      finish(lookup.count ? 0 : T_net_lookup_empty,false);
      break;
    case PING_MODE:
      finish(lookup.count == PING_PROBES && !flag ? 0 : T_net_ping_failed,false);
      break;
    case TRACE_MODE:
      lookup.reached = flag;
      finish(lookup.count ? 0 : T_net_trace_failed,false);
      break;
    case ROUTE_MODE:
      finish(lookup.count == ROUTE_FIELDS && !flag ? 0 : T_net_route_failed,false);
      break;
    case TCP_MODE:
      lookup.limited = flag;
      finish(lookup.count || flag ? 0 : T_net_tcp_failed,false);
      break;
    case TLS_MODE:
      lookup.limited = flag;
      finish(lookup.count ? 0 : T_net_tls_failed,false);
      break;
    case CONFIG_MODE:
      lookup.limited = flag;
      finish(lookup.count || flag ? 0 : T_net_config_empty,false);
      break;
    case TABLE_MODE:
      lookup.limited = flag;
      finish(lookup.count || flag ? 0 : T_net_route_list_empty,false);
      break;
    default: break;
    }
  } else if (!strncmp(line,"ERR\t",4)) {
    unsigned error = lookup.mode == CONFIG_MODE && !strcmp(line+4,"missing") ? T_net_config_missing :
                     !strcmp(line+4,"invalid") ?
                       (lookup.mode == ROUTE_MODE ? T_net_route_invalid :
                        lookup.mode == TCP_MODE ? T_net_tcp_endpoint :
                        lookup.mode == TLS_MODE ? T_net_tls_endpoint : T_net_lookup_invalid) :
                     lookup.mode == ROUTE_MODE && !strcmp(line+4,"no_route") ? T_net_route_unreachable :
                     !strcmp(line+4,"empty") ? T_net_lookup_empty :
                     modes[lookup.mode].failure;
    finish(error,false);
  } else if (lookup.mode == CONFIG_MODE && !strncmp(line,"CONFIG\t",7)) {
    if (!labeled_event(line+7,false)) finish(T_net_config_failed,true);
  } else if (lookup.mode == TABLE_MODE && !strncmp(line,"ENTRY\t",6) && line[6] &&
             strlen(line+6) < CONFIG_BYTES && !strchr(line+6,'\t') && lookup.count < MAX_ROWS) {
    strcpy(lookup.rows[lookup.count++],line+6);
    append_copy(line+6);
  } else if (lookup.mode == TLS_MODE && !strncmp(line,"TLS\t",4)) {
    if (!labeled_event(line+4,true)) finish(T_net_tls_failed,true);
  } else if ((lookup.mode == TRACE_MODE || lookup.mode == PING_MODE || lookup.mode == ROUTE_MODE) &&
             !strncmp(line,"TARGET\t",7) && line[7] && !*lookup.target && strlen(line+7) < ADDRESS_BYTES) {
    strcpy(lookup.target,line+7);
    append_copy(lookup.target);
  } else if (lookup.mode == PING_MODE && !strncmp(line,"PING\t",5) && ping_reply(line+5)) {
    return;
  } else if (lookup.mode == TRACE_MODE && !strncmp(line,"HOP\t",4) && route_hop(lookup.line+4)) {
    return;
  } else if (lookup.mode == ROUTE_MODE && !strncmp(line,"ROUTE\t",6) && route_field(line+6)) {
    return;
  } else if (lookup.mode == TCP_MODE && !strncmp(line,"TCP\t",4) && tcp_event(lookup.line+4)) {
    return;
  } else if (lookup.mode == DNS_MODE && !strncmp(line,"ADDR\t",5) && line[5] && lookup.count < MAX_ROWS) {
    size_t length = strlen(line+5);
    if (length >= ADDRESS_BYTES) { finish(T_net_lookup_failed,true); return; }
    memcpy(lookup.rows[lookup.count++],line+5,length+1);
    append_copy(line+5);
  } else finish(modes[lookup.mode].failure,true);
}
void network_lookup_poll(bool visible, uint64_t now) {
  if (lookup.child > 0) {
    pid_t done = waitpid(lookup.child,NULL,WNOHANG);
    if (done > 0 || (done < 0 && errno == ECHILD)) lookup.child = 0;
  }
  if (!visible) return;
  bool changed = scroll_bar_tick(&lookup.scroll,now);
  if (lookup.page_loading && lookup.child == 0) {
    submit();
    changed = true;
  }
  unsigned failure = modes[lookup.mode].failure;
  char buffer[512];
  for (int chunk = 0; lookup.pending && chunk < 8; ++chunk) {
    ssize_t count = read(lookup.fd,buffer,sizeof buffer);
    if (count < 0 && (errno == EAGAIN || errno == EINTR)) break;
    changed = true;
    if (count <= 0) { finish(failure,count < 0); break; }
    for (ssize_t i = 0; i < count && lookup.pending; ++i) {
      if (buffer[i] == '\n') {
        lookup.line[lookup.used] = 0;
        read_event();
        lookup.used = 0;
      } else if ((unsigned char)buffer[i] < 32 && buffer[i] != '\t') {
        finish(failure,true);
      } else if (lookup.used+1 < sizeof lookup.line) {
        lookup.line[lookup.used++] = buffer[i];
      } else finish(failure,true);
    }
  }
  if (changed) desktop_invalidate();
}
static void action(struct ControlRect at, enum Focus focus, enum Icon icon, unsigned title, bool active) {
  if (lookup.focus == focus && active && window_focus() == WIN_WIFI)
    rounded(at.x-2,at.y-2,at.w+4,at.h+4,CONTROL_RADIUS,ACCENT);
  control_icon_action(at,icon,title,false);
}
static void draw_diagnostics(int w) {
  struct ControlRect config = config_button(w);
  struct ControlRect table = table_button(w);
  row_label(64,7,table.x-72,36,tr(T_net_diagnostics),INK,1,false);
  action(table,TABLE_ACTION,IC_TREE,T_net_route_table,true);
  action(config,CONFIG_ACTION,IC_INFO,T_net_config,true);
  for (enum Mode mode = DNS_MODE; mode < MODES; ++mode) {
    struct ControlRect button = mode_button(w,mode);
    bool focused = lookup.focus == (enum Focus)(DNS_TAB+mode) && window_focus() == WIN_WIFI;
    if (focused) rounded(button.x-2,button.y-2,button.w+4,button.h+4,CONTROL_RADIUS,ACCENT);
    bool selected = lookup.mode == mode;
    control_face(button.x,button.y,button.w,button.h,selected);
    row_label(button.x,button.y,button.w,button.h,tr(modes[mode].tab),selected ? PAPER : INK,1,true);
  }
  label(14,100,tr(network_lookup_input_label()),DIM,1,w-16);
  struct ControlRect field = host_field(w);
  bool focused = lookup.focus == HOST && window_focus() == WIN_WIFI;
  control_field(field.x,field.y,field.w,field.h,focused);
  input_draw_line(field.x+10,field.y+10,field.x+field.w-10,input_text(),"",focused);
  action(lookup_button(w),LOOKUP,lookup.pending ? IC_CLOSE : IC_SEARCH,
         lookup.pending ? T_cancel_action : modes[lookup.mode].run,
         lookup.pending || *input_text());
  struct ControlRect copy = copy_button(w);
  int status_right = lookup.count && !lookup.pending ? copy.x-8 : w-14;
  if (lookup.pending) {
    linux_activity(14,166,ACCENT);
    if (lookup.mode == PING_MODE && *lookup.target) {
      char progress[128];
      snprintf(progress,sizeof progress,"%s   %zu/%d",lookup.target,lookup.count,PING_PROBES);
      label(41,171,progress,DIM,1,w-14);
    } else if (lookup.mode == TRACE_MODE && *lookup.target) {
      char progress[128];
      snprintf(progress,sizeof progress,tr(T_net_trace_progress),(unsigned)lookup.count,lookup.target);
      label(41,171,progress,DIM,1,w-14);
    } else label(41,171,tr(modes[lookup.mode].wait),DIM,1,w-14);
  } else if (lookup.copied_notice) {
    label(14,171,tr(modes[lookup.mode].copied),DIM,1,status_right);
  } else if (lookup.error) {
    label(14,171,tr(lookup.error),DIM,1,status_right);
  } else if (lookup.mode == TCP_MODE && (lookup.count || lookup.limited)) {
    unsigned status = lookup.reached ? T_net_tcp_connected :
                      lookup.limited ? T_net_tcp_partial :
                      lookup.count == 1 ? lookup.captions[0] : T_net_tcp_connect_failed;
    label(14,171,tr(status),DIM,1,status_right);
  } else if (lookup.count) {
    char summary[128];
    const char *text = lookup.submitted;
    if (lookup.mode == PING_MODE) {
      char replies[48];
      snprintf(replies,sizeof replies,tr(T_net_ping_received),(unsigned)lookup.replies,(unsigned)lookup.count);
      snprintf(summary,sizeof summary,"%s   %s",replies,lookup.target);
      text = summary;
    } else if (lookup.mode == TRACE_MODE) {
      snprintf(summary,sizeof summary,tr(lookup.reached ? T_net_trace_reached : T_net_trace_unreached),lookup.target);
      text = summary;
    } else if (lookup.mode == ROUTE_MODE) text = lookup.target;
    if (lookup.limited) text = tr(lookup.mode == TLS_MODE ? T_net_tcp_partial : T_net_lookup_limited);
    label(14,171,text,DIM,1,status_right);
  }
  if (lookup.count && !lookup.pending)
    action(copy,COPY,IC_COPY,modes[lookup.mode].copy,true);
}
static void draw_config(int w) {
  struct ControlRect refresh = lookup_button(w);
  label(64,14,tr(T_net_config),INK,1,refresh.x-8);
  bool busy = lookup.pending || lookup.page_loading;
  action(refresh,LOOKUP,busy ? IC_CLOSE : IC_RELOAD,busy ? T_cancel_action : T_hardware_refresh,true);
  if (copy_available()) action(copy_button(w),COPY,IC_COPY,T_clipboard_copy,true);
  unsigned notice = busy ? T_net_config_wait :
                    lookup.copied_notice ? (lookup.copy_limited ? T_net_config_copy_limited : T_net_config_copied) :
                    lookup.error ? lookup.error : lookup.limited ? T_net_config_limited : 0;
  if (busy) linux_activity(14,49,ACCENT);
  label(busy ? 41 : 14,55,notice ? tr(notice) : "/etc/resolv.conf",DIM,1,w-14);
}

static void draw_table(int w) {
  struct ControlRect refresh = lookup_button(w);
  bool busy = lookup.pending || lookup.page_loading;
  row_label(64,7,refresh.x-72,36,tr(T_net_route_table),INK,1,false);
  action(refresh,LOOKUP,busy ? IC_CLOSE : IC_RELOAD,busy ? T_cancel_action : T_hardware_refresh,true);
  if (copy_available()) action(copy_button(w),COPY,IC_COPY,T_clipboard_copy,true);
  for (int family=0; family<2; ++family) {
    struct ControlRect button = family_button(family);
    bool selected = family == lookup.routes_ipv6;
    if (lookup.focus == (family ? TABLE_IPV6 : TABLE_IPV4) && window_focus() == WIN_WIFI)
      control_focus_outline(button);
    control_face(button.x,button.y,button.w,button.h,selected);
    row_label(button.x,button.y,button.w,button.h,family ? "IPv6" : "IPv4",selected ? PAPER : INK,1,true);
  }
  char summary[96];
  unsigned notice = busy ? T_net_route_list_wait : lookup.error ? lookup.error :
                    lookup.limited ? T_net_route_list_limited :
                    lookup.copied_notice ? T_net_route_list_copied : 0;
  if (busy) linux_activity(14,97,ACCENT);
  if (!notice) snprintf(summary,sizeof summary,tr(T_net_route_list_count),(unsigned)lookup.count);
  int left = busy ? 41 : 14;
  row_label(left,94,w-left-14,30,notice ? tr(notice) : summary,DIM,1,false);
}

static void draw_route_entry(struct ControlRect row,const char *value) {
  static const char *const types[] = {"local","broadcast","multicast","unreachable","blackhole",
                                     "prohibit","throw","anycast","nat","unicast"};
  size_t destination = strcspn(value," ");
  if (value[destination]) {
    for (size_t i=0; i<sizeof types/sizeof *types; ++i)
      if (strlen(types[i]) == destination && !memcmp(types[i],value,destination)) {
        size_t address = strspn(value+destination," ");
        destination += address+strcspn(value+destination+address," ");
        break;
      }
  }
  char heading[CONFIG_BYTES];
  snprintf(heading,sizeof heading,"%.*s",(int)destination,value);
  const char *detail = value+destination;
  while (*detail == ' ') ++detail;
  row_label(row.x+8,row.y+3,row.w-16,24,heading,INK,1,false);
  row_label(row.x+8,row.y+28,row.w-16,24,detail,DIM,1,false);
}

void network_lookup_draw(int w, int h) {
  action(back_button(),BACK,IC_BACK,T_back,true);
  if (lookup.mode == CONFIG_MODE) draw_config(w);
  else if (lookup.mode == TABLE_MODE) draw_table(w);
  else draw_diagnostics(w);
  struct ListView view = results(w,h);
  struct ScrollBar bar = result_bar(w,h);
  if (lookup.top > bar.last) lookup.top = bar.last;
  int route_label = lookup.mode == ROUTE_MODE ? route_label_width() : 0;
  for (int i = 0; i < view.rows && lookup.top+(size_t)i < lookup.count; ++i) {
    struct ControlRect row = list_view_row(view,i);
    size_t index = lookup.top+(size_t)i;
    const char *value = lookup.rows[index];
    bool labeled = lookup.mode == CONFIG_MODE || lookup.mode == TLS_MODE;
    list_view_row_draw(row,false,(labeled || lookup.mode == TCP_MODE || lookup.mode == TABLE_MODE) && index%2 == 0);
    if (lookup.mode == TABLE_MODE) {
      draw_route_entry(row,value);
      continue;
    }
    if (labeled) {
      row_label(row.x+8,row.y+2,row.w-16,19,tr(lookup.captions[index]),DIM,1,false);
      row_label(row.x+8,row.y+21,row.w-16,19,field_value(index),INK,1,false);
      continue;
    }
    if (lookup.mode == ROUTE_MODE) {
      row_label(row.x+8,row.y,route_label-16,row.h,tr(route_fields[index].label),DIM,1,false);
      row_label(row.x+route_label,row.y,row.w-route_label-8,row.h,route_value(index),INK,1,false);
      continue;
    }
    if (lookup.mode == TCP_MODE) {
      int right = row.x+row.w-8, time_x = right-96;
      row_label(row.x+8,row.y+3,time_x-row.x-16,24,value,INK,1,false);
      row_label(time_x,row.y+3,96,24,lookup.latency[index],DIM,1,true);
      char detail[CONFIG_BYTES];
      const char *status = tr(lookup.captions[index]);
      if (*lookup.tcp_source[index]) {
        snprintf(detail,sizeof detail,"%s  ·  %s %s",status,tr(T_net_route_source),lookup.tcp_source[index]);
        status = detail;
      }
      row_label(row.x+8,row.y+28,row.w-16,24,status,DIM,1,false);
      continue;
    }
    char ordinal[16];
    const char *left = strchr(value,':') ? "IPv6" : "IPv4";
    if (lookup.mode != DNS_MODE) {
      snprintf(ordinal,sizeof ordinal,"%u",(unsigned)index+1);
      left = ordinal;
      if (!*value) value = tr(T_net_ping_no_reply);
    }
    if (lookup.mode == TRACE_MODE) {
      int address_x = row.x+48, time_x = row.x+row.w-114;
      row_label(row.x+8,row.y,34,row.h,left,DIM,1,false);
      row_label(address_x,row.y,time_x-address_x-8,row.h,value,INK,1,false);
      row_label(time_x,row.y,106,row.h,lookup.latency[index],DIM,1,false);
    } else {
      row_label(row.x+8,row.y,58,row.h,left,DIM,1,false);
      row_label(row.x+72,row.y,row.w-78,row.h,value,INK,1,false);
    }
  }
  scroll_bar_draw(bar,&lookup.scroll);
}
bool network_lookup_focus_input(int x, int y, int w) {
  if (auxiliary_page() || !control_contains(host_field(w),x,y)) return false;
  lookup.focus = HOST;
  input_caret_reset();
  return true;
}
bool network_lookup_tap(int x, int y, int w, int h) {
  if (control_contains(back_button(),x,y)) {
    if (!auxiliary_page()) return false;
    switch_mode(lookup.previous_mode);
    return true;
  }
  if (!auxiliary_page()) {
    if (control_contains(config_button(w),x,y)) { switch_mode(CONFIG_MODE); return true; }
    if (control_contains(table_button(w),x,y)) { switch_mode(TABLE_MODE); return true; }
    if (network_lookup_focus_input(x,y,w)) return true;
    for (enum Mode mode = DNS_MODE; mode < MODES; ++mode) {
      if (!control_contains(mode_button(w,mode),x,y)) continue;
      switch_mode(mode);
      return true;
    }
  } else if (lookup.mode == TABLE_MODE) {
    for (int family=0; family<2; ++family) {
      if (!control_contains(family_button(family),x,y)) continue;
      lookup.focus = family ? TABLE_IPV6 : TABLE_IPV4;
      switch_route_family(family);
      return true;
    }
  }
  if (control_contains(lookup_button(w),x,y)) {
    if (lookup.focus == HOST) desktop_commit_input();
    lookup.focus = LOOKUP;
    accept_action();
  } else if (lookup.count && !lookup.pending && control_contains(copy_button(w),x,y)) {
    lookup.focus = COPY;
    copy_results();
  } else if (scroll_bar_press(result_bar(w,h),&lookup.scroll,x,y,hal.millis(),&lookup.top)) {
    desktop_discard_input();
  }
  return true;
}
bool network_lookup_back_key(unsigned key) {
  if (auxiliary_page()) return false;
  return (key == KEY_ESCAPE && !lookup.pending) ||
         ((key == KEY_ENTER || key == KEY_KP_ENTER) && lookup.focus == BACK);
}
static bool focus_available(enum Focus focus) {
  if (focus == COPY) return copy_available();
  if (lookup.mode == TABLE_MODE) return (focus >= LOOKUP && focus <= BACK) || focus >= TABLE_IPV4;
  if (lookup.mode == CONFIG_MODE) return focus >= LOOKUP && focus <= BACK;
  return focus <= TABLE_ACTION;
}

bool network_lookup_key(unsigned key, bool shift, int h) {
  if (key == KEY_TAB) {
    desktop_discard_input();
    do {
      lookup.focus = (lookup.focus + (shift ? FOCUS_COUNT-1 : 1)) % FOCUS_COUNT;
    } while (!focus_available(lookup.focus));
  } else if (key == KEY_ESCAPE) {
    if (lookup.pending || lookup.page_loading) finish(T_net_lookup_cancelled,true);
    else if (auxiliary_page()) switch_mode(lookup.previous_mode);
  } else if (auxiliary_page() && key == KEY_F5) {
    submit();
  } else if (auxiliary_page() && key == KEY_SPACE) {
    accept_action();
  } else if (key == KEY_PAGEUP || key == KEY_PAGEDOWN || key == KEY_UP || key == KEY_DOWN) {
    int step = key == KEY_UP ? -1 : key == KEY_DOWN ? 1 : results(400,h).rows * (key == KEY_PAGEUP ? -1 : 1);
    network_lookup_scroll(step,h);
  } else return lookup.focus != HOST;
  desktop_invalidate();
  return true;
}
void network_lookup_scroll(int lines, int h) {
  struct ScrollBar bar = result_bar(400,h);
  if (!bar.last) return;
  lookup.top = scroll_step(lookup.top,bar.last,lines);
  scroll_bar_show(&lookup.scroll,hal.millis());
  desktop_invalidate();
}
void network_lookup_hover(int x, int y, int w, int h) {
  if (scroll_bar_hover(result_bar(w,h),&lookup.scroll,x,y,hal.millis())) desktop_invalidate();
}
bool network_lookup_motion(int y, bool down, int w, int h) {
  if (!lookup.scroll.dragging) return false;
  if (scroll_bar_motion(result_bar(w,h),&lookup.scroll,y,down,hal.millis(),&lookup.top)) desktop_invalidate();
  return true;
}

// 診斷只在頁面開啟或手動重新整理時執行。子程序只回傳一行短訊息。
static struct {
  pid_t child;
  int fd;
  uint64_t deadline;
  bool requested;
  unsigned status;
  char device[96];
} wifi_diag;

unsigned wifi_diagnostic_status(void) { return wifi_diag.status; }
const char *wifi_diagnostic_device(void) { return wifi_diag.device; }
void wifi_diagnostic_refresh(void) {
  wifi_diag.requested=false;
  wifi_diag.status=0;
  wifi_diag.device[0]=0;
}
static void wifi_diagnostic_parse(char *line) {
  line[strcspn(line,"\r\n")]=0;
  if (!strcmp(line,"hard")) wifi_diag.status=T_net_wifi_hard_block;
  else if (!strcmp(line,"soft")) wifi_diag.status=T_net_wifi_soft_block;
  else {
    char id[10],driver[64]="",state[32];
    if (sscanf(line,"%31[a-z_]\t%9[0-9a-f:]\t%63[A-Za-z0-9_-]",state,id,driver)<2 ||
        strlen(id)!=9 || id[4]!=':') return;
    if (!strcmp(state,"unbound")) wifi_diag.status=T_net_wifi_unbound;
    else if (!strcmp(state,"bound_no_interface")) wifi_diag.status=T_net_wifi_no_interface;
    else return;
    snprintf(wifi_diag.device,sizeof wifi_diag.device,"%s%s%s",id,*driver ? " · " : "",driver);
  }
}
void wifi_diagnostic_poll(bool visible,uint64_t now) {
  if (!visible) wifi_diagnostic_refresh();
  if (wifi_diag.child>0) {
    int status=0;
    pid_t done=waitpid(wifi_diag.child,&status,WNOHANG);
    if (!done || (done<0 && errno==EINTR)) {
      if (!wifi_diag.requested || now>=wifi_diag.deadline) kill(wifi_diag.child,SIGKILL);
      return;
    }
    if (wifi_diag.requested && done>0 && WIFEXITED(status) && !WEXITSTATUS(status)) {
      char line[160];
      ssize_t n=recv(wifi_diag.fd,line,sizeof line-1,MSG_DONTWAIT);
      if (n>0 && line[n-1]=='\n') {
        line[n]=0;
        wifi_diagnostic_parse(line);
        desktop_invalidate();
      }
    }
    close(wifi_diag.fd);
    wifi_diag.child=0;
  }
  if (!visible || wifi_diag.requested) return;
  wifi_diag.requested=true;
  char *args[]={"agenticos-monitor","wifi-diagnostics","--ui-events",NULL};
  wifi_diag.child=desktop_start_helper(MONITOR_CLI_PATH,args,&wifi_diag.fd,false);
  if (wifi_diag.child>0) {
    shutdown(wifi_diag.fd,SHUT_WR);
    wifi_diag.deadline=now+4000;
  }
}
