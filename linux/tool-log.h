#pragma once
#include <stdbool.h>
#include <stdint.h>

enum { TOOL_LOG_FRAME = 0x19 };
const char *desktop_thread_id(void);
const char *desktop_running_tools(void);
void tool_log_button(void);
bool tool_log_button_hit(int x, int y);
void tool_log_sync(void);
void tool_log_clear(void);
void tool_log_frame(const char *text);
void tool_log_draw(int w, int h);
void tool_log_tap(int x, int y, int w, int h);
bool tool_log_key(unsigned key, bool down, int h);
void tool_log_scroll(int lines, int h);
bool tool_log_motion(int y, bool down, int w, int h);
void tool_log_hover(int x, int y, int w, int h);
void tool_log_tick(uint64_t now);
