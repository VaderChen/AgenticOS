#include "desktop-design.h"
#include "desktop_policy.h"
#include "../kernel/messages.h"
#include "clipboard.h"
#include "collection.h"
#include "controls.h"
#include "desktop-folder.h"
#include "files-view.h"
#include "font.h"
#include "icons.h"
#include "input-text.h"
#include "plan-view.h"
#include "power.h"
#include "shell-menu.h"
#include "strings.h"
#include "surface.h"
#include "theme-runtime.h"
#include "windows.h"
#include "../kernel/input.h"
#include "../kernel/kernel.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DS_LEN(a) ((int)(sizeof(a)/sizeof((a)[0])))

static const struct {
  enum WinId panel;
  enum Icon icon;
  unsigned title, color;
} builtin_shortcuts[] = {
  {WIN_FILES, IC_FOLDER, T_files_title, 0x3b82f6},
  {WIN_APPS, IC_APPS, T_apps, 0x0ea5e9},
  {WIN_NONE, IC_DELETE, T_files_trash, 0x64748b},
};
enum { BUILTIN_COUNT = DS_LEN(builtin_shortcuts) };

static int selection = -1;
static bool prompt_editing;
static struct {
  int source, target, x, y;
  bool moved, remove;
} widget_press = {.source=-1,.target=-1};
static uint64_t clicked_at;
static unsigned seen_folder;

void ds_aa_circle(float cx,float cy,float r,unsigned rgb,uint8_t alpha) {
  unsigned c = theme_resolve(rgb);
  int x0 = (int)floorf(cx - r - 1.0f), x1 = (int)ceilf(cx + r + 1.0f);
  int y0 = (int)floorf(cy - r - 1.0f), y1 = (int)ceilf(cy + r + 1.0f);
  for (int y = y0; y <= y1; ++y) {
    float dy = (float)y + 0.5f - cy;
    for (int x = x0; x <= x1; ++x) {
      float dx = (float)x + 0.5f - cx;
      float d = sqrtf(dx * dx + dy * dy);
      float cov = r + 0.5f - d;
      if (cov <= 0.0f) continue;
      if (cov > 1.0f) cov = 1.0f;
      linux_blend(x, y, c, (uint8_t)((float)alpha * cov + 0.5f));
    }
  }
}

static void ds_aa_line(float x0,float y0,float x1,float y1,float width,unsigned rgb,uint8_t alpha) {
  unsigned c = theme_resolve(rgb);
  float dx = x1 - x0, dy = y1 - y0;
  float len2 = dx * dx + dy * dy;
  float half = width * 0.5f;
  int minx = (int)floorf((x0 < x1 ? x0 : x1) - half - 1.5f);
  int maxx = (int)ceilf((x0 > x1 ? x0 : x1) + half + 1.5f);
  int miny = (int)floorf((y0 < y1 ? y0 : y1) - half - 1.5f);
  int maxy = (int)ceilf((y0 > y1 ? y0 : y1) + half + 1.5f);
  for (int y = miny; y <= maxy; ++y) {
    float py = (float)y + 0.5f;
    for (int x = minx; x <= maxx; ++x) {
      float px = (float)x + 0.5f;
      float t = len2 > 0.001f ? ((px - x0) * dx + (py - y0) * dy) / len2 : 0.0f;
      if (t < 0.0f) t = 0.0f;
      if (t > 1.0f) t = 1.0f;
      float nx = x0 + t * dx - px, ny = y0 + t * dy - py;
      float dist = sqrtf(nx * nx + ny * ny);
      float cov = half + 0.55f - dist;
      if (cov <= 0.0f) continue;
      if (cov > 1.0f) cov = 1.0f;
      linux_blend(x, y, c, (uint8_t)((float)alpha * cov + 0.5f));
    }
  }
}

