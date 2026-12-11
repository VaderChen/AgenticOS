#pragma once
#include <stdbool.h>
#include <stdint.h>

enum ThemePreset {
#define AOS_THEME(name, ...) THEME_##name,
#include "theme-presets.def"
#undef AOS_THEME
  THEME_PRESET_COUNT
};
enum ThemeColor {
#define AOS_COLOR(name, ...) THEME_COLOR_##name,
#define AOS_METRIC(...)
#include "theme.def"
#undef AOS_COLOR
#undef AOS_METRIC
  THEME_COLOR_COUNT
};
enum { THEME_BRUSH_BASE = 0x01000000 };
enum ThemeEffect { THEME_TRANSLUCENCY=1, THEME_SHADOW=2, THEME_GLASS=4 };
enum ThemeWidget {
#define AOS_WIDGET(name, ...) THEME_WIDGET_##name,
#include "theme-widgets.def"
#undef AOS_WIDGET
  THEME_WIDGET_COUNT
};
enum { THEME_WIDGETS_DEFAULT = (1u << THEME_WIDGET_MUTE)-1,
       THEME_WIDGETS_ALL = (1u << THEME_WIDGET_COUNT)-1 };
bool theme_widget(enum ThemeWidget widget);
enum {
#ifdef AGENTICOS_LINUX
#define AOS_COLOR(name, ...) name = THEME_BRUSH_BASE + THEME_COLOR_##name,
#else
#define AOS_COLOR(name, property, classic, workbench, studio, midnight) name = 0x##classic,
#endif
#define AOS_METRIC(name, property, number, unit) name = number,
#include "theme.def"
#undef AOS_COLOR
#undef AOS_METRIC
};

struct ThemeDrawing {
  unsigned radius, window_radius, dock_radius, bar_opacity, accent_length;
};
enum ThemeDesktopLayout { THEME_DESKTOP_COMPACT, THEME_DESKTOP_CLASSIC,
                          THEME_DESKTOP_WORKBENCH, THEME_DESKTOP_STUDIO,
                          THEME_DESKTOP_NEXUS };
struct ThemeAssets {
  unsigned ground, horizon, light, icon_style;
  enum ThemeDesktopLayout layout;
};
enum ThemePreset theme_drawing(void);
enum ThemePreset theme_assets(void);
static inline bool theme_is_dark(enum ThemePreset id) {
  static const bool dark[THEME_PRESET_COUNT] = {
#define AOS_THEME(name,id,title,r,wr,dr,opacity,ground,horizon,light,icon,layout,accent,dark) [THEME_##name]=dark,
#include "theme-presets.def"
#undef AOS_THEME
  };
  return (unsigned)id < THEME_PRESET_COUNT && dark[id];
}
struct ThemeDrawing theme_drawing_spec(enum ThemePreset id);
struct ThemeAssets theme_assets_spec(enum ThemePreset id);
uint32_t theme_palette(enum ThemePreset id,enum ThemeColor role);
uint32_t theme_resolve(uint32_t brush);
unsigned theme_preset_title(enum ThemePreset id);
bool theme_effect(enum ThemeEffect effect);
