#pragma once
#include <stdbool.h>
#include <poll.h>
enum { YOURDESK_FRAME = 0x03 };
#define YOURDESK_APP_ID "utilities.yourdesk"
#define YOURDESK_ENGINE "/opt/agenticos/yourdesk/agenticos-yourdesk"

void yourdesk_host_open(void);
void yourdesk_host_close(void);
void yourdesk_host_dismiss(void);
bool yourdesk_host_enabled(void);
void yourdesk_host_draw(int w,int h);
void yourdesk_host_tap(int x,int y,int w,int h);
bool yourdesk_host_key(unsigned key,bool down,bool shift);
bool yourdesk_host_editing(void);
bool yourdesk_host_focus_input(int x,int y,int w);
void yourdesk_host_character(char c);
void yourdesk_host_end_edit(void);
const char *yourdesk_local_id(void);
unsigned yourdesk_sharing_label(void);
const char *yourdesk_host_state(void);
const char *yourdesk_host_mode(void);
bool yourdesk_host_sharing(void);
bool yourdesk_host_capturing(void);
bool yourdesk_host_reaping(void);
struct pollfd yourdesk_host_waiter(void);
void yourdesk_host_poll(short events,bool available);
struct DamageRegions;
void yourdesk_host_presented(const struct DamageRegions *updates);

void yourdesk_preferences_open(void);
const char *yourdesk_decoder(void);
const char *yourdesk_encoder(void);
bool yourdesk_original_size(void);
void yourdesk_toggle_size(void);