void ds_hud_corners(int x,int y,int w,int h,int len,unsigned color) {
  if (w < 2 * len || h < 2 * len) return;
  unsigned c = theme_resolve(color);
  rect(x, y, len, 2, c); rect(x, y, 2, len, c);
  rect(x + w - len, y, len, 2, c); rect(x + w - 2, y, 2, len, c);
  rect(x, y + h - 2, len, 2, c); rect(x, y + h - len, 2, len, c);
  rect(x + w - len, y + h - 2, len, 2, c); rect(x + w - 2, y + h - len, 2, len, c);
}

void ds_hud_slashes(int x,int y,int count,int h,unsigned color,uint8_t alpha) {
  for (int i = 0; i < count; ++i)
    ds_aa_line((float)(x + i * 6 + 4), (float)y, (float)(x + i * 6), (float)(y + h), 1.4f, color, alpha);
}


static void sync_folder_selection(void) {
  unsigned rev = desktop_folder_revision();
  if (rev == seen_folder) return;
  seen_folder = rev;
  if (selection >= BUILTIN_COUNT) {
    selection = -1;
    clicked_at = 0;
  }
}

static void shortcut_info(int index,bool more,int total,const char **caption,
                          enum Icon *icon,unsigned *color) {
  const struct DesktopItem *item = desktop_folder_item(index - BUILTIN_COUNT);
  *caption = tr(T_desktop_open_folder);
  *icon = IC_FOLDER;
  *color = 0x3b82f6;
  if (index < BUILTIN_COUNT) {
    *caption = tr(builtin_shortcuts[index].title);
    *icon = builtin_shortcuts[index].icon;
    *color = builtin_shortcuts[index].color;
  } else if (item && !(more && index == total - 1)) {
    *caption = item->label;
    *icon = item->kind == 'd' ? IC_FOLDER : item->kind == 'l' ? IC_LINK : IC_FILE;
    *color = item->kind == 'd' ? 0x3b82f6 : 0x64748b;
  }
}

/* 佈局只安排元件。色彩與材質跟隨繪圖主題，資料與行為由小工具提供。 */
struct Scene {
  struct ControlRect widgets[THEME_WIDGET_COUNT];
  struct ControlRect shortcuts, prompt, send;
  int rows, columns, count;
  int icon_size, caption_pad, caption_height, column_width, row_pitch;
  bool list, more;
};

static struct ControlRect grid_cell(struct ControlRect area,int cols,int pitch,int i) {
  int left = (i%cols)*area.w/cols, right = (i%cols+1)*area.w/cols;
  return (struct ControlRect){area.x+left,area.y+(i/cols)*pitch,right-left-8,pitch-8};
}

