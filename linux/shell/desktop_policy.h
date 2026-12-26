#pragma once
#include "../ui/controls.h"
#include <stdint.h>
#include <stddef.h>

int64_t desktop_parse_timecode(const char *data, size_t len);

struct DesktopWindowGeometry {
  struct ControlRect frame;
  int min_w, min_h;
};
struct DesktopWidgetGrid {
  struct ControlRect shortcuts, cards;
  int columns, pitch;
  bool list;
};
struct DesktopNetworkSchedule {
  uint64_t links_at, status_at, signal_at;
  bool details;
};
struct DesktopNetworkReads { bool links, status, signal; };

struct DesktopWindowGeometry desktop_window_geometry(const char *key,struct ControlRect area);
struct DesktopWidgetGrid desktop_widget_grid(unsigned layout,struct ControlRect body,int count,int font);
struct ControlRect desktop_widget_snap(struct ControlRect area,struct ControlRect box,int dx,int dy,unsigned edges,int min_width);
struct DesktopNetworkReads desktop_network_reads(struct DesktopNetworkSchedule *state,uint64_t now,
    bool route,bool status,bool signal,bool watched,bool details,bool joining);
int desktop_signal_bars(int db);
bool desktop_valid_workspace_name(const char *data,size_t len);
