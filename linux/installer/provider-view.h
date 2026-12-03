#pragma once
#include <stdbool.h>
void provider_open(bool installer);
void provider_offer_local(void);
void provider_close(void);
void provider_draw(int w, int h);
bool provider_tap(int x, int y, int w, int h);
void provider_poll(void);
bool provider_editing(void);
void provider_character(char c);
void provider_end_edit(void);
const char *provider_caption(void);
bool provider_key(unsigned key, bool down);