static struct Scene desktop_scene(int width,int height) {
  struct DockWorkspace a = shell_dock_workspace(width,height);
  struct Scene scene = {0};
  struct ControlRect body = {a.x+14,a.y+12,a.w-28,a.h-24};
  enum ThemeDesktopLayout layout = theme_assets_spec(theme_assets()).layout;
  int font = linux_font_pixels(15);
  int enabled = 0;
  for (int i=0; i<THEME_WIDGET_COUNT; ++i) enabled += theme_widget(i);
  _Static_assert(THEME_DESKTOP_CLASSIC == 1 && THEME_DESKTOP_WORKBENCH == 2 &&
                 THEME_DESKTOP_STUDIO == 3 && THEME_DESKTOP_NEXUS == 4, "桌面配置識別碼");
  struct DesktopWidgetGrid grid = desktop_widget_grid(layout,body,enabled,font);
  scene.list = grid.list;
  scene.icon_size = shell_icon_size();
  scene.caption_pad = (scene.icon_size+7)/8;
  scene.caption_height = font+2*scene.caption_pad;
  int label_room = 4*font+2*scene.caption_pad;
  if (scene.list) {
    int content_height = scene.icon_size > scene.caption_height ? scene.icon_size : scene.caption_height;
    scene.row_pitch = content_height+14;
    scene.column_width = scene.icon_size+label_room+44;
  } else {
    int tile_width = 2*scene.icon_size+12;
    scene.row_pitch = scene.icon_size+scene.caption_height+12;
    scene.column_width = (tile_width > label_room ? tile_width : label_room)+8;
  }
  body = grid.shortcuts;
  if (grid.columns) {
    int next = 0;
    for (unsigned slot=0; slot<THEME_WIDGET_COUNT; ++slot) {
      enum ThemeWidget widget = theme_widget_at(slot);
      if (theme_widget(widget))
        scene.widgets[widget] = grid_cell(grid.cards,grid.columns,grid.pitch,next++);
    }
  }
  /* 經典桌面的捷徑沿左側往下排列；檔案增加時擴展欄位。 */
  int items = BUILTIN_COUNT+desktop_folder_count();
  if (layout == THEME_DESKTOP_CLASSIC && body.h >= scene.row_pitch) {
    int lanes = (items-1)/(body.h/scene.row_pitch)+1;
    if (lanes <= body.w/scene.column_width) body.w = lanes*scene.column_width;
  }
  scene.shortcuts = body;
  scene.columns = body.w/scene.column_width;
  if (scene.columns < 1) scene.columns = 1;
  scene.rows = body.h/scene.row_pitch;
  scene.count = scene.rows*scene.columns;
  scene.more = scene.count > BUILTIN_COUNT && scene.count < items;
  if (scene.count > items) scene.count = items;
  struct ControlRect agent = scene.widgets[THEME_WIDGET_AGENT];
  if (agent.w) {
    scene.send = (struct ControlRect){agent.x+agent.w-37,agent.y+agent.h-34,29,27};
    scene.prompt = (struct ControlRect){agent.x+8,scene.send.y,agent.w-49,27};
  }
  return scene;
}
static struct ControlRect shortcut_box(const struct Scene *s,int index) {
  return grid_cell(s->shortcuts,s->columns,s->row_pitch,index);
}

