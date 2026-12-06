#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { TOOL_LOG_FRAME = 0x19 };
#define TOOL_LOG_TIMING UINT32_C(0x80000000)
#define TOOL_LOG_REFERENCES UINT32_C(0x40000000)
#define TOOL_LOG_QUESTION_SCOPE UINT32_C(0x20000000)
#define TOOL_LOG_LATEST_QUESTION UINT32_C(0x10000000)
const char *desktop_thread_id(void);
const char *desktop_running_tools(void);
void tool_log_button(void);
bool tool_log_button_hit(int x, int y);
void tool_log_open_message(size_t index);
char *tool_log_editor(void);
bool tool_log_find(void);
bool tool_log_input_hit(int x, int y, int w);
void tool_log_end_search(void);
bool tool_log_copy_result(bool down);
void tool_log_sync(void);
void tool_log_clear(void);
void tool_log_hide_result(void);
void tool_log_frame(const char *text);
void tool_log_draw(int w, int h);
void tool_log_tap(int x, int y, int w, int h);
bool tool_log_key(unsigned key, bool down, bool reverse, int w, int h);
void tool_log_scroll(int lines, int w, int h);
bool tool_log_motion(int y, bool down, int w, int h);
void tool_log_hover(int x, int y, int w, int h);
void tool_log_tick(uint64_t now);
