#pragma once
#include <stdbool.h>
#define LOCAL_AI_OFFER "/etc/agenticos/local-ai-offer"
void provider_open(bool installer);
void provider_first_use(void);
bool provider_close(void);
void provider_draw(int w, int h);
bool provider_tap(int x, int y, int w, int h);
void provider_poll(void);
bool provider_editing(void);
bool provider_focus_input(int x, int y, int width);
const char *provider_copy_text(void);
void provider_character(char c);
void provider_end_edit(void);
const char *provider_caption(void);
bool provider_key(unsigned key, bool down);
bool provider_agent_badge(const char *id,int x,int y,int size);
bool provider_agent_login_needed(const char *id);