static struct ControlRect widget_remove_box(struct ControlRect box) {
  return (struct ControlRect){box.x+box.w-26,box.y+2,24,24};
}
static void draw_widget(enum ThemeWidget id,struct ControlRect box,const struct Scene *s,
                        struct DesktopIndicators status) {
  unsigned title, icon;
  const char *detail = "";
  char value[32];
  int icon_value = 0, level = -1;
  switch (id) {
  case THEME_WIDGET_CLOCK:
    title = T_workbench_clock_title; icon = IC_TIME;
    { const char *clock, *date;
      linux_desktop_clock_text(&clock,&date);
      row_label(box.x+10,box.y+6,box.w-63,30,clock,INK,text_width(clock)*2 <= box.w-63 ? 2 : 1,false);
      detail = date;
    }
    break;
  case THEME_WIDGET_NETWORK:
    title = T_net_title; icon = status.wireless ? IC_WIFI : IC_CABLE;
    icon_value = status.network;
    detail = tr(status.connected ? T_connected : T_disconnected); break;
  case THEME_WIDGET_DEVICE: {
    bool battery = status.charge >= 0;
    title = battery ? T_battery : T_volume; icon = battery ? IC_BATTERY : IC_VOLUME;
    level = battery ? status.charge : status.volume;
    icon_value = level;
    if (level >= 0) { snprintf(value,sizeof value,"%d%%",level); detail = value; }
    else detail = tr(T_monitor_unavailable);
    break;
  }
  case THEME_WIDGET_AGENT: title = T_workbench_agent_title; icon = IC_CHAT; break;
  case THEME_WIDGET_PLANS: title = T_plans; icon = IC_PLAN;
    detail = tr(plan_active() ? T_plan_running : T_workbench_plans); break;
  case THEME_WIDGET_RECENT: title = T_workbench_recent_title; icon = IC_FOLDER; detail = tr(T_workbench_recent); break;
  case THEME_WIDGET_CLIPBOARD: title = T_clipboard_history; icon = IC_PASTE;
    if (!clipboard_history_enabled()) detail = tr(T_clipboard_history_disabled);
    else { snprintf(value,sizeof value,"%zu",clipboard_history_count()); detail = value; }
    break;
  default: return;
  }
  struct ControlRect remove = widget_remove_box(box);
  linux_icon(IC_CLOSE,remove.x+6,remove.y+6,12,DIM,0);
  control_hint(remove,T_hint_remove_item);
  for (int row=0; row<2; ++row)
    for (int col=0; col<3; ++col) rect(remove.x-14+col*4,remove.y+9+row*4,2,2,DIM);
  if (id != THEME_WIDGET_CLOCK) {
    linux_icon(icon,box.x+10,box.y+10,18,ACCENT,icon_value);
    row_label(box.x+36,box.y+5,box.w-79,28,tr(title),INK,1,false);
  }
  if (id == THEME_WIDGET_AGENT) {
    bool editing = prompt_editing && window_focus() == WIN_NONE;
    if (selection == s->count && !editing) control_focus_outline(s->prompt);
    control_field(s->prompt.x,s->prompt.y,s->prompt.w,s->prompt.h,editing);
    desktop_workbench_draw_input(s->prompt.x+6,s->prompt.y+4,s->prompt.x+s->prompt.w-4,editing);
    bool ready = *desktop_conversation_draft() != 0;
    control_draw_icon(s->send,IC_SEND,ready,ready);
    control_hint(s->send,T_send);
  } else {
    int detail_w = box.w-20;
    int y = box.y+box.h-32;
    if (level >= 0 && level <= 100 && box.w >= 140) {
      int meter = box.w/3, x = box.x+box.w-meter-12;
      rounded(x,y+11,meter,5,2,LINE);
      int fill = meter*level/100;
      if (fill) rounded(x,y+11,fill,5,fill < 4 ? 0 : 2,ACCENT);
      detail_w -= meter+7;
    }
    row_label(box.x+10,y,detail_w,27,detail,DIM,1,false);
  }
}
void desktop_design_receive_message(uint32_t topic,uint64_t changed) {
  if (topic == DESKTOP_MODE_CHANGED || topic == DESKTOP_WINDOW_CHANGED) {
    if (desktop_mode() != HOME_DESKTOP || window_focus() != WIN_NONE) {
      desktop_design_cancel_press();
      desktop_design_blur();
    }
    return;
  }
  if (desktop_mode() != HOME_DESKTOP) return;
  if (topic == DESKTOP_CONTENT_CHANGED) {
    if ((changed & DESKTOP_CLIPBOARD_SUMMARY) && theme_widget(THEME_WIDGET_CLIPBOARD))
      desktop_invalidate();
    return;
  }
  if (topic == DESKTOP_WIDGET_CHANGED ||
      ((changed & STATUS_PLAN) && theme_widget(THEME_WIDGET_PLANS)) ||
      ((changed & STATUS_CLOCK) && theme_widget(THEME_WIDGET_CLOCK)) ||
      ((changed & STATUS_NETWORK) && theme_widget(THEME_WIDGET_NETWORK)) ||
      ((changed & (STATUS_VOLUME | STATUS_BATTERY)) && theme_widget(THEME_WIDGET_DEVICE)))
    desktop_invalidate();
}

