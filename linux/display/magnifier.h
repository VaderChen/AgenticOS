#pragma once
#include "../graphics/damage.h"

struct MagnifierView {
  struct Region source, lens;
};
unsigned magnifier_zoom(void);
bool magnifier_follow(int x,int y);
void magnifier_toggle(void);
void magnifier_step(bool increase);
struct MagnifierView magnifier_view(const struct FrameSpec *,bool visible);
size_t magnifier_request(const char *request,char *reply,size_t capacity);
void magnifier_panel_open(void);
void magnifier_panel_draw(int width);
bool magnifier_panel_tap(int x,int y,int width);
bool magnifier_panel_key(unsigned key,bool reverse);
