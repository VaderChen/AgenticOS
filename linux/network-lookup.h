#pragma once
#include <stdbool.h>
#include <stdint.h>

struct ControlRect;
struct ControlRect network_lookup_link(struct ControlRect card);
bool network_gateway_result(const char *gateway,char *text,unsigned size);
void network_lookup_gateway(const char *gateway);
void network_lookup_open(void);
void network_lookup_close(void);
void network_lookup_draw(int w, int h);
void network_lookup_poll(bool visible, uint64_t now);
bool network_lookup_tap(int x, int y, int w, int h);
bool network_lookup_focus_input(int x, int y, int w);
bool network_lookup_key(unsigned key, bool shift, int h);
bool network_lookup_back_key(unsigned key);
bool network_lookup_accept(void);
char *network_lookup_editor(void);
unsigned network_lookup_input_label(void);
const char *network_lookup_copy_text(void);
void network_lookup_scroll(int lines, int h);
void network_lookup_hover(int x, int y, int w, int h);
bool network_lookup_motion(int y, bool down, int w, int h);
void wifi_diagnostic_poll(bool visible,uint64_t now);
void wifi_diagnostic_refresh(void);
unsigned wifi_diagnostic_status(void);
const char *wifi_diagnostic_device(void);