void desktop_design_draw(int width,int height) {
  sync_folder_selection();
  struct Scene s = desktop_scene(width,height);
  enum ThemePreset style = theme_drawing();
  struct ThemeDrawing spec = theme_drawing_spec(style);
  for (int i=0; i<s.count; ++i) {
    struct ControlRect box = shortcut_box(&s,i);
    const char *caption; enum Icon icon; unsigned color;
    shortcut_info(i,s.more,s.count,&caption,&icon,&color);
    if (selection == i) control_focus_outline(box);
    if (s.list) {
      control_card(box.x,box.y,box.w,box.h);
      theme_symbol_icon(box.x+6,box.y+(box.h-s.icon_size)/2,s.icon_size,icon,color);
      int inset = s.icon_size+13;
      row_label(box.x+inset,box.y,box.w-inset-6,box.h,caption,INK,1,false);
    } else {
      theme_symbol_icon(box.x+(box.w-s.icon_size)/2,box.y+1,s.icon_size,icon,color);
      int cap_w = text_width(caption)+2*s.caption_pad;
      if (cap_w < s.icon_size) cap_w = s.icon_size;
      if (cap_w > s.column_width-8) cap_w = s.column_width-8;
      if (cap_w > box.w) cap_w = box.w;
      int x = box.x+(box.w-cap_w)/2, y = box.y+s.icon_size+4;
      rounded(x,y,cap_w,s.caption_height,spec.radius,selection == i ? TINT : STATUS_SURFACE);
      row_label(x+s.caption_pad,y,cap_w-2*s.caption_pad,s.caption_height,caption,STATUS_TEXT,1,true);
    }
  }
  struct DesktopIndicators status = linux_desktop_indicators();
  for (int i=0; i<THEME_WIDGET_COUNT; ++i) {
    struct ControlRect box = s.widgets[i];
    if (!box.w) continue;
    theme_panel_surface(box.x,box.y,box.w,box.h,spec.window_radius,DOCK_BORDER,MENU_SURFACE);
    control_panel_rim(box.x,box.y,box.w,spec.window_radius);
    draw_widget(i,box,&s,status);
    if (widget_press.moved && i == widget_press.target) {
      rect(box.x+spec.window_radius,box.y+1,box.w-2*spec.window_radius,3,ACCENT);
      rect(box.x+1,box.y+spec.window_radius,3,box.h-2*spec.window_radius,ACCENT);
    }
  }
  if (!s.prompt.w) prompt_editing = false;
  if (s.count && (desktop_folder_waiting() || desktop_folder_failed())) {
    const char *caption = tr(desktop_folder_waiting() ? T_monitor_loading : T_files_io);
    int w = text_width(caption)+20, y = s.shortcuts.y+s.shortcuts.h-32;
    control_card(s.shortcuts.x,y,w,30);
    row_label(s.shortcuts.x+4,y,w-8,30,caption,INK,1,true);
  }
}
static void open_shortcut(const struct Scene *s,int index) {
  clicked_at = 0;
  if (index >= BUILTIN_COUNT) {
    if (s->more && index == s->count-1) desktop_folder_open();
    else desktop_folder_open_item(index-BUILTIN_COUNT);
  } else if (builtin_shortcuts[index].panel == WIN_NONE) files_open_trash();
  else linux_open_panel(builtin_shortcuts[index].panel);
}
static void focus_prompt(void) {
  selection = -1;
  prompt_editing = true;
  input_caret_reset();
  desktop_invalidate();
}
bool desktop_design_focus_prompt(int x,int y,int width,int height) {
  if (desktop_mode() != HOME_DESKTOP || window_focus() != WIN_NONE) return false;
  struct Scene s = desktop_scene(width,height);
  if (!s.prompt.w || !control_contains(s.prompt,x,y)) return false;
  focus_prompt();
  return true;
}
bool desktop_design_editing(void) {
  return prompt_editing && desktop_mode() == HOME_DESKTOP && window_focus() == WIN_NONE &&
         desktop_scene(windows_width(),windows_height()).prompt.w;
}
void desktop_design_blur(void) { prompt_editing = false; }

void desktop_design_tap(int x,int y,int width,int height,bool mouse) {
  sync_folder_selection();
  struct Scene s = desktop_scene(width,height);
  if (s.prompt.w && control_contains(s.prompt,x,y)) { focus_prompt(); return; }
  if (s.send.w && control_contains(s.send,x,y)) { desktop_workbench_send(); return; }
  if (prompt_editing) desktop_commit_input();
  desktop_design_blur();
  for (int i=0; i<s.count; ++i) {
    if (!control_contains(shortcut_box(&s,i),x,y)) continue;
    uint64_t now = hal.millis();
    bool open = !mouse || (selection == i && clicked_at && now-clicked_at <= 450);
    selection = i;
    clicked_at = now;
    if (open) open_shortcut(&s,i);
    desktop_invalidate();
    return;
  }
  selection = -1;
  clicked_at = 0;
  for (int i=0; i<THEME_WIDGET_COUNT; ++i) {
    if (!s.widgets[i].w || !control_contains(s.widgets[i],x,y)) continue;
    widget_press.source = widget_press.target = i;
    widget_press.x = x;
    widget_press.y = y;
    widget_press.remove = control_contains(widget_remove_box(s.widgets[i]),x,y);
    widget_press.moved = false;
    return;
  }
  desktop_invalidate();
}

