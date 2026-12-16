#pragma once
#include "kernel.h"
enum { SIDE = 224 };
enum { DESKTOP_EDIT_BYTES = 2049 };
#ifdef AGENTICOS_LINUX
#include "../linux/theme.h"
#else
enum {
    BG = 0xf8f9f6,
    NAV = 0xe9ede7,
    INK = 0x1d302b,
    DIM = 0x52635d,
    PAPER = 0xffffff,
    LINE = 0xc9d3cb,
    ACCENT = 0x155b48,
    VOICE_SURFACE = 0x131d2f, VOICE_EDGE = 0x435675, VOICE_TEXT = 0xd2e0f5,
    ON_DARK_ACCENT = 0x8ecaff, TINT = 0xd8e9de
};
#endif
void rect(int x, int y, int w, int h, uint32_t color);
void label(int x, int y, const char *s, uint32_t color, int scale, int right);
#ifdef AGENTICOS_LINUX
int text_width(const char *s);
int text_width_pixels(const char *s,int pixels);
void row_label(int x, int y, int w, int h, const char *s, uint32_t color, int scale, bool centered);
void row_label_pixels_weight(int x,int y,int w,int h,const char *s,uint32_t color,int pixels,bool centered,bool bold);
void row_label_pixels(int x,int y,int w,int h,const char *s,uint32_t color,int pixels,bool centered);
int wrap_highlight(int x,int y,int right,const char *text,int lo,int hi,uint32_t color,
                   size_t start,size_t end,int *first_row);
#endif
int wrap(int x, int y, int right, const char *s, int lo, int hi, uint32_t color);
void button(int x, int y, int w, const char *s, bool primary);
const char *tr(unsigned id);
const char *desktop_locale_name(unsigned index);
void set_status(const char *id);
bool desktop_simple(void);
enum HomeMode { HOME_CONVERSATION, HOME_AGENT, HOME_DESKTOP };
enum HomeMode desktop_mode(void);
enum HomeMode desktop_menu_mode(unsigned row);
unsigned desktop_mode_label(enum HomeMode mode);
bool desktop_agent(void);
#ifdef AGENTICOS_LINUX
bool desktop_official_agent(void);
#endif
#ifdef AGENTICOS_LINUX
void desktop_quick_ask(void);
#endif
void desktop_set_mode(enum HomeMode mode);
bool desktop_mode_menu(void);
void app_draw(int width, int height, const char *status, const char *candidates);
bool app_click(int x, int y, int width, int height);
bool app_key(unsigned key);
#ifdef AGENTICOS_LINUX
void app_scroll(int x,int y,int w,int h,int lines);
void app_scroll_hover(int x,int y,int w,int h);
bool app_scroll_motion(int y,bool down,int w,int h);
void app_scroll_tick(uint64_t now);
char *app_search_editor(void);
bool app_search_find(void);
bool app_search_field(int x,int y,int width);
void app_search_finish(void);
#endif
void app_frame(char kind, const char *text);
void app_catalog(void);
void app_open_id(const char *id);
void app_pin_selected(void);
void app_move_dock_selected(int direction);
void app_pick_import(void);
void app_language_changed(void);
bool app_opened(void);
#ifdef AGENTICOS_LINUX
void app_library_view(bool inline_view);
#endif
char *app_input(void);
char *console_input(void);
void console_submit(void), console_scroll(int delta);
void console_draw(int width, int height, const char *candidates);
#ifdef AGENTICOS_LINUX
bool console_run_hit(int x, int y, int width, int height);
#endif
