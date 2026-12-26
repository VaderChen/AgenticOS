#pragma once
#include "../ui/collection.h"

struct VolumeLayout { struct ControlRect mute,slider,track,speaker; };
static inline struct VolumeLayout volume_layout_for(int w,int y,bool panel,int label) {
  int width=label+CONTROL_SWITCH_WIDTH+12;
  if (width<76) width=76;
  if (width>w/2) width=w/2;
  struct ControlRect mute={w-12-width,panel ? 0 : y,width,panel ? 32 : 36};
  struct ControlRect slider={12,y,panel ? w-24 : mute.x-20,36};
  return (struct VolumeLayout){mute,slider,{slider.x+41,y+15,slider.w-98,6},{slider.x,y,32,36}};
}
static inline int volume_percent_at(struct ControlRect track,int x) {
  if (track.w<=0 || x<=track.x) return 0;
  if (x>=track.x+track.w) return 100;
  return ((x-track.x)*100+track.w/2)/track.w;
}
static inline bool volume_track_hit(struct VolumeLayout layout,int x,int y) {
  return layout.track.w>0 && control_contains(layout.slider,x,y) &&
         x>=layout.track.x-8 && x<=layout.track.x+layout.track.w+8;
}