void desktop_design_cancel_press(void) {
  if (widget_press.source < 0) return;
  widget_press.source = widget_press.target = -1;
  widget_press.moved = false;
  desktop_invalidate();
}
bool desktop_design_pointer(int x,int y,bool pressed,int width,int height) {
  int source = widget_press.source;
  if (source < 0) return false;
  struct Scene s = desktop_scene(width,height);
  if (!s.widgets[source].w || desktop_mode() != HOME_DESKTOP ||
      screen_guard_active() || power_waiting() || window_fullscreen_id() != WIN_NONE) {
    desktop_design_cancel_press();
    return true;
  }
  bool moved = abs(x-widget_press.x)+abs(y-widget_press.y) >= 7;
  if (moved && !widget_press.moved) {
    widget_press.moved = true;
    desktop_invalidate();
  }
  int target = -1;
  if (window_at(x,y) == WIN_NONE)
    for (int i=0; i<THEME_WIDGET_COUNT; ++i)
      if (s.widgets[i].w && control_contains(s.widgets[i],x,y)) { target = i; break; }
  if (target != widget_press.target) {
    widget_press.target = target;
    desktop_invalidate();
  }
  if (pressed) return true;
  if (widget_press.remove) {
    if (!widget_press.moved && target == source && control_contains(widget_remove_box(s.widgets[source]),x,y))
      theme_hide_widget(source);
  } else if (widget_press.moved) {
    if (target >= 0) theme_move_widget(source,target);
  } else if (target == source) {
    switch (source) {
    case THEME_WIDGET_AGENT: desktop_set_mode(HOME_AGENT); break;
    case THEME_WIDGET_PLANS: linux_open_panel(WIN_PLANS); break;
    case THEME_WIDGET_RECENT: linux_open_recent_files(); break;
    case THEME_WIDGET_CLIPBOARD: linux_open_panel(WIN_CLIPBOARD_HISTORY); break;
    case THEME_WIDGET_CLOCK: linux_open_panel(WIN_TIME); break;
    case THEME_WIDGET_NETWORK: linux_open_panel(WIN_WIFI); break;
    case THEME_WIDGET_DEVICE: linux_open_panel(linux_desktop_indicators().charge >= 0 ? WIN_POWER : WIN_VOLUME); break;
    }
  }
  desktop_design_cancel_press();
  return true;
}

bool desktop_design_key(unsigned key,bool down,bool reverse,int width,int height) {
  if (window_focus() != WIN_NONE || desktop_mode() != HOME_DESKTOP) return false;
  sync_folder_selection();
  struct Scene s = desktop_scene(width,height);
  if (prompt_editing && s.prompt.w) {
    if (key != KEY_ESCAPE && key != KEY_TAB) return false;
    if (down) {
      if (key == KEY_ESCAPE) desktop_discard_input();
      else desktop_commit_input();
      desktop_design_blur();
      selection = 0;
    }
    if (key == KEY_ESCAPE) return true;
  }
  int count = s.count + (s.prompt.w ? 1 : 0);
  if (!count) return false;
  switch (key) {
  case KEY_TAB: case KEY_DOWN: case KEY_UP:
    if (down) {
      bool back = key == KEY_UP || (key == KEY_TAB && reverse);
      selection = selection < 0 ? (back ? count - 1 : 0) : (selection + count + (back ? -1 : 1)) % count;
      clicked_at = 0;
      desktop_invalidate();
    }
    return true;
  case KEY_ENTER: case KEY_KP_ENTER:
    if (selection < 0) return false;
    if (down) {
      if (selection < s.count) open_shortcut(&s, selection);
      else if (s.prompt.w) focus_prompt();
    }
    return true;
  default:
    return false;
  }
}
