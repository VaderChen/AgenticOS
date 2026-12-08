#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <sys/types.h>

enum FirewallCommand {
  FIREWALL_STATUS, FIREWALL_ENABLE, FIREWALL_DISABLE, FIREWALL_ALLOW,
  FIREWALL_REMOVE, FIREWALL_REPLACE, FIREWALL_PAUSE, FIREWALL_RESUME, FIREWALL_STATUS_STATS,
  FIREWALL_PAUSE_SERVICE, FIREWALL_RESUME_SERVICE
};
enum FirewallStatusFormat { PORT_RANGE_STATUS, INTERFACE_STATUS, SERVICE_STATUS, COUNTER_STATUS, BASIC_STATUS };
enum { FIREWALL_INTERFACE_CAP = 16, FIREWALL_PORT_CAP = 12 };
struct FirewallRuleInput { bool udp; char port[FIREWALL_PORT_CAP], source[64], interface[FIREWALL_INTERFACE_CAP]; };
pid_t desktop_start_firewall(enum FirewallCommand command,struct FirewallRuleInput rule,
                             struct FirewallRuleInput original,const char *service,
                             enum FirewallStatusFormat format,int *output);

void firewall_view_open(void);
void firewall_view_close(void);
const char *firewall_view_editor(void);
unsigned firewall_view_input_label(void);
bool firewall_view_focus_input(int x,int y,int w);
void firewall_view_character(char ch);
void firewall_view_paste(const char *text);
void firewall_view_draw(int w,int h,bool focused);
bool firewall_view_tap(int x,int y,int w,int h);
bool firewall_view_key(unsigned key,bool shift,int h);
void firewall_view_scroll(int steps,int h);
void firewall_view_hover(int x,int y,int w,int h);
bool firewall_view_motion(int y,bool down,int w,int h);
void firewall_view_poll(bool visible,uint64_t now);
