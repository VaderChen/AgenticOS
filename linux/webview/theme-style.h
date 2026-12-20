#pragma once
#include "../theme.h"
#include <stddef.h>
#include <stdio.h>

enum { WEB_THEME_CSS_MAX = 4096 };
static inline size_t web_theme_css(unsigned preset,char *css,size_t capacity) {
  static const char *const colors[] = {
    [THEME_CLASSIC] =
#define AOS_COLOR(name,property,classic,workbench,studio,midnight) "--aos-" #property ":#" #classic ";"
#define AOS_METRIC(...)
#include "../theme.def"
#undef AOS_COLOR
    , [THEME_WORKBENCH] =
#define AOS_COLOR(name,property,classic,workbench,studio,midnight) "--aos-" #property ":#" #workbench ";"
#include "../theme.def"
#undef AOS_COLOR
    , [THEME_STUDIO] =
#define AOS_COLOR(name,property,classic,workbench,studio,midnight) "--aos-" #property ":#" #studio ";"
#include "../theme.def"
#undef AOS_COLOR
    , [THEME_MIDNIGHT] =
#define AOS_COLOR(name,property,classic,workbench,studio,midnight) "--aos-" #property ":#" #midnight ";"
#include "../theme.def"
#undef AOS_COLOR
#undef AOS_METRIC
  };
  static const struct { unsigned radius,accent; } metrics[] = {
#define AOS_THEME(name,id,title,r,wr,dr,opacity,ground,horizon,light,icon,layout,accent,dark) [THEME_##name]={r,accent},
#include "../theme-presets.def"
#undef AOS_THEME
  };
  if (preset >= THEME_PRESET_COUNT) return 0;
  static const char timing[] =
#define AOS_COLOR(...)
#define AOS_METRIC(name,property,number,unit) "--aos-" #property ":" #number #unit ";"
#include "../theme.def"
#undef AOS_COLOR
#undef AOS_METRIC
    "";
  int count = snprintf(css,capacity,":root{%s%s--aos-radius:%upx;--aos-rim-length:%upx;--aos-color-scheme:%s;}"
    ":where(:root){color-scheme:var(--aos-color-scheme);color:var(--aos-text);"
    "background-color:var(--aos-canvas);accent-color:var(--aos-accent);}"
    "::selection{background-color:var(--aos-selection);color:var(--aos-text);}"
    /* 未支援動態對比色的引擎保留桌面配色表的前景色。 */
    "@supports (color:contrast-color(blue)){:root{--aos-on-accent:contrast-color(var(--aos-accent));}}",
    colors[preset],timing,metrics[preset].radius,metrics[preset].accent,theme_is_dark((enum ThemePreset)preset) ? "dark" : "light");
  return count > 0 && (size_t)count < capacity ? (size_t)count : 0;
}
