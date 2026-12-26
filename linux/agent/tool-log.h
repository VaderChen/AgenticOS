#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { TOOL_LOG_FRAME = 0x19, TOOL_ACTIVITY_FRAME = 0x1c };
#define TOOL_LOG_TIMING UINT32_C(0x80000000)
#define TOOL_LOG_REFERENCES UINT32_C(0x40000000)
#define TOOL_LOG_QUESTION_SCOPE UINT32_C(0x20000000)
#define TOOL_LOG_LATEST_QUESTION UINT32_C(0x10000000)
#define TOOL_LOG_RESULT_SEARCH UINT32_C(0x08000000)
#define TOOL_LOG_RESULT_EXPORT UINT32_C(0x04000000)
#define TOOL_LOG_FILE_EXPORT UINT32_C(0x02000000)
#define TOOL_LOG_RECORDED_AT UINT32_C(0x01000000)
#define TOOL_LOG_OUTPUT_FILTER UINT32_C(0x00800000)
#define TOOL_LOG_RESULT_FIELD UINT32_C(0x00400000)
#define TOOL_LOG_HISTORY_FIELD UINT32_C(0x00200000)
#define TOOL_LOG_FIELD_PAGES UINT32_C(0x00080000)
#define TOOL_LOG_RESULT_COMPARE UINT32_C(0x00100000)
// 清單不使用詳情的檔案匯出旗標。
#define TOOL_LOG_HISTORY_SUMMARY TOOL_LOG_FILE_EXPORT
const char *desktop_thread_id(void);
const char *desktop_running_tools(void);
bool tool_log_activity_frame(const char *message, char *summary, size_t capacity);
size_t tool_log_active_lines(char *out,size_t capacity);
void tool_log_open(void);
void tool_log_open_message(size_t index);
void tool_log_open_outputs(size_t index);
unsigned tool_log_title(void);
char *tool_log_editor(void);
bool tool_log_find(void);
bool tool_log_input_hit(int x, int y, int w);
void tool_log_end_search(void);
bool tool_log_copy_result(bool down);
bool tool_log_export_result(bool down);
bool tool_log_export_file(bool down);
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
